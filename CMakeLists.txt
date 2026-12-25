cmake_minimum_required(VERSION 3.15)
project(sculptcore C CXX)

set(CMAKE_CXX_STANDARD_REQUIRED true)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_SOURCE_FILE_EXTENSIONS .cc .cpp)

if (WIN32)
add_compile_options(-D_CRT_SECURE_NO_DEPRECATE -D_CRT_SECURE_NO_WARNINGS)
endif()

if (NOT BUILD_WASM) 
	include(CTest)
endif()

option(WITH_MESHLOG_ABSEIL_HASHMAP "Use absl::flat_hash_map in meshlog" OFF)

# The native Vulkan GPU backend (source/vulkan/) + the GLFW/ImGui debug app and
# the debug_core-backed tests. OFF drops the Vulkan SDK requirement entirely:
# the shipped libs (sculptcore, sculptcore_capi) render through source/webgpu ->
# wgpu-native, not Vulkan, so they build and run without it. Default ON to keep
# the interactive/debug workflow available for local dev.
option(WITH_VULKAN "Build the native Vulkan backend + debug app (needs Vulkan SDK)" ON)

if (WITH_MESHLOG_ABSEIL_HASHMAP)
  add_compile_definitions(-DMESHLOG_ABSEIL_HASHMAP)
endif()

# we don't currently rely on abseil for anything,
# but occasionally it's useful for reference
if (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/extern/abseil-cpp")
  set(WITH_ABSEIL ON)
else()
  set(WITH_ABSEIL OFF)
endif()

if (WITH_ABSEIL)
  add_compile_definitions(-DSCULPTCORE_WITH_ABSEIL)
endif()

#enable_testing()
if (BUILD_WASM)
	add_compile_options(-DWASM -Wno-invalid-offsetof )

	if (CMAKE_BUILD_TYPE STREQUAL "Debug")
		add_compile_options(-fsanitize=address)
    # do not use debug allocator together with asan
    add_compile_options(-DNO_DEBUG_ALLOC)
		add_link_options(-fsanitize=address)
		add_link_options(-sINITIAL_MEMORY=943718400)
  else()
    #add_link_options(-sINITIAL_MEMORY=943718400)
	endif()

  add_link_options(-sALLOW_MEMORY_GROWTH=1)
  # Emscripten's default main-thread stack is 64KB, which the Eigen-heavy quad
  # remesher overflows — silently (no STACK_OVERFLOW_CHECK), corrupting the static
  # data below __stack_low. 8MB is a standard stack and stays < INITIAL_MEMORY.
  add_link_options(-sSTACK_SIZE=8388608)
  add_link_options(-sSHARED_MEMORY=1)
  add_link_options(-pthread)
  add_compile_options(-pthread)
  add_link_options(-sEXPORTED_RUNTIME_METHODS=wasmMemory)
  add_link_options(-sIMPORTED_MEMORY=1)
else()
  if (NOT MSVC)
    add_compile_options( -Wno-invalid-offsetof )
  endif()
  if (WIN32)
    add_compile_options( -DWIN32 )
  endif()

  # Crashpad symbolication: the Node addon build (cmake-js → CMAKE_JS_VERSION)
  # must carry CodeView debug info + a linked PDB so a minidump's sculptcore C++
  # frames resolve. clang++ targets the MSVC ABI but defaults -g to DWARF, which
  # cdb/WinDbg can't walk; -gcodeview switches the format and /DEBUG emits the
  # PDB. Set at directory scope (before add_subdirectory) so every module's
  # CodeView lands in the single addon PDB at link. MSVC RelWithDebInfo already
  # produces a PDB, so this is clang-only. See documentation/plans/crashpad.md.
  if (DEFINED CMAKE_JS_VERSION AND WIN32 AND NOT MSVC)
    add_compile_options(-g -gcodeview)
    add_link_options(LINKER:/DEBUG)
  endif()
endif()

# --- Windows runtime-DLL staging -------------------------------------------
# A small registry of DLLs that must sit next to every binary we build on
# Windows so they run without a separate install / PATH entry: the asan runtime
# (WITH_ASAN, below) and the LLVM OpenMP runtime that the clang-built OpenBLAS/
# CHOLMOD deps need under MSVC (extern/CMakeLists.txt). Subdirectories register
# DLLs with sculptcore_add_runtime_dll(); the add_executable override stages the
# whole set into each exe's dir (a top-level POST_BUILD can only attach to
# same-directory targets, so we hook at creation time). SHARED/MODULE libs call
# sculptcore_stage_runtime_dlls() explicitly.
set_property(GLOBAL PROPERTY SCULPTCORE_RUNTIME_DLLS "")

function(sculptcore_add_runtime_dll path)
  if (EXISTS "${path}")
    set_property(GLOBAL APPEND PROPERTY SCULPTCORE_RUNTIME_DLLS "${path}")
  endif()
endfunction()

function(sculptcore_stage_runtime_dlls target)
  get_property(_dlls GLOBAL PROPERTY SCULPTCORE_RUNTIME_DLLS)
  foreach(_dll IN LISTS _dlls)
    add_custom_command(TARGET ${target} POST_BUILD
      COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_dll}" "$<TARGET_FILE_DIR:${target}>"
      VERBATIM)
  endforeach()
