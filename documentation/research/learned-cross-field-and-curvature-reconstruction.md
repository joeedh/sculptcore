# Learned cross fields and curvature-domain reconstruction

Written 2026-12-24 from a design discussion. Nothing described here has been built.
Timings, parameter counts and memory figures are estimates.

The discussion covered four questions:

1. What a cross field can say about curvature.
2. Whether an edited curvature field can be solved back into vertex positions.
3. How to get a trustworthy field on messy meshes that carry no user constraints.
4. What a learned field predictor would look like.

Related notes:

- [quad-remeshing-filtering](quad-remeshing-filtering.md)
- [singularity-merging](singularity-merging.md)
- [curve-network-quad-meshing](curve-network-quad-meshing.md), an interactive tool that
  fills a user-drawn curve network with quads and needs no cross field

## 1. Curvature and cross fields

- A cross is a direction modulo 90°, usually stored as `c = r·e^(4iθ)`.
- It cannot tell the maximum-curvature direction from the minimum one, which are 90°
  apart.
- The length `r` can hold one scalar. Smoothing distorts that scalar, especially near
  singularities.
- The curvature tensor holds everything. It splits into the mean curvature
  `H = (k1+k2)/2` and a line field `d = (k1−k2)/2 · e^(2iθ)`. The cross direction comes
  from `d²`.
- The line field cannot replace the cross field, because a line field has no ±¼
  singularities.

For quads sized separately in each direction:

- Solve the 4-RoSy field as today, so that it decides the topology.
- Keep the curvature tensor `S` beside it.
- Comb the field into `u` and `v` branches on the cut mesh, sample `uᵀSu` and `vᵀSv`,
  and size each direction from its own value. The sizes swap across cuts with an odd
  quarter-turn.
- A frame field or PolyVector field (Panozzo et al. 2014, Diamanti et al. 2014) is the
  established alternative.

Today source/remesh/field/constraints.cc uses curvature as a soft direction constraint
weighted by anisotropy, and density.cc turns curvature magnitude into one size for both
directions.

## 2. Solving positions from an edited field

The goal is to compute the field, analyze and smooth it, subdivide to add detail, then
solve for positions that produce the edited field.

### Limits

- A cross field alone does not determine a shape. The solve also needs both curvature
  magnitudes and the edge lengths.
- An edited field usually matches no real surface, because smoothing breaks the
  Gauss–Codazzi compatibility conditions. The solve is therefore least squares.
- Changing Gaussian curvature requires lengths to change, so the length terms must be
  soft.

### Pipeline

1. Compute the tensor and cross field (curvature.cc, cross_field.cc).
2. Smooth and edit the tensor. The current smoothing averages 3×3 world-space tensors,
   which should become parallel transport between tangent planes.
3. Subdivide and interpolate the change in the tensor onto the new mesh.
4. Solve from the subdivided positions with three term types: a target dihedral angle
   per edge, a soft target length per edge and a weak anchor.

### Target the change in the field

- Set each edge's target to its current dihedral angle plus the angle implied by
  `S_new − S_old`, measured across the edge.
- An unedited field then reproduces the mesh exactly, and the solve never has to invert
  the vertex curvature estimator.
- The raw tensor in curvature.cc has its principal directions swapped. The code corrects
  this only after the eigendecomposition.

### Solver and first test

- `litestl::solve` already does Gauss–Newton over residual terms.
- Fröhlich and Botsch (2011) solve a similar length-and-angle problem for deformation.
- Wang, Liu and Tong (2012) give a linear alternative that reconstructs frames first and
  positions second.
- The main risk is slow convergence on dense meshes. Solving coarse to fine should help.
- First test: change a cylinder's target curvature and check the solved radius.

## 3. Messy meshes without user constraints

Resampling densely and low-pass filtering assumes that small features are noise. A
finger is small and meaningful, and a broad lumpy patch can be large and meaningless.
The problem is better framed as choosing which curvature evidence to trust. A field
needs only a sparse set of trustworthy constraints, and smoothness fills in the rest.

