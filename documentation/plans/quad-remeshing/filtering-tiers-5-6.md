# Quad-Remesh Filtering & Robustness: Tiers 5 and 6

This file is one part of the tiered filtering and robustness plan. See [index.md](index.md) for the other parts.

## Tier 5 — Singularity pair cancellation

**Goal:** remove residual spurious singularity clutter that curvature smoothing
(Tier 2) and the smoothness knob (Tier 4) left behind.

**Gated — and first decide whether it's needed at all.** The shipped code
*deliberately defers* this with a documented rationale (`singularity_adjust.h:13`,
`XXX:`): after M3's fixed-period Poisson re-solve the field already sits at the
integer-optimum **for its current singularities**, and the **no-spiral guarantee
comes from M5's quantization regardless**. So the marginal value is only
*aesthetic* singularity reduction, not correctness. Build this **only if** Tier
2/4 corpus metrics still show clutter that hurts the valence/skinny-quad numbers —
otherwise skip it. The fundamental fix is reducing the source (noise, Tier 2).
Tier 0d's convergence/band-pressure trace helps make that call: it separates
field singularity clutter from BK split/collapse churn, which look alike in the
final valence numbers.

### Approach (this is genuinely hard — not a `pole_index` edit)
M3 holds **period jumps fixed**; cancelling a pair is a **cohomology edit**:
- identify nearby opposite-index pairs (+k/−k adjacent in the dual graph);
- apply a **coordinated multi-edge period-jump change** along a path between them
  (the discrete move that annihilates the pair), then **re-run the phase solve**
  (M3) for the new period configuration;
- **roll back** if the validation metrics (parametrization folds, quantization
  feasibility, skinny-quad score) worsen — net-improvement-only;
- honor user pins; maintain `index_sum == 4χ` throughout.
Extend `field/singularity_adjust.{h,cc}` (this is the deferred work its header
flags, not a bolt-on).

