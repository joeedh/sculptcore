/** Rounds the elimination's free unknowns on a small dense problem (QuantizeParams::
 * lattice_round). The map is linear in the free unknowns, so one factorization and
 * one solve per unknown turn the map's energy into a quadratic in a few hundred
 * integers. That quadratic is rounded in an LLL-reduced basis, whose steps hardly
 * affect each other, where a cone-by-cone rounding moves strongly coupled unknowns
 * one at a time. Exact relations between the integers are then held in rounds: they
 * keep nearby cones from merging, and tie lines that return beside their start to a
 * zero miss (QuantizeParams::ring_stretch). The round with the best energy is kept. */

#include "remesh/quantize/quantize_ilp_internal.h"

#include "mesh/mesh.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <utility>
#include <vector>

#include "eigen/include/eigen5/Eigen/Dense"

namespace sculptcore::remesh::quantize_internal {

using namespace mesh;

namespace {

using DMat = Eigen::MatrixXd;
using DVec = Eigen::VectorXd;
using LMat = Eigen::Matrix<long long, Eigen::Dynamic, Eigen::Dynamic>;
using LRow = Eigen::Matrix<long long, 1, Eigen::Dynamic>;

constexpr double kMaxResponseBytes = 1.5e9;
constexpr int kMaxRounds = 10;
constexpr double kConeReach = 3.0;  // cells within which cones are kept apart
constexpr double kMaxMiss = 6.0;    // cells a line may be pulled sideways
constexpr int kMinLines = 5;        // sampled lines a ring class needs to be held
constexpr double kPairEnergy = 4.0; // most energy spent to keep two cones apart
constexpr int kMaxMoves = 20000;
constexpr long long kMaxEntry = 1000;

/** Adds the small diagonal that keeps a nearly flat direction factorizable. */
DMat regularized(DMat A)
{
  A.diagonal().array() += 1e-7 * A.diagonal().mean();
  return A;
}

/** LLL reduction (factor 0.99) of the lattice with Gram matrix A. Returns the
 * unimodular basis change; its columns are short, nearly orthogonal moves. */
DMat reduceLattice(const DMat &A)
{
  const int n = int(A.rows());
  DMat T = DMat::Identity(n, n);
  DMat R = A.llt().matrixU(); // A = R^T R
  auto sizeReduce = [&](int k, int j) {
    const double q = std::round(R(j, k) / R(j, j));
    if (q != 0.0) {
      R.col(k).head(j + 1) -= q * R.col(j).head(j + 1);
      T.col(k) -= q * T.col(j);
    }
  };
  int swaps = 0;
  for (int k = 1; k < n && swaps < 4000000;) {
    sizeReduce(k, k - 1);
    const double a = R(k - 1, k - 1), b = R(k - 1, k), c = R(k, k);
    if (b * b + c * c < 0.99 * a * a) {
      R.col(k).head(k + 1).swap(R.col(k - 1).head(k + 1));
      T.col(k).swap(T.col(k - 1));
      // The swap leaves an entry below the diagonal; a rotation clears it.
      const double h = std::hypot(b, c), cs = b / h, sn = c / h;
      for (int j = k - 1; j < n; j++) {
        const double u = R(k - 1, j), v = R(k, j);
        R(k - 1, j) = cs * u + sn * v;
        R(k, j) = cs * v - sn * u;
      }
      R(k, k - 1) = 0.0;
      swaps++;
      k = std::max(1, k - 1);
    } else {
      for (int j = k - 2; j >= 0; j--) {
        sizeReduce(k, j);
      }
      k++;
    }
  }
  return T;
}

/** Integers y near the minimum of y.Hy/2 + h.y: nearest plane from the last
 * coordinate back, then single and paired unit moves while the energy falls. */
DVec roundQuadratic(const DMat &H, const DVec &h)
{
  const int n = int(H.rows());
  const DMat R = regularized(H).llt().matrixU();
  const DVec w = R.transpose().triangularView<Eigen::Lower>().solve(DVec(-h));
  DVec y = DVec::Zero(n);
  for (int k = n - 1; k >= 0; k--) {
    double v = w[k];
    for (int j = k + 1; j < n; j++) {
      v -= R(k, j) * y[j];
    }
    y[k] = std::round(v / R(k, k));
  }
  DVec grad = H * y + h;
  const double floor = -1e-9 * (std::fabs(0.5 * y.dot(H * y) + h.dot(y)) + 1.0);
  for (int move = 0; move < kMaxMoves; move++) {
    double best = floor, di = 0.0, dj = 0.0;
    int bi = -1, bj = -1;
    for (int i = 0; i < n; i++) {
      for (double si : {1.0, -1.0}) {
        const double e = si * grad[i] + 0.5 * H(i, i);
        if (e < best) {
          best = e, bi = i, bj = -1, di = si;
        }
        for (int j = i + 1; j < n; j++) {
          const double lin = grad[j] + si * H(i, j);
          const double ej = e + 0.5 * H(j, j) - std::fabs(lin);
          if (ej < best) {
            best = ej, bi = i, bj = j, di = si, dj = lin > 0 ? -1.0 : 1.0;
          }
        }
      }
    }
    if (bi < 0) {
      break;
    }
    y[bi] += di;
    grad += di * H.col(bi);
    if (bj >= 0) {
      y[bj] += dj;
      grad += dj * H.col(bj);
    }
  }
  return y;
}

/** Integer solutions z = offset + basis . y of the equations held so far. */
struct HeldRows {
  LMat P;
  Eigen::Matrix<long long, Eigen::Dynamic, 1> offset;
  std::vector<char> active;
  DMat G; // inverse of the energy's Hessian on the held subspace
  DVec z; // unrounded minimum on the held subspace
  const DMat &H;
  int held = 0;

