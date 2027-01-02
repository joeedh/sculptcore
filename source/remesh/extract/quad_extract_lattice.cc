/** Lattice stages of the quad extractor: clips the gauged chart against the
 * integer grid lines into a welded node pool, stitches cut-edge ports, contracts
 * port chains into grid arcs, builds the CCW rotation system and walks it to emit
 * one quad per grid cell. */

#include "remesh/extract/quad_extract_internal.h"

#include "mesh/mesh.h"

#include "litestl/math/vector.h"
#include "litestl/util/alloc.h"
#include "litestl/util/vector.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <utility>
#include <vector>

namespace sculptcore::remesh::extract_internal {

void clipGridLines(QuadExtractCtx &ctx)
{
  Mesh &m = ctx.m;
  const Vector<float2> &guv = ctx.guv;
  const double tol = ctx.tol;
  const double invcell = ctx.invcell;
  Vector<float3> &gvpos = ctx.gvpos;
  Vector<char> &nodeLat = ctx.nodeLat;
  Vector<float3> &gvnrm = ctx.gvnrm;
  Vector<Seg> &segs = ctx.segs;
  Vector<BInc> &bincs = ctx.bincs;

  // ---- node pool: integer lattice points (grid vertices) and iso-line/edge
  // crossing "ports" (contracted away later), welded by 3D position. A node is
  // `lattice` iff both its (u,v) are integer. weld accumulates the incident face
  // normal (rotation-system basis) and OR-s the lattice flag on a hit. ----
  std::unordered_map<int64_t, std::vector<int>> hash;
  auto keyOf = [](int a, int b, int c) -> int64_t {
    return (int64_t(a) * 73856093) ^ (int64_t(b) * 19349663) ^ (int64_t(c) * 83492791);
  };
  auto weld = [&](float3 p, bool lattice, float3 fn) -> int {
    int ix = int(std::floor(p[0] * invcell));
    int iy = int(std::floor(p[1] * invcell));
    int iz = int(std::floor(p[2] * invcell));
    for (int dx = -1; dx <= 1; dx++)
      for (int dy = -1; dy <= 1; dy++)
        for (int dz = -1; dz <= 1; dz++) {
          auto it = hash.find(keyOf(ix + dx, iy + dy, iz + dz));
          if (it == hash.end())
            continue;
          for (int gv : it->second)
            if (len3(sub3(gvpos[gv], p)) <= tol) {
              if (lattice)
                nodeLat[gv] = 1;
              gvnrm[gv] = float3(
                  gvnrm[gv][0] + fn[0], gvnrm[gv][1] + fn[1], gvnrm[gv][2] + fn[2]);
              return gv;
            }
        }
    int id = int(gvpos.size());
    gvpos.append(p);
    nodeLat.append(lattice ? 1 : 0);
    gvnrm.append(fn);
    hash[keyOf(ix, iy, iz)].push_back(id);
    return id;
  };

  // ---- per-triangle grid-line clip → nodes + segments + edge-port incidences ----
  // guv is stored as float2; its ulp at the larger |uv| magnitudes (~1e2) is
  // ~2e-5, so integer tests must sit above float precision, not at 1e-6.
  const double epsLine = 1e-4; // |corner - grid line| treated as on the line
  const double epsLat = 1e-4;  // |x - round(x)| treated as integer
  const double epsSeg = 1e-9;

  // Clip the single grid line {coord[axis]==val} to triangle f, emit its nodes
  // (two boundary endpoints + interior integer lattice points) joined in order.
  // Endpoints strictly interior to a mesh edge are recorded for the cut stitch.
  auto processLine = [&](int f,
                         const int c[3],
                         const float2 P[3],
                         const float3 X[3],
                         float3 fn,
                         int axis,
                         int val) {
    int fixc = axis, frec = 1 - axis;
    double fd[3];
    for (int k = 0; k < 3; k++)
      fd[k] = double(P[k][fixc]) - val;
    double crF[4]; // free coord of a boundary meeting point
    int crE[4];    // triangle-edge (corner) index, -1 at a vertex
    double crT[4]; // parameter along that edge
    int ncr = 0;
    bool edgeOn = false;
    int eolE = -1;
    for (int e = 0; e < 3; e++) {
      int a = e, b = (e + 1) % 3;
      double fa = fd[a], fb = fd[b];
      bool aon = std::fabs(fa) < epsLine, bon = std::fabs(fb) < epsLine;
      if (aon && bon) {
        edgeOn = true;
        eolE = e;
      } else if (aon) {
        crF[ncr] = P[a][frec];
        crE[ncr] = -1;
        crT[ncr] = 0;
        ncr++;
      } else if (bon) { /* counted as the next edge's `aon` */
      } else if (fa * fb < 0) {
        double te = fa / (fa - fb);
        crF[ncr] = P[a][frec] + te * (P[b][frec] - P[a][frec]);
        crE[ncr] = e;
        crT[ncr] = te;
        ncr++;
      }
    }
    double loF, hiF, loT, hiT;
    int loE, hiE;
    if (edgeOn) {
      int a = eolE, b = (eolE + 1) % 3;
      loF = std::min<double>(P[a][frec], P[b][frec]);
      hiF = std::max<double>(P[a][frec], P[b][frec]);
      loE = hiE = -1;
      loT = hiT = 0;
    } else {
      if (ncr != 2)
        return;
      int lo = crF[0] <= crF[1] ? 0 : 1, hi = 1 - lo;
      loF = crF[lo];
      loE = crE[lo];
      loT = crT[lo];
      hiF = crF[hi];
      hiE = crE[hi];
      hiT = crT[hi];
      if (hiF - loF < epsSeg)
        return;
    }
    struct Nd {
      double fr, t;
      int edge;
      bool endpoint;
    };
    Nd nds[256];
    int nn = 0;
    nds[nn++] = Nd{loF, loT, loE, true};
    int j0 = int(std::ceil(loF - epsLat)), j1 = int(std::floor(hiF + epsLat));
    for (int j = j0; j <= j1 && nn < 255; j++) {
      double fr = double(j);
      if (fr <= loF + epsLat || fr >= hiF - epsLat)
        continue; // already an endpoint
      nds[nn++] = Nd{fr, 0, -1, false};
    }
    nds[nn++] = Nd{hiF, hiT, hiE, true};
    int prev = -1;
    for (int t = 0; t < nn; t++) {
      float2 q = axis == 0 ? float2(float(val), float(nds[t].fr))
                           : float2(float(nds[t].fr), float(val));
      double bu, bv, bw;
      if (!baryOf(P, q, bu, bv, bw)) {
        prev = -1;
        continue;
      }
      float3 pos = bary3(X[0], X[1], X[2], bu, bv, bw);
      int id = weld(pos, nearInt(nds[t].fr, epsLat), fn);
      if (nds[t].endpoint && nds[t].edge >= 0) {
        int e = m.c.e[c[nds[t].edge]];
        int va = m.c.v[c[nds[t].edge]];
        double tc = nds[t].t;
        if (m.e.vs[e][0] != va)
          tc = 1.0 - tc; // canonical: e.vs[0] -> e.vs[1]
        if (tc > 1e-4 && tc < 1.0 - 1e-4)
          bincs.append(BInc{e, f, tc, id});
      }
      if (prev >= 0 && prev != id)
        segs.append(Seg{prev, id});
      prev = id;
    }
  };

  ctx.faceSkip.resize(int(m.f.capacity()));
  for (int i = 0; i < ctx.faceSkip.size(); i++)
    ctx.faceSkip[i] = SKIP_NONE;
  for (int f : m.f) {
    int c[3];
    float2 P[3];
    float3 X[3];
    getTri(m, guv, f, c, P, X);
    // Skip folded (inverted-uv) faces: M4 leaves the chart non-injective in
    // singularity 1-rings, so clipping them yields garbage; the even-gon holes
    // this leaves around each cone are closed by the cap pass below.
    {
      double a = (double(P[1][0]) - P[0][0]) * (double(P[2][1]) - P[0][1]) -
                 (double(P[2][0]) - P[0][0]) * (double(P[1][1]) - P[0][1]);
      if (a <= 1e-9) {
        ctx.faceSkip[f] = a < -1e-9 ? SKIP_FOLD : SKIP_DEGENERATE;
        continue;
      }
    }
    float3 fn = cross3(sub3(X[1], X[0]), sub3(X[2], X[0]));
    double umin = std::min({P[0][0], P[1][0], P[2][0]});
    double umax = std::max({P[0][0], P[1][0], P[2][0]});
    double vmin = std::min({P[0][1], P[1][1], P[2][1]});
    double vmax = std::max({P[0][1], P[1][1], P[2][1]});
    // Span guard: a well-scaled triangle spans O(1) integer cells (|grad u|~1/t,
    // physical size ~t). An over-scaled face (huge but positive uv area, e.g. a
    // cone branch point the negative-area fold test misses) would rasterize across
    // thousands of grid lines and explode the output; skip it (the cap pass closes
    // the hole). Backstop against upstream over-scale, not a correctness fix.
    const int kMaxSpan = 64;
    if (umax - umin > kMaxSpan || vmax - vmin > kMaxSpan) {
      ctx.faceSkip[f] = SKIP_SPAN;
      continue;
    }
    for (int i = int(std::ceil(umin - epsLat)); i <= int(std::floor(umax + epsLat)); i++)
      processLine(f, c, P, X, fn, 0, i);
    for (int j = int(std::ceil(vmin - epsLat)); j <= int(std::floor(vmax + epsLat)); j++)
      processLine(f, c, P, X, fn, 1, j);
  }
}

void buildArcGraph(QuadExtractCtx &ctx)
{
  ExtractStats &stats = ctx.stats;
  const int NG = ctx.NG;
  const Vector<float3> &gvpos = ctx.gvpos;
  Vector<char> &nodeLat = ctx.nodeLat;
  Vector<float3> &gvnrm = ctx.gvnrm;
  const Vector<Seg> &segs = ctx.segs;
  const Vector<BInc> &bincs = ctx.bincs;
  Vector<Arc> &arcs = ctx.arcs;
  Vector<Vector<int>> &gvArcs = ctx.gvArcs;
  Vector<int> &posInRing = ctx.posInRing;
  Vector<int> &twin = ctx.twin;

  // ---- union duplicate ports on each interior mesh edge (cut-edge stitch) ----
  // Non-cut edges already 3D-welded (identity transition); cut edges differ by the
  // realized non-integer transition, so their two faces' ports land a residual
  // apart. Pair the two faces' ports by parameter order along the edge and union —
  // a single-edge, accumulation-free stitch that survives folds near singularities.
  Vector<int> uf;
  uf.resize(NG);
  for (int i = 0; i < NG; i++)
    uf[i] = i;
  auto find = [&](int a) {
    while (uf[a] != a) {
      uf[a] = uf[uf[a]];
      a = uf[a];
    }
    return a;
  };
  auto uni = [&](int a, int b) {
    a = find(a);
    b = find(b);
    if (a != b)
      uf[a] = b;
  };
  {
    std::unordered_map<int, std::vector<int>> edgeBincs;
    for (int i = 0; i < int(bincs.size()); i++)
      edgeBincs[bincs[i].e].push_back(i);
    auto byT = [&](int x, int y) { return bincs[x].t < bincs[y].t; };
    for (auto &kv : edgeBincs) {
      auto &list = kv.second;
      int fA = -1, fB = -1;
      for (int idx : list) {
        int f = bincs[idx].f;
        if (fA < 0 || f == fA)
          fA = f;
        else if (fB < 0)
          fB = f;
      }
      if (fB < 0)
        continue; // boundary edge: a single face, nothing to stitch
      std::vector<int> la, lb;
      for (int idx : list)
        (bincs[idx].f == fA ? la : lb).push_back(idx);
      std::sort(la.begin(), la.end(), byT);
      std::sort(lb.begin(), lb.end(), byT);
      if (la.size() == lb.size()) {
        for (size_t k = 0; k < la.size(); k++)
          uni(bincs[la[k]].node, bincs[lb[k]].node);
      } else {
        std::vector<int> &s = la.size() < lb.size() ? la : lb;
        std::vector<int> &big = la.size() < lb.size() ? lb : la;
        for (int x : s) {
          double bt = 1e300;
          int by = -1;
          for (int y : big) {
            double dd = std::fabs(bincs[y].t - bincs[x].t);
            if (dd < bt) {
              bt = dd;
              by = y;
            }
          }
          if (by >= 0)
            uni(bincs[x].node, bincs[by].node);
        }
      }
    }
  }

  // Collapse the unioned lattice flag + normal onto roots.
  for (int i = 0; i < NG; i++) {
    int r = find(i);
    if (r == i)
      continue;
    if (nodeLat[i])
      nodeLat[r] = 1;
    gvnrm[r] = float3(
        gvnrm[r][0] + gvnrm[i][0], gvnrm[r][1] + gvnrm[i][1], gvnrm[r][2] + gvnrm[i][2]);
  }
  int latCount = 0;
  for (int i = 0; i < NG; i++)
    if (find(i) == i && nodeLat[i])
      latCount++;
  stats.num_grid_verts = latCount;

  // ---- adjacency over union roots ----
  Vector<Vector<int>> adj;
  adj.resize(NG);
  for (int s = 0; s < int(segs.size()); s++) {
    int a = find(segs[s].a), b = find(segs[s].b);
    if (a == b)
      continue;
    bool dup = false;
    for (int x : adj[a])
      if (x == b) {
        dup = true;
        break;
      }
    if (dup)
      continue;
    adj[a].append(b);
    adj[b].append(a);
  }

  // ---- contract port chains into grid arcs (lattice root -> lattice root) ----
  gvArcs.resize(NG);
  auto addArc = [&](int g, int h, float3 tan) {
    for (int ai : gvArcs[g]) {
      if (arcs[ai].h != h)
        continue;
      float3 t2 = arcs[ai].tan;
      double dp =
          double(t2[0]) * tan[0] + double(t2[1]) * tan[1] + double(t2[2]) * tan[2];
      double l1 = len3(tan), l2 = len3(t2);
      if (l1 > 0 && l2 > 0 && dp / (l1 * l2) > 0.9)
        return; // duplicate ray
    }
    int id = int(arcs.size());
    arcs.append(Arc{g, h, tan});
    gvArcs[g].append(id);
  };

  for (int g = 0; g < NG; g++) {
    if (find(g) != g || !nodeLat[g])
      continue;
    for (int n0 : adj[g]) {
      int prev = g, cur = n0, guard = 0;
      while (!nodeLat[cur]) {
        if (int(adj[cur].size()) != 2) {
          cur = -1;
          break;
        }
        int nx = adj[cur][0] == prev ? adj[cur][1] : adj[cur][0];
        prev = cur;
        cur = nx;
        if (++guard > 100000) {
          cur = -1;
          break;
        }
      }
      if (cur < 0) {
        stats.open_arcs++;
        continue;
      }
      if (cur == g)
        continue;
      addArc(g, cur, norm3(sub3(gvpos[n0], gvpos[g])));
    }
  }
  stats.num_arcs = int(arcs.size());

  // (per-grid-vertex normals were accumulated during welding and collapsed onto
  // union roots, above.)

  // ---- sort each gv's arcs CCW in its tangent plane (rotation system) ----
  for (int g = 0; g < NG; g++) {
    auto &al = gvArcs[g];
    if (al.size() < 2)
      continue;
    float3 N = norm3(gvnrm[g]);
    float3 t0 = arcs[al[0]].tan;
    // Project the first incident tangent into the gv tangent plane for the basis.
    double tn = double(t0[0]) * N[0] + double(t0[1]) * N[1] + double(t0[2]) * N[2];
    float3 T = norm3(float3(
        float(t0[0] - tn * N[0]), float(t0[1] - tn * N[1]), float(t0[2] - tn * N[2])));
    if (len3(T) < 1e-12)
      T = norm3(cross3(N, float3(1, 0, 0)));
    float3 B = norm3(cross3(N, T));
    std::vector<std::pair<double, int>> order;
    order.reserve(al.size());
    for (int ai : al) {
      float3 t = arcs[ai].tan;
      double x = double(t[0]) * T[0] + double(t[1]) * T[1] + double(t[2]) * T[2];
      double y = double(t[0]) * B[0] + double(t[1]) * B[1] + double(t[2]) * B[2];
      order.push_back({std::atan2(y, x), ai});
    }
    std::sort(order.begin(),
              order.end(),
              [](const std::pair<double, int> &a, const std::pair<double, int> &b) {
                return a.first < b.first;
              });
    for (int k = 0; k < int(al.size()); k++)
      al[k] = order[k].second;
  }

  // ---- twin + position-in-ring ----
  posInRing.resize(int(arcs.size()));
  for (int g = 0; g < NG; g++)
    for (int p = 0; p < int(gvArcs[g].size()); p++)
      posInRing[gvArcs[g][p]] = p;
  twin.resize(int(arcs.size()));
  for (int a = 0; a < int(arcs.size()); a++) {
    twin[a] = -1;
    int g = arcs[a].g, h = arcs[a].h;
    for (int b : gvArcs[h])
      if (arcs[b].h == g) {
        twin[a] = b;
        break;
      }
  }
}

void walkCells(QuadExtractCtx &ctx)
{
  ExtractStats &stats = ctx.stats;
  const int NG = ctx.NG;
  const Vector<float3> &gvpos = ctx.gvpos;
  const Vector<Arc> &arcs = ctx.arcs;
  Vector<Vector<int>> &gvArcs = ctx.gvArcs;
  const Vector<int> &posInRing = ctx.posInRing;
  const Vector<int> &twin = ctx.twin;

  auto nextHE = [&](int a) -> int {
    int t = twin[a];
    if (t < 0)
      return -1;
    auto &ring = gvArcs[arcs[a].h];
    return ring[(posInRing[t] + 1) % int(ring.size())];
  };

  // ---- walk the rotation system → one quad per grid cell ----
  Mesh *out = litestl::alloc::New<Mesh>("Mesh QuadExtract");
  ctx.out = out;
  Vector<int> gvOut;
  gvOut.resize(NG);
  for (int g = 0; g < NG; g++)
    gvOut[g] = -1;
  Vector<char> used;
  used.resize(int(arcs.size()));
  for (int a = 0; a < int(arcs.size()); a++)
    used[a] = 0;

  for (int a0 = 0; a0 < int(arcs.size()); a0++) {
    if (used[a0])
      continue;
    int seq[8];
    int n = 0, a = a0;
    bool ok = true;
    while (n < 8) {
      used[a] = 1;
      seq[n++] = arcs[a].g;
      int nx = nextHE(a);
      if (nx < 0) {
        ok = false;
        break;
      }
      if (nx == a0)
        break;
      a = nx;
    }
    if (!ok || n != 4) {
      stats.nonquad_cells++;
      continue;
    }
    Vector<int> vs;
    for (int t = 0; t < 4; t++) {
      int g = seq[t];
      if (gvOut[g] < 0)
        gvOut[g] = out->make_vertex(gvpos[g]);
      vs.append(gvOut[g]);
    }
    // The walk goes around a cell clockwise as seen from the input's outside.
    std::reverse(vs.data(), vs.data() + vs.size());
    out->make_face(vs);
    stats.num_quads++;
  }

  out->recalc_normals();
}

} // namespace sculptcore::remesh::extract_internal
