// sculptcore's own N-API exports, installed next to the ones litestl's binding
// runtime provides (litestl/binding/napi). litestl builds the JS classes, members,
// methods and constructors from the binding descriptors. The callbacks here cover the
// engine's C API, bulk data reads and diagnostics.
//
// Each callback receives the litestl Runtime as its callback data.

#pragma once

#include <node_api.h>

#include "litestl/binding/napi/napi_runtime.h"

namespace sculptcore::napi {

namespace binding = litestl::binding;
namespace types = litestl::binding::types;
using litestl::binding::napi::Runtime;
using litestl::binding::napi::Wrapped;

/** Installs every callback below on `exports` and routes sc_napi_log to the JS
 * console. Call it after `rt->installExports(exports)`. */
void installExports(Runtime *rt, napi_value exports);

napi_value Version(napi_env, napi_callback_info);
napi_value BindingCount(napi_env, napi_callback_info);
napi_value StructNames(napi_env, napi_callback_info);
napi_value StructInfo(napi_env, napi_callback_info);
/** vectorItems(vec) returns a live array-like view of a bound Vector's elements, or
 * undefined when `vec` is not a bound Vector. The caller keeps `vec` alive. */
napi_value VectorItems(napi_env, napi_callback_info);
/** vectorView(obj, member?) returns a typed array holding the elements of a bound
 * Vector, or of the Vector member of `obj` named `member`. It is a copy where the
 * V8 sandbox forbids external buffers. */
napi_value VectorView(napi_env, napi_callback_info);
// intVectorAssign(vec, data) -> replace a Vector<int>'s contents from a JS
// array. The JS->C++ direction; without it bound Vector params are out-params
// only (see binding.cc IntVector_assign).
napi_value IntVectorAssign(napi_env, napi_callback_info);
// floatVectorAssign(vec, data) -> the Vector<float> sibling, for the seams
// that hand C++ a computed coordinate set (the UV editor's scatter).
napi_value FloatVectorAssign(napi_env, napi_callback_info);
// pointerBytes(boundObj, memberName, byteLen) -> Uint8Array over the bytes a
// raw-pointer member (e.g. gpu::Buffer.data) points at — the native bulk-data
// read (the pointer never crosses to JS as a number).
napi_value PointerBytes(napi_env, napi_callback_info);
// objectAddress(boundObj) -> the wrapped C++ address as an opaque JS-number
// identity key (never dereferenced; for caches keyed by object identity).
napi_value ObjectAddress(napi_env, napi_callback_info);
// Native factory free-functions (Workstream C): create/operate on real engine
// objects, wrapping the returned pointers as bound objects.
napi_value MeshCreateCube(napi_env, napi_callback_info);
// meshMakeUVSphere(rings, segs, radius) -> Mesh; UV-sphere primitive.
napi_value MeshMakeUVSphere(napi_env, napi_callback_info);
// meshMakeGrid(nx, ny, size) -> Mesh; flat +Z quad grid (add-plane primitive).
napi_value MeshMakeGrid(napi_env, napi_callback_info);
napi_value MeshBuildSpatialTree(napi_env, napi_callback_info);
napi_value SpatialTreeFree(napi_env, napi_callback_info);
napi_value MeshFree(napi_env, napi_callback_info);
// meshTriangulate(mesh) -> void; fan-triangulate every n-gon in place.
napi_value MeshTriangulate(napi_env, napi_callback_info);
// meshQuadRemesh(mesh, params) -> Mesh; feature-aligned quad remesh.
napi_value MeshQuadRemesh(napi_env, napi_callback_info);
// meshSerialize(mesh) -> Uint8Array; meshDeserialize(bytes) -> Mesh wrapper.
// The versioned, lz4hc-compressed blob (mesh/c-api serializeMesh/deserializeMesh).
napi_value MeshSerialize(napi_env, napi_callback_info);
// The uncompressed column payload only (autosave worker compresses off-thread).
napi_value MeshSerializeRaw(napi_env, napi_callback_info);
napi_value MeshDeserialize(napi_env, napi_callback_info);
// VDM engine seam (vdm/c-api/vdm_c_api.cc; displacementAndSubSurf.md V3).
// vdmStoreNew(resolution, tileSize) -> bound VdmStore wrapper (non-owning;
// free via vdmStoreFree, which nulls the wrapper like meshFree).
napi_value VdmStoreNew(napi_env, napi_callback_info);
napi_value VdmStoreFree(napi_env, napi_callback_info);
// meshVdmSplatDab(mesh, tree, store, cx,cy,cz, nx,ny,nz, radius, strength,
// alpha, invert) -> texels touched. Writes texels only; moves no vertex.
napi_value MeshVdmSplatDab(napi_env, napi_callback_info);
napi_value MeshVdmSplatDabLogged(napi_env, napi_callback_info);
napi_value MeshVdmApplyToVerts(napi_env, napi_callback_info);
napi_value VdmStoreSerialize(napi_env, napi_callback_info);
napi_value VdmStoreDeserialize(napi_env, napi_callback_info);
napi_value VdmStoreRestoreBlob(napi_env, napi_callback_info);
// vdmLastSplatClamped() -> texelsClamped of this thread's most recent splat
// (the X1 add-a-level prompt signal).
napi_value VdmLastSplatClamped(napi_env, napi_callback_info);
// spatialTreeFillDetailCarrier(tree, carrier) -> void (0 = GEOM, 1 = VDM).
napi_value SpatialTreeFillDetailCarrier(napi_env, napi_callback_info);
// meshUpdateFrames(mesh) -> void; recalc normals + F3 frames (splat prereq).
napi_value MeshUpdateFrames(napi_env, napi_callback_info);
// Sculpt-layer settings mutators, meshLayerSet*(mesh, li[, value]) -> void
// (displace/c-api displace_c_api.cc; V5). Each keeps evaluated v.co current;
// the caller owns any undo bracket (re-applying the prior value undoes).
napi_value MeshLayerSetWeight(napi_env, napi_callback_info);
napi_value MeshLayerSetEnabled(napi_env, napi_callback_info);
napi_value MeshLayerSetFrozen(napi_env, napi_callback_info);
napi_value MeshLayerRemove(napi_env, napi_callback_info);
// meshSetActiveEditLayer(mesh, li) -> int (V2 edit target; -1 clears) and
// meshLayerFold(mesh) -> void (fold the target's delta; idempotent).
napi_value MeshSetActiveEditLayer(napi_env, napi_callback_info);
napi_value MeshLayerFold(napi_env, napi_callback_info);
// Multires seam (subdiv/c-api/subdiv_c_api.cc; displacementAndSubSurf S).
// multiresNew(cage, levels, leafLimit, depthLimit, gpuTriTarget) -> bound
// Multires wrapper (non-owning; free via multiresFree, which nulls it).
napi_value MultiresNew(napi_env, napi_callback_info);
napi_value MultiresFree(napi_env, napi_callback_info);
// multiresSetActiveLevel(mr, level) -> active level after the switch.
napi_value MultiresSetActiveLevel(napi_env, napi_callback_info);
// multiresActiveMesh/Tree(mr) -> NON-owning bound Mesh / SpatialTree views
// of the active level's slot (the stack owns both; never free them).
napi_value MultiresActiveMesh(napi_env, napi_callback_info);
napi_value MultiresActiveTree(napi_env, napi_callback_info);
// multiresWriteback/DownRefit(mr, level) -> changed vert count.
napi_value MultiresWriteback(napi_env, napi_callback_info);
napi_value MultiresDownRefit(napi_env, napi_callback_info);
// multiresSerializeStore(mr) -> Uint8Array; multiresRestoreStore(mr, bytes)
// -> boolean (invalidates all levels; re-set the active level after).
napi_value MultiresSerializeStore(napi_env, napi_callback_info);
napi_value MultiresCaptureToVdm(napi_env, napi_callback_info);
napi_value MultiresRestoreStore(napi_env, napi_callback_info);
// M5 requested-attribute bridge (spatial/c-api setTree*). Strings + JS arrays
// are marshalled here rather than by the generic method binding, through
// dedicated extern "C" calls like the Mesh_* factories.
// spatialTreeSetRequestedAttrs(tree, count, namesJoined, srcTypes, elemSizes,
//   slots, domains, defaultKinds) — the int args are Int32Arrays.
napi_value SpatialTreeSetRequestedAttrs(napi_env, napi_callback_info);
// spatialTreeSetDrawShader(tree, wgsl:string)
napi_value SpatialTreeSetDrawShader(napi_env, napi_callback_info);
// spatialTreeGetMissingAttrSlots(tree) -> number[]
napi_value SpatialTreeGetMissingAttrSlots(napi_env, napi_callback_info);
// spatialTreeRefreshRequestedAttrs(tree) -> void (force buffer rebuild on layer change)
napi_value SpatialTreeRefreshRequestedAttrs(napi_env, napi_callback_info);

// litestl allocator introspection (binding.cc LSTL_*).
// printAllocBlocks(includePermanent) -> void (dumps live blocks to the log sink).
napi_value PrintAllocBlocks(napi_env, napi_callback_info);
// formatBlock(boundObj) -> string describing the allocation backing the wrapped
// object. Wraps the LSTL_FormatBlock/LSTL_FreeFormatBlocks heap-string pair (the
// raw char* never crosses into JS).
napi_value FormatBlock(napi_env, napi_callback_info);
// formatBlocks(printPermanent) -> string describing every live block (same
// heap-string pair as formatBlock).
napi_value FormatBlocks(napi_env, napi_callback_info);
// testPrint(msg?) -> void. Writes msg (default a fixed marker) straight to the
// process stdout (fd 1) from C++ — the smoke test for whether native-side
// stdout reaches the launched NW.js process's captured output.
napi_value TestPrint(napi_env, napi_callback_info);
// redirectStdout(path) -> boolean. freopen()s the C stdout stream onto `path`.
// In the NW.js renderer fd 0/1/2 are closed (EBADF), so a bare printf vanishes;
// this gives stdout a real (unbuffered) fd the launcher can read back, the
// standard Windows GUI-subsystem stdout workaround.
napi_value RedirectStdout(napi_env, napi_callback_info);
// GPU brush-stroke seam (brush/c-api/gpu_brush_c_api.cc). The session handle
// crosses as a napi external (opaque; freed by endStroke/free, never GC).
// gpuBrushBeginStroke(mesh, tree, brush, meshLog, tool) -> external | undefined
napi_value GpuBrushBeginStroke(napi_env, napi_callback_info);
napi_value GpuBrushFree(napi_env, napi_callback_info);
// gpuBrushKernelName(s) -> string
napi_value GpuBrushKernelName(napi_env, napi_callback_info);
// gpuBrushInfo(s, which) -> number (GpuBrushInfoWhich selectors)
napi_value GpuBrushInfo(napi_env, napi_callback_info);
// gpuBrushMarshalDab(s, cx,cy,cz, nx,ny,nz, radius, filterRadius, mirrorIdx,
// nonaccum) -> workgroup chunk count
napi_value GpuBrushMarshalDab(napi_env, napi_callback_info);
// gpuBrushData(s, which) -> Uint8Array copy (GpuBrushDataWhich selectors)
napi_value GpuBrushData(napi_env, napi_callback_info);
// gpuBrushApplyCo(s, co: Float32Array) -> void; per-dab readback apply
napi_value GpuBrushApplyCo(napi_env, napi_callback_info);
// gpuBrushEndStroke(s, co: Float32Array|null, no: Float32Array|null) -> void
napi_value GpuBrushEndStroke(napi_env, napi_callback_info);
// crashTest() -> void. Crashpad self-test: null-derefs inside sculptcore_node
// so a minidump faults in native code, proving the CodeView PDB symbolicates
// C++ frames. Driven by the harness --apptest-crash flag (see crashpad.md).
napi_value CrashTest(napi_env, napi_callback_info);

} // namespace sculptcore::napi
