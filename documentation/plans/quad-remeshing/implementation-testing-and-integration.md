# Quad Remesher: Implementation Plan, Testing and Host Integration

This file is one part of the quad remesher implementation plan. See [index.md](index.md) for the other parts.

## Testing strategy

Every milestone is gated by an **automated native GTest** (`tests/test_*.cc`,
`test_assert` style, wired into `tests/CMakeLists.txt`, run via
`node make.mjs test`). Visual `debug_app` scripts are *supplementary* — useful
for review and bug repro, but the merge gate is always the automated test, so
no milestone depends on a human eyeballing a screenshot.

The shared machinery below is built **up front, alongside M1**, so each
milestone's test is a thin assertion layer rather than bespoke scaffolding.
The current test infra only has `createCube` and a debug-local `checkManifold`;
the rest are proposed framework extensions.

### Test-framework extensions to build first (prerequisites)

1. **Canonical shape generators.** `source/mesh/mesh_shapes.cc` has only
   `createCube` (+ a `sphereFac` spherize whose curvature concentrates wrongly
   at the cube corners — unusable for curvature validation). Add, with the same
   `extern "C"` + `WASM_SYMBOLS` exposure (so debug verbs *and* host tests can
   use them):
   - `makeGrid(nx, ny)` / plane — trivial param/quantize sanity (flat field);
   - `makeCylinder(radial, height, capped)` — M1 anisotropy + M2 sharp/boundary
     alignment fixture;
   - `makeTorus(major, minor, nu, nv)` — the zero-singularity case (χ = 0);
   - `makeUVSphere(rings, segs)` — a true sphere with analytic curvature
     (kmin ≈ kmax ≈ 1/R), which the spherized cube cannot provide;
   - the dense **`tests/assets/AnimeGirl2.obj`** character mesh (already in the
     tree) as the organic, real-world fixture for the M6 spiral-elimination
     stress case and the dense perf case.
   Add a `make_shape <kind> ...` debug verb so `.txt` scripts can build the
   procedural shapes.

2. **Minimal OBJ loader (tests-only).** sculptcore has **no** OBJ importer today
   (nothing in `source/` or `tests/`), so `AnimeGirl2.obj` can't be consumed
   yet. Add a small test-scoped helper `tests/obj_load.h`:
   `loadObj(path) → Mesh*` that parses `v` / `f` lines and builds via
   `make_vertex` / `make_face`, **fan-triangulating any n-gon faces on import**
   so the pipeline always receives a clean triangle mesh regardless of the
   `.obj`'s face types. Keep it test-scoped — OBJ is a fixture format here, not
   a production path, so it does **not** belong in `source/mesh/c-api/`.

3. **Reusable mesh/quad validator.** Promote the debug-local `checkManifold`
   (`source/debug/script.cc`) into a real util `source/mesh/utils/mesh_validate.h`
   and extend it to `remeshValidate(mesh) → Report` consumed by every test and
   debug verb. The report covers:
   - **all-quad** (triangle/n-gon count == 0) — M6;
   - **manifold + orientable** (no non-manifold edges, consistent winding);
   - **no inverted / zero-area faces** (signed-area / normal-flip check — the
     M6 reprojection-drift guard);
   - **Euler characteristic** matches input genus (V − E + F = 2 − 2g);
   - **no-spiral / isoline closure**: trace each (u,v) isoline and assert it
     closes within one loop. This is the *headline guarantee of the whole
     pipeline* and must be machine-checked, never eyeballed;
   - **singularity inventory**: count, indices, and Σ index == 4·χ;
   - **T-junction count**.
   Returning a structured report (not a bool) lets tests assert specific fields
   and verbs print a diagnosis.

4. **Topology golden snapshots.** Extend the existing `tests/golden/*.json`
   buffer-signature mechanism (today used for brush A/B) to remesh: dump a
   *topology signature* — face/vert/edge counts, valence histogram, sorted
   singularity list, bbox hash — to `tests/golden/remesh_<case>.json` and diff.
   Cheap, deterministic, cross-backend; the first thing to trip on an
   accidental result change.

5. **`bench_remesh` debug verb.** Mirror `bench_dyntopo`: build a shape, run the
   pipeline, print per-phase timings (field / param / quantize / extract /
   reproject) and output stats. This is the A/B *measurement* tool; the perf
   *gate* is a separate budgeted test (see cross-cutting dimensions).

