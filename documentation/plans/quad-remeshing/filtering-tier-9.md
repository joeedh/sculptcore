# Quad-Remesh Filtering & Robustness: Tier 9

This file is one part of the tiered filtering and robustness plan. See [index.md](index.md) for the other parts.

## Tier 9 — Field-aligned input pre-remesh

**Goal:** clean the *input triangulation itself* before any of the real field
math — produce isotropic, feature-following triangle flow so the cross field (the
noisiest stage) starts from low-noise geometry. This is the **only** tier that
remeshes the input; every other tier keeps the triangulation fixed and filters a
*derived* quantity. It attacks the fold-fraction at its source: the
"stuck-in-quantize" cliff on dense organic assets (e.g.
`an-elegant-fox-character`) is ~30% folded faces driven by a noisy field driven
by noisy input — clean the input and the field, folds, and quantize cost all fall
together.

> **Execution order vs. ladder order.** In the *pipeline* this runs **early** — on
> `work` after Tier 1 triage, before Tier 2 curvature / `computeCrossField`. It is
> *numbered* last only to avoid renumbering the in-flight Tiers 0–8 and so it can
> lean on Tier 2's smoothed curvature for a better rough field and Tier 0's metrics
> to prove it. Implement after the tiers it depends on; place it early at runtime.

