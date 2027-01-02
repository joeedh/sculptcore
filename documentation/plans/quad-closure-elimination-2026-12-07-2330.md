# Plan: eliminate the integer closure constraints before M5 rounding

Status: pressure-tested on 2026-12-07 by three adversarial reviews (per-phase
buildability, semantics and correctness, cross-cutting seams and gates). Their
findings are folded in below, and the last section records what changed.
Nothing here is implemented. Whether to start is the user's decision.

## Goal

Make M5 (source/remesh/quantize/) choose its integers in a space where every
choice closes. Two kinds of constraint are eliminated exactly before rounding,
by pivoting on unit coefficients the way CoMISo's constrained solver does:

- the loop-closure constraint at each closed fan;
- the fixed-point constraint at each locked cone.

The integers that remain free are the cone positions, plus the translations that
no closure determines (the cycles of the cut's junction graph). Every side's
translation is then derived from them in integer arithmetic. Rounding therefore
cannot produce a unit dislocation at a closed regular fan or a parity mismatch at
a locked cone.

## Why

Fox seed 5 at `target-quads 15000, pre-remesh 1` is infeasible in both cone
lattice arms (documentation/plans/quad-cone-lattice-2026-12-06-1158.md, "Fox
seed 5 diagnosis" and "Failure classification"). Every unroundable side touches
a regular vertex whose locked integers compose to a unit translation. The cause
is that M5's integer unknowns are per cut edge. Greedy rounding locked three
edges of one seam chain to −12, −13 and 13 within `confidence_radius` 0.3, and
no seamless map realizes that. Lowering the radius to 0.2 removes the off-arm
dislocation but not the on-arm one, and costs 30% more quantize time.

Since 9b5a25a the retry ladder ranks infeasible attempts last, so on this seed it
picks the coarser-target rung. That is a stopgap: it changes the target density
to dodge an ordering accident.

miq.md Q5 defers an exact constraint route until three conditions hold. Condition 1, that
corpus feasibility failures occur at a rate that matters, is now met by fox
seed 5 and fox-messy. Condition 2, the strategic fork between MIQ rounding and
the T-mesh / QGP reframing, is not resolved. This plan is much cheaper than Q5
and does not foreclose that fork. If the reframing is chosen, the plan is dead
weight, as Q5 would be. See "Relation to miq.md Q5" for what this plan omits.

## How the integers are chosen today

The solve has `2M` continuous unknowns, the `(u, v)` of each corner class
(sys.cornerClass). The cut graph is the cotree of a dual spanning forest
(source/remesh/param/cut_graph.h), so it cuts every non-tree edge and touches
every interior vertex. Each interior cut edge is a side (t_mesh.h
`QuantGraph`). A side's translation is not an unknown. It is read from the
classes on both faces at each endpoint, `t = B x_b − A x_a`, and the seam
penalty `lam_seam` makes the two endpoints agree. Each component's pin class
carries a 1e6 diagonal at the origin (quantize_ilp_solve.cc:176).

Two stages pick integers:

- `lockCones()` (quantize_ilp_cones.cc, run only under `cone_lattice` with
  `GREEDY`) locks one class per lock-set cone to a point of Z² with a `lam_fix`
  diagonal penalty. It works in halving batches, with a full refactor
  (`solveAll(true)`) after each batch. On a component it treats as closed, it
  holds back the last ±1 cone and locks it where the others force it.
- `roundIntegers()` (quantize_ilp_round.cc) locks sides most-confident-first in
  vertex-independent batches. It re-solves between rounds through the local
  Gauss-Seidel tier, the updown path or a refactor. Sides the rounds never reach
  are rounded at the end.

Nothing ties the sides of one seam chain to one integer, and nothing checks a
batch's integers against closure. Closure holds only when the re-solves between
rounds pull later sides onto integers that agree with earlier ones.

## The integer constraint system

A closed fan is a cycle of corners around one vertex, walked with the step
`c = next(radial_next(c))` that `vertexHolonomy` (t_mesh.cc) uses. Each crossing
applies a quarter-turn rotation and adds the side's translation. The composed
translation `T` is therefore a sum of side translations, each multiplied by `±R^k`
(a unimodular block).

Rows are emitted per fan, not per vertex. Today `vertexHolonomy`,
`loopClosureResidual` and `classifyCones` start from one corner per vertex.
Their walk never checks that the corner stays on the same vertex, and
`interiorEdge` accepts misoriented manifold pairs. The emitter walks corner
orbits and checks `m.c.v[c] == v` at every step. Rows are assigned as follows:

- A closed fan with holonomy rotation `K = 0` contributes `T(t) = 0`. This
  includes vertices with `pole_index` ±4. MIQ would also round those to Z²; this
  plan leaves them off the lattice, as a known gap.
- A lock-set cone contributes `T(t) − (I − R^K) G_c x_c = 0`. Here `x_c` is the
  Z² position of the pinned class `coneCls`, and `G_c = rotM(sys.gauge[f0])`,
  with `f0` the face of the corner `coneCorners[coneCornerOfs[i]]`. The walk
  starts at that corner, which is the corner `coneCls` comes from.
- These nodes are row-less: open fans (boundary or non-manifold edge, runaway
  walk); misoriented fans; vertices with more than one fan; and closed K ≠ 0
  fans outside the lock set (index +2 with `cone_lock_plus2` off, and K = 2
  without `pole_index` −2). An unlocked K ≠ 0 fan has a continuous position, and
  `I − R^K` is invertible over the reals, so its row constrains no integer.

Every row is homogeneous, so the system always has the zero solution and is
never inconsistent.

### The Gaussian-integer view

Identify a Z² translation with a Gaussian integer `a + bi`. The quarter turn `R`
is multiplication by `i`, so every block `±R^k` is a unit of Z[i] and every row
is a single equation over Z[i]. A lock-set cone's coefficient is `(1 − i^K)`
times a unit, which is `(1 + i)·unit` at ±90° and `2·unit` at 180°. A free
branch's coefficient in a root relation is a sum of two units, one per endpoint
path, so it is 0, `(1 + i)·unit` or `2·unit`. Every coefficient is therefore a
unit times a power of `(1 + i)`. The elimination runs in Z[i] on pairs of int64.
It never splits a Z² unknown into separately pivoted coordinates.

## Elimination

The elimination runs once per quantize call, after `untangleArap()` and before
any integer is locked. It never touches the continuous system. It runs once per
component of the solve's interior-edge face adjacency (the components
`lockCones` builds for `compOpen`).

1. Merge sides into branches. At a closed `K = 0` fan with exactly two cut
   sides, the row is `u₁ t₁ + u₂ t₂ = 0` with `u` units, so `t₂ = −u₂⁻¹ u₁ t₁`
   exactly. A union-find over sides through such fans gives each branch one
   representative translation, and each side stores its unit from it.
   Branches split at every lock-set cone, at every row-less node, and at cut
   degree other than 2. A chain that closes on itself through degree-2 fans
   ends in a row `(1 − h) t = 0`, where `h` is the chain's composed unit. That
   gives `t = 0` when `h ≠ 1` and leaves `t` free when `h = 1`. The union-find
   must detect such a cycle rather than absorb it.
2. Trim leaves. A closed `K = 0` fan with one cut side forces that branch's
   translation to zero. Remove the branch and re-examine its other end. Repeat.
   This reaches the minimal cut that the XXX note in cut_graph.h describes,
   without changing the cut.
3. Merge every row-less node of the component into one virtual root. A
   component with no row-less node takes an arbitrary lock-set cone or junction
   as its root.
4. Eliminate along a spanning tree of the junction graph from that root.
   Processing nodes from the leaves up, each node's row is solved for its
   parent branch through the branch's unit coefficient. The parent's translation
   becomes a Z[i] combination of its children's translations and, at a cone, of
   `x_c`.
5. Branches off the spanning tree keep their translation as a free unknown.
   Their number is the cycle rank of the junction graph after step 3. A disk
   whose cones are all locked has none, since the cotree cut of a disk is a
   forest with one boundary vertex per tree. A closed genus-g component has 2g.
6. A component with no row-less node has a root relation. That is the root's
   own row after substitution: one Z[i] equation over the component's cone
   positions and free branches. The forced cone lock satisfies it today only to
   solver precision. A component with a row-less node has no root relation. This
   replaces `lockCones`' test, which treats a component as closed whenever it has
   no open edge, even when it holds an unlocked +2 cone.

Each root relation is reduced as follows:

- Divide the relation by the smallest power of `(1 + i)` among its
  coefficients. The division is exact because the relation is homogeneous.
  Afterwards some coefficient is a unit.
- The reserved pivot is any unknown whose coefficient is now a unit. With only
  180° cones (the pillow), every coefficient is `2·unit` and the division
  leaves all of them units. If any ±90° cone is present, a 180° cone never
  qualifies.
- At derivation time, assert that the pivot's coefficient is a unit.

No change of variables is needed, so every unknown stays a whole cone or a whole
branch, and every lock pins both coordinates as today.

Each side's translation is now a fixed Z[i] combination of the free unknowns.
The plan never forms that matrix. A leaf-up pass over the junction trees
evaluates every branch from given values in O(sides), and each side's unit gives
its own translation.

The arithmetic is checked at runtime, not with `assert`, because the shipped
WASM build is Release with `-DNDEBUG`. An int64 range failure or a broken walk
invariant aborts the elimination, sets the stat `elim_aborted`, and falls back
to `GREEDY` rounding with `lockCones()`, whatever `cone_lattice` says.

## Rounding over the free unknowns

A new bool `quant_eliminate` (`RemeshParams`, mapped to
`QuantizeParams::eliminate`) selects it. It is plumbed like
`quant_cone_lattice`: remesh_params.h, remesh.cc, bindings.cc (so the generated
TS and pyi change), cli/remesh_cli.cc (`--quant-eliminate`), cli/manifest.cc,
debug/remesh_app.cc (argument list, dump and parser), debug/remesh_ui.cc,
debug/script_remesh.cc and tools/remesh_corpus.mjs. It is independent of the
`GREEDY`/`DIRECT` choice (`quantize_direct_rounding`). `fast_quantize` keeps its
behaviour: a `DIRECT` attempt that falls back to `GREEDY`, each under
elimination when the flag is set. Elimination implies the cone-lattice
semantics, so it ignores `quant_cone_lattice`. `RemeshParams` is passed by
pointer through `Mesh_quadRemesh` (remesh_c_api.cc), but its hosts build it
through the binding manager and set fields by name, so a new field needs no
layout change in the parent repo or the Blender addon. Exposing the flag in the
app's QuadRemeshOptions is optional.

Under `GREEDY`:

- The candidates are the free unknowns as Z² points: each lock-set cone
  position, and each free branch. Confidence is the distance of the current
  continuous value from Z² (`latticeDist`). A branch's value is read through
  `sideAvg` on its representative side.
- A batch holds at most half of each component's remaining candidates, most
  confident first, within `confidence_radius`, always at least one. The
  reserved pivot of a root relation is never in a batch.
- A cone locks with the `coneK` diagonal penalty. A free branch locks every one
  of its sides at the integer its unit gives, through `fixed` and `g.t_int`.
- The candidates are independent integers, so the vertex-independence rule is
  not needed for closure. miq.md Q3 keeps that rule because it is needed for
  closure under per-side rounding, and Q5.e drops it only once locks hold
  exactly. Here the targets close by construction while the locks remain
  penalties, so Phase 4 measures the rule both ways for quality.
- When the last dependency of a derived branch is rounded, the branch locks its
  sides at the derived integers in the same round. Each junction-tree node keeps
  a counter of unrounded dependencies, decremented when an unknown is rounded:
  along one root path for a tree branch or a cone, along both endpoint paths for
  a free branch. On genus-0 meshes most sides are trimmed and lock at zero in the
  first round. That is far over `updown_max_cols`, so it costs one full refactor.
- When everything else in a root relation is rounded, the reserved pivot is
  derived and locked like any other cone: `coneLocked = 1`, `CONE_LOCKED` in
  `.remesh.v.cone_lock`, and counted in the cone stats. `coneResidual`,
  `countCoincidentLocks`, the caps' exclusion of locked cones
  (quad_extract_caps.cc) and the census read those fields.
- After the last batch, the pass checks every row on `g.t_int` and on the
  locked `coneK` in integer arithmetic, and writes the result to the stats. A
  nonzero row is a bug. Then the final solve runs as today.

The incremental solve paths must learn about cone locks. Today
`appendLockToSystem`, `tryLocalSolve`, `applyPendingLocks` and the
`fixed[s] && !factored[s]` count in `solveAll` see sides only, while
`assembleRhs` already adds the `coneK` term. A cone locked in a round with no
pending side would solve a stale factor against a right-hand side that includes
its lock, which gives a wrong `x` and no error. `lockCones()` avoids this by
refactoring after every batch. The plan extends the incremental paths instead:

- a `coneFactored` flag per cone;
- the cone's two diagonals added to `Acur` through `diagSlots`;
- two rank-1 updown columns, `sqrt(lam_fix)·e_{2c}` and `sqrt(lam_fix)·e_{2c+1}`;
- Gauss-Seidel seeds at `coneCls`;
- a class → candidate map that covers each cone's corner classes and every side
  of a free branch, for the incremental re-key after a converged GS round.

A test locks a cone and a side in the same round with the local tier on, and
compares the result against `solveAll(true)`.

Under `DIRECT`, every free unknown rounds at once and the rest are derived. That
case exists for the Q4 comparison and for `fast_quantize`.

## What it replaces and what it keeps

Replaced when `quant_eliminate` is set:

- The per-side greedy loop in `roundIntegers()`. `confidence_radius` stays, as
  the batch cutoff over free unknowns.
- The batch schedule and forced lock in `lockCones()`, and
  `cone_lock_unforced`. A pillow (with `cone_lock_plus2`) puts all four cones on
  Z². `lockCones()` returns early for anything other than `GREEDY` today, so
  `cone_lock_coincident` and `lock_cones_ms` move into the new stage.

Kept unchanged:

- classifyCones' lock-set rules: ±1 always, −2, +2 behind `cone_lock_plus2`,
  open fans excluded.
- The continuous formulation: per-class unknowns, the `lam_seam` seam penalty,
  `lam_fix` locks, the pin and the ARAP continuation (which needs soft seams,
  per miq.md).
- Fold repair after rounding: `stiffenInjectivity()` and Tier-3
  `reparamFoldPatches()`. Neither changes an integer.
- Tier-5 singularity cancellation upstream, in the field stage.

Changed:

- Tier-1b `relaxSeamIntegers()`. Today a probe changes one side's `g.t_int`.
  Under cone locks only sides whose endpoints are both on open fans qualify,
  because a closed endpoint would break closure. Under elimination a move is a
  unit move of one free unknown, and each probe column re-derives every
  dependent side and the reserved pivot's `coneK`, then restores them. That is
  O(sides) per column. The matrix depends only on which sides and cones are
  locked, so a probe is still an RHS-only re-solve once the incremental paths
  above handle cones.
- Inside a component with a root relation, a move also moves the reserved
  pivot, which may be far away, so probes are not local. Phase 3 restricts
  moves to pairs of unknowns near the fold whose relation coefficients cancel,
  so the pivot does not move. Moves on free branches whose relation coefficient
  is 0 are always local. Until Phase 3 lands, Tier-1b keeps its current
  open-fan side filter, which stays correct because its feasibility check
  rejects any move that breaks closure.

## Relation to miq.md Q5

Q5 eliminates the continuous seam equalities and the locks from the linear
system. That needs new factor maintenance (Q5.c), an ARAP reconciliation (Q5.d)
and a CHOLMOD-free WASM answer. This plan eliminates only the integer layer. The
linear system's sparsity pattern and the WASM solver are unchanged, and the
penalties still decide how closely the continuous map follows the integers.

Feasibility therefore stays a residual measured against `integer_tol`. The
integer targets are consistent, but a residual above tolerance can still come
from the penalties. With penalties the residual is about the energy gradient
over the penalty weight, and the gradient grows with the distance between the
integer targets and the continuous optimum, which rounding sets. The pin is a
second source: once locks fix the translation gauge, the 1e6 pin at the origin is
an extra positional constraint on a regular class. Q5's fold correction applies
here too, so fold reduction is not a goal.

## Cost

The elimination and the leaf-up derivation are linear in the number of sides,
a few milliseconds at fox scale (19750 sides).

The rounding cost moves from rounds of sides to batches of free unknowns. On fox
seed 5 the off arm runs 773 greedy rounds (1211 at radius 0.2). The on arm
spends 37% of quantize time in `lockCones()`, about 11 halving batches at one
refactor each. Under elimination there are:

- about 600 cones;
- the free branches, which number zero on a disk with all cones locked and 2g
  per closed genus-g component. Merging row-less nodes into one root can add
  more: a cut path between two holes, or between two unlocked cones, closes a
  cycle through the root. Phase 0 counts them on the scanned assets;
- one refactor for the first round's trimmed sides.

With cone locks on the incremental path, a cone batch costs updowns rather than
a refactor. Batches cut off by `confidence_radius` are not bounded by log n,
which Phase 4 measures.

The budget is `rounding_ms + lock_cones_ms` at or below the cone-lattice on
arm, and total quantize time at most 10% above it, on every corpus asset. Both
are medians of three serial runs. Fold repair dominates fox's quantize time, so
the total alone would hide the change.

## Phases

### Phase 0: build and check the constraint system (no behaviour change)

- Emit the rows by walking corner orbits. Assert that the vertex stays the same
  at every step, and classify misoriented and multi-fan vertices as row-less.
  Report how often each case occurs.
- Check the emitter against the continuous solution. Evaluate every row with
  per-endpoint realized translations (`realizedT`) and class positions after the
  seamless solve. Built from the same class values, each row telescopes, so it
  must hold to roundoff (1e-9 relative), not to penalty precision. `sideAvg`
  gives only penalty precision and is not used here. Phase 0c of the cone-lattice
  plan found the rotation direction wrong at every cone, and this check is what
  catches that class of bug in `G_c` and the block signs.
- Evaluate the rows in-process on the final `g.t_int` of a `GREEDY` run, and
  print the vertex ids of nonzero rows. On fox seed 5 at the gate configuration,
  at commit 9b5a25a, the expected ids are 5181 (off arm) and 7093 and 12849 (on
  arm). The earlier dumps came from an uncommitted patch, so this check is the
  replacement for them.
- Report per run: fans with rows, row-less nodes by kind, sides, branches after
  merging, after trimming, junction nodes, free cones, free branches, root
  relations and the (1 + i) power each was divided by.
- New manifest fields, for both arms: `max_loop_closure` (computed today but not
  written), `cone_row_violations`, `elim_closure_exact`, `elim_aborted` and the
  counters above. Each one goes into `mergeQuantizeStats`
  (remesh_components.cc), because the messy-character preset runs per
  component, and into the stat print in debug/script_remesh.cc.

### Phase 1: elimination and derivation, with tests

In a new quantize_ilp_elim.cc beside the other stage files, declared in
quantize_ilp_internal.h. Tests in tests/test_remesh_quantize.cc:

- A property test on the grid, cylinder, torus, pillow and cone fixtures. For
  random integer values of the free unknowns, every row evaluates to exactly 0
  on the derived `t_int` and `coneK`.
- The pillow needs `cone_lock_plus2 = true` and `curvature = false` to have
  lock-set cones. Its root relation is divided by 2, and all four cones end on Z².
  The existing assertion `cone_lock_unforced == 1` stays for the `GREEDY` arm.
- The torus uses a curvature-aligned field. Assert `cones_lockset == 0` before
  asserting two free branches.
- An abort test injects an invariant failure through a test hook and checks
  that the run falls back to `GREEDY` with `lockCones()` and reports
  `elim_aborted`.

### Phase 2: rounding behind the flag

- The incremental-path changes for cone locks, with the same-round cone-and-side
  test against `solveAll(true)`.
- The `quant_eliminate` plumbing, the rounding loop and the stats.
- A test that greedy fails where elimination succeeds. A test hook forces
  greedy to round one seam chain's sides to different integers (the fox seed 5
  pattern on a 2-spoke chain). Assert a dislocation under `GREEDY` and none under
  elimination, where the chain is one unknown.