  /** basis0 is a reduced basis of all integers under the energy's Hessian H. */
  HeldRows(const DMat &H, const DMat &G0, const DVec &z0, const DMat &basis0)
      : P(basis0.cast<long long>()), active(z0.size(), 1), G(G0), z(z0), H(H)
  {
    offset.setZero(z0.size());
  }

  /** Shortens the free columns again. The steps in hold lengthen them, and the products
   * of long columns lose all their digits. */
  void shorten()
  {
    const DMat B = basis();
    if (B.cols() == 0) {
      return;
    }
    const DMat R = B * reduceLattice(regularized(B.transpose() * H * B));
    for (int j = 0, k = 0; j < int(active.size()); j++) {
      if (active[j]) {
        P.col(j) = R.col(k++).cast<long long>();
      }
    }
  }

  /** Ties row . z to value if that costs at most maxEnergy. Returns false when it does
   * not, because of the cost or because no integers satisfy it. */
  bool hold(const std::vector<int> &row, int value, double maxEnergy)
  {
    const int n = int(z.size());
    DVec a(n);
    LRow ai(n);
    for (int j = 0; j < n; j++) {
      a[j] = ai[j] = row[j];
    }
    LRow c = ai * P;
    int p = -1;
    for (int j = 0; j < n; j++) {
      c[j] = active[j] ? c[j] : 0;
      p = c[j] ? j : p;
    }
    if (p < 0) {
      return (ai * offset).value() == value; // decided by the equations held so far
    }
    const DVec Ga = G.selfadjointView<Eigen::Lower>() * a;
    const double miss = a.dot(z) - value, var = a.dot(Ga);
    if (var < 1e-9 || std::fabs(miss) > kMaxMiss || 0.5 * miss * miss > maxEnergy * var) {
      return false;
    }
    // Euclid's algorithm on the columns leaves the equation on one column, whose
    // coordinate it then fixes; the others stay free and keep spanning all integers.
    for (bool more = true; more;) {
      more = false;
      for (int j = 0; j < n; j++) {
        p = c[j] && std::abs(c[j]) < std::abs(c[p]) ? j : p;
      }
      for (int j = 0; j < n; j++) {
        if (const long long q = j == p ? 0 : std::llround(double(c[j]) / double(c[p]))) {
          P.col(j) -= q * P.col(p);
          c[j] -= q * c[p];
        }
        more |= j != p && c[j];
      }
    }
    const long long rest = value - (ai * offset).value();
    if (rest % c[p]) {
      return false;
    }
    offset += (rest / c[p]) * P.col(p);
    active[p] = 0;
    held++;
    if (P.cwiseAbs().maxCoeff() > kMaxEntry) {
      shorten();
    }
    z -= Ga * (miss / var);
    G.selfadjointView<Eigen::Lower>().rankUpdate(Ga, -1.0 / var);
    return true;
  }

