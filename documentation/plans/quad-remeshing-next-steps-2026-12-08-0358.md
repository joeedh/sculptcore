# Quad remesher: possible next steps (2026-12-08)

This document lists candidate next steps for the quad remesher after the
rotation-sense fix, the cone-lattice and closure-elimination work, and the Tier-5
and Tier-9 re-runs. It is a menu for choosing what to do next. It is not an
approved plan. Each item gives the evidence behind it, a rough cost, and what
would show whether it worked.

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

## Constraint: no spiraling edge loops

The pipeline promises output with no spiraling iso-lines, and integer
quantization in M5 is what provides it. Any step below has to keep that
guarantee. That rules out replacing the pipeline with Instant Meshes or
QuadriFlow, which do not enforce global integer closure.

Greedy rounding enforces closure as a soft penalty, so an infeasible run can leak
spirals. Closure elimination (`quant_eliminate`) is the only rounding arm whose
closure was exact on every run.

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

## B. Fewer cones, or cones spaced at least a cell apart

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
   - Cost: about half a day of corpus runs, no code.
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
   - Cost: large.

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
4. The dual-extraction plan stays on hold. Revisit it only if fold rims become
   the largest defect class.

## Suggested order

1. A1 to A5. These are cheap and make every later comparison trustworthy.
2. B1 and C1 in parallel. B1 tests whether cone spacing at the source fixes
   the messy characters. C1 removes the regular-vertex failure class and
   speeds up quantization.
3. Depending on B1, either B2/B3, or C3/C4.
4. D1 once the fold question is settled.

## Related documents

- [quad-remeshing/index.md](quad-remeshing/index.md)
- [quad-cone-lattice-2026-12-06-1158.md](quad-cone-lattice-2026-12-06-1158.md)
- [quad-closure-elimination-2026-12-07-2330.md](quad-closure-elimination-2026-12-07-2330.md)
- [../research/singularity-merging.md](../research/singularity-merging.md)
- [quad-remeshing/filtering-tier-9.md](quad-remeshing/filtering-tier-9.md)
