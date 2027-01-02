# Plan: one length scale for the cross field, kept through the whole field stage

Status: reviewed by three adversarial agents, then revised again after the full runs. Phases 0 to 2
are built and the rest is not. No defaults have changed. The full runs changed two parts of the plan: the fold repair fix (Phase 2), and the cone
lattice, which now stays off (Phase 5). The last two sections list what changed.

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
6. **The map folds where the field turns** unless `fit_density` is on. The switch exists and is off.

Cones also land on cell centers unless `quant_cone_lattice` is on, which adds irregular vertices. That
switch is not part of this plan, because it makes edge loops spiral. See the full runs below.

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

Each cell is the median of three target counts (97%, 100% and 103%). Anime and Ace at 2000 quads have one
run each, and so do the two single-switch rows on Ace and the dragon. "New field" is the formulation below with length
scale 5, soft creases, kept data terms and 3 curvature sweeps. Every row except "today" uses the fold
repair of Phase 2.

- "Crossed twice" is the share of quads that one strip crosses twice. "Longest" is the longest strip
  divided by the quad count. Both measure spiraling. The artists' meshes score 0.6% and 0.09 on Ace, and 0.7% and 0.12 on
  the dragon.
- "Distance" is the mean distance from input to output, in units of 1e-4 of the model size.

| model | setup | quads | irregular | folds | valid grid | crossed twice | longest | distance |
|---|---|---|---|---|---|---|---|---|
| Ace | today | 28433 | 1092 | 152 | 3/3 | 4.6% | 0.16 | 1.77 |
| | `fit_density` only | 30484 | 1042 | 8 | 1/1 | 4.1% | 0.12 | 1.79 |
| | lattice only | 22000 | 812 | 433 | 1/1 | 10.1% | 0.25 | 2.03 |
| | new field, `fit_density` | 26031 | 328 | 7 | 3/3 | 8.0% | 0.38 | 1.85 |
| | new field, `fit_density`, lattice | 22967 | 237 | 43 | 3/3 | 9.1% | 0.36 | 1.96 |
| dragon | today | 20060 | 891 | 244 | 3/3 | 4.7% | 0.14 | 1.91 |
| | `fit_density` only | 22977 | 801 | 8 | 1/1 | 4.4% | 0.15 | 1.88 |
| | lattice only | 16956 | 720 | 523 | 1/1 | 9.2% | 0.27 | 2.08 |
| | new field, `fit_density` | 20481 | 301 | 9 | 3/3 | 3.5% | 0.20 | 1.92 |
| | new field, `fit_density`, lattice | 17637 | 161 | 17 | 3/3 | 9.1% | 0.39 | 2.07 |
| fox | today | 18037 | 1223 | 48 | 2/3 | 5.0% | 0.17 | 4.11 |
| | new field, `fit_density` | 16485 | 432 | 26 | 3/3 | 6.4% | 0.25 | 4.43 |
| | new field, `fit_density`, lattice | 14723 | 293 | 59 | 2/3 | 16.2% | 0.43 | 4.96 |
| anime | today | 18115 | 968 | 331 | 1/1 | 6.7% | 0.22 | 2.30 |
| | new field, `fit_density` | 16908 | 323 | 158 | 1/1 | 3.2% | 0.18 | 2.35 |
| | new field, `fit_density`, lattice | 14739 | 242 | 243 | 1/1 | 13.7% | 0.43 | 2.54 |
| fandisk | today | 17200 | 143 | 0 | 3/3 | 12.3% | 0.36 | 3.72 |
| | `fit_density` only | 17068 | 177 | 0 | 3/3 | 12.8% | 0.51 | 3.68 |
| | lattice only | 14570 | 82 | 0 | 3/3 | 79.6% | 1.78 | 4.01 |
| | new field, `fit_density` | 15294 | 58 | 0 | 3/3 | 18.2% | 0.72 | 3.98 |
| | new field, `fit_density`, lattice | 14546 | 38 | 0 | 3/3 | 70.2% | 1.67 | 4.13 |
| rockerarm | today | 18166 | 170 | 4 | 3/3 | 15.8% | 0.54 | 3.41 |
| | `fit_density` only | 20762 | 171 | 0 | 3/3 | 11.1% | 0.48 | 3.31 |
| | lattice only | 14086 | 91 | 4 | 3/3 | 63.4% | 1.58 | 3.71 |
| | new field, `fit_density` | 16009 | 97 | 0 | 3/3 | 12.6% | 0.48 | 3.62 |
| | new field, `fit_density`, lattice | 14770 | 44 | 0 | 3/3 | 81.9% | 1.82 | 3.78 |
| Ace at 2000 quads | today | 2513 | 253 | 400 | 1/1 | 15.9% | 0.42 | 12.62 |
| | new field, `fit_density` | 2080 | 157 | 56 | 1/1 | 14.0% | 0.60 | 12.10 |
| | new field, `fit_density`, lattice | 1932 | 172 | 530 | 0/1 | 18.2% | 0.56 | 13.60 |

