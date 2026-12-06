# Quad-Remesh Filtering & Robustness: Tiers 0 to 4

This file is one part of the tiered filtering and robustness plan. See [index.md](index.md) for the other parts.

## Tier 0 — Quality metrics, corpus, and stats plumbing

**Goal:** an honest, repeatable quality readout so every later tier's review gate
has real numbers, and a fixed corpus of ugly character/scan assets to track over
time. Pure measurement — no algorithm change, lowest risk, highest unblock.

### 0a. A run-report API (do this first — Tier 8 depends on it)
`QuadRemesh` returns only `Mesh*` (`remesh.cc:172`) and the CLI validates only
*after* success (`remesh_cli.cc:306`), so there is nowhere to put failed-attempt
metrics, cross-field stats, fold counts, or a failure reason. Add a
**`RemeshRunReport` out-param** (or a `QuadRemeshEx` entry) carrying: per-stage
status, `CrossFieldStats` (`num_singularities`/`index_sum` — computed but never
surfaced), pre-extraction parametrization fold count, the validation block, the
duration, and a **failure-reason** string. The CLI/manifest and Tier 8's retry
loop both read this. Without it the retry policy flies blind.

> **Cross-boundary surface — decide explicitly.** The C entry `Mesh_quadRemesh`
> returns only `Mesh*` (`remesh.h:39`); the report is C++-only via the out-param.
> If Tier 8's retry lives **entirely inside C++** (recommended — it re-solves in
> the same process), the internal out-param is enough. If the **host/UI** needs
> the winning attempt's metrics / failure reason, add a separate report
> query/export across the C API (e.g. a `Mesh_quadRemeshEx` returning a bound
> report struct) — do **not** smuggle it through `Mesh*`. Default plan: keep retry
> in C++, expose only a compact summary to the host.

### 0b. Plumb stats + extend the quality report
STATS/manifest currently emit only `irregular_interior_verts` (`remesh_cli.cc:339`,
`:187`). `mesh_validate.h`'s `RemeshReport` **already computes** more than is
emitted — notably `valence_hist[17]` (`mesh_validate.h:47`, filled at `:371`) and
the full manifold/euler/winding/degenerate/inverted/all-quad/isoline set. So much
of this is **surface what exists**, not build from scratch:
- **% regular interior verts needs an interior count, not just `valence_hist`.**
  `valence_hist[17]` is filled for **every** vertex including boundary ones
  (`mesh_validate.h:344`), while `irregular_interior_verts` counts only non-boundary
  `valence != 4` (`:371`). So `%regular = 1 − irregular/total` is **wrong on open
  character meshes**. Add `interior_vert_count` (and/or an `interior_valence_hist`)
  and derive `%regular = 1 − irregular_interior_verts / interior_vert_count`;
- **surface** the existing structural/isoline fields to STATS;
- **add**: **max adjacent-quad area ratio** + **max edge-length ratio**;
- **add**: skinny-quad / **min-interior-angle** proxy (worst + histogram);
- **add**: **min scaled Jacobian per quad** (worst + mean) and **max inner angle**
  — the headline metrics of the layout-embedding literature
  ([research/layout-embedding-optimization.md](../../research/layout-embedding-optimization.md)),
  so corpus numbers are comparable to published results;
- **add**: **component count** + **hole count** (input vs output) — **define these
  precisely**: *component count* = connected components over the face-adjacency
  graph; *hole count* = number of **boundary loops** (NOT genus-derived handles,
  NOT output residual cap loops — those are separate). Document the definition next
  to the metric so cross-run comparisons are meaningful;
- **add**: per-component singularity count;
- **add**: pre-extraction **parametrization fold count** (distinct from output
  `inverted_faces`);
- **add**: interior-edge **geometric fold counts** — fold90 (adjacent unit face
  normals dot < 0, pathological crease) and fold180 (dot < −0.95, true
  fold-back) — plus degenerate-face count, sampled on the input, the Tier 9
  pre-pass output, and the final output;
- runtime + failure reason come from 0a's report.

### 0c. Corpus + tracker
Assemble a small fixed set (~6–10) of deliberately ugly assets (Meshy character,
raw scan, thin-sheet clothing, holed face, multi-component accessory). Add a
debug-app/CLI batch verb that runs all of them and writes a metrics table
(CSV/JSON) so tiers can be compared run-over-run. Keep assets out of git if large;
reference by path.