- `testOverConstrainedFallback` runs under elimination too. It must still
  return a valid non-integer result without crashing, with
  `elim_closure_exact` true: the integer targets close even when the starved
  penalties cannot reach them.
- Determinism across two runs. An elimination arm of the extract pipeline test
  (test_remesh_extract.cc, `holes_capped == 0` with cone locks on).

### Phase 3: Tier-1b on free unknowns

The adapted move set, with `tier1b_probes` and `tier1b_accepts` compared against
the cone-lattice on arm.

### Phase 4: measure

A corpus A/B paired by seed, with serial timing, over the sets the cone-lattice
plan used (sweep s1, preset s1–3, gate s1–5). Three arms:

- `GREEDY` with cone lattice off (shipping);
- `GREEDY` with cone lattice on;
- elimination, with the vertex-independence rule both ways.

Report infeasible runs, folds, capped and open holes, inverted plus degenerate,
components, field deviation, quantize time with the lock and rounding split,
the retry rung picked, and:

- The gap between each derived branch's integer and its realized value at the
  moment its last dependency is rounded, before the re-solve. After the re-solve
  the gap is about 0 regardless of quality, so measuring there is meaningless.
- The fold change per batch, binned by junction-tree distance to the root. The
  rounding error of every descendant accumulates in branches near the root and
  in the reserved pivot.
