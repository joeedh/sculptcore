// Field-fitted sizing test (fit_density.cc). Fields are planted directly, because the
// pipeline re-solves the field from its periods.
#include "test_util.h"

#include "litestl/math/vector.h"
#include "litestl/util/alloc.h"
#include "mesh/attribute_builtin.h"
#include "mesh/mesh.h"
#include "mesh/mesh_shapes.h"
#include "mesh/utils/triangulate.h"
#include "remesh/field/cross_field.h"
#include "remesh/field/fit_density.h"
#include "remesh/quantize/quantize_ilp.h"
#include "remesh/remesh.h"
#include "remesh/remesh_params.h"
#include "remesh/remesh_report.h"

#include <algorithm>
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

constexpr double HALF_PI = 1.57079632679489661923;

/** Writes the field whose direction in the xy plane at each face center is angle(x, y),
 * plus a different number of quarter turns on each face. */
template <typename Fn> void plantField(Mesh &m, Fn angle)
{
  BuiltinAttr<float, ".remesh.f.theta"> theta;
  theta.ensure(m.f.attrs);
  for (int f : m.f) {
    float3 center(0.0f, 0.0f, 0.0f);
    int c0 = m.l.c[m.f.l[f]], c = c0;
    do {
      center += m.v.co[m.c.v[c]] * (1.0f / 3.0f);
      c = m.c.next[c];
    } while (c != c0);
    float3 X, Y, N;
    remesh::faceFrame(m, f, X, Y, N);
    // Measured in the face frame, so a downward normal mirrors the angle.
    double a = angle(double(center[0]), double(center[1]));
    float3 dir(float(std::cos(a)), float(std::sin(a)), 0.0f);
    theta[f] = float(std::atan2(dir.dot(Y), dir.dot(X)) + HALF_PI * (f * 7 % 4));
  }
}

Mesh *makeAnnulus(double outer)
{
  Mesh *m = mesh::makeCylinder(96, 24, 1.0f, 2.0f, false);
  m->thawTopo();
  mesh::triangulateMesh(*m);
  for (int v : m->v) {
    float3 p = m->v.co[v];
    double r = std::pow(outer, 0.5 * (double(p[2]) + 1.0));
    double a = std::atan2(double(p[1]), double(p[0]));
    m->v.co[v] = float3(float(r * std::cos(a)), float(r * std::sin(a)), 0.0f);
  }
  m->recalc_normals();
  return m;
}

Mesh *makeTriGrid(int n)
{
  Mesh *m = mesh::makeGrid(n, n, 1.0f);
  m->thawTopo();
  mesh::triangulateMesh(*m);
  return m;
}

void setDensity(Mesh &m, double x_slope)
{
  BuiltinAttr<float, ".remesh.v.density"> density;
  density.ensure(m.v.attrs);
  for (int v : m.v) {
    density[v] = float(std::exp(x_slope * double(m.v.co[v][0])));
  }
}

remesh::DensityFitParams wideParams(float detail)
{
  remesh::DensityFitParams p;
  p.edge_length = 0.05f;
  p.detail_weight = detail;
  p.density_min = 1e-6f;
  p.density_max = 1e6f;
  return p;
}

// A radial field needs a size proportional to the radius.
void testAnnulus()
{
  Mesh *m = makeAnnulus(4.0);
  plantField(*m, [](double x, double y) { return std::atan2(y, x); });
  remesh::DensityFitStats st;
  TASSERT(remesh::fitDensityToField(*m, wideParams(0.0f), &st));

  BuiltinAttr<float, ".remesh.v.density"> density;
  density.ensure(m->v.attrs);
  double sx = 0, sy = 0, sxx = 0, sxy = 0, n = 0;
  for (int v : m->v) {
    double x = std::log(std::hypot(double(m->v.co[v][0]), double(m->v.co[v][1])));
    double y = -0.5 * std::log(double(density[v]));
    sx += x, sy += y, sxx += x * x, sxy += x * y, n += 1;
  }
  double slope = (n * sxy - sx * sy) / (n * sxx - sx * sx);
  double offset = (sy - slope * sx) / n, worst = 0.0;
  for (int v : m->v) {
    double x = std::log(std::hypot(double(m->v.co[v][0]), double(m->v.co[v][1])));
    double y = -0.5 * std::log(double(density[v]));
    worst = std::max(worst, std::fabs(y - slope * x - offset));
  }
  fprintf(stderr,
          "[annulus] slope=%.4f worst=%.4f turn_error=%.4f\n",
          slope,
          worst,
          st.turn_error);
  // The term that holds the size still takes 1% off the slope.
  TASSERT(std::fabs(slope - 1.0) < 0.02);
  TASSERT(worst < 0.03);
  TASSERT(st.clamped_area == 0.0f);

  // The default clamps cut a range this wide, and must still be respected.
  remesh::DensityFitParams p;
  p.detail_weight = 0.0f;
  TASSERT(remesh::fitDensityToField(*m, p, &st));
  for (int v : m->v) {
    TASSERT(density[v] >= 0.25f && density[v] <= 4.0f);
  }
  TASSERT(st.clamped_area > 0.0f);
  litestl::alloc::Delete<Mesh>(m);
}

// A large detail weight returns the incoming sizes up to a constant factor.
void testDetailWins()
{
  Mesh *m = makeTriGrid(24);
  plantField(*m, [](double x, double) { return 2.0 * x; });
  setDensity(*m, 2.0);
  TASSERT(remesh::fitDensityToField(*m, wideParams(1e4f)));
  BuiltinAttr<float, ".remesh.v.density"> density;
  density.ensure(m->v.attrs);
  double lo = 1e30, hi = 0.0;
  for (int v : m->v) {
    double ratio = double(density[v]) / std::exp(2.0 * double(m->v.co[v][0]));
    lo = std::min(lo, ratio);
    hi = std::max(hi, ratio);
  }
  fprintf(stderr, "[detail] ratio spread=%.4f\n", hi / lo);
  TASSERT(hi / lo < 1.01);
  litestl::alloc::Delete<Mesh>(m);
}

