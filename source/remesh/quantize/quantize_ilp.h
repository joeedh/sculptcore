#pragma once

/* Integer quantization (M5) — the spiral-elimination step.
 *
 * M4 gives a seamless (u, v) whose cut-edge transitions are 90-degree rotations
 * plus *real* translations. Spirals appear precisely when those translations are
 * non-integer: an iso-line drifts each time it crosses a cut and never closes. We
 * snap every cut translation to an integer, producing an integer-grid map (IGM)
 * in which every iso-line closes.
 *
 * Method: rebuild the M4 coupled system in the 2M class space x = (U_0, V_0, U_1,
 * V_1, ...). The base cotangent Dirichlet term keeps the map close to M4; for
 * each cut edge a penalty lambda * || B x_b - A x_a - k_e ||^2 pulls its realized
 * translation toward the current integer target k_e (A, B are the gauge/period
 * 90-degree rotations). We solve, lock a vertex-independent batch of confident
 * sides onto integers, and re-solve until every translation is integral. The
 * factor is maintained incrementally across rounds (each lock is a low-rank
 * update, not a fresh factorization). When integrality is reached the IGM is
 * valid (no spirals); if it cannot be reached
 * (over-constrained), we keep the best real-valued result and report feasible =
 * false — a usable, non-crashing fallback. Writes .remesh.c.uv (updated float2)
 * and .remesh.e.translation_q (int2), both TEMP. */

#include "remesh/param/cut_graph.h"

namespace sculptcore::mesh {
struct Mesh;
}