- For every run that misses `integer_tol`, the residual after a re-solve at 10×
  the penalty weight, and the distance from the integer targets to the
  continuous optimum. A residual that drops about tenfold is penalty-limited.

Gate:

- Fox seed 5 is feasible at the gate configuration on the first attempt
  (auto-retry off).
- `elim_closure_exact` holds and `elim_aborted` is 0 on every run.
- No run is infeasible beyond what the 10× re-solve shows to be penalty-limited.
- Capped and open holes, inverted plus degenerate, components and field
  deviation do not regress beyond seed noise, against both `GREEDY` arms.
- The time budget above.
- The WASM build still links. Tests are native-only (`tests/` is skipped under
  `BUILD_WASM`), and emsdk is not installed in every environment, so this is a
  link check only.

If the gate fails on quality, stop and report. Making elimination the default is
a separate decision for the user.

## Progress (2026-12-08)

Phases 0 to 2 are implemented in quantize_ilp_elim.cc behind
`QuantizeParams::eliminate` (off by default). With the flag off the output is
byte-identical: fox seed 5 at the gate configuration writes the same OBJ as the
shipping build, with the cone lattice off and on.

Phase 0 on fox seed 5 at the gate configuration:

| | cone lattice off | cone lattice on |
|---|---:|---:|
| rows | 19,727 | 19,727 |
| row-less: open, unlocked | 22, 12 | 22, 12 |
| branches, forced zero | 10,807, 7,029 | 10,807, 7,029 |
| junction nodes | 3,755 | 3,755 |
| free cones, free branches | 597, 23 | 597, 23 |
| root relations | 0 | 0 |
| realized row check | 3.2e-13 | 3.2e-13 |
| regular rows violated (vertex ids) | 1 (5181) | 2 (7093, 12849) |

