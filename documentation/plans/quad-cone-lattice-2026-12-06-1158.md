# Plan: put every cone on the integer lattice in M5

Status: pressure-tested on 2026-12-06 by three adversarial reviews (per-phase
buildability, semantics and correctness, cross-cutting seams and gates). Their
findings are folded in below; the last section records what changed. Phase 0a
landed (b35ceac). Phase 0c found that M5 realizes every quarter-index cone with
the opposite holonomy (see "Phase 0c result"). The user approved fixing it first;
the fix is 5e9a63b, with its test follow-ups in the next commit (see "Rotation fix
results"). Phase 0b is re-run on the fixed pipeline (see "Phase 0b/0d on the fixed
pipeline"), and Phase 1 landed default-off (see "Phase 1 result").

## Goal

Make M5 (source/remesh/quantize/) place every representable singularity at an
integer point of its chart, so the extractor stops meeting cones at cell centres.
Cones at half-integer points are the largest measured source of spurious cap rims
in the quad remesher.

## Why

The dual-extraction plan's Phase 0 (documentation/plans/quad-dual-extraction-2026-12-05-2328.md,
"Phase 0 results") measured where the extractor's holes come from. On fox and
anime-girl (`target-quads 15000, pre-remesh 1`, seeds 1–5):

- 89% of capped rims have a cone on a half-integer or mixed lattice point near
  them, and 70% of those also have folded faces near them. Cones are dense (one
  per six quads), so proximity attribution cannot separate the two causes.
- Turning fold repair off adds 13% more folds and changes the rim count by under
  1%, so folds do not drive the rim count.
- About half of all ±1 cones sit on (Z + 1/2)². On fandisk, 40 cones sit there
  and 40 rims are attributed to them. On rockerarm the counts are 44 and 38.
- Cones on Z² leave fewer rims, but not none. On fox and anime-girl, 266 rims are
  attributed to 6587 ±1 cones on Z² (4%). On fandisk the rate is 24%, on
  rockerarm 20% and on simple-closed 50%.

No code in source/remesh/quantize/ or source/remesh/param/ constrains cone
positions.

## How a cone's position is set today

The cut graph is the cotree of a dual spanning forest (param/cut_graph.h), so
every interior manifold vertex lies on the cut. A vertex's corners fall into one
corner class per sector between its incident cut edges. Each cut edge is a side
with one integer translation `t_e` (quantize/t_mesh.h). Crossing it maps one class
to the next by a quarter-turn rotation plus a translation; in gauged coordinates
the map is `x -> R(gb) (R(p - ga) x + t_e)`.

Composing the crossings once around a vertex gives `x -> R^K x + T`. The walk
returns to the class it started from, so the class value is a fixed point of that
map, which the class formulation enforces without any explicit constraint.

- At a regular vertex `K = 0` and `T = 0`. This is loop closure.
- A cone with `K = 1` sits at `((T0 - T1)/2, (T0 + T1)/2)`, and a cone with
  `K = -1` sits at `((T0 + T1)/2, (T1 - T0)/2)`. Both coordinates are integers
  when `T0 + T1` is even and both are half-integers when it is odd.
- At a cone with `K = 2`, the fixed point is `T/2`, which is on Z² only when both
  components of `T` are even.
- At a vertex with `K = 0` mod 4 and a nonzero index, `T = 0` and the integers do
  not determine the position.

A quarter turn maps `(a, b)` to `(-b, a)` and keeps the parity of `a + b`, so the
parity of `T0 + T1` is the sum of the parities of `t.x + t.y` over the cone's
incident sides.

The greedy rounding locks sides in vertex-independent batches, each to the
nearest integer (quantize_ilp_round.cc). The last unlocked side at a cone is free
to take any value, because the cone's class is continuous, and rounding it to its
nearest integer picks the parity of `T0 + T1` arbitrarily. That is why about half
the ±1 cones land on (Z + 1/2)².

## Constraints on the fix

- On a closed component the seam constraints force the holonomy around all cones
  to compose to the identity. That gives two linear relations among the cone
  positions, `sum_i P_i (I - R^{K_i}) Q_i c_i = 0`, where `P_i` and `Q_i` are
  quarter-turn frame changes. A model of the code's own formulation measured the
  rank of the cone coordinates over seamless maps at `2n - 2` on a closed cube
  (n = 8) and on a 182-cone icosphere. A torus loses the relations only when its
  handle holonomies rotate. Cones are therefore not independent unknowns, and
  rounding every cone to its nearest Z² point at once breaks the relations by an
  integer vector: on the closed cube, 154 of 200 random seamless maps had no
  integral solution.
- The mod-2 shadow of the relation is a parity invariant. On a closed component
  the number of ±1 cones on (Z + 1/2)² plus the number of `K = 2` cones at mixed
  positions is even. Moving every cone to Z² respects it.
- When all but one ±1 cone of a closed component sit on Z², the relation forces
  the last one onto Z² as well, because the sum of the others lies in the even-sum
  lattice and `(I - R)^{-1}` maps that lattice onto Z².
- On components with a boundary, or with a non-manifold slit, the relations
  vanish, but the rounding misfit then flows into the translation holonomy around
  the boundary loops instead of disappearing. Locking all cones at once there
  would put a dislocation of about `sqrt(n/3)` cells (about 25 cells on fox) at a
  hole.
- A global shift of every class by `(1/2, 1/2)` keeps every transition integral
  and swaps Z² and (Z + 1/2)² for every cone. Only the relative coset is intrinsic.
  The per-component pin holds one regular class at the origin (a 1e6 diagonal with
  zero RHS), which is on Z², so locking to Z² does not fight it.

## Design: batched cone locks before side rounding

A new stage `lockCones()` runs between `untangleArap()` and `roundIntegers()`.
It locks one class per cone to a point of Z² with the penalty a side lock uses,
`lam_fix * ||x_c - k_c||²`, in batches with a re-solve between batches:

- Each batch locks at most half of each component's remaining unlocked cones,
  most confident first (smallest distance to the nearest Z² point), with ties
  broken by vertex id.
- On a closed component the last ±1 cone is never locked by rounding. Its position
  is forced onto Z² once the others are locked, and the stage then locks it at that
  forced position.
- A closed component whose lock set has no ±1 cone can leave its last cone off Z².
  The stage reports this as `cone_lock_unforced` and leaves that cone unlocked.

The model measured this halving schedule on the 182-cone sphere. The lock misfit
was 4e-14, the mean cone move 0.45 cells and the largest 1.3–1.6 cells. A single
batch left a misfit of 1–2e-2 cells, a hundred times `integer_tol`. Locking all
but one cone at once was exact, but the free cone jumped 1.8–7.8 cells, a jump
that grows like `sqrt(n)`. Bommes et al. 2009 (MIQ) also round singularities
greedily with re-solves.

A cone lock adds only to the diagonal entries `(2c, 2c)` and `(2c+1, 2c+1)`. The
Tikhonov shift already gives every diagonal a recorded slot, so the sparsity
pattern does not change and WASM's analyze-once stays valid. The native updown
path and the local Gauss-Seidel tier count and seed sides only, so each cone batch
re-solves with `solveAll(true)`, a full refactor. That costs about `log2(n)`
refactors (about 11 on fox at roughly 94 ms each, against 106 s of quantize time).
Rank-2 updown columns per cone are a later optimization if the refactors show up
in the timings.