The current weighting works against this. It takes curvature from the 1-ring and weights
it by anisotropy, but a random dent is also strongly anisotropic.

Candidate trust tests:

- **Persistence across scales.** Estimate the tensor at several radii and trust points
  whose direction holds over a range of them. MIQ (Bommes et al. 2009) selects
  constraints roughly this way.
- **Continuity along the direction.** Trace ridge curves and constrain only along long
  ones.
- **Agreement with the whole field.** Solve, down-weight constraints that fight the
  result and solve again. Start with strong smoothness.
- **Volume shape.** Quads on a limb should run along and around the limb's axis, which
  surface noise barely affects. Local thickness also suggests an analysis radius.

Persistence is the cheapest to inspect. Color the fox and anime-girl meshes by how stable
their directions are across scales, and see whether the stable regions trace the limbs
and main forms.

Remeshing alone may not need the solve in section 2. The trusted constraints steer the
field, and the output is still projected onto the original surface. Meshes with heavy
geometric noise are the exception (section 10).

Two problems remain whatever the field quality:

- Intent such as edge loops around eyes and mouths is not reliably present in curvature.
- The cut-graph sweep found that with `cone_lattice` off (the default) about half the
  cones sit more than 0.25 cell off the integer lattice.

## 4. Learned field predictor

The network acts as the trust estimator. It predicts a direction and a confidence, and
the existing solver handles global consistency and singularity placement.

### Output

- Two numbers per sample point: `z = (cos 4θ, sin 4θ)`, with `θ` measured from the
  patch's x-axis.
- Train with squared error. The best prediction under that loss is the mean over
  plausible answers, so the length of `z` falls from 1 toward 0 as they disagree. The
  calibration of a trained network still has to be measured.
- The direction and length map onto the soft `FaceConstraint` in constraints.cc after
  converting to the face frame.
- Quad size is a natural later output. Section 10 proposes two more: a clean normal and
  a line direction with a strength.

### Patches

- A few thousand sample points per mesh, denser where the mesh is thin or finely
  detailed. They are not tied to vertices.
- Each patch is a fixed-radius disk measured along the surface, resampled to a 32×32
  grid, at three radii.
- The input is normals, height and a valid mask relative to the patch.
- Vertex rings are unsuitable as input, because they depend on the tessellation and let
  the network learn it.
- Cap the radius by local thickness, or a patch wraps around a finger and overlaps
  itself.
- Do not orient patches by principal direction, which reintroduces the noise. Use random
  rotations in training, or gauge-equivariant convolutions.

### Architecture

The network has two stages.

1. **Encoder.** A CNN runs on each patch independently and returns a 256-number token.
2. **Transformer.** Attention runs over all tokens of one mesh and outputs `z` for each.

At 5,000 tokens full attention is 25 million pairs, so no octree is needed. An octree
(as in OctFormer) becomes relevant with far more samples.

Each token describes its patch relative to an arbitrary x-axis, so attention needs the
relative pose of every pair:

- the position of patch `j` in patch `i`'s frame
- the rotation of `j`'s axes relative to `i`'s
- the distance along the surface, so that neighboring fingers look far apart

AlphaFold's invariant point attention handles a similar problem.

### Size

| Part | Shape | Parameters |
|---|---|---|
| Input | 32×32 grid, 15 channels | |
| Encoder | 4 stages of two 3×3 layers: 32, 64, 128, 256 channels | 1.18 M |
| Encoder output | global pooling to a 256-number token | |
| Temporary head | 256 → 128 → 2, used for pretraining | 0.03 M |
| Transformer | 4 layers, width 256, feed-forward 1024 | about 3.2 M |

The total is 4 to 5 million parameters. The encoder alone with its head is about 1.2
million (5 MB as 32-bit floats), and halving its channel counts gives about 0.3 million.
The right size has to be found by experiment.

### Evaluation time

For 5,000 samples:

| Step | 8-core CPU | Mid-range desktop GPU |
|---|---|---|
| Encoder | 1–3 s | 0.1–0.3 s |
| Patch extraction (CPU) | 2–15 s | 2–15 s |

