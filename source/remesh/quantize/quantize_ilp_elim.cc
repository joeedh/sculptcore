/** The exact elimination of the integer closure system of computeQuantization
 * (documentation/plans/quad-closure-elimination-2026-12-07-2330.md): per-fan
 * closure rows, side-to-branch merging, leaf trimming, the junction-graph
 * spanning trees and the per-component root relations. */

#include "remesh/quantize/quantize_ilp_internal.h"
#include "remesh/quantize/t_mesh.h"

#include "mesh/mesh.h"

#include "litestl/util/vector.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace sculptcore::remesh::quantize_internal {

namespace {

/** Returns the root of side s, accumulating the exponent with
 * t_s = i^exp t_root; compresses the path. */
int ufFind(Vector<int> &parent, Vector<int> &rel, int s, int &exp)
{
  int r = s, e = 0;
  while (parent[r] != r) {
    e += rel[r];
    r = parent[r];
  }
  // Second pass: point every node on the path straight at r.
  int c = s, ce = e;
  while (parent[c] != c) {
    int next = parent[c], ne = ce - rel[c];
    parent[c] = r;
    rel[c] = ce & 3;
    c = next;
    ce = ne;
  }
  exp = e & 3;
  return r;
}

} // namespace

void QuantizeSolver::buildElimination()
{
  Clock::time_point t0 = Clock::now();
  ElimGraph &E = elim;
  E = ElimGraph();
  const int vcap = int(m.v.capacity());
  const int nc = int(coneVert.size());
  E.vertKind.resize(vcap);
  E.vertRow.resize(vcap);
  Vector<int> vcorner, vncorner, coneOfVert;
  vcorner.resize(vcap);
  vncorner.resize(vcap);
  coneOfVert.resize(vcap);
  for (int i = 0; i < vcap; i++) {
    E.vertKind[i] = ELIM_NONE;
    E.vertRow[i] = -1;
    vcorner[i] = -1;
    vncorner[i] = 0;
    coneOfVert[i] = -1;
  }
  for (int f : m.f) {
    int c0 = m.l.c[m.f.l[f]], cc = c0;
    do {
      int v = m.c.v[cc];
      if (vcorner[v] < 0) {
        vcorner[v] = cc;
      }
      vncorner[v]++;
      cc = m.c.next[cc];
    } while (cc != c0);
  }
  for (int i = 0; i < nc; i++) {
    coneOfVert[coneVert[i]] = i;
  }
  // The gauge pin holds its class at the origin. A fan walked from a pinned
  // corner of a K != 0 vertex therefore has the row T(t) = 0, whether or not
  // the vertex is in the lock set.
  Vector<char> pinCls;
  Vector<int> pinCorner;
  pinCls.resize(sys.M);
  pinCorner.resize(vcap);
  for (int c = 0; c < sys.M; c++) {
    pinCls[c] = 0;
  }
  for (int i = 0; i < vcap; i++) {
    pinCorner[i] = -1;
  }
  for (int i = 0; i < int(sys.pinClass.size()); i++) {
    pinCls[sys.pinClass[i]] = 1;
  }
  for (int f : m.f) {
    int c0 = m.l.c[m.f.l[f]], cc = c0;
    do {
      const int cl = sys.cornerClass[cc];
      if (cl >= 0 && pinCls[cl] && pinCorner[m.c.v[cc]] < 0) {
        pinCorner[m.c.v[cc]] = cc;
      }
      cc = m.c.next[cc];
    } while (cc != c0);
  }
  E.coneRow.resize(nc);
  for (int i = 0; i < nc; i++) {
    E.coneRow[i] = -1;
  }

  // Rows per closed fan. A step forward across e (fa -> fb) maps
  // T -> i^-p T + t; a step back maps T -> i^p (T - t). The coefficient of a
  // side's t is its entry unit times the turns of every later step.
  E.rowOfs.append(0);
  Vector<int> stepSide, stepEntry, stepMult;
  for (int v : m.v) {
    const int c0 = pinCorner[v] >= 0 ? pinCorner[v] : vcorner[v];
    if (c0 < 0) {
      continue;
    }
    stepSide.clear();
    stepEntry.clear();
    stepMult.clear();
    char kind = ELIM_REGULAR;
    int c = c0, n = 0;
    while (true) {
      int e = m.c.e[c];
      int fa, fb;
      if (!interiorEdge(m, e, fa, fb)) {
        kind = ELIM_OPEN;
        break;
      }
      const int p = sys.periodEC[e];
      const bool fwd = m.l.f[m.c.l[c]] == fa;
      stepSide.append(g.sideOfEdge[e]);
      stepEntry.append(fwd ? 0 : p + 2);
      stepMult.append(fwd ? -p : p);
      int cn = m.c.next[m.c.radial_next[c]];
      if (m.c.v[cn] != v) {
        kind = ELIM_MISORIENT;
        break;
      }
      c = cn;
      n++;
      if (c == c0) {
        break;
      }
      if (n > 4096) {
        kind = ELIM_OPEN;
        break;
      }
    }
    int K = 0;
    if (kind == ELIM_REGULAR) {
      if (n != vncorner[v]) {
        kind = ELIM_MULTIFAN;
      } else {
        for (int j = 0; j < n; j++) {
          K += stepMult[j];
        }
        K &= 3;
        if (K != 0 && pinCorner[v] >= 0) {
          kind = ELIM_PINNED;
          stats.elim_pinned++;
          if (coneOfVert[v] >= 0) {
            E.pinnedCones.append(coneOfVert[v]);
          }
        } else if (K != 0) {
          kind = coneOfVert[v] >= 0 ? ELIM_CONE : ELIM_UNLOCKED;
        }
      }
    }
    E.vertKind[v] = kind;
    switch (kind) {
    case ELIM_OPEN:
      stats.elim_rowless_open++;
      continue;
    case ELIM_MISORIENT:
      stats.elim_rowless_misoriented++;
      continue;
    case ELIM_MULTIFAN:
      stats.elim_rowless_multifan++;
      continue;
    case ELIM_UNLOCKED:
      stats.elim_rowless_unlocked++;
      continue;
    default:
      break;
    }
    const int r = int(E.rowVert.size());
    E.vertRow[v] = r;
    E.rowVert.append(v);
    E.rowCorner.append(c0);
    E.rowK.append(K);
    E.rowCone.append(kind == ELIM_CONE ? coneOfVert[v] : -1);
    if (kind == ELIM_CONE) {
      E.coneRow[coneOfVert[v]] = r;
    }
    int suffix = 0;
    for (int j = n - 1; j >= 0; j--) {
      if (stepSide[j] >= 0) {
        E.rowSide.append(stepSide[j]);
        E.rowExp.append((suffix + stepEntry[j]) & 3);
      }
      suffix += stepMult[j];
    }
    E.rowOfs.append(int(E.rowSide.size()));
  }
  const int R = int(E.rowVert.size());
  stats.elim_rows = R;

  // Merge sides through 2-spoke regular fans: u1 t1 + u2 t2 = 0 gives
  // t2 = -u2^-1 u1 t1. A consistent union inside one set closes a chain loop;
  // an inconsistent one forces (1 - h) t = 0, so t = 0.
  Vector<int> parent, rel;
  Vector<char> zeroRoot, loopRoot;
  parent.resize(S);
  rel.resize(S);
  zeroRoot.resize(S);
  loopRoot.resize(S);
  for (int s = 0; s < S; s++) {
    parent[s] = s;
    rel[s] = 0;
    zeroRoot[s] = 0;
    loopRoot[s] = 0;
  }
  Vector<char> chainRow;
  chainRow.resize(R);
  for (int r = 0; r < R; r++) {
    chainRow[r] = E.rowCone[r] < 0 && E.rowOfs[r + 1] - E.rowOfs[r] == 2;
    if (!chainRow[r]) {
      continue;
    }
    const int k = E.rowOfs[r];
    const int s1 = E.rowSide[k], s2 = E.rowSide[k + 1];
    const int w = E.rowExp[k] - E.rowExp[k + 1] + 2; // t_s2 = i^w t_s1
    int a, b;
    int r1 = ufFind(parent, rel, s1, a), r2 = ufFind(parent, rel, s2, b);
    if (r1 == r2) {
      if (((w + a - b) & 3) != 0) {
        zeroRoot[r1] = 1;
      } else {
        loopRoot[r1] = 1;
      }
      continue;
    }
    parent[r2] = r1;
    rel[r2] = (w + a - b) & 3;
    zeroRoot[r1] |= zeroRoot[r2];
    loopRoot[r1] |= loopRoot[r2];
  }
  Vector<int> branchOfRoot;
  branchOfRoot.resize(S);
  for (int s = 0; s < S; s++) {
    branchOfRoot[s] = -1;
  }
  E.sideBranch.resize(S);
  E.sideExp.resize(S);
  Vector<char> branchZero;
  for (int s = 0; s < S; s++) {
    int ex;
    int rt = ufFind(parent, rel, s, ex);
    if (branchOfRoot[rt] < 0) {
      branchOfRoot[rt] = E.numBranches++;
      branchZero.append(zeroRoot[rt]);
      E.branchLoop.append(loopRoot[rt] && !zeroRoot[rt]);
    }
    E.sideBranch[s] = branchOfRoot[rt];
    E.sideExp[s] = ex;
  }
  const int B = E.numBranches;
  stats.elim_branches = B;

  // Junction-graph nodes: node 0 is the virtual root standing for every
  // row-less vertex; each non-chain row is a node.
  Vector<int> rowNode;
  rowNode.resize(R);
  E.nodeRow.append(-1);
  for (int r = 0; r < R; r++) {
    rowNode[r] = -1;
    if (!chainRow[r]) {
      rowNode[r] = int(E.nodeRow.size());
      E.nodeRow.append(r);
    }
  }
  const int NN = int(E.nodeRow.size());
  auto nodeOfVert = [&](int v) -> int {
    const char k = E.vertKind[v];
    if (k == ELIM_REGULAR || k == ELIM_CONE || k == ELIM_PINNED) {
      return rowNode[E.vertRow[v]];
    }
    return 0;
  };
  E.branchEnd0.resize(B);
  E.branchEnd1.resize(B);
  for (int b = 0; b < B; b++) {
    E.branchEnd0[b] = -1;
    E.branchEnd1[b] = -1;
  }
  bool bad = false;
  for (int s = 0; s < S && !bad; s++) {
    const int e = g.edge[s];
    const int b = E.sideBranch[s];
    for (int k = 0; k < 2; k++) {
      int nd = nodeOfVert(m.e.vs[e][k]);
      if (nd < 0) {
        continue; // interior chain vertex of the branch
      }
      if (E.branchEnd0[b] < 0) {
        E.branchEnd0[b] = nd;
      } else if (E.branchEnd1[b] < 0) {
        E.branchEnd1[b] = nd;
      } else {
        bad = true;
        break;
      }
    }
  }
  for (int b = 0; b < B && !bad; b++) {
    // A branch has two end incidences, or none when it is a chain loop.
    if ((E.branchEnd0[b] < 0) != (E.branchEnd1[b] < 0) ||
        (E.branchEnd0[b] < 0 && !E.branchLoop[b] && !branchZero[b]))
    {
      bad = true;
    }
  }

  // Per-node combined coefficient of each incident branch. The virtual root
  // has no row, so its entries carry zero coefficients (adjacency only).
  Vector<int> nodeDeg;
  nodeDeg.resize(NN);
  for (int nd = 0; nd < NN; nd++) {
    nodeDeg[nd] = 0;
  }
  Vector<int> tmpOfs;
  Vector<int> tmpBranch;
  Vector<GInt> tmpCoef;
  tmpOfs.append(0);
  for (int nd = 0; nd < NN && !bad; nd++) {
    const int base = int(tmpBranch.size());
    auto addEnd = [&](int b, GInt cf) {
      for (int q = base; q < int(tmpBranch.size()); q++) {
        if (tmpBranch[q] == b) {
          tmpCoef[q] = gadd(tmpCoef[q], cf);
          return;
        }
      }
      tmpBranch.append(b);
      tmpCoef.append(cf);
    };
    if (nd > 0) {
      const int r = E.nodeRow[nd];
      for (int k = E.rowOfs[r]; k < E.rowOfs[r + 1]; k++) {
        const int s = E.rowSide[k];
        addEnd(E.sideBranch[s], gunit(E.rowExp[k] + E.sideExp[s]));
      }
    }
    tmpOfs.append(int(tmpBranch.size()));
  }
  // The virtual root's ends come from the branch end table.
  Vector<int> rootEnds;
  for (int b = 0; b < B; b++) {
    if (E.branchEnd0[b] == 0 || E.branchEnd1[b] == 0) {
      rootEnds.append(b);
    }
  }
  for (int b = 0; b < B && !bad; b++) {
    if (!branchZero[b]) {
      if (E.branchEnd0[b] >= 0) {
        nodeDeg[E.branchEnd0[b]]++;
      }
      if (E.branchEnd1[b] >= 0) {
        nodeDeg[E.branchEnd1[b]]++;
      }
    }
  }
  auto nodeRegular = [&](int nd) { return nd > 0 && E.rowCone[E.nodeRow[nd]] < 0; };

  // Leaf trimming: a regular node with one live branch end forces it to zero.
  Vector<int> queue;
  for (int nd = 1; nd < NN && !bad; nd++) {
    if (nodeRegular(nd) && nodeDeg[nd] == 1) {
      queue.append(nd);
    }
  }
  for (int qi = 0; qi < int(queue.size()); qi++) {
    const int nd = queue[qi];
    if (nodeDeg[nd] != 1) {
      continue;
    }
    int live = -1;
    for (int q = tmpOfs[nd]; q < tmpOfs[nd + 1]; q++) {
      if (!branchZero[tmpBranch[q]]) {
        live = tmpBranch[q];
      }
    }
    if (live < 0) {
      continue;
    }
    branchZero[live] = 1;
    for (int k = 0; k < 2; k++) {
      int o = k == 0 ? E.branchEnd0[live] : E.branchEnd1[live];
      nodeDeg[o]--;
      if (o != nd && nodeRegular(o) && nodeDeg[o] == 1) {
        queue.append(o);
      }
    }
  }
  int nzero = 0;
  for (int b = 0; b < B; b++) {
    nzero += branchZero[b] ? 1 : 0;
  }
  stats.elim_branches_zero = nzero;

  // Live adjacency (CSR) in node order; the virtual root first.
  E.nodeOfs.append(0);
  for (int nd = 0; nd < NN && !bad; nd++) {
    if (nd == 0) {
      for (int b : rootEnds) {
        if (!branchZero[b]) {
          E.nodeBranch.append(b);
          E.nodeCoef.append(GInt{});
        }
      }
    } else {
      for (int q = tmpOfs[nd]; q < tmpOfs[nd + 1]; q++) {
        if (!branchZero[tmpBranch[q]]) {
          E.nodeBranch.append(tmpBranch[q]);
          E.nodeCoef.append(tmpCoef[q]);
        }
      }
    }
    E.nodeOfs.append(int(E.nodeBranch.size()));
  }
  for (int nd = 1; nd < NN; nd++) {
    stats.elim_junctions += (!bad && E.nodeOfs[nd + 1] > E.nodeOfs[nd]) ? 1 : 0;
  }

  // Spanning trees: from the virtual root first, then from each remaining node
  // that has a live branch or a cone term.
  E.treeParent.resize(NN);
  E.nodeComp.resize(NN);
  for (int nd = 0; nd < NN; nd++) {
    E.treeParent[nd] = -1;
    E.nodeComp[nd] = -1;
  }
  Vector<char> treeBranch;
  treeBranch.resize(B);
  for (int b = 0; b < B; b++) {
    treeBranch[b] = 0;
  }
  auto bfs = [&](int root) {
    const int comp = int(E.compRoot.size());
    E.compRoot.append(root);
    E.nodeComp[root] = comp;
    const int start = int(E.treeOrder.size());
    E.treeOrder.append(root);
    for (int qi = start; qi < int(E.treeOrder.size()); qi++) {
      const int u = E.treeOrder[qi];
      for (int q = E.nodeOfs[u]; q < E.nodeOfs[u + 1]; q++) {
        const int b = E.nodeBranch[q];
        const int w = E.branchEnd0[b] == u ? E.branchEnd1[b] : E.branchEnd0[b];
        if (w < 0 || w == u || E.nodeComp[w] >= 0) {
          continue;
        }
        E.nodeComp[w] = comp;
        E.treeParent[w] = b;
        treeBranch[b] = 1;
        E.treeOrder.append(w);
      }
    }
  };
  if (!bad) {
    if (E.nodeOfs[1] > E.nodeOfs[0]) {
      bfs(0);
    }
    for (int nd = 1; nd < NN; nd++) {
      const bool cone = E.rowCone[E.nodeRow[nd]] >= 0;
      if (E.nodeComp[nd] < 0 && (cone || E.nodeOfs[nd + 1] > E.nodeOfs[nd])) {
        bfs(nd);
      }
    }
  }

  // Free unknowns: every lock-set cone with a row, then every live branch off
  // the spanning trees.
  E.branchFree.resize(B);
  Vector<int> unknownOfCone, unknownOfBranch;
  unknownOfCone.resize(nc);
  unknownOfBranch.resize(B);
  for (int i = 0; i < nc; i++) {
    unknownOfCone[i] = -1;
    if (!bad && E.coneRow[i] >= 0) {
      unknownOfCone[i] = int(E.unknownCone.size());
      E.unknownCone.append(i);
      E.unknownBranch.append(-1);
    }
  }
  for (int b = 0; b < B; b++) {
    E.branchFree[b] = !bad && !branchZero[b] && !treeBranch[b];
    unknownOfBranch[b] = -1;
    if (E.branchFree[b]) {
      unknownOfBranch[b] = int(E.unknownCone.size());
      E.unknownCone.append(-1);
      E.unknownBranch.append(b);
    }
  }
  {
    int fc = 0, fb = 0;
    for (int u = 0; u < int(E.unknownCone.size()); u++) {
      fc += E.unknownCone[u] >= 0 ? 1 : 0;
      fb += E.unknownBranch[u] >= 0 ? 1 : 0;
    }
    stats.elim_free_cones = fc;
    stats.elim_free_branches = fb;
  }
  E.coneUnknown = unknownOfCone;
  E.branchUnknown = unknownOfBranch;
  E.sideBranch.resize(S);
  for (int s = 0; s < S; s++) {
    if (branchZero[E.sideBranch[s]]) {
      E.sideBranch[s] = -1;
    }
  }

  // Root relations by an adjoint pass: sens[b] is the coefficient a branch
  // carries in its component's root row once every tree branch between it and
  // the root is substituted.
  E.relOfs.append(0);
  Vector<GInt> sens, sensNode;
  sens.resize(B);
  sensNode.resize(NN);
  auto coneCoef = [&](int nd) -> GInt { return elimConeCoef(E.nodeRow[nd]); };
  auto coefAt = [&](int nd, int b) -> GInt {
    for (int q = E.nodeOfs[nd]; q < E.nodeOfs[nd + 1]; q++) {
      if (E.nodeBranch[q] == b) {
        return E.nodeCoef[q];
      }
    }
    return GInt{};
  };
  int ordStart = 0;
  for (int comp = 0; comp < int(E.compRoot.size()) && !bad; comp++) {
    int ordEnd = ordStart;
    while (ordEnd < int(E.treeOrder.size()) && E.nodeComp[E.treeOrder[ordEnd]] == comp) {
      ordEnd++;
    }
    const int rt = E.compRoot[comp];
    if (rt == 0) {
      ordStart = ordEnd;
      continue; // the virtual root has no row
    }
    for (int k = ordStart; k < ordEnd; k++) {
      int nd = E.treeOrder[k];
      sensNode[nd] = GInt{};
      for (int q = E.nodeOfs[nd]; q < E.nodeOfs[nd + 1]; q++) {
        sens[E.nodeBranch[q]] = GInt{};
      }
    }
    for (int q = E.nodeOfs[rt]; q < E.nodeOfs[rt + 1]; q++) {
      sens[E.nodeBranch[q]] = gadd(sens[E.nodeBranch[q]], E.nodeCoef[q]);
    }
    if (E.rowCone[E.nodeRow[rt]] >= 0) {
      sensNode[rt] = gneg(coneCoef(rt));
    }
    for (int k = ordStart + 1; k < ordEnd; k++) {
      const int nd = E.treeOrder[k];
      const int p = E.treeParent[nd];
      const GInt sp = sens[p];
      if (gzero(sp)) {
        continue;
      }
      // u_p t_p = -sum_{j != p} c_j t_j + c_n x_n, and u_p is a unit.
      const GInt up = coefAt(nd, p);
      if (!gunitp(up)) {
        bad = true;
        break;
      }
      const GInt w = gmul(sp, gunit(-gunitExp(up)));
      for (int q = E.nodeOfs[nd]; q < E.nodeOfs[nd + 1]; q++) {
        const int b = E.nodeBranch[q];
        if (b != p) {
          sens[b] = gadd(sens[b], gneg(gmul(w, E.nodeCoef[q])));
        }
      }
      if (E.rowCone[E.nodeRow[nd]] >= 0) {
        sensNode[nd] = gadd(sensNode[nd], gmul(w, coneCoef(nd)));
      }
    }
    // Collect the relation over the component's free unknowns.
    const int rs = int(E.relUnknown.size());
    for (int k = ordStart; k < ordEnd; k++) {
      const int nd = E.treeOrder[k];
      const int ci = E.rowCone[E.nodeRow[nd]];
      if (ci >= 0 && !gzero(sensNode[nd])) {
        E.relUnknown.append(unknownOfCone[ci]);
        E.relCoef.append(sensNode[nd]);
      }
      for (int q = E.nodeOfs[nd]; q < E.nodeOfs[nd + 1]; q++) {
        const int b = E.nodeBranch[q];
        if (E.branchFree[b] && !gzero(sens[b])) {
          bool seen = false;
          for (int t = rs; t < int(E.relUnknown.size()); t++) {
            seen |= E.relUnknown[t] == unknownOfBranch[b];
          }
          if (!seen) {
            E.relUnknown.append(unknownOfBranch[b]);
            E.relCoef.append(sens[b]);
          }
        }
      }
    }
    stats.elim_root_relations++;
    if (int(E.relUnknown.size()) == rs) {
      stats.elim_root_dependent++;
      ordStart = ordEnd;
      continue;
    }
    int kmin = 1 << 30;
    for (int t = rs; t < int(E.relUnknown.size()); t++) {
      kmin = std::min(kmin, gval11(E.relCoef[t]));
    }
    for (int t = rs; t < int(E.relUnknown.size()); t++) {
      E.relCoef[t] = gdiv11(E.relCoef[t], kmin);
    }
    // Default pivot: the first unit coefficient, a cone before a branch.
    int piv = -1;
    for (int pass = 0; pass < 2 && piv < 0; pass++) {
      for (int t = rs; t < int(E.relUnknown.size()) && piv < 0; t++) {
        const bool cone = E.unknownCone[E.relUnknown[t]] >= 0;
        if (gunitp(E.relCoef[t]) && (pass == 1 || cone)) {
          piv = E.relUnknown[t];
        }
      }
    }
    if (piv < 0) {
      bad = true; // dividing by the smallest (1 + i) power always leaves a unit
    }
    E.relPivot.append(piv);
    E.relDivPow.append(kmin);
    E.relOfs.append(int(E.relUnknown.size()));
    stats.elim_root_div_max = std::max(stats.elim_root_div_max, kmin);
    ordStart = ordEnd;
  }

  if (bad || params.test_elim_abort) {
    stats.elim_aborted = true;
  }
  E.built = !stats.elim_aborted;

  if (E.built && params.elim_selftest > 0) {
    uint64_t rng = 0x9E3779B97F4A7C15ull;
    auto next = [&]() {
      rng = rng * 6364136223846793005ull + 1442695040888963407ull;
      return int64_t((rng >> 33) % 11) - 5;
    };
    Vector<GInt> z, sideT;
    for (int trial = 0; trial < params.elim_selftest; trial++) {
      z.resize(int(E.unknownCone.size()));
      for (int u = 0; u < int(z.size()); u++) {
        z[u] = GInt{next(), next()};
      }
      if (!deriveElimination(z, sideT)) {
        stats.elim_selftest_failures++;
        continue;
      }
      stats.elim_selftest_failures += countElimRowViolations(z, sideT);
    }
  }
  stats.elim_ms += msSince(t0);
}

