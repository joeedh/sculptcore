# Quad-Remesh Filtering & Robustness: Tiers 7 and 8

This file is one part of the tiered filtering and robustness plan. See [index.md](index.md) for the other parts.

## Tier 7 (LAST FILTER TIER) — Feature-graph hysteresis + spur pruning

**Goal:** clean noisy *hard* feature constraints so they don't force spurious
singularities. Last filter tier — payoff concentrates on CAD/mechanical, not a
primary target; organic/scanned lean on boundaries, detected separately and
unaffected. **Where:** `field/feature_tag.cc`; today a single per-edge dihedral
threshold (`feature_tag.cc:47`), edges tagged independently. Boundary tagging
unchanged.

### 7a. Hysteresis (relative band — avoids "unset" ambiguity)
A reflected float can't carry "unset" intent, so a `high`/`low` pair both
defaulting to `sharp_angle` is ambiguous. Use a relative band on the single
authoritative knob:
- `sharp_angle` stays **the** strong threshold (unchanged).
- `feature_hysteresis` (rad, default `0`, **clamped to `[0, sharp_angle]`**): weak
  threshold = `max(0, sharp_angle − feature_hysteresis)`. Without the clamp a large
  hysteresis drives the weak threshold negative and tags nearly every edge
  weak-sharp.
- Strong-sharp if dihedral ≥ `sharp_angle`; a weak edge is kept only if adjacent
  (shared vertex) to a strong edge. Tag strong set, flood weak neighbors.
- `feature_hysteresis = 0` ⇒ exactly today's tagging; `--sharp-angle` keeps its
  current behavior.
- **DONE (7a):** landed in `feature_tag.cc` as specified (clamped relative band,
  strong-seeded stack flood through shared vertices; `do_hyst=false` skips all
  new work). Param plumbed `RemeshParams` → `CrossFieldParams` →
  `computeFeatureTags`, bound in `bindings.cc`, CLI `--feature-hysteresis`,
  manifest field. gtest tent fixture: strong-only rows tag exactly; a weak row
  vertex-adjacent to a strong run is flooded in; an all-weak ridge tags nothing.
  Commit `b1e2233`.

### 7b. Spur pruning
Build the sharp-edge graph; drop chains/components shorter than
`feature_min_chain` that don't terminate at a true corner/junction (degree ≠ 2).
`feature_min_chain = 0` = off. (Gap bridging: skip in v1 unless 7a/7b review shows
leakage.)

- **DONE (7b):** landed in `feature_tag.cc` after the 7a flood: walk maximal
  sharp chains, continuing through a vertex only when its sharp∪boundary
  union-degree is exactly 2 with no incident boundary edge; a chain shorter
  than `feature_min_chain` is dropped iff it has a dangling end (union-degree
  ≤ 1) or is an isolated loop — junction- (degree ≥ 3) and boundary-anchored
  ends keep their chain regardless of length. Boundary edges anchor but are
  never walked or pruned. Iterated to fixpoint (removing a chain can demote a
  junction and expose new spurs). Same plumbing as 7a
  (`--feature-min-chain`). gtest: isolated spur dropped / kept at
  min_chain 2/0, 4-edge chain kept at 4 dropped at 5, half-anchored spur
  dropped, fully boundary-anchored ridge kept at min_chain 20. Commit
  `b15adde`.

### New params
| field | default | meaning |
|-------|---------|---------|
| `feature_hysteresis` | `0.0f` | rad below `sharp_angle` for the weak threshold (0 = today) |
| `feature_min_chain` | `0` | drop sharp chains shorter than this many edges (0 = off) |

### Verification
- **gtest** `tests/test_remesh_feature_filter.cc`: box with a real sharp edge +
  injected single-edge noise sharps; assert real edge retained, noise dropped,
  fewer singularities than unfiltered; clean cube unchanged.
- **Corpus:** singularity count + skinny-quad score on a hard-ish asset.

### Review gate 7
Inspect: retained-vs-dropped correctness, singularity delta, cube no-op.

### Gate decision (Tier 7, 2026-06-11)

**Gate 7 PASS; both knobs land default-off (`0`/`0`).** Defaults are exactly
the legacy tagger: corpus ×2 byte-identical to the tier6-gate baseline
(`DCAC2018…`) after both sub-tiers, and the fandisk A/B legs below produce
byte-identical OBJs. Full ctest 66/69 (the 3 pre-existing failures only);
WASM canary clean.

**Singularity delta (gtest, `test_remesh_feature_filter.cc`):** a 13×13
spur-grid — flat except one quad's lifted diagonal, giving a single 60°-dihedral
sharp edge at 45° to the rim (worst-case 4-RoSy frustration) — drives the
cross-field E2E: unfiltered the lone spur hard-pins two faces against the
rim-aligned field and forces **4 singularities; `feature_min_chain=2` prunes it
and the field solves with 0**. Cube no-op: 12 sharp edges unchanged under
(hysteresis 15°, min_chain 10).

