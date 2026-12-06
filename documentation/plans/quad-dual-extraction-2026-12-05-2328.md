# Plan: dual-segmentation quad extraction

Status: draft, not yet pressure-tested (see the last section).

## Goal

Stop the quad remesher from leaving holes where the integer-grid map folds. Add a
second extractor, based on the dual segmentation in Nicolas Ray, "On Quad Mesh
Extraction From Messy Grid Preserving Maps" (arXiv 2507.15404, 2025; PDF in
documentation/research/), and A/B it against the current QEx-style extractor on
the corpus.

## Why

- The quantizer reports `feasible=true` on the whole corpus under GREEDY
  rounding. The failure happens later: the rounded map still has folds after the
  four repair stages (ARAP untangle, Tier-1b seam relaxation, injectivity
  stiffening, Tier-3 fold-patch reparam). The fox still has 72 inverted faces.
- `extractQuadMesh` (source/remesh/extract/quad_extract.cc) traces the integer
  iso-lines, which is the "primal" segmentation. Primal extraction cannot build
  cells across a folded region, so it leaves rims, and `cap_odd_holes` then
  closes them with chord-split pieces and cap triangles. Fox had 227 holes and
  1888 boundary edges before capping.
- Ray shows that the integer variables (`k_ij`, `T_ij`) fix the quad mesh's
  connectivity and the real variables only move its geometry. A folded map
  changes the dual segmentation through two local operations only: OP1
  (untangling a reverted iso-u/iso-v crossing) and OP2 (saddle lift, which
  reconnects two iso-curves of the same value). Undoing them recovers a valid
  quad mesh. His Appendix A algorithm never produced a hole in his tests, while
  QEx and HexEx did (his Figs. 18 and 23).
- Dual iso-lines sit at integer + 1/2, so they stay away from singularities,
  boundaries and feature curves. Those are the places where integer constraints
  act and where our folds concentrate.

## Non-goals

- Changing the field, seamless solve or quantizer. The integer data the dual
  extractor consumes is what M5 already writes.
- Replacing the primal extractor. It stays the default until the A/B says
  otherwise, and it keeps feature curves the dual can lose.
- Local remeshing inside the solver, and dyntopo smoothing of the solve copy to
  filter curvature noise. Both are separate follow-up tracks (see the end).
- A robustness proof. Ray's algorithm is heuristic and so is this port.

## Phase 0: research note and hole census

- Write documentation/research/quad-extraction-messy-maps.md with the paper
  summary, our mapping onto it, and its limitations.
- Measure where today's holes come from before building anything. Add a
  diagnostic (CLI manifest only, not `metrics.csv`) that attributes every rim
  counted in `ExtractStats` to its surroundings in the work mesh:
  - folded faces (`det <= 0` in the gauged chart) within k rings of the rim;
  - singular vertices (`.remesh.v.pole_index != 0`) within k rings;
  - whether the rim tracks the input boundary or a sharp edge.
- Run the corpus with the current defaults and record the census.
- Gate: continue only if most capped or open non-border rims are fold-adjacent.
  If they are not, the holes have another cause and this plan is the wrong fix.

## Phase 1: sanitize and extract dual nodes

New files source/remesh/extract/dual_extract.{h,cc}.

- Reuse the extractor's gauged per-triangle chart access: `regaugeChart` and
  the inline `getTri` in extract/quad_extract_internal.h.
- Shift every chart by (1/2, 1/2) so the dual iso-lines are integer-valued in
  the shifted frame. The shift has to commute with the per-edge transitions
  (rotation by `.remesh.e.period`, translation `.remesh.e.translation_q`). A
  rotation by 90 degrees maps (1/2, 1/2) to (-1/2, 1/2), so the shift adds a
  per-edge integer correction to the translation. Derive it once and assert it.
- Sanitize so that every dual node lies strictly inside a triangle, as in Ray
  §A.2. Perturb a vertex's chart coordinates by about 1e-3 grid units in a random
  direction (seeded from `RemeshParams::seed` for byte-stable runs) whenever an
  incident edge lies on a dual iso-line or passes through a dual lattice point,
  and propagate the perturbation to the vertex's other corners through the
  transitions.
  - An edge whose two endpoints are both singular cannot be perturbed this way.
    Ray splits it. Count these first in Phase 0 and only implement the split if
    the corpus contains any.
- Emit one node per (triangle, iso-u, iso-v) crossing, with its integer dual
  coordinates, a surface point, and a `reverted` flag from the sign of the
  chart determinant in that triangle.

## Phase 2: link nodes

- Each node has four ports, one per direction (+u, +v, -u, -v). Trace each
  port along its iso-curve until it reaches another node, crossing triangles and
  applying the edge transition at cut edges. Ray notes that each tracing step has
  a single case (crossing one triangle), which is simpler than the primal
  tracer's port-union stitching.
- Record the opposite relation (port to port). A trace that leaves through a
  mesh boundary ends at an open port.
- Iso-curves that never meet another iso-curve, and charts with more than one
  boundary, are not representable in Ray's structure (§A.1, §B.1). Count them as
  stats so the corpus shows how often they occur.

## Phase 3: untangle

- Find pleats (an opposite link with exactly one reverted end), isolate each
  pleat from its neighbours by OP2 reconnections, then remove the pleat's node
  pair by OP1 (Ray Fig. 13). Repeat until no pleat remains.
- Afterwards each connected component should be either fully reverted or free of
  reverted nodes. Report the component counts. A fully reverted component is a
  failure to surface, not to hide.

## Phase 4: index fairing