> **Decided 2026-06: the separate `--solve` decimation stage is removed — the
> pre-remesher is the only input-geometry stage.** `decimateForSolve`
> (`remesh.cc:224`) was already the BK quartet plus an isotropic relaxation tail,
> and the pre-pass is a strict superset (field-aligned smooth, feature pinning,
> adaptive sizing, fold-safe collapse), so deleting it loses nothing. This is the
> paper-endorsed shape — the layout-embedding evaluation isotropically
> retriangulates every input and never decimates; near-equilateral triangles are
> what every downstream cotan solve wants
> ([research/layout-embedding-optimization.md](../../research/layout-embedding-optimization.md)).
> Removal follow-ons: `solve_edge_length` and its CLI/UI/TS surface go away —
> `pre_remesh_target` becomes the one explicit deep-coarsening route, exempt from
> the auto-target **20% edge budget** (auto-resolved targets are clamped to
> `L ≤ mean_in/√0.8` so the pre-pass never coarsens away more than 20% of the
> input's edges, with the density floor capped at the same budget). The budget
> clamp's `solve_edge_length <= 0` exemption clause dies with the param, and the
> dense-input coarsen bootstrap (`remesh.cc:442`) *calls* `decimateForSolve`, so
> it must be replaced (budgeted auto paths provably never fire it —
> `0.5·L_pre ≤ 0.56·mean < mean`; explicit-target paths coarsen directly via the
> BK band).

### 9a. Field-aligned (anisotropic) tangential smooth — the one new primitive
The two existing smooths are isotropic (pull each vertex to its one-ring
centroid): dyntopo `do_smooth` (`dyntopo.h:398–410`) and the decimate relaxation
(`remesh.cc:160–218`). Both *wash out* feature flow. The new operator steers the
tangential move with the rough cross field:
- Lift the per-face field (`.remesh.f.theta` → the `(u,v)` cross directions) to a
  per-vertex tangent frame (average the incident faces' nearest representative,
  handling the 4-RoSy period ambiguity).
- Replace the isotropic Laplacian with a **field-steered** update: decompose the
  one-ring tangential delta into the `(u,v)` cross-frame and reshape so vertices
  relax toward straightened `u`/`v` isolines (directional / edge-aligned
  weighting, à la Jakob et al. instant-meshes). Keep the **tangent-plane
  projection + edge-scale clamp** (`remesh.cc:206–213`) — but the clamp alone is
  **not fold-safe**: a move up to the full shortest incident edge can invert an
  incident triangle (dyntopo's own `smoothTangent` clamps to **half** the
  shortest edge for exactly this reason). **Implemented:** `tangentialSmooth`
  now clamps to half the shortest incident edge unconditionally, plus an
  **opt-in** `fold_guard` param that cancels only *good→bad* fan transitions
  (a tri agreeing with the fan normal flipping against the fan-after, or an
  unfolded adjacent fan-tri pair creasing past 90°) — already-folded fans stay
  free to relax flat. Off by default because binary move-cancellation breaks
  the exact iso/field equivalence contracts the unit tests pin; the 9b driver
  opts in at both call sites.
- A scalar `pre_remesh_align ∈ [0,1]` blends isotropic↔field-aligned (`0`
  reproduces today's relaxation; `1` fully field-aligned) for A/B + tuning.
- **Where:** a new `remesh/preremesh.{h,cc}` (it needs both dyntopo and the field).

### 9b. The convergence driver
Outer loop on `work`, to `pre_remesh_iters` or until max vertex move < ε:
1. **Bootstrap** (`pre_remesh_bootstrap_iters`): a few *isotropic* sweeps first — a
   field-aligned smooth driven by a still-noisy field over-regularizes toward its
   own noise; denoise the geometry a little before trusting the field.
2. **Rough field** (cheap, throwaway): `computeCrossField` with a cheap params set
   (curvature constraints; no quantize). The field solve is the Eigen
   `SimplicialLDLT` — *not* the expensive stage — so recomputing every
   `pre_remesh_field_cadence` outer iters (field is stable once geometry settles)
   is affordable.
3. **Botsch-Kobbelt to a size field:** split long / collapse short / flip — reuse
   the shared BK-loop body (see the blockquote above), with the split/collapse band
   driven by a **per-vertex size field** (below) rather than one global length.
4. **Field-aligned smooth (9a).**

**Adaptive (non-uniform) sizing — and `grade` is *not* the mechanism.** dyntopo's
existing `grade` (`dyntopo.h:63–67`) relaxes the band *radially* by
`(1 + grade·dist/radius)` from the dab center — meaningless over a whole-mesh dab
(it would only coarsen away from the bbox center), so it does **not** give
curvature-adaptive triangles. Instead extend the BK candidate loop
(`dyntopo.h:613–628`) to read a **per-vertex size field**, setting the local target
to `L(v) = pre_remesh_target / sqrt(density(v))` — refine where the field turns
fastest (high curvature), coarsen flat regions. Feed it through **the full Tier 3
sizing chain each outer iter**: `generateAutoDensity → limitDensityGradation →
size-scale write` (gradation sits between generation and consumption — see 3b;
it is non-optional here), recomputed on `work` each rebuild (auto-density is
curvature-driven, so it regenerates on the new triangulation) — the *same* size
field that drives the final quad sizing, so pre-pass and output stay coherent. This
isn't cosmetic: a uniform pre-remesh too coarse where the cross field bends
*aliases* the field and can manufacture the very folds this tier exists to kill.
`pre_remesh_density = false` falls back to the single global `pre_remesh_target`
(A/B only; the default is **on**).

**BK band overlap (structural churn source — fixed).** With the classic
`4/3·L` / `4/5·L` band, a split's child edges (`l_max/2 = 0.667·L`) land *below*
the collapse threshold (`0.8·L`): splits directly feed collapse candidates. The
`max_stall_rounds` early-out bounds the damage but doesn't remove the cycle.
**Implemented** as the band-widening option: `bkRemeshToTarget` sets
`l_min = (2/3)·L` (= `l_max/2`; the strict `< l_min` compare keeps exact split
children out of the collapse band), and `runDyntopoRemesh` itself clamps every
caller's effective `l_min` to `l_max/2`, so the sculpt path can't be handed an
overlapping band either (all current callers already pass ratios ≤ 0.5 — the
clamp is a no-op for them).
Measured on the fox at target 0.1: per-iter rounds 77/45/22/31/21 vs the
baseline pinned at the 100-round cap every iter; op counts decay 12k→~400 vs a
steady ~2400/iter churn; vert count settles instead of oscillating. (At target
0.05 iters 0–1 still hit the cap — residual churn, not the band cycle.)

### 9c. Feature pinning
`decimateForSolve` sets `preserve_features=false` and the tri copy carries no
boundary overlays — fine for blind coarsening, **wrong** for feature-following
flow (vertices slide off creases, collapses cross features). The pre-pass must
pin boundary + dihedral-sharp edges in **both** collapse and smooth.
`gatherConstraints` already reads those tags for the field; reuse the same
classification (compute sharp on `work`, or consume Tier 1b's copied constraint
layers / Tier 7's feature tags if present). v1: boundary loops + a dihedral-sharp
threshold computed on `work`.

### 9d. Pipeline integration
New pre-pass on `work` in `remesh.cc`, after triage, before `computeCrossField`,
gated on `pre_remesh`. Two integration points to get right:
- **Reproject must fire.** Output fidelity relies on the final reproject onto the
  full-res original (`remesh.cc:359–362`), today gated on the `decimated` flag.
  Generalize the gate to "`work` geometry diverged from input" so a pre-remesh
  *without* `--solve` decimation still reprojects.
- **Reproject must be fold-safe.** `reprojectToSurface` (`extract/reproject.cc`)
  is a pure closest-point snap; on thin features it snaps vertices to the
  **opposite sheet**, manufacturing fold-backs. **Implemented** as a
  normal-compatible re-query (`ReprojectParams::sheet_min_dot`, default `-0.5` =
  reject only clearly-opposite sheets; `<= -1` disables): when the plain closest
  point's face normal opposes the vertex normal, re-query through the
  `closestPointWalk` sheet filter and accept the filtered hit only within 3× the
  plain distance. Two structural facts forced the shape: quad extraction does
  **not** inherit input winding (a one-time orientation vote over ≤256 sampled
  unfiltered hits calibrates the sign), and vertex normals *lie* in folded
  umbrellas (the filter engages only where 1-ring normal coherence > 0.7, else
  the plain snap keeps ironing extraction folds flat). Fox at target 0.05:
  post-reproject fold180 ends at 41 vs the input's 39 — ≈ zero net fold-back
  added (baseline 261). Intersects Tier 6's thin-sheet case.
- **Collapse must be fold-safe (found via the Tier 0d diagnostic, fixed at the
  source).** `edge_collapse.h`'s `prevent_inversion` only rejected a collapse
  that flipped a *single* star face; it let a collapse fold two faces across
  their shared post-collapse edge. The guard now also groups surviving star
  faces (plus their outside-star radial neighbors) by post-collapse edge key and
  rejects any collapse where a not-folded pair (`n_i·n_j ≥ 0`) becomes folded
  (`< 0`). Shared with sculpt dyntopo (same `prevent_inversion=true` path);
  dyntopo regression gates stay green.
- **`--solve` is removed, not composed with.** Deep coarsening *is* the pre-pass
  with an explicit `pre_remesh_target` (see the removal blockquote above); the
  `decimated` flag and its reproject gating die with the stage — the reproject
  gate reduces to "the pre-pass ran".

### New params (mirrors `PreRemeshParams`, `remesh/preremesh.h`)
The pipeline gate `pre_remesh=false` keeps the pipeline unchanged; the knobs
below take effect only when it's on (or in the debug app's pre-pass mode).

| field | default | meaning |
|-------|---------|---------|
| `pre_remesh` | `false` | run the field-aligned input pre-remesh on `work` before the field solve |
| `pre_remesh_iters` | `0` | outer convergence iterations; `0` = auto from the measured input (clamped to [3,6]) |
| `pre_remesh_target` | `0.0f` | **base** pre-pass edge length (scaled per-vertex by `1/sqrt(density)` when `pre_remesh_density`); `0` = auto (`target_edge_length` or the count-mode formula, clamped to the 20% edge budget). The one explicit deep-coarsening route once `solve_edge_length` is removed |
| `pre_remesh_density` | `true` | drive the split/collapse band from the per-vertex curvature size field (Tier 3 sizing chain, recomputed on `work`); `false` = uniform (A/B only) |
| `pre_remesh_gradation` | `0.5f` | per-edge-hop size growth cap on the pre-pass field (3b); `0` disables (A/B only) |
| `pre_remesh_gradation_iters` | `10` | gradation work cap (pops per vertex) |
| `pre_remesh_align` | `1.0f` | isotropic(`0`)↔field-aligned(`1`) smooth blend |
| `pre_remesh_field_cadence` | `2` | recompute the rough field every N outer iters |
| `pre_remesh_bootstrap_iters` | `-1` | isotropic denoise sweeps before field-aligned begins; `-1` = auto from input noise (1/2/4) |
| `pre_remesh_smooth_iters` | `5` | inner field-aligned smooth sweeps per outer iter |
| `pre_remesh_smooth_lambda` | `0.5f` | per-sweep relaxation factor |
| `pre_remesh_converge_eps` | `0.05f` | early-out: stop when max smooth move < eps·target (`0` = run all iters); `PreRemeshParams::converge_eps` mirrors this default |
| `pre_remesh_preserve_features` | `true` | 9c: pin boundary + dihedral-sharp creases |
| `pre_remesh_sharp_angle` | `0.785f` | 9c dihedral threshold (rad) |

(`density_min`/`density_max` reuse Tier 3's fields. Full per-param surface area
for each: the 9-step list at the top of this doc.)

Reproject fold-safety adds one knob on `ReprojectParams` (not a pre-pass param —
it guards every reproject): `sheet_min_dot`, default `-0.5` (reject only
clearly-opposite sheets; `<= -1` disables the filter entirely).

### 9e. Debug-app pre-pass mode + rough-field visualization
- **Run-just-the-pre-pass:** a `pre_remesh` command (the `remesh_app.cc` dispatch,
  alongside `set_param` / `run_remesh`) and a UI button that runs **only** 9b on
  the current asset and shows the resulting *triangle* mesh — inspect the cleaned
  flow without the full quad pipeline. Add an "isotropic vs field-aligned" toggle
  (drives `pre_remesh_align`) for side-by-side.
- **Rough-field overlay (mostly free):** the app's cross-field overlay already
  reads `.remesh.f.theta` (`emitCrossField`, `remesh_debug_app.cc:399`; gated by
  `app.showCrossField`, computed via `ensureCrossField`, `:340`). The pre-pass
  writes its rough field into the **same** `.remesh.f.theta` on `work`, so the
  existing overlay visualizes it directly — the work is (a) leaving the
  intermediate field in place after the pre-pass mode runs, and (b) optionally
  re-emitting the overlay **per outer iteration** to animate convergence (a
  `pre_remesh_show_field` toggle + a step/▶ control). The curvature and streamline
  overlays come along for free since they read the same TEMP layers.
- New `RemeshApp` flags + UI widgets (with hover tooltips, per the app
  convention) for the pre-pass knobs and the show-rough-field toggle. The
  pre-pass UI block (`remesh_ui.cc`) exposes density min/max but **no gradation
  widget yet** — add `pre_remesh_gradation` (+ iters).

### 9f. (Optional, A/B last) Area-weighted tangential smooth
Weight the one-ring centroid by incident-triangle areas so the relaxation pushes
toward uniform-*area* triangles, not just uniform edge lengths. Build only if
the min-angle / edge-variance metrics stall after 9a–9e; A/B against the
standard smooth on the corpus.

### 9g. Source-anchor correspondence transport (pairs with the `--solve` removal)
Reproject is a *global* closest-point snap, patched by the `sheet_min_dot`
normal-compatibility heuristic (9d) because closest-point can land on the
opposite sheet of a thin part. The layout-embedding paper restores fidelity by
**transport** instead: nodes live intrinsically as `(face, barycentric)` on the
input and cross resolutions by transporting the map and re-tracing (§7.3 —
"optimization on coarse meshes can be prolongated to high-resolution inputs").
Adopt that: the pre-pass maintains a per-vertex **source anchor** (input face id
+ barycentric), updated through split (interpolate the edge's two anchors),
collapse (survivor keeps its anchor), and tangential smooth (local re-walk via
`closestPointWalk` from the previous anchor). Reproject then starts as a **local
walk from a valid anchor** — structurally unable to sheet-jump — and
`sheet_min_dot` demotes to a safety net. With the decimation stage gone the
pre-remesher is the sole owner of input correspondence, and this pre-builds the
intrinsic representation the layout milestone needs from day one
([research/layout-embedding-optimization.md](../../research/layout-embedding-optimization.md)).

### Verification
- **Primary test config = non-uniform on.** Run the quality gates with
  `pre_remesh_density=true` (the realistic intended use); the uniform path is a
  secondary A/B point, and the no-op guarantee covers the default-off case.
- **gtest** `tests/test_remesh_preremesh.cc`: (1) a noised but smooth organic patch
  (bumpy plane / low-res sphere), density on — assert the pre-pass **raises**
  triangle quality (min-angle proxy up, edge-length variance *within a size class*
  down) and, on a feature box, that pinned sharp edges survive (vertices don't
  migrate off the crease). (2) **No-op guarantee:** `pre_remesh=false` ⇒ `work`
  byte-identical through the stage. (3) Field-noise drop: assert `crossFieldCurl`
  (already in `singularity_adjust.cc:55`) on the post-pre-pass field is **lower**
  than on the raw input's field. (4) **Adaptive grading:** with
  `pre_remesh_density=true` on a curvature-varying fixture (sphere-with-a-bump /
  plane-with-a-crease), assert local edge length is **shorter in the high-curvature
  region than on the flat region** (the size field actually grades the
  triangulation), while flat regions stay near `pre_remesh_target`. (5) **Fold
  safety:** fold90/fold180 counts (Tier 0d) after pre-pass + reproject must not
  exceed the input's.
- **Fox A/B (the motivating case):** `an-elegant-fox-character` with `pre_remesh`
  on (`pre_remesh_density=true`) vs off — Tier 0 metrics must show
  `parametrization_folds` and quantize wall time both fall sharply (the cliff was
  ~30% folds, N≈62,682; target: folds well under the seam-relax gate so quantize
  stops thrashing **without** `--solve`). Record the **uniform-density** run too,
  to show adaptive sizing helps beyond plain field-alignment.
- **Debug-app visual:** pre-pass mode on an organic asset, rough-field overlay at
  iter `0` vs final — flow visibly straightens along features.

### Review gate 9
Inspect: the quality/curl/adaptive-grading gtest, the no-op guarantee, the fox
folds+time A/B **uniform vs adaptive density** (does the pre-pass remove the
quantize cliff at full resolution, and does adaptive sizing beat uniform?), and
pre-pass mode screenshots (isotropic vs field-aligned, rough-field overlay).
Include an intermediate `pre_remesh_align ≈ 0.5` corpus point: the
layout-embedding paper keeps field alignment a small bias over the distortion
driver (`ω_align ≈ 0.1`), and full alignment against a noisy rough field can
regularize toward the field's own noise — verify `1.0` actually beats `0.5`
before keeping it as the default. Decide whether
`pre_remesh` should join the "Messy Generated Character" / "Scan" presets (Tier
8b) and whether the Tier-8 retry loop enables it automatically.

### Gate decision (Tier 9, 2026-06-12)

**Gate 9 PASS; `pre_remesh` stays default-off, `pre_remesh_align` stays
`1.0`, 9g lands opt-in (`pre_remesh_anchors = false`), 9f skipped.** With
defaults unchanged the corpus stayed byte-identical to the tier-8 baseline
(no re-baseline); full ctest 68/71 (the 3 pre-existing failures only), WASM
canary clean.

**Fox A/B (uniform vs adaptive vs none; `--target-quads 15000`, seed 1):**

| leg | quads | folds | holes | t(s) |
|-----|------:|------:|------:|-----:|
| no pre-pass | 10217 | 1420 | **108** | **64** |
| adaptive, align 1.0 | 10333 | 1393 | 191 | 109 |
| adaptive, align 0.5 | 10697 | **1296** | 188 | 108 |
| uniform | 9841 | 1725 | 270 | 400 |

- **Adaptive ≫ uniform** on every axis (folds, holes, wall time) — uniform
  over-refines flat regions and starves curved ones; it is not a useful
  configuration on this asset class.
- **The quantize cliff is gone without the pre-pass.** The original
  motivation (~30% folded faces, quantize thrash at N≈62k) no longer
  reproduces: the base leg is the fastest and has the fewest holes, with
  folds statistically equal to the adaptive leg (1420 vs 1393). The
  tiers 2–8 field/quantize work removed the cliff at its source, so
  `pre_remesh` stays default-off — it remains the preset ingredient and
  retry-ladder rung it became in Tier 8.
- **`pre_remesh_align` stays `1.0`.** Fox mildly favors 0.5 (folds
  1393 → 1296); anime-girl regularity favors 1.0 — mixed evidence, so the
  default keeps the value the unit tests and presets pin, with 0.5
  documented as a per-asset knob.

**9g (source-anchor transport) — built, gated, lands default-off.** The
machinery is complete and tested: `mesh::walkClosestPoint`
(`source/mesh/utils/surface_walk.h`, spatial-free greedy descent; matches
the global BVH query 64/64 on a convex fixture), pre-pass anchor
maintenance (`.remesh.v.src_face` — BVH init, BK inheritance via int
interp, local re-tighten per smooth; 0 dead / 0 drift end-to-end on a
noised sphere), and an anchored reproject path with the filtered global
query as fallback. On real assets it does not beat the 9d sheet filter:
fox anchors-on/off legs have identical topology metrics (10333 quads /
1393 folds / 191 holes), positions agree on 96.6% of verts (16 verts move
more than half an edge), and at the disagreement sites anchors *raise*
inverted faces (142 → 152 fox; 18 → 21, area_ratio 7.3 → 9.9 on the
anime-girl corpus row) with no wall-clock win (pre-pass anchor maintenance
costs more than the local-walk reproject saves). Verdict: the filtered
global snap is already sheet-correct almost everywhere; `pre_remesh_anchors`
stays an opt-in for visual A/B and as the intrinsic-correspondence
groundwork the layout-embedding milestone needs.

**9f (area-weighted tangential smooth) — skipped per its own gate.** It was
conditioned on the min-angle / edge-variance metrics stalling after 9a–9e;
they did not stall, so it was never built (idea archived for a future
uniform-tessellation pass).

### Gate 9 re-run on the fixed pipeline (2026-12-08)

The gate was re-run after the Tier-5 pair-separation work, the cone lattice and
the closure-elimination experiment, to check whether the 2026-06-12 verdict
still holds. `pre_remesh` and `cone_lattice` stay default-off, and
`quant_eliminate` is left off because its Phase 4 gate failed.

**Setup.** Each arm pairs `pre_remesh` off and on by seed over 28 runs: the
sweep set at seed 1 (fandisk, rockerarm and simple-closed, 5 targets each), the
messy-character preset on fox at seeds 1–3, and the gate set (fox and
anime-girl at 15,000 target quads) at seeds 1–5. Each pairing runs once with
the cone lattice off (cl0) and once with it on (cl1). The gate corpus already
sets `pre_remesh` on fox and anime-girl, so the Phase 4 baseline was the
pre-remesh-on arm. The "off" cells override it per asset. All 112 cells were
timed serially in one session. A reused fox cell was first checked to be
byte-identical to its Phase 4 output, and all cells were then re-timed because
that check ran 27% slower than it did in Phase 4.

| metric (28 runs) | cl0, pre off | cl0, pre on | cl1, pre off | cl1, pre on |
|---|---:|---:|---:|---:|
| feasible | 28 | 27 | 27 | 26 |
| folds | 1,734 | 2,025 | 3,234 | 3,149 |
| holes capped | 3,116 | 3,964 | 1,092 | 844 |
| holes open | 36 | 46 | 53 | 42 |
| inverted + degenerate | 39 | 50 | 61 | 44 |
| components | 48 | 63 | 66 | 59 |
| field deviation (sum of per-asset means, °) | 120.5 | 131.7 | 138.5 | 146.3 |
| poles | 6,835 | 8,939 | 6,835 | 9,012 |
| quads | 419,840 | 429,840 | 349,210 | 350,010 |
| quantize (s) | 1,579 | 1,744 | 505 | 561 |
| pre-remesh (s) | 0 | 76 | 0 | 74 |
| pipeline (s) | 1,672 | 1,923 | 588 | 724 |

The infeasible runs are fox gate s5 in both pre-on arms, rockerarm q30000 in
cl1 with pre-remesh off, and rockerarm q5000 in cl1 with pre-remesh on.

- With the cone lattice off, pre-remesh is worse on every topology count.
  Folds rise 17%, capped holes 27%, open holes 36 → 46 and components
  48 → 63, and the pipeline takes 15% longer.
- With the cone lattice on, pre-remesh helps the topology counts: capped
  holes −23%, open holes 53 → 42, inverted + degenerate 61 → 44 and components
  66 → 59, with folds flat. It costs 23% more pipeline time and one
  more infeasible run, and field deviation is worse.
- Field deviation is worse with pre-remesh in both arms, although it is
  measured on a different field mesh in each, so the comparison is approximate.
- Pre-remesh adds cones, most of all on CAD models. Fandisk goes from 352 to
  1,180 poles and rockerarm from 338 to 994, which is why quantize time more
  than doubles on both.
- Per asset the picture is mixed. Fox gate folds drop (345 → 290 in cl0,
  950 → 650 in cl1) while anime-girl folds rise (1,185 → 1,548 and
  1,930 → 2,188).

**Retry-ladder interaction on the messy-character preset.** With the cone
lattice off, pre-remesh raises the edge ratio of the preset's first attempt on
fox from 2.9 to about 6.0. That sends the retry ladder through all three rungs,
and seeds 1 and 3 adopt the `coarser_target` rung (10,500 target quads), so
they ship about 10,400 quads against 16,936 with pre-remesh off. With the cone
lattice on, the first attempt wins at every seed and the drop does not occur.

**Sub-cell cone clusters on fox.** The working hypothesis was that pre-remesh
would coarsen the field mesh until it could no longer host clusters of cones
closer than one quad cell. The census (fox, 15,000 target quads; "net 0"
counts clusters whose valence indices cancel) shows that it makes the field
mesh finer instead. Faces go from 31,321 to about 39,400 and the mean edge
from 0.0189 to 0.0150. With pre-remesh off, the output does not depend on the
seed, so s1 and s5 are identical.

| run | cones | clusters < 1 cell | cones in them | net 0 (cones) | 2-hop clusters | cones in them | net 0 (cones) |
|---|---:|---:|---:|---:|---:|---:|---:|
| pre off, s1 = s5 | 475 | 53 | 150 | 10 (35) | 99 | 312 | 46 (126) |
| pre on, s1 | 624 | 45 | 139 | 11 (39) | 112 | 321 | 61 (157) |
| pre on, s5 | 609 | 35 | 114 | 7 (24) | 124 | 332 | 64 (157) |

Pre-remesh removes some sub-cell clusters (53 → 35–45) but adds 134–149 cones
and more 2-hop clusters. That is a net loss for the quantizer. The cone
lattice does not change the census, because it acts after the field is fixed.
It moves holes from capped to folds instead: 213 → 45 capped and 69 → 190
folds with pre-remesh off.

**Anime-girl's 312 quads on the shipped corpus entry.** The entry asks for a
0.05 target edge length on an asset of surface area 1.02, which implies about
408 quads. So the target is read correctly and the count is low by design.
Pre-remesh at a 0.05 target coarsens the input from 142,723 to 4,527 faces and
removes a further 28% of the quads (seed 1):

| arm | quads | components | folds | capped / open holes | pipeline |
|---|---:|---:|---:|---:|---:|
| cl0, pre off | 432 | 7 | 1,568 | 17 / 5 | 323 s |
| cl0, pre on | 312 | 3 | 100 | 19 / 3 | 9.2 s |
| cl1, pre off | 354 | 9 | 3,438 | 15 / 5 | 75 s |
| cl1, pre on | 224 | 4 | 163 | 6 / 5 | 8.5 s |

On this entry pre-remesh is what makes the asset tractable: it cuts the
pipeline 35× and folds by an order of magnitude. At 15,000 target quads in the
gate set it gives no speed-up (1,515 s off and 1,539 s on over five seeds),
because the automatic pre-remesh target (0.0045) only takes the input from
142,723 to 130,964 faces.

**Recommendation.** No default changes. `pre_remesh` stays default-off and
the 2026-06-12 verdict stands. Pre-remesh pays for itself only when its target
coarsens a dense input well below the quad target's resolution, as on the
shipped anime-girl entry. Two follow-ups are worth the user's decision:

- The messy-character preset's `pre_remesh` raises the first attempt's edge
  ratio on fox enough to trip the retry ladder into `coarser_target` under the
  cone-lattice-off default. Either the preset or the edge-ratio trigger needs
  adjusting if a 37–39% quad shortfall on this preset is not acceptable.
- If the cone lattice becomes the default, re-run this A/B, because pre-remesh
  then helps holes, inverted faces and components at a 23% time cost.

**Later on 2026-12-08: the anime-girl entry changed, and the platforms
diverge.** Commit 1834082 replaced the shipped entry's 0.05 targets with
`{"target-quads": 15000, "pre-remesh": 1}`, the gate-set configuration. The
312-quad figures above describe the old entry. Under the new entry, seed 1 is
feasible on Linux (18,115 quads, 331 folds) and infeasible on a Windows clang
build (17,511 quads, 345 folds). Both builds use the same remesh source and the
same 59 parameters. Comparing stage counts locates the first difference:

| stage | Linux | Windows |
|---|---:|---:|
| input, triage, pre-remesh input | identical | identical |
| pre-remesh auto target, iterations | 0.00451236451, 3 | 0.00451236451, 3 |
| pre-remesh verts / faces out | 64,492 / 130,964 | 64,488 / 130,956 |
| pre-remesh mean edge out | 0.00423985953 | 0.00424009282 |
| pre-remesh fold90 out | 767 | 773 |
| field clutter verts | 1,135 | 1,096 |
| singularities before cancellation | 1,511 | 1,475 |

The runs part inside pre-remesh's three iterations (its split, collapse, flip
and smooth loop or the field re-solve between them), upstream of the field
solve and the quantizer. Floating-point differences between the platforms are
the likely cause. The divergence was not traced further. Seeds 2–5 are feasible
on both platforms, so a single-seed feasibility result on this entry is not a
reliable baseline.

---