Direction error against the artist, as the median angle and share of area over 20°:

| model | today | new field, `fit_density` |
|---|---|---|
| Ace | 11.9°, 17% to 18% | 6.8°, 9% |
| dragon | 14.0°, 23% to 25% | 6.9°, 8% |
| Ace at 2000 quads | 15.4°, 38% | 9.4°, 14% |

What the runs show:

- The cone lattice causes most of the spiraling. It raises the share of quads crossed twice in every model where it was
  tested alone. A smaller number of irregular vertices does not explain it: the new field without the lattice has
  far fewer than the lattice alone on Ace and the dragon, and spirals less. The mechanism is not known.
- The new field with `fit_density` and no lattice is the best setup measured. Irregular vertices drop by 43% to 70%
  at the full targets, direction error roughly halves on the two sculpts that can be scored, and all 17 runs have a valid grid.
- At the full targets the lattice removes another 25% to 55% of the irregular vertices. Getting that without the
  spirals is a separate investigation (Phase 5d).
- Three runs are the least that separates these numbers from chance. Fandisk with today's defaults ranges from
  8.7% to 27.2% crossed twice, and rockerarm with the new field and no lattice from 9.6% to 32.2%.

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

The table used the lattice, so the last column was repeated without it at 0, 1, 3 and 10 sweeps. Every shape gives a mesh
with at most 2 folds, and the cube keeps 8 irregular vertices within 0.2° of its axes. Without the
lattice the caps carry more irregular vertices (6 to 26), and fandisk 53 to 65.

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

Status: built. The agreement columns show fault 1 directly. On Ace the field agrees with its targets at 0.95 after
the field solve and at 0.54 after cancellation; on the fox the values are 0.91 and 0.35. The distance column reads
about half of what earlier tables in this plan show (0.85e-4 against 1.77e-4 on Ace). Those tables measured the
distance to sample points on the output, and this column measures it to the surface.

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

Status: built. The face-count change on fandisk comes only from the cap pass. With `--cap-odd 0` the old and new
outputs have the same 3923 quads in reverse order. An odd rim is closed by splitting the whole quad strip between
it and another odd rim, which adds one quad per quad of the strip. The pass takes the first rim edge it finds, and
the new winding changes the edge order, so it splits other strips. Both outputs have 113 irregular vertices, 24 paired
rims and no open rim. Choosing the shortest strip would remove this dependence, and is not part of this phase.

The LiteMesh host in faber-leaf takes the output as it is, and the Blender addon does not call the quad remesher. Neither
compensates for the flip.

### Phase 2: fold repair that keeps the grid

1. In `stiffenInjectivity`, lower the cap on face weights from `1e4` to `1e2`. The locks stay at `1e6`.
2. Accept an iterate only when every value is finite and the sides and locked cones are within `integer_tol`, as
   the seam relaxation already does for the grid.
