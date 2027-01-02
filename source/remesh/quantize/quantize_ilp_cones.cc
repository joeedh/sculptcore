/** The cone stages of computeQuantization: classifying vertices into the cone
 * lock set and locking those cones to Z^2 before side rounding
 * (documentation/plans/quad-cone-lattice-2026-12-06-1158.md). */

#include "remesh/quantize/quantize_ilp_internal.h"
#include "remesh/quantize/t_mesh.h"

#include "mesh/attribute_builtin.h"
#include "mesh/mesh.h"

#include "litestl/util/string.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <queue>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace sculptcore::remesh::quantize_internal {

namespace {

double latticeDist(double px, double py, double &kx, double &ky)
{
  kx = std::round(px);
  ky = std::round(py);
  return std::sqrt((px - kx) * (px - kx) + (py - ky) * (py - ky));
}

// CCW rotation of (px, py) by k quarter turns.
void rotQ(int k, double &px, double &py)
{
  k = ((k % 4) + 4) % 4;
  for (int i = 0; i < k; i++) {
    double t = px;
    px = -py;
    py = t;
  }
}

} // namespace

int QuantizeSolver::countCoincidentLocks() const
{
  Vector<int> coneOf;
  coneOf.resize(int(m.v.capacity()));
  for (int i = 0; i < int(coneOf.size()); i++) {
    coneOf[i] = -1;
  }
  for (int i = 0; i < int(coneVert.size()); i++) {
    if (coneLocked[i]) {
      coneOf[coneVert[i]] = i;
    }
  }
  auto cx = [&](int c, int k) { return x[2 * sys.cornerClass[c] + k]; };
  std::unordered_set<uint64_t> pairs;
  auto test = [&](int vi, int vj, double dx, double dy) {
    if (vj == vi || coneOf[vj] < 0 || std::fmax(std::fabs(dx), std::fabs(dy)) > 1.0 + 1e-4) {
      return;
    }
    uint64_t a = uint64_t(std::min(vi, vj)), b = uint64_t(std::max(vi, vj));
    pairs.insert((a << 32) | b);
  };
  // Crossing edge e out of face fc turns chart differences by -p (fc == fa) or +p.
  auto crossTurn = [&](int e, int fc, int &rot) {
    int fa, fb;
    if (!interiorEdge(m, e, fa, fb)) {
      return false;
    }
    rot += fc == fa ? -sys.periodEC[e] : sys.periodEC[e];
    return true;
  };
  for (int i = 0; i < int(coneVert.size()); i++) {
    if (!coneLocked[i]) {
      continue;
    }
    const int vi = coneVert[i];
    for (int q = coneCornerOfs[i]; q < coneCornerOfs[i + 1]; q++) {
      // In the chart of the face of corner ci: the neighbour k and its offset.
      const int ci = coneCorners[q], ck = m.c.next[ci], vk = m.c.v[ck];
      const double kx = cx(ck, 0) - cx(ci, 0), ky = cx(ck, 1) - cx(ci, 1);
      test(vi, vk, kx, ky);
      // Walk k's fan both ways from ck; rot turns a difference in the current
      // chart into one in the chart of ci.
      bool closedFan = false;
      for (int dir = 0; dir < 2 && !closedFan; dir++) {
        int c = ck, rot = 0;
        for (int guard = 0; guard < 4096; guard++) {
          double dx = cx(m.c.next[c], 0) - cx(c, 0), dy = cx(m.c.next[c], 1) - cx(c, 1);
          rotQ(-rot, dx, dy);
          test(vi, m.c.v[m.c.next[c]], kx + dx, ky + dy);
          int fc = m.l.f[m.c.l[c]];
          int e = dir == 0 ? m.c.e[c] : m.c.e[m.c.prev[c]];
          if (!crossTurn(e, fc, rot)) {
            break;
          }
          c = dir == 0 ? m.c.next[m.c.radial_next[c]] : m.c.radial_next[m.c.prev[c]];
          if (c == ck) {
            closedFan = true;
            break;
          }
        }
      }
    }
  }
  return int(pairs.size());
}