The lock set comes from the quantizer's own holonomy, not from `pole_index`:

- Factor a per-vertex holonomy helper out of `loopClosureResidual` (t_mesh.cc).
  It composes the period jumps around the vertex from `periodEC` and returns
  "open" when the fan is not a closed cycle of interior edges.
- Lock closed-fan vertices with `K = ±1`.
- Lock closed-fan vertices with index −2 (valence 6).
- Do not lock index +2 vertices (valence 2) by default, because the extractor has
  no doublet handling. Phase 2 measures them both ways.
- Do not lock `K = 0` mod 4 vertices, including the index +4 case a quad mesh
  cannot realize.
- Exclude open-fan vertices. The reviews found that every mixed ±1 cone on fox
  and anime-girl is an open-fan vertex on a non-manifold edge. The quantizer
  treats non-manifold edges as non-interior (no class union, no side), so one class
  there does not constrain the others. The cross field still gives these vertices
  a nonzero `pole_index`, because `nextFaceCorner` in cross_field.cc crosses
  non-manifold edges through `radial_next`.

The quantizer writes a per-vertex TEMP attribute `.remesh.v.cone_lock` (0 not a
cone, 1 locked, 2 unlocked cone) so the extract census can classify by the
quantizer's decision rather than by `pole_index`.

Two alternatives were considered and rejected:

- Parity-aware rounding of the last side at each cone. One side can be the last
  unlocked side at two cones that need different parities, and the outcome
  depends on lock order. It also does nothing for the global relation above.
- A post-rounding repair that pairs off-lattice cones along cut-graph paths and
  changes each path's translations by a unit vector. The rest of the map cannot
  adapt to integers chosen this way, and it needs exact loop-closure bookkeeping
  at every regular vertex on a path. It remains the fallback if Phase 2 shows the
  batched locks distort the map.

## Interactions

- Tier-5 singularity cancellation (field/singularity_adjust.cc) runs in M3,
  before the cut graph exists, and only changes which vertices are cones. Its
  effect differs by seed: it cancels 481–722 pairs on fox seed 3 and anime-girl
  seeds 2, 4 and 5, and none elsewhere. Every A/B below is therefore paired per
  seed.
- The cut graph needs no change. Every closed-fan cone is on the cut.
- Tier-1b seam relaxation (quantize_ilp_untangle.cc) moves one side's integer by a
  unit vector. Realized translations come from class values, so such a move breaks
  loop closure at any regular interior endpoint and `maxResidual` already rejects
  it. Today only sides whose two endpoints are both cones or open-fan vertices can
  be accepted. Under cone locks a cone endpoint is no better than a regular one, so
  Tier-1b restricts its candidates to sides with both endpoints open-fan, and
  `maxResidual` includes the cone residual. Tier-1b currently spends 34–104 s on
  fox and 230–467 s on anime-girl, solving 6.7k–21k probes.
- Tier-3 fold-patch reparametrization pins seam-endpoint classes. Every interior
  class touches the cut, so Tier-3 moves almost nothing on closed meshes today.
  It needs no change.
- DIRECT rounding locks every side at once. With cones locked, the sides at a cone
  must compose to an even `T`, which independent rounding meets for roughly half
  the cones, so DIRECT would almost always end infeasible. Cone locks therefore
  apply to GREEDY only. Under `fast_quantize`, DIRECT runs without them and the
  GREEDY fallback runs with them. A new report field `quantize_fallback` records
  when the fallback ran.
- The cap pass (quad_extract_caps.cc) centre-fans a rim at the nearest cone in
  `singPos`. A cone on Z² becomes an output lattice vertex, and a rim through that
  vertex would pick it and get a degenerate fan. Phase 1 drops from `singPos` every
  cone that coincides with an output vertex.
- Coincident locks are expected on dense meshes. Fox seed 1 has 2183 opposite-index
  pairs within two hops for 2126 cones. Two cones locked to the same or adjacent
  lattice points are counted (see Phase 1).
- The extractor tests lattice points at 1e-4 on a float chart, the same as
  `integer_tol`. `feasible` requires `max_cone_residual < integer_tol`, the bar
  the sides already meet. A 1e-5 bar was planned but is not reachable: the lock
  and seam penalties are both 1e6, which holds cones to the same ~1e-5 as the
  sides (2.4e-5 on a UV sphere), and stiffening the cone term alone cannot help
  because the cone's other fan corners are tied to it through the seam penalty.

## Phase 0: preconditions

0a. Lock-set helper and counters. Add the per-vertex holonomy helper and these
counters, all with the cone-lattice flag off:

- census: `cones_open` and a classification by `.remesh.v.cone_lock`;
- `QuantizeStats`: `tier1b_accepts`, `tier3_movable` and `tier3_accepted`;
- the stiffening pass's fold drop;
- stage timers `tier1b_ms` and the existing `stiffen_ms`/`tier3_ms`.

Outputs must stay byte-identical, checked on the corpus over two seeds as in the
dual plan's 0c.

0b. Baseline. Collect the gate metrics below with the flag off:

- fox and anime-girl (`target-quads 15000, pre-remesh 1`), seeds 1–5;
- fox under the messy-character preset, seeds 1–3;
- fandisk, rockerarm and simple-closed over a five-point `target-quads` sweep.
  These three (and fox-default) give byte-identical output across seeds, so
  seeds do not sample them.

Record the rims per locked-type cone on Z² for each asset.

0c. Explain the Z²-cone rims on simple-closed. Four of its eight Z² cones leave
a rim in a deterministic 0.8 s run. One candidate is a degenerate case in
`clipGridLines` when a lattice point sits exactly on a mesh vertex. If the cause
is an extractor bug, fix it in its own commit with a test before Phase 1, because
every cone moved to Z² inherits it. Time-box this to one session; if it is not
explained, record what was ruled out and carry the measured rate into 0d.

0d. Predict each asset's rim reduction from the baseline. Take the rims attributed
to half-integer cones, subtract them, and add back the half-integer cone count
times the asset's measured Z² rim rate. On today's numbers this predicts about
−52% on fandisk and rockerarm and about −12% on simple-closed. The fox and
anime-girl prediction spans 27–89%, because attribution cannot separate folds
from cones there. Phase 2's targets come from these predictions.

## Phase 0c result (2026-12-06)

The Z²-cone rims on simple-closed come from M5, not the extractor. M5 realizes
every index ±1 cone with the opposite rotation to the cross field.

Measurement. A cone's realized angle is the sum of its corner angles in the
extractor's chart, which per-face gauges cannot change. Geometry requires
360° − 90°·pole (270° for +1, 450° for −1). The shipped pipeline gives
360° + 90°·pole modulo 360 for every ±1 cone: 8 of 8 on a subdivided cube, 20 of
20 on simple-closed and 50 of 50 on fandisk. A +1 cone realized at 90° extracts as
a valence-1 node (one arc) and leaves a rim. That is the Z² cone at v563 on
simple-closed, which owns two rims with no skipped face near either. M4 alone
(computeSeamlessParam, alignment only, no seam constraint) realizes the cube's
corners at 270°, so the flip enters with M5's seam operator.

Cause. `QuantizeSolver` builds the cut-edge transition as
`Aop = rotM(period - ga)`, `Bop = rotM(-gb)`, i.e. un-gauged `uv_b = R(+p)·uv_a`
with un-gauging `R(-g)`. The field's frame transport gives `uv_b = R(-p)·uv_a`
with un-gauging `R(+g)`. computeSeamlessParam's diagnostic `.remesh.e.translation`
and `.remesh.c.uv` use the same reversed convention. They are not on the pipeline
path.

