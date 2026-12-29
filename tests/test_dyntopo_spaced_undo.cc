/* Undo and redo of a stroke that runs dyntopo on some of its dabs only, as the app does
 * with its dyntopo spacing. The other dabs move vertices that a later dab remeshes, and
 * undo has to put those back where they were before the stroke. */
#include "test_util.h"

#include "brush/brush_executor.h"
#include "debug/scene.h"
#include "debug/script.h"
#include "mesh/mesh.h"
#include "spatial/spatial.h"

#include "litestl/math/vector.h"

#include <cstdio>

test_init;

using namespace sculptcore;
using namespace sculptcore::debug_app;
using litestl::math::float3;
using litestl::util::Vector;

struct State {
  Vector<bool> live;
  Vector<float3> co;
  int faces = 0;
};

static State snapshot(mesh::Mesh &m)
{
  State s;
  s.live.resize(m.v.capacity());
  s.co.resize(m.v.capacity());
  for (int v = 0; v < int(m.v.capacity()); v++) {
    s.live[v] = !m.v.freemap[v];
    s.co[v] = s.live[v] ? float3(m.v.co[v]) : float3(0.0f);
  }
  s.faces = m.f.count;
  return s;
}

/** The number of vertices that differ from the state. */
static int differences(mesh::Mesh &m, const State &s)
{
  int bad = m.f.count != s.faces;
  for (int v = 0; v < int(m.v.capacity()); v++) {
    const bool was = v < int(s.live.size()) && s.live[v];
    const bool is = !m.v.freemap[v];
    if (was != is || (is && (m.v.co[v] - s.co[v]).length() > 1e-6f)) {
      bad++;
    }
  }
  return bad;
}

/** Two strokes. Dab `d` runs dyntopo if `d % every == first`. */
static void runCase(int every, int first, bool smooth, int &retval)
{
  Scene scene(256, 256, /*headless=*/true);
  auto r = script::run(scene,
                       "make_cube subdivs=16 size=0.5\n"
                       "build_spatial leaf_limit=128 depth_limit=10\n"
                       "set_brush_tool tool=draw\n"
                       "set_brush radius=0.15 strength=0.5\n",
                       ".");
  test_assert(r.ok);
  if (!r.ok) {
    return;
  }

  mesh::Mesh *m = scene.mesh;
  scene.dyntopoParams.l_max = 0.02f;
  scene.dyntopoParams.l_min = 0.008f;
  scene.dyntopoParams.mode = dyntopo::DynTopoMode::Both;
  scene.dyntopoParams.do_smooth = smooth;

  brush::CommandExecutor exec(scene.tree, &scene.brush);
  exec.meshLog = &scene.meshLog;
  exec.ctx.renderMatrix = scene.renderMatrix;

  auto stroke = [&](float y) {
    exec.beginStep(true);
    for (int d = 0; d < 8; d++) {
      const float3 origin(-0.1f + 0.2f * float(d) / 7.0f, y, 0.25f);
      exec.applyDab(scene.currentTool,
                    origin,
                    float3(0, 0, 1),
                    scene.brush.radius,
                    d % every == first ? &scene.dyntopoParams : nullptr,
                    scene.dyntopoSeed + uint32_t(d));
    }
    exec.endDynTopoStroke();
    exec.endStep();
    scene.tree->applyDeferredNodeSplit();
  };

  const State start = snapshot(*m);
  stroke(-0.03f);
  const State one = snapshot(*m);
  stroke(0.03f);
  const State two = snapshot(*m);
  test_assert(one.faces != start.faces && two.faces != one.faces);

  auto step = [&](bool redo, const State &want) {
    if (redo) {
      scene.meshLog.redo(m, scene.tree);
    } else {
      scene.meshLog.undo(m, scene.tree);
    }
    const int bad = differences(*m, want);
    if (bad) {
      fprintf(stderr,
              "  every %d, first %d, smooth %d: %d vertices are off after %s\n",
              every,
              first,
              int(smooth),
              bad,
              redo ? "redo" : "undo");
    }
    test_assert(bad == 0);
  };
  step(false, one);
  step(false, start);
  step(true, one);
  step(true, two);
  step(false, one);
}

int main()
{
  setvbuf(stdout, nullptr, _IONBF, 0);

  for (bool smooth : {false, true}) {
    runCase(1, 0, smooth, retval);
    runCase(3, 0, smooth, retval);
    runCase(3, 1, smooth, retval);
    runCase(3, 2, smooth, retval);
  }
  // Not test_end(): the debug Scene leaves allocations live at exit
  return retval;
}