// Vertices with one face appear in almost no equation, and must not absorb its error.
void testSingleFaceVerts()
{
  Mesh *m = makeTriGrid(24);
  unsigned seed = 7;
  plantField(*m, [&](double, double) {
    seed = seed * 1664525u + 1013904223u;
    return 0.1 * (double(seed >> 8) / double(1 << 24) - 0.5);
  });
  int loose = m->make_vertex(float3(5.0f, 5.0f, 0.0f));
  TASSERT(remesh::fitDensityToField(*m, wideParams(0.0f)));
  BuiltinAttr<float, ".remesh.v.density"> density;
  density.ensure(m->v.attrs);
  double lo = 1e30, hi = 0.0;
  for (int v : m->v) {
    if (v != loose) {
      lo = std::min(lo, double(density[v]));
      hi = std::max(hi, double(density[v]));
    }
  }
  fprintf(stderr, "[single_face] density range %.3f..%.3f\n", lo, hi);
  TASSERT(hi / lo < 4.0);
  TASSERT(std::isfinite(density[loose]));
  litestl::alloc::Delete<Mesh>(m);
}

// Even sizes cannot follow this field without folding. The fitted ones can.
void testFolds()
{
  Mesh *m = makeTriGrid(33);
  auto angle = [](double x, double) { return 8.0 * x; };
  remesh::QuantizeParams qp;
  qp.target_edge_length = 0.05f;
  qp.stop_after = remesh::QuantizeStop::SEAMLESS;
  plantField(*m, angle);
  int even = remesh::computeQuantization(*m, qp).seamless_folds;
  plantField(*m, angle);
  TASSERT(remesh::fitDensityToField(*m, wideParams(1e-6f)));
  qp.use_density = true;
  int fitted = remesh::computeQuantization(*m, qp).seamless_folds;
  fprintf(stderr, "[folds] even=%d fitted=%d\n", even, fitted);
  TASSERT(even > 50);
  TASSERT(fitted * 10 < even);
  litestl::alloc::Delete<Mesh>(m);
}

// Without a field there is nothing to fit, and the layer must survive.
void testNoField()
{
  Mesh *m = makeTriGrid(8);
  setDensity(*m, 1.0);
  TASSERT(!remesh::fitDensityToField(*m, wideParams(0.0f)));
  BuiltinAttr<float, ".remesh.v.density"> density;
  density.ensure(m->v.attrs);
  for (int v : m->v) {
    TASSERT(density[v] == float(std::exp(double(m->v.co[v][0]))));
  }
  litestl::alloc::Delete<Mesh>(m);
}

// The quantizer rounds only the torus's two loops, so a small target misses its count.
constexpr int TORUS_QUADS = 8000;

/** Mean edge length of the output quads beyond the torus's core circle, divided by the mean
 * inside it. */
double torusSizeRatio(bool fit, float fixed_length, int &quads, remesh::RemeshRunReport &rep)
{
  Mesh *t = mesh::makeTorus(96, 48, 1.0f, 0.5f);
  remesh::RemeshParams p;
  p.target_quad_count = TORUS_QUADS;
  p.target_edge_length = fixed_length;
  p.fit_density = fit;
  p.fit_density_detail = 1e-5f;
  p.density_min = 0.05f;
  p.density_max = 16.0f;
  Mesh *out = remesh::QuadRemesh(*t, p, nullptr, nullptr, &rep);
  TASSERT(out != nullptr);
  double ratio = 0.0;
  quads = 0;
  if (out) {
    quads = out->f.count;
    double sum[2] = {0, 0}, n[2] = {0, 0};
    for (int e : out->e) {
      float3 a = out->v.co[out->e.vs[e][0]], b = out->v.co[out->e.vs[e][1]];
      float3 c = (a + b) * 0.5f;
      int side = std::hypot(double(c[0]), double(c[1])) > 1.0;
      sum[side] += double((a - b).length());
      n[side] += 1;
    }
    ratio = (sum[1] / n[1]) / (sum[0] / n[0]);
    litestl::alloc::Delete<Mesh>(out);
  }
  litestl::alloc::Delete<Mesh>(t);
  return ratio;
}

// The whole pipeline consumes the fitted sizes and keeps the quad count.
void testPipeline()
{
  int q0, q1, q2;
  remesh::RemeshRunReport r0, r1, r2;
  double even = torusSizeRatio(false, 0.0f, q0, r0);
  double fitted = torusSizeRatio(true, 0.0f, q1, r1);
  float length = float(std::sqrt(0.5 * 16.0 * HALF_PI * HALF_PI / TORUS_QUADS));
  double fixed = torusSizeRatio(true, length, q2, r2);
  fprintf(stderr,
          "[torus] even=%.3f (%d) fitted=%.3f (%d) fixed length=%.3f (%d)\n",
          even,
          q0,
          fitted,
          q1,
          fixed,
          q2);
  TASSERT(!r0.density_fit_solved && r1.density_fit_solved && r2.density_fit_solved);
  TASSERT(fitted > 1.15 * even);
  TASSERT(fixed > 1.15 * even);
  for (int q : {q0, q1, q2}) {
    TASSERT(std::abs(q - TORUS_QUADS) < TORUS_QUADS / 10);
  }
}

} // namespace

int main()
{
  testAnnulus();
  testDetailWins();
  testSingleFaceVerts();
  testFolds();
  testNoField();
  testPipeline();
  return retval;
}
