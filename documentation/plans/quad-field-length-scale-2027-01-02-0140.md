# Plan: one length scale for the cross field, kept through the whole field stage

Status: reviewed by three adversarial agents and revised. The full-run table is still missing. Not built. No defaults have changed.
The last section lists what the review changed.

## Goal

Get edge flow close to an artist's from the quad remesher without tuning per mesh: about as
many irregular vertices as an artist's mesh, few folds, edges that follow the form, and edge loops
that close quickly instead of spiraling. The plan builds on
documentation/research/quad-remesh-cone-origins.md.

## Why

Six faults work against each other. Faults 1 and 5 were not known when the research note was
written.

1. **The re-solve after the field solve discards the curvature and the creases.**
   `solvePhaseField` (source/remesh/field/singularity_adjust.cc) keeps the quarter turns between
   faces and solves again for the smoothest angles, with no data term. Curvature, creases,
   boundaries and guide strokes only influence where the cones sit. The whole field can also turn
   freely, because nothing but a `1e-6` diagonal fixes its rotation. `cancelSingularityPairs`
   repeats the same solve.
2. **The curvature pull is weighted per triangle.** Its balance against smoothness depends on the
   input's triangle size. At the default it is 30 to 100 times too strong on sculpts.
3. **Crease pins are absolute.** One noisy edge over 45° fixes the field on both of its faces.
4. **Flat faces are pulled toward a world axis.** The direction says nothing about the shape, so the
   result changes when the model is rotated. The re-solve of fault 1 hides most of this today.
5. **Fold repair can loosen the integer grid.** `stiffenInjectivity`
   (source/remesh/quantize/quantize_ilp_untangle.cc) multiplies face weights by up to `1e4` against
   locks of `1e6`. That allows about 0.01 of slack, and nothing checks the grid afterwards. The run is
   then reported infeasible although its integers are consistent.
6. **Cones land on cell centers** unless `quant_cone_lattice` is on, and the map folds where the
   field turns unless `fit_density` is on. Both switches exist and are off.

## Measurements

Everything here comes from a throwaway copy of the field and fold repair files, linked ahead of the
library. "Agreement" is the area-weighted mean of `cos 4θ` against the artist's edges (1 is aligned,
0 is unrelated), on the two sculpts that have an artist's retopology.

| field | Ace | dragon |
|---|---|---|
| today: after the field solve | 0.72 | 0.70 |
| today: after the re-solve and cancellation | 0.51 | 0.64 |
| length scale 5, no creases, data terms kept, after cancellation | 0.80 | 0.80 |

### Full runs

These are being measured again with the corrected formulation. The table follows in the next revision.

### Flat faces

Each cell gives the irregular vertices, and for the cube and fandisk the mean edge angle from the model's
own axes on planar faces. All runs use length scale 5, soft creases, kept data terms, `fit_density` and
`quant_cone_lattice`, with no curvature sweeps.

| shape | world axis, weight by area | world axis, 1% of that | region direction, weight 1 per face |
|---|---|---|---|
| capped cylinder, 24 segments, 210 and 1900 quads | no mesh, 12 | no mesh, no mesh | 12, 14 |
| capped cylinder, 64 segments, 210 and 1900 quads | no mesh, no mesh | no mesh, no mesh | 36 with 91 folds, 8 |
| cylinder with ringed caps, 210 and 1900 quads | no mesh, 8 | no mesh, no mesh | 8, 8 |
| cube turned 30°, 5400 quads | 11 at 4.0° | 8 at 0.8° | 8 at 0.0° |
| fandisk as supplied, 4000 quads | 34 at 4.4° | 30 at 13.1° | 36 at 8.2° |
| fandisk turned 30° and 20°, 4000 quads | 34 at 19.4° | 30 at 13.1° | 38 at 7.3° |

With one or more curvature sweeps, every solid-capped cylinder returns no mesh in all of these
settings, and with today's defaults too. Smoothing removes the sign that the cap is flat. Testing
flatness on the unsmoothed curvature fixes all of them at 0, 1 and 10 sweeps.

## Formulation