Experiment. Reversing every rotation in the quantizer (`Aop = rotM(ga - period)`,
`Bop = rotM(gb)`) and nothing else, seed 1:

| asset | arm | quads | irregular | folds | min angle | area ratio | capped rims | quantize ms |
|---|---|---|---|---|---|---|---|---|
| cube (3000) | shipped | 1561 | 75 | 11 | 0.039 | 212 | 13 | 97 |
| cube (3000) | reversed | 3614 | 8 | 0 | 0.838 | 2.2 | 4 | 43 |
| simple-closed | shipped | 7312 | 224 | 63 | 0.008 | 37.7 | 16 | 776 |
| simple-closed | reversed | 9840 | 52 | 3 | 0.329 | 4.6 | 16 | 307 |
| fandisk (15000) | shipped | 11240 | 424 | 90 | 0 | 380 | 58 | 4641 |
| fandisk (15000) | reversed | 17200 | 178 | 1 | 0.449 | 5.8 | 43 | 3682 |

With the reversal, all cube cones and 81 of 82 fandisk cones realize the geometric
angle. The cube output is all-quad with exactly its 8 corners irregular.

What this changes in the plan. By Gauss-Bonnet the realized cone defects plus
360° per folded face sum to 720° on a sphere, so a flipped holonomy forces folds
that no injectivity repair can remove. The fold-repair cost (69–77% of fox's
time), the Phase 4 question, and the fold/cone attribution behind 0b and 0d were
all measured on the flipped convention. Half-integer cones still leave rims after
the reversal (4 on the cube, 42 half cones on fandisk), so the cone-lattice design
remains relevant. Its baseline must be re-taken on the corrected convention.

Fixing the convention also needs the other users of the rotation sense made to
agree: `vertexHolonomy`/`loopClosureResidual`, Tier-1b, the cone lock set's
forced positions, and the M4 diagnostics. The experiment touched only Aop and Bop.

## Rotation fix results (2026-12-06)

5e9a63b reverses the rotation sense everywhere it is applied: the quantizer's
`Aop`/`Bop` and uv write-out, `vertexHolonomy` (and through it
`loopClosureResidual`, `classifyCones` and Tier-1b), the extractor's
`regaugeChart`, and the M4 diagnostics. `testCubeExtract` gates it: all 8 cube
corners realize 270° and the map has no uv folds. On the old convention 0 of 8
corners realize 270°, with 10 uv folds and 6 inverted output faces.

Corpus, b35ceac build against the fix, seed 1 (seed 2 agrees within noise):

| asset | quads | param folds | inverted | irregular | regular | area ratio | capped rims | quantize s |
|---|---|---|---|---|---|---|---|---|
| fandisk | 11240 → 17200 | 90 → 1 | 10 → 0 | 424 → 178 | 0.962 → 0.990 | 380 → 5.8 | 58 → 43 | 6.3 → 3.5 |
| rockerarm | 12000 → 18200 | 187 → 4 | 3 → 0 | 432 → 168 | 0.964 → 0.991 | 108 → 7.1 | 56 → 36 | 8.1 → 4.0 |
| simple-closed | 7312 → 9840 | 63 → 3 | 3 → 0 | 224 → 52 | 0.969 → 0.995 | 37.7 → 4.6 | 16 → 16 | 0.46 → 0.31 |
| fox (15k, pre-remesh) | 12500 → 17200 | 1310 → 504 | 152 → 29 | 2740 → 2450 | 0.782 → 0.858 | 698 → 108 | 355 → 447 | 189 → 36 |
| fox-default | 11900 → 15800 | 1420 → 475 | 72 → 23 | 2060 → 1640 | 0.827 → 0.897 | 552 → 1160 | 211 → 277 | 80 → 18 |
| anime-girl | 59 → 312 | 436 → 100 | 10 → 15 | 40 → 76 | 0.437 → 0.754 | 79 → 40 | 5 → 19 | 1.1 → 0.13 |

Regressions to carry:

- fox's capped rims rise 355 → 447 and its odd capped rims 206 → 353. A
  half-integer cone now leaves an odd rim, where the flipped holonomy left an
  even one. The half-integer share of cones is unchanged at about 50%.
- fox-default's worst area ratio doubles (552 → 1160) and its cap triangles rise
  38 → 56.
- Quad counts overshoot the 15000 target by 15–20% (fox, fandisk, rockerarm).
  The count derivation was calibrated on a pipeline that lost area to folds.
  Recalibrating it is an open follow-up and is not retuned here.

## Phase 0b/0d on the fixed pipeline (2026-12-06)

Re-run of 0b on the rotation-fixed pipeline (5e9a63b), before Phase 1: the gate set (fox
and anime-girl at `target-quads 15000, pre-remesh 1`, seeds 1–5), fox under the
messy-character preset (seeds 1–3), and fandisk, rockerarm and simple-closed over
`target-quads` 2000/5000/10000/15000/30000. Totals over the runs:

| asset | runs | capped rims | at half/mixed cones | half/mixed cones | Z² cones | rims at Z² cones | Z² rim rate | predicted rims | predicted change | gate |
|---|---|---|---|---|---|---|---|---|---|---|
| fox | 5 | 2064 | 2032 | 4423 | 4376 | 32 | 0.7% | 64 | −97% | −48% |
| anime-girl | 5 | 1342 | 1315 | 2203 | 2252 | 26 | 1.2% | 52 | −96% | −48% |
| fox-messy | 3 | 731 | 715 | 1081 | 1060 | 13 | 1.2% | 29 | −96% | −48% |
| fandisk | 5 | 186 | 185 | 186 | 166 | 0 | 0% | 1 | −99% | −50% |
| rockerarm | 5 | 162 | 161 | 164 | 174 | 0 | 0% | 1 | −99% | −50% |
| simple-closed | 5 | 55 | 48 | 48 | 52 | 7 | 13.5% | 13 | −76% | −38% |

"Rims at Z² cones" counts `rims_cone_benign + rims_fold_cones`; the 0d
prediction is capped − at-half + half × Z² rate, and the Phase 2 gate column is
half of it. On the fixed pipeline no rim is attributed to folds
(`rims_fold = 0` in every run), so the 27–89% spread the plan carried for fox and
anime-girl is gone: 98–99% of capped rims are at a half-integer or mixed cone.

Per-seed spread on the gate set (flag off, the paired-noise reference for
Phase 2):

- fox: capped 276–459, folds 81–630, regular interior fraction 0.857–0.935, field
  deviation 4.88–5.78°, quantize 15–35 s. Seed 3 is the Tier-5 outlier (no
  Tier-1b candidates, half the cones).
- anime-girl: capped 203–368, folds 248–734, regular interior fraction 0.893–0.951, field
  deviation 4.29–4.63°, quantize 229–327 s, of which Tier-1b is 29–136 s for
  10–34 accepted moves out of 1.2k–5.7k probes.
- Stiffening drops 0–54 folds; Tier-3 finds 3.9k movable classes on anime-girl
  and accepts none, and accepts 0–1 on fox.

Phase 1's smoke runs with the flag on (seed 1) match the predictions: fandisk
(15000) capped rims 43 → 1, simple-closed (target 0.2) 16 → 2, a subdivided cube
4 → 1, each with no triangles left.

