# Quad Remesher: Implementation Plan

This file holds the context, status, module layout and attribute schema.
[implementation-milestones.md](implementation-milestones.md) holds milestones
M1 to M6, and
[implementation-testing-and-integration.md](implementation-testing-and-integration.md)
holds the testing strategy, references, risks and host integration.
[index.md](index.md) lists every quad remesher plan.

## Context

We want a feature-aligned **quad remesher** in `sculptcore`, built on the
global MIQ-style pipeline (cross-field → seamless parametrization →
integer quantization → quad extraction) so the result is regular, has
controllable poles, and is **provably free of spiraling edge loops** (the
quantization step is what guarantees that).

User decisions from the planning conversation:

- **Backend**: global MIQ-style only (no QuadriFlow-style local fallback).
- **Constraints in v1**: curvature + sharp-feature auto-alignment,
  user-painted direction strokes, user pole pinning, and a density /
  size map.
- **Location**: new top-level `source/remesh/` module (matches the
  granularity of `brush/`, `spatial/`, `meshlog/`).

This is a substantial multi-week implementation. The plan breaks it into
six milestones (M1…M6), each individually testable end-to-end through
the existing `debug_app` script harness.

The supporting literature review (cross-field methods, user-constraint
mechanisms, pole placement, spiraling prevention) lives in the planning
conversation that produced this plan; the key references are summarized
inline below where they motivate a specific implementation choice.

---

## Status (updated 2026-06-07)

**M1–M6h complete** (the feature is end-to-end). The C++ core (`source/remesh/`)
is green under `node make.mjs test` (`tests/test_remesh_extract.cc` is the M6
gate: grid / cylinder / torus / sphere / capped-cylinder + reprojection +
end-to-end `QuadRemesh` + `Simple.obj` (the ARAP-untangle fixture)), and runs on
both backends (WASM export + native N-API
wrapper). **M6h — host-side TS integration — is now done:** `LiteMesh.quadRemesh`
constructs a `RemeshParams`, calls `Mesh_quadRemesh`, and swaps in the result;
the `litemesh.quad_remesh()` ToolOp makes it undoable. It is guarded by
`tests/integration/litemesh_quad_remesh.test.ts`, which boots **both** backends
headlessly and checks: driver runs cleanly, the mesh changes, undo restores /
redo reapplies, the two backends agree on input + output topology fingerprints,
the remeshed `LiteMesh` has populated GPU buffers, and the native↔WASM dumps
match within tolerance (6/6 green). The auto-only v1 ships now; the user-painted
constraint layers (density / poles / strokes) remain deferred (see the M6h notes
and `buildTriCopy`'s TODO).

Five findings worth recording before the milestone bodies are read:

- **The WASM main-thread stack must be enlarged (`-sSTACK_SIZE=8388608`).** This
  was the single hardest bug in M6h and is *not* obvious from the C++. Emscripten
  5.0.6 defaults the main-thread stack to **64 KB**; the Eigen-heavy pipeline
  (cross-field solve, ILP quantization, cut-graph, extraction) runs synchronously
  on the main thread and overflows it. With `STACK_OVERFLOW_CHECK` off (the
  default) the overflow is **silent** — it writes past `__stack_low` into the
  static-data region just below, corrupting e.g. a static type descriptor's
  `destructorThunk` (→ a `call_indirect` signature-mismatch trap inside
  `LSTL_Destructor_Invoke` at `[Symbol.dispose]`) and intermediate pipeline state
  (→ `extractQuadMesh` returns nullptr). Native is immune (multi-MB OS stack);
  the litestl canary allocator only tracks *heap* blocks so static-data
  corruption is invisible to it. The fix is the 8 MB `STACK_SIZE` in
  `CMakeLists.txt`'s `BUILD_WASM` block (128× the default, < the 16 MB default
  `INITIAL_MEMORY`). **Any future main-thread Eigen op must respect this.**

- **Sphere/poles need local-injectivity stiffening.** The linear MIQ map is not
  guaranteed injective and folds in the singularity 1-rings (a UV sphere's poles,
  any cone). `computeQuantization` runs a post-rounding stiffening pass
  (`QuantizeParams::inj_iters`, default 25): each round ramps a Dirichlet+RHS
  weight on the folded faces and their 1-ring — capped below the locked-grid
  penalties — and keeps the lowest-fold solve. With it the low-res UV sphere
  extracts a clean closed quad mesh (Euler 2, no inversions); without it ~9 faces
  invert at the poles.