Let `L` be the output quad edge, `ℓ` the length scale in quad edges, and `A` the area of a face.

- **Curved faces:** weight `curvature_weight * r * A / (ℓ L)²`, where `r` is today's averaged anisotropy
  ratio.
- **Sharp edges of length `s`:** weight `crease_weight * s / (ℓ L)` toward the edge direction, on both
  faces, added to the curvature target.
- **Flat faces:** weight 1 per face, as today, toward the direction of the face's planar region. The
  region is the connected set of faces within 1° of one normal. Its direction is the length-weighted
  mean, in 4-fold symmetry, of the border edges whose dihedral angle is over 30°. A region whose mean
  is shorter than 0.3 (a round cap) uses the world axis, as today.
- **Flatness** is decided from the unsmoothed curvature magnitude at the face's corners. The anisotropy
  ratio is rounding noise on a plane and is not used.
- **Open edges, non-manifold edges and guide strokes:** hard. On flat faces the edge pins stay off, as today.
- **Nearly round shapes:** when no face is hard and the area-weighted mean of `r` is below 0.01, all data
  terms are dropped. On a clean sphere that mean is about 0.001 and the directions are noise. With the rule, spheres
  at three densities give 8 cones each. Without it they give 32, 56 and 8.

Smoothness stays at `field_smoothness` per interior edge. Results do not depend on the input's scale,
or on its density when triangles are close to equilateral. The unit weight per edge equals `1/√3`
times the continuous smoothness energy there, so the true screening length is `0.76 ℓ`. The
constant is left out.

Long thin triangles break this. Stretching a mesh by `s` multiplies the screening length by
`√s` along the long direction and divides it by `√s` across. Phase 4 tests for that and names the remedy.

### The re-solve

With the quarter turns fixed, minimize over the face angles `x`

    Σ_edges (x_b − x_a − c_e)² + Σ_faces w_f (1 − cos 4(x_f − t_f)) / 8

where `w_f` is the face's weight times the length of its mean target, divided by `field_smoothness`. The
length matters: where curvature and crease disagree, the mean target is shorter than 1. The second
derivative of the data term is at most `2 w_f`, so each step can solve

    (Lap + W + εI) y = d + W (x − sin 4(x − t) / 4)

and never raise the energy. `ε` stays at `gauge_eps`, because the matrix is singular when every weight is
zero. The matrix is factored once per call, and the start is the current `θ`. The prototype reaches 1e-3 rad
in 6 to 20 steps.

## Phases

### Phase 0: measurement

1. Add these columns to the manifest or tools/remesh_corpus.mjs:
   - quantizer feasibility and residual;
   - loops: the number of quad strips, the longest strip divided by the quad count, and the share of quads that
     one strip crosses twice. `checkIsolineClosure` cannot fail on a closed quad mesh and is skipped when one
     triangle is present, so it does not cover this;
   - area-weighted mean distance from the input to the output;
   - direction error against a reference quad mesh, when the asset names one;
   - agreement of the field with its own targets, after the field solve and after cancellation.
     Components combine by area.
2. `gatherConstraints` writes its result to a TEMP layer `.remesh.f.field_target` (float3), rewritten in full on
   every solve. The agreement columns read it. Nothing else does yet.
3. Run each model at three target counts (97%, 100% and 103%) in place of three seeds. The seed only reaches
   decimation, the pre-remesh and the unconstrained eigen solve, so fandisk is byte-identical across seeds.
4. Add fixtures: the three capped cylinders at two targets, a cube and a fandisk as supplied and rotated, a clean sphere,
   an open mesh, a mesh with several parts, and one organic model at 2000 quads.
5. Add Ace and dragon through a corpus file that is not committed, because their license is not checked.

### Phase 1: output orientation

Every output today faces the opposite way from its input. `walkCells`
(source/remesh/extract/quad_extract_lattice.cc) goes around each cell clockwise.

1. Reverse the vertex order before each `make_face` there. Caps follow their neighbours, and the vote in
   reproject.cc uses input normals, so neither needs a change.