### Fold repair on the fixed pipeline (measurement only)

The same gate and preset seeds with all three repair stages off
(`--inj-iters 0 --seam-relax-iters 0 --local-untangle-iters 0`), paired per
seed against the baseline above. Sums over seeds:

| asset | runs | folds | capped rims | inverted faces | quantize s | total s |
|---|---|---|---|---|---|---|
| fox | 5 | 2142 → 2350 (+10%) | 2064 → 2056 (−0.4%) | 142 → 179 | 146 → 101 | 174 → 129 |
| anime-girl | 5 | 2258 → 2593 (+15%) | 1342 → 1437 (+7%) | 35 → 48 | 1363 → 924 | 1489 → 1051 |
| fox-messy | 3 | 341 → 385 (+13%) | 731 → 753 (+3%) | 35 → 31 | 65 → 46 | 277 → 198 |

Every run still succeeds and stays `quantize_feasible`; fox seed 3 is
unchanged because no repair stage engages on it. The answer matches the one
measured on the flipped convention: repair removes 10–15% of folds and a fifth to a
quarter of the inverted faces on fox and anime-girl (none on fox-messy), and
moves capped rims by under 1% on fox and up to
7% on anime-girl, for 30% of the run time. The off-arm ran alone; the
baseline's seeds 2–5 overlapped Phase 1 builds and test runs, so the time
column overstates the saving somewhat. Changing a stage's default stays the
user's call in Phase 4, on the cone-locked pipeline.

## Phase 1: cone locks in the solver

- `QuantizeParams::cone_lattice` (bool, default false until Phase 3).
- `lockCones()`, declared between `untangleArap` and `roundIntegers` in
  quantize_ilp_internal.h, whose comment says stages run in declaration order.
- Add the cone terms to `assemble()` and `assembleValues()` in the same order
  (the diagonal slots are replayed), and to `assembleBcur()` and `assembleRhs()`.
  Do not fold them into `baseBu`/`baseBv`, which `rebuildBase` rewrites.
- `writeResults()`: compute `max_cone_residual` and require it below
  `integer_tol` for `feasible` (see Interactions).
- Tier-1b: restrict candidates and extend `maxResidual` as in Interactions.
- Cap pass: drop cones that coincide with an output vertex from `singPos`.
- `QuantizeStats`: `cones_locked`, `cone_lock_batches`, `cone_lock_unforced`,
  `cone_shift_sum` and `cone_shift_max` (distance in cells from the pre-lock
  position to the target), `max_cone_residual`, `cone_lock_coincident` (cone
  pairs within two hops locked to the same or an adjacent lattice point, compared
  through the side transitions), and `lock_cones_ms`.
- Report: `quantize_fallback`.
- Wiring, following the fold-repair knobs from the dual plan's 0d:
  - `RemeshParams::quant_cone_lattice`, set into `QuantizeParams` in remesh.cc;
  - `--cone-lattice <0|1>` in remesh_cli and the corpus runner;
  - the manifest params block (`fast_quantize` is its last entry, so mind the
    comma) and the `run.quantize` block;
  - `mergeComponentReport` (remesh_components.cc), which sums counts and takes the
    max of the max fields; it also drops `field_dev_mean_deg` today, so fix that
    by area-weighting;
  - the debug app's CLI args, `get_params`/`set_params` and a checkbox, and the
    `remesh_quantize` script verb (script_remesh.cc, documented in
    documentation/debugApp.md);
  - `BIND_STRUCT_MEMBER` in remesh/bindings.cc, then regenerate
    typescript/sculptcore/remesh/RemeshParams.ts and
    python/sculptcore/types/sculptcore_remesh.pyi. Both already lack the 0d
    fold-repair fields.
- Confirm in the Blender addon that it fills `RemeshParams` through the binding
  rather than a ctypes layout mirror. `Mesh_quadRemesh` takes the struct as
  `void*`, and fields have been inserted mid-struct.

Tests, in tests/test_remesh_quantize.cc. First measure each fixture on head, so
no assertion is vacuous.

- A UV sphere and Simple.obj (loaded through obj_load.h and test_config.h)
  quantized with `cone_lattice` on. Every locked cone's corners in `.remesh.c.uv`
  are within 1e-4 of Z², `feasible`, `cones_locked > 0`, and
  `max_loop_closure < 1e-6`. With the flag off, assert that the fixture has at
  least one cone off Z².
- A closed fixture with only `K = 2` cones (a pillow), to exercise
  `cone_lock_unforced`.
- Determinism: two runs with the flag on agree on every count and residual
  (wall-clock fields excluded, as `testDeterminism` does).
- DIRECT on the UV sphere: with the flag on it behaves exactly as with it off.

In tests/test_remesh_extract.cc, add a radius-1 UV sphere at target 0.1 to
`testQuadRemeshPipeline`. The existing comment there calls it an odd-cone-rim
parity hole, but `cap_odd_holes` may now close it anyway. Gate on
`extract_stats.holes_capped` through the `RemeshRunReport*` argument, as
`testPerComponent` does, with the expected value taken from a run on head.

Re-tighten the tests the rotation fix loosened. Each carries a `TODO:` naming
this phase:

- tests/test_remesh_extract.cc `testCubeExtract`: add `all_quad` and exactly 8
  irregular interior verts.
- tests/test_remesh_extract.cc `testSphereExtract` and `testReproject`: run with
  `capOdd` off again and keep their all-quad and Euler-2 assertions.
- tests/test_remesh_preremesh.cc `testPipelineCountMode`: restore `r.all_quad`.

Phase 1 is accepted when the corpus with the flag off is byte-identical to head,
and the new tests pass.

### Phase 1 result (2026-12-06)

Landed in d558ce1 and 730d115, default off. With the flag off the extended
corpus (seeds 1 and 2) is byte-identical to the rotation-fix outputs, and all 15
remesh tests pass, including the new cone-lattice gates and the re-tightened
TODO tests (run with the flag on). Deviations from the list above:

- `feasible` holds locked cones to `integer_tol`, not 1e-5 (see Interactions).
- The pillow fixture uses a curvature-free field; with curvature its field
  carries 22 lock-set cones rather than only the four +2 corners.
- The stubs were regenerated separately (1926a89), not in the Phase 1 commits.
- The struct-layout concern is closed: the NW.js host builds `RemeshParams`
  through the bindings, and the Blender addon never references it.
- The script verb is documented in documentation/quad-remeshing.md with the
  other remesh verbs (final step), not in documentation/debugApp.md.

## Phase 2: measure

Arms, paired per seed (or per `target-quads` point for the deterministic assets):

1. flag off;
2. flag on;
3. flag off with `--seam-relax-iters 0`, the control that separates the Tier-1b
   change from the cone locks;
4. flag on with index +2 cones locked too;
5. the messy-character preset on fox, flag off and on (it runs per component).

Timing runs serially as the median of three runs. Concurrent runs on this
4-core machine differed by up to 19% between byte-identical outputs.

Gate (each threshold is a paired per-seed delta, aggregated over seeds):

- Every locked cone is on Z²: `cones_half + cones_mixed = 0` over vertices with
  `cone_lock = 1`. Unlocked off-lattice cones are reported by vertex id.