### 0d. Early slice (pulled forward by Tier 9's early execution)
Tier 9 executes before the rest of the ladder, so the minimum measurement it
needs is promoted ahead of the corpus: (1) the **geometric fold metrics** above
as permanent debug-app/CLI stats, and (2) the dyntopo **convergence trace**
(`dyntopo_trace.h`: per-round op counts, thin-triangle quality, split/collapse
candidate counts, worst band overshoot/undershoot, and the oscillation/churn
report) surfaced the same way. Both are already prototyped as test scaffolding
in `tests/test_remesh_preremesh.cc`; promote them when 9d lands. The
corpus/tracker (0c) can land later without blocking gate 9.

### Verification
A batch run over the corpus emits the metrics table; spot-check a couple of
values by hand against a known asset.

### Review gate 0
Inspect the metrics table on the corpus as the **baseline**. Confirm the new
numbers are sane and reproducible (fixed seed → identical table). Everything
after is measured against this.

---

## Tier 1 — Input triage / repair (scoped)

**Goal:** make the working copy sane before any field math. `buildTriCopy`
(`remesh.cc:35`) currently copies only the outer boundary and assumes clean,
hole-free, manifold input — messy characters violate all of that.

**Scope tightly** (full mesh repair is a research field; do the high-value,
low-risk subset):
- **Weld** near-coincident / duplicate vertices. **Not** `edge_collapse.h` — that
  only collapses *connected* edges, but messy meshes have verts that are
  spatially coincident yet **unconnected** (split seams, stacked shells). Use a
  **spatial hash → union-find** over a tolerance from bbox scale, then **rebuild**
  topology on the remapped verts with explicit rules for **duplicate faces**
  (drop) and **faces that degenerate after remap** (drop). This is its own small
  routine, not a reuse of the collapse op.