3. Treat a non-finite solution as a failed solve everywhere in the quantizer. Today `quantize_feasible` is
   true, `parametrization_folds` is 0 and `min_jacobian` is written as `-nan`, which is not valid JSON.
4. Correct the comment that says the cap on the weights never breaks the grid.
5. Test: an input whose repair is infeasible today ends feasible, and a solution with a NaN is reported as failed.

An earlier version of this phase raised the locks to `1e8`. That makes the matrix indefinite in floating point
on fox: four of six runs returned NaN and no mesh, while the manifest reported a valid grid and no folds.
The alternatives were compared on five runs with the new field and the lattice, all with the check of step 2:

| repair | fox, three targets | Ace | dragon |
|---|---|---|---|
| check only | 103, 75, 61 | 43 | 19 |
| check, locks at `1e7` | 103, 81, 64 | 44 | 19 |
| check, weights capped at `1e2` | 103, 59, 40 | 43 | 11 |

The first fox run ends infeasible in all three rows. Rounding leaves a residual of 0.35 there before repair
starts. Two other runs with the lattice fail the same way, and none without it does. The fox run that is infeasible
with today's defaults has a residual of 0.016, which fits the loosened grid of fault 5 instead.

Gate: no run that was feasible becomes infeasible, no run ends infeasible because of fold repair, and no run
contains a non-finite value. Fold counts of earlier infeasible runs were too low, so they are not a baseline.

Status: built, and the gate passes. Over 63 runs (21 assets at three targets, default settings) 62 were feasible before
and all 63 are now. No manifest contains a non-finite value. The fox run with a residual of 0.016 ends at 7e-6. It
reports 55 folds where it used to report 32, because the old count came from a loosened grid. In the other runs
the fold count is unchanged or lower. Ace at 97% goes from 229 to 66, and fox-2k at 97% and 103% from 135 to 70 and
115 to 60.

The tests cover the grid check with a noisy sphere whose repair used to end infeasible at a tolerance of 1e-5, and the
non-finite check with a NaN vertex position. No synthetic input was found that needs the lower cap, so only the
corpus shows its effect.

Baseline for later gates, as medians over 97%, 100% and 103% of the target:

| asset | quads | irregular | crossed twice | longest strip | agreement, solve | agreement, final | folds | holes |
|---|---|---|---|---|---|---|---|---|
| anime-girl | 17141 | 1029 | 5.6% | 14% | 0.96 | 0.54 | 355 | 8 |
| anime-girl-manifold | 18188 | 1017 | 6.0% | 18% | 0.96 | 0.48 | 155 | 1 |
| fandisk | 17171 | 160 | 11.8% | 42% | 0.97 | 0.74 | 0 | 0 |
| fandisk-rotated | 16744 | 200 | 11.0% | 43% | 0.94 | 0.60 | 2 | 0 |
| fox | 17966 | 1213 | 5.3% | 17% | 0.91 | 0.30 | 55 | 2 |
| fox-2k | 2240 | 410 | 13.1% | 33% | 0.90 | 0.16 | 70 | 1 |
| rockerarm | 17745 | 161 | 20.1% | 51% | 0.96 | 0.77 | 4 | 0 |
| ace | 27782 | 1072 | 4.1% | 11% | 0.95 | 0.55 | 139 | 8 |
| dragon | 20160 | 864 | 4.5% | 12% | 0.96 | 0.45 | 244 | 4 |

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

Status: built. With the switch off, 42 of 42 runs are byte-identical to Phase 2. An edge between two hard faces is not
crossable, and the planted pair next to a stroke cancels. The pull is stored in its own layer, `.remesh.f.field_pull`,
so the agreement numbers keep their meaning.

