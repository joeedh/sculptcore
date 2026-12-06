# Plan: dual-segmentation quad extraction

Status: pressure-tested on 2026-12-06 by three adversarial reviews (per-phase
buildability, semantics and correctness, cross-cutting seams and gates). Their
surviving findings are folded in below; the last section records what changed.
Phase 0 is done and its gate failed: half-integer cones, not folds, cause the
holes (see "Phase 0 results"). Phases 1–8 are on hold in favour of the
cone-lattice plan (documentation/plans/quad-cone-lattice-2026-12-06-1158.md).

## Goal

Stop the quad remesher from leaving holes where the integer-grid map folds. Add a
second extractor, based on the dual segmentation in Nicolas Ray, "On Quad Mesh
Extraction From Messy Grid Preserving Maps" (arXiv 2507.15404, 2025), and A/B it
against the current QEx-style extractor on the corpus. The PDF is not committed
(the repo is public); fetch it from arXiv. Appendix A has the algorithm.

## Why

- The quantizer reports `feasible=true` on the whole corpus under GREEDY
  rounding. The failure happens later: the rounded map still has folds after the
  four repair stages (ARAP untangle, Tier-1b seam relaxation, injectivity
  stiffening, Tier-3 fold-patch reparam).
- `extractQuadMesh` (source/remesh/extract/quad_extract.cc) traces the integer
  iso-lines, which is the primal segmentation. `clipGridLines` skips every
  triangle with gauged-chart area `<= 1e-9` (folded or degenerate) and every
  triangle spanning more than 64 cells (quad_extract_lattice.cc), so it emits no
  cells there and leaves rims. `cap_odd_holes` then closes the rims with
  chord-split pieces and cap triangles.
- Ray conjectures that the integer variables plus the singularity indices fix the
  quad mesh's connectivity (§4). The real variables act on the dual segmentation
  only through OP1 (untangling a reverted iso-u/iso-v crossing), its inverse, and
  OP2 (a saddle lift that reconnects two iso-curves of the same value; creating
  or deleting an iso-curve is a special case of OP2). Undoing OP1 and choosing
  OP2s well recovers a quad mesh. His Appendix A algorithm never produced a hole
  in his tests, while QEx and HexEx did (his Figs. 18 and 23).
- Ray's argument that dual iso-lines stay away from singularities assumes the
  singularity-on-grid (SoG) property. This codebase does not provide it: see
  the next section.

## Cone positions and the dual lattice

M5 never rounds cone positions (documentation/research/singularity-merging.md
§1). A cone sits at the fixed point of its composed transition `x -> R^K x + T`.
For K = ±1 that point is `((T0 - T1)/2, (T0 + T1)/2)`, so both coordinates are
integers when `T0 + T1` is even and both are half-integers when it is odd. For
K = 2 it is `T/2`, which can be integer, half-integer, or mixed per axis.

A cone on (Z + 1/2)² lies exactly on a dual lattice point. The dual node there
would need three or five ports, which Ray's four-port node cannot represent, and
sanitization cannot move it: a cone's composed rotation is not the identity, so
no perturbation of its corners is consistent. A cone on Z² is fine for both
extractors. The primal has the mirror problem: a half-integer cone sits at a cell
centre and produces a 3- or 5-gon cell, which the cap pass currently closes with
a fan centred on the cone.

Measured on the split branch head (temporary census in `extractQuadMesh`,
`pole_index != 0` vertices classified by gauged-chart position mod 1, tolerance
1e-3):

| asset (config) | seed | ±1 cones: Z² / (Z+½)² / mixed | other cones: Z² / (Z+½)² / mixed |
|----------------|-----:|------------------------------:|---------------------------------:|
| simple-closed (`target 0.2`) | 1–3 | 8 / 12 / 0 | 0 / 0 / 0 |
| anime-girl (`target-quads 15000`) | 1–3 | 260 / 216 / 13 | 23 / 2 / 74 |
| fox (`target-quads 15000, pre-remesh 1`) | 1 | 1041 / 1027 / 4 | 15 / 12 / 27 |
| fox | 2 | 977 / 1044 / 4 | 6 / 17 / 24 |
| fox | 3 | 266 / 294 / 4 | 16 / 8 / 28 |
| fandisk (`target-quads 15000, sharp 1`, Tier-7 knobs) | 1–3 | 42 / 40 / 0 | 0 / 0 / 0 |
| rockerarm (same) | 1–3 | 40 / 44 / 0 | 0 / 0 / 0 |