void QuantizeSolver::findNearCones(double reach, std::vector<ConePair> &out) const
{
  out.clear();
  std::unordered_map<int, int> coneOf;
  for (int i = 0; i < int(coneVert.size()); i++) {
    coneOf[coneVert[i]] = i;
  }
  // A face reached by the flood: corner c lies at (ox, oy) from the cone, and rot
  // turns the face's chart into the cone's. via is c's corner in the parent face.
  struct Node {
    int c, rot, parent, via;
    double ox, oy;
  };
  std::vector<Node> nodes;
  std::unordered_set<int> visited, paired;
  auto offsetTo = [&](const Node &nd, int c, double &px, double &py) {
    const int from = sys.cornerClass[nd.c], to = sys.cornerClass[c];
    px = x[2 * to + 0] - x[2 * from + 0];
    py = x[2 * to + 1] - x[2 * from + 1];
    rotQ(nd.rot + sys.gauge[m.l.f[m.c.l[nd.c]]], px, py);
    px += nd.ox;
    py += nd.oy;
  };
  for (int i = 0; i < int(coneVert.size()); i++) {
    nodes.clear();
    visited.clear();
    paired.clear();
    using Item = std::pair<double, int>;
    std::priority_queue<Item, std::vector<Item>, std::greater<Item>> queue;
    const int c0 = coneCorners[coneCornerOfs[i]];
    nodes.push_back({c0, 0, -1, -1, 0.0, 0.0});
    queue.push({0.0, 0});
    while (!queue.empty()) {
      const int ni = queue.top().second;
      queue.pop();
      const Node nd = nodes[ni];
      if (!visited.insert(m.l.f[m.c.l[nd.c]]).second) {
        continue;
      }
      int c = nd.c;
      do {
        double px, py;
        offsetTo(nd, c, px, py);
        const auto it = coneOf.find(m.c.v[c]);
        if (it != coneOf.end() && it->second > i && std::hypot(px, py) <= reach &&
            paired.insert(it->second).second)
        {
          ConePair pair{i, it->second, {}};
          for (int k = ni, to = c; k >= 0; to = nodes[k].via, k = nodes[k].parent) {
            const int from = nodes[k].c;
            pair.steps.push_back({sys.cornerClass[from],
                                  sys.cornerClass[to],
                                  nodes[k].rot + sys.gauge[m.l.f[m.c.l[from]]]});
          }
          out.push_back(std::move(pair));
        }
        const int e = m.c.e[c], cn = m.c.radial_next[c], via = m.c.next[c];
        int fa, fb;
        if (interiorEdge(m, e, fa, fb) && !visited.count(m.l.f[m.c.l[cn]])) {
          double qx, qy;
          offsetTo(nd, via, qx, qy);
          const double d = std::fmin(std::hypot(px, py), std::hypot(qx, qy));
          if (d <= reach) {
            const int per = sys.periodEC[e];
            const int rot = nd.rot + (fa == m.l.f[m.c.l[c]] ? per : -per);
            nodes.push_back({cn, rot, ni, via, qx, qy});
            queue.push({d, int(nodes.size()) - 1});
          }
        }
        c = m.c.next[c];
      } while (c != nd.c);
    }
  }
}

void QuantizeSolver::classifyCones()
{
  coneVert.clear();
  coneCls.clear();
  coneCornerOfs.clear();
  coneCorners.clear();
  coneCornerOfs.append(0);
  BuiltinAttr<short, ".remesh.v.cone_lock", AttrFlag::TEMP> state;
  state.ensure(m.v.attrs);
  for (int v : m.v) {
    state[v] = CONE_NONE;
  }
  const bool hasPole =
      m.v.attrs.has(AttrType::SHORT, litestl::util::string(".remesh.v.pole_index"));
  BuiltinAttr<short, ".remesh.v.pole_index"> pole;
  if (hasPole) {
    pole.ensure(m.v.attrs);
  }

  // The corner each vertex is first reached through in ascending face order, so
  // a cone's pinned class comes from its lowest-index face.
  Vector<int> vcorner;
  vcorner.resize(int(m.v.capacity()));
  for (int i = 0; i < int(vcorner.size()); i++) {
    vcorner[i] = -1;
  }
  for (int f : m.f) {
    int c0 = m.l.c[m.f.l[f]], cc = c0;
    do {
      if (vcorner[m.c.v[cc]] < 0) {
        vcorner[m.c.v[cc]] = cc;
      }
      cc = m.c.next[cc];
    } while (cc != c0);
  }

  for (int v : m.v) {
    int c = vcorner[v];
    if (c < 0) {
      continue;
    }
    int pi = hasPole ? int(pole[v]) : 0;
    int K;
    float2 T;
    if (!vertexHolonomy(m, c, sys.periodEC, nullptr, K, T)) {
      if (pi != 0) {
        state[v] = CONE_OPEN;
        stats.cones_open++;
      }
      continue;
    }
    // K = +-1 always locks; K = 2 locks the valence-6 cone (index -2), and the
    // valence-2 one (+2) only on request, since the extractor has no doublets.
    bool lock = K == 1 || K == 3 || (K == 2 && (pi == -2 || (pi == 2 && params.cone_lock_plus2)));
    if (lock) {
      state[v] = CONE_UNLOCKED;
      coneVert.append(v);
      coneCls.append(sys.cornerClass[c]);
      int cc = c;
      do {
        coneCorners.append(cc);
        cc = m.c.next[m.c.radial_next[cc]];
      } while (cc != c);
      coneCornerOfs.append(int(coneCorners.size()));
      stats.cones_lockset++;
    } else if (K != 0 || pi != 0) {
      state[v] = CONE_OUTSIDE;
      stats.cones_outside++;
    }
  }
  const int nc = int(coneVert.size());
  coneLocked.resize(nc);
  coneK.resize(nc);
  for (int i = 0; i < nc; i++) {
    coneLocked[i] = 0;
    coneK[i] = float2(0.0f, 0.0f);
  }
#ifndef WASM
  coneFactored.resize(nc);
  for (int i = 0; i < nc; i++) {
    coneFactored[i] = 0;
  }
#endif
}

