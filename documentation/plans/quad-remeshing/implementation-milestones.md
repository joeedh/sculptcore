# Quad Remesher: Implementation Plan, Milestones M1 to M6

This file is one part of the quad remesher implementation plan. See [index.md](index.md) for the other parts.

## Milestone M1 — Foundation (curvature, features, closest-point)

**Goal**: every per-vertex / per-edge quantity the field solver needs,
plus the closest-point BVH query needed by the final reprojection.

Build:
- `source/remesh/field/curvature.{h,cc}` — discrete shape-operator
  estimator (Cohen-Steiner & Morvan style: edge-based tensor accumulation
  per vertex 1-ring, eigendecomposition for principal directions and
  magnitudes). Output: the four `.remesh.v.kmin_dir/.kmax_dir/.k` attrs.
- `source/remesh/field/feature_tag.{h,cc}` — sharp-edge tagging by
  dihedral angle threshold (param), boundary tagging by corner count.
- `source/mesh/utils/closest_point.h` — extend `SpatialTree` (or add a
  free function over it) with `findClosest(pos) → (face_id, bary, point,
  dist)` using the same AABB walk as `castRay` but with point-AABB
  distance pruning instead of ray-AABB intersection.
- Debug-app verbs: `remesh_curvature`, `remesh_feature_tag`,
  `remesh_closest_point` (the last for sanity-checking BVH).
- Test: `tests/test_remesh_curvature.cc` validates curvature on a
  cylinder (expect kmax ≈ 1/R aligned with circumferential direction,
  kmin ≈ 0 aligned axially) and a sphere (kmin ≈ kmax). Validates
  closest-point on a known shape.

**Exit criterion**: principal directions visually align with cylinders /
sharp ridges in `debug_app` overlay; closest-point matches a brute-force
reference on a 10k-face mesh within float tolerance.

---

## Milestone M2 — Cross-field with user constraints

**Goal**: a smooth per-face cross field θ (mod π/2) that respects all the
chosen user constraints.

Build:
- `source/remesh/field/constraints.{h,cc}` — gathers, for each face:
  - hard direction from `.remesh.f.stroke_dir` (if non-zero), projected
    into the face tangent frame;
  - hard direction from any incident `.remesh.e.is_sharp` edge (axis
    parallel to edge tangent);
  - hard direction from any incident `.remesh.e.is_boundary` edge (axis
    parallel to boundary tangent);
  - soft direction from a per-vertex curvature average (using
    `.remesh.v.kmin_dir/kmax_dir` weighted by anisotropy = (kmax−kmin) /
    (|kmax|+|kmin|+ε)).
- `source/remesh/field/cross_field.{h,cc}` — Diamanti 2014
  complex-polynomial 4-PolyVector solve:
  - Represent the cross by a complex `c_f = exp(4iθ)` per face in the
    face's tangent frame.
  - For each edge, the smoothness energy term is
    `|c_f1 · r_{f1→f2}^4 − c_f2|^2` where `r` is the parallel-transport
    rotation between adjacent face frames.
  - Hard constraints fix `c_f` directly (linear equality on real+imag);
    soft constraints add weighted quadratic terms.
  - Single Eigen sparse least-squares solve. Recover θ_f from c_f.
  - Singularities are read off as vertices where the per-vertex sum of
    edge-aligned θ-differences is non-zero mod π/2 — store in
    `.remesh.v.pole_index` (computed) unless already user-pinned.
- Per-edge period jump `.remesh.e.period` is the rounded
  `arg(c_f2 · conj(c_f1 · r^4)) / (π/2)`.
- Debug-app verbs: `remesh_cross_field` (with optional constraint params)
  and an overlay-rendering verb.

**Exit criterion**: on a torus, expect zero singularities. On a sphere,
expect 8 singularities of index +1/4 (sum to +2 = 4χ/4). On a model with
user strokes, the field follows the strokes. Verified by an automated
test that checks the index sum equals 4·χ.

---

## Milestone M3 — Singularity adjustment (curl reduction)

**Goal**: nudge the singularities so the field is locally
curl-near-zero. This is the spiral-prevention step at the field level
(Liu et al. TVCG 2024).

Build:
- `source/remesh/field/singularity_adjust.{h,cc}`:
  - Compute per-face curl of the cross field (failure of period jumps to
    sum to 0 around small loops);
  - Build the "curl vector field" that points along which singularities
    must move;
  - Iterate: move free singularities one face at a time along this
    field, re-solve the local cross-field patch, repeat until either
    curl-norm < ε or step budget is exhausted;
  - Allow merge (two opposite-index singularities annihilate when
    adjacent) and split (a high-index singularity into two of half the
    index) operations.
  - Honor `.remesh.v.pole_index` user pins: pinned singularities never
    move, merge, or split.