With the switch on alone, the final agreement with the targets rises (fandisk 0.74 to 0.95, rockerarm 0.77 to 0.95), but
fox-2k goes from 70 to 1224 folds and from 410 to 1092 irregular vertices. This confirms that it needs Phase 4.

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

Status: built, in two commits.

**The first commit changes default results.** It holds the region direction and the unsmoothed flatness test. Capped
cylinders at 1 and 10 sweeps used to fail in 6 of 12 runs, and now all 18 runs at 0, 1 and 10 sweeps give a mesh.
Medians against the baseline above:

- Irregular vertices fall on fandisk (160 to 57), fandisk-rotated (200 to 67) and open-sheet (54 to 0), and rise
  on rockerarm (161 to 197). The sculpts change by less than 9%.
- Quads crossed twice fall on rockerarm (20% to 10%), and rise on fandisk (12% to 26%), parts (22% to 34%) and the
  ringed cylinder at 210 quads (21% to 34%). The three fandisk runs range from 12% to 56%.
- Folds on fox-2k go from 70 to 106, inside the range of its baseline runs (60 to 170).
- One of three fox runs (97% of the target) has no valid grid, where the baseline had three of three. Its residual of 0.35 is there
  before fold repair starts, so Phase 2 does not cover it. Eight more targets between 95% and 105% are
  all valid, before and after the change. One miss in 11 is too few to tell a regression from chance.

**The second commit adds the weights**, behind `field_feature_length`. With it at 0, 42 of 42 runs are byte-identical to
the first commit. Differences from the steps above:

- The 8:1 test failed with one weight per edge: one of the two stretched meshes had 16 extra cones, and only 53% of its area was
  within 5°. Area over squared distance gave 8 cones and 77%. Edge length over the distance between face centres,
  measured across the edge, gives none and 95%, so that is the weight used. The re-solves use it too.
- A flat or creased face also marks a shape as not round. Otherwise a cube would count as round and lose its directions.
- On a clean sphere the field has 8 cones, but the output shows 4 to 6 irregular vertices, because the other cones
  become triangles. `irregular_interior_verts` does not count triangles. The corpus models have about 40 at most, and the
  new setup lowers the count or leaves it level.

Measured with `field_feature_length` 5, `field_keep_targets` and `fit_density` on, and the lattice off. Medians over
97%, 100% and 103% of the target, against the baseline above:

| asset | quads | irregular | crossed twice | longest strip | agreement, final | folds | holes | distance |
|---|---|---|---|---|---|---|---|---|
| anime-girl | 17826 | 1029 to 328 | 5.6% to 5.7% | 14% to 28% | 0.54 to 0.62 | 355 to 179 | 8 to 3 | -4% |
| anime-girl-manifold | 16752 | 1017 to 330 | 6.0% to 4.1% | 18% to 22% | 0.48 to 0.62 | 155 to 49 | 1 | +3% |
| fandisk | 15611 | 160 to 63 | 11.8% to 9.0% | 42% to 31% | 0.74 to 0.99 | 0 | 0 | +9% |
| fandisk-rotated | 15628 | 200 to 59 | 11.0% to 14.7% | 43% to 63% | 0.60 to 0.99 | 2 to 0 | 0 | +1% |
| fox | 17965 | 1213 to 481 | 5.3% to 6.3% | 17% to 14% | 0.30 to 0.46 | 55 to 23 | 2 to 1 | +4% |
| fox-2k | 2296 | 410 to 263 | 13.1% to 15.7% | 33% to 37% | 0.16 to 0.36 | 70 to 155 | 1 | -5% |
| rockerarm | 16807 | 161 to 98 | 20.1% to 22.0% | 51% to 84% | 0.77 to 0.91 | 4 to 0 | 0 | +12% |
| ace | 25436 | 1072 to 301 | 4.1% to 3.6% | 11% to 19% | 0.55 to 0.78 | 139 to 15 | 8 to 5 | +8% |
| dragon | 19621 | 864 to 281 | 4.5% to 4.2% | 12% to 24% | 0.45 to 0.76 | 244 to 9 | 4 to 2 | -4% |