GInt QuantizeSolver::elimConeCoef(int r) const
{
  const int f0 = m.l.f[m.c.l[elim.rowCorner[r]]];
  return gmul(gadd(GInt{1, 0}, gneg(gunit(elim.rowK[r]))), gunit(sys.gauge[f0]));
}

bool QuantizeSolver::deriveElimination(Vector<GInt> &z,
                                       Vector<GInt> &sideT,
                                       bool pivots) const
{
  const ElimGraph &E = elim;
  constexpr int64_t kRange = int64_t(1) << 40;
  auto inRange = [&](GInt v) {
    return v.a > -kRange && v.a < kRange && v.b > -kRange && v.b < kRange;
  };
  // Pivots first: coef_p z_p = -sum_{u != p} coef_u z_u, with coef_p a unit.
  for (int rel = 0; pivots && rel + 1 < int(E.relOfs.size()); rel++) {
    const int p = E.relPivot[rel];
    GInt acc, cp;
    for (int t = E.relOfs[rel]; t < E.relOfs[rel + 1]; t++) {
      if (E.relUnknown[t] == p) {
        cp = E.relCoef[t];
      } else {
        acc = gadd(acc, gmul(E.relCoef[t], z[E.relUnknown[t]]));
      }
    }
    z[p] = gmul(gneg(acc), gunit(-gunitExp(cp)));
  }
  const int B = E.numBranches;
  Vector<GInt> tb;
  tb.resize(B);
  for (int b = 0; b < B; b++) {
    tb[b] = E.branchUnknown[b] >= 0 ? z[E.branchUnknown[b]] : GInt{};
  }
  // Leaf-up: u_p t_p = -sum_{j != p} c_j t_j + c_n x_n at each non-root node.
  for (int k = int(E.treeOrder.size()) - 1; k >= 0; k--) {
    const int nd = E.treeOrder[k];
    const int p = E.treeParent[nd];
    if (p < 0) {
      continue;
    }
    GInt acc, up;
    for (int q = E.nodeOfs[nd]; q < E.nodeOfs[nd + 1]; q++) {
      if (E.nodeBranch[q] == p) {
        up = E.nodeCoef[q];
      } else {
        acc = gadd(acc, gmul(E.nodeCoef[q], tb[E.nodeBranch[q]]));
      }
    }
    GInt rhs = gneg(acc);
    const int r = E.nodeRow[nd];
    const int ci = E.rowCone[r];
    if (ci >= 0) {
      rhs = gadd(rhs, gmul(elimConeCoef(r), z[E.coneUnknown[ci]]));
    }
    tb[p] = gmul(rhs, gunit(-gunitExp(up)));
    if (!inRange(tb[p])) {
      return false;
    }
  }
  sideT.resize(S);
  for (int s = 0; s < S; s++) {
    const int b = E.sideBranch[s];
    sideT[s] = b >= 0 ? gmul(gunit(E.sideExp[s]), tb[b]) : GInt{};
  }
  return true;
}