The violated rows are the dislocations predicted above. No misoriented or
multi-fan vertex occurs on fox. Every component reaches a row-less vertex, so
fox has no root relation and no pivot.

The gauge pin forced one design change. `buildSeamlessSystem` pins one class
per component at the origin with weight 1e6, and on the UV sphere and the
pillow that class sits at a K ≠ 0 vertex. A pinned class fixes x, so the
vertex is no longer free. Without a row, the derived sides fought the pin and
left a residual of 0.126 on the sphere pipeline test. Such a vertex now gets the
row T(t) = 0, walked from its pinned corner (`ELIM_PINNED`, counted in
`elim_pinned`). A pinned lock-set cone is on Z² through the pin and gets no
second lock.

The tests in test_remesh_quantize.cc cover the Phase 1 property test and the
abort fallback, rounding under `GREEDY` and `DIRECT` with exact closure, the
incremental-versus-refactor solve check, determinism, the over-constrained
torus and the split chain. Incremental solves agree with a refactor to 2e-7
on the sphere. test_remesh_extract.cc runs an elimination arm of the sphere
pipeline, which caps no hole.

On fox seed 5 at the gate configuration, elimination is feasible on the first
attempt, with 103 folds, 28 capped and 3 open holes, and 2 inverted faces. The
cone-lattice on arm is infeasible, with 141 folds and 46 capped holes. Rounding
takes 320 rounds and 23.4 s, against 12.0 s of cone locks and rounding on the
cone-lattice arm. The tau cutoff admits one low-confidence unknown per round
once the confident ones are spent, so the time budget is at risk. Phase 4
measures it.