- `holes_capped` drops by at least half of the 0d prediction on each asset.
- Every run succeeds (no fold-gate rejection) and stays `quantize_feasible`.
- None of these regress beyond the paired noise measured in 0b:
  - `parametrization_folds` (compared with arm 3, not arm 1);
  - `holes_open` and `holes_open_size`;
  - odd residuals (`holes_capped_odd - odd_rims_paired`), which drive the retry
    ladder's coarser-target rung;
  - `output.tris`;
  - `inverted_faces` and `degenerate_faces` (summed, since single runs swing by
    ±50%);
  - the low buckets of `min_angle_hist`, in place of `min_interior_angle`, which
    is 0 on almost every run;
  - `component_count` and Euler characteristic;
  - quad count against the target;
  - `max_adjacent_edge_ratio`;
  - `regular_interior_frac` (paired noise up to 0.73 points);
  - `field_dev_mean_deg` (paired noise up to 0.56°).
  `boundary_dev_mean` uses −1 as a sentinel, so it is compared only where both
  arms report a value.
- `lock_cones_ms`, the refactor count and the back-solve count stay within the
  serial timing budget: lock_cones under 10% of quantize time.

If `holes_capped` misses its target, the census decides the branch. If rims at
locked Z² cones dominate, return to 0c. If `cone_lock_coincident` correlates
with the remaining rims, the next step is pair merging (singularity-merging.md
altitude 2). If folds or field deviation regress, try a more conservative batch
schedule (a quarter per batch), and then the post-rounding repair.

Results go into a "Phase 2 results" section of this plan. The summarizer that
reads the manifests is committed as tools/remesh_census.mjs, and the A/B corpus
file goes in tests/corpus/.

## Phase 2 results, first pass (2026-12-07)

One pass of arms 1–4 (seed 1 of each `target-quads` point; preset seeds 1–3;
gate seeds 1–5), on and off interleaved per seed. Sums over the runs, with
field deviation and regular interior fraction averaged:

| asset | runs | arm | infeasible | folds | capped | tris | inv+degen | components | field dev | regular | quads | quantize s | lock s |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| fox | 5 | off | 0 | 2142 | 2064 | 336 | 162 | 57 | 5.39 | 0.875 | 87714 | 141 | 0 |
| fox | 5 | off, seam relax 0 | 0 | 2152 | 2063 | 328 | 151 | 52 | 5.41 | 0.876 | 87819 | 106 | 0 |
| fox | 5 | on | 1 | 5027 | 750 | 17 | 241 | 87 | 6.88 | 0.876 | 71381 | 63 | 26 |
| fox | 5 | on, +2 | 1 | 5145 | 719 | 7 | 238 | 87 | 6.82 | 0.876 | 71025 | 57 | 24 |
| anime-girl | 5 | off | 0 | 2258 | 1342 | 218 | 45 | 44 | 4.44 | 0.926 | 89959 | 1366 | 0 |
| anime-girl | 5 | off, seam relax 0 | 0 | 1978 | 1349 | 202 | 49 | 33 | 4.46 | 0.928 | 91503 | 982 | 0 |
| anime-girl | 5 | on | 0 | 3852 | 591 | 11 | 85 | 60 | 5.90 | 0.925 | 72128 | 291 | 119 |
| anime-girl | 5 | on, +2 | 1 | 4418 | 609 | 6 | 102 | 63 | 6.27 | 0.923 | 72305 | 295 | 117 |
| fox-messy | 3 | off | 0 | 341 | 731 | 138 | 39 | 22 | 6.19 | 0.921 | 45850 | 63 | 0 |
| fox-messy | 3 | on | 1 | 688 | 251 | 19 | 25 | 13 | 6.47 | 0.930 | 38443 | 31 | 12 |
| fandisk | 5 | off | 0 | 1 | 186 | 36 | 0 | 5 | 2.50 | 0.984 | 70193 | 13 | 0 |
| fandisk | 5 | on | 0 | 4 | 2 | 0 | 0 | 5 | 3.24 | 0.990 | 60914 | 8 | 5 |
| rockerarm | 5 | off | 0 | 14 | 162 | 34 | 0 | 5 | 3.24 | 0.984 | 69759 | 16 | 0 |
| rockerarm | 5 | on | 1 | 39 | 15 | 0 | 0 | 5 | 3.60 | 0.990 | 59372 | 12 | 5 |
| simple-closed | 5 | off | 0 | 15 | 55 | 16 | 6 | 5 | 4.39 | 0.992 | 51352 | 1 | 0 |
| simple-closed | 5 | on | 0 | 14 | 10 | 0 | 8 | 5 | 4.62 | 0.993 | 48587 | 1 | 0 |

The seam-relax control matches arm 1 on the deterministic assets and within 1%
on fox-messy (not shown); `+2` matches arm 2 on the deterministic assets.

What passes. Capped rims fall 56–99% against gates of 38–50%, triangles go to
about zero, quantize time falls 1.3–4.7× (simple-closed is unchanged), and quad counts move from 15–20% over
the target to 4–5% under it on fox and anime-girl.

What fails, so the phase stopped for the user's decision:

- Feasibility, 3 of 28 runs. fox seed 5: side residual 0.35 with every cone on
  Z² (the locks leave the side rounding no integer solution). fox-messy seed 2:
  two locked cones end 0.50 off Z² and side residual 0.16 (the side locks
  outweigh the cone locks). rockerarm at 30000: side and cone residuals both
  about 2.5e-4, a precision miss at the larger chart.
- Folds more than double on fox, anime-girl and fox-messy. The seam-relax
  control changes folds by under 1% on fox and −12% on anime-girl, so the rise
  comes from the locks, not from Tier-1b losing its candidates.
- Field deviation rises 0.2–1.5° on average (anime-girl seed 1: 4.29 → 7.46°),
  against 0.56° of noise.
- Components rise by a third to a half on fox and anime-girl, and inverted plus
  degenerate faces by 50–90%.
- `lock_cones_ms` is 32–62% of quantize time against a 10% budget, although
  total quantize time falls.
- `cone_lock_coincident` exceeds the locked count on the dense meshes (fox
  3029 pairs for 2094 locked cones).
- Locking index +2 cones adds nothing on any asset.

The timing repeats were not run. The branch the plan names for fold and
field-deviation regressions is a quarter-per-batch schedule, then post-rounding
repair; the coincident counts and the fox seed 5 failure point instead at pair
merging (singularity-merging.md altitude 2), because cones within a cell of each
other cannot all sit on distinct lattice points without folding.

## Tier-5 rollback fix (2026-12-07)

The first pass showed `cancelSingularityPairs` reverting its whole first round on
fox seeds 1, 2, 4 and 5 and anime-girl seeds 1 and 3. On fox seed 1 that round
would have taken the pole count from 2126 to 655 with 735 pairs. The round was
reverted because the global index sum moved from 15 to 16. The three vertices
that moved it sit next to non-manifold edges.

The cause is in the pole-index fan walk, `nextFaceCorner` in cross_field.cc and
its copy in singularity_adjust.cc. It followed non-manifold edges into whichever
radial face came next. At a misoriented edge it returned the neighbour's corner
on the same edge, so the walk crossed back and forth over that edge. It either
closed after two faces with a bogus index from their angle defect, or spun to
the 100000-step guard and was treated as a boundary. Either way the index there
depended on the field and moved on every re-solve. The walk now stops at open,
non-manifold and misoriented edges, so a vertex next to one gets no index, as a
boundary vertex does. libigl gives boundary vertices no index either and
rejects non-manifold or misoriented input outright. The fix is always on, as an
approved correctness fix. It is gated by `testCancelNonManifoldNeighbour` in
`test_remesh_singularity`, which plants a cancellable pair next to a glued
tetrahedron. Before the fix that round is reverted; after it the pair cancels.

