/** The post-rounding fold-repair stages of computeQuantization: Tier-1b
 * seam-integer relaxation, the local-stiffening injectivity pass, and Tier-3
 * local fold-patch re-parametrization. */

#include "remesh/quantize/quantize_ilp_internal.h"
#include "remesh/quantize/t_mesh.h"

#include "mesh/mesh.h"

#include "litestl/math/vector.h"
#include "litestl/util/vector.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <unordered_set>
#include <vector>

namespace sculptcore::remesh::quantize_internal {

void QuantizeSolver::relaxSeamIntegers()
{
  // Allocation-free per-triangle fold test (the solve mesh is triangulated). The
  // gauge is uniform per face, so the raw-class signed uv area times the reference
  // (material) orientation has the same sign as faceJac's det; <= 0 means folded.
  // Falls back to faceJac for any non-triangle face.
  auto isFolded = [&](int f, const double *xv = nullptr) -> bool {
    const double *xp = xv ? xv : x.data();
    int c0 = m.l.c[m.f.l[f]], cc = c0, n = 0, cs[3] = {0, 0, 0};
    do {
      if (n < 3) {
        cs[n] = cc;
      }
      n++;
      cc = m.c.next[cc];
    } while (cc != c0);
    if (n != 3) {
      return faceJac(f, xv) <= 0.0;
    }
    float3 X = sys.FX[f], Y = sys.FY[f];
    float3 p0 = m.v.co[m.c.v[cs[0]]];
    float3 d1 = m.v.co[m.c.v[cs[1]]] - p0, d2 = m.v.co[m.c.v[cs[2]]] - p0;
    double refDet =
        double(d1.dot(X)) * double(d2.dot(Y)) - double(d1.dot(Y)) * double(d2.dot(X));
    int a0 = sys.cornerClass[cs[0]], a1 = sys.cornerClass[cs[1]],
        a2 = sys.cornerClass[cs[2]];
    double u0 = xp[2 * a0], v0 = xp[2 * a0 + 1];
    double uvDet = (xp[2 * a1] - u0) * (xp[2 * a2 + 1] - v0) -
                   (xp[2 * a1 + 1] - v0) * (xp[2 * a2] - u0);
    return uvDet * refDet <= 0.0;
  };

  // Tier-1b seam-integer relaxation. The greedy rounding froze every cut-edge
  // translation onto an integer; a fold wedged at a cut frequently clears if one
  // incident translation is bumped by a unit. We try each fold-adjacent side's four
  // unit moves with a cheap RHS-only re-solve (the factor already holds every lock),
  // keeping a move only when it strictly cuts the fold count *and* leaves the map
  // feasible (max integer residual within tol) -- so the integer cocycle stays
  // valid and the no-spiral guarantee is never traded away. Runs before the
  // injectivity stiffening so the re-solves use the clean (faceW == 1) factor.
  auto maxResidual = [&](const double *xv = nullptr) -> double {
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
  };
  // Under cone locks a move must also keep the locked cones on Z^2, and a cone
  // endpoint is no freer than a regular one, so only sides whose two endpoints
  // are both on open fans are candidates.
  const bool coneLocks = stats.cones_locked > 0;
  // Under elimination a move is a unit move of a free unknown with every side
  // re-derived, so closure holds by construction and no side filter applies.
  const bool elimMoves = params.eliminate && elim.built && !stats.elim_aborted &&
                         int(elim.z.size()) == int(elim.unknownCone.size()) &&
                         elim.z.size() > 0;
  auto feasible = [&](const double *xv) {
    return maxResidual(xv) <= params.integer_tol && (!coneLocks || coneResidual(xv) <= params.integer_tol);
  };
  Vector<char> sideOpen;
  if (coneLocks && !elimMoves) {
    sideOpen.resize(S);
    for (int s = 0; s < S; s++) {
      int c = m.e.c[g.edge[s]], K;
      float2 T;
      sideOpen[s] = !vertexHolonomy(m, c, sys.periodEC, nullptr, K, T) &&
                    !vertexHolonomy(m, m.c.next[c], sys.periodEC, nullptr, K, T);
    }
  }
  Clock::time_point t_phase = Clock::now();
  if (all_solved && S > 0 && params.seam_relax_iters > 0) {
    auto countF = [&]() { return countFoldsPar([&](int f) { return isFolded(f); }); };
    // Fused fold count for the 4 probe solutions in one chunked face sweep.
    Vector<int> foldPart;
    auto countFolds4 = [&](const double *xs[4], const bool feas[4], int nf[4]) {
      const int nchunk = faceChunkCount(kFoldGrain);
      foldPart.resize(nchunk * 4);
      for (int i = 0; i < nchunk * 4; i++) {
        foldPart[i] = 0;
      }
      forFaces(kFoldGrain, [&](int c, int b, int e) {
        int cnt[4] = {0, 0, 0, 0};
        for (int i = b; i < e; i++) {
          for (int k = 0; k < 4; k++) {
            if (feas[k] && isFolded(faceIds[i], xs[k])) {
              cnt[k]++;
            }
          }
        }
        for (int k = 0; k < 4; k++) {
          foldPart[4 * c + k] = cnt[k];
        }
      });
      for (int k = 0; k < 4; k++) {
        nf[k] = 0;
      }
      for (int c = 0; c < nchunk; c++) {
        for (int k = 0; k < 4; k++) {
          nf[k] += foldPart[4 * c + k];
        }
      }
    };
    const float2 moves[4] = {float2(1, 0), float2(-1, 0), float2(0, 1), float2(0, -1)};
    float2 baseSide(0.0f, 0.0f);
    // Under elimination: the free unknowns' relation membership and
    // coefficient, the lock-set cone at each vertex, and the probe state.
    Vector<int> relOfUnknown, coneOfVert;
    Vector<GInt> relCoefOfUnknown, probeZ, probeSideT;
    Vector<float2> baseT, baseK;
    if (elimMoves) {
      const int U = int(elim.unknownCone.size());
      relOfUnknown.resize(U);
      relCoefOfUnknown.resize(U);
      for (int u = 0; u < U; u++) {
        relOfUnknown[u] = -1;
        relCoefOfUnknown[u] = GInt{};
      }
      for (int r = 0; r + 1 < int(elim.relOfs.size()); r++) {
        for (int t = elim.relOfs[r]; t < elim.relOfs[r + 1]; t++) {
          relOfUnknown[elim.relUnknown[t]] = r;
          relCoefOfUnknown[elim.relUnknown[t]] = elim.relCoef[t];
        }
      }
      coneOfVert.resize(int(m.v.capacity()));
      for (int i = 0; i < int(coneOfVert.size()); i++) {
        coneOfVert[i] = -1;
      }
      for (int i = 0; i < int(coneVert.size()); i++) {
        coneOfVert[coneVert[i]] = i;
      }
      baseT.resize(S);
      baseK.resize(int(coneK.size()));
    }
    int curFold = countF();
    Vector<int> foldedFaces;
    Eigen::MatrixXd probeB(N, 4);
    Eigen::VectorXd probeCol;
    for (int round = 0; round < params.seam_relax_iters &&
                        curFold >= params.seam_relax_min_folds && all_solved;
         round++)
    {
      // Collect the cut-edge sides bordering a folded face (deterministic order).
      std::unordered_set<int> candSet;
      Vector<int> cand;
      collectFoldedPar([&](int f) { return isFolded(f); }, foldedFaces);
      for (int i = 0; i < int(foldedFaces.size()); i++) {
        int c0 = m.l.c[m.f.l[foldedFaces[i]]], cc = c0;
        do {
          if (elimMoves) {
            // The free branch through this edge and the free cone at this corner.
            const int s = g.sideOfEdge[m.c.e[cc]];
            const int ci = coneOfVert[m.c.v[cc]];
            const int us[2] = {s >= 0 && elim.sideBranch[s] >= 0
                                   ? elim.branchUnknown[elim.sideBranch[s]]
                                   : -1,
                               ci >= 0 ? elim.coneUnknown[ci] : -1};
            for (int u : us) {
              if (u >= 0 && candSet.insert(u).second) {
                cand.append(u);
              }
            }
          } else {
            int s = g.sideOfEdge[m.c.e[cc]];
            if (s >= 0 && (!coneLocks || sideOpen[s]) && candSet.insert(s).second) {
              cand.append(s);
            }
          }
          cc = m.c.next[cc];
        } while (cc != c0);
      }
      std::sort(cand.data(), cand.data() + cand.size());
      // Under elimination a candidate is a free unknown. One with a relation
      // coefficient moves with a partner whose coefficient cancels it, so the
      // reserved pivot stays put; unpaired ones are dropped.
      Vector<int> partner;
      if (elimMoves) {
        partner.resize(cand.size());
        Vector<int> openOfRel;
        openOfRel.resize(int(relOfUnknown.size()) > 0 ? int(elim.relOfs.size()) : 0);
        for (int r = 0; r < int(openOfRel.size()); r++) {
          openOfRel[r] = -1;
        }
        int w = 0;
        for (int i = 0; i < int(cand.size()); i++) {
          const int u = cand[i], r = relOfUnknown[u];
          if (r < 0) {
            cand[w] = u;
            partner[w++] = -1;
          } else if (gunitp(relCoefOfUnknown[u])) {
            if (openOfRel[r] < 0) {
              openOfRel[r] = u;
            } else {
              cand[w] = openOfRel[r];
              partner[w++] = u;
              openOfRel[r] = -1;
            }
          }
        }
        cand.resize(w);
        partner.resize(w);
      }
      auto setProbe = [&](int ci, int mi) -> bool {
        if (!elimMoves) {
          g.t_int[cand[ci]] = baseSide + moves[mi];
          return true;
        }
        const int u = cand[ci], v = partner[ci];
        const GInt du = gunit(mi);
        GInt dv;
        if (v >= 0) {
          // c_u du + c_v dv = 0 with c_v a unit.
          dv = gneg(
              gmul(gmul(relCoefOfUnknown[u], du), gunit(-gunitExp(relCoefOfUnknown[v]))));
        }
        return applyElimMove(u, du, v, dv, probeZ, probeSideT);
      };
      auto restoreProbe = [&](int ci) {
        if (!elimMoves) {
          g.t_int[cand[ci]] = baseSide;
          return;
        }
        for (int s = 0; s < S; s++) {
          g.t_int[s] = baseT[s];
        }
        for (int i = 0; i < int(coneK.size()); i++) {
          coneK[i] = baseK[i];
        }
      };
      bool anyAccept = false;
      for (int ci = 0; ci < int(cand.size()) && all_solved; ci++) {
        if (elimMoves) {
          for (int s = 0; s < S; s++) {
            baseT[s] = g.t_int[s];
          }
          for (int i = 0; i < int(coneK.size()); i++) {
            baseK[i] = coneK[i];
          }
        } else {
          baseSide = g.t_int[cand[ci]];
        }
        // All four unit moves solve as one multi-RHS batch against the kept
        // factor (the matrix never changes here); x stays untouched until a
        // move is accepted, so no settle re-solve is needed.
        bool derived[4];
        for (int mi = 0; mi < 4; mi++) {
          derived[mi] = setProbe(ci, mi);
          stats.tier1b_probes++;
          probeRhs(probeCol);
          probeB.col(mi) = probeCol;
        }
        restoreProbe(ci);
        if (!solveBatch(probeB)) {
          all_solved = false;
          break;
        }
        // Each column's residual is measured against its own probe integers
        // (maxResidual reads g.t_int), exactly like the serial probes.
        const double *xs[4];
        bool feas[4];
        for (int mi = 0; mi < 4; mi++) {
          xs[mi] = probeB.col(mi).data();
          feas[mi] = derived[mi] && setProbe(ci, mi) && feasible(xs[mi]);
        }
        restoreProbe(ci);
        int nf[4];
        countFolds4(xs, feas, nf);
        int bestM = -1, bestFold = curFold;
        for (int mi = 0; mi < 4; mi++) {
          if (feas[mi] && nf[mi] < bestFold) {
            bestFold = nf[mi];
            bestM = mi;
          }
        }
        if (bestM >= 0) {
          stats.tier1b_accepts++;
          setProbe(ci, bestM);
          if (elimMoves) {
            elim.z = probeZ;
          }
          x = probeB.col(bestM); // == the settle solve: same factor, same RHS
          curFold = bestFold;
          anyAccept = true;
        }
        if (progressDue()) {
          std::printf("[quantize_progress] phase=tier1b round=%d cand=%d/%d "
                      "probes=%d folds=%d elapsed=%.1fs\n",
                      round,
                      ci + 1,
                      int(cand.size()),
                      stats.tier1b_probes,
                      curFold,
                      msSince(t_total) / 1000.0);
        }
      }
      if (!anyAccept) {
        break;
      }
    }
  }
  stats.tier1b_ms = msSince(t_phase);
}

void QuantizeSolver::stiffenInjectivity()
{
  // Local-stiffening injectivity pass (Bommes 2013 IGM). The integer grid is now
  // frozen by the seam/fix/singularity penalties; the linear MIQ map has no
  // injectivity guarantee and can fold where curvature concentrates. Each round
  // multiplies every folded face's Dirichlet energy + field RHS by a ramped
  // weight (capped below the 1e6 penalties so it never breaks the locked grid),
  // pulling it toward its det>0 field-aligned target. Keep the lowest-fold result.
  int inj_iters = params.inj_iters;
  Clock::time_point t_phase = Clock::now();
  if (all_solved && inj_iters > 0) {
    Eigen::VectorXd bestX = x;
    int bestFold = countFoldsJ();
    const int stiffenFold0 = bestFold;
    Vector<char> vmark;
    vmark.resize(int(m.v.capacity()));
    Vector<int> foldedFaces;
    int stale = 0;
    for (int it = 0; it < inj_iters && bestFold > 0; it++) {
      // Mark every folded face's vertices, then stiffen the whole 1-ring around
      // them. A fold squeezed off one triangle tends to reappear on an edge
      // neighbor, so stiffening the patch (not just the folded face) converges
      // instead of ping-ponging the fold between neighbors.
      for (int i = 0; i < int(m.v.capacity()); i++) {
        vmark[i] = 0;
      }
      collectFoldedPar([&](int f) { return faceJacFast(f) <= 0.0; }, foldedFaces);
      if (foldedFaces.size() == 0) {
        break;
      }
      for (int i = 0; i < int(foldedFaces.size()); i++) {
        int c0 = m.l.c[m.f.l[foldedFaces[i]]], cc = c0;
        do {
          vmark[m.c.v[cc]] = 1;
          cc = m.c.next[cc];
        } while (cc != c0);
      }
      forFaces(kFoldGrain, [&](int, int i0, int i1) {
        for (int i = i0; i < i1; i++) {
          int f = faceIds[i];
          int c0 = m.l.c[m.f.l[f]], cc = c0;
          bool touches = false;
          do {
            if (vmark[m.c.v[cc]]) {
              touches = true;
              break;
            }
            cc = m.c.next[cc];
          } while (cc != c0);
          if (touches) {
            faceW[f] = std::min(faceW[f] * 4.0, 1.0e4);
          }
        }
      });
      rebuildBase(true);
      if (!solveAll(true)) { // base stiffness rescaled -> full re-factorization
        all_solved = false;
        break;
      }
      int fold = countFoldsJ();
      if (fold < bestFold) {
        bestFold = fold;
        bestX = x;
        stale = 0;
      } else if (++stale >= 4) {
        break;
      }
      if (progressDue()) {
        std::printf("[quantize_progress] phase=stiffen iter=%d/%d folds=%d "
                    "best=%d elapsed=%.1fs\n",
                    it + 1,
                    inj_iters,
                    fold,
                    bestFold,
                    msSince(t_total) / 1000.0);
      }
    }
    x = bestX;
    stats.stiffen_fold_drop = stiffenFold0 - bestFold;
  }
  stats.stiffen_ms = msSince(t_phase);
}

void QuantizeSolver::reparamFoldPatches()
{
  // Tier-3 local fold-patch re-parametrization. The global injectivity pass above
  // stiffens folded 1-rings toward the field, but a fold wedged between two locked
  // seams cannot flatten that way. Here we instead *move* the fold patch's interior
  // classes directly: collect each folded face plus a few neighbor rings, pin that
  // patch's boundary (and every seam-endpoint / gauge-pinned class, so the locked
  // integer translations and iso-line continuity are untouched), and minimize the
  // convex fold-removal energy  sum_t max(0, delta - area_t)^2  over the movable
  // interior classes. area_t (the per-triangle signed uv area, sign-matched to
  // faceJac via the reference orientation) is linear in each class, so the energy
  // is convex and plain gradient descent reaches the global optimum for the fixed
  // boundary. Accept only if the total fold count drops. This never re-solves the
  // global system and never moves a seam endpoint -> seamlessness is preserved.
  Clock::time_point t_phase = Clock::now();
  if (all_solved && params.local_untangle_iters > 0) {
    Vector<int> foldedFaces;
    collectFoldedPar([&](int f) { return faceJacFast(f) <= 0.0; }, foldedFaces);
    int fold0 = int(foldedFaces.size());
    if (fold0 > 0) {
      const int grow = params.local_untangle_grow;
      // 1. Mark folded faces, then grow the patch by `grow` vertex-rings so the
      //    pinned boundary sits a few faces away from the inversion.
      Vector<char> fmark, vmk;
      fmark.resize(int(m.f.capacity()));
      vmk.resize(int(m.v.capacity()));
      for (int i = 0; i < int(m.f.capacity()); i++) {
        fmark[i] = 0;
      }
      for (int i = 0; i < fold0; i++) {
        fmark[foldedFaces[i]] = 1;
      }
      for (int r = 0; r < grow; r++) {
        for (int i = 0; i < int(m.v.capacity()); i++) {
          vmk[i] = 0;
        }
        for (int f : m.f) {
          if (!fmark[f]) {
            continue;
          }
          int c0 = m.l.c[m.f.l[f]], cc = c0;
          do {
            vmk[m.c.v[cc]] = 1;
            cc = m.c.next[cc];
          } while (cc != c0);
        }
        for (int f : m.f) {
          if (fmark[f]) {
            continue;
          }
          int c0 = m.l.c[m.f.l[f]], cc = c0;
          bool touch = false;
          do {
            if (vmk[m.c.v[cc]]) {
              touch = true;
              break;
            }
            cc = m.c.next[cc];
          } while (cc != c0);
          if (touch) {
            fmark[f] = 1;
          }
        }
      }
      // 2. Pin every seam-endpoint and gauge-pin class (moving these would shift a
      //    locked cut translation or the gauge anchor and tear the IGM).
      Vector<char> pinned;
      pinned.resize(M);
      for (int i = 0; i < M; i++) {
        pinned[i] = 0;
      }
      for (int i = 0; i < int(sys.pinClass.size()); i++) {
        pinned[sys.pinClass[i]] = 1;
      }
      for (int s = 0; s < S; s++) {
        pinned[g.cla[s]] = 1;
        pinned[g.clb[s]] = 1;
        pinned[g.cla2[s]] = 1;
        pinned[g.clb2[s]] = 1;
      }
      // 3. A class is movable iff every corner that maps to it lies in the patch
      //    (so the surrounding map stays C0) and it is not pinned.
      Vector<int> cin, cout;
      cin.resize(M);
      cout.resize(M);
      for (int i = 0; i < M; i++) {
        cin[i] = 0;
        cout[i] = 0;
      }
      for (int f : m.f) {
        int c0 = m.l.c[m.f.l[f]], cc = c0;
        do {
          int cl = sys.cornerClass[cc];
          if (fmark[f]) {
            cin[cl]++;
          } else {
            cout[cl]++;
          }
          cc = m.c.next[cc];
        } while (cc != c0);
      }
      Vector<char> movable;
      movable.resize(M);
      int nmov = 0;
      for (int i = 0; i < M; i++) {
        movable[i] = (cin[i] > 0 && cout[i] == 0 && !pinned[i]) ? 1 : 0;
        if (movable[i]) {
          nmov++;
        }
      }
      stats.tier3_movable = nmov;
      if (nmov > 0) {
        // 4. Fan-triangulate the patch faces into class-space triangles. `sgn` is
        //    the reference (material) orientation, so sgn*uvArea has the same sign
        //    as faceJac; targeting sgn*uvArea >= delta removes the inversion.
        struct Tri {
          int a, b, c;
          double sgn;
        };
        std::vector<Tri> tris;
        double areaAcc = 0.0;
        int areaN = 0;
        Vector<int> cs;
        Vector<float2> loc;
        for (int f : m.f) {
          if (!fmark[f]) {
            continue;
          }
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
          for (int i = 0; i < n; i++) {
            float3 d = m.v.co[m.c.v[cs[i]]] - p0;
            loc.append(float2(d.dot(X), d.dot(Y)));
          }
          for (int t = 1; t + 1 < n; t++) {
            float2 q0 = loc[0], q1 = loc[t], q2 = loc[t + 1];
            double refDet =
                (q1[0] - q0[0]) * (q2[1] - q0[1]) - (q1[1] - q0[1]) * (q2[0] - q0[0]);
            if (std::fabs(refDet) < 1e-20) {
              continue;
            }
            Tri tr;
            tr.a = sys.cornerClass[cs[0]];
            tr.b = sys.cornerClass[cs[t]];
            tr.c = sys.cornerClass[cs[t + 1]];
            tr.sgn = refDet > 0.0 ? 1.0 : -1.0;
            tris.push_back(tr);
            double ua = x[2 * tr.a], va = x[2 * tr.a + 1];
            double ub = x[2 * tr.b], vb = x[2 * tr.b + 1];
            double uc = x[2 * tr.c], vc = x[2 * tr.c + 1];
            areaAcc += std::fabs((ub - ua) * (vc - va) - (vb - va) * (uc - ua));
            areaN++;
          }
        }
        double meanA = areaN ? areaAcc / areaN : 1.0;
        double delta = 0.05 * meanA; // gentle positive injectivity margin
        auto sa = [&](const Tri &t, const Eigen::VectorXd &xx) -> double {
          double ua = xx[2 * t.a], va = xx[2 * t.a + 1];
          double ub = xx[2 * t.b], vb = xx[2 * t.b + 1];
          double uc = xx[2 * t.c], vc = xx[2 * t.c + 1];
          return t.sgn * ((ub - ua) * (vc - va) - (vb - va) * (uc - ua));
        };
        auto energy = [&](const Eigen::VectorXd &xx) -> double {
          double E = 0.0;
          for (const Tri &t : tris) {
            double s = sa(t, xx);
            if (s < delta) {
              double rr = delta - s;
              E += rr * rr;
            }
          }
          return E;
        };
        Eigen::VectorXd xc = x;
        Eigen::VectorXd grad = Eigen::VectorXd::Zero(N);
        double E = energy(xc);
        double step = -1.0;
        for (int it = 0; it < params.local_untangle_iters && E > 0.0; it++) {
          grad.setZero();
          for (const Tri &t : tris) {
            double s = sa(t, xc);
            if (s >= delta) {
              continue;
            }
            // dE/dpos = -2(delta - s) * sgn * d(uvArea)/dpos.
            double gc = 2.0 * (delta - s) * (-1.0) * t.sgn;
            double ua = xc[2 * t.a], va = xc[2 * t.a + 1];
            double ub = xc[2 * t.b], vb = xc[2 * t.b + 1];
            double uc = xc[2 * t.c], vc = xc[2 * t.c + 1];
            if (movable[t.a]) {
              grad[2 * t.a + 0] += gc * (vb - vc);
              grad[2 * t.a + 1] += gc * (uc - ub);
            }
            if (movable[t.b]) {
              grad[2 * t.b + 0] += gc * (vc - va);
              grad[2 * t.b + 1] += gc * (ua - uc);
            }
            if (movable[t.c]) {
              grad[2 * t.c + 0] += gc * (va - vb);
              grad[2 * t.c + 1] += gc * (ub - ua);
            }
          }
          double gnorm2 = 0.0;
          for (int i = 0; i < M; i++) {
            if (movable[i]) {
              gnorm2 += grad[2 * i] * grad[2 * i] + grad[2 * i + 1] * grad[2 * i + 1];
            }
          }
          if (gnorm2 < 1e-30) {
            break;
          }
          if (step < 0.0) {
            step = meanA / std::sqrt(gnorm2); // scale-aware first guess
          }
          Eigen::VectorXd xt = xc;
          double Et = E;
          bool improved = false;
          for (int ls = 0; ls < 30; ls++) {
            xt = xc;
            for (int i = 0; i < M; i++) {
              if (movable[i]) {
                xt[2 * i + 0] -= step * grad[2 * i + 0];
                xt[2 * i + 1] -= step * grad[2 * i + 1];
              }
            }
            Et = energy(xt);
            if (Et < E - 1e-12 * E) {
              improved = true;
              break;
            }
            step *= 0.5;
          }
          if (!improved) {
            break;
          }
          xc = xt;
          E = Et;
          step *= 1.5; // convex: creep the step back up between iterations
        }
        // Accept the re-parametrized patch only if it strictly reduces folds.
        Eigen::VectorXd xsave = x;
        x = xc;
        int fold1 = countFoldsJ();
        if (fold1 >= fold0) {
          x = xsave;
        } else {
          stats.tier3_accepted++;
          stats.tier3_fold_drop = fold0 - fold1;
        }
      }
    }
  }
  stats.tier3_ms = msSince(t_phase);
}

} // namespace sculptcore::remesh::quantize_internal