endfunction()

if (WIN32)
  function(add_executable name)
    _add_executable(${name} ${ARGN})
    if (NOT "IMPORTED" IN_LIST ARGN AND NOT "ALIAS" IN_LIST ARGN)
      sculptcore_stage_runtime_dlls(${name})
    endif()
  endfunction()
endif()

option(WITH_ASAN "Enable Address Sanitizer" OFF)

if (WITH_ASAN)
    # Release CRT (dll), NOT dll_dbg: the MSVC debug-CRT _CRTDBG heap fights
    # ASan's allocator interceptors and aborts with a spurious bad-free in CRT
    # initterm before main() even runs. Both toolchains link the *dynamic* asan
    # runtime (clang_rt.asan_dynamic-x86_64.dll), staged beside each binary below.
    if (MSVC)
      add_compile_options(/fsanitize=address)
      # Pin the release dynamic CRT; clang spells this -fms-runtime-lib=dll.
      set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")
    else()
      add_compile_options(-fsanitize=address)
      add_link_options(-fsanitize=address)
      add_link_options(-fms-runtime-lib=dll -shared-libsan)
      add_compile_options(-fms-runtime-lib=dll -shared-libsan)
    endif()

    # Stage the asan runtime DLL next to every binary so they run without a
    # separate install / PATH entry. clang reports the path via --print-file-name;
    # MSVC ships it alongside cl.exe in the toolset bin dir.
    if (WIN32)
      if (MSVC)
        get_filename_component(_msvc_bindir "${CMAKE_CXX_COMPILER}" DIRECTORY)
        set(SCULPTCORE_ASAN_DLL "${_msvc_bindir}/clang_rt.asan_dynamic-x86_64.dll")
      else()
        execute_process(
          COMMAND "${CMAKE_CXX_COMPILER}" --print-file-name=clang_rt.asan_dynamic-x86_64.dll
          OUTPUT_VARIABLE SCULPTCORE_ASAN_DLL
          OUTPUT_STRIP_TRAILING_WHITESPACE)
      endif()
      if (NOT EXISTS "${SCULPTCORE_ASAN_DLL}")
        message(WARNING "WITH_ASAN: clang_rt.asan_dynamic-x86_64.dll not found (got '${SCULPTCORE_ASAN_DLL}')")
      else()
        message(STATUS "WITH_ASAN: shared asan runtime = ${SCULPTCORE_ASAN_DLL}")
        sculptcore_add_runtime_dll("${SCULPTCORE_ASAN_DLL}")
      endif()
    endif()