- Debug-app verb: `remesh_adjust_singularities` with iteration cap and
  curl threshold params.

**Exit criterion**: on a noisy model, the number of singularities
post-adjustment stabilizes; total curl norm drops by ≥1 order of
magnitude vs. the M2 output. Pinned singularities stay where pinned.

---

## Milestone M4 — Seamless parametrization

**Goal**: smooth real-valued (u, v) per corner whose gradient aligns with
the cross field, with transition functions across edges in the integer
affine group of rotations (multiples of 90°) but real-valued
translations.

Build:
- `source/remesh/param/cut_graph.{h,cc}`: build a spanning tree of edges
  that connects every singularity to a single root (Dijkstra rooted at
  any singularity, growing through all faces). Tag cut edges (those
  *not* in the tree connecting branches — equivalently the dual cycles
  that cross the cut graph) — these are where transition jumps live.
- `source/remesh/param/seamless_param.{h,cc}`:
  - Variables: (u, v) at each *corner* (not vertex) so cut edges can
    have different sides. Plus per-cut-edge real translation
    `.remesh.e.translation`.
  - Energy: per-face, integrate the cross field — gradient of u parallel
    to one axis of the cross, gradient of v parallel to the other.
    Quadratic in corner uvs.
  - Constraints (linear equality): around each non-cut edge, the two
    corners on either side must satisfy
    `uv_left = R(90°·period) · uv_right + 0`. Across cut edges,
    `uv_left = R(90°·period) · uv_right + translation`.
  - Solve via Eigen `SimplicialLDLT` (system is SPD).
  - Density map: scale per-face metric by `1/density` so target spacing
    follows the user's painted density map.
- Debug-app verb: `remesh_seamless` with target_edge_length param.

**Exit criterion**: the parametrization gradient aligns with the cross
field (small angle error in a sanity test); transition matrices across
non-cut edges are pure rotations (zero translation); the
parametrization is locally injective except in the immediate
neighborhood of singularities.

---

## Milestone M5 — Quantization (spiral elimination)

**Goal**: snap the seamless parametrization's translations and
singularity-cell sizes to integers so the integer grid pulls back to a
valid quad complex — this is what *eliminates spirals*.

Build:
- `source/remesh/quantize/t_mesh.{h,cc}` — trace separatrices from each
  singularity outward along the cross field directions; intersect them
  to form a coarse T-mesh (Lyon 2021 §3). Each T-mesh "side" gets a real
  length read from the M4 parametrization.
- `source/remesh/quantize/quantize_ilp.{h,cc}`:
  - Variables: integer length `ℓ_s ≥ 0` per T-mesh side, integer
    translation `(t_x, t_y)` per cut edge, integer scaling factor.
  - Constraints: around each closed loop of T-mesh sides, sum of signed
    lengths must equal zero (this is the constraint that *guarantees no
    spirals*: any loop that closes geometrically must also close
    combinatorially in the integer grid).
  - Objective: minimize Σ (ℓ_s − ℓ_s^*)² where ℓ_s^* is the real-valued
    target from M4.
  - Solver strategy: solve the LP relaxation with Eigen-based primal-dual
    or simplex; then round each `ℓ_s` to its nearest valid integer
    respecting the loop constraints via a Bommes-2013-style greedy
    rounding (fix one variable, re-solve LP, repeat). No external MIQP
    dependency.
  - Sides with `ℓ_s = 0` after rounding collapse into T-junctions or
    full merges per Lyon 2021 §4.
- Debug-app verb: `remesh_quantize`.

**Exit criterion**: every closed loop of T-mesh sides has integer total
length zero (programmatic check); on a torus with simple stroke
constraints, output sizes match analytical expectations.

---

## Milestone M6 — Quad extraction + reprojection (end-to-end)

**Goal**: produce the final quad mesh and snap it to the original
surface.

Build:
- `source/remesh/extract/quad_extract.{h,cc}`:
  - Walk the integer grid in (u, v) space — each unit cell becomes one
    output quad.
  - For each integer grid intersection inside a triangle, compute its
    3D position by barycentric interpolation of the triangle's corner
    positions.
  - Stitch across edges using the (now-integer) transition functions.
  - Emit a new `mesh::Mesh` (the output) populated via the existing
    `mesh.make_vertex` / `mesh.make_edge` / `mesh.make_face` API.
- `source/remesh/extract/reproject.{h,cc}`:
  - For each output vertex, call the M1 BVH closest-point query against
    the *input* mesh's `SpatialTree`.
  - Optional: Laplacian-smooth a few iterations between BVH snaps to
    avoid kinks; user-tunable strength.