Each row is the last extraction of the run. Across every asset about half of the
±1 cones sit on (Z + 1/2)², which is what an unconstrained parity of `T0 + T1`
predicts.

Consequence: both extractors need cones on Z². The dual relaxes the
fold-free requirement (det+), not SoG. Ray §2.2 assumes a valid map with the same
transitions exists; for a half-integer cone none does, because T alone fixes the
cone's position. A cone-parity constraint in M5 (T0 + T1 even for K = ±1, T even
for K = 2, as in singularity-merging.md altitude 3) would fix this for both
extractors. That change is outside this plan's non-goals, so Phase 0's gate now
decides between this plan and a cone-parity plan first.

## Non-goals

- Changing the field, seamless solve or quantizer. If Phase 0 shows the holes
  are dominated by half-integer cones, the cone-parity change becomes its own
  plan and this one waits for it.
- Replacing the primal extractor. It stays the default until the A/B says
  otherwise.
- Local remeshing inside the solver, and dyntopo smoothing of the solve copy to
  filter curvature noise. Both are separate follow-up tracks (see the end).
- A robustness proof. Ray's algorithm is heuristic and so is this port.

## Frames and transitions

- `getTri` returns the gauged chart `guv = R(+gauge_rot)·uv`, which is the
  per-corner-class variable. Across a non-cut edge both faces share the corner
  class, so the transition is the identity.
- `.remesh.e.period` and `.remesh.e.translation_q` describe the transition of
  the stored, un-gauged uv (`uv_fb = R(period)·uv_fa + tq`, with fa the face of
  `m.e.c[e]`). In the gauged chart a cut edge maps
  `x_fb = R(period + g_fb - g_fa)·x_fa + R(g_fb)·tq`. Never apply the raw
  period/tq pair to `getTri` coordinates.
- The dual extractor does not shift the chart. The half-integer lattice is
  invariant under R^k and integer translations, so it extracts iso-lines at
  u, v in Z + 1/2 directly in each face's gauged chart.
- Crossing a cut edge, the tracer derives the transition from the edge's two
  shared vertices (their corners in both faces), the same transition-free
  approach the primal uses. It asserts, but does not require, agreement with the
  formula above to within 1e-3. That stays correct when `tq` is realized only to
  `integer_tol` or the solve is infeasible.
- DUAL requires `QuantizeStats::feasible`. On an infeasible map it counts the
  case and falls back to PRIMAL.

## Phase 0: corpus, census and gate

0a. Corpus. Add `fox` (an-elegant-fox-character.obj, `target-quads 15000,
pre-remesh 1`), `fandisk` and `rockerarm` (`target-quads 15000, sharp 1,
feature-hysteresis 0.2618, feature-min-chain 3`) to tests/corpus/corpus.json.
Every census and A/B runs over seeds 1–5.

0b. Cone census. Make the measurement above permanent as manifest counters
(`cones_z2`, `cones_half`, `cones_mixed`, split by |index|), computed in
`extractQuadMesh` after `regaugeChart`.

0c. Rim attribution, computed in `capHoles` before capping mutates the rims:

- `clipGridLines` records a source work face per pooled node (the first face on a
  weld hit), carried through `walkCells` to the output vertices.
- Flood-fill skipped work faces into patches. For each traced non-border rim,
  record the skip causes of its enclosed faces (negative area, `|area| <= 1e-9`,
  span over 64), the lattice class of every enclosed cone, the patch's net signed
  uv area (invariant under the transitions), unstitched or mismatched port edges
  on the rim, and its contribution to `open_arcs` and `nonquad_cells`.
- Classify each rim as one of: benign cone ring (one enclosed Z² cone, even rim,
  closed by one cone-centred fan); half-integer-cone ring; fold-only (negative
  area faces, no half-integer cone, net area > 0); fully reverted (net area <= 0);
  span-skip; stitch or weld defect. Rims in `holes_open_untraced` or
  `holes_open_size` have no loop and are counted separately.
- Use the extractor's own predicate (`area <= 1e-9` in guv) throughout.

0d. Fold-repair axis. Expose `inj_iters`, `seam_relax_iters` and
`local_untangle_iters` as `RemeshParams` fields, CLI flags, manifest `params`
entries and corpus-runner flags (today only `fast_quantize` reaches them).

0e. Cost check. Read `quantize.{stiffen,tier1b,tier3}_ms` against `pipeline_ms`
from results.json for fox and anime-girl. If fold repair is a small share of the
time, the "at lower cost" half of the Phase 7 question is moot.

