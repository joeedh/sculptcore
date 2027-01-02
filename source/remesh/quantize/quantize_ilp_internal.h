#pragma once

/** Internal state of computeQuantization (quantize_ilp.h), shared by its
 * translation units: quantize_ilp.cc (driver, setup, write-out),
 * quantize_ilp_solve.cc (assembly and factorization), quantize_ilp_geom.cc
 * (per-face Jacobians and the base-system rebuild), quantize_ilp_round.cc
 * (seamless solve, ARAP untangle, integer rounding) and quantize_ilp_untangle.cc
 * (Tier-1b, injectivity stiffening, Tier-3) and quantize_ilp_elim.cc (the exact
 * elimination of the integer closure rows). Included only by those files. */

#include "remesh/param/seamless_internal.h"
#include "remesh/param/seamless_param.h"
#include "remesh/quantize/quantize_ilp.h"
#include "remesh/quantize/t_mesh.h"

#include "mesh/attribute_builtin.h"
#include "mesh/mesh.h"

#include "litestl/math/vector.h"
#include "litestl/util/task.h"
#include "litestl/util/vector.h"

#include "eigen/include/eigen5/Eigen/Sparse"
#include "eigen/include/eigen5/Eigen/SparseCholesky"

#ifndef WASM
#include <eigen/include/eigen5/Eigen/CholmodSupport>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <vector>