2. Test that the signed volume of the output has the input's sign on a sphere, a torus and a cube.
3. Check the TypeScript host and the Blender addon for code that compensates for the flip. This repository has none.

This comes first because it changes the output. Fandisk at 4000 quads went from 5465 to 4858
faces in a trial, with the same holes, probably from different choices in the cap pass. Find out why
before accepting it, then record the baseline that later gates use.

### Phase 2: fold repair that keeps the grid

1. In `stiffenInjectivity`, raise `lam_seam` and `lam_fix` to `1e8` while face weights are raised, and restore them
   afterwards. `lam_fix` becomes non-const.
2. Accept an iterate only when sides and locked cones are within `integer_tol`, as the seam relaxation
   already does.
3. Correct the comment that says the cap on the weights never breaks the grid.
4. Test: an input whose repair is infeasible today ends feasible.

Gate: no run that was feasible becomes infeasible, and no run ends infeasible because of fold repair. Both
steps together left 59 folds on Ace against 87 with step 2 alone. The dragon showed no difference (35 and 34). Fold counts of earlier infeasible runs were too low, so they are not a baseline.

### Phase 3: keep the data terms in the re-solve

1. `solvePhaseField` runs the iteration above, capped at 20 steps, when a new switch `field_keep_targets` is set.
   The switch lives in `RemeshParams`, `SingularityAdjustParams` and `SingularityCancelParams`, and is off.
2. Store the layer's weight already divided by `field_smoothness`. A mesh has no place for a scalar.
3. In `cancelSingularityPairs`, treat an edge between two hard faces as not crossable. Otherwise the quarter turn
   stays on that edge, the pair comes back, and the round is reverted. With hard creases only 48 of 106
   pairs cancelled on Ace. This remedy is not yet tried.
4. Tests in tests/test_remesh_singularity.cc: a cylinder whose field is turned by 10° returns to the curvature
   directions; crease faces on a rotated cube stay within 4° after the re-solve (today up to 35°); no vertex changes
   its index in `adjustSingularities`; the energy never rises; a planted pair next to a stroke cancels; two runs are
   identical.

Gate: with the switch off, output is byte-identical to Phase 2. The switch must not become a default
without Phase 4, because at today's weights it raises folds on Ace from 473 to 746.

### Phase 4: weights

1. `CrossFieldParams` gains `target_edge_length`, `feature_length` (`ℓ`) and `crease_weight`. `RemeshParams`
   gains `field_feature_length`, default 0, and `crease_weight`, default 1.
2. `feature_length` 0 keeps today's weighting. This stays for callers that have no target length: the
   pre-remesh, the fallbacks in singularity_adjust.cc and seamless_internal.cc, the debug app and most field tests.
3. constraints.cc applies the formulation above when both lengths are positive. The region
   direction and the unsmoothed flatness test apply to the old weighting too, in a separate commit, because they fix
   today's failures on capped cylinders with sweeps.
4. Edge tags for open and non-manifold edges are computed without `use_sharp_features`, and wire edges are ignored.
5. remesh.cc passes `L_quad`. Per-component runs pass the shared length.
6. With painted density, `L_quad` is not the local quad edge. Multiply the area weight by the density and the crease weight
   by its square root. Automatic sizes keep the global length.
7. `curvature_weight` changes meaning when `ℓ` is set: 0.03 then acts like a length of 29 quad edges.
   Document that in documentation/quad-remeshing.md and remesh_params.h.
8. Expose the parameters in bindings.cc, the CLI, the manifest, the corpus runner, the debug app, its script verb and its UI,
   and regenerate the TypeScript and Python types.
9. Tests in tests/test_remesh_field.cc:
   - a stretched rounded cube at three densities gives one cone count, and 95% of faces agree within 2°;
   - scaling the mesh and `L` by 1000 changes nothing;
   - a clean sphere gives 8 cones at three densities;
   - the capped cylinders give a mesh at 0, 1 and 10 sweeps, and a rotated cube gives the same result as an unrotated one;
   - a sphere with noisy edges over 45° gains fewer cones from creases than hard pins give it, on a fixture where hard pins add
     at least ten. At `crease_weight` 1 the prototype still adds 2 to 5 cones on small fixtures, so it does not assert
     an unchanged count;
   - a mesh with 8:1 triangles stays within 5° of its even version. If that fails, weight each edge by
     area over squared distance, as fit_density.cc does, scaled to 1 on equilateral triangles.