All 63 runs have a valid grid. The mean direction error against the artist falls from 11.9° to 7.2° on Ace and from 14.2° to
7.0° on the dragon, and the share of area over 20° from 18% to 10% and from 25% to 8%. The distances are not adjusted for
the quad count, which is lower on most of these models.

What this leaves for Phase 5:

- The longest strip grows on seven of the nine models, most on rockerarm and the dragon.
- Folds double on fox-2k.
- Capped cylinders gain irregular vertices (4 to 20 in the worst case), while their quads crossed twice fall.
- The clean sphere goes from 9% to 22% crossed twice. Its smoothest field can put the cones anywhere.
- Ace is at 301 irregular vertices, against a limit of 300.

### Phase 5: defaults

Each step is its own commit with its own gate, and needs the user's decision.

**5a. `fit_density`.** Gate against the baseline after Phase 2, which changes fold repair.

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

**5d. `quant_cone_lattice`, only after an investigation.** It stays off until its spirals are explained. Start from fandisk,
which runs in 5 seconds and goes from 12% to 80% of quads crossed twice with the lattice alone. Compare the
strips that close with the lattice off and wind with it on, and check whether rounding cones to corners leaves small integer offsets
between opposite sides of a region. If those offsets are the cause, penalize them in the rounding. Gate
against 5b with the same list. The `fast` preset stays exempt, because direct rounding ignores the lattice.

The investigation is done. Its results are in § "Why strips get long" below. It led to a different switch,
`quant_lattice_round` with `quant_ring_stretch`, which is off by default and would replace `quant_cone_lattice` here.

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

The prototype of 5b without the lattice does not pass all of these yet:

- The longest strip is higher than the baseline on every model except anime and rockerarm. The worst are Ace (0.38
  against 0.16) and fandisk (0.72 against 0.36).
- Quads crossed twice are higher on Ace (8.0% against 4.6%), fox (6.4% against 5.0%) and fandisk (18.2% against 12.3%).
  Fandisk is within the spread of its baseline runs.
- Ace has 328 irregular vertices and the dragon 301, against a limit of 300. That limit was set from runs with the lattice.
- The turning error of the fitted sizes roughly doubles on anime (0.036 to 0.075) and rises by half on fandisk
  (0.014 to 0.022). It falls by a third on Ace and the dragon.
- Ace at 2000 quads has 14 inverted faces against 8, and 2 open holes against 1.
- `fit_density` alone has more irregular vertices on fandisk (177 against 143), so 5a fails there. It was not run
  alone on fox or anime.

Distance passes if it scales with the inverse of the quad count, as the baseline runs roughly do. Phases 0 to 4
change no default, so these misses do not block them.

### Phase 6: direction hints (separate plan)

Eye, mouth and limb loops need information that is not in the curvature. Guide strokes already reach
the field as hard constraints, and Phase 3 is what makes them survive into the output. A separate
plan covers how strokes are drawn and how a learned field would supply them.

## Why strips get long

The investigation followed grid lines over each map until they came back near their start. On an artist mesh most of
them close into a ring. With `field_feature_length 5`, `field_keep_targets` and `fit_density` most of them land a few
quads beside their start, and the strip goes round again. The share that closes is 0.92 on the artist's Ace mesh and 0.86 on the
artist's dragon, against 0.30 and 0.26 for the remesher.

Before rounding, about half of Ace's returning lines miss by less than half a quad, so rounding could close them.
It does not, because it places one cone at a time and no step looks at a whole line. Offsets between neighboring irregular vertices
are not the cause. Part of the gap comes from the directions: with the artist's own directions
the rounding closes 0.62 on Ace and 0.71 on the dragon.

Two switches came out of this, both off by default:

- `quant_lattice_round` rounds all free integers of the elimination mode together (quantize_ilp_lattice.cc). The map's energy is a
  quadratic in 300 to 600 integers, and a lattice reduction makes those nearly independent before rounding. Rockerarm's rounding
  energy drops from 289 with cone-by-cone rounding of the same problem to 11. Alone, it makes strips longer.
- `quant_ring_stretch` adds the rings (quantize_ilp_rings.cc traces them). A line's miss is an exact integer combination of the
  free integers. It is held at zero if that costs less than the allowed stretch. 0.12 worked best of 0.06, 0.12, 0.25 and 0.4.

Rounding everything together forces each cone onto a lattice point, and the first version merged cones less than a quad apart. Fox went from
37 to 434 folds and lost a third of its quads. Pairs of cones within 3 quads that merge or swap sides are now
held apart, also as exact relations, and the best of several rounds is kept.

Medians over the three target counts, the three options above without and with `quant_lattice_round` and
`quant_ring_stretch 0.12`:

| Model | Irregular | Lines that close | Crossed twice | Longest strip | Folds |
|---|---|---|---|---|---|
| Ace | 301 → 196 | 0.30 → 0.63 | 3.6% → 6.1% | 0.19 → 0.35 | 15 → 15 |
| Dragon | 281 → 166 | 0.26 → 0.67 | 4.2% → 4.2% | 0.24 → 0.28 | 9 → 6 |
| Fox | 481 → 361 | 0.17 → 0.31 | 6.3% → 13.5% | 0.15 → 0.46 | 23 → 39 |
| Anime girl | 328 → 244 | 0.48 → 0.58 | 5.7% → 6.2% | 0.28 → 0.40 | 179 → 211 |
| Anime girl, manifold | 330 → 248 | 0.64 → 0.59 | 4.1% → 9.5% | 0.22 → 0.54 | 49 → 125 |
| Rockerarm | 98 → 46 | 0.13 → 0.60 | 22% → 24% | 0.84 → 0.90 | 0 → 0 |
| Fandisk | 63 → 38 | 0.00 → 0.39 | 9% → 41% | 0.31 → 1.24 | 0 → 1 |
| Parts | 32 → 24 | 0.35 → 0.77 | 37% → 12% | 0.62 → 0.50 | 0 → 0 |
| Simple closed | 23 → 29 | 0.30 → 0.63 | 18% → 7% | 0.80 → 0.47 | 3 → 3 |
| Sphere | 4 → 8 | 0.01 → 0.20 | 22% → 46% | 0.78 → 1.28 | 0 → 0 |

The output has 0 to 4 faces that are not quads, where it had up to 21, and the quad count lands within 4% of the target on all but
the simple shapes. Cylinders improve on every number. The artist meshes have a longest strip of 0.09 (Ace) and 0.12 (dragon).
Mean distance to the input rises by 7 to 17%, part of which comes from the lower quad count.

Conclusions for Phase 5:

- The switches are not ready to be defaults. Fandisk, the sphere, fox and the manifold anime girl fail the gates above on
  crossed-twice share or folds.
- On Ace and the dragon, the single strips that wound around a whole leg or forearm are gone from the pictures.
- More lines close, but the strips that still wind are longer, because fewer irregular vertices stop them. Fandisk's lines miss by 3 to 8 quads before
  rounding, so its winding is in the directions, and a higher ring stretch does not remove it.
- The next step for strips is therefore in the field: choose directions whose lines return to their start.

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

## What the full runs changed

- The lock increase in fold repair was wrong. It had been tried on Ace, the dragon and one fox target,
  and it failed on other fox targets. Phase 2 now caps the weights instead.
- The draft turned on `quant_cone_lattice` together with `fit_density`. Running each switch alone
  showed that the lattice makes the loops spiral, so it is now a separate step with an investigation first.
- NaN output that is reported as success is a new fault, fixed in Phase 2.