- **Closed inputs can leave odd-loop cap holes (accepted).** Extraction skips
  folded faces and fan-closes the even boundary rings that leaves behind, but a
  ring whose quantized length is *odd* cannot be closed by a pure-quad fan, so it
  is left open. The capped cylinder hits this (two odd cap rims → Euler 0, not 2);
  the result stays all-quad + manifold + inversion-free + spiral-free, which is
  the guarantee the gate enforces. Closing odd rings would require a triangle or a
  T-junction, both of which break the all-quad contract, so it is out of scope.
- **A global feasibility gate** rejects hopelessly tangled maps: if >10% of faces
  fold, `extractQuadMesh` returns `nullptr` (clean failure) rather than
  rasterizing runaway non-manifold output — the plan's "gate M5 behind a
  feasibility check, fall back rather than hard-fail" risk mitigation.
- **Rounded organic blobs need an ARAP untangle continuation.** The
  injectivity-stiffening pass above clears the *isolated* cone-1-ring folds of a
  sphere/cone, but on a rounded organic surface (`tests/assets/Simple.obj`) the
  *exactly-seamless* map folds **~a third of all faces** at once — too many for
  local stiffening, and past the 10% gate, so extraction returned `nullptr`. Root
  cause: M5's seam-consistency penalty (`lam_seam·||B·x_b − A·x_a||²`,
  `lam_seam=1e6`) fights the cross field wherever the field curls; the fold
  fraction scales directly with `lam_seam` (~0% at 0.1, ~34% at 1e6). A single
  low-`lam_seam` solve is injective but not seamless (integers can't lock). The
  fix (`QuantizeParams::untangle_fold_threshold`, default 0.10): after the initial
  seamless solve, if the fold fraction exceeds the threshold, **walk `lam_seam`
  geometrically up from 0.1 → 1e6** (16 steps × 3 inner solves), retargeting every
  face's RHS to the nearest proper rotation of its *realized* gauged Jacobian at
  each step (`rot_all`, pure ARAP). The map starts injective at low seam weight
  and stays injective as the seams tighten back to seamless. Simple.obj then folds
  ~1.5% and extracts a clean all-quad, spiral-free mesh. The fallback is inert on
  inputs already under the threshold (the sphere/cylinder/torus/capcyl fixtures
  never trigger it), so it is a pure rescue path, not a behavior change.
  **Geometry prefiltering is the wrong lever here** (tried and reverted): smoothing
  / decimating / cleaning the *input triangles* does not move the fold fraction,
  because the folds are a property of the field-aligned *parametrization*, not of
  the input tessellation — the cure has to act at the parametrization level (the
  ARAP continuation), not on the mesh going in.

The corrections below are folded into the relevant sections; the headline changes
in the codebase *since the plan was first written*:

- **Dual backend now exists.** sculptcore runs through two interchangeable
  backends behind one `IWasmInterface`: **WASM** (browser) and **native N-API**
  (Electron). Every new C-API symbol must be wired for *both* (WASM export list
  + a hand-written native wrapper) and is parity-guarded by
  `tests/integration/sculptcore_parity.test.ts` in the host repo. The original
  plan predates this — see the revised M6 and the new integration section.
- **Quad remesh is a *global* op — not a brush.** The plan's M6 proposed
  hosting it under the brush command system (`QUAD_REMESH` enum entry). That is
  the wrong model: dynamic topology (also a remesher) shipped as its own
  top-level `source/dyntopo/` module, *not* a brush-enum entry, precisely
  because it is a distinct operation. Quad remesh is global and one-shot
  (whole mesh in → new mesh out), so it follows the **`Mesh_triangulate`
  global-op pattern**, not the per-dab brush pattern. M6 is revised accordingly.
  (Dyntopo is a *local, incremental* remesher run per-dab inside a stroke; quad
  remesh is *global*. Borrow dyntopo's C++ module *packaging* only, never its
  use-case.)
- **New reusable mesh utils landed.** `source/mesh/utils/` gained
  `edge_split.h`, `edge_flip.h`, and `attr_interp.h`. `attr_interp.h`'s
  `interpAttrs(grp, dst, src0, src1, t)` + `AttrRowSnapshot` is the
  attribute-blend primitive M6's quad extraction wants when it spawns new
  vertices (float lerp, int/bool copy, **never** touches TOPO link columns).
- **Spatial query surface grew** (`castScreenCircle` / `castScreenRect` were
  added for picking) but there is **still no closest-point query** — M1's
  `findClosest` task is genuinely still needed.
- **Eigen path confirmed.** The build-wired copy is
  `source/litestl/extern/eigen/include/eigen5/Eigen/` (the one
  `source/litestl/math/matrix.h` includes from); it has the full module set
  (`Sparse`, `SparseLU`, `SparseCholesky`/`SimplicialLDLT`,
  `IterativeLinearSolvers`). The top-level `extern/eigen_dist/` is an **unwired
  duplicate** — do **not** include from it.

---

## Recommended implementation effort

Effort should be dialed **per milestone** — the scaffolding is pattern-following,
but the field / parametrization / quantization core is research-grade
computational geometry where subtle bugs survive weak tests (a "smooth but
*wrong*" cross field passes many checks). Use **Opus** for the whole algorithmic
core (M1–M6); a smaller model is only defensible for pure plumbing.

| Phase | Effort | Why |
|-------|--------|-----|
| Scaffolding — module/CMake, `bindings.cc`, c-api, N-API wrapper, OBJ loader, shape generators, debug verbs, test harness | **medium** | Mechanical; the `dyntopo` + `Mesh_triangulate` templates carry it, and typecheck/parity catch slips. |
| M1 — curvature, feature tag, closest-point | **high** | Real DDG (shape-operator eigendecomp) but textbook, well-bounded. |
| M2 — cross-field solve | **xhigh** | Parallel transport, period jumps, Gauss–Bonnet index bookkeeping — dense with sign/convention traps. |
| M3 — singularity adjustment | **xhigh** | Iterative, heuristic curl reduction; correctness is fuzzy and hard to unit-pin. |
| M4 — seamless parametrization | **xhigh** | Corner UVs + integer-affine transitions; one wrong transition corrupts the whole map. |
| **M5 — quantization** | **max** | The riskiest milestone (see Risks): MIQP-free LP-relax + greedy rounding, and the loop-closure constraint *is* the no-spiral guarantee. Highest payoff for deep reasoning. |
| M6 — extraction + reprojection | **high** | Careful topology + attribute transfer, reprojection-drift watch — but strongly gated by the validator. |
| Test authoring — validator, per-milestone gates, parity, ToolOp | **high** | Correctness matters (the isoline-closure check is load-bearing) but tractable. |

Practical notes: do the **scaffolding phase first** (at medium) so every later
high/max milestone lands against working gates; the dense-math milestones
benefit more from *effort* than from raw token budget — a tight, correct M5
beats a sprawling one. The strong automated gates (isoline-closure validator,
golden snapshots, dual-backend parity, perf budget) are what make medium-effort
scaffolding safe, so spend the reasoning budget on M2–M5.

---

## Critical files and existing utilities to reuse

From the exploration of the codebase:

- **Mesh + attributes**: `source/mesh/mesh.h`, `source/mesh/mesh_types.h`,
  `source/mesh/attribute.h`, `source/mesh/attribute_builtin.h`.
  Use `BuiltinAttr<T, ".remesh.f.theta">`-style declarations for all
  per-element field/parametrization state. Computed (non-user-input)
  intermediate attrs should carry `AttrFlag::TEMP` (like
  `BuiltinAttr<int, ".spatial.v.node", AttrFlag::TEMP>`) so they don't
  serialize into saved meshes — the host repo serializes `LiteMesh` blobs,
  and persisting transient solver state would bloat / break round-trips.
- **Existing utilities** to imitate (header-only, in
  `source/mesh/utils/`): `edge_collapse.h`, `edge_split.h`, `edge_flip.h`,
  `delaunay.h`, `triangulate.h`. Same pattern for the new small-op helpers
  we add. Of particular use to M6: `attr_interp.h` —
  `interpAttrs(grp, dst, src0, src1, t)` + `AttrRowSnapshot` blend every
  non-topology attribute layer onto a freshly-created vertex (float lerp,
  int/bool copy, TOPO link columns never touched). Use it for the
  barycentric attribute transfer when extracting new quad vertices instead
  of hand-rolling per-layer blending.
- **Eigen sparse**: vendored at
  `source/litestl/extern/eigen/include/eigen5/Eigen/` — the build-wired copy
  (`source/litestl/math/matrix.h` already includes from it, e.g.
  `#include "eigen/include/eigen5/Eigen/Core"`). It carries the full module
  set: use `Eigen::SparseMatrix<double>` + `SimplicialLDLT`
  (`Eigen/Sparse` → `Eigen/SparseCholesky`) for SPD field/param solves,
  `SparseLU` where needed, `IterativeLinearSolvers` if a CG fallback helps.
  **Do not** include from the top-level `extern/eigen_dist/` — it is an
  unwired duplicate, not on any include path.
- **Spatial BVH**: `source/spatial/spatial.h` (now has `castRay`,
  `castScreenCircle`, `castScreenRect` — but still **no** closest-point
  query, which we add in M1).
- **Module packaging template**: `source/dyntopo/` is the right shape to
  copy — a dependency-light header core (`dyntopo.h`, spatial/brush/meshlog-
  free) plus an out-of-line `source/dyntopo/bindings.cc` (param/stats
  structs bound with `BIND_STRUCT_*`, enums via `Bind<T>()`), registered in
  `source/core/bindings.cc::initBindings` next to
  `sculptcore::dyntopo::registerBindings(manager)`. **Caveat:** dyntopo is a
  *local, incremental* remesher (per-dab); quad remesh is a *global* op.
  Borrow the packaging, not the use-case — there is no brush-enum entry.
- **Global mesh-op exposure** (the model for the user-facing op, replacing
  the original "brush command" idea): `Mesh_triangulate` in
  `source/mesh/c-api/mesh_c_api.cc` is a whole-mesh topology change exposed
  as a plain `extern "C"` symbol — listed in `source/mesh/CMakeLists.txt`'s
  `WASM_SYMBOLS` block, hand-wrapped for native in
  `source/napi/napi_mesh_vdm.cc` (`NapiRuntime::MeshTriangulate` +
  `define(exports, "meshTriangulate", …)`). Quad remesh mirrors this (see
  revised M6).
- **Debug app verb registry**: `source/debug/script.cc::execVerb` — a chain
  of `if (verb == "...")` blocks (the `dyntopo` verb lives there). Every
  milestone gets one or more verbs here so we can drive it from `.txt`
  scripts.
- **C API + bindings**: new module gets `source/remesh/bindings.{h,cc}`
  (model: `source/dyntopo/bindings.cc`) registered via
  `source/core/bindings.cc::initBindings`, and `source/remesh/c-api/
  remesh_c_api.cc` for the `extern "C"` entry point. **Both backends:** add
  the symbol to the module's `WASM_SYMBOLS` CMake list *and* hand-write a
  native N-API wrapper in `source/napi/napi_mesh_vdm.cc` (see M6 + the
  integration section).
- **Tests**: `tests/test_mesh.cc` is the reference shape (GTest-style,
  native only). Each milestone adds a `tests/test_remesh_<phase>.cc` wired
  into `tests/CMakeLists.txt`; follow the dyntopo regression gates
  (`test_dyntopo_cascade` / `_budget` / `_smooth`) for the style.

---

## Module layout

```
source/remesh/
  CMakeLists.txt
  remesh.h / remesh.cc           -- top-level entry: QuadRemesh(mesh, params) → mesh
  remesh_params.h                -- parameter struct (target_edge_len, density attr name, ...)
  bindings.{h,cc}                -- TS/Embind surface
  c-api/
    remesh_c_api.cc              -- extern "C" wrappers for WASM
  field/
    cross_field.{h,cc}           -- 4-PolyVector solve (M2)
    curvature.{h,cc}             -- principal curvature estimator (M1)
    feature_tag.{h,cc}           -- sharp-edge + boundary tagging (M1)
    constraints.{h,cc}           -- user strokes + pole pins (M2)
    singularity_adjust.{h,cc}    -- iterative adjustment (M3)
  param/
    cut_graph.{h,cc}             -- tree connecting singularities (M4)
    seamless_param.{h,cc}        -- least-squares (u,v) on cut surface (M4)
  quantize/
    t_mesh.{h,cc}                -- T-mesh built from seamless param (M5)
    quantize_ilp.{h,cc}          -- LP relaxation + rounding (M5)
  extract/
    quad_extract.{h,cc}          -- pull back integer grid → quad faces (M6)
    reproject.{h,cc}              -- BVH closest-point snap (uses M1) (M6)
tests/
  test_remesh_curvature.cc       -- M1
  test_remesh_field.cc           -- M2
  test_remesh_singularity.cc     -- M3
  test_remesh_param.cc           -- M4
  test_remesh_quantize.cc        -- M5
  test_remesh_extract.cc         -- M6 end-to-end (full remeshValidate; AnimeGirl2.obj spiral case)
  test_remesh_perf.cc            -- gated perf budget (100k sphere), like test_dyntopo_budget
  obj_load.h                     -- tests-only OBJ importer (v/f → make_vertex/make_face, fan-tri); loads assets/AnimeGirl2.obj (prereq)
  assets/AnimeGirl2.obj          -- dense character mesh; M6 spiral-elimination stress fixture
source/mesh/utils/
  closest_point.h                -- BVH closest-point (lives with mesh utils since it's a general op, called from extract/reproject.cc) (M1)
  mesh_validate.h                -- promoted from debug checkManifold; remeshValidate(mesh) → Report (all-quad / manifold / Euler / inversions / isoline-closure / singularity inventory). Shared by every test + debug verbs. (prereq, alongside M1)
source/mesh/
  mesh_shapes.{h,cc}             -- EXTEND: add makeGrid/makeCylinder/makeTorus/makeUVSphere next to createCube (extern "C" + WASM_SYMBOLS); test/debug fixtures (prereq)
```

The CMake target `remesh` depends on `mesh`, `spatial`, `math`, `util`,
`binding`, `gpu` (uniform-block style usage if we render the field
overlay); wired into `source/CMakeLists.txt` next to the other modules.

---

## Attribute schema

All persistent state lives on the input mesh as builtin attributes so
intermediate stages are debuggable and visualizable.

| Domain  | Name                          | Type    | Stage | Meaning |
|---------|-------------------------------|---------|-------|---------|
| vertex  | `.remesh.v.kmin_dir`          | float3  | M1    | min principal curvature direction |
| vertex  | `.remesh.v.kmax_dir`          | float3  | M1    | max principal curvature direction |
| vertex  | `.remesh.v.k`                 | float2  | M1    | (kmin, kmax) magnitudes |
| vertex  | `.remesh.v.density`           | float   | input | user density (default 1.0) |
| vertex  | `.remesh.v.pole_index`        | int8    | input | 0 = none, ±1 = +/− index/4, etc. user-pinned |
| edge    | `.remesh.e.is_sharp`          | bool    | M1    | dihedral above threshold |
| edge    | `.remesh.e.is_boundary`       | bool    | M1    | only one corner |
| face    | `.remesh.f.stroke_dir`        | float3  | input | user direction stroke; zero if absent |
| face    | `.remesh.f.theta`             | float   | M2    | cross-field angle in face's tangent frame, mod π/2 |
| face    | `.remesh.f.u`                 | float2  | M4    | seamless (u,v) at the face origin |
| corner  | `.remesh.c.uv`                | float2  | M4    | (u,v) at each corner (per-side, so cuts can disagree) |
| edge    | `.remesh.e.period`            | int8    | M2    | period jump 0..3 across the edge |
| edge    | `.remesh.e.translation`       | float2  | M4    | translation across the edge (pre-quantize) |
| edge    | `.remesh.e.translation_q`     | int2    | M5    | quantized integer translation |

User input attributes (`density`, `pole_index`, `stroke_dir`) are written
by the brush UI (or by debug-app verbs); the rest are computed.

---