### Phase 5: defaults

Each step is its own commit with its own gate, and needs the user's decision.

**5a. `fit_density` and `quant_cone_lattice`.** The `fast` preset stays exempt, because direct rounding ignores the cone
lattice. Gate against the Phase 1 baseline.

**5b. `field_keep_targets`, `field_feature_length` 5 and soft creases.** Gate against 5a.

**5c. Presets and retry.**
1. Drop `field_smoothness = 2` from the presets.
2. Replace the retry rung that doubles `field_smoothness` with one that doubles `field_feature_length`. The rung is coded
   twice in remesh.cc and flagged in remesh_internal.h. Remove the `curvature_smooth` rung if 5b shows that sweeps no
   longer matter.
3. Re-pin the assertions in test_remesh_preset.cc and test_remesh_retry.cc that name the old values.

5b also fails assertions in test_remesh_extract.cc (lines 445 and 538) and test_remesh_quantize.cc (lines 280 to 282
and 725). The first group pins counts and can be re-pinned. Line 280 says a quantization stays feasible, so explain that failure
before changing the test. Phase 2 may already fix it.

Gates for 5a and 5b, as medians over the three target counts, on every model and fixture:

- irregular vertices: 5a and 5b together give at most half of the baseline on organic models, and neither step is worse on
  fandisk and rockerarm;
- folds no higher than the step before, beyond the spread of the three runs;
- share of quads that one strip crosses twice, and longest strip, no higher than the baseline;
- Ace and dragon at most 300 irregular vertices and 8° direction error;
- distance to the input at most 5% higher at equal actual quad count;
- turning error of the fitted sizes (`density_fit_turn_error`) at most 20% higher;
- no infeasible runs, missing meshes, or extra open holes;
- rotated and unrotated models within the spread of the three runs.

### Phase 6: direction hints (separate plan)

Eye, mouth and limb loops need information that is not in the curvature. Guide strokes already reach
the field as hard constraints, and Phase 3 is what makes them survive into the output. A separate
plan covers how strokes are drawn and how a learned field would supply them.

## Out of scope

- Snapping output vertices to creases. Fandisk's distance to its creases does not respond to the field, with or without a
  pre-remesh, so this is a separate fault.

## Risks

- `ℓ = 5` was picked on the two sculpts it is judged on. Fox, anime, fandisk and rockerarm are the held-out check.
- Folds vary by tens between runs whose target differs by 3%.
- On anime, mean distance at creases rose from 5.8 to 19.5 (1e-4 of the model size) with kept data terms. The area is small
  and at the head. The cause is unknown, so look at it before 5b.
- The pre-remesh keeps the old weighting, so its own mesh still follows noise. A later step can pass it a length.

## What the review changed

Three agents with separate briefs (mathematics, buildability, evidence and gates) ran the prototype and
the existing tests. They confirmed the missing data term, the energy, the bound on each step, the screening length, the scale and
density independence, and the reversed output. They changed the following:

- The draft's best runs were infeasible and it did not say so. Phase 2 is new, and the tables were measured again.
- Longer, self-crossing edge loops were not measured at all. They are now a metric and a gate.
- The draft scaled the flat-face pull by area. That loses the mesh on capped cylinders. One reviewer asked for 1% of it and
  another for the full pull. A trial showed that neither works alone, and the region direction with the full pull does.
- One curvature sweep in every preset would have broken capped cylinders. Flatness now uses the unsmoothed curvature.
- A clean sphere got 112 cones, and the draft's check for having constraints would not have caught it.
- Removing the old weighting would have left about a dozen callers without a definition. It stays.
- Seeds were replaced by target counts, and the five defaults were split into three steps.
- The fandisk and rockerarm baselines used a pre-remesh that the corpus does not. They were measured again.
- Several tests could not fail or could not pass and were replaced.