  DMat basis() const
  {
    const int n = int(z.size());
    DMat B(n, n - held);
    for (int j = 0, k = 0; j < n; j++) {
      if (active[j]) {
        B.col(k++) = P.col(j).cast<double>();
      }
    }
    return B;
  }
};

} // namespace

bool QuantizeSolver::roundLattice()
{
  ElimGraph &E = elim;
  if (S == 0 || !all_solved) {
    return true;
  }
  Clock::time_point t_phase = Clock::now();
  const int U = int(E.unknownCone.size());
  std::vector<char> pivot(U, 0);
  for (int p : E.relPivot) {
    pivot[p] = 1;
  }
  std::vector<std::pair<int, int>> var; // (unknown, component)
  for (int u = 0; u < U; u++) {
    if (!pivot[u]) {
      var.push_back({u, 0});
      var.push_back({u, 1});
    }
  }
  const int n = int(var.size());
  if (n == 0 || double(n) * double(N) * sizeof(float) > kMaxResponseBytes) {
    return false;
  }

  // With everything locked, only the right-hand side depends on the integers.
  BuiltinAttr<short, ".remesh.v.cone_lock", AttrFlag::TEMP> state;
  state.ensure(m.v.attrs);
  for (int s = 0; s < S; s++) {
    fixed[s] = 1;
  }
  for (int ci : E.unknownCone) {
    if (ci >= 0) {
      coneLocked[ci] = 1;
      state[coneVert[ci]] = CONE_LOCKED;
      stats.cones_locked++;
    }
  }
  for (int i : E.pinnedCones) {
    state[coneVert[i]] = CONE_LOCKED;
    stats.cones_locked++;
  }
  Vector<GInt> z, sideT;
  z.resize(U);
  auto setIntegers = [&](auto &&value) {
    for (int u = 0; u < U; u++) {
      z[u] = GInt{};
    }
    for (int j = 0; j < n; j++) {
      (var[j].second ? z[var[j].first].b : z[var[j].first].a) = value(j);
    }
    deriveElimination(z, sideT, true);
    for (int s = 0; s < S; s++) {
      g.t_int[s] = float2(float(sideT[s].a), float(sideT[s].b));
    }
    for (int u = 0; u < U; u++) {
      if (E.unknownCone[u] >= 0) {
        coneK[E.unknownCone[u]] = float2(float(z[u].a), float(z[u].b));
      }
    }
  };
  const DVec seamless = x;
  setIntegers([](int) { return 0; });
  all_solved &= solveAll(true);
  if (!all_solved) {
    return true;
  }
  const DVec x0 = x; // the map with every integer zero

  // X holds the map's response to each integer; the gradient targets drop out.
  const DVec bu = baseBu, bv = baseBv;
  baseBu.setZero();
  baseBv.setZero();
  Eigen::MatrixXf X(N, n);
  constexpr int kBlock = 32;
  for (int j0 = 0; j0 < n && all_solved; j0 += kBlock) {
    const int nb = std::min(kBlock, n - j0);
    DMat B(N, nb);
    DVec r;
    for (int k = 0; k < nb; k++) {
      setIntegers([&](int j) { return j == j0 + k ? 1 : 0; });
      probeRhs(r);
      B.col(k) = r;
    }
    all_solved &= solveBatch(B);
    X.middleCols(j0, nb) = B.cast<float>();
  }
  baseBu = bu;
  baseBv = bv;
  if (!all_solved) {
    return true;
  }

  // Energy of the map as a quadratic in the integers: z.Hz/2 + h.z.
  Eigen::SparseMatrix<double> L(M, M);
  L.setFromTriplets(baseTripsW.begin(), baseTripsW.end());
  auto applyL = [&](const DMat &B) {
    DMat out(N, B.cols()), half(M, B.cols());
    for (int c = 0; c < 2; c++) {
      for (int i = 0; i < M; i++) {
        half.row(i) = B.row(2 * i + c);
      }
      half = (L * half).eval();
      for (int i = 0; i < M; i++) {
        out.row(2 * i + c) = half.row(i);
      }
    }
    return out;
  };
  DMat H(n, n);
  for (int j0 = 0; j0 < n; j0 += kBlock) {
    const int nb = std::min(kBlock, n - j0);
    const DMat LX = applyL(X.middleCols(j0, nb).cast<double>());
    H.middleCols(j0, nb) = (X.transpose() * LX.cast<float>()).cast<double>();
  }
  H = (0.5 * (H + H.transpose())).eval();
  DVec res = applyL(x0);
  for (int i = 0; i < M; i++) {
    res[2 * i + 0] -= bu[i];
    res[2 * i + 1] -= bv[i];
  }
  const DVec h = (X.transpose() * res.cast<float>()).cast<double>();
  auto energy = [&](const DVec &v) { return 0.5 * v.dot(H * v) + h.dot(v); };
  const DMat G0 = regularized(H).llt().solve(DMat::Identity(n, n));
  const DVec zfree = -(G0 * h);
  const double efree = energy(zfree);
  const DMat L0 = reduceLattice(regularized(H));

  // A ring class is the integer row whose product with z is its lines' miss.
  const double stretch = params.ring_stretch;
  std::map<std::vector<int>, double> classes; // largest share of the traced lines
  auto findRings = [&](double minMiss) {
    Vector<RingRow> lines;
    const int traced = std::max(1, traceRings(lines));
    std::map<std::vector<int>, int> seen;
    for (const RingRow &line : lines) {
      const double miss = std::fabs(line.miss);
      if (miss < minMiss || miss > kMaxMiss || line.len < 8.0 * miss) {
        continue;
      }
      Eigen::RowVectorXf sum = Eigen::RowVectorXf::Zero(n);
      for (size_t k = 0; k < line.idx.size(); k++) {
        sum += float(line.coef[k]) * X.row(line.idx[k]);
      }
      std::vector<int> row(n);
      int sign = 0;
      for (int j = 0; j < n; j++) {
        const int v = int(std::lround(sum[j]));
        sign = sign ? sign : (v > 0) - (v < 0);
        row[j] = sign * v;
      }
      if (sign) {
        seen[row]++;
      }
    }
    int fresh = 0;
    for (const auto &kv : seen) {
      if (kv.second >= kMinLines) {
        double &share = classes[kv.first];
        fresh += share == 0.0;
        share = std::max(share, double(kv.second) / traced);
      }
    }
    return fresh;
  };
  x = seamless;
  if (stretch > 0.0) {
    findRings(0.0);
  }

  // The offset between two nearby cones is a pair of integer rows. A pair that lands
  // on one point, or swaps sides, folds the surface between them.
  struct Spacing {
    std::vector<int> row[2];
    double want[2]; // offset in the unrounded map
    bool fixed[2] = {false, false};
  };
  std::vector<Spacing> spacings;
  {
    std::vector<ConePair> pairs;
    findNearCones(kConeReach, pairs);
    for (const ConePair &pair : pairs) {
      Eigen::RowVectorXf sum[2] = {Eigen::RowVectorXf::Zero(n),
                                   Eigen::RowVectorXf::Zero(n)};
      for (const ConePair::Step &st : pair.steps) {
        const M2 T = rotM(st.rot);
        for (int k = 0; k < 2; k++) {
          const float ta = float(k ? T.c : T.a), tb = float(k ? T.d : T.b);
          sum[k] += ta * (X.row(2 * st.to + 0) - X.row(2 * st.from + 0)) +
                    tb * (X.row(2 * st.to + 1) - X.row(2 * st.from + 1));
        }
      }
      Spacing sp;
      for (int k = 0; k < 2; k++) {
        sp.row[k].resize(n);
        sp.want[k] = 0.0;
        for (int j = 0; j < n; j++) {
          sp.row[k][j] = int(std::lround(sum[k][j]));
          sp.want[k] += sp.row[k][j] * zfree[j];
        }
      }
      spacings.push_back(std::move(sp));
    }
  }
  // Marks one more axis of each pair that zi collapses or swaps. Returns how many.
  auto fixSpacings = [&](const DVec &zi, int &bad) {
    int fresh = 0;
    bad = 0;
    for (Spacing &sp : spacings) {
      double d[2] = {0.0, 0.0};
      for (int k = 0; k < 2; k++) {
        for (int j = 0; j < n; j++) {
          d[k] += sp.row[k][j] * zi[j];
        }
      }
      if (d[0] * sp.want[0] + d[1] * sp.want[1] > 0.0) {
        continue;
      }
      bad++;
      const int k = std::fabs(sp.want[1]) > std::fabs(sp.want[0]) ? 1 : 0;
      const int axis = sp.fixed[k] ? 1 - k : k;
      fresh += !sp.fixed[axis];
      sp.fixed[axis] = true;
    }
    return fresh;
  };

  DVec zint, zbest = zfree.array().round();
  double bestScore = 1e300;
  int stale = 0; // rounds since the best one
  for (int round = 0; round < kMaxRounds; round++) {
    HeldRows rows(H, G0, zfree, L0);
    for (const Spacing &sp : spacings) {
      for (int k = 0; k < 2; k++) {
        if (sp.fixed[k]) {
          // The longer axis keeps the cones at least one cell apart.
          const bool longer = std::fabs(sp.want[k]) >= std::fabs(sp.want[1 - k]);
          const double size =
              std::fmax(std::round(std::fabs(sp.want[k])), longer ? 1.0 : 0.0);
          rows.hold(sp.row[k], int(std::copysign(size, sp.want[k])), kPairEnergy);
        }
      }
    }
    const int spaced = rows.held;
    int refused = 0;
    double worth = 0.0; // energy the held rings were allowed to cost
    std::vector<std::pair<double, const std::vector<int> *>> order;
    for (const auto &kv : classes) {
      double miss = 0.0;
      for (int j = 0; j < n; j++) {
        miss += kv.first[j] * zfree[j];
      }
      order.push_back({std::fabs(miss), &kv.first});
    }
    std::stable_sort(order.begin(), order.end(), [](const auto &a, const auto &b) {
      return a.first < b.first;
    });
    for (const auto &o : order) {
      // The energy is half the squared stretch summed over quads, |efree| is about
      // the quad count, and each quad lies on one sampled line per heading.
      const double quads = 2.0 * classes[*o.second] * std::fabs(efree);
      const double budget = 0.5 * stretch * stretch * quads;
      const bool ok = rows.hold(*o.second, 0, budget);
      refused += !ok;
      worth += ok ? budget : 0.0;
    }
    DMat B = rows.basis();
    zint = rows.offset.cast<double>();
    if (B.cols() > 0) {
      B = (B * reduceLattice(regularized(B.transpose() * H * B))).eval();
      zint += B * roundQuadratic(B.transpose() * H * B, B.transpose() * (H * zint + h));
    }
    int collapsed;
    const int freshSpacings = fixSpacings(zint, collapsed);
    const double score = energy(zint) - efree + kPairEnergy * collapsed - worth;
    stale++;
    if (score < bestScore) {
      bestScore = score;
      zbest = zint;
      stale = 0;
      stats.rings_found = int(classes.size());
      stats.rings_held = rows.held - spaced;
      stats.rings_refused = refused;
      stats.lattice_collapsed = collapsed;
    }
    if (progressDue()) {
      std::printf("[quantize_progress] phase=lattice round=%d unknowns=%d rings=%d/%d "
                  "elapsed_s=%.1f\n",
                  round,
                  n,
                  rows.held - spaced,
                  int(classes.size()),
                  msSince(t_phase) / 1000.0);
      std::fflush(stdout);
    }
    if (stale > 1) {
      break;
    }
    int freshRings = 0;
    if (stretch > 0.0) {
      // Rounding moves the grid, so lines that did not return before may do so now.
      x = x0 + (X * zint.cast<float>()).cast<double>();
      freshRings = findRings(0.5);
    }
    if (!freshRings && !freshSpacings) {
      break;
    }
  }
  zint = zbest;
  stats.lattice_unknowns = n;
  stats.lattice_energy = energy(zint) - efree;
  setIntegers([&](int j) { return std::llround(zint[j]); });
  E.z = z;
  all_solved &= solveAll(true);
  xIsLocal = false;
  stats.cone_lock_coincident = countCoincidentLocks();
  stats.rounding_ms = msSince(t_phase);
  return true;
}

} // namespace sculptcore::remesh::quantize_internal
