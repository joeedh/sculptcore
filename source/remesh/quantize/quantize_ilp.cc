/** Integer quantization entry point (computeQuantization) plus the
 * QuantizeSolver constructor, which builds the shared solver state, and
 * writeResults, which writes the snapped map and its diagnostics. The solver
 * stages live in the other quantize_ilp_*.cc files. */

#include "remesh/quantize/quantize_ilp.h"
#include "remesh/param/seamless_internal.h"
#include "remesh/param/seamless_param.h"
#include "remesh/quantize/quantize_ilp_internal.h"
#include "remesh/quantize/t_mesh.h"

#include "mesh/attribute_builtin.h"
#include "mesh/mesh.h"

#include "litestl/math/vector.h"
#include "litestl/util/string.h"
#include "litestl/util/task.h"
#include "litestl/util/vector.h"

#ifndef WASM
#include <omp.h>
extern "C" void openblas_set_num_threads(int);
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace sculptcore::remesh {
namespace quantize_internal {

QuantizeSolver::QuantizeSolver(Mesh &m_,
                               const QuantizeParams &params_,
                               QuantizeStats &stats_,
                               SeamlessSystem &sys_,
                               QuantGraph &g_,
                               Clock::time_point t_total_,
                               Clock::time_point t_prog_)
    : m(m_), params(params_), stats(stats_), sys(sys_), g(g_), t_total(t_total_),
      t_prog(t_prog_), M(sys.M), S(g.num_sides()), N(2 * M),
      eps(double(params.gauge_eps)),
      inv_len(params.target_edge_length > 1e-12f ? 1.0 / double(params.target_edge_length)
                                                 : 1.0),
      lam_fix(params.max_lambda < 1.0e6 ? params.max_lambda : 1.0e6)
{
  Aop.resize(S);
  Bop.resize(S);
  for (int s = 0; s < S; s++) {
    Aop[s] = rotM(g.ga[s] - g.period[s]);
    Bop[s] = rotM(g.gb[s]);
  }

  fixed.resize(S);
  for (int s = 0; s < S; s++) {
    fixed[s] = 0;
    g.t_int[s] = float2(0.0f, 0.0f);
  }

  for (int f : m.f) {
    faceIds.append(f);
  }
  FN = int(faceIds.size());

  baseBu = sys.bu;
  baseBv = sys.bv;
  baseTripsW = sys.baseTrips;

  x = Eigen::VectorXd::Zero(N);

  gsInQ.resize(N);
  gsSeen.resize(N);
  for (int i = 0; i < N; i++) {
    gsInQ[i] = 0;
    gsSeen[i] = 0;
  }

#ifndef WASM
  cholmod_start(&cc);
  // Quantize-scale supernodal fronts are too small for wide BLAS fan-out (16
  // threads measured 2.3x slower than 1-4 at ~18k classes): cap CHOLMOD's and
  // OpenBLAS's OpenMP thread counts, still honoring a lower OMP_NUM_THREADS.
  const int blas_threads = std::max(1, std::min(4, omp_get_max_threads()));
  cc.nthreads_max = blas_threads;
  openblas_set_num_threads(blas_threads);
  cc.supernodal = params.use_supernodal ? CHOLMOD_AUTO : CHOLMOD_SIMPLICIAL;
  cc.final_ll = 0; // keep simplicial factorizations LDL' (updown updates LDL')
  factored.resize(S);
  for (int s = 0; s < S; s++) {
    factored[s] = 0;
  }
  // 4 updown cols/side -> updown when <= updown_max_cols/4 sides/round.
  updown_max_cols = params.updown_max_cols;
#endif

  faceW.resize(int(m.f.capacity()));
  for (int i = 0; i < int(m.f.capacity()); i++) {
    faceW[i] = 1.0;
  }
  have_density =
      params.use_density &&
      m.v.attrs.has(AttrType::FLOAT, litestl::util::string(".remesh.v.density"));
  if (have_density) {
    density.ensure(m.v.attrs);
  }
  theta.ensure(m.f.attrs);

  {
    faceTripOfs.resize(FN + 1);
    faceRhsOfs.resize(FN + 1);
    faceTripOfs[0] = 0;
    faceRhsOfs[0] = 0;
    Vector<int> cs;
    Vector<float2> loc;
    for (int i = 0; i < FN; i++) {
      int f = faceIds[i];
      cs.clear();
      loc.clear();
      int c0 = m.l.c[m.f.l[f]], cc = c0;
      do {
        cs.append(cc);
        cc = m.c.next[cc];
      } while (cc != c0);
      int n = int(cs.size());
      int ntri = 0;
      if (n >= 3) {
        float3 X = sys.FX[f], Y = sys.FY[f];
        float3 p0 = m.v.co[m.c.v[cs[0]]];
        for (int k = 0; k < n; k++) {
          float3 d = m.v.co[m.c.v[cs[k]]] - p0;
          loc.append(float2(d.dot(X), d.dot(Y)));
        }
        for (int t = 1; t + 1 < n; t++) {
          float2 q0 = loc[0], q1 = loc[t], q2 = loc[t + 1];
          double r1x = q1[0] - q0[0], r1y = q1[1] - q0[1];
          double r2x = q2[0] - q0[0], r2y = q2[1] - q0[1];
          if (std::fabs(r1x * r2y - r1y * r2x) < 1e-20) {
            continue;
          }
          ntri++;
          rhsCls.append(sys.cornerClass[cs[0]]);
          rhsCls.append(sys.cornerClass[cs[t]]);
          rhsCls.append(sys.cornerClass[cs[t + 1]]);
        }
      }
      faceTripOfs[i + 1] = faceTripOfs[i] + 9 * ntri;
      faceRhsOfs[i + 1] = faceRhsOfs[i] + 3 * ntri;
    }
    const int nrhs = faceRhsOfs[FN];
    buStream.resize(nrhs);
    bvStream.resize(nrhs);
    // Class -> ascending RHS-stream indices (CSR): the per-class gather in
    // rebuildBase then sums contributions in the serial loop's exact order.
    clsRhsOfs.resize(M + 1);
    for (int c = 0; c <= M; c++) {
      clsRhsOfs[c] = 0;
    }
    for (int k = 0; k < nrhs; k++) {
      clsRhsOfs[rhsCls[k] + 1]++;
    }
    for (int c = 0; c < M; c++) {
      clsRhsOfs[c + 1] += clsRhsOfs[c];
    }
    clsRhsIdx.resize(nrhs);
    Vector<int> fillN;
    fillN.resize(M);
    for (int c = 0; c < M; c++) {
      fillN[c] = 0;
    }
    for (int k = 0; k < nrhs; k++) {
      int c = rhsCls[k];
      clsRhsIdx[clsRhsOfs[c] + fillN[c]++] = k;
    }
    if (faceTripOfs[FN] != int(baseTripsW.size())) {
      // Layout must mirror buildSeamlessSystem exactly or the recorded slot
      // maps would silently corrupt. Should be unreachable.
      fprintf(stderr,
              "quantize: base-trip stream mismatch (%d vs %d)\n",
              faceTripOfs[FN],
              int(baseTripsW.size()));
      abort();
    }
  }
}

void QuantizeSolver::writeResults()
{
  // Final integer residual: max over all sides of how far each endpoint's
  // realized translation sits from its locked integer (a side the budget could
  // not pull onto an integer shows up here -> reported infeasible).
  double residual = 0.0;
  for (int s = 0; s < S; s++) {
    double t1x, t1y, t2x, t2y;
    realizedT(s, t1x, t1y, t2x, t2y);
    g.t_real[s] = float2(float(0.5 * (t1x + t2x)), float(0.5 * (t1y + t2y)));
    double kx = double(g.t_int[s][0]), ky = double(g.t_int[s][1]);
    double d1 = std::sqrt((t1x - kx) * (t1x - kx) + (t1y - ky) * (t1y - ky));
    double d2 = std::sqrt((t2x - kx) * (t2x - kx) + (t2y - ky) * (t2y - ky));
    residual = std::fmax(residual, std::fmax(d1, d2));
  }

  stats.solved = all_solved;
  stats.max_integer_residual = residual;
  stats.max_cone_residual = coneResidual();
  measureConeGap();
  stats.feasible = all_solved && (residual < params.integer_tol) &&
                   stats.max_cone_residual < params.integer_tol;

  // Write the snapped per-corner (u, v) and the integer per-edge translations.
  BuiltinAttr<float2, ".remesh.c.uv", AttrFlag::TEMP> uv;
  uv.ensure(m.c.attrs);
  // Persist the per-face gauge so extraction can recover the globally-coherent
  // gauged chart (the un-gauged uv below spirals on curved, non-trivial topology).
  BuiltinAttr<short, ".remesh.f.gauge_rot", AttrFlag::TEMP> gauge_rot;
  gauge_rot.ensure(m.f.attrs);
  forFaces(kFoldGrain, [&](int, int i0, int i1) {
    for (int i = i0; i < i1; i++) {
      int f = faceIds[i];
      gauge_rot[f] = short(sys.gauge[f]);
      double ang = double(sys.gauge[f]) * HALF_PI;
      int c0 = m.l.c[m.f.l[f]], cc = c0;
      do {
        int cl = sys.cornerClass[cc];
        uv[cc] = rotc(ang, float2(float(x[2 * cl + 0]), float(x[2 * cl + 1])));
        cc = m.c.next[cc];
      } while (cc != c0);
    }
  });

  BuiltinAttr<int2, ".remesh.e.translation_q", AttrFlag::TEMP> tq;
  tq.ensure(m.e.attrs);
  for (int e : m.e) {
    int s = g.sideOfEdge[e];
    if (s >= 0) {
      tq[e] = int2(int(std::lround(g.t_int[s][0])), int(std::lround(g.t_int[s][1])));
    } else {
      tq[e] = int2(0, 0);
    }
  }

  stats.max_loop_closure = loopClosureResidual(m, g, sys.periodEC);
  checkElimInteger();

  // Diagnostic: min per-face det(grad u, grad v) of the snapped map, plus the
  // pre-extraction fold count (faces whose map Jacobian is non-positive). This is
  // the parametrization fold count Tier-0's run report surfaces — distinct from
  // the output mesh's `inverted_faces`. Counts and the min-jac merge are
  // order-independent, so the chunked parallel sweep is deterministic.
  int num_faces = 0;
  int num_folds = 0;
  double min_jac = 0.0;
  bool first_jac = true;
  // Field-alignment accumulators: area-weighted |angle(grad u) - theta| mod
  // 90 deg (uv is un-gauged, so plain theta is the reference).
  double dev_area = 0.0, dev_sum = 0.0, dev_max = 0.0, dev_bad = 0.0;
  {
    const int nchunk = faceChunkCount(kFoldGrain);
    Vector<int> pNFace, pNFold;
    Vector<double> pMinJ;
    Vector<char> pHasJ;
    Vector<double> pDevA, pDevS, pDevM, pDevB;
    pNFace.resize(nchunk);
    pNFold.resize(nchunk);
    pMinJ.resize(nchunk);
    pHasJ.resize(nchunk);
    pDevA.resize(nchunk);
    pDevS.resize(nchunk);
    pDevM.resize(nchunk);
    pDevB.resize(nchunk);
    forFaces(kFoldGrain, [&](int ch, int i0, int i1) {
      Vector<int> cs;
      Vector<float2> loc;
      int nfc = 0, nfo = 0;
      double mj = 0.0;
      bool first = true;
      double dA = 0.0, dS = 0.0, dM = 0.0, dB = 0.0;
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
        nfc++;
        float3 X = sys.FX[f], Y = sys.FY[f];
        float3 p0 = m.v.co[m.c.v[cs[0]]];
        for (int k = 0; k < n; k++) {
          float3 d = m.v.co[m.c.v[cs[k]]] - p0;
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
            float2 c = uv[cs[idx[a]]];
            dux += Gx[a] * double(c[0]);
            duy += Gy[a] * double(c[0]);
            dvx += Gx[a] * double(c[1]);
            dvy += Gy[a] * double(c[1]);
          }
          gux += area * dux;
          guy += area * duy;
          gvx += area * dvx;
          gvy += area * dvy;
          totA += area;
        }
        if (totA <= 1e-20) {
          continue;
        }
        gux /= totA;
        guy /= totA;
        gvx /= totA;
        gvy /= totA;
        double jac = gux * gvy - guy * gvx;
        if (jac <= 0.0) {
          nfo++;
        }
        if (first || jac < mj) {
          mj = jac;
          first = false;
        }
        if (gux * gux + guy * guy > 1e-20) {
          double dev = std::fabs(reduceQuarter(std::atan2(guy, gux) - double(theta[f])));
          dA += totA;
          dS += totA * dev;
          dM = std::fmax(dM, dev);
          if (dev > PI / 8.0) {
            dB += totA;
          }
        }
      }
      pNFace[ch] = nfc;
      pNFold[ch] = nfo;
      pMinJ[ch] = mj;
      pHasJ[ch] = first ? 0 : 1;
      pDevA[ch] = dA;
      pDevS[ch] = dS;
      pDevM[ch] = dM;
      pDevB[ch] = dB;
    });
    for (int ch = 0; ch < nchunk; ch++) {
      num_faces += pNFace[ch];
      num_folds += pNFold[ch];
      if (pHasJ[ch] && (first_jac || pMinJ[ch] < min_jac)) {
        min_jac = pMinJ[ch];
        first_jac = false;
      }
      dev_area += pDevA[ch];
      dev_sum += pDevS[ch];
      dev_max = std::fmax(dev_max, pDevM[ch]);
      dev_bad += pDevB[ch];
    }
  }
  stats.num_faces = num_faces;
  stats.min_jacobian = first_jac ? 0.0 : min_jac;
  stats.parametrization_folds = num_folds;
  const double rad2deg = 180.0 / PI;
  stats.field_dev_mean_deg = dev_area > 0.0 ? (dev_sum / dev_area) * rad2deg : 0.0;
  stats.field_dev_max_deg = dev_max * rad2deg;
  stats.field_dev_frac = dev_area > 0.0 ? dev_bad / dev_area : 0.0;
}

} // namespace quantize_internal

