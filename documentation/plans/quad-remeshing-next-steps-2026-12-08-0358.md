# Quad remesher: possible next steps (2026-12-08)

This document lists candidate next steps for the quad remesher after the
rotation-sense fix, the cone-lattice and closure-elimination work, and the Tier-5
and Tier-9 re-runs. It is a menu for choosing what to do next. It is not an
approved plan. Each item gives the evidence behind it, a rough cost, and what
would show whether it worked.

It was revised later the same day after reading three papers, which are
summarized under "Papers read for this revision". The revision adds the sections
"What can be guaranteed" and F, the items A6 to A9, B7, B8 and C5, and a new
suggested order. Existing item numbers are unchanged. Claims about papers outside
that list are from memory and were not re-checked.

## Where things stand

- Clean CAD input works. libigl MIQ with libQEx gives fandisk 0 folds and 0 holes
  with 30 irregular vertices. After the rotation fix, our fandisk folds went from
  90 to 1.
- Dense, messy characters (fox, anime-girl) fail for every method tried:
  - libigl: 714 folds on fox, and libQEx hung.
  - QuadWild: 20 holes on fox.
  - Our pipeline: about 300 folds and over 200 capped holes on anime-girl at
    15000 quads.
- On those characters, the field has about 1500 cones before cancellation
  (anime-girl) and 600 after (fox). That is roughly one cone per ten to thirty
  output vertices.
- After Tier-5 cancellation, about three quarters of the cone clusters smaller
  than one cell have a non-zero net index. Neither cancellation nor
  remeshing can remove that net index. It can only be spread out.
- Every rounding scheme pays for cones that the continuous solution puts about
  half a cell off the lattice. Re-solving between batches already happens, so a
  better rounder cannot remove this error. Only better cone placement can.
- Whether quantization succeeds is fragile. An 8-face difference in the
  pre-remesh output between Windows and Linux flips anime-girl seed 1 from
  feasible to infeasible. Seeds 2 to 5 are feasible on both platforms.
- M4 integrates the cross field in the least-squares sense (two scalar Poisson
  solves), so the map folds wherever the field curls. quantize_ilp.h puts that
  at a few percent of faces on clean input and up to a third on rounded organic
  shapes.
- The June Tier-5 A/B on anime-girl (filtering-tiers-5-6.md) measured the raw
  seamless solve directly:
  - about 31k to 35k folded faces out of roughly 140k;
  - 27% of them near a cone pair with cancellation off, and 4% with it on;
  - 1102 and 739 final folds after the ARAP untangle and the repair tiers.
  - Most raw folds therefore sit away from cone pairs. These numbers predate the
    rotation-sense fix, which changed M5's seam transitions at cones.

## Constraint: no spiraling edge loops

The pipeline promises output with no spiraling iso-lines, and integer
quantization in M5 is what provides it. Any step below has to keep that
guarantee. That rules out replacing the pipeline with Instant Meshes or
QuadriFlow, which do not enforce global integer closure.

Greedy rounding enforces closure as a soft penalty, so an infeasible run can leak
spirals. Closure elimination (`quant_eliminate`) is the only rounding arm whose
closure was exact on every run.

## What can be guaranteed

- A solution exists for the surface.
  - For any cone set whose indices sum to the Euler characteristic, a locally
    injective seamless map exists (Campen, Shen, Zhou and Zorin 2019). The one
    exception is a torus with a single valence-3 and valence-5 pair.
  - For any valid seamless map, a valid integer quantization exists (Campen,
    Bommes and Kobbelt 2015).
- Both results let the triangulation change. Ray 2025 notes that an injective map
  may not exist when the map must be linear on each triangle of a fixed mesh. A
  guarantee therefore needs a stage that may retriangulate, such as the
  pre-remesh or an intrinsic triangulation.
- Neither result fixes the quad count. With one cone per ten to thirty output
  vertices and sub-cell clusters, the instance requested at 15000 quads is
  probably infeasible, and no rounder repairs an infeasible instance. This is a
  hypothesis, and A7 tests it.