endif()

if (NOT MSVC)
  add_compile_options(-Wno-parentheses-equality)
endif()


set(CMAKE_OPTIMIZE_DEPENDENCIES true)

# Native build links the per-module static libs into libsculptcore.so;
# without -fPIC the static archives can't be relocated into the shared
# object. (Harmless on WASM, where everything is a static archive.)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# sbrush DSL — brush compute compiler. See documentation/brush_compute_dsl.md
# and the Wave 1 plan in .claude/plans/.
option(SBRUSH_BACKEND_CPP    "Emit C++ brush kernels (reference)"                ON)
option(SBRUSH_BACKEND_WGSL   "Emit WGSL kernels + tint validate"                 OFF)
option(SBRUSH_BACKEND_SPIRV  "Emit SPIR-V kernels + spirv-val"                   OFF)
option(SBRUSH_BACKEND_CUDA   "Emit CUDA kernels + clang device-only gate"        OFF)
option(SBRUSH_BACKEND_HIP    "Emit HIP kernels + clang device-only gate"         OFF)
option(SBRUSH_BACKEND_OPENCL "Emit OpenCL C kernels + clspv/poclcc"              OFF)
option(SBRUSH_VALIDATE_ALL   "Run external validators on every emit"             OFF)
option(SBRUSH_WEBGPU_COMPUTE "Build the native WebGPU (wgpu-native) compute brush backend into debug_app" OFF)

# Extra (out-of-repo) sbrush kernel dirs — semicolon-separated absolute paths.
# Each dir's *.sbrush files are compiled in-build and registered after the
# built-ins (native targets only; sbrushc doesn't exist under BUILD_WASM).
# Outputs land in <build>/sbrush_extra/gen — the source tree stays clean. The
# define + include dir are build-wide so every TU agrees on the extras (an
# __has_include gate could diverge per-TU). See "Extra kernel dirs" in
# documentation/brush_compute.md.
set(SCULPTCORE_EXTRA_KERNEL_DIRS "" CACHE STRING
    "Extra sbrush kernel dirs (semicolon-separated absolute paths), compiled + registered in-build")
if (SCULPTCORE_EXTRA_KERNEL_DIRS)
  if (BUILD_WASM)
    message(WARNING "SCULPTCORE_EXTRA_KERNEL_DIRS is native-only; ignored under BUILD_WASM")
  else()
    include_directories("${CMAKE_BINARY_DIR}/sbrush_extra/gen")
    add_compile_definitions(SCULPTCORE_EXTRA_BRUSHES=1)
    # Every consumer of the generated headers reaches them through its
    # (transitive) link on the brush lib, whose sbrush-extra dependency emits
    # them. OPTIMIZE_DEPENDENCIES prunes exactly those static-lib ordering
    # edges, so a consumer TU could compile before the headers exist — trade
    # a little parallelism for correct ordering while extras are enabled.
    set(CMAKE_OPTIMIZE_DEPENDENCIES false)
  endif()
endif()

# Permanent #if-guarded edge-collapse self-check + neighborhood capture
# (source/mesh/utils/collapse_debug.h). OFF = inert. ON makes every collapse
# snapshot its 2-ring patch and dump a replayable OBJ when a hole/non-manifold
# edge appears. Dump dir via $SCULPTCORE_COLLAPSE_DEBUG_DIR (default cwd).
option(SCULPTCORE_COLLAPSE_DEBUG "Edge-collapse defect capture (debug only)" OFF)
if (SCULPTCORE_COLLAPSE_DEBUG)
  add_compile_definitions(SCULPTCORE_COLLAPSE_DEBUG=1)
endif()

include("build_files/macros.cmake")
include("source/litestl/build_files/macros.cmake")