### Per-milestone gates (each built on the validator)

- **M1** `test_remesh_curvature`: on `makeCylinder`, kmax ≈ 1/R circumferential
  and kmin ≈ 0 axial (direction angle error < tol); on `makeUVSphere`,
  kmin ≈ kmax (anisotropy < tol). `findClosest` matches a brute-force reference
  on a 10k-face mesh within float tol.
- **M2** `test_remesh_field`: Σ singularity index == 4·χ on sphere (+2) and
  torus (0); with a planted stroke, per-face θ inside the stroked region aligns
  to the stroke (angle error < tol). A pinned-pole set violating Gauss–Bonnet
  is rejected with a surfaced error (not a garbage field).
- **M3** `test_remesh_singularity`: post-adjust curl-norm ≤ 0.1× the M2 value;
  singularity count identical across two reruns (determinism); user-pinned
  singularities provably unmoved.
- **M4** `test_remesh_param`: param gradient ∥ cross field (angle error < tol);
  transition across non-cut edges is a pure rotation (‖translation‖ < tol);
  positive Jacobian (local injectivity) everywhere outside singularity 1-rings.
- **M5** `test_remesh_quantize`: every T-mesh loop has integer signed-length sum
  == 0 (exact); a deliberately over-constrained input exercises the feasibility
  fallback and is asserted to produce a valid (if non-integer) result, not a
  crash.