- Implement Ray's heuristic first. Saddle lifts can leave index 3/4 and -3/4
  pairs (valence 1 and 7) or index 1/2 and -1/2 pairs (valence 2 and 6). Find
  the shortest edge path from each 3/4 singularity to a -3/4 one, merge pairs
  closer than 10 edges by moving the singularity along the path with saddle
  lifts, repeat until no candidate remains, then do the same for 1/2.
- Then try a variant guided by the cross field. Ray conjectures that fixed
  singularity indices make the connectivity unique, and we have the indices in
  `.remesh.v.pole_index`. Fair toward those indices instead of toward the
  nearest opposite pole. Keep both variants behind a param for the A/B.

## Phase 5: build the output mesh

- Glue the nodes into a halfedge mesh through the opposite relation (each node
  becomes one quad).
- Place vertices by tracing from each quad's surface point along the four map
  diagonals to the dual (+1/2, +1/2) corners, which are the primal integer
  points. Where a trace hits a fold, use the candidate closest to the corner
  coordinates among the neighbouring quads (Ray §A.4).
- Hand the result to the existing rim classification, capping and reproject
  stages unchanged, so `holes_*` and `cap_*` stats stay comparable between the
  two extractors.

## Phase 6: wiring

- Add `ExtractParams::method` (`PRIMAL`, `DUAL`) and `RemeshParams::extract_dual`
  (default false), bind it in source/remesh/bindings.cc, and add a CLI
  `--extract-dual <0|1>` flag.
- Extend `ExtractStats` with dual counters: nodes, reverted nodes, pleats
  removed, OP1 and OP2 counts, fairing merges, unrepresentable configurations.
  Dump them to the CLI manifest.
- The fold gate (`kMaxFoldFraction = 0.10` in `extractQuadMesh`) must match
  `QuantizeParams::untangle_fold_threshold`. The dual extractor may tolerate a
  higher fold fraction. Keep the gate unchanged under DUAL at first and measure
  separately whether raising it helps.
- The retry loop (`remesh.cc`, around the `noisy_folds` check) ranks attempts by
  `parametrization_folds`. Under DUAL, folds no longer predict holes, so the
  ranking may need to use output metrics instead. Record that as an open
  question and do not change it in this plan.

## Phase 7: evaluation

Run `tools/remesh_corpus.mjs` in one session (cross-session timing varies about
2x on this machine) over this matrix:

- extractor: PRIMAL or DUAL;
- fold repair: the defaults, or off (`local_untangle_iters=0`,
  `seam_relax_iters=0`, `inj_iters` reduced; ARAP untangle stays on because the
  fold gate depends on it);
- preset: the default or `fast`.

Compare these columns:

- holes (open and capped), cap triangles, `cap_max_fan`;
- valence histogram and irregular-vertex count, including valence 1 and 2;
- inverted output faces, area_ratio, min angle;
- boundary deviation (`bnd_dev`) and sharp-feature alignment, because the dual
  is expected to lose some feature curves (Ray Fig. 23);
- wall-clock per stage, especially quantize with and without fold repair.

The question to answer is whether DUAL with fold repair off matches or beats
PRIMAL with fold repair on, at lower cost.

## Tests

Add to tests/test_remesh_extract.cc:

- an identity map on a plane and a closed cube or torus map, where DUAL must
  reproduce PRIMAL's connectivity exactly;
- Ray's stress cases: all chart coordinates collapsed to one point inside a
  square region, and a half-square rotation plus noise (his Fig. 19);
- a reverted disk containing an index 1/4 singularity (his Fig. 20), which must
  extract without a hole;
- determinism: two runs with the same seed produce byte-identical meshes.

Corpus regression gate: DUAL never yields more holes than PRIMAL on any asset.

## Phase 8 (conditional): hybrid extraction

Start this only if Phase 7 shows DUAL losing feature curves that PRIMAL keeps.
The idea is ours, not Ray's. Use primal cells in regions where the map is valid
(no folded face within k rings) and dual cells around folds, stitched along the
region boundary. The stitching is the hard part and needs its own design before
anyone writes code.

## Risks and open questions

- Ray's structure cannot represent multi-boundary charts or single-loop
  frontiers. He constructed a failure case (his Fig. 12) and says it was never
  hit in practice. Phase 2 counts these so we know if our corpus hits them.
- Index fairing can make a bad configuration worse when the quantization merged
  singularities (Ray §B.3). The field-guided variant in Phase 4 may help.
- Features and borders: dual iso-lines do not lie on constrained feature curves.
  Tier 6's boundary contract (`bnd_dev`) and the sharp-feature tags may regress.
- The (1/2, 1/2) shift across cut-edge transitions is easy to get subtly wrong.
  The identity-map test in the test list must catch it.
- Floating point: Ray reports no failures with float and large epsilons, but our
  inputs are messier than his corpus.

## Follow-up tracks (outside this plan)

- Local remeshing inside the solver: split triangles in fold patches that the
  Tier-3 reparam cannot clear, then re-solve the patch with its boundary fixed.
  This addresses connectivity that is actually wrong, which no extractor can fix.
- Curvature-noise filtering of the solve copy with dyntopo's volume-preserving,
  boundary-aware smoothing, with the filter scale set from the target quad edge
  length. Reproject restores the detail afterwards.

## Final step

Remove every `CLAUDENOTE:` comment added during the work, keeping the ones still
worth having as permanent comments of at most 3 lines. Update
documentation/quad-remeshing.md (pipeline table, params, CLI flags).

## Pressure test

Not done yet, by request. Before Phase 1 starts, run the adversarial review the
sculptcore CLAUDE.md requires (separate lenses for buildability per phase,
semantics and correctness, and cross-cutting seams and gates) and fold the
findings back into this file.