Two other repairs were considered first. Excluding the defect-adjacent vertices
from the Tier-5 acceptance count was implemented, and it kept exactly the same
rounds on the extended corpus. Freezing those vertices (pinning their period
edges) would also have blocked every cancel path through their one-ring. Both
leave the bogus poles in the field stage for quantize and extraction to see.
The fan-walk fix removes them at the source, and the acceptance test is
unchanged.

The quantize-side walks were checked for the same pattern. `vertexHolonomy`
rejects non-manifold edges through `interiorEdge`. At a misoriented edge it
drifts onto the other endpoint and returns false at its 4096-step guard, which
classes the vertex as open. The cone-corner walk in `classifyCones` runs only
after `vertexHolonomy` has closed.

Extended corpus, cone lattice off, flag-free default pipeline, before
(`ext-p1off`) and after (`ext-srcA`) on each seed. Fandisk, rockerarm and
simple-closed are byte-identical in every count on both seeds; only time moves,
by noise. The other assets change:

| asset | seed | poles after cancel | reverted rounds | folds | capped | tris | inv+degen | components | regular | irregular | quads | run s |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| fox | 1 | 2126 → 634 | 1 → 0 | 504 → 48 | 447 → 270 | 73 → 36 | 31 → 3 | 11 → 3 | 0.858 → 0.932 | 2452 → 1223 | 17246 → 18037 | 42.5 → 19.6 |
| fox | 2 | 2072 → 556 | 1 → 1 | 396 → 50 | 434 → 233 | 68 → 35 | 48 → 12 | 15 → 2 | 0.864 → 0.937 | 2373 → 1098 | 17457 → 17522 | 40.5 → 21.6 |
| fox-default | 1 | 1373 → 475 | 1 → 1 | 475 → 69 | 277 → 213 | 56 → 30 | 27 → 2 | 6 → 1 | 0.897 → 0.946 | 1640 → 934 | 15840 → 17388 | 19.7 → 8.4 |
| fox-default | 2 | 1373 → 475 | 1 → 1 | 475 → 69 | 277 → 213 | 56 → 30 | 27 → 2 | 6 → 1 | 0.897 → 0.946 | 1640 → 934 | 15840 → 17388 | 17.5 → 9.2 |
| anime-girl | 1 | 129 → 52 | 0 → 0 | 100 → 100 | 19 → 19 | 3 → 3 | 15 → 15 | 3 → 3 | 0.754 → 0.754 | 76 → 76 | 312 → 312 | 16.8 → 5.2 |
| anime-girl | 2 | 153 → 77 | 0 → 0 | 145 → 143 | 16 → 16 | 4 → 4 | 8 → 7 | 3 → 2 | 0.684 → 0.684 | 81 → 81 | 260 → 259 | 17.6 → 5.3 |

Fox and fox-default keep their first cancel round; a reverted round that
remains is a later round with no net pole drop. Field deviation falls by
0.1–0.3° on fox. Anime-girl's poles fall by half without any change in which
rounds are kept: about 75 were bogus poles at misoriented or non-manifold
vertices. Its run time falls about 3× because those walks no longer spin to the
guard. Default outputs therefore change on any mesh with such edges. The Tier-5
gate result in filtering-tiers-5-6.md (373 of 384 pairs on anime-girl) was
measured with the old walk and is superseded by these numbers. The Phase 2
first pass above also used the old walk, so it is re-run on the fixed binary
before merging is designed.

## Phase 2 results, second pass (2026-12-07)

Arms 1 and 2 re-run on the fan-walk-fixed binary (ce9e81f) over the same runs as
the first pass, on and off interleaved per seed. Arms 3 and 4 were not re-run:
the first pass showed the seam-relax control within 1% of arm 1 on fox and
locking +2 cones adding nothing. Sums over the runs, with field deviation and
regular interior fraction averaged:

| asset | runs | arm | infeasible | folds | capped | tris | inv+degen | components | field dev | regular | quads | quantize s | lock s |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| fox | 5 | off | 1 | 290 | 1316 | 195 | 22 | 11 | 5.21 | 0.934 | 89454 | 85 | 0 |
| fox | 5 | on | 1 | 650 | 221 | 19 | 20 | 14 | 6.09 | 0.950 | 69645 | 54 | 20 |
| anime-girl | 5 | off | 0 | 1548 | 1044 | 158 | 15 | 29 | 4.45 | 0.948 | 91982 | 1076 | 0 |
| anime-girl | 5 | on | 0 | 2188 | 418 | 9 | 16 | 25 | 5.28 | 0.948 | 71273 | 287 | 104 |
| fox-messy | 3 | off | 0 | 162 | 519 | 79 | 13 | 8 | 7.07 | 0.933 | 37584 | 46 | 0 |
| fox-messy | 3 | on | 0 | 249 | 144 | 10 | 7 | 5 | 6.65 | 0.955 | 38202 | 27 | 11 |

Fandisk, rockerarm and simple-closed have no defect-adjacent vertices and
reproduce the first-pass rows exactly.

On fox and anime-girl the fix moved the off arm more than the lock does.
Fox folds fell from 2142 to 290 and anime-girl's from 2258 to 1548. Capped rims
fell from 2064 to 1316 and from 1342 to 1044.

What passes. Every locked cone is on Z² (`cones_lock_off` is 0 on every run).
Capped rims fall 83% on fox, 60% on anime-girl and 72% on fox-messy, and
triangles go to about zero. Quantize time falls 1.6× on fox and 3.7× on
anime-girl.

What fails:

- Feasibility. Fox seed 5 is infeasible in both arms (side residual 0.343 off,
  0.334 on). The off arm is the default pipeline, so this is a regression from
  ce9e81f: before it, that run was feasible at 1.9e-6. With
  `singularity-cancel 0` the new binary is feasible again at 1.9e-6, so the
  cause is the cancelled configuration, which the old walk always rolled back
  on this seed. Every other count on that run improves (folds 630 → 61,
  capped 448 → 280, inverted plus degenerate 43 → 1, components 14 → 2).
  Rockerarm at 30000 is still a precision miss at about 2.5e-4.
- Folds still rise with the locks: fox 290 → 650, anime-girl 1548 → 2188,
  fox-messy 162 → 249, rockerarm 14 → 39.
- Field deviation rises 0.9° on fox and 0.8° on anime-girl, against 0.56° of
  noise.
- `lock_cones_ms` is 37% of quantize time on fox and 36% on anime-girl, against
  a 10% budget.
- `cone_lock_coincident` is now below the locked count: 896 pairs for 2926
  locked cones on fox (3029 for 2094 in the first pass), 302 for 2403 on
  anime-girl.
- On fox and anime-girl, quad counts land 5–7% under the target with locks
  on, against 19–23% over it with locks off.

The fold rise has not yet been localized against the coincident pairs on this
binary. The phase stops here for the fox seed 5 regression.

### Fox seed 5 diagnosis (2026-12-07)