Phase 3 makes Tier-1b move free unknowns under elimination. A candidate is a
free branch through an edge of a folded face, or a free cone at one of its
corners. Each probe re-derives every side and cone target from the moved
unknowns, so the closure rows hold by construction, and solves against the
kept factor like the per-side probes. An unknown with a nonzero relation
coefficient moves together with a second fold-adjacent unknown of the same
relation whose unit coefficient cancels it, so the reserved pivot does not
move. An unknown with no partner is not probed. On fox seed 5 at the gate
configuration, Tier-1b ran 284 probes and accepted 9, and folds fell from 103
to 80 with every row closed. The cone-lattice on arm makes no probe, because
its open-fan side filter leaves no candidate. On the noisy sphere in
test_remesh_quantize.cc, folds fall from 237 to 163.

## Phase 4 result (2026-12-08)

The corpus A/B ran 28 seed-paired runs (sweep s1, preset s1–3, gate s1–5),
timed serially with one run per arm rather than the median of three. The arms
were `GREEDY` with the cone lattice off (g0) and on (g1), elimination (el), and
elimination with the vertex-independence rule (ev). Totals:

| metric | g0 | g1 | el | ev |
|---|---:|---:|---:|---:|
| feasible | 27 | 26 | 27 | 27 |
| folds | 2,030 | 3,144 | 2,531 | 2,530 |
| capped holes | 3,282 | 810 | 767 | 765 |
| open holes | 46 | 42 | 53 | 54 |
| inverted + degenerate | 56 | 51 | 56 | 55 |
| components | 63 | 59 | 66 | 66 |
| field deviation (sum of means, deg) | 120.1 | 134.1 | 136.5 | 136.5 |
| rounding + cone locks (s) | 1,075 | 302 | 708 | 722 |
| quantize total (s) | 1,378 | 416 | 1,131 | 1,165 |
| pipeline total (s) | 1,505 | 533 | 1,248 | 1,287 |