double QuantizeSolver::coneResidual(const double *xv) const
{
  const double *xp = xv ? xv : x.data();
  double r = 0.0;
  for (int i = 0; i < int(coneVert.size()); i++) {
    if (!coneLocked[i]) {
      continue;
    }
    for (int k = coneCornerOfs[i]; k < coneCornerOfs[i + 1]; k++) {
      int cl = sys.cornerClass[coneCorners[k]];
      double kx, ky;
      r = std::fmax(r, latticeDist(xp[2 * cl + 0], xp[2 * cl + 1], kx, ky));
    }
  }
  return r;
}

void QuantizeSolver::measureConeGap()
{
  double sum = 0.0;
  stats.cone_gap_n = 0;
  stats.cone_gap_over_quarter = 0;
  stats.cone_gap_max = 0.0;
  for (int i = 0; i < int(coneVert.size()); i++) {
    const int cl = coneCls[i];
    double kx, ky;
    const double d = latticeDist(x[2 * cl + 0], x[2 * cl + 1], kx, ky);
    stats.cone_gap_n++;
    stats.cone_gap_over_quarter += d > 0.25 ? 1 : 0;
    stats.cone_gap_max = std::fmax(stats.cone_gap_max, d);
    sum += d;
  }
  stats.cone_gap_mean = stats.cone_gap_n > 0 ? sum / stats.cone_gap_n : 0.0;
}