### New params
| field | default | meaning |
|-------|---------|---------|
| `singularity_cancel` | `true` | enable opposite-pair (±1) cancellation (default-on since gate 5; both the C++ default and the app-op `BoolProperty` are `true`) |
| `singularity_cancel_max_sep` | `1.5` | pair-separation gate, in units of the target quad edge length (geodesic, not hops — "sub-resolution" = what the output lattice can't represent as distinct irregular verts) |

### Verification
- **gtest:** synthetic field with a planted adjacent +1/−1 pair on a flat region;
  assert the pair is cancelled and `index_sum` unchanged. A genuine pole (sphere's
  required singularities) must **not** be cancelled.
- **Corpus:** singularity count + fold count drop without raising skinny-quad
  score.

### Review gate 5
Inspect: planted-pair test, corpus deltas, confirm required poles survive.

### Gate decision (items 1–4 bench sweeps, 2026-06-11)

**Build it — for the scan/messy input class.** The source-reduction knobs
saturate well above zero: at max dosing (Tier 2 iters 8 / Tier 4 fs 2) the
anime-girl bench still carries 942–975 spurious pairs (only −18% from the 1151
baseline), ~19% of seamless folds co-locate with them, and extract regularity
plateaus at ~0.977. That residual clutter is exactly what this tier exists for.
Two qualifiers from the same sweeps:

- **It is not a fold fix for clean inputs.** The fold-heavy benches with zero
  spurious pairs (192-sphere, dab-sphere) are untouchable from the field side;
  their cost is quantize-side — the 192-sphere spends ~95% of its 11–15 min in
  tier-1b (~17k batched 4-probe triangular solves). That axis belongs to the
  tier-1b probe budget / solver work, not to this tier.
- **Configuration edits have fold leverage too.** The sphere fs=2/iters=4
  outlier (param folds 29,865 → 194 once the degenerate 2-pole configuration
  broke into 16 distributed singularities) shows singularity *placement* can
  dominate fold count — supporting the rollback-guarded cancellation/relocation
  design over a pure-aesthetics framing, and suggesting the validation metric
  set (folds, feasibility) will sometimes *reward* relocation on near-umbilic
  regions.

### Quantize-cost correlation (Tier-2/4 sweep manifests, 2026-06-11)

Cross-referencing the six agirl sweep manifests (fs ∈ {1,2} × cs ∈ {0,2,4,8};
pairs 1151 → 942 across the dose range) against their quantize profiles:

| config | pairs | sing | rounds | round_s | t1b_s | total_s |
|--------|------:|-----:|-------:|--------:|------:|--------:|
| fs1 cs0 | 1151 | 1480 | 1634 | 203.6 | 395.7 | 641.8 |
| fs1 cs2 | 1049 | 1270 | 1314 | 158.0 | 274.7 | 473.8 |
| fs1 cs4 |  991 | 1179 | 1261 | 180.3 | 368.4 | 589.7 |
| fs1 cs8 |  942 | 1067 | 1213 | 176.6 | 263.7 | 484.0 |
| fs2 cs0 | 1026 | 1256 | 1339 | 183.0 | 274.2 | 497.2 |
| fs2 cs4 |  975 | 1084 | 1168 | 152.0 | 345.9 | 537.4 |

- **Rounding rounds track singularity count ≈ linearly** (sing −28% → rounds
  −26% across the cs sweep) — the one real perf coupling: fewer poles means
  fewer integer classes to round.
- **Tier-1b is fold-regime-driven, not pair-count-driven.** The 192-sphere has
  zero spurious pairs yet spends ~926 s in tier-1b; on agirl, t1b swings
  264–396 s with no monotone relation to pairs (probes follow folds).
- **Wall-clock noise swamps config deltas**: an identical-config rerun
  (triage_on, byte-identical counters to fs1 cs0) landed at 772.8 s vs 641.8 s
  (+20%) — only counter deltas are attributable, never cross-session totals.

**Verdict:** noise pairs are primarily a *quality* problem (clutter, ~19%
co-located seamless folds, valence); their perf contribution is modest and
flows through the rounding-round count. The Tier-5 bench gate should weigh
quality metrics first, `rounds`/`round_s` second, and total wall-clock not at
all (same-session A/B only).

### Decimate-for-solve A/B (research/singularity-merging.md rec 2, 2026-06-11)

Same bench (agirl 148k tris, mean input edge ≈0.0037, 30k quads → L_quad =
0.00583, triage on), adding `--solve` decimation before the field solve:

| config | solve mesh | pairs | param_folds | rounds | total_s |
|--------|-----------|------:|------------:|-------:|--------:|
| full-res (fs1 cs0) | 148k tris | 1151 | 1226 | 1634 | 641.8 |
| `--solve 0.00583` (1.0×L_quad) | ~60k tris | 869 | 572 | 1056 | 345 |
| `--solve 0.00408` (0.7×L_quad) | ~120k tris | — | — | — | **DNF, killed at 3 h** |

- **At quad scale the win is real and broad**: pairs −25%, param folds −53%,
  rounds −35% — counter deltas, hence attributable. Solving the field on a
  coarser, BK-relaxed triangulation reduces the *source* noise, not just cost.
- **0.7×L_quad is lose-lose.** 0.00408 vs input mean 0.0037 is barely 1.1×
  coarsening — a near-full-res mesh whose triangle quality decimation made
  *worse*. The run spent ~2.9 h of CPU inside quantize (vs 642 s full-res,
  ≥17×, far beyond the ±20% noise band) and never reached extraction. The cost
  curve is **not monotone in solve resolution**: triangulation quality
  dominates triangle count in the fold/tier-1b regime.
- **Practical rule:** decimate-for-solve pays only at/near the quad scale.
  This reinforces the Tier-9 decision (`--solve` removed): the 1.0×L win comes
  from solving on fewer *and cleaner* triangles, which the field-aligned
  pre-remesh delivers strictly better than quality-blind decimation.
- The 3 h black box is also why quantize now streams `[quantize_progress]`
  running counters (the killed leg yielded only a wall-clock).

### Implementation (landed 2026-06-11)

`cancelSingularityPairs` (`field/singularity_adjust.{h,cc}`) — bounded rounds
of find → flip → re-solve, exactly the cohomology edit sketched above:

- **Pairing:** one bounded Dijkstra per +1 pole over interior, manifold,
  orientation-consistent regions (pinned verts excluded), pruned at
  `max_sep · target_edge_length` geodesic distance; greedy vertex-disjoint
  shortest-path selection so each edge flips at most once per round.
- **The flip:** a ±1 implied-period delta chained along the path with
  `periodSignAt` (the sign with which a period flip on edge e moves vertex v's
  pole walk), so every intermediate vertex's index transfer nets zero and the
  endpoints absorb ∓1. Deltas are added to the implied periods inside the
  fixed-period Poisson re-solve (`solvePhaseField`'s `edge_delta` hook).
- **Acceptance:** a round is kept only if the solver succeeded, `index_sum` is
  conserved, and the pole count strictly drops; otherwise θ/period/pole are
  restored from snapshots and the pass stops (net-improvement-only, as
  specified). Deterministic by construction (tie-broken extract-min, sorted
  candidates, no RNG).
- **Wiring:** `RemeshParams.singularity_cancel{,_max_sep}` → hook in
  `remesh.cc` after the singularity stage (gated on the derived `L_quad`
  scale); `cancel_*` counters in `RemeshRunReport` + CLI manifest; bindings;
  debug-app `remesh_adjust_singularities cancel=1` verb extension. All nine
  per-param surfaces are wired (incl. `remesh_app.cc`/`remesh_ui.cc` and the
  host `litemesh{,_ops}.ts`; the C++ default `false` is authoritative).
- **gtests** (`test_remesh_singularity`, all green): planted analytic ±1 pair
  on a flat grid — gate below the separation is inert, gate above annihilates
  it in 1 round / 0 reverts and the curl drops to the flat ground state
  (~7e-6); a sphere's 8 required +1 poles are untouched (no opposite-sign
  targets); pinning one endpoint blocks the pair; cancellation is
  byte-deterministic.

### Bench A/B + gate 5 verdict (2026-06-11)

The first `--singularity-cancel 1` agirl leg exploded (quantize sides 71,784
→ 211,392, killed mid-grind) and exposed a latent **multi-component cut-graph
bug**: `buildCutGraph` grew a *single-rooted* dual spanning tree, leaving
every component but the root's fully cut. The cancel pass legitimately moved
the first pole into a small accessory component, rooting the lone tree there
and leaving the main body (~139.6k faces) fully cut — the 139,608-side delta
is exactly F_main − 1. Even the off leg had silently carried its 47 accessory
components fully cut. Fixed in `b7a4bf2` (dual spanning **forest**, pole
components root at their first pole's face; regression test in
`test_remesh_param`), and **both legs re-ran on the fixed binary**
(same-session, legs concurrent):

| metric | off (buggy, ref) | off (fixed) | on (fixed) | on vs off |
|--------|---:|---:|---:|---:|
| cut_sides | 71,784 | 69,962 | 69,962 | = |
| singularities | 1,480 | 1,480 | **732** | −51% |
| spurious_pairs | 1,151 | 1,151 | **490** | −57% |
| rounding rounds | 1,634 | 1,580 | **752** | −52% |
| tier1b_probes | 19,072 | 14,244 | 8,080 | −43% |
| seamless folds near pairs | 8,468 | 8,399 | **1,377** | −84% |
| seamless_folds | 31,283 | 31,214 | 34,666 | +11% |
| param_folds (validation) | 1,226 | 1,102 | **739** | −33% |
| irregular interior verts | 809 | 656 | **538** | −18% |
| regular_interior_frac | 0.9677 | 0.9735 | **0.9779** | +0.44 pt |
| inverted_faces | 28 | 11 | 14 | +3 |
| output quads | 26,415 | 26,307 | 25,542 | −3% |
| quantize total_s | 991 | 588 | 416 | −29% |

- **Cancel pass: 373 of 384 attempted pairs cancelled, 0 reverted rounds**
  (sing 1,480 → 732 ✓ = 1,480 − 2·373 − 2 net-zero strays).
- Superseded 2026-12-07. The pole-index fan walk then followed non-manifold
  edges and ping-ponged across misoriented ones, so the index at a vertex next
  to such an edge moved on every re-solve and could roll back a whole round.
  The walk now stops there and those vertices get no index. The before/after
  numbers are in
  [quad-cone-lattice-2026-12-06-1158.md](../quad-cone-lattice-2026-12-06-1158.md)
  § Tier-5 rollback fix.
- `cut_sides`/`classes` are byte-equal off-vs-on as expected — the cotree
  size is topology-determined (tree = F − #components); rooting only picks
  *which* edges, which is what the buggy single root got wrong.
- **Gate 5: PASS.** Cancelled pairs translate ~1:1 into the predicted wins:
  rounds −52% tracks sing −51% (confirming the linear coupling measured
  above), realized param folds −33%, near-pair seamless folds −84%, irregular
  verts −18%. Raw `seamless_folds` ticks up +11% but the realized fold count
  after tier-1b/stiffening drops by a third — the pass removes precisely the
  *stubborn* (pair-co-located) folds. `inverted_faces` 11 → 14 is noise-scale.
- The cut-graph fix alone (off-buggy → off-fixed) was worth −41% quantize
  wall, param_folds −10%, inverted 28 → 11, and output components 48 → 16:
  the fully-cut accessories had been quantizing into garbage shards. Of 61
  input components only 16 (off) / 12 (on) survive to extraction — tiny
  components below quad scale now honestly produce zero quads (a Tier-6
  component-policy item, not a quantize bug).
- Per the gate verdict, `singularity_cancel` is now **default on** (the C++
  `RemeshParams` default plus the one diverging surface, the app op's
  `singularityCancel` `BoolProperty` in `litemesh_ops.ts`).

### Pair-separation A/B, max_sep 1.5 vs 2.0 (2026-12-08)

This A/B asks whether widening `singularity_cancel_max_sep` from 1.5 to 2.0
target edge lengths buys quality. The run used `remesh_cli` through
`tools/remesh_corpus.mjs` over 28 seed-paired runs (sweep s1, preset s1–3,
gate s1–5), timed serially. Each seed ran both values with the cone lattice
off and on, interleaved.

Totals over the 28 runs (1.5 → 2.0):

| metric | cone lattice off | cone lattice on |
|---|---:|---:|
| feasible | 27 → 28 | 26 → 26 |
| poles after cancellation | 7,443 → 6,182 | 7,516 → 6,238 |
| folds | 2,030 → 2,150 | 3,144 → 3,048 |
| capped holes | 3,282 → 2,882 | 810 → 778 |
| open holes | 46 → 51 | 42 → 50 |
| inverted + degenerate | 56 → 50 | 51 → 48 |
| components | 63 → 67 | 59 → 61 |
| field deviation (sum of means, deg) | 120.12 → 119.96 | 134.14 → 135.70 |
| quantize time (s) | 1,400 → 1,282 | 440 → 412 |

- The wider reach cancels about 17% more poles in both arms, and quantize time
  falls 6–8%.
- Open holes rise in both arms (+5 and +8). Anime-girl gets worse in both:
  with the lattice off its folds go 1,548 → 1,705, inverted + degenerate
  15 → 20 and components 29 → 34; with the lattice on, inverted + degenerate
  goes 16 → 25.
- With the lattice on, field deviation rises on fox-messy (6.65 → 7.21) and
  anime-girl (5.28 → 5.41).
- Fox gate seed 5 becomes feasible with the lattice off. No run loses
  feasibility in either arm.

The default stays at 1.5. Pole cancellation and speed improve at 2.0, but open
holes regress in both arms, and anime-girl's inverted faces and components
regress beyond seed noise.

---

## Tier 6 — Boundary / thin-part / component policy

**Goal:** define how characters' awkward topology is handled — the current levers
are just `cap_odd_holes` and `buildTriCopy`'s single-outer-boundary assumption
(`remesh.cc:48`). **Scope carefully; some of this is research-grade — document
limits, don't over-promise.**

> **Two different "hole" problems — keep them separate.** `cap_odd_holes` and the
> cap path at `quad_extract.cc:530` are **output residual cleanup**: they close
> spurious boundary loops left in the *extracted quad mesh*. **Input hole policy**
> (below) is a **pre-solve** concern on the *triangle input*, a separate
> triangulation/patching problem. Do not conflate them or describe input filling
> as "generalizing `cap_odd_holes`".

### Decisions to implement
- **Per-component independent remesh** (rides on Tier 1's component split):
  optionally remesh disconnected accessories separately so one component's field
  doesn't perturb another.
- **Input hole policy (pre-solve):** classify input boundary loops by rim length;
  **fill tiny holes** (nostrils, small punctures) by triangulating them *before*
  the field solve so they don't seed spurious boundary constraints, while
  **preserving large boundaries** (mouth, sleeve cuffs, eyelids) as open. This is
  new pre-solve patching, distinct from the output cap path.
- **Better output hole capping** (the extraction cap, `quad_extract.cc:530`):
  today every cap is a center fan — acceptable for small even rims (center
  valence n/2) but a single high-valence pole on large ones — and an *odd* rim
  gets either one triangle (opt-in `cap_odd_holes`) or stays open. Parity
  (4F = 2E_int + E_bnd) says a disk with an odd boundary can never be all-quad,
  so a real odd-hole cap must touch the surrounding mesh: split one rim edge
  (rim becomes even; the adjacent quad becomes a pentagon) and propagate the
  quad-strip split a few faces, terminating in a valence 3-5 pair, then cap the
  even rim normally. Large even rims (n ≳ 12) should bridge / recursively split
  into smaller rims (or grid-fill when the rim decomposes into 4 sides) instead
  of fanning. Once the odd cap is all-quad, revisit `cap_odd_holes`'s default —
  the all-quad-contract reason for off disappears. Keep this distinct from the
  input hole policy above; the two must not double-close a legitimately-open rim.
  - **Measured (6.0 diagnostics, fox @ 15k quads, cap_odd=1):** 198 output rims →
    103 capped (52 odd = the 52 output tris), 95 open: **48 size** (all n < 4 —
    tiny 2–3-edge slits; the >2048 side is impossible at 1598 boundary edges),
    **34 pinched** (rim revisits a vertex), **13 border-heuristic** (input has 4
    real holes → ~9 spurious), 0 odd-skipped, 0 untraced. So the dominant fixes
    are: cap/weld tiny rims (n=2 zip, n=3 triangle or split-to-4 quad), split
    pinched rims at their pinch vertices into simple sub-loops, and per-loop
    input-rim correspondence to replace the global `inputClosed` heuristic.
  - **DONE (6.1):** all three landed in `quad_extract.cc` — n=3 triangle cap
    (no digons exist; n<3 stays in the size bucket), pinch-split worklist
    (`holes_pinched_split`; the pinch vert becomes an edge-manifold bowtie), and
    a per-loop real-border classifier: mean rim-vert distance to the input
    boundary polyline ≤ 1.0 × mean rim edge (`kBorderTol`; real borders measure
    ~0.7 cells — the extracted rim is the outermost full lattice line — vs ≥ 1.6
    for spurious rims; fox's 4 "holes" are single-edge sub-grid cracks, so none
    are real). **Fox @ 15k, cap_odd=1: boundary loops 94 → 0** (watertight;
    1598 → 0 boundary edges), 253 rims capped (158 odd → tris, was 52), 0 open.
    Plane-with-hole unchanged (2 rims classified border, kept open); gtest
    `testPlaneHoleBorders` pins it. Known limitation → 6.3: an input hole
    within ~1 cell of an output rim would classify as border; sub-grid input
    cracks (fox) are now capped in the *output* — the input-side fill
    (`input_hole_fill_max_frac`) remains the principled fix.
  - **DONE (6.2):** the all-quad odd cap landed as **odd-rim pairing**, not the
    single rim-edge split sketched above — that termination is impossible: the
    same parity argument (4F = 2E_int + B) applied to the split's patch shows a
    lone odd rim always costs ≥ 1 triangle, while Σ rim lengths even per
    component means odd rims come in *pairs*. So `quad_extract.cc` traces the
    dual quad strip from each odd rim edge (in one edge, out the opposite);
    when it exits at another unpaired odd non-border rim, every strip quad is
    split in two lengthwise (a "ladder" split off the entry/exit edge
    midpoints) — both rims gain one vert, turn even, and cap all-quad
    (`odd_rims_paired` in `ExtractStats` + manifest). Unpairable odd rims fall
    back to a fan with one cap triangle (provably minimal). Even-rim emission
    hardened alongside: chord-split candidates rejected when a sub-piece folds
    (Newell vs parent) or is a sliver (isoperimetric `4πA/P² < 0.2` — its
    centroid fan degenerates to a bowtie), and the 4-rim single-quad close is
    gated on agreeing with the adjacent faces' Newell sum (`flatQuadOk`); fixes
    sphere/reproject `inv 1 → 0`, simple.obj `inv 5 → 2`. **Fox @ 15k,
    cap_odd=1: output tris 158 → 48** (110/158 odd rims paired; the 48 are
    unpaired-rim fallbacks), still watertight (0 holes), inverted 70 → 93 vs
    cap_odd=0 across all 253 caps (fan pleats on ragged rims; smoothed by
    reprojection). gtest `testOddCapExtract` pins the capped-cylinder pair:
    watertight, all-quad, euler 2, `odd_rims_paired == 2`.
  - **DONE (6.3):** `input_hole_fill_max_frac` landed as `fillInputHoles`
    (`triage.cc`), run on the work copy right after triage and before any field
    math: trace input boundary loops opposite the face winding (per-vert
    boundary-edge incidence; != 2 = pinch → preserve), then triangulate every
    simple loop whose rim length < frac × total boundary length — single
    triangle at n=3, centroid fan (attrs row-copied from a rim vert) above.
    Counts land in `TriageReport` (`input_holes_{filled,kept}` +
    `input_hole_fill_faces`), the manifest triage block, and the STATS line;
    CLI `--hole-fill <f>`. No double-close by construction: filled loops
    vanish from the input boundary before the solve, and preserved loops reach
    the extract cap path as border-classified rims (never capped). gtest
    `testHoleFill` pins the plan's plane fixture (tiny 4-rim filled by a
    4-tri fan, large 12-rim + 32-border preserved, manifold + consistent
    winding, idempotent re-run); CLI e2e on the same fixture: `holes 3 → 2`,
    euler −1 → 0, all-quad, inverted 0. **Fox finding:** its 4 input "holes"
    are *not* loops at all — each is an isolated single boundary edge
    (dead-end slit off the 13 non-manifold edges, both endpoints with exactly
    one incident boundary edge), so no input-side fill can close them;
    `input_holes_kept=4` and the 6.1 *output* border cap remains the fox fix.
  - **DONE (6.4):** `per_component` landed in `remesh.cc`: vertex union-find
    splits the work mesh *after* triage + input hole fill + `L_quad`
    resolution, *before* decimate/pre-remesh; each face-bearing piece (the 3
    constraint layers copied along) gets a recursive `QuadRemesh` with
    `triage=false`, `input_hole_fill_max_frac=0`, and
    `target_edge_length=L_quad` (explicit mode — one shared global scale, no
    per-piece count-mode divergence), and reprojects onto its own piece copy.
    Failed pieces are **dropped** and counted
    (`components_{total,remeshed,failed}` in the run report / manifest,
    `comp_runs=a/b` in STATS); nullptr only when every piece fails. Sub-run
    reports merge field-wise (stage statuses max, counters/timings sum,
    `min_jacobian` min, feasibility flags AND). **Why it matters:** the
    global pipeline on a disconnected two-sphere input fails outright
    (`extract_no_lattice` — quantization can't span components); splitting
    salvages it. gtest `testPerComponent` pins two `makeUVSphere` copies
    (2/2 remeshed, all-quad + manifold + no-spiral + `component_count == 2`;
    euler/inverted not pinned — the +6X-translated copy fp-perturbs the
    eigen-solves enough to shift singularities and leave odd cone rims open);
    CLI e2e on a cruder hand-rolled two-sphere OBJ exercised the drop policy
    (`comp_runs=1/2`, survivor clean). **Fox finding:** the input is ONE
    component under both vertex- and face-adjacency — its "15 components"
    are an *extraction-output* artifact, so `per_component` is a verified
    no-op there (STATS byte-identical to global, 53.9 s vs 55.2 s).
- **Boundary preservation:** keep large open rims aligned (already pinned as
  boundaries in `feature_tag`); verify they survive reprojection.
  - **DONE (6.7):** `mesh::boundaryDeviation(ref, test)` landed in
    `mesh_validate.h` — per output-rim-vert min distance to the input rim
    polyline (brute force over radial-1 edges, ascending-vert-id mean for
    determinism); `RemeshReport` gains `boundary_dev_{mean,max}` (−1 when
    either side is closed), wired through the CLI manifest/STATS
    (`bnd_dev=`) and corpus `metrics.csv`. gtest `testBoundaryDeviation`
    pins exact-match (identical grids → max 0), a known perturbation
    (0.25 rim offset → mean 0.25/16), interior-vert no-op, and closed-mesh
    sentinels. **E2E finding** (gtest `testBoundarySurvival`, holed plane @
    target 0.07): extraction keeps whole lattice cells, so the raw rim sits
    up to ~1.3×target *inside* the input rim — that bound (max < 1.5×target,
    mean < target) is the honest contract. Reprojection adds **zero** rim
    drift: the reproject=off/on legs are bit-identical
    (mean 0.0447, max 0.0924 both) — the boundary pin holds exactly.
    Corpus re-baselined (byte-stable ×2, old-column diffs all traced to
    landed 6.2 work + the coarsened anime asset) and archived at
    `tests/remesher-results/baselines/tier6-gate/`. The metric immediately
    earned its keep on the cap-odd A/B: anime-girl `bnd_dev_max` 0.987 →
    0.0084 under `cap_odd_holes=1` — large values flag *spurious* open rims
    (odd cone rims mid-surface), since real borders extract within ~1 cell.
- **Boundary sliding in the pre-pass:** Tier 9c *pins* boundary verts outright in
  collapse + smooth, so a dense input rim stays dense and rim triangle quality
  can't improve. Upgrade to **constrain-to-polyline**: collapses along a boundary
  loop and tangential smoothing *along* it (1D BK on the rim) — the
  layout-embedding treatment, where boundary nodes slide along the boundary
  ([research/layout-embedding-optimization.md](../../research/layout-embedding-optimization.md)).
  - **DONE (6.5):** constrain-to-polyline landed in `preremesh.{h,cc}` +
    `dyntopo.h`, under the existing `pre_remesh_preserve_features` (no new
    params). `BoundaryPolyline` snapshots every exactly-1-face edge as a
    segment soup over a uniform hash grid (cell = 2× mean segment length,
    triage.cc's CellKey pattern) **once at `preRemesh` start, before the
    bootstrap**; `project()` is an expanding-shell nearest-segment query
    (failure → caller pins). `tangentialSmooth` gained a trailing
    `boundary` param (null = the 9c hard-pin, byte-identical): a rim vert
    with exactly 2 rim edges — detected *topologically* (disk-walk 1-face
    edge count), so the overlay-free bootstrap now protects rims it used to
    erode — no incident wire/non-manifold/2-face-crease edge, and a
    non-corner bend (`corner_dot` from `p.sharp_angle`, current geometry)
    gets a 1D Laplacian slide along its rim neighbors, clamped to 0.5× the
    min rim edge and projected back onto the snapshot (heals
    collapse-midpoint/split-chord drift); every other boundary-touching
    vert is pinned. Collapse side: `DynTopoParams.feature_corner_angle`
    (default 0 = off; deliberately unbound, like `max_stall_rounds`) adds a
    geometric corner gate to the collinear feature-curve collapse —
    refused when an endpoint's two same-type feature edges bend past the
    threshold, the corner the topological 2-same-type test can't see (a
    square rim's corners carry exactly 2 boundary edges); `preRemesh`
    threads `p.sharp_angle` into BK. gtest `testBoundarySliding`
    (triangulated 33×33 unit grid, target 0.12): **rim 128 → 37 verts,
    perimeter 4.0000 → 4.0000**, min corner-adjacent rim edge
    0.0312 → 0.0956 (pure sliding evidence — the gate refuses
    corner-endpoint collapses, so collapse alone can't grow those edges),
    corners 4/4 kept and **0/4 without the gate** (a no-gate BK A/B leg
    pins that it's load-bearing). Known limit: near-coincident loops (a
    slit's two sides) share grid cells, so a projection can land on the
    facing loop — error bounded by the slit gap.
- **Thin double-sided sheets:** the hardest case (cross-field/param degenerate on
  near-zero-thickness shells). For v1, **detect and document as known-poor**;
  optionally route to a fallback or flag in the report rather than silently
  emitting garbage.
  - **DONE (6.6):** detect-only `detectThinSheets(m, thickness, report)` in
    `triage.{h,cc}`, no repair, no new params. A sampled face is *thin-paired*
    when an opposing-normal triangle (unit-Newell dot < −0.5, no shared vert)
    passes within `thickness` of its centroid (`closestPointOnTri`) *stacked
    along its normal* (|d·n̂| ≥ 0.5|d|; near-coincident hits count) — the
    direction check rejects lateral V-groove opposition. Triangles smear into
    a uniform grid (cell = max(thickness, 2× mean edge), CellKey pattern) so
    insertion fan-out and query both stay O(1) cells even when triangles are
    large relative to the threshold; deterministic stride sample caps probes
    at 4096 with the sample size reported (`thin_sampled_faces` — no silent
    cap). Area-weighted `thin_area_frac` > 0.5 ⇒ `thin_sheet`. Wired in
    `QuadRemesh` after target-length resolution at **thickness = 0.5 ×
    L_quad** (sheets thinner than half a quad edge are unrepresentable at
    quad scale; threshold echoed in `thin_thickness`), global-only
    (per-component sub-runs have triage off). Manifest gains the five
    `thin_*` fields; CLI STATS prints `thin_frac=`/`thin_sheet=`. gtest:
    stacked 5×5 sheets gap 0.05 @ t=0.2 → 64/64 paired, frac 1.000,
    flagged; gap 1.0 → 0 paired; UV-sphere negative control → 480 sampled,
    0 paired. Known-poor note added to `documentation/quad-remeshing.md`.

### New params
| field | default | meaning |
|-------|---------|---------|
| `input_hole_fill_max_frac` | `0.0f` | **pre-solve**: triangulate input holes whose rim length < this fraction of total boundary; preserve larger (0 = today) |
| `per_component` | `false` | remesh disconnected components independently |

### Verification
- **gtest:** a plane with one tiny hole + one large hole — assert tiny capped,
  large preserved. Two-component mesh — assert independent remesh when enabled.
  Odd-rim cap — assert the patch is all-quad and watertight (3-5 pair
  termination, no triangle), and an even large rim caps without a high-valence
  pole.
- **Corpus:** holed-face and multi-accessory assets — hole-count and
  boundary-preservation-error metrics behave as intended.

### Review gate 6
Inspect: hole-policy test, the all-quad odd-rim cap (+ `cap_odd_holes` default
decision), component handling, corpus boundary metrics, and the thin-sheet
detection/report.

### Gate decision (6.7 + `cap_odd_holes` default, 2026-06-11)

**Gate 6 PASS; `cap_odd_holes` stays off by default.** The revisit condition
("once the odd cap is all-quad") is still unmet: an odd rim whose 3-5 pairing
finds no partner emits one real fan triangle, and that fallback fires in
practice — fox 90/227 capped rims, simple-closed 2/8. Flipping the default
would silently break the pipeline's headline all-quad guarantee (asserted by
gtests under default params and documented as the contract); watertight stays
the explicit opt-in (`cap_odd_holes=true` / CLI `--cap-odd 1`).

Cap-odd A/B evidence (same-session legs; `--cap-odd 0` byte-identical to no
flag, plumbing verified):

| asset | holes | all_quad / tris | irregular | inverted | bnd_dev_max |
|-------|------:|:---------------:|----------:|---------:|------------:|
| simple-closed | 8 → 0 | 1 → **0** / +2 | 55 → 210 | 2 → 0 | — |
| anime-girl | 6 → 4 (real borders kept) | 1 → 1 / 0 | — | 11 → 16 | 0.987 → 0.0084 |
| fox (15k, pre-remesh) | 227 → **0** (watertight) | 1 → **0** / +90 | 1427 → 2765 | 85 → 112 | 0.956 → −1 |

- Capping buys hole closure but costs structure everywhere it fires: fox
  regular_frac 0.869 → 0.809, max area_ratio 89 → 192; simple-closed
  regular_frac 0.9938 → 0.9775, max_edge_ratio 2.69 → 3.59. Param folds and
  wall-clock are untouched (extraction-side only).
- The fox directive ("still lots of holes even with cap odd holes on") is
  closed end-to-end: cap-odd 1 → 0 holes, 0 boundary edges on the working
  config (`--target-quads 15000 --pre-remesh 1`).

**Update (2026-06-12): default flipped ON by user direction.** After the
fan-fallback fix (#36, snake-rim chord splits — fox max fan 227 → 12) the cap
cost dropped enough that the user chose watertightness as the default contract:
`cap_odd_holes=true`, with `--cap-odd 0` the strict all-quad opt-out. The
headline guarantee is now *watertight + ngon-free + manifold with a few cap
triangles* (gtests assert `ngon_count==0`, bounded `tri_count`,
`boundary_edges==0`, `manifold` instead of `all_quad`). Corpus gate: quality
columns (quantize_feasible, param_folds, spiral_isolines, folds) byte-identical
to the pre-flip baseline (221F7DCD → 915AF5BD, ×2 byte-stable); simple-closed
holes 6 → 0 / euler 2, anime-girl holes 4 → 2 / bnd_dev_mean 0.346 → 0.006.
- `boundary_dev` separates the two hole populations cleanly: spurious
  mid-surface rims carry ~1.0 (anime 0.987, fox 0.956) while real borders sit
  within ~1 lattice cell (anime capped: 0.0084 ≈ 0.17×target) — use it to
  decide whether `--cap-odd 1` is closing noise (good) or real borders (bad).
- Reprojection is exonerated as a rim-drift source: the 6.7 reproject on/off
  gtest legs are bit-identical (mean 0.0447 / max 0.0924 @ target 0.07); the
  residual offset is whole-cell extraction quantization, bounded by
  ~1.5×target.

---