Gate: continue to Phase 1 only if fold-only rims are the largest class, summed
over fox and anime-girl across five seeds, and their count follows the fold count
when PRIMAL runs with repair on versus off. If half-integer-cone rims dominate,
write the cone-parity plan instead.

## Phase 0 results (2026-12-06)

0a–0d landed as diagnostics; the extracted meshes are byte-identical to the split
branch on six corpus entries over two seeds. The counters are the `cones_*`,
`skip_*` and `rims_*` fields of the manifest's `run.extract` block
(remesh/extract/quad_extract_census.cc).

0c deviates from the text above. Rims are attributed by 3D proximity, not by a
per-node source face: a rim collects every skipped-face patch whose centroid
lies within 1.5 output edge lengths of one of its vertices, every cone within
that radius, and every cone in those patches. The classes are checked in order:
no patch and no cone (`unattributed`), any half-integer or mixed cone
(`cone_half`), one Z² cone on an even rim (`cone_benign`), other Z² cone cases
(`fold_cones`), span skips only (`span`), net chart area <= 0 (`reverted`), and
the rest (`fold`). `rims_cone_half_fold` counts the `cone_half` rims that also
have folded faces near them. Proximity over-attributes cones on dense meshes, so
the gate also leans on the repair on/off comparison, which does not depend on
attribution.

0e. Fold repair (stiffen + Tier-1b + Tier-3) is 69–77% of pipeline time on fox
(about 47–91 s a run) and 3–27% on the other assets.