int QuantizeSolver::countElimRowViolations(const Vector<GInt> &z,
                                           const Vector<GInt> &sideT) const
{
  const ElimGraph &E = elim;
  int bad = 0;
  for (int r = 0; r + 1 < int(E.rowOfs.size()); r++) {
    GInt T;
    for (int k = E.rowOfs[r]; k < E.rowOfs[r + 1]; k++) {
      T = gadd(T, gmul(gunit(E.rowExp[k]), sideT[E.rowSide[k]]));
    }
    const int ci = E.rowCone[r];
    if (ci >= 0) {
      T = gadd(T, gneg(gmul(elimConeCoef(r), z[E.coneUnknown[ci]])));
    }
    bad += gzero(T) ? 0 : 1;
  }
  return bad;
}

void QuantizeSolver::checkElimRealized()
{
  const ElimGraph &E = elim;
  if (!E.built) {
    return;
  }
  double worst = 0.0;
  const int R = int(E.rowVert.size());
  for (int r = 0; r < R; r++) {
    const int v = E.rowVert[r];
    double Tx = 0.0, Ty = 0.0;
    for (int k = E.rowOfs[r]; k < E.rowOfs[r + 1]; k++) {
      const int s = E.rowSide[k];
      double t1x, t1y, t2x, t2y;
      realizedT(s, t1x, t1y, t2x, t2y);
      const bool first = m.c.v[m.e.c[g.edge[s]]] == v;
      double tx = first ? t1x : t2x, ty = first ? t1y : t2y;
      const GInt u = gunit(E.rowExp[k]);
      Tx += double(u.a) * tx - double(u.b) * ty;
      Ty += double(u.a) * ty + double(u.b) * tx;
    }
    const int ci = E.rowCone[r];
    if (ci >= 0) {
      const GInt cc = elimConeCoef(r);
      const int cl = coneCls[ci];
      const double xx = x[2 * cl + 0], xy = x[2 * cl + 1];
      Tx -= double(cc.a) * xx - double(cc.b) * xy;
      Ty -= double(cc.a) * xy + double(cc.b) * xx;
    }
    worst = std::fmax(worst, std::sqrt(Tx * Tx + Ty * Ty));
  }
  stats.elim_row_check = worst;
}