Anime-girl drives most of the regression. Under el its open holes are 34
against 30 and 26, inverted + degenerate 20 against 15 and 16, and components
36 against 29 and 25. On anime-girl gate seed 5, rounding takes 103 s, of
which refactors are 82 s, and Tier-1b takes a further 49 s.

Gate verdicts:

- Fox seed 5 is feasible on the first attempt under el and ev, and infeasible
  under both `GREEDY` arms. Pass.
- `elim_closure_exact` holds and `elim_aborted` is 0 on all 28 runs. Pass.
- Anime-girl gate seed 5 is infeasible under el and ev, and feasible under both
  `GREEDY` arms. The 10× re-solve was not run, so whether it is penalty-limited
  is open.
- Open holes, components and field deviation are worse than both `GREEDY` arms.
  Inverted + degenerate ties g0 and is worse than g1. Capped holes are the only
  metric better than both. Fail.
- Rounding plus cone locks takes 708 s against 302 s on g1, and the pipeline is
  134% slower than g1. Fail.
- The WASM build links with the Phase 3 code. Pass.

The derived-branch gap, measured when a branch's last dependency is rounded and
before the re-solve, has a mean of about 0.5 cells on every asset and a maximum
of 0.8–1.4 cells. A mean of 0.5 is what rounding to a uniformly random integer
would give, so the rounded free unknowns do not keep the derived translations
near their continuous values. This matches the risk listed below and is the
likely source of the extra folds and holes. The per-depth fold binning was not
run.

