/* One MeshLog serves every mesh of an app session, so an edit has to stamp the
 * mesh it edits: a second mesh that is alive next to the first one, and a new mesh
 * that may have been given the address of a freed one. */
#include "test_util.h"

#include "litestl/math/vector.h"
#include "litestl/util/alloc.h"
#include "litestl/util/vector.h"
#include "mesh/mesh.h"
#include "meshlog/meshlog_base.h"

#include <cstdio>
#include <span>

test_init;

/* Unlike test_assert, sets retval on failure. */
#define TASSERT(expr)                                                                    \
  do {                                                                                   \
    if (!(expr)) {                                                                       \
      retval = 1;                                                                        \
      fprintf(stderr, "%s:%d: %s failed\n", __FILE__, __LINE__, #expr);                  \
      fflush(stderr);                                                                    \
    }                                                                                    \
  } while (0)

using namespace sculptcore;
using namespace sculptcore::mesh;
using namespace sculptcore::meshlog;
using litestl::math::float3;

namespace {

Mesh *makeQuadGrid(int n)
{
  Mesh *m = litestl::alloc::New<Mesh>("test_meshlog_mesh_switch grid");
  litestl::util::Vector<int> grid;
  grid.resize(n * n);
  for (int y = 0; y < n; y++) {
    for (int x = 0; x < n; x++) {
      grid[y * n + x] = m->make_vertex(float3(float(x), float(y), 0.0f));
    }
  }
  for (int y = 0; y < n - 1; y++) {
    for (int x = 0; x < n - 1; x++) {
      int quad[4] = {grid[y * n + x],
                     grid[y * n + x + 1],
                     grid[(y + 1) * n + x + 1],
                     grid[(y + 1) * n + x]};
      m->make_face(std::span<int>(quad, 4));
    }
  }
  return m;
}

/** Subdivides all of `m` through the log and counts the new vertices that the
 * step did not stamp in the mesh's own column. */
int countUnstamped(MeshLog &log, Mesh *m)
{
  log.selectionBeginStep();
  for (int domain = 0; domain < 3; domain++) {
    log.selectAllElems(m, domain, 1);
  }
  log.selectionEndStep();

  litestl::util::Vector<int> verts;
  log.subdivideEdges(m, 1, verts);
  if (verts.size() == 0) {
    return -1;
  }

  AttrRef ref = m->v.attrs.find_attribute(AttrType::INT, ".strokeid.vertex");
  if (!ref.data) {
    return int(verts.size());
  }
  auto &stamps = *static_cast<AttrData<int> *>(ref.data);
  int missing = 0;
  for (int v : verts) {
    if ((stamps[v] & 0xffff) != log.curStrokeId()) {
      missing++;
    }
  }
  return missing;
}

} // namespace

int main()
{
  setvbuf(stdout, nullptr, _IONBF, 0);

  MeshLog log;

  Mesh *small = makeQuadGrid(4);
  TASSERT(countUnstamped(log, small) == 0);

  /* Both alive, and the second one is much larger. */
  Mesh *large = makeQuadGrid(90);
  TASSERT(countUnstamped(log, large) == 0);
  TASSERT(countUnstamped(log, small) == 0);

  /* Freed, then a mesh of the same size, which usually gets the same address. */
  for (int i = 0; i < 4; i++) {
    litestl::alloc::Delete(large);
    large = makeQuadGrid(90);
    TASSERT(countUnstamped(log, large) == 0);
  }

  litestl::alloc::Delete(large);
  litestl::alloc::Delete(small);

  printf("meshlog_mesh_switch: ok\n");

  /* Not test_end(): static-init allocations of the linked libraries would be
   * reported as leaks. */
  return retval;
}