void QuantizeSolver::checkElimInteger()
{
  const ElimGraph &E = elim;
  if (!E.built) {
    return;
  }
  const int R = int(E.rowVert.size());
  int bad = 0, badCone = 0;
  Vector<int> ids;
  for (int r = 0; r < R; r++) {
    GInt T;
    for (int k = E.rowOfs[r]; k < E.rowOfs[r + 1]; k++) {
      const int s = E.rowSide[k];
      const GInt t = {int64_t(std::llround(g.t_int[s][0])),
                      int64_t(std::llround(g.t_int[s][1]))};
      T = gadd(T, gmul(gunit(E.rowExp[k]), t));
    }
    const int ci = E.rowCone[r];
    if (ci < 0) {
      if (!gzero(T)) {
        bad++;
        if (ids.size() < 16) {
          ids.append(E.rowVert[r]);
        }
      }
      continue;
    }
    const GInt cc = elimConeCoef(r);
    bool ok;
    if (coneLocked[ci]) {
      const GInt k = {int64_t(std::llround(coneK[ci][0])),
                      int64_t(std::llround(coneK[ci][1]))};
      const GInt d = gadd(T, gneg(gmul(cc, k)));
      ok = gzero(d);
    } else {
      // An integer position exists iff (1 - i^K) divides T.
      ok = gzero(T) || gval11(T) >= gval11(cc);
    }
    badCone += ok ? 0 : 1;
  }
  stats.closure_rows_violated = bad;
  stats.cone_row_violations = badCone;
  stats.elim_closure_exact = bad == 0 && badCone == 0;
  // Cone rows fail whenever a cone is off Z^2, which unlocked GREEDY runs
  // expect; only a regular row marks a dislocation.
  if (bad > 0) {
    std::printf("[quantize_elim] closure rows violated: %d regular, %d cone; verts",
                bad,
                badCone);
    for (int i = 0; i < int(ids.size()); i++) {
      std::printf(" %d", ids[i]);
    }
    std::printf("\n");
  }
}