- **M6** `test_remesh_extract`: full `remeshValidate` passes (all-quad,
  manifold, Euler, no inversions, **isolines close**) on sphere / cylinder+caps
  / torus, **and on the dense `AnimeGirl2.obj` character mesh as the
  spiral-elimination stress case** (the isoline-closure check is the proof
  M5's quantization eliminated spirals on real organic geometry); the golden
  topology signature matches.

### Cross-cutting dimensions (covered collectively, not per-milestone)

- **Constraint fidelity**: strokes honored, pole pins honored, and density map
  → measured local edge length tracks the target ratio (∝ 1/√density) within
  tol.
- **Determinism**: same input + seed → **byte-identical** output mesh
  (serialize both and compare). Guards the M3 iteration and M5 greedy-rounding
  tie-breaks, and is the prerequisite for cross-backend parity.
- **Robustness & defined failure**: feed non-manifold input, open boundaries,
  disconnected components, high genus, and near-degenerate slivers. Each must
  *either* produce a validator-passing result *or* fail cleanly per the Risks
  section (Gauss–Bonnet-infeasible pins → surfaced error; MIQP-infeasible →
  documented fallback). The test asserts the failure mode — it does not merely
  avoid the input.
- **Performance budget (gated)**: `test_remesh_perf`, modeled on
  `test_dyntopo_budget`, asserts a 100k-face sphere completes *and* stays under
  a wall-clock ceiling (a generous CI multiplier over the 30s laptop target) —
  a real gate, distinct from the printf-only `bench_remesh`.
- **Memory**: `litestl::alloc` is leak-tracking; assert the input mesh is
  retained (not freed) and intermediate allocations balance across a
  `Mesh_quadRemesh` call, leaving the output mesh as the only survivor.

### Host-repo integration tests (`webgl-app-framework`, `pnpm test`)

- **ToolOp round-trip** — `tests/integration/litemesh_remesh_ops.test.ts`
  (model: `tests/integration/node_editor_ops.test.ts`): build a `litemesh-cube`,
  run `litemesh.quad_remesh`, assert the result is all-quads
  (`Mesh_ngonFaceCount == 0` + a face-side check), then **undo restores the
  pre-remesh mesh bit-for-bit** (diff the `undoPre` serialize blob against a
  fresh serialize after `undo`), and redo re-runs `exec`. Drivable headlessly
  via the NW.js harness: `--gen-scene litemesh-cube --run
  "litemesh.quad_remesh(target_edge_length=0.1)"`.
- **Backend parity** — add a remesh case to
  `tests/integration/sculptcore_parity.test.ts`: the same fixed scene + params
  under WASM and `--backend native` must yield identical topology signatures.
  This is the regression gate the M6 native wrapper is verified by.

### Running

```
node make.mjs build native && node make.mjs test     # full native ctest suite
node make.mjs test test_remesh_extract               # one binary
node make.mjs build wasm                              # WASM smoke
node make.mjs build node                                    # N-API addon (native backend)
pnpm test                                             # host integration + parity (run from repo root)
```

Each milestone is independently mergeable; the only consumer of the M1
closest-point query before M6 is the test suite, so the early milestones can
ship behind progressively-larger script verbs without exposing an unfinished
`Mesh_quadRemesh()` entry point publicly.

---

## Key references (motivating choices)

- **Diamanti, Vaxman, Panozzo, Sorkine-Hornung 2014** — *Designing
  N-PolyVector Fields with Complex Polynomials*. The M2 solver.
- **Bommes, Zimmer, Kobbelt 2009** — *Mixed-Integer Quadrangulation*.
  The conceptual pipeline (cross-field + seamless param + integer
  quantization).
- **Bommes, Campen, Ebke, Alliez, Kobbelt 2013** — *Integer-Grid Maps
  for Reliable Quad Meshing*. The greedy-rounding strategy used in M5
  in lieu of a full MIQP solver.
- **Liu et al. 2024** (IEEE TVCG) — *Computing Smooth and Integrable
  Cross Fields via Iterative Singularity Adjustment*. The M3
  curl-reduction approach.
- **Lyon, Bommes, Kobbelt 2021** (Eurographics) — *Quad Layouts via
  Constrained T-Mesh Quantization*. The M5 T-mesh + loop-closure ILP
  that guarantees no spirals.
- **Cohen-Steiner & Morvan 2003** — *Restricted Delaunay Triangulations
  and Normal Cycle*. The M1 curvature estimator.

---

## Risks and mitigations

- **MIQP-free quantization viability (M5)**. The LP-relax + greedy
  rounding approach is documented to work in Bommes 2013 but is the
  riskiest milestone. Mitigation: gate M5 behind a feasibility-check
  that falls back to "real-valued quantization + per-face heuristic
  cell snapping" if the loop-closure constraints are infeasible — this
  gives a usable (if spiraling-prone) output rather than a hard failure.
- **Field-constraint feasibility (M2)**. User-pinned poles must satisfy
  Gauss–Bonnet (Σ index = 4χ). Validate this up front and surface an
  error to the UI rather than producing a garbage field.
- **Reprojection drift (M6)**. Aggressive BVH snapping can introduce
  inverted quads. Mitigate by interleaving snaps with Laplacian
  smoothing, capped by a maximum displacement per iteration.
- **Compile-time cost**. Eigen sparse headers in many .cc files balloon
  build times. Keep Eigen `#include`s out of public `.h` files in
  `source/remesh/`; use forward declarations and PIMPL where solvers
  appear in struct members.

---

## Integration with `webgl-app-framework` (the host repo)

`sculptcore` is consumed by the parent `webgl-app-framework` app through the
`LiteMesh` layer. Quad remesh reaches the user as a **whole-mesh ToolOp on a
`LiteMesh`**, exactly mirroring the existing `litemesh.triangulate` op — *not*
through any sculpt-brush path (it is a global operation; the active sculpt
brush never invokes it). The worked template to copy is `TriangulateLiteMeshOp`
in `scripts/lite-mesh/litemesh_ops.ts` and `Mesh_triangulate` in
`sculptcore/source/mesh/c-api/mesh_c_api.cc`.

### The seam, bottom to top

The whole path is a backend-agnostic chain; touch every layer or the native
backend silently diverges from WASM (and the parity test catches it):

1. **C++ C-API** (M6): `Mesh_quadRemesh(Mesh *in, RemeshParams *params) →
   Mesh *` in `source/remesh/c-api/remesh_c_api.cc`, listed in that module's
   `WASM_SYMBOLS` CMake block, **and** hand-wrapped natively in
   `source/napi/napi_mesh_vdm.cc` (`NapiRuntime::MeshQuadRemesh` +
   `define(exports, "meshQuadRemesh", …)`). It returns a *new* mesh; the input
   is left intact so the host can keep it for undo.

2. **`IWasmInterface`** — declare `Mesh_quadRemesh(mesh, params): Mesh` in
   `sculptcore/typescript/api/wasm.ts` (the interface every backend
   implements) and implement it in **both** managers:
   - the WASM manager body in `wasm.ts` (calls `_wasm.Mesh_quadRemesh(...)`,
     wraps the returned pointer in a `Mesh` handle like `Mesh_createCube`
     does);
   - the native manager in `sculptcore/typescript/api/nativeManager.ts`
     (`Mesh_quadRemesh(mesh) { return this.addon.meshQuadRemesh(mesh) }`,
     plus the `Mesh_quadRemesh: (m) => nm.Mesh_quadRemesh(m)` entry in its
     method map) and the addon-method type in `nativeBackend.ts`
     (`meshQuadRemesh(mesh: NativeBound, …): NativeBound`).
   Treat the returned mesh as an opaque `SculptHandle` — never read `.ptr`.

3. **`LiteMesh` wrapper** — add a `quadRemesh(params)` method on the
   `LiteMesh` class (`scripts/lite-mesh/litemesh.ts`) alongside the existing
   `triangulate()` / `serialize()` / `_replaceMesh()` / `hasNgons()`. It calls
   `this.wasm.Mesh_quadRemesh(this.mesh, params)` (the class caches
   `this.wasm = getWasmImmediate()!`), then `_replaceMesh(...)` with the
   result. `_replaceMesh` already calls `_rebuildSpatial()`, so the BVH is
   rebuilt for free — same as `triangulate()`.

4. **ToolOp** — `QuadRemeshLiteMeshOp` in `scripts/lite-mesh/litemesh_ops.ts`,
   `toolpath: 'litemesh.quad_remesh'`, copying `TriangulateLiteMeshOp`:
   - `inputs`: `target_edge_length` (float), `density`/`use_curvature`/etc.
     (later milestones), surfaced in the props UI like the triangulate button;
   - **undo via serialize snapshot**: `undoPre` captures
     `mesh.serialize()`, `undo` restores it with
     `mesh._replaceMesh(wasm.Mesh_deserialize(this._undoBlob))`,
     `calcUndoMem` returns the blob length. (A global retopo is a
     whole-mesh topology change, so per-element undo is not viable — the
     snapshot approach is exactly what triangulate uses.)
   - `exec` calls `mesh.quadRemesh(...)` then `window.redraw_all?.()`.
   Register with `ToolOp.register(QuadRemeshLiteMeshOp)`.

5. **UI** — a button/menu entry bound to `litemesh.quad_remesh` (mirror the
   triangulate button; `PropsEditor.ts` already hosts the triangulate tip).

### User-input constraint attributes (density / poles / strokes)

The v1 constraints `.remesh.v.density`, `.remesh.v.pole_index`, and
`.remesh.f.stroke_dir` (see the Attribute schema table) are written *on the
host side* into the `LiteMesh`'s sculptcore attributes before the op runs.
Two existing host patterns to follow:

- attribute create/remove already exist as `litemesh.add_attr` /
  `litemesh.remove_attr` (`litemesh_ops.ts`) — the remesh op can ensure the
  input layers exist the same way;
- **interactive painting** of direction strokes / density / pole pins
  follows `MarkSeamInteractiveOp` (`toolpath: 'litemesh.mark_seam_interactive'`
  in `litemesh_ops.ts`), which is the established model for a drag-paint op
  that writes a per-element attribute through the brush/circle-select path.

This is the heaviest part of integration and is **deferrable**: ship a v1
that runs auto-only (curvature + sharp-feature alignment, M1–M2 + M4–M6, no
painted input) behind `litemesh.quad_remesh` with just a `target_edge_length`
input, then layer the painting ops on once the core pipeline is trusted.

### Parity & verification in the host

- `tests/integration/sculptcore_parity.test.ts` (host repo, under
  `pnpm test`) boots the app headlessly per backend and diffs GPU-buffer
  signatures + leaf counts. Add a small fixed-scene remesh case so WASM vs
  native N-API stay bit-identical (modulo fp) — this is the regression gate
  for the M6 native wrapper.
- The NW.js test harness can drive the op headlessly:
  `--run "litemesh.quad_remesh(target_edge_length=0.1)"` after a
  `--gen-scene litemesh-cube`, with `--backend native` to exercise the native
  path. (`--dump` / `--screenshot` for visual/structural diffing.)

### Cross-layer follow-up

Per the host repo's `TODO.md` convention, if `litemesh_ops.ts` ends up
importing remesh-specific symbols from outside the lite-mesh layer (or the
remesh C-API needs a host-side path that doesn't fit `@framework/api`), record
it there.