The failure is a greedy rounding conflict, not a parity obstruction at a cone.
In the off arm, 18 of 19750 sides end off their integer. The three worst
(0.33–0.34) meet at vertex 5181, a regular vertex (holonomy K = 0) where three
cut sides meet, 3 hops from the K = 1 cone at vertex 20921. The integers locked
on those three sides do not close around 5181: their holonomy is a unit
translation (−1, 0), so no seamless map can realize them.

The lock history shows how. The seam chain 4200–5987–5181–7099–7017–7880 carries
a realized u-translation near 12.5. Round 5 locked side 5987–5181 to −12 at
0.16 from the integer. Rounds 6 and 7 locked sides 7099–7017 and 7017–7880 to
−13 and 13 at 0.23 and 0.29. All three were within the confidence radius
(`confidence_radius` 0.3), and the re-solves between rounds did not pull the
later sides back to 12. Side 5181–7099 was left between them and forced at
round 254, at 0.39 from its integer. The local Gauss-Seidel tier is not
involved: with it disabled the run fails identically.

Lowering the confidence radius removes it in the off arm:

| `confidence_radius` | feasible | residual | folds | capped | inv+degen | rounds | quantize s |
|---|---|---|---|---|---|---|---|
| 0.3 (default) | no | 0.343 | 61 | 280 | 1 | 773 | 19.0 |
| 0.2 | yes | 1.3e-5 | 40 | 278 | 6 | 1211 | 24.8 |
| 0.1 | yes | 1.2e-5 | 48 | 287 | 3 | 1556 | 27.3 |

With cone locks on, 0.2 does not suffice (residual 0.264, from 0.334 at 0.3).
The worst sides there meet at regular vertex 7093 with holonomy (0, 1), 4 hops
from the locked K = 3 cone at vertex 1190. A second dislocation, at 12849 near
cone 14635, disappears at 0.2.

The underlying cause is that our sides are per cut edge, so one seam chain can
take different integers on different edges. libigl gives each seam branch
(sides joined through 2-spoke regular vertices, split at cones and at seam
degree other than 2) a single integer, and CoMISo eliminates the closure
constraints exactly before rounding, so neither can produce this conflict.

## Seed 5 retry ladder, failure classification and cone-cluster census (2026-12-07)

Diagnosis only, on the head with the fan-walk fix. Fox gate configuration
(`target-quads 15000`, `pre-remesh 1`). The dumps came from a scratch patch
that was not committed.

### Retry ladder on fox seed 5, cone lattice on

`--auto-retry 1` runs all three rungs and picks the initial attempt, which is
still infeasible. The ladder scores folds, inversions and odd residuals but
not `quantize_feasible`. Each rung re-run directly:

| rung | target quads | feasible | residual | folds | capped | open | inverted |
|---|---|---|---|---|---|---|---|
| initial (picked) | 15000 | no | 0.334 | 141 | 46 | 3 | 0 |
| coarser_target | 10500 | yes | 3.2e-6 | 149 | 37 | 2 | 9 |
| curvature_smooth | 10500 | no | 0.349 | 1214 | 123 | 0 | 77 |

The coarser-target rung is a working stopgap for this seed, but the ladder
would have to rank infeasible attempts last to choose it.

### Failure classification

Every unroundable side (residual above 0.1) touches a regular vertex (holonomy
K = 0) whose locked integers do not close, a unit dislocation. Distances are
3D, in units of the target edge length L (one cell).

| arm | dislocation | its bad sides | nearest cone | nearest cancelled-pair endpoint |
|---|---|---|---|---|
| off | 5181, T = (−1, 0) | 3, at 0.33–0.34 | 2.9–3.7 L, isolated K = 1 | 4.1–4.7 L |
| on | 7093, T = (0, 1) | 4, at 0.22–0.26 | 3.7–4.8 L, isolated K = 3 (locked) | 3.0–4.0 L |
| on | 12849, T = (1, 0) | 3, at 0.33 | 1.9–2.3 L, isolated K = 1 (locked) | 1.4–1.7 L |

- Parity (a) is ruled out. Every locked cone's integer holonomy has the parity
  a Z² position needs (T₀ + T₁ even for a ±90° cone, both components even for a
  180° cone): 0 violations over 597 locked cones on seed 5 and 610 on seed 1.
- A sub-cell cluster (b) is ruled out. The cones nearest each site are
  singletons under the under-one-cell linkage. Two sites do sit beside a
  locked ± pair further apart: 14635 and 17351 are 1.55 L apart beside
  12849, and 1190 and 1079 are 2.71 L apart beside 7093.
- No site lies on a cancelled pair; cancel paths are at most 1.5 L long. That
  cancelling makes the off arm infeasible is a global effect: it changes the
  solve, and with it the order in which greedy rounding meets the half-integer
  chain.
- The failure is (c), the greedy side-rounding conflict of § Fox seed 5
  diagnosis. With cone locks on, `confidence_radius` 0.2 removes the 12849
  dislocation and leaves 7093.

### Cone-cluster census, fox seeds 1 and 5

Cones are the vertices the quantizer sees as singular (closed one-ring,
K ≠ 0), 624 on seed 1 and 609 on seed 5, with index from `pole_index`. Field
poles at K = 0 vertices are left out: 10 on seed 1 at three coincident-vertex
points and 3 on seed 5 at one, with |index| 2 to 4. Counted in, they would add
a spurious +24 cluster. Two linkages are compared: 3D distance under L (a
proxy for under one cell in the parametrization) and at most 2 solve-mesh hops.
Clusters have at least two cones.

| seed | linkage | clusters | cones in them | net 0 (cones) | net ≠ 0 |
|---|---|---|---|---|---|
| 1 | < 1 cell | 45 | 139 | 11 (39) | 34 |
| 1 | ≤ 2 hops | 112 | 321 | 61 (157) | 51 |
| 5 | < 1 cell | 35 | 114 | 7 (24) | 28 |
| 5 | ≤ 2 hops | 124 | 332 | 64 (157) | 60 |

Net index histograms (count of clusters per net index):

- seed 1, < 1 cell: −5:1, −3:3, −2:5, −1:2, 0:11, +1:5, +2:9, +3:7, +4:2
- seed 5, < 1 cell: −6:1, −3:2, −2:7, −1:2, 0:7, +1:4, +2:9, +3:1, +4:1, +5:1
- seed 1, ≤ 2 hops: −5:1, −4:1, −3:1, −2:8, −1:13, 0:61, +1:9, +2:8, +3:8, +4:2
- seed 5, ≤ 2 hops: −6:1, −4:1, −3:3, −2:14, −1:5, 0:64, +1:19, +2:13, +3:1, +4:2, +5:1

Under one cell, about three quarters of the clusters have a non-zero net
index. Tier-5 already cancels opposite pairs up to 1.5 L, so what remains
inside a cell is mostly same-sign. Under the two-hop linkage half the clusters
cancel to zero. Those are opposite pairs that Tier-5 did not reach.

Capped rims and parametrization folds by what lies within one cell, under one
cell linkage (a site near both kinds counts as near the non-zero cluster):

| seed | arm | kind | near net ≠ 0 cluster | near net 0 cluster | near isolated cone | no cone within 1 cell |
|---|---|---|---|---|---|---|
| 1 | off | rims (270) | 33 | 8 | 225 | 4 |
| 1 | off | folds (48) | 22 | 18 | 7 | 1 |
| 1 | on | rims (39) | 17 | 7 | 10 | 5 |
| 1 | on | folds (124) | 36 | 49 | 28 | 11 |
| 5 | off | rims (280) | 27 | 7 | 241 | 5 |
| 5 | off | folds (61) | 30 | 23 | 8 | 0 |
| 5 | on | rims (46) | 13 | 6 | 18 | 9 |
| 5 | on | folds (141) | 51 | 43 | 41 | 6 |