# Backend toolchain probes — gated per-backend inside the include so
# disabling all GPU backends keeps the configure short and offline.
if (SBRUSH_BACKEND_WGSL OR SBRUSH_BACKEND_SPIRV OR SBRUSH_BACKEND_CUDA
    OR SBRUSH_BACKEND_HIP OR SBRUSH_BACKEND_OPENCL)
  include("build_files/sbrush_toolchains.cmake")
endif()

if (NOT BUILD_WASM AND WITH_VULKAN)
  # Vulkan headers + loader from the system Vulkan SDK. Found here at the
  # root so the Vulkan::Vulkan imported target is visible to every
  # subdirectory that links it (source/vulkan/, source/debug/). Gated on
  # WITH_VULKAN — the shipped libs don't use it (see the option above).
  find_package(Vulkan REQUIRED)
endif()

# litestl builds its N-API runtime (binding_napi) when it finds node_api.h under
# LITESTL_NODE_API_HEADERS/include. cmake-js supplies the host runtime's headers in
# another layout, so copy the N-API ones into the layout litestl expects.
if (DEFINED CMAKE_JS_VERSION)
  set(_napi_headers "${CMAKE_BINARY_DIR}/node-api-headers")
  foreach(_name node_api.h node_api_types.h js_native_api.h js_native_api_types.h)
    set(_found "")
    foreach(_dir IN LISTS CMAKE_JS_INC)
      if (EXISTS "${_dir}/${_name}")
        set(_found "${_dir}/${_name}")
        break()
      endif()
    endforeach()
    if (NOT _found)
      message(FATAL_ERROR "${_name} not found in CMAKE_JS_INC (${CMAKE_JS_INC})")
    endif()
    configure_file("${_found}" "${_napi_headers}/include/${_name}" COPYONLY)
  endforeach()
  set(LITESTL_NODE_API_HEADERS "${_napi_headers}" CACHE PATH "" FORCE)
endif()

add_subdirectory(extern)
add_subdirectory(source)

if (NOT BUILD_WASM)
	add_subdirectory(tests)
endif()

if (BUILD_WASM)
	set(LIB
	  util
	  math
	  mesh
	  platform
	  binding
      binding_generators
	  sculptcore_wasm
	  sculptcore_core
      gpu
      spatial
	  brush
	  props
      pthread
	  dyntopo
	  remesh
	  meshlog
      webgpu
	)

	# merge litestl wasm symbols
	get_property(existing GLOBAL PROPERTY WASM_SYMBOLS)
	get_property(lt_existing GLOBAL PROPERTY LT_WASM_SYMBOLS)
	set_property(GLOBAL PROPERTY WASM_SYMBOLS "${existing}\n${lt_existing}")

	# build final symbol list
	get_property(wasmsym GLOBAL PROPERTY "WASM_SYMBOLS")

	
  build_wasm_browser(sculptcore-browser "" "${LIB}" "${wasmsym}")
	build_wasm(sculptcore "" "${LIB}" "${wasmsym}")
  
