#include "napi_exports.h"

#include <cstdio>

#include "napi_log.h"

// --- console.log sink for sc_napi_log (napi_log.h) --------------------------
// Installed at module init (installExports) via sc_napi_set_sink.
// N-API calls must happen on the JS thread; the brush/remesh/host paths run
// synchronously there. We fall back to stderr if env/console are unavailable or
// an exception is already in flight (which would swallow the console.log call).
namespace {
napi_env g_logEnv = nullptr;
napi_ref g_consoleRef = nullptr; // strong ref to the global `console`

void logToStderr(const char *msg)
{
  std::fputs(msg, stderr);
  std::fputc('\n', stderr);
  std::fflush(stderr);
}

void consoleSink(const char *msg)
{
  napi_env env = g_logEnv;
  if (!env || !g_consoleRef) {
    logToStderr(msg);
    return;
  }
  napi_handle_scope scope;
  if (napi_open_handle_scope(env, &scope) != napi_ok) {
    logToStderr(msg);
    return;
  }
  bool pending = false;
  napi_is_exception_pending(env, &pending);
  if (pending) {
    logToStderr(msg);
    napi_close_handle_scope(env, scope);
    return;
  }
  napi_value console = nullptr, logFn = nullptr;
  napi_get_reference_value(env, g_consoleRef, &console);
  if (console && napi_get_named_property(env, console, "log", &logFn) == napi_ok) {
    napi_value arg = nullptr, ret = nullptr;
    napi_create_string_utf8(env, msg, NAPI_AUTO_LENGTH, &arg);
    napi_call_function(env, console, logFn, 1, &arg, &ret);
    // Don't let a logging failure poison the caller's env.
    bool threw = false;
    napi_is_exception_pending(env, &threw);
    if (threw) {
      napi_value err = nullptr;
      napi_get_and_clear_last_exception(env, &err);
    }
  } else {
    logToStderr(msg);
  }
  napi_close_handle_scope(env, scope);
}
} // namespace

namespace sculptcore::napi {

void installExports(Runtime *rt, napi_value exports)
{
  napi_env env = rt->env();
  auto define = [&](const char *name, napi_callback cb) {
    napi_value fn;
    napi_create_function(env, name, NAPI_AUTO_LENGTH, cb, rt, &fn);
    napi_set_named_property(env, exports, name, fn);
  };

  // Route sc_napi_log / sc_napi_logf (napi_log.h) to the renderer's DevTools
  // console — visible regardless of how Electron plumbs child-process stdout.
  g_logEnv = env;
  {
    napi_value global = nullptr, console = nullptr;
    napi_get_global(env, &global);
    if (napi_get_named_property(env, global, "console", &console) == napi_ok) {
      napi_create_reference(env, console, 1, &g_consoleRef);
    }
  }
  sc_napi_set_sink(&consoleSink);

  // IMPORTANT: expose these in makeNativeInterface in typescript/api/nativeManager.ts,
  // see that function's doc comment

  define("version", Version);
  define("bindingCount", BindingCount);
  define("structNames", StructNames);
  define("structInfo", StructInfo);
  define("vectorView", VectorView);
  define("vectorItems", VectorItems);
  define("intVectorAssign", IntVectorAssign);
  define("floatVectorAssign", FloatVectorAssign);
  define("pointerBytes", PointerBytes);
  define("objectAddress", ObjectAddress);
  define("meshCreateCube", MeshCreateCube);
  define("meshMakeUVSphere", MeshMakeUVSphere);
  define("meshMakeGrid", MeshMakeGrid);
  define("meshBuildSpatialTree", MeshBuildSpatialTree);
  define("spatialTreeFree", SpatialTreeFree);
  define("meshFree", MeshFree);
  define("meshTriangulate", MeshTriangulate);
  define("meshQuadRemesh", MeshQuadRemesh);
  define("meshSerialize", MeshSerialize);
  define("meshSerializeRaw", MeshSerializeRaw);
  define("meshDeserialize", MeshDeserialize);
  define("vdmStoreNew", VdmStoreNew);
  define("vdmStoreFree", VdmStoreFree);
  define("meshVdmSplatDab", MeshVdmSplatDab);
  define("meshVdmSplatDabLogged", MeshVdmSplatDabLogged);
  define("meshVdmApplyToVerts", MeshVdmApplyToVerts);
  define("vdmStoreSerialize", VdmStoreSerialize);
  define("vdmStoreDeserialize", VdmStoreDeserialize);
  define("vdmStoreRestoreBlob", VdmStoreRestoreBlob);
  define("spatialTreeFillDetailCarrier", SpatialTreeFillDetailCarrier);
  define("meshUpdateFrames", MeshUpdateFrames);
  define("meshLayerSetWeight", MeshLayerSetWeight);
  define("meshLayerSetEnabled", MeshLayerSetEnabled);
  define("meshLayerSetFrozen", MeshLayerSetFrozen);
  define("meshLayerRemove", MeshLayerRemove);
  define("meshSetActiveEditLayer", MeshSetActiveEditLayer);
  define("meshLayerFold", MeshLayerFold);
  define("vdmLastSplatClamped", VdmLastSplatClamped);
  define("multiresNew", MultiresNew);
  define("multiresFree", MultiresFree);
  define("multiresSetActiveLevel", MultiresSetActiveLevel);
  define("multiresActiveMesh", MultiresActiveMesh);
  define("multiresActiveTree", MultiresActiveTree);
  define("multiresWriteback", MultiresWriteback);
  define("multiresDownRefit", MultiresDownRefit);
  define("multiresSerializeStore", MultiresSerializeStore);
  define("multiresCaptureToVdm", MultiresCaptureToVdm);
  define("multiresRestoreStore", MultiresRestoreStore);
  define("spatialTreeSetRequestedAttrs", SpatialTreeSetRequestedAttrs);
  define("spatialTreeSetDrawShader", SpatialTreeSetDrawShader);
  define("spatialTreeGetMissingAttrSlots", SpatialTreeGetMissingAttrSlots);
  define("spatialTreeRefreshRequestedAttrs", SpatialTreeRefreshRequestedAttrs);
  define("gpuBrushBeginStroke", GpuBrushBeginStroke);
  define("gpuBrushFree", GpuBrushFree);
  define("gpuBrushKernelName", GpuBrushKernelName);
  define("gpuBrushInfo", GpuBrushInfo);
  define("gpuBrushMarshalDab", GpuBrushMarshalDab);
  define("gpuBrushData", GpuBrushData);
  define("gpuBrushApplyCo", GpuBrushApplyCo);
  define("gpuBrushEndStroke", GpuBrushEndStroke);
  define("printAllocBlocks", PrintAllocBlocks);
  define("formatBlock", FormatBlock);
  define("formatBlocks", FormatBlocks);
  define("testPrint", TestPrint);
  define("redirectStdout", RedirectStdout);
  define("crashTest", CrashTest);
}

} // namespace sculptcore::napi