The vertex-independence rule changes no metric beyond noise and costs about 3%
of time, so it was dropped. `quant_eliminate` stays off by default. Two options
for continuing are re-optimizing the derived branches between batches, and
bounding junction-tree depth with extra pivots.

## Re-solving between batches (2026-12-08)

Option (a) was to re-solve the continuous system after each batch with the
eliminated rows substituted, as CoMISo does, so that every derived branch stays
the least-squares fit to the unknowns fixed so far. The rounding loop already
does this. After each batch `solveRound` re-solves for the per-class uv
unknowns, and every side is a difference of those, so the closure rows hold in
the continuous solution up to the seam penalty. No solver change was made.

Temporary instrumentation in `roundEliminated` checked this on fox and
anime-girl seed 5 at the gate configuration. For each branch it compared the
value derived from the current continuous unknowns with the branch's realized
value, at the moment the branch's last dependency is rounded.

- The derived and realized values agree to a mean of 1.3e-4 (max 3.3e-4) on fox
  and 0.014 on anime-girl. The continuous solve is already the reduced one.
- The gap predicted from the rounding errors of that batch alone matches the
  measured gap to 1e-4 on fox (max 0.045 on anime-girl). The gap is the
  rounding error of the batch that completes the branch, carried through the
  branch's coefficients.
- Most derived sides are fixed in rounds that pick a single cone: 8,336 of
  9,318 on fox and 25,974 of 27,581 on anime-girl. In those rounds the gap is
  the cone's distance to its lattice point times |1 − i^K|, which is √2 for a
  valence-3 or valence-5 cone. The measured ratio is 1.42 on fox and 1.35 on
  anime-girl, where some single picks are branches with unit coefficients.
- The snap distance grows during the run. On fox the picked cone is 0.30 from
  the lattice on average over rounds 10–50 and 0.45 over the last 70 rounds.
  The re-solve after each pick does not move the remaining cones toward the
  lattice. The nearest-first order takes the cones that are close first and
  leaves the far ones for the end.

Later work showed that the remaining error is not a limit of the problem: rounding all free
unknowns together reaches a far lower energy (quad-field-length-scale-2027-01-02-0140.md §
"Why strips get long").

The mean gap of about 0.5 is therefore set by where the continuous solution
places the cones, not by a missing re-solve. For a single cone, rounding to the
nearest lattice point already gives the smallest gap. The cone-lattice
`GREEDY` arm snaps the same cones by the same distances, and absorbs the shift
in sides that no longer close, which appears as capped holes. The gap alone
therefore does not explain why elimination does worse than that arm on open
holes, components and field deviation.

