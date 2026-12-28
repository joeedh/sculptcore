#pragma once

#include "debug/scene.h"
#include "debug/script.h"

#include <cstdio>

/** Selects the WGSL backend for the scene's next strokes. Returns false, after
 * printing why `what` is skipped, when this machine has no GPU device or this
 * build has no WGSL kernels. */
static bool selectGpuBackend(sculptcore::debug_app::Scene &scene, const char *what)
{
  if (!scene.ensureGPU()) {
    fprintf(stderr, "%s skipped: no GPU device\n", what);
    return false;
  }

  auto r = sculptcore::debug_app::script::run(scene, "set_backend backend=wgsl\n", ".");
  if (!r.ok) {
    fprintf(stderr, "%s skipped: %s\n", what, r.error.c_str());
  }
  return r.ok;
}