With the locks off, 83–86% of rims sit at an isolated cone, which is the class
the locks remove. With the locks on, the remaining rims and folds split across
all classes. Net-0 clusters are few (7–11) but sit beside 30–40% of the folds.

`cone_lock_coincident` on this head is 185 (seed 1) and 179 (seed 5) per run,
against about 606 per run in the first pass.

## Phase 3: default on

Flip `cone_lattice` and `quant_cone_lattice` to default true once the gate
passes. Presets start from `RemeshParams` defaults, so they pick the new default
up. Update documentation/quad-remeshing.md: the pipeline description, the params
table, the CLI flags and the manifest fields.

## Phase 4: re-evaluate fold repair

With cones on Z², run the Phase 0b set with each repair stage disabled in turn
(`--inj-iters 0`, `--seam-relax-iters 0`, `--local-untangle-iters 0`) and with
all three off, timed serially. Report per stage:

- the 0a acceptance counters;
- folds, `holes_capped`, `inverted_faces`;
- the extractor's fold-gate rejections;
- auto-retry escalations under the presets;
- time.

The 0a counters are expected to show Tier-1b and Tier-3 doing almost nothing on
closed meshes. The fold-heavy corpus entries (raw-scan, thin-clothing,
holed-face, multi-accessory) are placeholders without assets, so any default
change must say it was not measured on them. Changing a stage's default is the
user's decision, made on this table.

## Risks and open questions

- Batched locks move cones by up to about 1.6 cells, which can tilt field
  alignment near them. `field_dev_mean_deg` is in the gate.
- Cones closer than a cell can lock to the same or adjacent lattice points.
  Lock order lowers this but does not remove it. `cone_lock_coincident` measures
  it, and merging such pairs belongs to singularity-merging.md altitude 2 or 3.
- Index +2 cones stay unlocked by default, so any rims they cause remain.
- Choosing the coset by majority and shifting every class by `(1/2, 1/2)` would
  shorten cone moves. It needs the pin's target moved to `(1/2, 1/2)` and the side
  integers rewritten after the shift, so it is deferred unless Phase 2 shows
  distortion.

## Follow-ups (outside this plan)

- The pole-index fan walk now stops at open, non-manifold and misoriented
  edges (§ Tier-5 rollback fix), which zeroes the index at vertices next to one
  and removed the |index| 5 to 18 values on anime-girl. Still open: pole_index
  and the quantizer's holonomy disagree for four closed-fan |index| = 2 vertices
  on fox seed 1, which is likely a float/double tie at ±π/4 between the field and
  seamless_internal.cc.
- `interiorEdge` in the param and quantize code checks only for exactly two
  radial faces, not orientation. At a misoriented edge, seamless_internal.cc
  would join the corner classes of two different vertices. Neither fox nor
  anime-girl has a misoriented edge after welding (they have 13 and 1125
  non-manifold edges, which are already treated as open), so it is latent.
  Treat misoriented edges as open there too.
- libigl MIQ splits a seam branch only at cones and at seam-degree changes, so
  it carries one translation across a boundary vertex where the transition
  changes (6 broken seam edges on fox in the reference runs). Our sides are per
  cut edge, each with its own translation from its own corner classes, so this
  cannot occur here.
- Extractor: libQEx leaves no hole at a half-integer cone. It emits exactly one
  non-quad face per cone (a triangle or a pentagon), and collapses close cones
  that round onto one lattice point into regular quads (fox 156 pairs). With
  cone rounding off it produced zero holes on the shifted cube, Simple,
  fandisk and rockerarm. Our extractor leaving a rim there is a gap separate from
  parity, and it may explain the rims left at cones already on Z². The
  merging addendum weighs it against locking for the residual clusters.
- Cone count: the libigl MIQ + libQEx reference runs at about 15k quads have 30
  cones and 30 irregular vertices on fandisk and 40 and 38 on rockerarm, with no
  folds or holes. Our pipeline has about 82 cones and 178 irregular vertices on
  fandisk, and 84 cones and 168 irregular on rockerarm. The larger quality gap is in the field
  or feature handling, not in quantization. quadwild-bimdf has 34 irregular on
  fandisk and 114 on rockerarm.
- The shipped corpus anime-girl entry (`target 0.05, pre-remesh 1,
  pre-remesh-target 0.05`) yields 59 quads on the flipped convention and 312
  after the rotation fix, still far under its scale. Find out whether `target`
  is misread against the model's scale or the pre-remesh collapses the mesh,
  then fix the entry or the pipeline.
- Recalibrate the target-quad-count derivation, which overshoots by 15–20% on
  the fixed pipeline.
- Re-check the filtering-tier gate decisions, all measured on the flipped
  convention: Tier 5 singularity pair cancellation (gate 5 bench A/B), Tier 6
  boundary policy and the `cap_odd_holes` default, Tier 7 feature-graph
  hysteresis, Tier 8 retry ladder thresholds and presets, and Tier 9 field-aligned
  pre-remesh. The fold-repair tuning (`quant_inj_iters`, seam relax, local
  untangle) belongs to this plan's Phase 4.
- The dual-extraction plan stays on hold. Revisit its Phase 8 hybrid only if fold
  rims become the largest class after this plan lands.
- QGP-style quantization (singularity-merging.md altitude 3) would place cones on
  the lattice structurally and also merge sub-resolution pairs.

## Final step

Remove every `CLAUDENOTE:` comment added during the work. Run `node make.mjs
lint`, regenerate the TypeScript and Python binding stubs, and update
documentation/quad-remeshing.md and this plan's status.

## Pressure test record (2026-12-06)

Three reviews, one lens each, against quad-remesh-split at 41d3b5c. The findings
that changed the plan:

- One batch of cone locks is over-constrained: the cone positions of a closed
  component satisfy two linear relations (found by the buildability and semantics
  reviews; measured on a code-faithful model). The design now locks in halving
  batches with re-solves and lets the last cone be forced.
- The mixed ±1 cones are open-fan vertices on non-manifold edges. Phase 0a is no
  longer an open question, and the lock set excludes open fans.
- The flat 70% hole target was unreachable on three of five assets, because
  cones on Z² still leave rims there at 20–50%. Phase 0c now investigates those
  rims, and Phase 2 targets come from per-asset predictions.
- Tier-1b already accepts almost nothing on closed meshes and would accept
  nothing under cone locks, while it costs up to 467 s. Its candidates are now
  restricted, and Phase 2 has a control arm.
- DIRECT would almost always end infeasible with cone locks, so they apply to
  GREEDY only, and the fallback is reported.
- The gate gained the metrics that would show a regression (holes_open, odd
  residuals, triangles, inverted and degenerate faces, components, edge ratio),
  dropped `min_interior_angle`, and pairs every comparison per seed. Timing runs
  serially.
- The cap pass would fan degenerately at a cone that is now a lattice vertex.
- Wiring gained `mergeComponentReport`, the script verb, the stub regeneration
  and an addon layout check. Several tests were vacuous and now measure their
  fixture on head first.
- The pin holds its class at the origin, not at its M4 position.