- Each patch costs about 60 million multiply-adds in the encoder.
- Patches run in batches. A batch of 256 takes about 16 MB of input and a few hundred MB
  of working memory.
- The transformer adds roughly 60 billion multiply-adds per mesh, well under the
  encoder's 300 billion. Its per-pair pose terms need care with memory.
- The table excludes the transformer and the surface distances between samples.

Patch extraction options:

- **Local log maps** grown with a Dijkstra-style walk (Schmidt's discrete exponential
  map), on coarser meshes for the larger radii.
- **Projected height fields**, cast from a tangent-plane grid against the spatial tree.
  They are faster, but can hit a neighboring finger and distort on curved areas.
- The vector heat method (Sharp et al. 2019) needs a back-substitution per sample, which
  is likely too slow on dense meshes.

Training and inference must share the extraction code.

## 5. Training data

Take clean artist quad meshes, read the target field from their edges and damage the
input.

1. Catmull-Clark subdivide a few levels and use the smooth result as the reference.
2. Retessellate with collapses, flips and tangential jitter, with no seams protected.
3. Save each vertex's position as an attribute.
4. Add noise and sculpted detail with sculptcore brushes.
5. For each sample, project the saved position onto the reference and read the quad
   directions there.

Notes:

- The damaged mesh does not need to store the field. The saved position is enough, and
  it survives further dyntopo well enough for a closest-point lookup.
- Casting rays back from the damaged surface is less safe, because a ray can hit the
  wrong finger or miss where noise folds over.
- Mask samples where the damaged surface has strayed from the reference by more than a
  set fraction of the patch radius. Those labels describe features the input no longer
  shows.

Label leaks to prevent:

- **Seams along the quad layout.** Dyntopo would preserve the edges that give the answer.
- **Facets.** Creases between the artist's quads run along the answer. Subdivision
  removes them.
- **Old edges.** Splitting alone leaves the original edges as straight chains.

A run with the layout deliberately preserved is a useful pipeline check. If the network
cannot recover the field from it, the pipeline has a bug.

Hold out whole models for validation. Millions of patches from a few hundred meshes are
highly correlated, and the number of distinct meshes is likely to be the binding limit.

### Implicit shapes

Shapes built from signed distance fields give a reference field without any artist mesh.
tools/sdf_field does this with lofted curves, ellipsoids and smooth unions.

- **Label.** The cross comes from the Hessian of the implicit function, projected onto the
  tangent plane. Its eigenvectors are the principal directions. The function needs a cubic
  smooth minimum, because the quadratic one makes curvature jump at the edge of each blend.
- **Simplified label.** Small parts such as warts stay in the mesh but are left out of the
  function that supplies the label.
- **Blank areas.** The label gets low confidence on spheres, limb tips and nearly flat
  regions, because they have no reliable direction.
- **Openings.** Eye and mouth rims get rings by rule, because artists place loops there
  whatever the curvature.

Apart from those rings, the label is the curvature field of the clean shape. The shapes
therefore test recovery from noise, and they cannot show what a network would learn from
artists' choices that depart from curvature.

### Subdivision surfaces with displacement

Some sources are a subdivision cage, sometimes with tangent-space displacement.

- The cage is the artist's quad layout at low resolution, so its grid directions make
  clean field labels. The input is the displaced surface, and no closest-point projection
  is needed because each surface point has a known grid coordinate.
- The displacement is real detail to train against. A label taken from the cage teaches
  the network to ignore fine detail that does not change the layout.
- Displacement that creates a new form, such as a horn the cage never resolved, gives a
  weak label.
- The denoiser's clean target is the displaced surface. Damage is added on top of it, and
  the undisplaced surface is never the target.
- Export the cage and the evaluated displaced mesh from the source application, at least
  as ground truth for testing our own evaluation.

### OpenSubdiv compatibility

These assets require OpenSubdiv creases and the tangent basis of the OpenSubdiv limit
surface, which is the industry standard. Replicating both should not be hard. OpenSubdiv
can be added as a dependency if necessary.