else()
 	set(LIB
 	  util
	  math
 	  mesh
	  spatial
	  brush
	  props
      gpu
      binding
	  binding_generators
	  dyntopo
	  remesh
	)

	add_library(sculptcore SHARED)
	target_link_libraries(sculptcore ${LIB})

	if (WIN32)
	  sculptcore_stage_runtime_dlls(sculptcore)
	endif()

	# --- Python ctypes C-API shared lib ---------------------------------------
	# Aggregate shared lib for out-of-process runtimes (the Python ctypes
	# package): sculptcore_core pulls in initBindings()/getBindingManager() and
	# every module lib transitively; displace and webgpu are added because
	# nothing on the core path links them, yet their c-api symbols are exported.
	# The export list is the same WASM_SYMBOLS/LT_WASM_SYMBOLS sets the WASM
	# link exports, so the native C ABI cannot drift from the WASM one. Driven
	# by `make.mjs configure/build python` into build/python/.
	add_library(sculptcore_capi SHARED)
	target_link_libraries(sculptcore_capi sculptcore_core displace webgpu ${LIB})

	get_property(capi_symbols GLOBAL PROPERTY WASM_SYMBOLS)
	get_property(capi_lt_symbols GLOBAL PROPERTY LT_WASM_SYMBOLS)
	lt_native_export_symbols(sculptcore_capi "${capi_symbols}\n${capi_lt_symbols}")

	if (WIN32)
	  sculptcore_stage_runtime_dlls(sculptcore_capi)
	  # wgpu-native ships as a DLL — copy it next to the capi lib (same as
	  # debug_app) so loading sculptcore_capi resolves its import.
	  add_custom_command(TARGET sculptcore_capi POST_BUILD
	    COMMAND ${CMAKE_COMMAND} -E copy_if_different
	      $<TARGET_FILE:wgpu_native> $<TARGET_FILE_DIR:sculptcore_capi>
	    VERBATIM)
	endif()

	# --- NW.js / Node N-API addon -------------------------------------------
	# Built only when CMake is configured by cmake-js, which injects CMAKE_JS_*
	# (headers, node import lib, win delay-load hook) for the chosen runtime
	# (`make.mjs build node` defaults to --runtime nw). A plain `make.mjs configure
	# native` never defines CMAKE_JS_VERSION, so this target is invisible to the
	# normal native build; it's driven by `make.mjs configure/build node`. See
	# documentation/plans/native-electron.md (Workstream A) and
	# sculptcore/spike/napi/RESULTS.md.
	if (DEFINED CMAKE_JS_VERSION)
	  # cmake-js puts "/DELAYLOAD:NODE.EXE" (link.exe syntax) in the global
	  # CMAKE_SHARED_LINKER_FLAGS; the clang++ driver reads a bare "/DELAYLOAD:.."
	  # as an input filename. Strip it and re-add it on the addon in clang
	  # passthrough form below. (Spike A.5 finding.)
	  string(REPLACE "/DELAYLOAD:NODE.EXE" "" CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS}")

	  # sculptcore_core pulls in initBindings() + getBindingManager() and links
	  # every module lib transitively; ${LIB} is listed too to be explicit.
	  # binding_napi is litestl's N-API runtime, and source/napi/ holds the entry and
	  # sculptcore's own exports. ${CMAKE_JS_SRC} is the Windows delay-load hook
	  # that rebinds node.exe imports to the host (nw.exe).
	  add_library(sculptcore_node MODULE
	    source/napi/napi_entry.cc
	    source/napi/napi_exports.cc
	    source/napi/napi_introspection.cc
	    source/napi/napi_vector_bridge.cc
	    source/napi/napi_mesh_vdm.cc
	    source/napi/napi_spatial_multires.cc
	    source/napi/napi_debug.cc
	    source/napi/napi_gpu_brush.cc
	    ${CMAKE_JS_SRC})
	  set_target_properties(sculptcore_node PROPERTIES PREFIX "" SUFFIX ".node")
	  target_include_directories(sculptcore_node PRIVATE ${CMAKE_JS_INC})
	  target_link_libraries(sculptcore_node sculptcore_core binding_napi ${LIB} ${CMAKE_JS_LIB})
	  target_compile_definitions(sculptcore_node PRIVATE NAPI_VERSION=8)
	  if (WIN32)
	    target_link_options(sculptcore_node PRIVATE "LINKER:/DELAYLOAD:node.exe")
	    target_link_libraries(sculptcore_node delayimp.lib)
	    # Name the PDB explicitly next to the .node (the output basename is
	    # sculptcore_node.node, so let the linker derive sculptcore_node.pdb).
	    target_link_options(sculptcore_node PRIVATE
	      "LINKER:/PDB:${CMAKE_CURRENT_BINARY_DIR}/sculptcore_node.pdb")
	  endif()

	  if (WIN32)
	    sculptcore_stage_runtime_dlls(sculptcore_node)
	  endif()
	endif()
endif()