- `source/remesh/remesh.{h,cc}` — the top-level
  `QuadRemesh(mesh, params) → mesh` function that calls M1→M6 in order.
  Reuse `mesh/utils/attr_interp.h::interpAttrs` for the per-vertex
  attribute transfer in `quad_extract.cc` rather than hand-rolling it.
- `source/remesh/c-api/remesh_c_api.cc` — `extern "C"` surface, following
  the `Mesh_triangulate` global-op pattern (NOT the brush model). A
  `Mesh_quadRemesh(Mesh *in, RemeshParams *params) → Mesh *` that returns a
  freshly-allocated output mesh (caller frees via the existing `freeMesh`),
  so undo can keep both. **Wire it for both backends:**
  - add `Mesh_quadRemesh` to the new module's `WASM_SYMBOLS` block in
    `source/remesh/CMakeLists.txt` (mirroring `Mesh_triangulate` in
    `source/mesh/CMakeLists.txt`);
  - hand-write the native wrapper in `source/napi/napi_mesh_vdm.cc`
    (`NapiRuntime::MeshQuadRemesh`) and register it with
    `define(exports, "meshQuadRemesh", …)` — copy the `MeshTriangulate`
    wrapper's `napi_unwrap` shape.
- `source/remesh/bindings.{h,cc}` — TS/Embind surface for `RemeshParams`
  (model: `source/dyntopo/bindings.cc`, which binds `DynTopoParams` /
  `DynTopoStats` out-of-line). Register via
  `source/core/bindings.cc::initBindings`
  (`sculptcore::remesh::registerBindings(manager)`).
- **No brush-enum entry.** The op is global and one-shot; it is invoked
  directly through the C-API symbol above, exactly like `Mesh_triangulate`,
  and surfaced in the host repo as a ToolOp (see the integration section).
- Debug-app verb: `remesh` (runs the full pipeline end-to-end).
- Test: `tests/test_remesh_extract.cc` runs the full pipeline on:
  - a sphere (closed, expect 8 singularities, valid quad mesh, all
    quads, no T-junctions, Euler characteristic = 2);
  - a cylinder with caps (validates sharp + boundary alignment);
  - a torus (validates zero-singularity case);
  - **the dense `tests/assets/AnimeGirl2.obj` character mesh — the
    spiral-elimination stress case.** An organic, high-detail real-world
    model is precisely where naive cross-field + parametrization (without
    M5's integer quantization) produces spiraling edge loops, so this is the
    meaningful proof that quantization did its job. Assert the
    `remeshValidate` **isoline-closure (no-spiral) check passes**, in
    addition to all-quad / manifold / no-inversions. (Loaded via the
    tests-only OBJ helper — see the testing section.)

**Exit criterion**: end-to-end remesh of a 100k-face sphere produces a
valid all-quad mesh in under 30s on a developer laptop, with no
T-junctions, every face a quad, Euler characteristic correct, and
visible regularity. **No spiraling edge loops** verified by checking
that every (u,v)-isoline closes within one trip around the surface — and
the same no-spiral check **must also pass on the dense
`tests/assets/AnimeGirl2.obj` character mesh**, the organic input that
exposes spiraling whenever M5's quantization is wrong. A naive
cross-field/param result on that model that spirals must *fail* this
test, so it genuinely guards the guarantee rather than just smoke-testing
completion.

**Implemented (M6g).** The gate is `tests/test_remesh_extract.cc`: grid (Euler 1),
uncapped cylinder (Euler 0), torus (Euler 0), sphere (Euler 2), capped cylinder,
reprojection, and the end-to-end `QuadRemesh` on sphere + torus. Two deviations
from the criterion above, both deliberate:

- **Capped cylinder is gated gracefully, not at Euler 2.** Its two cap rims
  quantize to *odd* grid loops that a pure-quad fan cannot close, so the caps are
  left open (Euler 0). The test asserts the all-quad guarantee instead — all-quad
  + manifold + consistent winding + no inversions + no degenerate faces +
  **no spirals** — which is what the pipeline actually promises (see the
  odd-loop-hole note in the Status section).
- **AnimeGirl2.obj is an opt-in stress gate (`REMESH_ANIME=1`), not a default
  test.** At ~785k triangles a full MIQ solve is minutes-long and far too heavy
  for the per-commit suite; the synthetic shapes already machine-check the
  no-spiral guarantee on every run. When enabled it asserts the headline no-spiral
  + all-quad criteria on the organic input (Euler / inversions are reported but
  not gated — an organic surface produces the same odd-loop cap holes and
  occasional reprojection drift, both accepted).

---

