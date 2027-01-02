/** Per-face geometry for computeQuantization: realized gradients and Jacobians
 * of the current solution, the weighted base-system rebuild used by the ARAP and
 * injectivity passes, and the per-side realized translations. */

#include "remesh/quantize/quantize_ilp_internal.h"

#include "litestl/math/vector.h"
#include "litestl/util/vector.h"

#include <algorithm>
#include <cmath>

namespace sculptcore::remesh::quantize_internal {

// Area-weighted gauged gradient (grad u, grad v) of the current solution x on f.
bool QuantizeSolver::faceGradX(int f, double &gux, double &guy, double &gvx, double &gvy)
{
  Vector<int> cs;
  int c0 = m.l.c[m.f.l[f]], cc = c0;
  do {
    cs.append(cc);
    cc = m.c.next[cc];
  } while (cc != c0);
  int n = int(cs.size());
  if (n < 3) {
    return false;
  }
  float3 X = sys.FX[f], Y = sys.FY[f];
  float3 p0 = m.v.co[m.c.v[cs[0]]];
  Vector<float2> loc;
  for (int i = 0; i < n; i++) {
    float3 d = m.v.co[m.c.v[cs[i]]] - p0;
    loc.append(float2(d.dot(X), d.dot(Y)));
  }
  double Gux = 0, Guy = 0, Gvx = 0, Gvy = 0, totA = 0;
  for (int t = 1; t + 1 < n; t++) {
    int idx[3] = {0, t, t + 1};
    float2 q0 = loc[0], q1 = loc[t], q2 = loc[t + 1];
    double r1x = q1[0] - q0[0], r1y = q1[1] - q0[1];
    double r2x = q2[0] - q0[0], r2y = q2[1] - q0[1];
    double det = r1x * r2y - r1y * r2x;
    if (std::fabs(det) < 1e-20) {
      continue;
    }
    double area = 0.5 * std::fabs(det);
    double Gx[3] = {(r1y - r2y) / det, r2y / det, -r1y / det};
    double Gy[3] = {(r2x - r1x) / det, -r2x / det, r1x / det};
    double dux = 0, duy = 0, dvx = 0, dvy = 0;
    for (int a = 0; a < 3; a++) {
      int ca = sys.cornerClass[cs[idx[a]]];
      dux += Gx[a] * x[2 * ca + 0];
      duy += Gy[a] * x[2 * ca + 0];
      dvx += Gx[a] * x[2 * ca + 1];
      dvy += Gy[a] * x[2 * ca + 1];
    }
    Gux += area * dux;
    Guy += area * duy;
    Gvx += area * dvx;
    Gvy += area * dvy;
    totA += area;
  }
  if (totA <= 1e-20) {
    return false;
  }
  gux = Gux / totA;
  guy = Guy / totA;
  gvx = Gvx / totA;
  gvy = Gvy / totA;
  return true;
}

// Rebuild the class-space base stiffness + field RHS, scaling each face by
// faceW[f]. Identical to buildSeamlessSystem's assembly (so faceW==1 reproduces
// sys.baseTrips/bu/bv); heavily weighting a folded face pulls it toward its
// (det>0) field-aligned target. Because the target uses the gauge-consistent
// field angle it never fights the locked seams (unlike a free per-face rotation).
// matrixToo=false rebuilds only the RHS (ARAP: faceW == 1 and geometry static,
// so the stiffness stream is invariant there).
// Two passes: faces write their disjoint stream segments concurrently, then a
// per-class gather sums each class in ascending stream order — bitwise-identical
// to the serial face-order accumulation.
void QuantizeSolver::rebuildBase(bool matrixToo)
{
  if (matrixToo) {
    baseTripsW.resize(size_t(faceTripOfs[FN]));
  }
  forFaces(kBaseGrain, [&](int, int i0, int i1) {
    Vector<int> cs;
    Vector<float2> loc;
    for (int i = i0; i < i1; i++) {
      int f = faceIds[i];
      cs.clear();
      loc.clear();
      int c0 = m.l.c[m.f.l[f]], cc = c0;
      do {
        cs.append(cc);
        cc = m.c.next[cc];
      } while (cc != c0);
      int n = int(cs.size());
      if (n < 3) {
        continue;
      }
      float3 X = sys.FX[f], Y = sys.FY[f];
      float3 p0 = m.v.co[m.c.v[cs[0]]];
      for (int k = 0; k < n; k++) {
        float3 d = m.v.co[m.c.v[cs[k]]] - p0;
        loc.append(float2(d.dot(X), d.dot(Y)));
      }
      double mag = inv_len;
      if (have_density) {
        double davg = 0.0;
        for (int k = 0; k < n; k++) {
          davg += double(density[m.c.v[cs[k]]]);
        }
        davg /= double(n);
        mag = inv_len * std::sqrt(davg > 1e-12 ? davg : 1e-12);
      }
      float2 tgt_u, tgt_v;
      double gux, guy, gvx, gvy;
      if (rot_all && faceGradX(f, gux, guy, gvx, gvy)) {
        // Nearest proper rotation R to the realized gauged Jacobian
        // J=[[gux,guy],[gvx,gvy]]: angle=atan2(c-b,a+d), det(R)=+1.
        double th = std::atan2(gvx - guy, gux + gvy);
        if (rot_max_dev < QUARTER_PI - 1e-12) {
          // Field-aligned rotations sit at th = -alpha (mod 90 deg); snap to
          // the nearest one and keep at most rot_max_dev of deviation.
          double alpha = double(theta[f]) + double(sys.gauge[f]) * HALF_PI;
          double dev = reduceQuarter(th + alpha);
          th += std::clamp(dev, -rot_max_dev, rot_max_dev) - dev;
        }
        double C = std::cos(th), S = std::sin(th);
        tgt_u = float2(float(mag * C), float(-mag * S));
        tgt_v = float2(float(mag * S), float(mag * C));
      } else {
        double alpha = double(theta[f]) + double(sys.gauge[f]) * HALF_PI;
        tgt_u = float2(float(mag * std::cos(alpha)), float(mag * std::sin(alpha)));
        tgt_v = float2(float(-mag * std::sin(alpha)), float(mag * std::cos(alpha)));
      }
      double w = faceW[f];
      int kt = faceTripOfs[i];
      int kr = faceRhsOfs[i];
      for (int t = 1; t + 1 < n; t++) {
        int idx[3] = {0, t, t + 1};
        float2 q0 = loc[0], q1 = loc[t], q2 = loc[t + 1];
        double r1x = q1[0] - q0[0], r1y = q1[1] - q0[1];
        double r2x = q2[0] - q0[0], r2y = q2[1] - q0[1];
        double det = r1x * r2y - r1y * r2x;
        if (std::fabs(det) < 1e-20) {
          continue;
        }
        double area = 0.5 * std::fabs(det);
        double Gx[3] = {(r1y - r2y) / det, r2y / det, -r1y / det};
        double Gy[3] = {(r2x - r1x) / det, -r2x / det, r1x / det};
        for (int a = 0; a < 3; a++) {
          int ca = sys.cornerClass[cs[idx[a]]];
          if (matrixToo) {
            for (int b = 0; b < 3; b++) {
              int cb = sys.cornerClass[cs[idx[b]]];
              baseTripsW[kt++] = Eigen::Triplet<double>(
                  ca, cb, w * area * (Gx[a] * Gx[b] + Gy[a] * Gy[b]));
            }
          }
          buStream[kr] =
              w * area * (Gx[a] * double(tgt_u[0]) + Gy[a] * double(tgt_u[1]));
          bvStream[kr] =
              w * area * (Gx[a] * double(tgt_v[0]) + Gy[a] * double(tgt_v[1]));
          kr++;
        }
      }
    }
  });
  forRange(M, 2048, [&](int cls0, int cls1) {
    for (int c = cls0; c < cls1; c++) {
      double su = 0.0, sv = 0.0;
      for (int k = clsRhsOfs[c]; k < clsRhsOfs[c + 1]; k++) {
        int j = clsRhsIdx[k];
        su += buStream[j];
        sv += bvStream[j];
      }
      baseBu[c] = su;
      baseBv[c] = sv;
    }
  });
}

// Area-weighted det(grad u, grad v) of face f from the current gauged x (det is
// gauge-invariant, so this equals the un-gauged Jacobian). <= 0 means folded.
// xv overrides the solution vector read (defaults to x).
double QuantizeSolver::faceJac(int f, const double *xv)
{
  const double *xp = xv ? xv : x.data();
  int c0 = m.l.c[m.f.l[f]], cc = c0;
  Vector<int> cs;
  do {
    cs.append(cc);
    cc = m.c.next[cc];
  } while (cc != c0);
  int n = int(cs.size());
  if (n < 3)
    return 1.0;
  float3 X = sys.FX[f], Y = sys.FY[f];
  float3 p0 = m.v.co[m.c.v[cs[0]]];
  Vector<float2> loc;
  for (int i = 0; i < n; i++) {
    float3 d = m.v.co[m.c.v[cs[i]]] - p0;
    loc.append(float2(d.dot(X), d.dot(Y)));
  }
  double gux = 0, guy = 0, gvx = 0, gvy = 0, totA = 0;
  for (int t = 1; t + 1 < n; t++) {
    int idx[3] = {0, t, t + 1};
    float2 q0 = loc[0], q1 = loc[t], q2 = loc[t + 1];
    double r1x = q1[0] - q0[0], r1y = q1[1] - q0[1];
    double r2x = q2[0] - q0[0], r2y = q2[1] - q0[1];
    double det = r1x * r2y - r1y * r2x;
    if (std::fabs(det) < 1e-20) {
      continue;
    }
    double area = 0.5 * std::fabs(det);
    double Gx[3] = {(r1y - r2y) / det, r2y / det, -r1y / det};
    double Gy[3] = {(r2x - r1x) / det, -r2x / det, r1x / det};
    double dux = 0, duy = 0, dvx = 0, dvy = 0;
    for (int a = 0; a < 3; a++) {
      int ca = sys.cornerClass[cs[idx[a]]];
      dux += Gx[a] * xp[2 * ca + 0];
      duy += Gy[a] * xp[2 * ca + 0];
      dvx += Gx[a] * xp[2 * ca + 1];
      dvy += Gy[a] * xp[2 * ca + 1];
    }
    gux += area * dux;
    guy += area * duy;
    gvx += area * dvx;
    gvy += area * dvy;
    totA += area;
  }
  if (totA <= 1e-20)
    return 1.0;
  return (gux * gvy - guy * gvx) / (totA * totA);
}

// Allocation-free triangle copy of faceJac — identical arithmetic, so the
// chunked parallel fold sweeps stay bitwise-identical. Ngons fall back.
double QuantizeSolver::faceJacFast(int f)
{
  int c0 = m.l.c[m.f.l[f]], cc = c0, n = 0;
  int cs[3] = {0, 0, 0};
  do {
    if (n < 3) {
      cs[n] = cc;
    }
    n++;
    cc = m.c.next[cc];
  } while (cc != c0);
  if (n != 3) {
    return faceJac(f);
  }
  float3 X = sys.FX[f], Y = sys.FY[f];
  float3 p0 = m.v.co[m.c.v[cs[0]]];
  float2 loc[3];
  for (int i = 0; i < 3; i++) {
    float3 d = m.v.co[m.c.v[cs[i]]] - p0;
    loc[i] = float2(d.dot(X), d.dot(Y));
  }
  double gux = 0, guy = 0, gvx = 0, gvy = 0, totA = 0;
  float2 q0 = loc[0], q1 = loc[1], q2 = loc[2];
  double r1x = q1[0] - q0[0], r1y = q1[1] - q0[1];
  double r2x = q2[0] - q0[0], r2y = q2[1] - q0[1];
  double det = r1x * r2y - r1y * r2x;
  if (std::fabs(det) >= 1e-20) {
    double area = 0.5 * std::fabs(det);
    double Gx[3] = {(r1y - r2y) / det, r2y / det, -r1y / det};
    double Gy[3] = {(r2x - r1x) / det, -r2x / det, r1x / det};
    double dux = 0, duy = 0, dvx = 0, dvy = 0;
    for (int a = 0; a < 3; a++) {
      int ca = sys.cornerClass[cs[a]];
      dux += Gx[a] * x[2 * ca + 0];
      duy += Gy[a] * x[2 * ca + 0];
      dvx += Gx[a] * x[2 * ca + 1];
      dvy += Gy[a] * x[2 * ca + 1];
    }
    gux += area * dux;
    guy += area * duy;
    gvx += area * dvx;
    gvy += area * dvy;
    totA += area;
  }
  if (totA <= 1e-20) {
    return 1.0;
  }
  return (gux * gvy - guy * gvx) / (totA * totA);
}

// The faceJac fold count (ARAP gate / stiffening / tier-3), parallel.
int QuantizeSolver::countFoldsJ()
{
  return countFoldsPar([&](int f) { return faceJacFast(f) <= 0.0; });
}

// Realized translation of side s for both endpoint corner-pairs, t = B x_b -
// A x_a (equals the un-gauged seam translation uv_b - R(p) uv_a).
// xv overrides the solution vector read (defaults to x).
void QuantizeSolver::realizedT(
    int s, double &t1x, double &t1y, double &t2x, double &t2y, const double *xv)
{
  const double *xp = xv ? xv : x.data();
  M2 A = Aop[s], B = Bop[s];
  double ax, ay, bx, by;
  mv(A, xp[2 * g.cla[s] + 0], xp[2 * g.cla[s] + 1], ax, ay);
  mv(B, xp[2 * g.clb[s] + 0], xp[2 * g.clb[s] + 1], bx, by);
  t1x = bx - ax;
  t1y = by - ay;
  mv(A, xp[2 * g.cla2[s] + 0], xp[2 * g.cla2[s] + 1], ax, ay);
  mv(B, xp[2 * g.clb2[s] + 0], xp[2 * g.clb2[s] + 1], bx, by);
  t2x = bx - ax;
  t2y = by - ay;
}

double QuantizeSolver::sideResidual(const double *xv)
{
  double r = 0.0;
  for (int s = 0; s < S; s++) {
    double t1x, t1y, t2x, t2y;
    realizedT(s, t1x, t1y, t2x, t2y, xv);
    double kx = double(g.t_int[s][0]), ky = double(g.t_int[s][1]);
    double d1 = std::sqrt((t1x - kx) * (t1x - kx) + (t1y - ky) * (t1y - ky));
    double d2 = std::sqrt((t2x - kx) * (t2x - kx) + (t2y - ky) * (t2y - ky));
    r = std::fmax(r, std::fmax(d1, d2));
  }
  return r;
}

bool QuantizeSolver::gridFeasible(const double *xv)
{
  // The residuals drop NaN (fmax), so test the values themselves.
  return allFinite(xv ? xv : x.data(), N) && sideResidual(xv) < params.integer_tol &&
         coneResidual(xv) < params.integer_tol;
}

// Endpoint-averaged translation of side s and its distance to the nearest
// integer (the seam penalty makes the two endpoints agree, so the average is
// the well-defined per-edge translation).
double QuantizeSolver::sideAvg(int s, double &ax, double &ay, const double *xv)
{
  double t1x, t1y, t2x, t2y;
  realizedT(s, t1x, t1y, t2x, t2y, xv);
  ax = 0.5 * (t1x + t2x);
  ay = 0.5 * (t1y + t2y);
  double dx = ax - std::round(ax), dy = ay - std::round(ay);
  return std::sqrt(dx * dx + dy * dy);
}

} // namespace sculptcore::remesh::quantize_internal