void QuantizeSolver::lockCones()
{
  Clock::time_point t_phase = Clock::now();
  const int nc = int(coneVert.size());
  // Under elimination the cones are rounded with the other free unknowns; an
  // aborted elimination falls back to these locks whatever cone_lattice says.
  const bool elimOn = params.eliminate && elim.built;
  const bool latticeOn = params.cone_lattice || (params.eliminate && !elim.built);
  if (elimOn || !latticeOn || params.rounding != RoundingStrategy::GREEDY ||
      !all_solved || nc == 0)
  {
    stats.lock_cones_ms = msSince(t_phase);
    return;
  }

  // Components of the solve: faces joined across interior edges (cut edges
  // included, since the seam penalty couples their classes). A component is
  // closed when it has no boundary or non-manifold edge.
  Vector<int> uf;
  uf.resize(int(m.f.capacity()));
  for (int i = 0; i < int(uf.size()); i++) {
    uf[i] = i;
  }
  auto find = [&](int a) {
    while (uf[a] != a) {
      uf[a] = uf[uf[a]];
      a = uf[a];
    }
    return a;
  };
  Vector<char> openEdgeFace;
  openEdgeFace.resize(int(m.f.capacity()));
  for (int i = 0; i < int(openEdgeFace.size()); i++) {
    openEdgeFace[i] = 0;
  }
  for (int e : m.e) {
    int fa, fb;
    if (interiorEdge(m, e, fa, fb)) {
      int ra = find(fa), rb = find(fb);
      if (ra != rb) {
        uf[ra] = rb;
      }
    } else if (m.e.c[e] != ELEM_NONE) {
      int c0 = m.e.c[e], cc = c0;
      do {
        openEdgeFace[m.l.f[m.c.l[cc]]] = 1;
        cc = m.c.radial_next[cc];
      } while (cc != c0);
    }
  }
  Vector<char> compOpen;
  compOpen.resize(int(m.f.capacity()));
  for (int i = 0; i < int(compOpen.size()); i++) {
    compOpen[i] = 0;
  }
  for (int f : m.f) {
    if (openEdgeFace[f]) {
      compOpen[find(f)] = 1;
    }
  }
  Vector<int> coneComp;
  Vector<char> conePM1;
  coneComp.resize(nc);
  conePM1.resize(nc);
  BuiltinAttr<short, ".remesh.v.pole_index"> pole;
  const bool hasPole =
      m.v.attrs.has(AttrType::SHORT, litestl::util::string(".remesh.v.pole_index"));
  if (hasPole) {
    pole.ensure(m.v.attrs);
  }
  for (int i = 0; i < nc; i++) {
    coneComp[i] = find(m.l.f[m.c.l[coneCorners[coneCornerOfs[i]]]]);
    int K;
    float2 T;
    vertexHolonomy(m, coneCorners[coneCornerOfs[i]], sys.periodEC, nullptr, K, T);
    conePM1[i] = (K == 1 || K == 3) ? 1 : 0;
  }
  // Cones grouped by component, in vertex order.
  Vector<int> order;
  order.resize(nc);
  for (int i = 0; i < nc; i++) {
    order[i] = i;
  }
  std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
    return coneComp[a] < coneComp[b];
  });

  BuiltinAttr<short, ".remesh.v.cone_lock", AttrFlag::TEMP> state;
  state.ensure(m.v.attrs);
  struct Cand {
    double d;
    int v, i;
  };
  std::vector<Cand> cands;
  Vector<int> batch;
  auto lockOne = [&](int i) {
    int cl = coneCls[i];
    double kx, ky;
    double d = latticeDist(x[2 * cl + 0], x[2 * cl + 1], kx, ky);
    coneLocked[i] = 1;
    state[coneVert[i]] = CONE_LOCKED;
    coneK[i] = float2(float(kx), float(ky));
    stats.cones_locked++;
    stats.cone_shift_sum += d;
    stats.cone_shift_max = std::fmax(stats.cone_shift_max, d);
  };

  // Halving batches: each component locks up to half its remaining cones, most
  // confident first.
  while (all_solved) {
    batch.clear();
    for (int a = 0; a < nc;) {
      int b = a;
      while (b < nc && coneComp[order[b]] == coneComp[order[a]]) {
        b++;
      }
      const bool closed = !compOpen[coneComp[order[a]]];
      cands.clear();
      int remPM1 = 0;
      for (int k = a; k < b; k++) {
        int i = order[k];
        if (coneLocked[i]) {
          continue;
        }
        int cl = coneCls[i];
        double kx, ky;
        cands.push_back({latticeDist(x[2 * cl + 0], x[2 * cl + 1], kx, ky), coneVert[i], i});
        remPM1 += conePM1[i];
      }
      const int rem = int(cands.size());
      std::sort(cands.begin(), cands.end(), [](const Cand &p, const Cand &q) {
        return p.d != q.d ? p.d < q.d : p.v < q.v;
      });
      // A closed component keeps its last +-1 cone for the forced lock, or, with
      // no +-1 cone left, its last cone of any kind (reported unforced).
      int take = std::max(1, rem / 2);
      if (closed && remPM1 == 0) {
        take = std::min(take, rem - 1);
      }
      int taken = 0, pm1Taken = 0;
      for (int k = 0; k < rem && taken < take; k++) {
        int i = cands[k].i;
        if (closed && conePM1[i] && pm1Taken + 1 >= remPM1) {
          continue;
        }
        batch.append(i);
        pm1Taken += conePM1[i];
        taken++;
      }
      a = b;
    }
    if (batch.size() == 0) {
      break;
    }
    for (int i : batch) {
      lockOne(i);
    }
    stats.cone_lock_batches++;
    all_solved &= solveAll(true);
  }

  // Forced locks: on a closed component the last +-1 cone now sits on Z^2 (up to
  // solver precision); lock it there. A component without one stays unforced.
  bool forced = false;
  for (int a = 0; a < nc;) {
    int b = a;
    while (b < nc && coneComp[order[b]] == coneComp[order[a]]) {
      b++;
    }
    for (int k = a; k < b; k++) {
      int i = order[k];
      if (coneLocked[i]) {
        continue;
      }
      if (conePM1[i]) {
        lockOne(i);
        forced = true;
      } else {
        stats.cone_lock_unforced++;
      }
    }
    a = b;
  }
  if (forced && all_solved) {
    stats.cone_lock_batches++;
    all_solved &= solveAll(true);
  }
  stats.cone_lock_coincident = countCoincidentLocks();
  stats.lock_cones_ms = msSince(t_phase);
}

} // namespace sculptcore::remesh::quantize_internal