Gate. fox and anime-girl, both `target-quads 15000, pre-remesh 1`, seeds 1–5,
PRIMAL with the quantizer's repair defaults (on) versus `--inj-iters 0
--seam-relax-iters 0 --local-untangle-iters 0` (off). Sums over the five seeds:

| asset, repair | folds | capped rims | cone_half (with folds) | fold | fold_cones | reverted | cone_benign | unattributed | open |
|---------------|------:|------------:|-----------------------:|-----:|-----------:|---------:|------------:|-------------:|-----:|
| anime-girl, on | 6508 | 1275 | 1101 (802) | 0 | 88 | 29 | 55 | 2 | 29 |
| anime-girl, off | 7263 | 1267 | 1085 (795) | 0 | 88 | 34 | 57 | 3 | 28 |
| fox, on | 5976 | 1622 | 1483 (995) | 0 | 72 | 13 | 51 | 3 | 4 |
| fox, off | 6821 | 1609 | 1473 (1007) | 0 | 62 | 14 | 55 | 5 | 4 |

All 20 runs succeeded. Turning repair off adds 13% more folds (12484 to 14084)
and changes the rim count by under 1% (2897 to 2876). No rim is fold-only in any
run; `cone_half` is 89% of the classified rims. The clean assets agree: fandisk
has 40 half-integer cones and 40 `cone_half` rims, rockerarm 44 and 38, with
`rims_fold` 0 on both.

The gate fails on both criteria. Fold-only rims are not the largest class, and
the rim count does not follow the fold count. The holes come from half-integer
cones, which neither the primal nor Ray's dual can represent, so the next step is
the cone-parity plan (T0 + T1 even for K = ±1, T even for K = 2, enforced in M5).
The same data shows the current fold repair buys almost no holes for its cost,
which the cone-parity plan should re-measure once the cones sit on Z².

## Phase 1: wiring, sanitization and dual nodes

Wiring comes first, so every later phase is measurable on the corpus:

- `ExtractParams::method` (`PRIMAL`, `DUAL`) and `ExtractParams::seed`;
  `RemeshParams::extract_dual` (default false), passed through at the
  `ExtractParams` setup in remesh.cc together with `seed`.
- Dispatch inside `extractQuadMesh` after `regaugeChart`, so `capHoles`,
  `recalc_normals`, the F > 4V backstop and `stats.ok = num_quads > 0` run for
  both methods. Under DUAL the 10% fold gate is skipped (Ray's inputs are
  fold-heavy by design); `extract_dual_fold_frac` records the fraction instead.
  Tests reach the dual through an internal entry point that also bypasses the
  gate.
- New source/remesh/extract/dual_extract.{h,cc}, added to the `SRC` list in
  source/remesh/CMakeLists.txt. Node, port and trace arrays use litestl `Vector`
  and `Map`, and no output depends on hash-map iteration order.
- Bindings (source/remesh/bindings.cc), CLI flag `--extract-dual <0|1>` (usage
  text and parse in cli/remesh_cli.cc), the manifest `params` block and new
  extract counters (cli/manifest.cc), corpus-runner flag and an `extract_method`
  column (tools/remesh_corpus.mjs), and every new `ExtractStats` field summed in
  `mergeComponentReport` (remesh_components.cc).
- Distinct `failure_reason` values for the DUAL paths (today the fold gate, an
  empty lattice and the Euler backstop all report `extract_no_lattice`).
- Decide whether `applyRemeshPreset` preserves `extract_dual` the way it
  preserves `seed`.

Sanitization, on a double copy of guv (never written back to `.remesh.c.uv`):

- Tolerances: float ulp at max|guv| < transition residual (<= 1e-4) <
  eps_x = eps_l = 2e-4 < perturbation component (>= 5e-4) << 1/2. Assert the
  ulp bound or fail.
- Perturb (a) any vertex with a coordinate within eps_x of Z + 1/2, and (b) any
  non-singular endpoint of an edge passing within eps_l of a dual lattice point.
- Choose δ with both components at least 5e-4 in magnitude, from an integer hash
  of (seed, vertex id, pass), never from `std::uniform_*_distribution`.
- Propagate per corner class by walking the vertex's corner fan: across a non-cut
  edge the class is shared, and across a cut edge `δ_b = R(period + g_b - g_a)·δ_a`
  (rotation only, so every transition is preserved). Boundary vertices are swept
  both ways. Vertices with `pole_index` not ≡ 0 mod 4 are immovable. Boundary
  and feature vertices may move: nothing in param/ or quantize/ constrains them
  to integer iso-lines.
- Repeat until clean, at most 8 passes.
- A cone within eps of a dual iso-line or lattice point is unrepresentable:
  count it (`dual_cones_on_lattice`) and fall back to PRIMAL for that component.
  Count both-singular edges separately; implement Ray's edge split only if the
  corpus has any.

Nodes:

- One node per (triangle, u in Z + 1/2, v in Z + 1/2) point strictly inside the
  triangle's chart image (three orient2d tests in double, relative to the sign of
  the area). Folded triangles are not skipped. Assert |area| > 1e-12 for node
  triangles; sanitization keeps nodes out of slivers.
- Each node stores its half-integer coordinates, a surface point, its triangle,
  and `reverted = area < 0`.
- Triangles spanning more than 64 cells are counted; their edges become open
  ports rather than emitting thousands of nodes.

## Phase 2: link nodes

- Each node has four ports (+u, +v, -u, -v). The first step picks the end of the
  node's iso segment in its own triangle by the port's sign (+v means the end with
  larger v). After that the trace follows the iso polyline geometrically: it is a
  1-manifold, so the continuation is unique even where v turns back in a fold.
- The trace stops at the first point where the other coordinate is in Z + 1/2
  and a node lies there. The arrival port is decided in the target face's chart
  by the side the curve arrives from, so a pleat shows up as A.+v linked to B.+v.
  Returning to the start node is a valid link.
- Each link stores the composed chart transition (rotation and integer
  translation) accumulated along the trace, so OP2 preconditions and pleat checks
  can compare ports from different charts.
- Termination: a visited set of (face, axis, value) per trace. A revisit is a
  transition mismatch and becomes an open port plus a stat. Traces also stop at a
  mesh boundary, a span-skipped face, or a crossing with no match.
- Stats: nodes, reverted nodes, open ports, mismatches. Single-loop frontiers are
  counted by enumerating iso segments no trace visited. Multi-boundary charts are
  not detectable from the port graph and are not counted.

Checkpoint (before Phases 3–5 are written): for each primal rim patch from 0c,
count the dual nodes, reverted nodes, pleats (links with exactly one reverted
end), open ports and unrepresentable cones inside it. Continue only if most
fold-only rims contain pleats. Rims with zero reverted nodes give OP1 nothing to
do.

## Phase 3: untangle

- OP2 on the port graph: given links p↔p' and q↔q' where p and q lie on the same
  iso (axis and value) in a common chart obtained from the link transitions,
  relink as p↔q and p'↔q'.
- A pleat is a link A↔B with exactly one reverted end. Check that B has A's
  coordinates in A's chart; if not, skip and count it. For each other port of A,
  OP2 it with B's port on the same iso, so A and B end up linked only to each
  other, then delete both (OP1). Process pleats smallest node id first and repeat
  until none remain.
- Afterwards each connected component is either fully reverted or free of
  reverted nodes. Report the component counts; a fully reverted component is a
  failure to surface, not to hide.

## Phase 4: index fairing

Start only if Phase 3's output shows valence-1 or valence-2 vertices.

- Vertex orbits come from the opposite relation; face cycles are
  (+u, +v, -u, -v) for normal nodes. A vertex's index is
  `1 - (sum of corner signs)/4` and its valence is `4 - 4·index`.
- Ray's heuristic: a saddle lift splits index -1/4 into 3/4 and -1 (valence 1 and
  8), and -1/2 into 1/2 and -1 (valence 2 and 8). From each index-3/4 vertex,
  find the shortest edge path to a vertex with index <= -3/4 and merge pairs
  closer than 10 edges by moving the singularity along the path. Each path step
  is the OP2 between the two links bounding that edge's dual chart; check after
  each step that the valences moved as expected. Repeat until no candidate
  remains, then do the same from index-1/2 vertices to index <= -1/2.
- Field-guided variant, only if the heuristic leaves valence-1/2 vertices: at
  initialization, assign each work vertex with `pole_index != 0` to the vertex
  orbit whose chart cell contains it, update the assignment on every OP1 and OP2,
  and fair toward those indices. `pole_index` is in quarter units (+1 is index
  1/4, valence 3). Behind `ExtractParams::dual_fairing`.

## Phase 5: build the output mesh

- Glue the nodes into a halfedge mesh through the opposite relation, one quad per
  node. A self-link (a valence-1 vertex) is left as a hole and counted; check
  whether `Mesh::make_face` accepts repeated vertices before relying on it.
- Place each vertex by tracing from its quads' surface points along the four map
  diagonals to the integer corner coordinates, stopping within eps of the target
  (integer cones are exactly work vertices). Where a trace hits a fold, use the
  candidate closest to the corner coordinates among the neighbouring quads (Ray
  §A.4). Border corners with no neighbouring candidate are clamped to the input
  boundary polyline.
- Hand the result to `capHoles` and reproject. `isBorderRim`'s `kBorderTol` was
  calibrated on the primal's border offset (about 0.7 cells); re-check it against
  the dual's border row and adjust per method if needed.
- Under DUAL, set `num_quads` and zero the primal-only counters
  (`num_grid_verts`, `num_arcs`, `open_arcs`, `nonquad_cells`).

## Phase 6: remaining wiring

- Regenerate typescript/sculptcore/remesh/RemeshParams.ts and the Python stubs.
- The debug app: the spawned CLI flag list, `get_params`, `set_param` and a UI
  checkbox (source/debug/remesh_app.cc, remesh_ui.cc).
- Manifest and metrics.csv: `valence_hist` (or v1, v2, v>=7 counts),
  `holes_capped`, `holes_spurious = holes_capped + holes_open - holes_open_border`,
  `cap_max_fan`, and the rim classes from 0c. Manifest only: `extract_ms` and
  `reproject_ms`. The new columns break byte-diffs against old baselines, so
  re-baseline once.
- documentation/quad-remeshing.md: pipeline table, param table, CLI list.

## Phase 7: evaluation

Matrix, run in one session with legs interleaved (ABAB) and three or more
repeats per timing (median):

- extractor: PRIMAL or DUAL;
- fold repair: defaults, or off (`inj_iters`, `seam_relax_iters`,
  `local_untangle_iters` from 0d). The `fast` preset is not an axis: it also
  switches DIRECT rounding and decimation, and already turns repair off.
- one leg per extractor with `--preset messy-character` (auto-retry on), recording
  `attempts_run` and the winner's escalation.

Per cell, record `success` (a fold-gate rejection is its own outcome), final
`parametrization_folds`, the rim classes, `out_tris`, `inverted_faces`, v1/v2
counts, area ratio, min angle, `bnd_dev`, and the quantize and extract timings.

Gates, per asset and seed, reported as a table:

- DUAL succeeds wherever PRIMAL succeeded;
- DUAL non-benign spurious rims <= PRIMAL's;
- DUAL `out_tris` <= PRIMAL's;
- `inverted_faces` and v1/v2 counts do not regress beyond a stated tolerance;
- each DUAL leg run twice gives a byte-identical metrics.csv.

The question to answer is whether DUAL with fold repair off matches or beats
PRIMAL with fold repair on, at lower cost.

Features and borders are not integer-constrained in this codebase (they only
steer the cross field), so Ray's Fig. 23 trade-off does not apply directly. There
is no sharp-alignment metric yet; add one (mean distance from tagged sharp input
edges to the nearest output edge) or drop that comparison.

The retry loop interacts with DUAL beyond ranking: `escalateParams` fires on fold
counts DUAL may already handle, and `retryBetter` ranks by folds first. Record
both as open questions; do not change them in this plan.

## Tests

Tests use plain `main` + `TASSERT` (tests/test_remesh_extract.cc). New cases:

- A helper that writes a synthetic map directly: per-corner uv, `gauge_rot`,
  `is_cut`, `period`, `translation_q`, `pole_index`, all consistent. Today every
  extract test builds its map through M2–M5.
- A planar map with a synthetic seam: one region re-charted by x -> R^k x + T for
  each k in {1, 2, 3}. DUAL must reproduce the uncut result. This is the test that
  catches frame errors; an identity map exercises no transitions.
- Exact connectivity match with PRIMAL only on closed, cone-free maps (grid and
  torus), using a seeded-BFS isomorphism check. On a plane with a boundary,
  require DUAL ⊇ PRIMAL on interior quads. On the cube, gate on no holes,
  Euler characteristic 2 and the valence histogram.
- Ray's stress cases through the gate-bypassing entry: all coordinates collapsed
  inside a square, and a half-square rotation plus noise (Fig. 19).
- A reverted disk around an index-1/4 cone placed on Z² (Fig. 20) extracts
  without a hole. The same disk with the cone on (Z + 1/2)² must report
  `dual_cones_on_lattice` and fall back.
- A planar disk under DUAL gives `holes_open_border == 1` and
  `bnd_dev_max <= 1` cell.
- Determinism: two runs with the same seed produce byte-identical meshes.

## Phase 8 (conditional): hybrid extraction

Start this only if Phase 7 shows DUAL losing structure that PRIMAL keeps. The
idea is ours, not Ray's: primal cells where the map is valid (no folded face
within k rings), dual cells around folds, stitched along the region boundary.
The stitching needs its own design before anyone writes code.

## Risks and open questions

- Half-integer cones (see above) may dominate the holes, in which case this plan
  waits for a cone-parity plan.
- Ray's structure cannot represent multi-boundary charts or single-loop
  frontiers (his Fig. 12). Phase 2 counts the latter.
- Index fairing can make a bad configuration worse when the quantization merged
  singularities (Ray §B.3).
- `std::` random distributions and libm differ across standard libraries;
  determinism is claimed per binary, not across platforms.

## Follow-up tracks (outside this plan)

- Cone parity in M5 (see above), if Phase 0 points there.
- Local remeshing inside the solver: split triangles in fold patches that the
  Tier-3 reparam cannot clear, then re-solve the patch with its boundary fixed.
- Curvature-noise filtering of the solve copy with dyntopo's volume-preserving,
  boundary-aware smoothing, with the filter scale set from the target quad edge
  length. Reproject restores the detail afterwards.

## Final step

Remove every `CLAUDENOTE:` comment added during the work, keeping the ones still
worth having as permanent comments of at most 3 lines. Update
documentation/quad-remeshing.md (pipeline table, params, CLI flags).

## Pressure test record (2026-12-06)

Three reviews, one lens each, against the split branch (86e51c9). The findings
that changed the plan:

- Transitions were stated in the wrong frame; the shift was unnecessary (now
  "Frames and transitions").
- M5 leaves cone positions unrounded, and about half of the ±1 cones sit on
  dual lattice points (new section, measured).
- The fold gate rejected every stress test before the dual ran (Phase 1 dispatch
  and test entry point).
- The Phase 0 census could not separate benign cone rings, half-integer cones and
  skip causes, and had no link from rims to work faces (0c).
- Fold repair was not reachable from the CLI, and the `fast` preset already
  turned it off (0d, Phase 7 matrix).
- The corpus had two assets and the final gate counted holes after capping, where
  a failed run reports zero (0a, Phase 7 gates).
- Linking, OP1/OP2, index computation and fairing pairs were undefined or wrong
  (Phases 2–4; Ray pairs 3/4 with index <= -3/4 and 1/2 with <= -1/2).
- Wiring omissions: CMake `SRC`, component merge, runner flags, failure reasons,
  preset reset, debug app, generated bindings (Phases 1 and 6).
- Feature-loss reasoning assumed integer-constrained features, which this
  codebase does not have (Phase 7).