Stage 1 of the option (a) gate was not run, because there is no change to
measure. Reducing the gap needs cones placed nearer the lattice before
rounding, for example by moving cones in the field stage.

## Risks and open questions

- Derived translations are not rounded to their nearest integer. Each one is
  whatever the rounded free unknowns imply. The re-solves between batches keep
  it close, but the error accumulates toward the root and into the reserved
  pivot. The cone-lattice plan measured pivot jumps of 1.3–1.6 cells with
  halving batches and 1.8–7.8 cells when everything else locks at once. Phase 4
  measures both the gap and its distribution.
- The pin. Dropping it to `eps` once a component holds a lock may remove a
  distortion source. That is a separate measured change, not part of this plan.
- Vertices with `pole_index` ±4 and K = 0 stay off the lattice.
- Coincident cone positions (`cone_lock_coincident`) are not addressed. Two cones
  can still round to the same or adjacent lattice points.
- Multi-fan and misoriented vertices are row-less, so they absorb closure the way
  open fans do. Phase 0 counts them. If they are common, emitting one row per
  fan is the follow-up.

## Pressure test record (2026-12-07)

Three adversarial reviews with fresh contexts read the draft against the code.

Buildability:
- Blocker: a cone lock reached the solve only through a full refactor. The
  incremental paths see sides only, while `assembleRhs` already adds `coneK`.
  Fixed in "Rounding over the free unknowns" by extending those paths and adding
  a parity test against `solveAll(true)`.
- Root-relation pivots were single coordinates while locks pin both. Fixed by
  the Gaussian-integer elimination, which keeps whole unknowns.
- Row-less nodes inside the tree had no row to solve. Fixed by merging them into
  a virtual root.
- There is no rounding enum exposed to the CLI, only `quantize_direct_rounding`.
  Fixed with the separate `quant_eliminate` flag and its plumbing list.
- Tier-1b probes change one side each. Fixed by re-deriving per probe column.
- Smaller fixes: cone state for `coneResidual` and `countCoincidentLocks`,
  `G_c = rotM(gauge[f0])`, the roundoff tolerance for the Phase 0 check, the
  first-round refactor, two counter walks for free branches, and the class →
  candidate re-key map.

Semantics and correctness:
- Blocker: row-less nodes other than open fans (unlocked K ≠ 0, failed walks)
  broke the tree elimination and the closed-component test. Fixed with the
  virtual root, and a root relation only for components without row-less nodes.
- Blocker: rows were per vertex, and the walk does not detect misorientation or
  multiple fans. Fixed by walking corner orbits with a vertex check and
  classifying both cases as row-less.
- The root relation is one equation over Z[i]. Every coefficient is a unit times
  a power of `(1 + i)`, so the extended-Euclid step was unreachable and unsound,
  and the pillow claim was wrong. Replaced by division by the smallest power,
  with a reserved pivot that keeps a unit coefficient.
- "Residual above tolerance is only conditioning" was not established. Replaced
  by the 10× re-solve classification and the pin note.
- The derived-gap metric measured after the re-solve. Moved to before it, with
  the per-depth fold binning.
- Smaller fixes: splitting at row-less K ≠ 0 vertices, self-closing chains, the
  ±4 gap and per-component scope.

Seams and gates:
- Blocker: the abort fallback was undefined. Defined as `GREEDY` with
  `lockCones()`, with `elim_aborted` and a test.
- The infeasibility gate was not measurable. Added `max_loop_closure`,
  `cone_row_violations` and `elim_closure_exact` to the manifest.
- New counters would be lost on per-component runs. Added
  `mergeQuantizeStats` and the script print to Phase 0.
- No ctest showed greedy failing where elimination succeeds. Added the forced
  split-chain test.
- Gating only against the cone-lattice on arm was too weak, because that arm
  failed its own gate. Now gated against both `GREEDY` arms, judged on the first
  attempt.
- The reserved pivot's lock state was unspecified, and extraction reads it.
  Now locked as `CONE_LOCKED`.
- The Phase 0 replay needed uncommitted tooling. Replaced with in-process row
  evaluation pinned to 9b5a25a.
- Smaller fixes: the WASM gate is link-only and the range checks are runtime;
  the vertex-independence citation is corrected; Q5's condition 2 is addressed;
  the pillow fixture's flags; timing is median-of-three on the lock and
  rounding split.