- A guarantee the pipeline could keep reads as follows. The output is always a
  valid closed quad mesh, and the cone set and the local density may differ from
  the request.
- M5 cannot offer that today. It takes the cones as fixed boundary conditions and
  repairs validity after rounding.
- Every guarantee in the QGP family is conditional on a valid seamless map. The
  map stage (section F) has to be valid before a better quantizer can help.

## A. Measurement fixes (cheap, do first)

1. **Turn on the isoline spiral check in corpus and gate runs.** Every corpus
   run this week reported `isolines_checked: false`, so no comparison measured
   the property the pipeline is built to guarantee. Re-measure spiral counts for
   GREEDY with the cone lattice off, GREEDY with it on, and elimination, on fox
   and anime-girl over several seeds. The result decides how much elimination's
   exact closure is worth (item C2). Cost: a corpus flag plus a run.
2. **Make retry ranking fair across quad counts.** `retryBetter` compares raw
   fold counts, so a coarser_target attempt with about 30% fewer quads tends to
   win. On the messy-character preset this shipped fox at about 10.4k quads
   instead of 16.9k. Rank on folds per quad, or reject attempts more than about
   15% under the requested count unless no other attempt succeeded. Cost:
   small, with a unit test.
3. **Recalibrate the target quad count.** The fixed pipeline overshoots by
   15–20% (anime-girl: 17.5k–18.8k quads for a 15000 target). Cost: small.
4. **Check why cone-lattice Tier-1b gets no candidates.** With the cone lattice
   on, the open-fan side filter excluded every side on fox seed 5, so fold
   repair did nothing. This is likely a bug. Cost: small.
5. **Treat single-seed feasibility on anime-girl as unreliable.** Note on the
   corpus entry that seed 1 is infeasible on Windows and feasible on Linux.
   Take baselines from several seeds, per platform.
6. **Re-read the raw seamless fold counts on the fixed pipeline.** M5 already
   records `seamless_folds` and `seamless_folds_near_pairs` in the manifest's
   `run.quantize` block. The June numbers above say most raw folds sit away from
   cone pairs, but they predate the rotation-sense fix.
   - Folds away from pairs point at field curl, which F1 removes.
   - Folds at pairs point at the cone set, which B7 and B8 address.
   - A fold-free raw solve points at the quantizer (section C).
   - Cost: a corpus run, no code.
7. **Run the pipeline at four times the target quad count.** The solve mesh has
   to stay finer than the cells, so pass a matching `--pre-remesh-target` if the
   automatic target does not refine.
   - If folds, holes and infeasible runs mostly disappear, the failure is cone
     density against resolution, and C5 becomes viable.
   - If they persist, the seamless map is invalid at every resolution, and
     section F comes first.
   - Cost: settings only. Each run may take hours, because quantize time grows
     faster than the class count, so use one or two seeds.