namespace sculptcore::remesh {

/* Rounding strategy (plans/miq.md Q4). GREEDY is Bommes most-confident-first
 * batching with re-solves — the quality default. DIRECT rounds every side off
 * the initial seamless solve in one shot ("fast but far from optimal"): a fast
 * path for clean inputs and the oracle GREEDY must never lose to. A third,
 * exact tier (CoMISo's Gurobi/CPLEX slot) is deliberately unbuilt — Tier-1b's
 * ±1 search is its embryonic local form; add it here if it ever pays. */
enum class RoundingStrategy { GREEDY = 0, DIRECT = 1 };

/** Where computeQuantization returns early with the stats measured so far. The
 * result is for measurement only: integers are not final and the uv is not an
 * integer-grid map. */
enum class QuantizeStop : int {
  NONE = 0,     // run every stage
  SEAMLESS = 1, // after the initial real-valued seamless solve
  ARAP = 2,     // after the ARAP untangle continuation
  ROUND = 3,    // after cone locks and integer rounding, before any fold repair
};

struct QuantizeParams {
  float target_edge_length = 0.1f; // world-space target quad spacing
  CutGraphParams cut;              // cut-graph tree mode (experiment knob)
  QuantizeStop stop_after = QuantizeStop::NONE;
  bool use_density = false;        // scale spacing by 1/sqrt(.remesh.v.density)
  float gauge_eps = 1e-9f;         // Tikhonov shift for solver conditioning
  double integer_tol = 1e-4;       // max ||t - round(t)|| accepted as integral
  double max_lambda = 1e8;         // penalty ceiling; small values force fallback
  // Greedy-rounding confidence radius: lock a side only once its realized
  // translation is within this of an integer. Larger = fewer rounds/solves (the
  // dominant cost); past ~0.3 it adds a few irregular vertices. 0.3 is the
  // quality-neutral knee (bit-identical to the old per-side 0.1). Measured
  // better than CoMISo's cumulative error budget here (plans/miq.md Q3).
  double confidence_radius = 0.3;
  // Local-injectivity stiffening rounds, run after the integers lock. The linear
  // MIQ map can fold where curvature concentrates (cap/crease cones); each round
  // ramps a Dirichlet+RHS weight on folded faces + their 1-ring to pull them flat,
  // keeping the lowest-fold result that is still within integer_tol of the grid.
  // Stops early once folds plateau, so a generous count is cheap. 0 disables.
  int inj_iters = 25;
  // Tier-1b seam-integer relaxation rounds, run right after rounding (before the
  // injectivity stiffening). A fold wedged at a cut often clears if one incident
  // cut-edge translation is nudged by +/-1; we try each fold-adjacent side's four
  // unit moves with a cheap RHS-only re-solve and keep a move only when it strictly
  // drops the fold count *and* the integer residual stays feasible (so loop closure
  // / no-spiral is preserved). 0 disables. Bounded work: fold-adjacent sides only.
  int seam_relax_iters = 4;
  // Engage Tier-1b only once residual folds are numerous (the dense-organic
  // regime). A handful of isolated folds are cosmetic singularity-cone artifacts
  // that already extract cleanly; perturbing their integers to chase the proxy
  // fold count can shuffle the grid into a *different* valid map that extracts
  // slightly worse. Many clustered folds are the genuine tangle Tier-1b clears.
  int seam_relax_min_folds = 100;
  // Tier-3 local fold-patch re-parametrization, run after the global injectivity
  // pass. Folds wedged between locked seams survive the global stiffening; this
  // instead *moves* each fold patch's interior (non-seam, non-boundary) classes to
  // remove the inversion, minimizing the convex fold-removal energy
  // sum_t max(0, delta - signed_area_t)^2 (area linear in each class -> convex, so
  // it reaches the global optimum for the pinned patch boundary). Accept only when
  // total folds drop. local_untangle_iters = gradient-descent steps (0 disables);
  // local_untangle_grow = neighbor rings added around each folded face (boundary
  // pinned), giving the interior slack to flatten.
  int local_untangle_iters = 80;
  int local_untangle_grow = 2;
  // ARAP untangle fallback. The exactly-seamless map folds wherever the cross
  // field curls (the seam-consistency penalty fights the field there). On clean
  // inputs that is a few percent; on rounded organic blobs it can reach a third
  // of the faces and break extraction. When the post-seamless fold fraction
  // exceeds this, walk the seam penalty up from a low (injective) weight,
  // retargeting every face to the nearest rotation of its realized Jacobian each
  // step, so the map starts injective and stays injective as the seams tighten.
  // 0 disables (field-aligned only). 0.10 matches the extraction fold gate.
  double untangle_fold_threshold = 0.10;
  // Max angular deviation (radians) the ARAP untangle retarget may keep from
  // the nearest field-aligned rotation. Scheduled from free (45 deg) at the low
  // seam weight down to this by the final step, so the map untangles first and
  // realigns as the seams tighten. >= pi/4 = legacy unclamped retarget.
  double untangle_field_max_dev = 0.17453293; // 10 degrees
  // Local Gauss-Seidel re-solve tier (plans/miq.md Q1). After each rounding
  // batch, try a work-queue GS relaxation seeded at the locked sides' classes
  // before paying for the direct path; escalate on a visit cap. Backend-agnostic
  // (the bigger win is WASM, which otherwise refactorizes every round).
  bool use_local_gs = true;
  // See RoundingStrategy. DIRECT skips the greedy round loop entirely: all
  // sides lock at once off the seamless/ARAP-settled solve, one re-solve.
  RoundingStrategy rounding = RoundingStrategy::GREEDY;
  // Native rounding: a rank-k cholmod_updown costs ~O(k * etree-path); above
  // this many pending update columns (4 per locked side) a full numeric
  // re-factorization is cheaper than the incremental update.
  int updown_max_cols = 256;
  // Native: let CHOLMOD_AUTO pick supernodal (BLAS-3) factorization, keeping a
  // lazy simplicial clone for cholmod_updown. Off by default: even with the
  // threaded OpenBLAS (+ the blas_threads cap) it measured ~4x slower on
  // corpus-scale systems (refactor-heavy ARAP/stiffening, fronts too small to
  // amortize BLAS-3); it wins ~2.3x end-to-end only from ~18k classes up
  // (synthetic sphere sweep). Flip per-run for large systems.
  bool use_supernodal = false;
  // Lock one class of every lock-set cone to Z^2 before side rounding, in halving
  // batches with a re-solve between them (plans/quad-cone-lattice). GREEDY only.
  bool cone_lattice = false;
  // Also put index +2 (valence-2) cones in the lock set. The extractor has no
  // doublet handling, so this is a measurement arm, not a default.
  bool cone_lock_plus2 = false;
  // Eliminate the closure rows exactly and round only the free unknowns (cone
  // positions and free cycles); every side translation is derived
  // (plans/quad-closure-elimination). Implies cone_lattice.
  bool eliminate = false;
  // Round the elimination's free unknowns together as a small integer least-squares
  // problem instead of one by one. Needs eliminate; falls back to one by one on a
  // map too large for the dense problem.
  bool lattice_round = false;
  // With lattice_round: relative RMS stretch that may be spent to make a grid line
  // that returns beside its start close into a ring. 0 holds no rings.
  double ring_stretch = 0.0;
  // Test hook: derive the integers from this many random assignments of the
  // elimination's free unknowns and count rows they leave nonzero.
  int elim_selftest = 0;
  // Test hook: before GREEDY rounding, lock two sides of one branch to
  // integers that do not close (the fox seed 5 split-chain pattern).
  bool test_split_chain = false;
  // Test hook: abort the elimination build, which must fall back to GREEDY
  // with cone locks.
  bool test_elim_abort = false;
};

struct QuantizeStats {
  int num_faces = 0;
  int num_corners = 0;
  int num_classes = 0;
  int num_cut_edges = 0;
  double max_integer_residual = 0.0; // max ||t_e - round(t_e)|| over cut edges
  double max_loop_closure = 0.0;     // max one-ring closure residual (no-spiral)
  double min_jacobian = 0.0;         // min per-face det(grad u, grad v)
  int parametrization_folds = 0;     // faces with det(grad u, grad v) <= 0 (pre-extract)
  // Field alignment of the final map: |angle(grad u) - theta| mod 90 deg,
  // area-weighted over faces with a usable gradient. frac = area fraction
  // beyond 22.5 deg (closer to the diagonal than to the field).
  double field_dev_mean_deg = 0.0;
  double field_dev_max_deg = 0.0;
  double field_dev_frac = 0.0;
  int iters = 0;         // greedy rounding rounds run
  bool solved = false;   // linear solves succeeded with finite results
  bool feasible = false; // sides and locked cones within integer_tol (no spirals)