**Creases** need proper support:

- source/subdiv/subdiv.cc applies only on/off sharp edges.
- OpenSubdiv has fractional (semi-sharp) sharpness on edges and vertices, with a uniform
  and a Chaikin rule (DeRose, Kass and Truong 1998 introduced semi-sharp creases).
- Sharpness needs a float attribute on edges and vertices. Blender maps its 0 to 1 crease
  value to sharpness as `10·crease²` (from memory, to be checked).
- The OBJ format as `loadObj` reads it carries no creases, so import needs another path.

**Tangent basis.** The basis is built from the limit surface derivatives `∂P/∂u` and
`∂P/∂v`.

- `applyLimitMask` in source/subdiv/grid_attrs.cc already projects vertices to the limit
  surface. Limit tangents and semi-sharp creases would have to be added.
- Applications build their basis from those derivatives with their own axis order,
  rotation per corner and normalization. Test each source application against its
  exported displaced mesh.
- The limit basis is needed only to evaluate imported maps. Multires stores its own
  displacement in `parametricFrames`, which can stay, with imported positions re-encoded
  into those frames.

documentation/sculpt-layers-design.md chose an in-house refiner over OpenSubdiv, and
named production-accurate semi-sharp creases and analytic limit evaluation as reasons to
reconsider. Both now apply.

### UV chart boundaries as a proxy

Deliberately authored direction fields are rare. Quad meshes provide a field from their
edges, and UV seams can extend the pool to triangle meshes with UVs, including downloads
whose quads were lost to triangulation.

- A seam's tangent gives an unambiguous 4-RoSy constraint, because running along the
  seam and across it are the same cross.
- Seams are placed to hide them or to reduce distortion, so some cut across the natural
  flow.
- Automatic unwraps are mostly noise and need filtering, perhaps by chart count and
  boundary jaggedness.
- Seams label only a thin strip, so the loss is masked to samples near them.
- Seams on triangle meshes often zigzag, so their directions need smoothing.
- Retessellation must not preserve them, or they leak into the input.

Measure the proxy before relying on it. On quad meshes that have UVs, compare seam
directions with quad edge directions modulo 90°.

At run time seams could be optional constraints, although raw sculpts usually have none.
The remesher ignores them today: the OBJ loader drops UVs, and feature_tag.cc looks only
at sharp angles and boundaries.

## 6. CAD and organic models

Train separate models and build the organic one first.

- CAD fields are mostly set by sharp edges (already hard constraints) and clean
  curvature. In the cut-graph sweep fandisk had 0–2 folds after rounding, against
  352–405 for anime-girl.
- CAD damage is slivers, uneven tessellation and chipped edges, not sculpt noise.
- CAD labels could come from B-rep surfaces (the ABC dataset), although parameter
  directions are not always good quad directions.
- A CAD model may be more useful for finding broken feature edges than for predicting
  directions.
- For hard-surface parts on organic characters, try user part tags or sharp-edge
  constraints before building a classifier that picks a model.

## 7. Mesh topology to check

- A clean watertight humanoid has genus 0. A hand fused to the hip adds a handle.
- Scans, voxel remeshes and generated meshes can have dozens of accidental handles. Each
  forces extra cuts and often extra singularities.

## 8. Order of experiments

1. Run every clean artist quad mesh through the quad remesher and confirm that each one
   solves as expected (details below).
2. Measure how closely UV seam directions follow quad edges (section 5).
3. Persistence across scales, inspected visually on fox and anime-girl (no learning).
4. The encoder alone with its temporary head, compared against persistence on held-out
   artist meshes.
5. The transformer on frozen, cached encoder tokens. The gain over step 4 is what
   attention is worth.

### Step 1: the baseline on clean meshes

The network only supplies constraints, so it cannot help on a mesh that the pipeline
fails with good input. The input is the Catmull-Clark subdivided reference from section
5, triangulated. Each mesh gets two runs:

- **Curvature field.** The pipeline runs as it does today. This shows where curvature
  alone is enough.
- **Artist field.** The directions from the artist's quads are imposed as constraints.
  This is the best result the network could produce, and a failure here lies in the
  solver, the quantizer or the extractor.

A run passes when:

- every stage succeeds and the output is watertight wherever the input is
- the output has no folds
- the singularities roughly match the artist's in number and position
- the quad count is near the artist's and the surface deviation is small

tools/remesh_corpus.mjs is the existing batch runner to start from. `remesh_cli
--guide-field` loads the directions into `.remesh.f.stroke_dir`, which constraints.cc takes
as a hard constraint. The attribute survives triage and component splitting. It has not
been checked through the pre-remesh, so the option refuses to combine with it.

### Results on implicit shapes

Measured on 2027-01-01 with tools/sdf_field: a bent limb, a Y-branch, a hand, a head and a
humanoid, each about 30,000 triangles remeshed to between 1,200 and 5,000 quads. Clean
meshes use one seed, and damaged ones use three. Damage is vertex noise and sculpted
strokes, and the heavy level adds warts.

The error is the mean angle between the output quads and the known cross, over the faces
that have a confident label. Random orientation scores 22.5 degrees. All runs on these
shapes have the pre-remesh and sharp-edge detection off. The known field is both the
constraint and the reference, so its column measures what the rest of the pipeline loses.

| Input | Curvature | 40 smoothing sweeps | 160 smoothing sweeps | Known field |
|---|---|---|---|---|
| Clean | 5.3 | 4.8 | 6.8 | 4.5 |
| Light damage | 14.2 | 6.5 | 6.8 | 5.3 |
| Heavy damage | 20.1 | 7.5 | 6.9 | 5.8 |
| Heavy, limb only | 21.2 | 4.5 | 2.9 | 3.1 |
| Heavy, head only | 20.0 | 12.0 | 11.3 | 9.0 |

- Unsmoothed curvature is close to random under heavy damage. It leaves about 260
  singularities per mesh after the pair cancellation, against 58 with 40 sweeps and 34 with
  the known field.
- Forty sweeps of `curvature_smooth_iters` recover about 87% of the gap to the known field.
  The presets use one or two sweeps. The setting counts mesh edges, so the right number
  depends on how dense the input is compared with the quads.
- The remaining gap is largest on the head, where the rings around the openings are not
  curvature directions. Heavy smoothing also erases small features: 160 sweeps are worse
  than 40 on the clean hand and head.
- The ring rule on the head causes folds. Under heavy damage the known field averages 215
  folds with the rings, 32 with plain curvature directions at the rims and 3 with the rims
  left blank, and the mean angle is about 9 degrees in all three. The constraints are hard,
  so the rings have to meet the surrounding flow within a few faces. A predictor would
  likely need soft constraints weighted by its confidence.
- The known field still leaves 6.7 degrees on the clean hand and 6.9 on the clean head.
  That error comes from the stages after the constraints.

On the fox asset at 15,000 quads (pre-remesh on, one run per setting), going from 2 to 40
sweeps lowers the singularities from 436 to 317 and the irregular vertices from 828 to 553.
The sack and legs become more regular, but folds rise from 73 to 98 and the thin ear loses
some of its shape.

These shapes test noise recovery only. They contain no artist choices, which the next
section measures.

### Results on sculpts with an artist retopology

Measured on 2027-01-01 with two sculpts from the quadmesh-test-models repository, Ace and
DragonPrincess. Each sculpt was decimated to 120,000 triangles and remeshed at the artist's
quad count, one run per setting. The angle compares each output quad with the nearest artist
quad, and random orientation scores 22.5 degrees. Singularities are counted after the pair
cancellation.

With the pre-remesh on, smoothing removes singularities and adds folds:

| Sweeps | Ace singularities | Ace folds | Ace angle | Dragon singularities | Dragon folds | Dragon angle |
|---|---|---|---|---|---|---|
| 0 | 1008 | 103 | 21.9 | 488 | 42 | 16.3 |
| 2 | 657 | 170 | 17.5 | 329 | 112 | 10.9 |
| 10 | 448 | 184 | 18.3 | 279 | 123 | 11.2 |
| 40 | 297 | 242 | 13.3 | 218 | 152 | 10.9 |