8. **Re-read the rim census with the cone lattice on.** The dual-extraction
   Phase 0 census (the `rims_*` fields of the manifest's `run.extract` block)
   found that 89% of classified rims were `cone_half`. The cone lattice has since
   cut capped holes on the corpus from 3282 to 810. Classify what remains. If
   fold rims are now the largest class, the dual-extraction plan comes off hold
   (E4). Cost: a corpus run.
9. **Report genus and the shortest non-contractible loop against L** for each
   corpus mesh. A handle thinner than a few cells forces heavy distortion at the
   target count whatever the cones are. This is a hypothesis about generated
   assets, and no run has checked it. Genus is free from the Euler
   characteristic. The loop length needs a small tree-cotree routine.

## B. Fewer cones, or cones spaced at least a cell apart

Update, 2027-01-02: the curvature weight and the crease pins cause most of the extra cones. Lowering
the weight to 0.03 and removing the pins brings two sculpts to the artist's count. Measurements are in
[`quad-remesh-cone-origins.md`](../research/quad-remesh-cone-origins.md), and the plan that follows from them
is [`quad-field-length-scale-2027-01-02-0140.md`](quad-field-length-scale-2027-01-02-0140.md). Read both
before starting any item in this section.

The field is solved on a mesh about half the output quad edge L, so it resolves
detail the lattice cannot represent. Each such detail becomes a cone or a
cluster. These items attack that at the source. All of them keep M5, so the
no-spiral guarantee is unchanged.

1. **Global isotropic pre-remesh at the quad scale (settings only).** Run
   pre-remesh unaligned, without density grading and to convergence, at edge
   lengths L, 0.7L and 0.5L on fox and anime-girl. The current Tier-9
   configuration resolves to about 0.55L, aligns to a noisy field and stops after
   3 iterations without converging. At L, anime-girl's solve mesh drops to about
   35k faces.
   - Measure:
     - cones and sub-cell clusters;
     - feasibility;
     - spirals;
     - folds and holes;
     - field deviation from the original surface's curvature.
   - This sets an upper bound. If coarsening everywhere does not remove the
     sub-cell clusters, coarsening locally will not either.
   - Follow the settings-only sweep with a faired variant, in which wavelengths
     below about 2 L are smoothed out of the solve mesh. Remeshing alone keeps
     the bumps that the curvature field follows. The reproject stage already
     restores detail from the original input when the pre-remesh ran, so fairing
     costs no output fidelity. Fairing may need a new pre-remesh option.
   - Cost: about half a day of corpus runs, no code for the settings-only sweep.
2. **Cone-driven local remesh loop.** This depends on B1 showing that
   coarsening removes clusters.
   - Solve the field, then find clusters closer than about one L.
   - Remesh those regions isotropically to L, with a margin of 1–2 L and
     grading back to the surrounding density.
   - Re-solve the field, then repeat at most 2–3 times.
   - Detail outside the clusters is kept. Dyntopo already remeshes local
     regions.
   - Watch for cones that migrate to the border of a coarsened patch.
   - Cost: moderate. The cluster census has to become real code. It existed
     only as reverted diagnostics.
3. **Lower curvature alignment inside cluster regions.** This is an alternative
   to B2 that leaves the geometry unchanged.
   - Same-sign cones repel each other in the smoothest-field energy, and the
     alignment term is what holds them together.
   - Lowering its weight locally may spread them without remeshing.
   - Compare against B2 on the same metrics.
   - Cost: small to moderate.
4. **Two-resolution field.** Solve the field on a coarse mesh near L, then
   transfer it to a finer mesh near 0.5L for parametrization.
   - The coarse field fixes the cones, and the fine mesh keeps geometric
     fidelity.
   - The transfer needs projection onto the coarse mesh, field interpolation,
     and feature constraints kept on the fine mesh.
   - A cheaper variant transfers only the cone positions and indices (B7). M3's
     fixed-period Poisson solve already produces the smoothest field for a given
     cone set, so the projection and interpolation steps drop out.
   - Worth building only if B1 shows the principle works but costs too much
     fidelity.
   - Cost: moderate to large.
5. **Down-weight curvature where the principal directions are unreliable.**
   Where |kmin − kmax| is small the principal directions are noise, and the field
   creates cone pairs to follow them (singularity-merging.md, altitude 1).
   Cost: small.
6. **Explain the CAD cone-count gap.** Our fandisk field has about 82 cones,
   against 30 for libigl. Find out whether the field solve or the feature
   constraints cause the gap. Cost: an investigation.
7. **Prescribe the cone set at the lattice scale** (singularity-merging.md,
   altitude 2).
   - Take cone candidates from a solve at scale L (B1), or from B8.
   - Replace every cluster tighter than about 1.5 L with its net index. A net
     index of +1/2 becomes two valence-3 cones placed at least a cell apart,
     because a single +1/2 cone is a valence-2 vertex.
   - Derive the periods for the chosen set with period flips along dual paths,
     then run M3's fixed-period Poisson solve. `cancelSingularityPairs` already
     flips periods this way for opposite-sign pairs, under a `max_sep` gate in
     units of L. Merging same-sign cones and moving a cone are new.
   - After Tier-5, about three quarters of sub-cell clusters carry a net index,
     so they can be merged but not cancelled.
   - Ray 2025 (Figure 22) shows cones that the quantization does not separate
     merging into one vertex at extraction. A net index of +1/2 or more then
     gives a valence-1 or valence-2 vertex, and the paper reports that its
     fairing heuristic makes those worse. Deciding the merge before quantization
     avoids that.
   - Ray also conjectures that fixing the singularity indices makes the quad
     mesh's combinatorial structure unique on a closed surface.
   - Cost: moderate. The cluster census has to become real code (shared with
     B2).
   - It worked if sub-cell clusters drop to zero, and infeasible runs and folds
     fall on fox and anime-girl.
8. **Place cones by map distortion instead of curvature direction** (Corman and
   Crane 2025, section 5.3.2).
   - The method cuts the mesh to a disk, flattens it, and glues edges back in
     order of smallest integrability residual. Edges that close with a
     quarter-turn jump join the cut network, and the cones follow from those
     jumps. A smoothness weight trades cone count against distortion.
   - Scale factors respond to curvature integrated over an area, so small bumps
     should produce few cones. The paper tests no noisy input, so this is a
     hypothesis.
   - The placement knows nothing about L, so B7's spacing rule still applies
     afterwards.
   - Cost: large. It needs F1, and it repeats that solve once per batch of glued
     edges.

## C. Quantization structure

1. **Trim the cut graph and merge seams.**
   - `buildCutGraph` cuts every edge outside a dual spanning tree, which is about
     one cut edge per vertex (anime-girl: 64k cut sides).
   - Bommes 2009 instead trims dangling cut branches that do not end at a cone.
     That leaves only paths between cones plus 2g handle loops, and each path
     between junctions is treated as one seam.
   - GREEDY would then round far fewer translations that are mostly
     independent. It would also stop dislocating regular vertices, which is
     fox seed 5's failure.
   - This is cheaper than elimination. It does not fix the half-cell cone
     placement error.
   - cut_graph.h already carries an XXX note for it.
   - Cost: moderate.
2. **Keep closure elimination available, and revisit it after cone placement
   improves.** It lost the Phase 4 gate on folds, holes and time. Most of its
   error comes from snapping cones to the lattice, and every rounding arm pays
   that cost. If A1 shows GREEDY leaking spirals, elimination's exact closure
   justifies bringing it back. The flag stays off by default.
3. **Place cones near lattice points before rounding.** Cones sitting off the
   lattice cause the measured 0.5-cell gap. One option moves cones in the field
   stage toward positions the lattice can hold. Another chooses cone positions
   jointly with the lattice (C4). Cost: research-level.
4. **QGP-style T-mesh quantization (singularity-merging.md, altitude 3).**
   - This chooses cone positions and merges together with the lattice.
   - It subsumes cancellation, same-sign merges and cone locking.
   - This is the long-term home for these decisions.
   - The Bi-MDF formulation (Heistermann et al. 2023) is the fast variant.
     Prefer it to Coudert-Osmont et al. Our notes find no robustness gain there,
     and Corman and Crane 2025 omit the MAMBO models on which that quantizer
     failed.
   - Before building, run QuadWild's Bi-MDF build on the corpus, and record
     which QuadWild build produced the 20 holes on fox.
   - Cost: large.
5. **Quantize fine, then remove whole poly-chords.**
   - Quantize at several times the target density. Rounding error is then small
     against the map's features. Coudert-Osmont et al. use the same argument to
     certify a valid start: the seamless map scaled by 2ⁿ is grid-preserving for
     large enough n.
   - Reduce to the target by collapsing whole poly-chords. Each collapse that
     passes the usual degeneracy checks leaves a pure quad mesh, so every
     intermediate mesh is valid and every loop stays closed.
   - Choosing how many parallel poly-chords to keep uses the same degrees of
     freedom that QGP assigns to T-mesh loops. It needs no motorcycle graph, and
     vertices stay on the surface.
   - Cones merge when the poly-chords between them are removed, so the reduction
     needs B7's rule for which net indices are legal.
   - Luo et al. 2026 pose a related reduction as one ILP. Their method does not
     fit as published. It targets artist-made quad-dominant meshes, adds
     triangles through partial poly-chord collapse, and uses a CP-SAT solver.
   - Long tangled poly-chords would give uneven density (the locking problem
     Luo et al. describe). Nothing here has measured how severe that is.
   - This depends on A7. Cost: moderate. The tree has no poly-chord code today.

## D. Default decisions pending

1. **Make the cone lattice the default?**
   - Corpus totals, cone lattice on against off:
     - capped holes: 3282 → 810 (about a quarter);
     - pipeline time: about 3× faster;
     - folds: 2030 → 3144;
     - field deviation: 120.1 → 134.1;
     - one more infeasible run.
   - Fold count is the open question. Revisit after A4, and after B1 if it
     changes cone placement.
   - Update, 2027-01-02: the lattice also makes edge loops spiral. Alone, it raises the share of quads
     that one loop crosses twice from 12% to 80% on fandisk and from 16% to 63% on rockerarm. Keep it off
     until that is explained (step 5d of the length-scale plan).
2. **Re-check the remaining stale filtering-tier gates.** Tier 5 (max_sep) and
   Tier 9 (pre-remesh) were re-run on the fixed pipeline. Tiers 6 (boundary
   policy and `cap_odd_holes`), 7 (feature filters) and 8 (retry thresholds and
   presets) were decided on the flipped rotation convention and are not
   re-checked.

## E. Housekeeping

1. Fix the Python bridge's ABI mismatch. python/sculptcore/_capi.py expects
   version 1, while litestl reports 3, so the .pyi stubs cannot be regenerated.
2. Check edge orientation in `interiorEdge`. seamless_internal's corner union
   could join corners of different vertices at a misoriented edge. It has not
   triggered on the corpus.
3. Zero `pole_index` at vertices with a non-interior edge, and resolve the
   float/double tie at ±π/4 between cross_field.cc and seamless_internal.cc
   (cone-lattice plan follow-ups).
4. The dual-extraction plan stays on hold. Ray 2025 says it has no robust
   algorithm yet and gives no proof. Its tests show no holes where QEx and HexEx
   produce them. Revisit the plan if A8 shows that fold rims are the largest
   remaining class.

## F. The seamless map (M4)

M4 integrates a field that is not integrable, and M5's repair ladder deals with
the folds afterwards. These items make the map valid, or nearly valid, before
rounding.

1. **Make the frame field integrable before integrating it** (Corman and Crane
   2025).
   - The method keeps the cross field's cones and re-solves everything else. It
     solves for a rotation per face and two log scale factors per vertex,
     constrained so that the scaled frame is integrable. A Poisson solve then
     recovers the map.
   - The paper states that only the reference field's singularities affect the
     result unless alignment is requested. Directional noise in the cross field
     then stops mattering.
   - Scale factors are exponentials, so the smooth map cannot flip. The discrete
     map can, because the Poisson step fits edge vectors that do not close
     exactly. That error shrinks under refinement.
   - The paper's Figure 20 shows a field with limit cycles producing overlapping
     triangles, which automatic cones (B8) remove. Limit cycles are the
     field-level cause of spiralling iso-lines.
   - The solve is nonconvex. The paper leaves open whether a seamless
     rectangular map exists for a given cone set. It tests CAD models and clean
     organic models up to about 50k triangles, and no noisy input.
   - If flips remain, integrate the near-integrable field with a locally
     injective method (the paper suggests Myles et al. 2014).
   - The quantizer's ARAP untangle and fold-repair tiers exist to repair the
     folds this would prevent, and they dominate quantize time.
   - Build the fixed-cone solve first. The Newton step is a saddle-point system,
     which CHOLMOD's Cholesky does not factor. Eigen's SparseLU is vendored and
     builds on WASM. The native SuiteSparse build holds only CHOLMOD, so UMFPACK
     would mean rebuilding the deps cache.
   - The paper reports about a minute at 50k triangles. The solve should
     therefore run on the B1 solve mesh, which is about 35k faces on anime-girl
     against 140k today.
   - The reference implementation is MATLAB, and the supplement holds the
     pseudocode. One web search on 2026-12-08 found no code release.
   - Cost: large.
   - It worked if A6's fold count on fox and anime-girl drops well below M4's
     with the same cones.
   - A one-size-per-vertex version, tested on 2027-01-01 with
     tools/sdf_field/fit_size.py, cut final folds by 42 to 98% on two sculpts. It
     coarsens the face unless the directions are good. Numbers are in
     documentation/research/learned-cross-field-and-curvature-reconstruction.md § 8.
     The remesher now has it as `fit_density`, with a term that protects detail. Folds fall
     from 331 to 183 on anime-girl and by 12 to 57% on the fox, so this item stays open. See
     documentation/plans/quad-remesh-field-fitted-size.md.
2. **Penner-coordinate seamless map** (Capouellez and Zorin 2024). This is the
   fallback when F1 cannot produce a valid map.
   - It takes only cones and holonomy from the field and solves for a metric, so
     a noisy field cannot fold the result.
   - It changes the triangulation through intrinsic edge flips, which a
     guarantee needs (see "What can be guaranteed").
   - The map follows the field less closely, so alignment needs a later
     optimization that starts from the valid map.
   - Run the authors' code on the corpus before building anything.
   - Cost: large, with heavy numerics.

## Suggested order

1. A1 to A9. These are cheap. A6 and A7 decide which branch in step 3 applies,
   and A1 makes spiral counts trustworthy.
2. B1 with its faired variant, then B7. A cone set the lattice can hold helps
   every branch.
3. Branch on the measurements:
   - Build F1 if A6 still finds most raw seamless folds away from cone pairs
     (the June numbers say it will), or if A7 stays broken at four times the
     density. F2 is its fallback.
   - Prototype C5 if A7 comes back clean, with C4 as the alternative.
4. C1, only if greedy rounding is still in use after step 3.
5. B8, once F1 exists.
6. Defer C2, C3, D1 and D2 until the cone set changes. They tune a stage whose
   input is probably infeasible.

## Papers read for this revision

The PDFs are in documentation/research.

- **Ray, "On Quad Mesh Extraction From Messy Grid Preserving Maps" (arXiv
  2507.15404, 2025).** The dual-extraction plan follows this paper.
  - It extracts from the map shifted by (1/2, 1/2), so iso-curves stay away from
    cones and features. Map noise then appears as two combinatorial operations
    (untangling and saddle lift), which the algorithm inverts.
  - Its data structure cannot represent a chart with several boundaries, which
    is why the paper claims no proof of robustness.
  - It assumes that a valid map exists for the given integers, and notes that
    incoherent integers from the field or the quantizer break that assumption.
- **Luo et al., "Global Discrete Optimization for Quad-Dominant Mesh Reduction"
  (SIGGRAPH 2026; globaldiscreteQuad.pdf).**
  - It simplifies an existing quad-dominant mesh by choosing which edges to keep
    in one ILP, under poly-chord consistency constraints.
  - It splits poly-chords into segments to avoid locking, which introduces
    triangles. The output is quad-dominant, not pure quad.
  - The paper does not remesh a triangle surface, and C5 is the only item in
    this document that draws on it.
- **Corman and Crane, "Rectangular Surface Parameterization" (TOG 44(4), 2025;
  RectangularSurfaceParameterization.pdf).** F1 and B8 describe the method.
  - For meshing it quantizes with Coudert-Osmont et al. and extracts with QEx.
  - It reports about a minute for the parameterization step on 50k triangles.

## Related documents

- [quad-remeshing/index.md](quad-remeshing/index.md)
- [quad-cone-lattice-2026-12-06-1158.md](quad-cone-lattice-2026-12-06-1158.md)
- [quad-closure-elimination-2026-12-07-2330.md](quad-closure-elimination-2026-12-07-2330.md)
- [quad-dual-extraction-2026-12-05-2328.md](quad-dual-extraction-2026-12-05-2328.md)
- [../research/singularity-merging.md](../research/singularity-merging.md)
- [../research/quad-quantization-without-tmesh.md](../research/quad-quantization-without-tmesh.md)
- [quad-remeshing/filtering-tier-9.md](quad-remeshing/filtering-tier-9.md)
