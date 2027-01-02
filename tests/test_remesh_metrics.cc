// Tier-0 quality-metric test (plans/quad-remeshing/filtering-tiers-0-4.md).
// Spot-checks the extended RemeshReport fields computed by remeshValidate /
// computeTier0Metrics on meshes whose component / boundary-loop / regularity /
// angle numbers are known by hand:
//
//  - Grid: one component, one boundary loop, fully regular interior, 90deg
//    corners, uniform cell area (ratios == 1).
//  - Cylinder (uncapped): one component, two boundary loops (the two rims),
//    regular interior.
//  - Sphere: closed -> zero boundary loops, one component (pole fans make some
//    interior verts irregular, so regular_frac < 1).
//  - Two disjoint quads: component_count == 2, two boundary loops, no interior.
//  - Holed plane (3x3 quads minus the center): one component, TWO boundary loops
//    (outer perimeter + the hole rim) — the definition that distinguishes a
//    boundary loop from a genus handle.
#include "test_util.h"

#include "litestl/math/vector.h"
#include "litestl/util/alloc.h"
#include "litestl/util/vector.h"
#include "mesh/mesh.h"
#include "mesh/mesh_iter.h"
#include "mesh/mesh_shapes.h"
#include "mesh/utils/mesh_compare.h"
#include "mesh/utils/mesh_validate.h"

#include <cmath>
#include <cstdio>

test_init;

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
using litestl::math::float3;