A/B at `--feature-hysteresis 0.2618` (15°) / `--feature-min-chain 3`,
target-quads 15000 (field singularities raw → after cancel):

| asset / leg | sing | irr | reg_frac | inverted | folds | min_angle | area_ratio | comps |
|-------------|-----:|----:|---------:|---------:|------:|----------:|-----------:|------:|
| fandisk all 4 legs | 96 → 82 | 190 | 0.9845 | 12 | 51 | 1.7e-4 | 23.6 | 2 |
| rockerarm base | 114 → 70 | 271 | 0.9775 | 11 | 99 | 0 | 352.9 | 4 |
| rockerarm hyst | 186 → 86 | 226 | 0.9818 | 18 | 156 | 1.3e-4 | 194.5 | 3 |
| rockerarm chain | 106 → 68 | 193 | 0.9841 | 4 | 101 | 0 | 30.3 | 3 |
| rockerarm both | 158 → 84 | 159 | 0.9882 | 2 | 82 | **0.041** | 30.1 | **1** |

- **Retained-vs-dropped correctness:** fandisk (clean CAD, junction-anchored
  feature network) is an exact no-op under both knobs — byte-identical output.
  No legitimate feature is disturbed.
- **Spur pruning is the safe quality knob:** on rockerarm (noisy near-threshold
  dihedrals) `min_chain=3` alone cuts irregular verts 271 → 193, inverted
  11 → 4, and the skinny-quad score (max area_ratio) 352.9 → 30.3, while
  *reducing* field singularities (114 → 106) — the plan's predicted direction.
- **Hysteresis is a recall knob, mixed alone:** it completes broken feature
  chains (more constraints → singularities 114 → 186, folds 99 → 156 alone),
  but **combined** the pair is synergistic — hysteresis extends real chains,
  min-chain prunes the rest: best leg on every output metric (irr 159,
  inverted 2, folds 82, min_angle 0 → 0.041 — the degenerate quad is gone —
  and a single component instead of 4).
- Spec note: "fewer singularities than unfiltered" holds for noise (gtest
  4 → 0; rockerarm chain-only 114 → 106). On scanned data hysteresis can
  legitimately *raise* the count while extraction improves — completed feature
  chains put singularities where the geometry demands them instead of where
  noise frustrates the solve.
- **Gap bridging stays skipped** (the v1 condition): review shows no leakage —
  the hysteresis flood already provides near-threshold chain continuation.

---

## Tier 8 (CAPSTONE) — Retry/robustness policy + presets

**Goal:** turn the knobs into an automatic robustness policy and a small set of
named presets. **Last**, because it orchestrates every prior knob and depends on
Tier 0 metrics to make decisions. Each retry is a full expensive solve — cap
attempts hard.

### 8a. Retry policy
A bounded loop around `QuadRemesh` driven by Tier 0 metrics:
- too many parametrization folds → raise `field_smoothness`, retry;
- singularity count too high → raise `curvature_smooth_iters` (and/or enable
  `singularity_cancel`), retry;
- adjacent size ratio too steep → raise `density_gradation`, retry;
- field/folds still noisy after the above → enable/strengthen the Tier 9
  pre-remesh (`pre_remesh`, more `pre_remesh_iters`), retry from the **original**
  input;
