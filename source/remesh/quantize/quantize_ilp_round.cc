/** The seamless and rounding stages of computeQuantization: the initial
 * seamless solve with its Tier-5 fold diagnostic, the ARAP untangle
 * continuation, and the greedy (or DIRECT) integer rounding loop. */

#include "remesh/field/singularity_adjust.h"
#include "remesh/quantize/quantize_ilp_internal.h"

#include "mesh/mesh.h"

#include "litestl/math/vector.h"
#include "litestl/util/boolvector.h"
#include "litestl/util/vector.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <unordered_set>

namespace sculptcore::remesh::quantize_internal {

void QuantizeSolver::solveSeamless()
{
  stats.setup_ms = msSince(t_total);
  Clock::time_point t_phase = Clock::now();
  all_solved &= solveAll(true); // initial seamless solve -> builds L0 (no locks)
  stats.initial_factor_ms = msSince(t_phase);

  if (all_solved) {
    // Tier-5 gate diagnostic (see QuantizeStats): do the raw seamless solve's
    // folds co-locate with spurious singularity pairs? The folded list's count
    // feeds the (unchanged) ARAP gate below.
    Vector<int> foldedInit;
    collectFoldedPar([&](int f) { return faceJacFast(f) <= 0.0; }, foldedInit);
    initFolds = int(foldedInit.size());
    stats.seamless_folds = initFolds;

    Vector<int> pairVerts;
    SingularityPairStats sps = findSingularityPairs(m, 2, &pairVerts);
    stats.num_singularities = sps.num_singularities;
    stats.spurious_pairs = sps.close_pairs;

    if (initFolds > 0 && pairVerts.size() > 0) {
      auto eachNeighbor = [&](int v, auto &&fn) {
        int e0 = m.v.e[v];
        if (e0 == ELEM_NONE) {
          return;
        }
        int ec = e0;
        do {
          int side = m.e.vs[ec][0] == v ? 0 : 1;
          fn(m.e.vs[ec][side ^ 1]);
          ec = mesh::diskEdge(m.e.disk[ec][side * 2 + 1]);
        } while (ec != e0);
      };
      // Multi-source BFS: mark verts within kFoldHops of any paired pole,
      // then count folded faces touching a marked vert.
      constexpr int kFoldHops = 3;
      litestl::util::BoolVector<> nearPair;
      nearPair.resize(int(m.v.capacity()));
      nearPair.clear();
      Vector<int> front;
      for (int v : pairVerts) {
        if (!nearPair.set(v, true)) {
          front.append(v);
        }
      }
      int frontier = 0;
      for (int hop = 0; hop < kFoldHops; hop++) {
        int end = int(front.size());
        for (int i = frontier; i < end; i++) {
          eachNeighbor(front[i], [&](int vn) {
            if (!nearPair.set(vn, true)) {
              front.append(vn);
            }
          });
        }
        frontier = end;
      }
      int near = 0;
      for (int f : foldedInit) {
        int c0 = m.l.c[m.f.l[f]], cc = c0;
        bool hit = false;
        do {
          if (nearPair[m.c.v[cc]]) {
            hit = true;
            break;
          }
          cc = m.c.next[cc];
        } while (cc != c0);
        near += hit ? 1 : 0;
      }
      stats.seamless_folds_near_pairs = near;
    }
  }
}

void QuantizeSolver::untangleArap()
{
  // ARAP untangle fallback (see QuantizeParams::untangle_fold_threshold). The
  // seam-consistency penalty folds the field-aligned map where the field curls
  // (folds scale directly with lam_seam: ~0% at 0.1, ~34% at 1e6 on a rounded
  // blob). A single low-lam_seam solve is injective but not seamless (integers
  // can't lock). So when the field-aligned solve folds too much, walk lam_seam up
  // geometrically from a low weight, re-solving and ARAP-retargeting every face to
  // the nearest rotation of its realized Jacobian at each step: the map starts
  // injective and stays injective as the seams tighten back to seamless.
  const double untangle_thresh = params.untangle_fold_threshold;
  double initFoldFrac = m.f.count ? double(initFolds) / m.f.count : 0.0;
  Clock::time_point t_phase = Clock::now();
  if (all_solved && untangle_thresh > 0.0 && initFoldFrac > untangle_thresh) {
    const double lam_hi = lam_seam, lam_lo = 0.1;
    const int steps = 16, inner = 3;
    rot_all = true; // retarget every face to nearest rotation (pure ARAP)
    const double dev_end = std::clamp(params.untangle_field_max_dev, 0.0, QUARTER_PI);
    double mult = std::pow(lam_hi / lam_lo, 1.0 / steps);
    double lam = lam_lo;
    for (int sIdx = 0; sIdx <= steps && all_solved; sIdx++) {
      lam_seam = (sIdx < steps) ? lam : lam_hi;
      // Budget schedule: free (45 deg) for the first quarter of the
      // continuation (the low-lam retarget needs full untangling power —
      // tightening earlier re-folds the map), then linear to dev_end by the
      // final step (tightening only at the end can no longer realign).
      double tfrac = std::clamp((double(sIdx) / steps - 0.25) / 0.75, 0.0, 1.0);
      rot_max_dev = QUARTER_PI + (dev_end - QUARTER_PI) * tfrac;
      // faceW == 1 and geometry static here: the matrix changes only with
      // lam_seam, so refactor once per lam step (k == 0) and re-solve the
      // retargeted RHS against the kept factor for the inner iterations.
      for (int k = 0; k < inner && all_solved; k++) {
        rebuildBase(sIdx == 0 && k == 0);
        all_solved &= (k == 0) ? solveAll(true) : solveRhs();
      }
      if (progressDue()) {
        std::printf("[quantize_progress] phase=arap step=%d/%d refactors=%d "
                    "elapsed=%.1fs\n",
                    sIdx + 1,
                    steps + 1,
                    stats.full_refactors,
                    msSince(t_total) / 1000.0);
      }
      lam *= mult;
    }
    lam_seam = lam_hi;
    rot_max_dev = dev_end;
    // rot_all stays on so the post-rounding injectivity pass keeps retargeting
    // residual folds to rotations rather than the (re-folding) field angle.
  }
  stats.arap_ms = msSince(t_phase);
}

void QuantizeSolver::roundIntegers()
{
  if (params.eliminate && elim.built) {
    if (!params.lattice_round || !roundLattice()) {
      roundEliminated();
    }
    return;
  }
  // Greedy maximal-independent-set rounding (Bommes 2013): solve seamlessly, lock
  // a batch of sides, re-solve so the rest absorb the integers, repeat. Rounding
  // all sides at once breaks loop closure (independent rounding is not a
  // cocycle); the batch must be *vertex-independent* (no two sides share an
  // endpoint vertex) so no interior one-ring loop has two of its spokes rounded
  // together. Most-confident-first within each round, re-solve, repeat.
  const double tau = params.confidence_radius; // only lock sides this close to int

  stats.iters = 0;
  // Rounding-phase solver split = deltas of the primitive accumulators.
  const double snap_assemble = assemble_acc, snap_refactor = refactor_acc,
               snap_updown = updown_acc, snap_backsolve = backsolve_acc;
  Clock::time_point t_phase = Clock::now();
  if (S > 0 && all_solved) {
    // Endpoint vertices of each side, for the vertex-independence test.
    Vector<int> sv0, sv1;
    sv0.resize(S);
    sv1.resize(S);
    for (int s = 0; s < S; s++) {
      int e = g.edge[s];
      sv0[s] = m.e.vs[e][0];
      sv1[s] = m.e.vs[e][1];
    }
    Vector<int> newLocks;
    Vector<double> frac;
    Vector<float2> avg;
    frac.resize(S);
    avg.resize(S);
    std::unordered_set<int> usedV;
    int remaining = S;
    // Sides incident to each class (CSR; per-side duplicates harmless). After a
    // converged GS round only sides reading a visited class can have moved, so
    // the confidence re-sort is incremental (plans/miq.md Q2).
    Vector<int> clsOfs, clsSides;
    clsOfs.resize(M + 1);
    for (int c = 0; c <= M; c++) {
      clsOfs[c] = 0;
    }
    for (int s = 0; s < S; s++) {
      clsOfs[g.cla[s] + 1]++;
      clsOfs[g.clb[s] + 1]++;
      clsOfs[g.cla2[s] + 1]++;
      clsOfs[g.clb2[s] + 1]++;
    }
    for (int c = 0; c < M; c++) {
      clsOfs[c + 1] += clsOfs[c];
    }
    clsSides.resize(clsOfs[M]);
    {
      Vector<int> fill;
      fill.resize(M);
      for (int c = 0; c < M; c++) {
        fill[c] = 0;
      }
      for (int s = 0; s < S; s++) {
        int cls[4] = {g.cla[s], g.clb[s], g.cla2[s], g.clb2[s]};
        for (int k = 0; k < 4; k++) {
          clsSides[clsOfs[cls[k]] + fill[cls[k]]++] = s;
        }
      }
    }
    // Confidence priority queue (Q2): lazy min-heap keyed (frac, side) — the
    // side tie-break replaces std::sort's unspecified tie order. An entry is
    // current iff its gen matches sgen[side]; stale pops drop silently.
    struct HeapEnt {
      double frac;
      int side, gen;
    };
    auto heapAfter = [](const HeapEnt &a, const HeapEnt &b) {
      return a.frac != b.frac ? a.frac > b.frac : a.side > b.side;
    };
    Vector<HeapEnt> heap, stash;
    Vector<int> sgen, sdirtyList;
    Vector<char> sdirty;
    sgen.resize(S);
    sdirty.resize(S);
    for (int s = 0; s < S; s++) {
      sgen[s] = 0;
      sdirty[s] = 0;
    }
    auto pushSide = [&](int s) {
      double ax, ay;
      frac[s] = sideAvg(s, ax, ay);
      avg[s] = float2(float(ax), float(ay));
      heap.append(HeapEnt{frac[s], s, ++sgen[s]});
      std::push_heap(heap.data(), heap.data() + heap.size(), heapAfter);
      stats.resort_keys++;
    };
    auto rebuildHeap = [&]() { // direct solves rewrite x: re-key everything
      heap.clear();
      for (int s = 0; s < S; s++) {
        if (!fixed[s]) {
          double ax, ay;
          frac[s] = sideAvg(s, ax, ay);
          avg[s] = float2(float(ax), float(ay));
          heap.append(HeapEnt{frac[s], s, ++sgen[s]});
          stats.resort_keys++;
        }
      }
      std::make_heap(heap.data(), heap.data() + heap.size(), heapAfter);
      stats.resort_full++;
    };
    auto dirtyTouched = [&]() { // converged GS round: re-key visited classes only
      for (int qi = 0; qi < int(gsSeenList.size()); qi++) {
        int cls = gsSeenList[qi] / 2;
        for (int p = clsOfs[cls]; p < clsOfs[cls + 1]; p++) {
          int s = clsSides[p];
          if (!fixed[s] && !sdirty[s]) {
            sdirty[s] = 1;
            sdirtyList.append(s);
          }
        }
      }
      for (int qi = 0; qi < int(sdirtyList.size()); qi++) {
        pushSide(sdirtyList[qi]);
        sdirty[sdirtyList[qi]] = 0;
      }
      sdirtyList.clear();
      stats.resort_incr++;
    };
    // Each round locks an independent set (a vertex can't repeat), so the worst
    // case is one side per round; cap generously above S. DIRECT strategy runs
    // zero greedy rounds — everything locks at once in the block below.
    const bool greedy = params.rounding == RoundingStrategy::GREEDY;
    const int max_rounds = greedy ? S + 8 : 0;
    if (greedy && params.test_split_chain && elim.built) {
      // The first branch with two sides, and two of its sides.
      Vector<int> firstSide;
      firstSide.resize(elim.numBranches);
      for (int b = 0; b < elim.numBranches; b++) {
        firstSide[b] = -1;
      }
      int s1 = -1, s2 = -1;
      for (int s = 0; s < S && s2 < 0; s++) {
        const int b = elim.sideBranch[s];
        if (b < 0) {
          continue;
        }
        if (firstSide[b] < 0) {
          firstSide[b] = s;
        } else {
          s1 = firstSide[b];
          s2 = s;
        }
      }
      if (s2 >= 0) {
        double ax, ay;
        sideAvg(s1, ax, ay);
        const GInt k1 = {int64_t(std::round(ax)), int64_t(std::round(ay))};
        // On the branch value: t_b = i^-e1 k1; shift it by one unit for s2.
        GInt tb = gmul(gunit(-elim.sideExp[s1]), k1);
        tb.a += 1;
        const GInt k2 = gmul(gunit(elim.sideExp[s2]), tb);
        g.t_int[s1] = float2(float(k1.a), float(k1.b));
        g.t_int[s2] = float2(float(k2.a), float(k2.b));
        fixed[s1] = fixed[s2] = 1;
        remaining -= 2;
        newLocks.clear();
        newLocks.append(s1);
        newLocks.append(s2);
        all_solved &= solveRound(newLocks);
      }
    }
    if (greedy) {
      rebuildHeap(); // round 1 keys against the initial/ARAP-settled x
    }
    for (int iter = 1; iter <= max_rounds && remaining > 0; iter++) {
      stats.iters = iter;
      // Most-confident first; greedily lock a vertex-independent batch.
      usedV.clear();
      newLocks.clear();
      stash.clear();
      int locked = 0;
      while (heap.size() > 0) {
        std::pop_heap(heap.data(), heap.data() + heap.size(), heapAfter);
        HeapEnt e = heap.pop_back();
        int s = e.side;
        if (fixed[s] || e.gen != sgen[s]) {
          continue; // stale: locked earlier or re-keyed since this push
        }
        // Lock only confident sides (within tau); always allow the single most
        // confident (locked==0) so a round with nothing within tau still
        // progresses. Pops ascend, so once past tau the rest are too.
        if (locked > 0 && e.frac > tau) {
          stash.append(e);
          break;
        }
        if (usedV.count(sv0[s]) || usedV.count(sv1[s])) {
          stash.append(e); // shares a one-ring with a side locked this round
          continue;
        }
        g.t_int[s] = float2(std::round(avg[s][0]), std::round(avg[s][1]));
        fixed[s] = 1;
        newLocks.append(s);
        usedV.insert(sv0[s]);
        usedV.insert(sv1[s]);
        remaining--;
        locked++;
      }
      for (int qi = 0; qi < int(stash.size()); qi++) { // unlocked pops persist
        heap.append(stash[qi]);
        std::push_heap(heap.data(), heap.data() + heap.size(), heapAfter);
      }
      if (locked == 0) {
        break;
      }
      if (!solveRound(newLocks)) { // local GS tier, else updown + back-solve
        all_solved = false;
        break;
      }
      if (progressDue()) {
        std::printf("[quantize_progress] phase=round iter=%d locked=%d/%d "
                    "updowns=%d refactors=%d gs_rounds=%d elapsed=%.1fs\n",
                    iter,
                    S - remaining,
                    S,
                    stats.updowns,
                    stats.full_refactors,
                    stats.gs_rounds,
                    msSince(t_total) / 1000.0);
      }
      if (remaining > 0) {
        if (xIsLocal) {
          dirtyTouched();
        } else {
          rebuildHeap();
        }
      }
    }
    // Lock any sides the rounds never reached (all of them under DIRECT), then
    // realize once more. This final solve is always direct: everything
    // downstream (fold tests, Tier-1b residuals, the reported residual) must
    // see the exact solution, never a GS approximation.
    newLocks.clear();
    for (int s = 0; s < S; s++) {
      if (!fixed[s]) {
        double ax, ay;
        sideAvg(s, ax, ay);
        g.t_int[s] = float2(float(std::round(ax)), float(std::round(ay)));
        fixed[s] = 1;
        newLocks.append(s);
      }
    }
    if (params.use_local_gs) {
      for (int i = 0; i < int(newLocks.size()); i++) {
        appendLockToSystem(newLocks[i]);
      }
    }
    if (all_solved && (newLocks.size() > 0 || xIsLocal)) {
      all_solved &= solveAll(false); // incremental: updown all pending locks
      xIsLocal = false;
    }
  }
  stats.rounding_ms = msSince(t_phase);
  stats.round_assemble_ms = assemble_acc - snap_assemble;
  stats.round_refactor_ms = refactor_acc - snap_refactor;
  stats.round_updown_ms = updown_acc - snap_updown;
  stats.round_backsolve_ms = backsolve_acc - snap_backsolve;
}

} // namespace sculptcore::remesh::quantize_internal