namespace sculptcore::remesh::quantize_internal {

using litestl::math::float2;
using litestl::math::float3;
using litestl::math::int2;
using litestl::util::Vector;
using sculptcore::mesh::AttrFlag;
using sculptcore::mesh::AttrType;
using sculptcore::mesh::BuiltinAttr;
using sculptcore::mesh::Mesh;

constexpr double PI = 3.14159265358979323846;
constexpr double HALF_PI = PI * 0.5;
constexpr double QUARTER_PI = PI * 0.25;

// Reduce an angle to the cross field's fundamental domain (−π/4, π/4].
inline double reduceQuarter(double x)
{
  return x - HALF_PI * std::round(x / HALF_PI);
}

// A 2x2 matrix [[a, b], [c, d]] for the gauge/period 90-degree rotations.
struct M2 {
  double a, b, c, d;
};
inline M2 rotM(int k)
{
  k = ((k % 4) + 4) % 4;
  switch (k) {
  case 0:
    return {1, 0, 0, 1};
  case 1:
    return {0, -1, 1, 0};
  case 2:
    return {-1, 0, 0, -1};
  default:
    return {0, 1, -1, 0};
  }
}
inline M2 transp(const M2 &m)
{
  return {m.a, m.c, m.b, m.d};
}
inline M2 negM(const M2 &m)
{
  return {-m.a, -m.b, -m.c, -m.d};
}
inline M2 mul(const M2 &A, const M2 &B)
{
  return {A.a * B.a + A.b * B.c,
          A.a * B.b + A.b * B.d,
          A.c * B.a + A.d * B.c,
          A.c * B.b + A.d * B.d};
}
inline void mv(const M2 &A, double x, double y, double &rx, double &ry)
{
  rx = A.a * x + A.b * y;
  ry = A.c * x + A.d * y;
}

// CCW continuous rotation of a 2D vector by angle ang (for un-gauging).
inline float2 rotc(double ang, float2 p)
{
  double c = std::cos(ang), s = std::sin(ang);
  return float2(float(c * p[0] - s * p[1]), float(s * p[0] + c * p[1]));
}

// Add scale * m into the 2x2 block at (class row, class col) of the 2M system.
inline void addBlock(std::vector<Eigen::Triplet<double>> &trips,
                     int rcl,
                     int ccl,
                     const M2 &m,
                     double scale)
{
  trips.emplace_back(2 * rcl + 0, 2 * ccl + 0, m.a * scale);
  trips.emplace_back(2 * rcl + 0, 2 * ccl + 1, m.b * scale);
  trips.emplace_back(2 * rcl + 1, 2 * ccl + 0, m.c * scale);
  trips.emplace_back(2 * rcl + 1, 2 * ccl + 1, m.d * scale);
}

inline bool allFinite(const double *v, int n)
{
  for (int i = 0; i < n; i++) {
    if (!std::isfinite(v[i])) {
      return false;
    }
  }
  return true;
}

using Clock = std::chrono::steady_clock;
inline double msSince(Clock::time_point t0)
{
  return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

/** Holds a Gaussian integer a + bi. A Z^2 translation (x, y) is x + yi, so a
 * quarter turn is multiplication by i. */
struct GInt {
  int64_t a = 0, b = 0;
};
inline GInt gunit(int e)
{
  switch (e & 3) {
  case 0:
    return {1, 0};
  case 1:
    return {0, 1};
  case 2:
    return {-1, 0};
  default:
    return {0, -1};
  }
}
inline GInt gmul(GInt x, GInt y)
{
  return {x.a * y.a - x.b * y.b, x.a * y.b + x.b * y.a};
}
inline GInt gadd(GInt x, GInt y)
{
  return {x.a + y.a, x.b + y.b};
}
inline GInt gneg(GInt x)
{
  return {-x.a, -x.b};
}
inline bool gzero(GInt x)
{
  return x.a == 0 && x.b == 0;
}
inline bool gunitp(GInt x)
{
  return (x.a == 0 && (x.b == 1 || x.b == -1)) || (x.b == 0 && (x.a == 1 || x.a == -1));
}
/** Returns the exponent e with x == i^e; x must be a unit. */
inline int gunitExp(GInt x)
{
  return x.a == 1 ? 0 : x.b == 1 ? 1 : x.a == -1 ? 2 : 3;
}
/** Returns how many times (1 + i) divides x; x must be nonzero. */
inline int gval11(GInt x)
{
  int k = 0;
  while (((x.a + x.b) & 1) == 0) {
    x = {(x.a + x.b) / 2, (x.b - x.a) / 2};
    k++;
  }
  return k;
}
/** Divides x by (1 + i)^k; (1 + i)^k must divide x. */
inline GInt gdiv11(GInt x, int k)
{
  for (int j = 0; j < k; j++) {
    x = {(x.a + x.b) / 2, (x.b - x.a) / 2};
  }
  return x;
}

/** Why a vertex carries a closure row in the elimination, or why not. */
enum ElimVertKind : char {
  ELIM_NONE = 0,      // not walked (no corners)
  ELIM_REGULAR = 1,   // closed fan, K = 0: row T(t) = 0
  ELIM_CONE = 2,      // closed fan, lock-set cone: row T(t) = (1 - i^K) i^g x_c
  ELIM_OPEN = 3,      // boundary or non-manifold edge, or a runaway walk
  ELIM_MISORIENT = 4, // the walk left the vertex (misoriented face pair)
  ELIM_MULTIFAN = 5,  // closed fan that misses some of the vertex's corners
  ELIM_UNLOCKED = 6,  // closed fan with K != 0 outside the lock set
  ELIM_PINNED = 7,    // closed fan with K != 0 holding a gauge pin: row T(t) = 0
};

/** Holds the integer closure system of the cut graph and its elimination
 * structure (documentation/plans/quad-closure-elimination-2026-12-07-2330.md).
 * Rows are per closed fan; entry k of row r says side rowSide[k] enters the
 * composed translation with coefficient i^rowExp[k]. Sides are merged into
 * branches with t_s = i^sideExp[s] t_branch(s). */
struct ElimGraph {
  Vector<char> vertKind; // [vcap] ElimVertKind
  Vector<int> vertRow;   // [vcap] row id or -1

  Vector<int> rowVert, rowCorner, rowK, rowCone; // rowCone: lock-set index or -1
  Vector<int> rowOfs, rowSide, rowExp;
  Vector<int> coneRow; // [lock-set cone] row id, -1 when the cone is row-less

  Vector<int> sideBranch, sideExp; // [side] branch id (-1 when forced zero)
  int numBranches = 0;
  Vector<char> branchFree; // [branch] free unknown (off the spanning tree)
  Vector<char> branchLoop; // [branch] closed chain loop with no end nodes

  // Junction graph over row nodes plus one virtual root (node 0) standing for
  // every row-less vertex. Node n > 0 is row nodeRow[n].
  Vector<int> nodeRow;
  Vector<int> branchEnd0, branchEnd1;     // end node ids, -1 for a loop
  Vector<int> nodeOfs, nodeBranch;        // CSR of node -> live branch ends
  Vector<GInt> nodeCoef;                  // matching row coefficient per end
  Vector<int> treeOrder, treeParent;      // BFS order; parent branch per node
  Vector<int> nodeComp;                   // [node] tree component id
  Vector<int> compRoot;                   // [comp] root node
  Vector<int> relOfs, relUnknown;         // root relations over unknowns (CSR)
  Vector<GInt> relCoef;                   // divided by the smallest (1 + i) power
  Vector<int> relDivPow;                  // [relation] that power
  Vector<int> unknownCone, unknownBranch; // [unknown] -> cone or branch, -1
  Vector<int> coneUnknown, branchUnknown; // inverse maps, -1 when none
  Vector<int> relPivot;                   // [relation] unknown it derives
  Vector<int> pinnedCones;                // lock-set cones held at 0 by a pin
  Vector<GInt> z;                         // [unknown] rounded values, once rounded
  bool built = false;
};

/** One returning grid line as a linear row: row . x is its sideways miss in cells. */
struct RingRow {
  std::vector<int> idx;
  std::vector<double> coef;
  double miss = 0.0;
  double len = 0.0; // cells from the start to the return
};

/** Two locked cones close to each other. The offset from a to b, in a's chart, is the
 * sum over steps of x[to] - x[from] turned by rot quarter turns. */
struct ConePair {
  struct Step {
    int from, to; // corner classes
    int rot;
  };
  int a, b; // indices into coneVert
  std::vector<Step> steps;
};

/** A vertex's role in the cone lock, as written to .remesh.v.cone_lock. */
enum ConeLock : short {
  CONE_NONE = 0,     // regular vertex
  CONE_LOCKED = 1,   // lock-set cone pinned to Z²
  CONE_UNLOCKED = 2, // lock-set cone left free (cone_lattice off, or unforced)
  CONE_OUTSIDE = 3,  // closed-fan cone outside the lock set (index +2, K = 0)
  CONE_OPEN = 4,     // pole_index != 0 on an open (boundary/non-manifold) fan
};

/** Holds the state shared by the computeQuantization stages. computeQuantization
 * constructs one per call and runs the stage members in the order they are
 * declared below. */
struct QuantizeSolver {
  QuantizeSolver(Mesh &m_,
                 const QuantizeParams &params_,
                 QuantizeStats &stats_,
                 SeamlessSystem &sys_,
                 QuantGraph &g_,
                 Clock::time_point t_total_,
                 Clock::time_point t_prog_);

  /** Finds the cone lock set from the quantizer's own holonomy and writes each
   * vertex's ConeLock state to .remesh.v.cone_lock. */
  void classifyCones();
  /** Runs the initial seamless solve and the Tier-5 seamless fold diagnostic. */
  void solveSeamless();
  /** Runs the ARAP untangle continuation when the seamless map folds too much. */
  void untangleArap();
  /** Rounds all free unknowns of the elimination at once (QuantizeParams::
   * lattice_round). Returns false, with nothing changed, when the problem is too
   * large for it. */
  bool roundLattice();
  /** Traces sampled grid lines of the current map and returns those that come back
   * beside their start with the same heading. Returns the number traced. */
  int traceRings(Vector<RingRow> &out);
  /** Locks the lock-set cones to Z^2 in halving batches (QuantizeParams::
   * cone_lattice), re-solving after each batch. */
  void lockCones();
  /** Locks every side's translation onto an integer (greedy or DIRECT). */
  void roundIntegers();
  /** Runs the Tier-1b seam-integer relaxation. */
  void relaxSeamIntegers();
  /** Runs the local-stiffening injectivity pass. */
  void stiffenInjectivity();
  /** Runs the Tier-3 local fold-patch re-parametrization. */
  void reparamFoldPatches();
  /** Measures the final residual, writes the uv / translation attributes and
   * fills the diagnostic stats. */
  void writeResults();
  /** Emits the closure rows per fan and builds the branch / junction-graph
   * elimination structure, filling the elim_* counters. */
  void buildElimination();
  /** Evaluates every row on the realized per-endpoint translations of x; the
   * rows telescope, so the result is roundoff and checks the row emitter. */
  void checkElimRealized();
  /** Evaluates every row exactly on g.t_int and the locked cone targets and
   * fills the closure-exactness stats. */
  void checkElimInteger();
  /** Returns row r's cone coefficient (1 - i^K) i^g, with g the gauge of the
   * face the row's walk starts in. */
  GInt elimConeCoef(int r) const;
  /** Derives every side's integer translation (sideT) from the free unknowns
   * z. Each root relation's pivot entry of z is overwritten with the value the
   * relation forces. Returns false on an int64 range failure. */
  bool deriveElimination(Vector<GInt> &z, Vector<GInt> &sideT, bool pivots = true) const;
  /** Rounds the elimination's free unknowns (greedy batches or DIRECT), locks
   * every side at its derived integer and every lock-set cone with a row on
   * Z^2, and runs the final solve. Replaces lockCones and roundIntegers. */
  void roundEliminated();
  /** Re-derives every side and cone target from elim.z with unknown u moved by
   * du and v (when >= 0) by dv, and writes them to g.t_int and coneK. Returns
   * false when the derivation leaves the integer range. */
  bool
  applyElimMove(int u, GInt du, int v, GInt dv, Vector<GInt> &zt, Vector<GInt> &sideT);
  /** Evaluates every row exactly on the side translations sideT and the cone
   * positions in z; returns the number of nonzero rows. */
  int countElimRowViolations(const Vector<GInt> &z, const Vector<GInt> &sideT) const;
  /** Frees the native CHOLMOD factors; does nothing on WASM. */
  void releaseSolver();

  bool progressDue()
  {
    if (msSince(t_prog) < 5000.0) {
      return false;
    }
    t_prog = Clock::now();
    return true;
  }

  int faceChunkCount(int grain)
  {
    return FN > grain ? (FN + grain - 1) / grain : 1;
  }
  // body(chunk, begin, end) over faceIds[begin..end); chunks run concurrently.
  void forFaces(int grain, auto &&body)
  {
#ifdef NO_PARALLEL_FOR
    const int nchunk = faceChunkCount(grain);
    for (int c = 0; c < nchunk; c++) {
      int b = c * grain;
      body(c, b, std::min(FN, b + grain));
    }
#else
    litestl::task::parallel_for(
        litestl::util::IndexRange(FN),
        [&](litestl::util::IndexRange range) {
          body(range.start / grain, range.start, range.start + range.size);
        },
        grain);
#endif
  }
  // body(begin, end) over [0, count); chunked like forFaces (no chunk index).
  void forRange(int count, int grain, auto &&body)
  {
#ifdef NO_PARALLEL_FOR
    (void)grain;
    body(0, count);
#else
    litestl::task::parallel_for(
        litestl::util::IndexRange(count),
        [&](litestl::util::IndexRange range) {
          body(int(range.start), int(range.start + range.size));
        },
        grain);
#endif
  }
  static constexpr int kFoldGrain = 512;
  static constexpr int kBaseGrain = 256;
  // Shared parallel fold counter; `folded(f)` decides the per-face test.
  int countFoldsPar(auto &&folded)
  {
    Vector<int> partial;
    partial.resize(faceChunkCount(kFoldGrain));
    for (int c = 0; c < int(partial.size()); c++) {
      partial[c] = 0;
    }
    forFaces(kFoldGrain, [&](int c, int b, int e) {
      int nf = 0;
      for (int i = b; i < e; i++) {
        nf += folded(faceIds[i]) ? 1 : 0;
      }
      partial[c] = nf;
    });
    int total = 0;
    for (int c = 0; c < int(partial.size()); c++) {
      total += partial[c];
    }
    return total;
  }
  // Parallel folded-face collection, ascending face order (chunks compact into
  // disjoint scratch regions; the merge walks chunks in order).
  void collectFoldedPar(auto &&folded, Vector<int> &out)
  {
    const int nchunk = faceChunkCount(kFoldGrain);
    foldedScratch.resize(FN);
    foldedChunkN.resize(nchunk);
    forFaces(kFoldGrain, [&](int c, int b, int e) {
      int w = b;
      for (int i = b; i < e; i++) {
        if (folded(faceIds[i])) {
          foldedScratch[w++] = faceIds[i];
        }
      }
      foldedChunkN[c] = w - b;
    });
    out.clear();
    for (int c = 0; c < nchunk; c++) {
      const int b = c * kFoldGrain;
      for (int k = 0; k < foldedChunkN[c]; k++) {
        out.append(foldedScratch[b + k]);
      }
    }
  }

  int slotOf(int row, int col);
  void recordSlots();
  void assembleBcur();
  void assemble();
  void assembleValues();
  void assembleSystem();
  void assembleRhs(Eigen::VectorXd &rhs);
  void appendLockToSystem(int s);
  /** Folds lock-set cone i's lock penalty into the kept Acur diagonal. */
  void appendConeLockToSystem(int i);
  bool tryLocalSolve(const Vector<int> &newLocks, const Vector<int> *newCones = nullptr);
#ifndef WASM
  bool factorFull();
  bool applyPendingLocks();
  bool solveCurrent();
#endif
  bool solveAll(bool fullRefactor);
  bool solveRhs();
#ifdef WASM
  /** Solves the kept factor for bcur into x. x keeps its value when that fails. */
  bool solveKept();
#endif
  bool solveBatch(Eigen::MatrixXd &B);
  void probeRhs(Eigen::VectorXd &out);
  /** Re-solves after a round that locked the sides newLocks and the lock-set
   * cones newCones: the local GS tier first, else updown or a refactor. */
  bool solveRound(Vector<int> &newLocks, const Vector<int> *newCones = nullptr);

  bool faceGradX(int f, double &gux, double &guy, double &gvx, double &gvy);
  void rebuildBase(bool matrixToo);
  double faceJac(int f, const double *xv = nullptr);
  double faceJacFast(int f);
  int countFoldsJ();
  void realizedT(int s,
                 double &t1x,
                 double &t1y,
                 double &t2x,
                 double &t2y,
                 const double *xv = nullptr);
  double sideAvg(int s, double &ax, double &ay, const double *xv = nullptr);

  Mesh &m;
  const QuantizeParams &params;
  QuantizeStats &stats;
  SeamlessSystem &sys;
  QuantGraph &g;

  const Clock::time_point t_total;
  // Solver-primitive time accumulators (filled by the solve members); the
  // rounding-phase split in stats is the delta of these around the rounding loop.
  double assemble_acc = 0.0, refactor_acc = 0.0, updown_acc = 0.0, backsolve_acc = 0.0;

  // Liveness: long phases stream throttled running sums to stdout so an
  // early-killed run still yields usable counters (the manifest is exit-only).
  Clock::time_point t_prog;

  const int M;
  const int S;
  const int N;
  const double eps;
  const double inv_len;
  // Seam penalty makes each cut transition seamless (translation equal at both
  // endpoints); fix penalty locks a side onto its chosen integer. Capping the fix
  // penalty at max_lambda is what the over-constrained fallback starves.
  double lam_seam = 1.0e6;
  const double lam_fix;

  // Per-side affine operators A = R(ga - period), B = R(gb): the un-gauged seam
  // translation of an endpoint corner-pair is t = B x_b - A x_a, which makes the
  // un-gauged transition uv_b = R(-period) uv_a + t.
  Vector<M2> Aop, Bop;

  // Sides locked to an integer (g.t_int[s]) so far.
  Vector<char> fixed;

  // Cone lock set, filled by classifyCones: the vertex and the class whose value
  // is pinned (the cone's corner in its lowest-index face).
  Vector<int> coneVert, coneCls;
  // Per lock-set cone: its closed-fan corners (CSR), lock flag and Z^2 target.
  Vector<int> coneCornerOfs, coneCorners;
  Vector<char> coneLocked;
  Vector<float2> coneK;
  /** Max distance from Z^2 over the locked cones' corner classes, read from xv
   * (x when null). */
  double coneResidual(const double *xv = nullptr) const;
  /** Max distance of a side's two realized translations from its integer, read
   * from xv (x when null). */
  double sideResidual(const double *xv = nullptr);
  /** True when xv (x when null) is finite and puts every side and every locked
   * cone within params.integer_tol of its integer. */
  bool gridFeasible(const double *xv = nullptr);
  /** Fills the cone_gap_* stats from the current x. */
  void measureConeGap();
  /** Counts locked cone pairs within two hops on the same or an adjacent
   * lattice point (L-inf distance <= 1), compared through the transitions. */
  int countCoincidentLocks() const;
  /** Finds the pairs of lock-set cones at most reach cells apart in the current map. */
  void findNearCones(double reach, std::vector<ConePair> &out) const;

  // Frozen face list for the chunked parallel sweeps below. Topology is frozen
  // for the whole call and chunk boundaries are a pure function of (count,
  // grain), so per-chunk partials merged in ascending order are deterministic.
  Vector<int> faceIds;
  int FN = 0;
  Vector<int> foldedScratch, foldedChunkN;

  // Base field RHS + base stiffness in class space. The injectivity untangling
  // pass recomputes both with per-face stiffening weights; they start as the
  // unweighted M4 system so the rounding phase below is unchanged.
  Eigen::VectorXd baseBu;
  Eigen::VectorXd baseBv;
  std::vector<Eigen::Triplet<double>> baseTripsW;

  // The assembled system is kept alongside the factor (plans/miq.md Q1): every
  // full assemble rewrites Acur/bcur, and newly-locked sides fold their fix
  // penalty into Acur incrementally between assembles. The full symmetric
  // pattern is stored, so Eigen's compressed columns double as CSR rows for the
  // local GS tier.
  Eigen::SparseMatrix<double> Acur;
  Eigen::VectorXd bcur;

  // Slot maps for value-only re-assembly. The pattern never changes, so after
  // the first assemble every contribution stream's nnz slots are recorded once;
  // assembleValues() then scatter-adds in assemble()'s exact emission order,
  // reproducing setFromTriplets' duplicate-collapse bit-for-bit.
  bool patternReady = false;
  Vector<int> baseSlotU, baseSlotV; // per baseTripsW entry: (2r,2c) / (2r+1,2c+1)
  Vector<int> pinSlots, diagSlots;  // pin diagonal images; full diagonal (eps)
  Vector<int> seamSlots, fixSlots;  // 64 / 32 slots per side
  Vector<double> seamUnit, fixUnit; // unit-lam values for those slots

  Eigen::VectorXd x;
  bool all_solved = true;

  Eigen::VectorXd gsRhs;
  Vector<int> gsQ0, gsQ1, gsSeenList;
  Vector<char> gsInQ, gsSeen;
  static constexpr double gs_tol = 1.0e-7;
  // x is the exact direct solution unless the last accepted solve was local.
  bool xIsLocal = false;

#ifdef WASM
  Eigen::SimplicialLLT<Eigen::SparseMatrix<double>> solver;
  bool analyzed = false;
#else
  cholmod_common cc;
  cholmod_factor *Lsuper = nullptr; // analyzed once; numeric-refactorized
  cholmod_factor *Lsimp = nullptr;  // simplicial clone; receives updowns
  cholmod_factor *Lsolve = nullptr; // factor holding all locks; solve target
  bool dualFactor = false;          // Lsuper is supernodal (AUTO's decision)
  bool simpCurrent = false;         // Lsimp matches Lsuper's current numerics
  double convert_acc = 0.0;
  Vector<int> Pinv; // original row -> factor-permuted row (cholmod_updown ordering)
  Vector<char> factored;
  Vector<char> coneFactored; // [lock-set cone] lock folded into the factor
  int updown_max_cols = 0;
#endif

  // Per-face stiffening weight for the injectivity pass (1 = unweighted M4).
  Vector<double> faceW;
  bool have_density = false;
  BuiltinAttr<float, ".remesh.v.density"> density;
  BuiltinAttr<float, ".remesh.f.theta"> theta;

  // When set, the base-RHS rebuild retargets every face to the nearest proper
  // rotation of its realized Jacobian instead of the rigid field angle. Off by
  // default (field-aligned); the ARAP untangle fallback below turns it on when
  // the field-aligned map folds too much. The rotation target sits beside
  // wherever the solver already is, so it relaxes folds without fighting the
  // locked seams — whereas the field angle is what folds the exactly-seamless map.
  // rot_max_dev caps how far the rotation target may sit from the nearest
  // field-aligned representative; QUARTER_PI = unclamped (legacy ARAP).
  bool rot_all = false;
  double rot_max_dev = QUARTER_PI;

  // Per-face segments of the base stiffness/RHS streams. Geometry + topology
  // are frozen for the whole call, so each face's triplet/RHS counts (and the
  // class each RHS entry feeds) never change; the layout mirrors
  // buildSeamlessSystem's emission order exactly.
  Vector<int> faceTripOfs, faceRhsOfs, rhsCls;
  Vector<double> buStream, bvStream;
  Vector<int> clsRhsOfs, clsRhsIdx;

  // Raw seamless-solve fold count; gates the ARAP untangle fallback.
  int initFolds = 0;

  ElimGraph elim;
};

} // namespace sculptcore::remesh::quantize_internal