- too many residual odd holes / tri caps → coarser `target_edge_length`, retry.
Hard cap on attempts. **Record the full attempt trail, not just the winner** —
the `RemeshRunReport` (Tier 0a) carries a per-attempt array: the params used, the
failure reason, validation stats, fold count, singularity count, and **whether the
attempt started from the original input or a mutated intermediate**. Without the
trail, auto-retry can improve a result while making its failures unreproducible.
The manifest emits the trail + which fallback won; the host gets the compact
summary. Default attempts = 1 (today's behavior) unless `auto_retry` is on.

- **DONE (8a):** landed in `remesh.cc` — public `QuadRemesh` is a bounded
  retry driver around the renamed static `quadRemeshAttempt`;
  `auto_retry=false` (default) → exactly one legacy call, corpus
  byte-identical. Escalation rungs fire at most once each, metric-driven off
  the previous attempt's report: an infeasible quantization → coarser target,
  ahead of every other rule (added 2026-12-07; field-side rungs do not address
  sides left off their integers); noisy folds → `field_smoothness` ×2; pole
  count → `curvature_smooth_iters` + `singularity_cancel`; size cliff
  (`max_adjacent_edge_ratio > 4`) → `density_gradation` ×0.6 (then 0.3) +
  `auto_density`; folds still noisy → `pre_remesh`; odd residuals > 2 →
  coarser target (L ×1.25 / count ×0.7, floor 500); bare failure → fixed
  ladder (smoothness → pre-remesh → coarser). Winner by lexicographic
  (success, `quantize_feasible`, folds, inverted, singularities); feasibility
  was added 2026-12-07, after fox seed 5 kept an infeasible initial attempt over
  a feasible coarser-target one. With the cone lattice on, fox seed 5 at the gate
  configuration now escalates its infeasible initial attempt (141 folds, 612
  singularities) straight to a 10,500-quad target, which is feasible (149
  folds, 543 singularities, 9 inverted) and wins; the third attempt
  (`curvature_smooth`) is infeasible with 1,214 folds. The full trail (escalation name,
  per-attempt metrics, `from_original`, trail cap 8) lands in
  `RemeshRunReport.attempts[]` and the manifest `run.retry` block. Every
  attempt restarts from the original input. gtest `test_remesh_retry.cc`.

### 8b. Presets
Named bundles setting the whole knob vector: **Organic Clean**, **Organic Noisy**,
**Messy Generated Character**, **Scan**, **Hard Surface**. A preset sets curvature
smoothing, pre-remesh target, field smoothness, auto-density + gradation, hole/cap
policy, and retry policy. Expose as a single dropdown in the UI / a `--preset`
CLI flag that pre-fills the params (still individually overridable).

- **DONE (8b):** `applyRemeshPreset(params, name)` / `remeshPresetName(i)` in
  `remesh.{h,cc}` — five bundles (`organic-clean`, `organic-noisy`,
  `messy-character`, `scan`, `hard-surface`) encoding the tier-gate findings:
  `feature_min_chain=3` + `auto_density` everywhere (gate 7's safe quality
  knob), hysteresis only ever paired with min-chain (noisy/scan),
  `cap_odd_holes` only where watertightness beats cap quality (messy/scan,
  gate 6), `auto_retry` only on bundles for inputs expected to misbehave,
  hard-surface = 30° `sharp_angle` + 0.3 gradation. A preset is **defaults +
  deltas** (resets prior knob edits), preserving the sizing fields + seed.
  CLI `--preset` applies in an argv pre-scan so explicit flags override
  regardless of order; the manifest records the preset; the corpus tool
  forwards `--preset`. Deliberately **not** exported over the c-api/WASM seam
  yet — the UI dropdown follow-up needs an N-API hand-wrap + a WASM symbol;
  `applyRemeshPreset` stays the single source of truth when that lands.
  gtest `test_remesh_preset.cc`.

### New params
| field | default | meaning |
|-------|---------|---------|
| `auto_retry` | `false` | enable the metric-driven retry loop |
| `max_attempts` | `3` | hard cap when `auto_retry` is on |
| (preset) | — | CLI `--preset <name>` / UI dropdown; pre-fills the knob vector |

### Verification
- **gtest:** a deliberately fold-prone input — assert `auto_retry` reduces folds
  vs a single attempt and reports the winning fallback; assert `max_attempts` is
  respected.
- **Corpus:** run every preset over the corpus; the per-input "best preset"
  metrics table is the deliverable.

### Review gate 8 (final)
Inspect: retry behavior + manifest fallback log, preset metrics table over the
corpus. Then the cross-tier closeout.

### Gate decision (Tier 8, 2026-06-12)

**Gate 8 PASS; `auto_retry` lands default-off, presets are pure opt-in.**
Defaults are exactly the legacy pipeline: corpus ×2 byte-identical to the
tier6/7-gate baseline (`DCAC2018…`) after both sub-tiers. Full ctest 68/71
(the 3 pre-existing failures only); WASM canary clean.

**Retry behavior (gtest):** the foldy UV-sphere (24×32, r=2, L=0.1) engages
the ladder — initial → field_smoothness → pre_remesh, folds 88 → 31, the
winner's metrics become the top-level report, every attempt from the original
input. The clean torus runs exactly one attempt with `auto_retry` on
(byte-parity with off); `max_attempts` is respected. **Scoring tradeoff to
watch:** that winner buys folds 88→31 at inverted 0→6, singularities 6→40,
odd residuals 0→16 — the lexicographic folds-first ordering is per-plan, but
it can buy folds with poles; revisit if a real asset regresses under retry.

**Retry on the corpus (manifest `run.retry` trails):** on anime-girl the
organic-noisy leg is the showcase — initial 443 folds → field_smoothness 456
(rejected) → curvature_smooth **101** (winner; singularities 124→283).
messy-character improves 311→298 via curvature_smooth; the scan leg tries
both escalations and correctly keeps the initial (358 beat 401/373) — the
trail records rejected attempts instead of hiding them. On clean
simple-closed the loop does not fire spuriously: one attempt on the
noisy/messy legs; the scan leg fires the edge-ratio rung once (4.49 > 4) and
the gradation attempt returns identical metrics → winner 0. Known limitation:
the `density_gradation` rung can be a no-op when the extreme adjacent ratio
is extraction-topology-driven rather than sizing-driven.

**Preset sweep** (corpus, all 5 presets + bare defaults; fixed seeds):

simple-closed (clean closed blob, L=0.2):

| preset | quads | reg_frac | folds | sing | inv | holes | area_ratio | min_angle | t(s) |
|--------|------:|---------:|------:|-----:|----:|------:|-----------:|----------:|-----:|
| (none) | 8965 | 0.994 | 54 | 20 | 2 | 8 | 41.4 | 0.014 | 2.3 |
| organic-clean | 2203 | 0.982 | **42** | 16 | 3 | 6 | 53.8 | 0.020 | **0.6** |
| organic-noisy | 2208 | 0.961 | 49 | 16 | 0 | 2 | 31.5 | 0 | 2.0 |
| messy-character | 2303 | 0.955 | 47 | 28 | 0 | **0** | 38.1 | 0.025 | 2.1 |
| scan | 2215 | 0.955 | 49 | 16 | 0 | **0** | 40.7 | 0 | 4.2 |
| hard-surface | 2184 | 0.975 | 54 | 20 | 1 | 6 | **11.2** | **0.113** | 0.8 |

anime-girl (Meshy character, 148k tris, 61 components, L=0.05):

| preset | quads | reg_frac | folds | sing | inv | holes | area_ratio | comps | t(s) |
|--------|------:|---------:|------:|-----:|----:|------:|-----------:|------:|-----:|
| (none) | 88 | 0.652 | 338 | 170 | 11 | 6 | 39.8 | 9 | 21 |
| organic-clean | 141 | 0.422 | 339 | 167 | 33 | 5 | 43.7 | 19 | 26 |
| organic-noisy | 323 | 0.521 | **101** | 281 | 39 | 17 | 166 | 20 | 58 |
| messy-character | 289 | 0.715 | 298 | 219 | 44 | **5** | 123 | 14 | 52 |
| scan | 186 | 0.461 | 358 | 270 | 32 | **4** | 63 | 17 | 51 |
| hard-surface | 206 | **0.879** | 335 | 203 | 34 | 9 | 476 | 10 | **12** |

- **Best preset tracks the input category.** simple-closed (clean organic):
  organic-clean wins folds (54→42), singularities (20→16) and is 3.6×
  faster; hard-surface wins element quality (area_ratio 41→11, min_angle
  0.014→0.113); messy/scan win watertightness (holes 8→0, via `cap_odd_holes`
  at the all-quad guarantee's expense). anime-girl (a Meshy character):
  messy-character gives the best balance (regular_frac 0.652→0.715 among the
  organic bundles, fewest holes, components 9→14 from per-component splits),
  organic-noisy the outright fold minimum (338→101, via its retry trail).
- **Quad-count caveat:** every preset sets `auto_density`, so flat regions
  coarsen toward `density_max` — simple-closed drops 8965 → ~2200 quads at
  the same L. Preset legs are not like-for-like density with bare defaults;
  compare quality ratios, not counts.
- **Honesty note:** no preset rescues anime-girl — at L=0.05 a folded
  parametrization yields O(100) usable quads from 148k input tris. Presets
  shift the failure character (fewer folds / better regularity / faster), but
  the asset stays the Tier-9-and-beyond torture case, not a v1 success.

**Cross-tier closeout (2026-06-12):** the Parameters table in
`quad-remeshing.md` rewritten to cover every tier knob (grouped: sizing,
field, density, input conditioning, extraction, robustness + the preset
note); CLI `--help` already carried every flag — one stale default fixed
(`--singularity-cancel` shows default 1 since the Tier-5 gate). Native build
+ ctest green at 8b (68/71, the 3 pre-existing failures only); WASM smoke
clean (the two Tier-8 `RemeshParams` fields crossed the seam in 8a's
`bindings.cc`); `litemesh*.ts` untouched → no tsgo run needed. Repo-wide
`CLAUDENOTE:` grep over `source/`, `tests/`, `tools/` is clean. **The
filtering plan's tiers 0–8 are all landed and gated.** Tier 9's
implementation landed earlier (it powers `pre_remesh` in the presets and the
retry ladder); its formal gate-9 A/B is closed too — see the Tier-9 gate
decision below. **All tiers 0–9 are landed and gated.**

---