namespace {

void reportT0(const char *name, const RemeshReport &r)
{
  fprintf(stderr,
          "[%s] comp=%d loops=%d interior=%d irr=%d reg=%.4f maxCompIrr=%d "
          "areaR=%.4f edgeR=%.4f minAng=%.4f\n",
          name,
          r.component_count,
          r.boundary_loop_count,
          r.interior_vert_count,
          r.irregular_interior_verts,
          r.regular_interior_frac,
          r.max_component_irregular,
          r.max_adjacent_area_ratio,
          r.max_adjacent_edge_ratio,
          r.min_interior_angle);
}

// Two unit quads separated along +X (disjoint => two face-components, two
// boundary loops, no interior verts).
Mesh *makeTwoQuads()
{
  Mesh *m = litestl::alloc::New<Mesh>("test twoquads");
  auto quad = [&](float ox) {
    litestl::util::Vector<int> vs;
    vs.append(m->make_vertex(float3(ox + 0, 0, 0)));
    vs.append(m->make_vertex(float3(ox + 1, 0, 0)));
    vs.append(m->make_vertex(float3(ox + 1, 1, 0)));
    vs.append(m->make_vertex(float3(ox + 0, 1, 0)));
    m->make_face(vs);
  };
  quad(0.0f);
  quad(5.0f);
  m->recalc_normals();
  return m;
}

// A 3x3 array of unit quads (4x4 verts) with the CENTER cell removed: one
// component, an outer boundary loop, and a separate inner hole-rim loop.
Mesh *makeHoledPlane()
{
  Mesh *m = litestl::alloc::New<Mesh>("test holedplane");
  int grid[4][4];
  for (int y = 0; y < 4; y++)
    for (int x = 0; x < 4; x++)
      grid[x][y] = m->make_vertex(float3(float(x), float(y), 0.0f));
  for (int cy = 0; cy < 3; cy++) {
    for (int cx = 0; cx < 3; cx++) {
      if (cx == 1 && cy == 1)
        continue; // the hole
      litestl::util::Vector<int> vs;
      vs.append(grid[cx][cy]);
      vs.append(grid[cx + 1][cy]);
      vs.append(grid[cx + 1][cy + 1]);
      vs.append(grid[cx][cy + 1]);
      m->make_face(vs);
    }
  }
  m->recalc_normals();
  return m;
}

void testGridMetrics()
{
  Mesh *g = makeGrid(5, 5, 1.0f); // 4x4 quads, 3x3 interior verts
  RemeshReport r = remeshValidate(*g);
  reportT0("grid", r);
  TASSERT(r.all_quad);
  TASSERT(r.component_count == 1);
  TASSERT(r.boundary_loop_count == 1);
  TASSERT(r.interior_vert_count == 9);
  TASSERT(r.irregular_interior_verts == 0);
  TASSERT(r.regular_interior_frac == 1.0f);
  TASSERT(r.max_component_irregular == 0);
  TASSERT(r.max_adjacent_area_ratio < 1.001f); // uniform cells
  TASSERT(r.max_adjacent_edge_ratio < 1.001f);
  TASSERT(std::fabs(r.min_interior_angle - 1.5708f) < 0.01f); // 90deg corners
  TASSERT(r.parametrization_folds == -1); // unset (no parametrization)
  litestl::alloc::Delete<Mesh>(g);
}

void testCylinderMetrics()
{
  Mesh *c = makeCylinder(24, 6, 0.5f, 2.0f, /*capped=*/false);
  RemeshReport r = remeshValidate(*c);
  reportT0("cylinder", r);
  TASSERT(r.component_count == 1);
  TASSERT(r.boundary_loop_count == 2); // top + bottom rim
  TASSERT(r.irregular_interior_verts == 0);
  TASSERT(r.regular_interior_frac == 1.0f);
  litestl::alloc::Delete<Mesh>(c);
}

void testSphereMetrics()
{
  Mesh *s = makeUVSphere(16, 24, 1.0f);
  RemeshReport r = remeshValidate(*s);
  reportT0("sphere", r);
  TASSERT(r.component_count == 1);
  TASSERT(r.boundary_loop_count == 0); // closed
  // Pole fans + the band adjacent to them make some interior verts irregular.
  TASSERT(r.irregular_interior_verts > 0);
  TASSERT(r.regular_interior_frac < 1.0f);
  TASSERT(r.max_component_irregular == r.irregular_interior_verts); // one comp
  litestl::alloc::Delete<Mesh>(s);
}

void testTwoComponentMetrics()
{
  Mesh *m = makeTwoQuads();
  RemeshReport r = remeshValidate(*m);
  reportT0("two-quads", r);
  TASSERT(r.all_quad);
  TASSERT(r.component_count == 2);
  TASSERT(r.boundary_loop_count == 2); // each quad's perimeter
  TASSERT(r.interior_vert_count == 0);
  TASSERT(r.regular_interior_frac == 1.0f); // vacuous (no interior)
  TASSERT(r.max_component_irregular == 0);
  litestl::alloc::Delete<Mesh>(m);
}

void testHoledPlaneMetrics()
{
  Mesh *m = makeHoledPlane();
  RemeshReport r = remeshValidate(*m);
  reportT0("holed-plane", r);
  TASSERT(r.all_quad);
  TASSERT(r.face_count == 8);          // 9 - center
  TASSERT(r.component_count == 1);     // the ring is edge-connected
  TASSERT(r.boundary_loop_count == 2); // outer perimeter + hole rim
  litestl::alloc::Delete<Mesh>(m);
}

void testBoundaryDeviation()
{
  Mesh *ref = makeGrid(5, 5, 1.0f); // rim: 16 edges / 16 verts on the +-0.5 square
  Mesh *test = makeGrid(5, 5, 1.0f);

  BoundaryDeviation bd = boundaryDeviation(*ref, *test);
  fprintf(stderr,
          "[bnd-dev/identical] refE=%d testV=%d mean=%g max=%g\n",
          bd.ref_boundary_edges,
          bd.test_boundary_verts,
          bd.mean_dist,
          bd.max_dist);
  TASSERT(bd.ref_boundary_edges == 16);
  TASSERT(bd.test_boundary_verts == 16);
  TASSERT(bd.max_dist < 1e-6f);

  // Push the mid-edge rim vert at (0, -0.5) outward (-y) by 0.25; an interior
  // vert is located too for the no-participation check below.
  int rim = -1, inner = -1;
  for (int vi : test->v) {
    float3 co = test->v.co[vi];
    if (std::fabs(co[0]) < 1e-4f && std::fabs(co[1] + 0.5f) < 1e-4f)
      rim = vi;
    if (std::fabs(co[0]) < 1e-4f && std::fabs(co[1]) < 1e-4f)
      inner = vi;
  }
  TASSERT(rim >= 0 && inner >= 0);
  {
    float3 co = test->v.co[rim];
    co[1] -= 0.25f;
    test->v.co[rim] = co;
  }
  bd = boundaryDeviation(*ref, *test);
  fprintf(stderr, "[bnd-dev/perturbed] mean=%g max=%g\n", bd.mean_dist, bd.max_dist);
  TASSERT(std::fabs(bd.max_dist - 0.25f) < 1e-5f);
  TASSERT(std::fabs(bd.mean_dist - 0.25f / 16.0f) < 1e-5f);

  // Interior verts don't participate in the metric.
  {
    float3 co = test->v.co[inner];
    co[2] += 100.0f;
    test->v.co[inner] = co;
  }
  BoundaryDeviation bd2 = boundaryDeviation(*ref, *test);
  TASSERT(bd2.max_dist == bd.max_dist);
  TASSERT(bd2.mean_dist == bd.mean_dist);

  // Closed mesh on either side -> the corresponding count stays 0.
  Mesh *sphere = makeUVSphere(16, 24, 1.0f);
  BoundaryDeviation bd3 = boundaryDeviation(*sphere, *test);
  TASSERT(bd3.ref_boundary_edges == 0);
  TASSERT(bd3.test_boundary_verts == 0);
  BoundaryDeviation bd4 = boundaryDeviation(*ref, *sphere);
  TASSERT(bd4.ref_boundary_edges == 16);
  TASSERT(bd4.test_boundary_verts == 0);

  litestl::alloc::Delete<Mesh>(sphere);
  litestl::alloc::Delete<Mesh>(test);
  litestl::alloc::Delete<Mesh>(ref);
}

void testStripMetrics()
{
  // A torus' strips are its rings; no quad is crossed both ways by one strip.
  Mesh *t = makeTorus(12, 8);
  RemeshReport r = remeshValidate(*t);
  TASSERT(r.quad_strips == 12 + 8);
  TASSERT(r.longest_strip == 12);
  TASSERT(r.longest_strip_frac == 12.0f / 96.0f);
  TASSERT(r.crossed_twice_frac == 0.0f);
  litestl::alloc::Delete<Mesh>(t);

  // Open strips: 4 rows of 6 and 6 columns of 4.
  Mesh *g = makeGrid(7, 5);
  r = remeshValidate(*g);
  TASSERT(r.quad_strips == 10);
  TASSERT(r.longest_strip == 6);
  litestl::alloc::Delete<Mesh>(g);

  // Strips stop at the triangle fans of the caps: 5 rings and 10 columns.
  Mesh *c = makeCylinder(10, 5);
  r = remeshValidate(*c);
  TASSERT(!r.all_quad);
  TASSERT(r.quad_strips == 5 + 10);
  TASSERT(r.longest_strip == 10);
  litestl::alloc::Delete<Mesh>(c);

  // A torus whose ring closes one row late: all rings join into one spiral. The
  // columns stay separate, so no quad is crossed twice.
  constexpr int n = 12, k = 8;
  Mesh *s = litestl::alloc::New<Mesh>("spiral");
  for (int i = 0; i < n * k; i++) {
    float a = float(i) * 0.37f, b = float(i) * 0.91f;
    s->make_vertex(float3(std::cos(a), std::sin(a), std::cos(b)));
  }
  for (int i = 0; i < n; i++) {
    for (int j = 0; j < k; j++) {
      auto id = [](int a, int b) { return (a % n) * k + (b + a / n) % k; };
      litestl::util::Vector<int> vs;
      vs.append(id(i, j));
      vs.append(id(i + 1, j));
      vs.append(id(i + 1, j + 1));
      vs.append(id(i, j + 1));
      s->make_face(vs);
    }
  }
  r = remeshValidate(*s);
  TASSERT(r.all_quad && r.boundary_edges == 0);
  TASSERT(r.quad_strips == n + 1);
  TASSERT(r.longest_strip == n * k);
  TASSERT(r.longest_strip_frac == 1.0f);
  TASSERT(r.crossed_twice_frac == 0.0f);
  litestl::alloc::Delete<Mesh>(s);

  // The dual of a trefoil knot's drawing: three quads between two poles and
  // three equator verts, all crossed twice by a single strip.
  Mesh *q = litestl::alloc::New<Mesh>("trefoil");
  q->make_vertex(float3(0.0f, 0.0f, 1.0f));
  q->make_vertex(float3(0.0f, 0.0f, -1.0f));
  for (int i = 0; i < 3; i++) {
    float a = float(i) * 2.0943951f;
    q->make_vertex(float3(std::cos(a), std::sin(a), 0.0f));
  }
  for (int i = 0; i < 3; i++) {
    litestl::util::Vector<int> vs;
    vs.append(0);
    vs.append(2 + i);
    vs.append(1);
    vs.append(2 + (i + 1) % 3);
    q->make_face(vs);
  }
  r = remeshValidate(*q);
  TASSERT(r.quad_strips == 1);
  TASSERT(r.longest_strip == 6);
  TASSERT(r.longest_strip_frac == 2.0f);
  TASSERT(r.crossed_twice_frac == 1.0f);
  litestl::alloc::Delete<Mesh>(q);
}

// Rotates every vertex around +Z.
void spinZ(Mesh &m, float deg)
{
  float a = deg * 0.017453292519943295f, c = std::cos(a), s = std::sin(a);
  for (int v : m.v) {
    float3 p = m.v.co[v];
    m.v.co[v] = float3(c * p[0] - s * p[1], s * p[0] + c * p[1], p[2]);
  }
}

void testSurfaceDistance()
{
  Mesh *a = makeGrid(2, 2, 1.0f);
  Mesh *b = makeGrid(9, 9, 1.0f);
  SurfaceDistance sd = surfaceDistance(*a, *b);
  TASSERT(sd.mean >= 0.0f && sd.max < 1e-6f);

  for (int v : b->v) {
    b->v.co[v] = b->v.co[v] + float3(0.0f, 0.0f, 0.25f);
  }
  sd = surfaceDistance(*a, *b);
  const float want = 0.25f / std::sqrt(2.0f);
  TASSERT(std::fabs(sd.mean - want) < 1e-5f);
  TASSERT(std::fabs(sd.max - want) < 1e-5f);

  // A half-size output leaves the reference's outer band uncovered, and the
  // sampling has to see that inside one big reference quad.
  Mesh *h = makeGrid(3, 3, 0.5f);
  sd = surfaceDistance(*a, *h);
  TASSERT(sd.max > 0.24f && sd.max < 0.2501f);
  TASSERT(sd.mean > 0.05f && sd.mean < 0.15f);

  for (Mesh *m : {a, b, h}) {
    litestl::alloc::Delete<Mesh>(m);
  }
}

void testDirectionError()
{
  for (float deg : {0.0f, 10.0f, 30.0f, 60.0f, 90.0f}) {
    Mesh *ref = makeGrid(21, 21, 2.0f);
    Mesh *out = makeGrid(9, 9, 0.8f);
    spinZ(*out, deg);
    DirectionError de = directionError(*ref, *out);
    const float want = std::min(deg, 90.0f - deg);
    fprintf(stderr,
            "[direction/%g] mean=%g over20=%g covered=%g\n",
            deg,
            de.mean_deg,
            de.over20,
            de.covered);
    TASSERT(std::fabs(de.mean_deg - want) < 0.01f);
    TASSERT(de.over20 == (want > 20.0f ? 1.0f : 0.0f));
    TASSERT(std::fabs(de.covered - 1.0f) < 1e-5f);
    litestl::alloc::Delete<Mesh>(ref);
    litestl::alloc::Delete<Mesh>(out);
  }

  // Quads far from the reference are left out rather than counted as errors.
  Mesh *ref = makeGrid(21, 21, 2.0f);
  Mesh *out = makeGrid(9, 9, 0.8f);
  for (int v : out->v) {
    out->v.co[v] = out->v.co[v] + float3(0.0f, 0.0f, 1.0f);
  }
  DirectionError de = directionError(*ref, *out);
  TASSERT(de.covered == 0.0f && de.mean_deg == -1.0f);
  litestl::alloc::Delete<Mesh>(ref);
  litestl::alloc::Delete<Mesh>(out);
}

} // namespace

int main()
{
  testGridMetrics();
  testCylinderMetrics();
  testSphereMetrics();
  testTwoComponentMetrics();
  testHoledPlaneMetrics();
  testBoundaryDeviation();
  testStripMetrics();
  testSurfaceDistance();
  testDirectionError();
  return retval;
}