  int stopped_after = 0; // QuantizeStop the run returned at; 0 = ran to the end
  // Lock-set cones' chart-position distance to the nearest Z^2 point, measured
  // on the final x (cells). A cone far from a lattice point extracts as a hole.
  int cone_gap_n = 0;
  int cone_gap_over_quarter = 0; // cones more than 0.25 cell off the lattice
  double cone_gap_max = 0.0;
  double cone_gap_mean = 0.0;

  // Tier-5 gate diagnostic, measured on the raw seamless solve: pairs =
  // opposite-index poles within 2 vertex hops; near_pairs = folded faces
  // touching a vert within 3 hops of a paired pole (fold/pair co-location).
  int num_singularities = 0;
  int spurious_pairs = 0;
  int seamless_folds = 0;
  int seamless_folds_near_pairs = 0;

  // Rounding-loop profile (plans/miq.md Q0). Counts are deterministic; the _ms
  // wall-clocks are volatile and must stay out of corpus metrics.csv (they are
  // surfaced via the manifest "run" block / results.json only).
  int full_refactors = 0; // full numeric factorizations (analyze excluded)
  int updowns = 0;        // incremental rank-update applications (native only)
  int simp_refreshes = 0; // supernodal->simplicial factor clones (native only)
  int back_solves = 0;    // RHS solves against the factor (a probe batch = 1)
  int tier1b_probes = 0;  // Tier-1b +/-1 trial solves (settles excluded)
  // Fold-repair effect (plans/quad-cone-lattice, Phase 0a):
  int tier1b_accepts = 0;    // Tier-1b moves kept
  int stiffen_fold_drop = 0; // folds removed by the injectivity stiffening
  int tier3_movable = 0;     // classes Tier-3 was free to move
  int tier3_accepted = 0;    // Tier-3 patch solves kept (they strictly cut folds)
  int tier3_fold_drop = 0;   // folds removed by an accepted Tier-3 patch solve
  // Cone lock set (plans/quad-cone-lattice). Closed-fan cones with K = +-1 or
  // index -2 form the lock set; the rest are counted by why they are left out.
  int cones_lockset = 0;  // cones in the lock set
  int cones_open = 0;     // pole_index != 0 on an open (boundary/non-manifold) fan
  int cones_outside = 0;  // closed-fan cones outside the lock set (+2, K = 0)
  // Cone locks (QuantizeParams::cone_lattice).
  int cones_locked = 0;         // lock-set cones locked to Z^2
  int cone_lock_batches = 0;    // halving batches (each one full re-solve)
  int cone_lock_unforced = 0;   // closed components left with one cone unlocked
  double cone_shift_sum = 0.0;  // cells from each pre-lock position to its target
  double cone_shift_max = 0.0;
  double max_cone_residual = 0.0; // max over locked cones' corners of |x - Z^2|
  int cone_lock_coincident = 0; // locked pairs on the same or an adjacent point
  double lock_cones_ms = 0.0;
  // Closure elimination (plans/quad-closure-elimination). Rows are per closed
  // fan; the row-less counts say why a vertex has none.
  int elim_rows = 0;
  int elim_rowless_open = 0;
  int elim_rowless_misoriented = 0;
  int elim_rowless_multifan = 0;
  int elim_rowless_unlocked = 0;
  int elim_pinned = 0;           // K != 0 fans holding a gauge pin (row T = 0)
  int elim_branches = 0;         // side groups after merging through 2-spoke fans
  int elim_branches_zero = 0;    // forced to zero by leaf trimming or a chain loop
  int elim_junctions = 0;        // row nodes left with a live branch
  int elim_free_cones = 0;       // lock-set cones with a row (integer unknowns)
  int elim_free_branches = 0;    // branches off the spanning tree
  int elim_root_relations = 0;   // components with no row-less node
  int elim_root_dependent = 0;   // root relations that reduced to zero
  int elim_root_div_max = 0;     // largest (1 + i) power a relation was divided by
  double elim_row_check = 0.0;   // max realized row residual (emitter check)
  int closure_rows_violated = 0; // regular rows nonzero on the final integers
  int cone_row_violations = 0;   // cone rows with no Z^2 solution, or off coneK
  bool elim_closure_exact = false;
  bool elim_aborted = false;
  int elim_selftest_failures = 0; // rows left nonzero by QuantizeParams::elim_selftest
  // Distance from a derived side's integer to its realized translation when
  // its last dependency rounds (before the re-solve), and from each root
  // relation's derived pivot to its realized value.
  double elim_derived_gap_max = 0.0;
  double elim_derived_gap_sum = 0.0;
  int elim_derived_sides = 0;
  double elim_pivot_gap_max = 0.0;
  // Max |x_incremental - x_refactor| after each elimination round, measured
  // only under QuantizeParams::elim_selftest.
  double elim_solve_check = 0.0;
  double elim_ms = 0.0;
  // QuantizeParams::lattice_round: integers rounded, and the energy rounding added.
  int lattice_unknowns = 0;
  double lattice_energy = 0.0;
  // Ring classes seen, closed, and left open as too costly or not solvable.
  int rings_found = 0;
  int rings_held = 0;
  int rings_refused = 0;
  int lattice_collapsed = 0; // nearby cone pairs the rounding merged or swapped
  // Local-GS tier (Q1): the Q5 decision data. touched = distinct components a
  // single attempt visited (how far the lock's influence spread); visits/touched
  // is the mean revisit factor (GS convergence rate vs the 1e6 seam coupling).
  int gs_rounds = 0;        // lock batches attempted on the local tier
  int gs_converged = 0;     // attempts that drained within the visit cap
  int gs_visits = 0;        // component relaxations summed over attempts
  int gs_touched_total = 0; // distinct touched components summed over attempts
  int gs_touched_max = 0;   // largest single-attempt touched set
  // Confidence re-sort (Q2): rounds that re-keyed everything (direct solves)
  // vs incrementally from the GS touched-set, and total side re-keys.
  int resort_full = 0;
  int resort_incr = 0;
  int resort_keys = 0;
  double total_ms = 0.0;           // whole computeQuantization call
  double setup_ms = 0.0;           // seamless system + quant graph build
  double initial_factor_ms = 0.0;  // first seamless solve (analyze+factor+solve)
  double arap_ms = 0.0;            // ARAP untangle continuation
  double rounding_ms = 0.0;        // greedy rounding loop incl. leftover locks
  double round_assemble_ms = 0.0;  //   matrix assembly within rounding
  double round_refactor_ms = 0.0;  //   full refactors within rounding
  double round_updown_ms = 0.0;    //   rank updates within rounding
  double round_backsolve_ms = 0.0; //  RHS solves within rounding
  double convert_ms = 0.0;         // supernodal->simplicial refreshes (whole call)
  double gs_ms = 0.0;              //   local-GS attempts within rounding
  double tier1b_ms = 0.0;          // seam-integer relaxation
  double stiffen_ms = 0.0;         // injectivity stiffening rounds
  double tier3_ms = 0.0;           // local fold-patch re-parametrization
};

/* Quantize the seamless parametrization to an integer-grid map. Builds the
 * cross field / cut graph / seamless system internally (does not require M4 to
 * have run). Thaws topology + recomputes normals. */
QuantizeStats computeQuantization(mesh::Mesh &m, const QuantizeParams &params);

} // namespace sculptcore::remesh
