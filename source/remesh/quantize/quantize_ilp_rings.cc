/** Finds grid lines of the current map that come back beside their own start, for
 * QuantizeParams::ring_stretch. Such a line closes into a ring of quads when its
 * sideways miss is zero, and winds around the shape like a screw thread when it
 * is not. */

#include "remesh/quantize/quantize_ilp_internal.h"

#include "mesh/mesh.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <unordered_map>
#include <vector>

namespace sculptcore::remesh::quantize_internal {

namespace {

// Sideways reach of the start segment a returning line is tested against, cells.
constexpr double kReach = 6.0;
constexpr double kMaxLen = 400.0; // longest line followed, cells
constexpr int kMaxSteps = 20000;
constexpr int kSeedFaces = 4000;

struct P2 {
  double x, y;
};

P2 turn(int k, P2 p)
{
  double rx, ry;
  mv(rotM(k), p.x, p.y, rx, ry);
  return {rx, ry};
}

/** An edge crossing of a traced line; fwd when it goes from the edge's fa to fb. */
struct Crossing {
  int e;
  bool fwd;
};

} // namespace

int QuantizeSolver::traceRings(Vector<RingRow> &out)
{
  out.clear();
  int traced = 0;
  auto cornerUV = [&](int c, int f) {
    const int cl = sys.cornerClass[c];
    return turn(sys.gauge[f], {x[2 * cl + 0], x[2 * cl + 1]});
  };
  auto isTri = [&](int f) {
    const int c0 = m.l.c[m.f.l[f]];
    return m.c.next[m.c.next[m.c.next[c0]]] == c0;
  };
  // Advances (f, p) along d inside f. Sets len to the run inside the face and, when
  // it is not cut short by maxLen, crosses into the next face. Returns false at a
  // border, a folded face or a non-triangle.
  auto step = [&](int &f,
                  P2 &p,
                  P2 &d,
                  double maxLen,
                  double &len,
                  Crossing &cr,
                  bool &crossed,
                  int skipE) {
    crossed = false;
    if (!isTri(f)) {
      return false;
    }
    int c = m.l.c[m.f.l[f]], bc = -1;
    double bt = 1e300, bs = 0.0;
    for (int k = 0; k < 3; k++, c = m.c.next[c]) {
      const P2 a = cornerUV(c, f), b = cornerUV(m.c.next[c], f);
      const double ex = b.x - a.x, ey = b.y - a.y;
      const double den = d.x * ey - d.y * ex;
      // Leaving a counter-clockwise face crosses its edges left to right.
      if (den <= 1e-14 || m.c.e[c] == skipE) {
        continue;
      }
      const double t = ((a.x - p.x) * ey - (a.y - p.y) * ex) / den;
      const double s = ((a.x - p.x) * d.y - (a.y - p.y) * d.x) / den;
      if (t < bt) {
        bt = t;
        bs = s;
        bc = c;
      }
    }
    if (bc < 0 || bs < -1e-3 || bs > 1.0 + 1e-3) {
      return false;
    }
    bt = std::fmax(bt, 0.0);
    if (bt >= maxLen) {
      len = maxLen;
      p = {p.x + maxLen * d.x, p.y + maxLen * d.y};
      return true;
    }
    len = bt;
    int fa, fb;
    const int e = m.c.e[bc];
    if (!interiorEdge(m, e, fa, fb)) {
      return false;
    }
    const bool fwd = fa == f;
    const int fn = fwd ? fb : fa, cn = m.c.radial_next[bc];
    const P2 b = cornerUV(cn, fn), a = cornerUV(m.c.next[cn], fn);
    const double s = std::clamp(bs, 0.0, 1.0);
    p = {a.x + s * (b.x - a.x), a.y + s * (b.y - a.y)};
    d = turn(fwd ? -sys.periodEC[e] : sys.periodEC[e], d);
    f = fn;
    cr = {e, fwd};
    crossed = true;
    return true;
  };

  struct Seg {
    P2 p, d; // start and heading of the sideways line inside the face
    double s0, len;
    int ncross; // crossings of the sideways line before this face
    bool neg;   // on the side of negative misses
  };
  const int stride = std::max(1, FN / kSeedFaces);
  std::unordered_map<int, std::vector<Seg>> near;
  std::vector<Crossing> side[2], path;
  for (int i = 0; i < FN; i += stride) {
    const int f0 = faceIds[i];
    if (!isTri(f0)) {
      continue;
    }
    P2 c0 = {0, 0};
    for (int k = 0, c = m.l.c[m.f.l[f0]]; k < 3; k++, c = m.c.next[c]) {
      const P2 a = cornerUV(c, f0);
      c0 = {c0.x + a.x / 3.0, c0.y + a.y / 3.0};
    }
    for (int h = 0; h < 2; h++) {
      const P2 d0 = turn(h, {1, 0}), n0 = turn(h + 1, {1, 0});
      near.clear();
      for (int sd = 0; sd < 2; sd++) {
        side[sd].clear();
        int f = f0, skip = -1;
        P2 p = c0, d = sd ? P2{-n0.x, -n0.y} : n0;
        double s = 0.0;
        for (int g2 = 0; g2 < 400 && s < kReach; g2++) {
          const P2 ps = p, ds = d;
          const int fs = f;
          double len;
          Crossing cr;
          bool crossed;
          if (!step(f, p, d, kReach - s, len, cr, crossed, skip)) {
            break;
          }
          near[fs].push_back({ps, ds, sd ? -s : s, len, int(side[sd].size()), sd == 1});
          s += len;
          if (!crossed) {
            break;
          }
          side[sd].push_back(cr);
          skip = cr.e;
        }
      }
      path.clear();
      int f = f0, skip = -1;
      P2 p = c0, d = d0;
      double run = 0.0;
      const Seg *hit = nullptr;
      for (int g2 = 0; g2 < kMaxSteps && run < kMaxLen && !hit; g2++) {
        const P2 ps = p, ds = d;
        const int fs = f;
        double len;
        Crossing cr;
        bool crossed;
        if (!step(f, p, d, 1e30, len, cr, crossed, skip) || !crossed) {
          break;
        }
        auto it = near.find(fs);
        if (it != near.end() && run + len > 1.0) {
          for (const Seg &sg : it->second) {
            const double den = ds.x * sg.d.y - ds.y * sg.d.x;
            if ((sg.neg ? -den : den) < 0.5) { // another heading
              continue;
            }
            const double qx = sg.p.x - ps.x, qy = sg.p.y - ps.y;
            const double t = (qx * sg.d.y - qy * sg.d.x) / den;
            const double u = (qx * ds.y - qy * ds.x) / den;
            if (t < 0 || t > len || u < 0 || u > sg.len || run + t < 1.0) {
              continue;
            }
            hit = &sg;
            run += t;
            break;
          }
          if (hit) {
            break;
          }
        }
        run += len;
        path.push_back(cr);
        skip = cr.e;
      }
      traced++;
      if (!hit) {
        continue;
      }
      // Close the loop along the sideways line, back to the start.
      const auto closeWith = [&](const std::vector<Crossing> &sd, int n) {
        for (int k = n - 1; k >= 0; k--) {
          path.push_back({sd[k].e, !sd[k].fwd});
        }
      };
      closeWith(side[hit->neg ? 1 : 0], hit->ncross);
      // Compose T backwards: each crossing's translation turns by the rotations after it.
      std::map<int, double> row;
      int r = 0;
      for (int k = int(path.size()) - 1; k >= 0; k--) {
        const int e = path[k].e, per = sys.periodEC[e], s = g.sideOfEdge[e];
        const int rr = path[k].fwd ? r : r + per;
        if (s >= 0) {
          const double sg = path[k].fwd ? 1.0 : -1.0; // of n0 . T
          const P2 w = turn(-rr, n0);                 // n0^T R(rr)
          const M2 &A = Aop[s], &B = Bop[s];
          row[2 * g.clb[s] + 0] += sg * (w.x * B.a + w.y * B.c);
          row[2 * g.clb[s] + 1] += sg * (w.x * B.b + w.y * B.d);
          row[2 * g.cla[s] + 0] -= sg * (w.x * A.a + w.y * A.c);
          row[2 * g.cla[s] + 1] -= sg * (w.x * A.b + w.y * A.d);
        }
        r = path[k].fwd ? r - per : r + per;
      }
      if (((r % 4) + 4) % 4 != 0) {
        continue; // comes back with another heading: not a ring
      }
      RingRow rr;
      for (const auto &kv : row) {
        if (std::fabs(kv.second) > 1e-9) {
          rr.idx.push_back(kv.first);
          rr.coef.push_back(kv.second);
          rr.miss += kv.second * x[kv.first];
        }
      }
      rr.len = run;
      out.append(rr);
    }
  }
  return traced;
}

} // namespace sculptcore::remesh::quantize_internal