The artists' own directions, imposed as constraints, leave 211 and 175 singularities but
still 172 and 122 folds. Better directions alone therefore do not remove the folds.

The folds come from asking for even quad sizes. A field that turns across the surface can
only be followed by quads that change size. tools/sdf_field/fit_size.py solves for the size
that fits a field best, and `--guide-density` passes it to the remesher. The runs below have
the pre-remesh off and keep the field unchanged:

| Field | Ace folds, even | Ace folds, fitted | Dragon folds, even | Dragon folds, fitted |
|---|---|---|---|---|
| Curvature, 0 sweeps | 152 | 25 | 261 | 28 |
| Curvature, 10 sweeps | 473 | 12 | 381 | 139 |
| Curvature, 40 sweeps | 291 | 113 | 361 | 210 |
| Artist directions | 172 | 4 | 122 | 6 |

- Folds in the seamless map, before any rounding, drop in every pair. The smallest drop is
  from 342 to 151 and the largest from 186 to 13.
- Most fitted runs returned more quads than the even ones. Lowering the target so that the
  artist runs return fewer quads than the even runs still gives 5 and 11 folds.
- Seven of the eight fitted runs finished faster than their even counterparts. The dragon at
  10 sweeps took 92 seconds against 86.
- The existing `auto_density`, which sizes quads by curvature, does not have this effect. It
  gives 282 folds on Ace and 392 on the dragon at 10 sweeps.
- The fitted size ignores where detail is needed. With the 10-sweep field, Ace's head falls
  from 2,385 quads to 780 and the face is lost. The artist used 6,384.
- With the artist's directions on Ace, the fitted size recovers the dense eyes, nose and
  mouth without being told about them. It correlates at 0.88 with the artist's quad size,
  against 0.46 or less for the curvature fields. On the dragon the correlation is only 0.18.
- The curvature fields were read out of the remesher with a temporary patch, so those rows
  cannot be reproduced with the committed tools. The artist rows can.

Three conclusions follow:

- Fitting the size to the field is the cheapest fix for folds. It is one sparse solve, and a
  simpler form of item F1 in documentation/plans/quad-remeshing-next-steps-2026-12-08-0358.md.
- The fit needs a second term that keeps quads small where the surface has detail. Where the
  two disagree, the directions have to give way. `remesh_cli --fit-density 1` now does both
  inside the remesher, as described in documentation/plans/quad-remesh-field-fitted-size.md.
- A learned field has more to offer than noise removal. Good directions lower the
  singularities, match the artist's flow (5 degrees on Ace against 12 to 17 for curvature) and,
  on one of the two models, imply the artist's density as well.

Two models, decimated inputs and one run each make this an early result. The artist's
directions are also the best case, since a network would only approximate them.

## 9. Mesh sources

Searched on 2026-12-24. No meshes have been downloaded. Openly licensed, high-quality
quad meshes are scarce (likely dozens to low hundreds), and marine models are the
largest gap.

"Read" below means the license text or README was opened. Other entries rest on search
summaries, which have to be confirmed before use.

### Starting points