using quantize_internal::Clock;
using quantize_internal::msSince;
using quantize_internal::QuantizeSolver;
using sculptcore::mesh::Mesh;

QuantizeStats computeQuantization(Mesh &m, const QuantizeParams &params)
{
  QuantizeStats stats;

  const Clock::time_point t_total = Clock::now();
  Clock::time_point t_prog = Clock::now();

  SeamlessParamParams spp;
  spp.target_edge_length = params.target_edge_length;
  spp.use_density = params.use_density;
  spp.gauge_eps = params.gauge_eps;
  spp.cut = params.cut;

  SeamlessSystem sys;
  if (!buildSeamlessSystem(m, spp, sys)) {
    stats.total_ms = msSince(t_total);
    return stats;
  }
  const int M = sys.M;
  stats.num_corners = sys.num_corners;
  stats.num_classes = M;

  QuantGraph g = buildQuantGraph(m, sys.cornerClass, sys.gauge, sys.periodEC);
  const int S = g.num_sides();
  stats.num_cut_edges = S;

  QuantizeSolver q(m, params, stats, sys, g, t_total, t_prog);
  q.classifyCones();
  q.buildElimination();
  q.solveSeamless();
  q.checkElimRealized();

  // Measurement-only early exit: report what the stages so far produced.
  auto stopHere = [&](QuantizeStop where) {
    if (params.stop_after != where) {
      return false;
    }
    stats.stopped_after = int(where);
    q.writeResults();
    q.releaseSolver();
    stats.total_ms = msSince(t_total);
    return true;
  };
  if (stopHere(QuantizeStop::SEAMLESS)) {
    return stats;
  }
  q.untangleArap();
  if (stopHere(QuantizeStop::ARAP)) {
    return stats;
  }
  q.lockCones();
  q.roundIntegers();
  if (stopHere(QuantizeStop::ROUND)) {
    return stats;
  }
  q.relaxSeamIntegers();
  q.stiffenInjectivity();
  q.reparamFoldPatches();
  q.writeResults();
  q.releaseSolver();

  stats.total_ms = msSince(t_total);
  return stats;
}

} // namespace sculptcore::remesh