- **Drop degenerate / zero-area faces** and zero-length edges.
- **Drop tiny disconnected components** below a vertex/area threshold (and count
  them — feeds Tier 6's per-component decisions).
- **Detect + report** non-manifold edges/verts via `mesh_validate.h`; do **not**
  attempt full non-manifold repair in v1 — record the reason in the report/manifest
  and either continue on the largest manifold patch or fail cleanly with a message.
- **Defer**: self-intersection / coincident-shell detection (expensive,
  research-grade). Note it as out-of-scope in the manifest, don't fake it.

### 1b. Copy/remap input constraint attrs onto the working mesh (unblocks Tier 3)
`buildTriCopy` (`remesh.cc:35`) copies **only positions + topology**, so **no
host-painted constraint reaches the solver** and Tier 3's "host supplied a density
map" branch is undecidable. Add a pass copying the **input** constraint layers by vertex map.

> **Face-domain `stroke_dir` needs the attr-preserving triangulation path.**
> `buildTriCopy` triangulates with `triangulateMesh` (`triangulate.h:121`), which
> rebuilds n-gons via Euler ops and **drops face attrs**. The attr-preserving
> helper is `triangulateFaceFanCb` (`triangulate.h:21`, snapshots/restores face +
> corner attrs). So `stroke_dir` copied **before** `triangulateMesh` is lost on
> the split faces, and copied **after** has no source-face mapping. Fix: switch
> `buildTriCopy` to the **`triangulateFaceFanCb`** path (per-face, preserves
> `stroke_dir` onto each fan triangle) — or record a source-face→split-face map
> and transfer afterward. Vertex/edge layers (`density`, `pole_pinned`) are
> unaffected (verts are preserved by the vmap); only the **face** layer needs this.

> **Copy the input layers, NOT the computed ones.** The `remesh.cc:24` TODO says
> "`pole_index`", but `.remesh.v.pole_index` is **computed output** (written by
> the field solve at `cross_field.cc:242`, consumed by `singularity_adjust` /
> `cut_graph` / `quad_extract`). Copying an input `pole_index` would **collide
> with / be overwritten by** the computed field. The actual **user-pin input**
> layer is `.remesh.v.pole_pinned` (bool, `singularity_adjust.cc:200`). So 1b
> copies **`.remesh.v.density` + `.remesh.v.pole_pinned` + `.remesh.f.stroke_dir`**
> only.
>
> **`pole_pinned` v1 semantics = "protect a computed pole," not "author one."**
> `singularity_adjust.cc:230` freezes the *prior* (solver-computed) index at a
> pinned vertex — so a user can only **keep whatever singularity the field put
> there**, not request a specific +1/−1. State this limitation explicitly. If
> authored pole *targets* are wanted later, add a dedicated input layer
> `.remesh.v.pole_target_index` (short) — separate from both the bool
> `pole_pinned` and the computed `pole_index`. Out of scope for v1.

Until this lands, **auto-density (Tier 3) is the only supported density path** —
state that explicitly rather than implying painted maps work.

**Where:** a new helper (e.g. `remesh/triage.{h,cc}`) + the attr-copy folded into
`buildTriCopy`, invoked right after the copy, before the pre-remesh/curvature.
`mesh_validate.h` for detection.

### New params
| field | default | meaning |
|-------|---------|---------|
| `triage` | `false` | run input cleanup (weld/degenerate/tiny-component drop). Default **off** until review gate 1 validates it; flip on after |
| `triage_weld_rel` | `1e-5f` | weld tolerance as a fraction of bbox diagonal |
| `triage_min_component_frac` | `0.0f` | drop components below this fraction of total verts (0 = keep all) |

(`triage` defaults **off** — destructive cleanup stays opt-in until gate 1
validates it on the corpus. The attr-copy of 1b is unconditional — it only *adds*
layers, never destroys.)

### Verification
- **gtest** `tests/test_remesh_triage.cc`: build meshes with injected duplicate
  verts, a zero-area face, a 3-vert dust component; assert each is removed and a
  clean cube is untouched. Assert the post-triage mesh passes `mesh_validate`'s
  degenerate/duplicate checks.
- **Corpus:** Tier 0 metrics before/after triage — component count should drop to
  the intended bodies; degenerate/non-manifold counts should fall.

### Review gate 1
Inspect: triage gtest, corpus component/degenerate deltas, and confirm a clean
asset is byte-identical through triage (no-op on good input). Decide the default
for `triage` (on vs off).

---

## Tier 2 — Curvature tensor-field smoothing + integration radius

**Goal:** a denoised principal-curvature field feeding `gatherConstraints`,
without altering geometry. **Where:** `field/curvature.cc`; today the per-vertex
shape operator `T` (`curvature.cc:94`) is eigendecomposed immediately
(`curvature.cc:137`) from the 1-ring only.

### 2a. Tensor diffusion (do first)
- Accumulate `T[v]` as now but **store the full tensor field** (6 unique
  components or `Eigen::Matrix3d` per vertex, sized by `m.v.capacity()`) instead
  of eigendecomposing in the same loop.
- Run `iters` Jacobi sweeps: `T[v] ← (1−λ)·T[v] + λ·(Σ_n w_vn·T[n]) / (Σ_n w_vn)`,
  neighbors `n` over the one-ring disk walk.
  - **Tensors are symmetric but NOT PSD** — `T` accumulates `beta·(ê⊗ê)` with
    `beta` a *signed* dihedral (`curvature.cc:112`), indefinite on saddles. Fine:
    averaging is linear and preserves symmetry; the downstream solver is
    `SelfAdjointEigenSolver` (needs symmetry, not definiteness). Do **not** assume
    PSD anywhere.
  - **Specify `w_vn`** (not "varea-style"; `varea` is per-vertex *mass*, not an
    edge weight): start with **uniform** `w_vn = 1`; if it over-smooths near
    irregular valences, switch to a mass weight `w_vn = varea[n]`. Pick one,
    document it. Avoid cotangent weights (can go negative, re-inject noise).
- *Then* eigendecompose the smoothed `T[v]`, keeping the tangent-plane projection,
  the kmin/kmax direction **swap** (`curvature.cc:177`), and re-orthogonalization
  (`curvature.cc:197`) verbatim.

### 2b. Integration radius (optional; build only if 2a is insufficient)
Generalize the 1-ring accumulation to an `radius`-ring / geodesic ball
(`radius × mean_edge_len`): BFS the k-ring, accumulate the edge-based tensors over
the wider neighborhood before 2a's diffusion. `radius = 1` reproduces today.
Measure 2a on real scans first.

### New params
| field | default | meaning |
|-------|---------|---------|
| `curvature_smooth_iters` | `0` | Jacobi sweeps over the tensor field (0 = today) |
| `curvature_smooth_lambda` | `0.5f` | per-sweep blend `0..1` |
| `curvature_radius` | `1` | integration neighborhood in rings (2b only) |

Thread into `CrossFieldParams`; `computeCurvature(Mesh&, …)` gains a params
struct/args.

> **Overlay cache invalidation (required).** `prepareOverlays`
> (`remesh_debug_app.cc:658`) recomputes curvature only when the temp layer is
> first created (`kmin_dir.ensure()` true). Store a **params signature** (hash of
> the smoothing knobs) on `RemeshApp`; recompute when it changes OR the layer was
> just created — so the overlay shows the *smoothed* field after a knob change.

### Verification
- **gtest** `tests/test_remesh_curvature_filter.cc`: noised cylinder — assert mean
  `kmax_dir` angular error vs the analytic circumferential direction **drops**
  with smoothing, and the clean cylinder is barely changed (no over-smoothing).
  Sphere: smoothing preserves umbilic isotropy (`|kmin−kmax|` small).
- **Debug-app visual:** organic asset, curvature overlay at iters `0` vs `4`
  (de-noise visible), then `run_remesh` both ways and compare via Tier 0 metrics
  (singularity count, % regular valence, skinny-quad score).

### Review gate 2
Inspect: overlay screenshots, regression numbers, corpus before/after. Decide if
2b (radius) is needed.

### Results — iters sweep on the pair/fold bench set (lambda 0.5)

Sequential same-session sweep over `curvature_smooth_iters` ∈ {0,2,4,8} on the
three fold benches (`tests/scripts/remesh_pairs_{sphere,dabsphere}.txt` +
AnimeGirl2 via `remesh_cli --triage 1 --target-quads 30000`). Diagnostics from
`[remesh_quantize:pairs]` / manifest `run.quantize`.

**Scan-like input (anime girl, 148,953 classes) — monotone win on the pair axis:**

| iters | singularities | spurious pairs | folds near pairs | final param folds | extract irr / regular | holes | quantize total |
|---|---|---|---|---|---|---|---|
| 0 | 1480 | 1151 | 27% | 1226 | 809 / 0.9677 | 276 | 642 s |
| 2 | 1270 | 1049 | 19% | 1152 | 664 / 0.9729 | 252 | 474 s |
| 4 | 1179 | 991 | 21% | 1103 | 626 / 0.9746 | 223 | 590 s |
| 8 | 1067 | 942 | 18% | 1060 | 570 / 0.9773 | 193 | 484 s |

No saturation by 8; quantize also gets *cheaper* (fewer singularities → fewer
rounding/tier-1b iterations). Raw `seamless_folds` is noisy run-to-run
(29.7k–34.7k, non-monotone) — judge by final param folds + extract metrics.

**Feature-driven input (dab-sphere, 108,300 faces) — harmful:** singularities
pinned at the topological minimum 8 / 0 spurious pairs at every setting, but
seamless folds 21,792 → ~48,500 (any iters ≥ 2), final param folds 49 → 260–755,
quantize total +35–80%. The dab curvature is *signal*; smoothing washes the
sizing/alignment cues into the flat regions.

**Analytic sphere (73,344 faces) — no-op:** 2 singularities / 0 pairs / ~75
seamless folds either way; its 27k+ param folds and `feasible=0` are pure
quantize-side (tier-1b grind ≈ 95% of its 12–15 min) and out of Tier-2 reach.

**Conclusion:** Tier 2 attacks the *spurious-pair* axis (noisy scan-like
curvature) and does nothing for — or actively harms — the *fold* axis on clean
or feature-driven inputs. Keep default `0`; enable (≈4–8) via the scan/messy
presets, not unconditionally.

---

## Tier 3 — Automatic curvature-density + gradation limiting

**Goal:** generate an adaptive size field automatically (small quads at
face/fingers/folds/silhouettes, large on torso/limbs) and bound its gradient so
size transitions don't shear quads. Subsumes the original "gradation only" tier —
auto-generation is what makes adaptive density useful without a painted map.

### 3a. Curvature-aware density generation
- **Use a dimensionless scale law**, not raw `k` — `density ∝ k` is unit-bearing
  and behaves differently across asset scales / target lengths. Drive it off a
  **dimensionless** product, e.g. `s = k · target_edge_length` (curvature
  relative to the quad size we're aiming for) — or `k · bbox_diag` for an
  asset-relative form. Map `s` through a clamp `[density_min, density_max]` so
  high-curvature → smaller quads, with a **minimum-feature-size floor** so scan
  noise / tiny folds don't drive density to the ceiling. `k` is the
  **Tier-2-smoothed** curvature (raw `k` would re-inject the noise we filtered).
- Write to `.remesh.v.density`. **`auto_density` must imply `use_density`** — the
  consumer is gated by `params.use_density` when `QuadRemesh` threads into
  `QuantizeParams` (`remesh.cc:212`), so `auto_density=true, use_density=false`
  would silently generate a field that is then ignored. Thread it as
  `qp.use_density = params.use_density || params.auto_density` (and document that
  auto-density implies density consumption). The "host painted a map" branch is
  only meaningful **after Tier 1b** lands the attr-copy; until then auto-density
  is the sole density source (state this in the docs).

### 3b. Gradation limiting (bounded per-edge growth ratio)
**Algorithm — hop/ratio-based, NOT geometric distance (implemented,
`field/density.cc`).** Convert density→goal length `h = L/sqrt(density)`, then
cap `h` to grow by at most `(1 + gradation)` across **any single edge**:
worklist min-propagation expanding outward from fine regions with geometrically
relaxed goals (`h[n] ← min(h[n], h[v]·(1+gradation))`) to a fixed point.
Distance-based (Alauzet `h[n] + beta·dist(v,n)`) is the wrong currency here —
the allowed step scales with the *current* edge's world length, so on a coarse
input one long edge legally spans a huge size step and a per-edge cliff
survives, exactly where the BK band then overlaps pathologically. Only ever
refines (raises density); `density_gradation_iters` caps total work (pops per
vertex), not convergence.

**Where (two call sites):**
- **Main pipeline** — prepass before `buildSeamlessSystem` (before
  `computeQuantization` in `remesh.cc`), writing limited values back so both
  consumers see the filtered field: the M4 seamless read
  (`seamless_internal.cc:166`, folds `1/sqrt(density)` into the FEM
  target-gradient — **this sets local size**) and the M5 quantize re-read
  (`quantize_ilp.cc:513`, secondary).
- **Tier 9 pre-pass** — before every BK dab (`preremesh.cc`), between
  `generateAutoDensity` and the size-scale write, so the split/collapse band
  never steps sharply across an edge. **Non-optional there** — defaults on
  (`PreRemeshParams::gradation = 0.5`); `0` disables for A/B only.

**Gate-3 decision (resolved):** the main pipeline's `density_gradation` now
defaults `0.5` (on, matching the pre-pass) — gradation is a correctness filter,
not a style knob. Inert unless a density field is in play (`auto_density` or
painted + `use_density`), so default runs are unaffected.

### New params
| field | default | meaning |
|-------|---------|---------|
| `auto_density` | `false` | generate `.remesh.v.density` from curvature |
| `density_min` / `density_max` | `0.25f` / `4.0f` | clamp on generated density (size range) |
| `density_gradation` | `0.5f` | max per-edge-hop goal-length growth ratio − 1; `0` = off. Typical `0.3–1.0` (the pre-pass has its own knob, same default) |
| `density_gradation_iters` | `10` | work cap (pops per vertex); termination is natural |

### Verification
- **gtest:** steep density step (1.0 vs 8.0 across a plane/cylinder) — assert
  worst adjacent-quad area/edge ratio (Tier 0 metric) **drops** with gradation on,
  quad count stays sane. Auto-density on a sphere-with-a-bump: assert smaller
  quads cluster on the bump.
- **Debug-app visual:** wireframe at gradation `0` vs `0.5` over a step; jump
  should smear over several rings.

### Review gate 3
Inspect: adjacent-quad ratios, auto-density quad-size map screenshot, corpus
metrics. Confirm coarse/fine regions preserved, only transitions widen.

---

## Tier 4 — Smoothness/alignment master knob

**Goal:** trade "globally smoothest, fewest singularities" against "tracks
curvature, inherits noise". **Where:** `cross_field.cc:101`, `wsmooth` hardcoded
to `1.0`. The alignment side is already exposed via `curvature_weight`
(`constraints.cc:219`).

### Changes
- Add `field_smoothness` → `CrossFieldParams`; use for `wsmooth`
  (`cross_field.cc:122`). Default `1.0f` reproduces current output.
- **`curvature_weight` is the other half of the knob and is not yet a
  `RemeshParams` field.** It exists only in `CrossFieldParams` (`cross_field.h:32`,
  used at `constraints.cc:220`) and `QuadRemesh` never sets it (`remesh.cc:196`
  threads only `use_curvature`/`use_sharp_features`/`sharp_angle`/`seed`). To
  "surface both together" it must become a real `RemeshParams` field with the full
  binding/CLI/UI/TS surface — **or** the plan declares it stays internal/debug-only.
  Since the tradeoff *is* the point of this tier, add it.
- Document: effective regularization ≈ `field_smoothness / curvature_weight`;
  surface both together in the UI.

### New params
| field | default | meaning |
|-------|---------|---------|
| `field_smoothness` | `1.0f` | per-edge smoothness weight; higher = smoother field, fewer singularities |
| `curvature_weight` | `1.0f` | soft curvature-alignment scale (promote from `CrossFieldParams`; thread through `remesh.cc` + bindings) |

### Verification
- **gtest (hard assert):** Gauss–Bonnet `index_sum == 4χ` at **every** setting.
- **gtest (diagnostic, not asserted):** record `num_singularities` across a
  smoothness sweep on a noised sphere; expected trend non-increasing but **not** a
  reliable invariant for a constrained global field — a non-monotone point is an
  inspect flag, not a failure. Fixed input+seed regression baseline is fair.
- **Debug-app visual:** screenshots at smoothness `0.5 / 1 / 4`.

### Review gate 4
Inspect: invariant check, singularity-vs-smoothness curve, screenshots. Confirm
high smoothness doesn't collapse the field (empty extract).

### Results (implemented; awaiting gate review)
- `test_remesh_field.cc:testSmoothnessSweep` — Gauss–Bonnet `index_sum == 4χ`
  holds at all 10 settings on a noised sphere (hard assert). Diagnostic curve is
  cleanly monotone: singularities 86→78→56→46→38→28 for smoothness
  0.25→8 (weight 1), and 20→38→56→86 for weight 0→4 (smoothness 1) —
  confirming effective regularization ≈ `field_smoothness / curvature_weight`.
- `tests/scripts/remesh_tier4_smoothness.txt` (debug_app): clean torus extracts
  the identical valid 1920-quad mesh at smoothness 0.5 and 8 (no collapse, no
  empty extract). On a dab-noised sphere the extremes both degrade the
  *extract* even though the field stays valid: smoothness 0.5 → 12 boundary
  edges / 5 inverted (field inherits noise), 1.0 → 6 / 4 (best), 4.0 → 84 / 45
  with visible radial slivers (field stops tracking local curvature).
  Screenshots: `tests/remesher-results/tier4/`.
- **Joint grid with Tier 2** (`field_smoothness` {1,2} ×
  `curvature_smooth_iters` {0,4}, lambda 0.5, same bench set as Tier 2's
  Results). Anime girl (148,953 classes, triage ON):

  | fs | iters | singularities | spurious pairs | final param folds | extract irr / regular | quantize total |
  |---|---|---|---|---|---|---|
  | 1 | 0 | 1480 | 1151 | 1226 | 809 / 0.9677 | 642 s |
  | 1 | 4 | 1179 | 991 | 1103 | 626 / 0.9746 | 590 s |
  | 2 | 0 | 1256 | 1026 | 1161 | 658 / 0.9737 | 497 s |
  | 2 | 4 | 1084 | 975 | 1087 | 641 / 0.9738 | 537 s |

  The knobs compose (1480 → 1084 singularities) but with diminishing returns on
  the pair axis — even max dosing (iters 8, Tier 2 Results) leaves ~82% of the
  spurious pairs. fs=2 alone is a straight perf win on the dab-sphere (quantize
  137 s vs 235 s, final folds 49 → 53, quality flat) — the smoother field gives
  ARAP/rounding easier systems. Outlier worth knowing: on the analytic sphere,
  fs=2 + iters=4 broke the degenerate 2-pole field configuration (16
  distributed singularities, `index_sum` preserved) and final param folds
  collapsed 29,865 → 194 with quantize 9× faster — singularity *placement*,
  not count, drove that mesh's fold pathology.

---