| Source | Covers | License | Confirmed | Notes |
|---|---|---|---|---|
| [Blender Human Base Meshes](https://www.blender.org/download/demo-files/) | Humans | CC0 | Secondary reports | Clean quads, best first download |
| [Blender Studio characters](https://studio.blender.org/characters/) | Humanoids, some animals | Mostly CC-BY, per asset | Search summary | Production topology |
| [MPFB / MakeHuman](https://static.makehumancommunity.org/about/license.html) | Humans | Exports are CC0 | Search summary | Many body shapes, one layout |
| [Ballan Wrasse](https://studio.blender.org/characters/ballan-wrasse/v1/) | One fish | CC-BY | Search summary | The one good open marine model found |
| [Quaternius fish](https://quaternius.itch.io/lowpoly-animated-fish) | Fish | CC0 | Search summary | Low-poly, too coarse for labels |

### Research datasets

- [LCQRemesh](https://huggingface.co/datasets/3dlg-hcvc/lcqremesh): 101 artist meshes
  (80 Mixamo, 18 Blender Studio, 3 Sketchfab animals). Access needs approval, so its
  license was not read. Its [repository](https://github.com/3dlg-hcvc/lcqremesh) was
  read.
- [SQuadGen](https://github.com/microsoft/SQuadGen): about 230k quad layouts, including
  layouts recovered from Objaverse and outputs of remeshing tools. The README (read) marks
  the dataset released, while the project page said "coming soon". The code is MIT, and
  no license for the data was found.

### Restrictions

- **Mixamo** (read): the
  [additional terms](https://wwwimages2.adobe.com/content/dam/cc/en/legal/servicetou/Mixamo-Addl-Terms-en_US-20210623.pdf)
  ban using the content to create, train or test machine learning systems. This covers
  80 of the 101 LCQRemesh meshes.
- **SMPL and SMAL:** academic or non-commercial licenses. SMPL-Body is a CC-BY subset.
- **[Digital Life](https://digitallife3d.org/3d-model)** (read): sharks and turtles, open
  for non-profit use, with no statement about AI. Topology is unknown.
- **CGTrader and TurboSquid:** both refused the page fetch. A search summary says
  CGTrader's standard listings stopped permitting AI training in May 2026. Get written
  permission before buying for training.
- **Sketchfab:** fetch the original upload, because glTF holds only triangles. Skip
  models tagged NoAI.

### Marine

The realistic options are commissioning an artist with training rights written into the
contract, or buying a pack such as the
[shark base mesh set](https://blendermarket.com/products/sharks-base-mesh-pack) after
confirming its terms.

### A route that needs no training set

LCQRemesh uses CrossLift, which gets a cross field and a per-face confidence by having a
vision-language model draw quad lines over renders. Running it on the fox mesh would be a
useful comparison before investing in training data. It needs an NVIDIA GPU and a Gemini
API key, and it sends renders of the mesh to that service.

## 10. Noise, cleanup and edge loops

The main problem on the hard meshes is topological and geometric noise, so field
constraints alone are not enough. The proposed order is topology repair, learned
denoising, field prediction and then the solve.

### Topology repair

- Dyntopo's `pinch_thin` option cuts through thin tubes, caps both sides and deletes tiny
  leftover pieces. It can remove small handles.
- Fused surfaces, self-intersections and larger handles need another stage before
  denoising, such as voxel remeshing or a shrink wrap.

### Learned denoising

- The network predicts the clean normal at each sample, and vertices are then moved to
  fit those normals. Wang, Liu and Tong (2016) learned mesh denoising by regressing
  normals.
- The training pipeline in section 5 already knows the undamaged surface, so these
  labels are free.
- The labels need no quad meshes. Any clean surface will do, which avoids the data
  shortage in section 9 for this output.
- The synthetic damage has to resemble the real noise, or the network learns to remove
  only the synthetic kind.
- A denoiser can remove real features. Keep the original mesh and check how far the
  surface moved.
- The quad output then projects onto the denoised surface, because projecting onto the
  original would restore the noise.

### Field-guided filtering with dyntopo

This is the fallback if the field constraints prove hard to solve.

- Dyntopo takes a size field (`size_attr`) and flagged seam, sharp and projected edges.
  It takes no direction field.
- Its smoothing is tangential only, so it leaves bumps. A new pass would have to move
  vertices along the normal, guided by the field.
- Keeping a ridge means smoothing along it and leaving the profile across it. A cross
  cannot say which of its axes is the ridge, so the network would also output a line
  direction `e^(2iθ)` and a strength. Smooth evenly where the strength is near zero.
- Plain Laplacian smoothing shrinks curved parts. Penalizing the change in curvature
  along the line is a better target, and fits the solve in section 2.

### Edge loops

A direction field guides only locally, so a correct field does not guarantee closed loops
around eyes or mouths. The LCQRemesh paper reports that the loops CrossLift draws rarely
survive into the final mesh.

LCQRemesh adds a stage that this design would likely need too:

1. Replace low-confidence directions, align the field with boundaries and cancel close
   singularity pairs.
2. Trace closed field lines and group them into families.
3. Enforce the chosen loops as linear constraints in the mixed-integer parameterization.

## 11. Test meshes

### In the repository

Meshes are in tests/assets, and the remesh corpus is defined in tests/corpus/corpus.json.
The counts below come from the OBJ indices as written, measured on 2026-12-24. Genus is
given where every edge has exactly two faces (vertex manifoldness was not checked).

| Asset | Corpus name | Vertices | Faces | Topology |
|---|---|---|---|---|
| Simple.obj | simple-closed | 1,802 | 3,600 triangles | closed, genus 0 |
| AnimeGirl2.obj | anime-girl | 73,865 | 148,139 triangles | 17 boundary and 61 non-manifold edges |
| an-elegant-fox-character.obj | fox | 15,652 | 31,321 triangles | 4 boundary and 13 non-manifold edges |
| fandisk.obj | fandisk | 6,475 | 12,946 triangles | closed, genus 0 |
| rockerarm.obj | rockerarm | 10,044 | 20,088 triangles | closed, genus 1 |
| AnimeGirl2_manifold.obj | anime-girl-manifold | 69,732 | 139,460 triangles | closed, genus 0 |
| bananna.obj | not listed | 1,467 | 2,930 triangles | closed, genus 0 |
| bananna_quad_ref.obj | not listed | 194 | 192 quads | closed, genus 0 |

- The corpus also reserves four entries with no asset yet: raw-scan, thin-clothing,
  holed-face and multi-accessory.

### Still needed

None of these have been obtained. Section 9 lists sources.

- Artist quad meshes for step 1 of section 8: humans first, then animals and marine
  models.
- A subdivision cage with its exported displaced mesh.
- An asset with semi-sharp creases.
- A quad mesh with UVs, for the seam measurement in section 5.

### Use for the curve network tool

The tool in [curve-network-quad-meshing](curve-network-quad-meshing.md) can be tried on
the same assets:

- fandisk for corner classification along sharp creases
- rockerarm for regions that are not disks
- AnimeGirl2_manifold for map cost on a dense surface

## Open questions

- Replicate OpenSubdiv's creases and limit evaluation, or add it as a dependency? A
  dependency would have to build for WASM as well as natively.
- Which real noise do the failing meshes carry, and can synthetic damage reproduce it?
- How are closed loops chosen for enforcement?
- Where do enough distinct artist quad meshes come from? Section 9 finds far fewer than
  the thousands that training would want.
- How should the relative pose enter attention, and what does it cost in memory?
- How are surface distances between samples computed cheaply?
- Is the confidence output enough where several quad layouts are equally good, or does
  the problem need a generative model?

## Prior work

Found by web search. Only titles, abstracts and README files were seen:

- [Dielen et al. 2021, Learning Direction Fields for Quad Mesh Generation](https://www.graphics.rwth-aachen.de/media/papers/337/learning_direction_fields.pdf)
  learns fields from artist meshes using local and global shape. It is the closest to
  section 4 and should be read first.
- [CrossGen (2025)](https://arxiv.org/abs/2506.07020) predicts cross fields
  feed-forward. Its [repository](https://github.com/QiujieDong/CrossGen) said "coming
  soon" on 2026-12-24.
- [NeurCross](https://github.com/QiujieDong/NeurCross) has code. It optimizes per shape
  and aligns to curvature.
- [An Intrinsic Vector Heat Network](https://arxiv.org/abs/2406.09648) predicts a 4-RoSy
  field per vertex.
- [Look Both Ways Before You Cross](https://arxiv.org/abs/2605.26062) lifts cross fields
  from 2D visual priors.

The other papers named above are cited from memory and have not been checked.