void QuantizeSolver::roundEliminated()
{
  ElimGraph &E = elim;
  const double tau = params.confidence_radius;
  stats.iters = 0;
  const double snap_assemble = assemble_acc, snap_refactor = refactor_acc,
               snap_updown = updown_acc, snap_backsolve = backsolve_acc;
  Clock::time_point t_phase = Clock::now();
  if (S == 0 || !all_solved) {
    stats.rounding_ms = msSince(t_phase);
    return;
  }
  const int U = int(E.unknownCone.size());
  const int B = E.numBranches;
  const int NN = int(E.nodeRow.size());
  const int nrel = int(E.relOfs.size()) - 1;
  const int ncomp = int(E.compRoot.size());

  // Sides per branch (CSR); a branch's value is read through its first side.
  Vector<int> bOfs, bSides;
  bOfs.resize(B + 1);
  for (int b = 0; b <= B; b++) {
    bOfs[b] = 0;
  }
  for (int s = 0; s < S; s++) {
    if (E.sideBranch[s] >= 0) {
      bOfs[E.sideBranch[s] + 1]++;
    }
  }
  for (int b = 0; b < B; b++) {
    bOfs[b + 1] += bOfs[b];
  }
  bSides.resize(bOfs[B]);
  {
    Vector<int> fill;
    fill.resize(B);
    for (int b = 0; b < B; b++) {
      fill[b] = 0;
    }
    for (int s = 0; s < S; s++) {
      const int b = E.sideBranch[s];
      if (b >= 0) {
        bSides[bOfs[b] + fill[b]++] = s;
      }
    }
  }
  Vector<int> rowNodeOf, treeChild;
  rowNodeOf.resize(int(E.rowVert.size()));
  for (int r = 0; r < int(rowNodeOf.size()); r++) {
    rowNodeOf[r] = -1;
  }
  for (int nd = 1; nd < NN; nd++) {
    rowNodeOf[E.nodeRow[nd]] = nd;
  }
  treeChild.resize(B);
  for (int b = 0; b < B; b++) {
    treeChild[b] = -1;
  }
  for (int nd = 0; nd < NN; nd++) {
    if (E.treeParent[nd] >= 0) {
      treeChild[E.treeParent[nd]] = nd;
    }
  }

  // Per unknown: its component (for the halving cap), relation and whether
  // its relation coefficient is a unit.
  Vector<int> compOf, relOf;
  Vector<char> relUnit, rounded;
  compOf.resize(U);
  relOf.resize(U);
  relUnit.resize(U);
  rounded.resize(U);
  for (int u = 0; u < U; u++) {
    relOf[u] = -1;
    relUnit[u] = 0;
    rounded[u] = 0;
    int nd = -1;
    if (E.unknownCone[u] >= 0) {
      nd = rowNodeOf[E.coneRow[E.unknownCone[u]]];
    } else {
      nd = E.branchEnd0[E.unknownBranch[u]];
    }
    compOf[u] = nd >= 0 ? E.nodeComp[nd] : ncomp;
  }
  Vector<int> remUnit;
  remUnit.resize(std::max(nrel, 0));
  for (int rel = 0; rel < nrel; rel++) {
    remUnit[rel] = 0;
    for (int t = E.relOfs[rel]; t < E.relOfs[rel + 1]; t++) {
      const int u = E.relUnknown[t];
      relOf[u] = rel;
      relUnit[u] = gunitp(E.relCoef[t]);
      remUnit[rel] += relUnit[u];
    }
  }

  auto value = [&](int u, double &vx, double &vy) {
    if (E.unknownCone[u] >= 0) {
      const int cl = coneCls[E.unknownCone[u]];
      vx = x[2 * cl + 0];
      vy = x[2 * cl + 1];
      return;
    }
    const int b = E.unknownBranch[u];
    const int s = bSides[bOfs[b]];
    double ax, ay;
    sideAvg(s, ax, ay);
    // t_b = i^-e t_s.
    const GInt w = gunit(-E.sideExp[s]);
    vx = double(w.a) * ax - double(w.b) * ay;
    vy = double(w.a) * ay + double(w.b) * ax;
  };

  BuiltinAttr<short, ".remesh.v.cone_lock", AttrFlag::TEMP> state;
  state.ensure(m.v.attrs);
  Vector<GInt> z, sideT;
  z.resize(U);
  for (int u = 0; u < U; u++) {
    z[u] = GInt{};
  }
  Vector<int> newSides, newCones;
  auto lockCone = [&](int i, GInt k, double shift) {
    coneLocked[i] = 1;
    coneK[i] = float2(float(k.a), float(k.b));
    state[coneVert[i]] = CONE_LOCKED;
    stats.cones_locked++;
    stats.cone_shift_sum += shift;
    stats.cone_shift_max = std::fmax(stats.cone_shift_max, shift);
    newCones.append(i);
  };
  auto lockSide = [&](int s, GInt t) {
    if (fixed[s]) {
      return;
    }
    g.t_int[s] = float2(float(t.a), float(t.b));
    fixed[s] = 1;
    newSides.append(s);
  };
  auto lockUnknown = [&](int u, GInt k, double shift) {
    z[u] = k;
    rounded[u] = 1;
    if (E.unknownCone[u] >= 0) {
      lockCone(E.unknownCone[u], k, shift);
      return;
    }
    const int b = E.unknownBranch[u];
    for (int q = bOfs[b]; q < bOfs[b + 1]; q++) {
      lockSide(bSides[q], gmul(gunit(E.sideExp[bSides[q]]), k));
    }
  };
  // Sides of a trimmed branch are zero in every integer solution.
  for (int s = 0; s < S; s++) {
    if (E.sideBranch[s] < 0) {
      lockSide(s, GInt{});
    }
  }
  // The pin already holds a pinned lock-set cone on Z^2; a second pin at
  // coneK on its first-corner class would fight it.
  for (int i : E.pinnedCones) {
    state[coneVert[i]] = CONE_LOCKED;
    stats.cones_locked++;
  }

  // Locks the sides of every tree branch whose subtree has no unrounded
  // unknown left, at the integers the rounded ones derive.
  Vector<int> pend;
  pend.resize(NN);
  auto lockReady = [&]() {
    for (int nd = 0; nd < NN; nd++) {
      pend[nd] = 0;
    }
    for (int u = 0; u < U; u++) {
      if (rounded[u]) {
        continue;
      }
      if (E.unknownCone[u] >= 0) {
        pend[rowNodeOf[E.coneRow[E.unknownCone[u]]]]++;
      } else {
        const int b = E.unknownBranch[u];
        if (E.branchEnd0[b] >= 0) {
          pend[E.branchEnd0[b]]++;
          pend[E.branchEnd1[b]]++;
        }
      }
    }
    for (int k = int(E.treeOrder.size()) - 1; k >= 0; k--) {
      const int nd = E.treeOrder[k];
      const int p = E.treeParent[nd];
      if (p >= 0) {
        const int par = E.branchEnd0[p] == nd ? E.branchEnd1[p] : E.branchEnd0[p];
        pend[par] += pend[nd];
      }
    }
    bool any = false;
    for (int nd = 0; nd < NN && !any; nd++) {
      const int p = E.treeParent[nd];
      any = p >= 0 && pend[nd] == 0 && bOfs[p + 1] > bOfs[p] && !fixed[bSides[bOfs[p]]];
    }
    if (!any) {
      return true;
    }
    if (!deriveElimination(z, sideT, /*pivots=*/false)) {
      return false;
    }
    for (int nd = 0; nd < NN; nd++) {
      const int p = E.treeParent[nd];
      if (p < 0 || pend[nd] != 0) {
        continue;
      }
      for (int q = bOfs[p]; q < bOfs[p + 1]; q++) {
        const int s = bSides[q];
        if (fixed[s]) {
          continue;
        }
        double ax, ay;
        sideAvg(s, ax, ay);
        const double gx = ax - double(sideT[s].a), gy = ay - double(sideT[s].b);
        const double gap = std::sqrt(gx * gx + gy * gy);
        stats.elim_derived_gap_max = std::fmax(stats.elim_derived_gap_max, gap);
        stats.elim_derived_gap_sum += gap;
        stats.elim_derived_sides++;
        lockSide(s, sideT[s]);
      }
    }
    return true;
  };

  const bool greedy = params.rounding == RoundingStrategy::GREEDY;
  struct Cand {
    double d;
    int u;
    GInt k;
  };
  std::vector<Cand> cands;
  Vector<int> compRem, compTake;
  compRem.resize(ncomp + 1);
  compTake.resize(ncomp + 1);
  bool ok = true;
  for (int iter = 1; ok; iter++) {
    cands.clear();
    for (int c = 0; c <= ncomp; c++) {
      compRem[c] = 0;
      compTake[c] = 0;
    }
    for (int u = 0; u < U; u++) {
      if (rounded[u] || (relUnit[u] && remUnit[relOf[u]] == 1)) {
        continue; // rounded, or the reserved pivot of its relation
      }
      double vx, vy;
      value(u, vx, vy);
      const double kx = std::round(vx), ky = std::round(vy);
      cands.push_back({std::sqrt((vx - kx) * (vx - kx) + (vy - ky) * (vy - ky)),
                       u,
                       GInt{int64_t(kx), int64_t(ky)}});
      compRem[compOf[u]]++;
    }
    if (cands.empty()) {
      break;
    }
    std::sort(cands.begin(), cands.end(), [](const Cand &a, const Cand &b) {
      return a.d != b.d ? a.d < b.d : a.u < b.u;
    });
    int picked = 0;
    for (const Cand &cd : cands) {
      const int u = cd.u, c = compOf[u];
      if (greedy) {
        if (picked > 0 && cd.d > tau) {
          break;
        }
        if (compTake[c] >= std::max(1, compRem[c] / 2)) {
          continue;
        }
      }
      if (relUnit[u] && remUnit[relOf[u]] == 1) {
        continue; // an earlier pick this round left u as the last unit
      }
      if (relUnit[u]) {
        remUnit[relOf[u]]--;
      }
      lockUnknown(u, cd.k, cd.d);
      compTake[c]++;
      picked++;
    }
    stats.iters = iter;
    ok = lockReady();
    if (!ok || !greedy) {
      break;
    }
    if (!solveRound(newSides, &newCones)) {
      all_solved = false;
      break;
    }
    newSides.clear();
    newCones.clear();
    if (params.elim_selftest > 0) {
      // The incremental paths must agree with a refactor holding every lock.
      const Eigen::VectorXd xi = x;
      all_solved &= solveAll(true);
      stats.elim_solve_check =
          std::fmax(stats.elim_solve_check, (x - xi).cwiseAbs().maxCoeff());
      xIsLocal = false;
    }
    if (progressDue()) {
      std::printf("[quantize_progress] phase=elim_round iter=%d updowns=%d refactors=%d "
                  "gs_rounds=%d elapsed=%.1fs\n",
                  iter,
                  stats.updowns,
                  stats.full_refactors,
                  stats.gs_rounds,
                  msSince(t_total) / 1000.0);
    }
  }

  // Each relation's last unit unknown is its pivot: derived, then locked.
  if (ok) {
    for (int rel = 0; rel < nrel; rel++) {
      int piv = -1, left = 0;
      for (int t = E.relOfs[rel]; t < E.relOfs[rel + 1]; t++) {
        if (!rounded[E.relUnknown[t]]) {
          piv = E.relUnknown[t];
          left++;
        }
      }
      if (left != 1 || !relUnit[piv]) {
        ok = false;
        break;
      }
      E.relPivot[rel] = piv;
    }
  }
  if (ok) {
    ok = deriveElimination(z, sideT, /*pivots=*/true);
  }
  if (ok) {
    for (int rel = 0; rel < nrel; rel++) {
      const int u = E.relPivot[rel];
      double vx, vy;
      value(u, vx, vy);
      const double gx = vx - double(z[u].a), gy = vy - double(z[u].b);
      const double gap = std::sqrt(gx * gx + gy * gy);
      stats.elim_pivot_gap_max = std::fmax(stats.elim_pivot_gap_max, gap);
      lockUnknown(u, z[u], gap);
    }
    for (int s = 0; s < S; s++) {
      lockSide(s, sideT[s]);
    }
    E.z = z;
  } else {
    // Unreachable unless the elimination is inconsistent: round what is left
    // so the map stays usable, and report it.
    stats.elim_aborted = true;
    for (int s = 0; s < S; s++) {
      double ax, ay;
      sideAvg(s, ax, ay);
      lockSide(s, GInt{int64_t(std::round(ax)), int64_t(std::round(ay))});
    }
  }
  if (params.use_local_gs) {
    for (int i = 0; i < int(newSides.size()); i++) {
      appendLockToSystem(newSides[i]);
    }
    for (int i = 0; i < int(newCones.size()); i++) {
      appendConeLockToSystem(newCones[i]);
    }
  }
  if (all_solved && (newSides.size() > 0 || newCones.size() > 0 || xIsLocal || !greedy)) {
    all_solved &= solveAll(!greedy);
    xIsLocal = false;
  }
  stats.cone_lock_coincident = countCoincidentLocks();
  stats.rounding_ms = msSince(t_phase);
  stats.round_assemble_ms = assemble_acc - snap_assemble;
  stats.round_refactor_ms = refactor_acc - snap_refactor;
  stats.round_updown_ms = updown_acc - snap_updown;
  stats.round_backsolve_ms = backsolve_acc - snap_backsolve;
}

bool QuantizeSolver::applyElimMove(
    int u, GInt du, int v, GInt dv, Vector<GInt> &zt, Vector<GInt> &sideT)
{
  const ElimGraph &E = elim;
  zt = E.z;
  zt[u] = gadd(zt[u], du);
  if (v >= 0) {
    zt[v] = gadd(zt[v], dv);
  }
  if (!deriveElimination(zt, sideT, /*pivots=*/true)) {
    return false;
  }
  for (int s = 0; s < S; s++) {
    g.t_int[s] = float2(float(sideT[s].a), float(sideT[s].b));
  }
  for (int k = 0; k < int(E.unknownCone.size()); k++) {
    const int ci = E.unknownCone[k];
    if (ci >= 0) {
      coneK[ci] = float2(float(zt[k].a), float(zt[k].b));
    }
  }
  return true;
}

} // namespace sculptcore::remesh::quantize_internal
