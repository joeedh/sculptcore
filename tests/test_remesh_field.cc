// M2 test: the 4-RoSy cross-field solve.
//
//  - Torus  (χ=0): a curvature-aligned field is singularity-free → Σindex==0.
//  - Sphere (χ=2): you can't comb a sphere → Σindex == 4χ == 8 (Poincaré–Hopf);
//    the umbilic surface exercises the smoothest-eigenvector fallback.
//  - Flat grid + uniform stroke: every face is hard-pinned, so the recovered θ
//    aligns to the stroke (validates the constraint plumbing + θ recovery).
//  - Flat regions: a rotated cube gets the field of an unrotated one, and a capped
//    cylinder gives a mesh whatever the number of curvature sweeps.
#include "test_util.h"

#include "litestl/math/vector.h"
#include "litestl/util/alloc.h"
#include "mesh/attribute_builtin.h"
#include "mesh/mesh.h"
#include "mesh/mesh_shapes.h"
#include "mesh/utils/triangulate.h"
#include "remesh/field/constraints.h"
#include "remesh/field/cross_field.h"
#include "remesh/remesh.h"
#include "remesh/remesh_params.h"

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

long chiOf(Mesh &m)
{
  return long(m.v.count) - long(m.e.count) + long(m.f.count);
}

void testTorusField()
{
  Mesh *torus = mesh::makeTorus(48, 32, 1.0f, 0.35f);
  torus->thawTopo();
  mesh::triangulateMesh(*torus);

  remesh::CrossFieldParams p;
  remesh::CrossFieldStats st = remesh::computeCrossField(*torus, p);

  long chi = chiOf(*torus);
  fprintf(stderr,
          "[torus] faces=%d sing=%d index_sum=%d 4chi=%ld eigen=%d\n",
          st.num_faces,
          st.num_singularities,
          st.index_sum,
          4 * chi,
          st.solved_eigen);
  TASSERT(st.index_sum == int(4 * chi));
  TASSERT(st.index_sum == 0);
  TASSERT(st.num_singularities == 0);
  litestl::alloc::Delete<Mesh>(torus);
}

void testSphereField()
{
  Mesh *sph = mesh::makeUVSphere(24, 36, 1.0f);
  sph->thawTopo();
  mesh::triangulateMesh(*sph);

  remesh::CrossFieldParams p;
  remesh::CrossFieldStats st = remesh::computeCrossField(*sph, p);

  long chi = chiOf(*sph);
  fprintf(stderr,
          "[sphere] faces=%d sing=%d index_sum=%d 4chi=%ld eigen=%d\n",
          st.num_faces,
          st.num_singularities,
          st.index_sum,
          4 * chi,
          st.solved_eigen);
  TASSERT(chi == 2);
  TASSERT(st.index_sum == int(4 * chi)); // == 8
  TASSERT(st.num_singularities > 0);
  litestl::alloc::Delete<Mesh>(sph);
}

// Tier 4: field_smoothness / curvature_weight sweep on a noised sphere.
// Hard invariant: Gauss-Bonnet (Σindex == 4χ) holds at every setting. The
// singularity counts are logged as a diagnostic only — the expected trend is
// non-increasing with smoothness, but it is not a reliable invariant.
void testSmoothnessSweep()
{
  // Fresh mesh per setting: radial position noise creates curvature noise the
  // smoothness term has to fight (deterministic LCG, same seed → same geometry).
  auto makeNoisySphere = []() {
    Mesh *sph = mesh::makeUVSphere(24, 36, 1.0f);
    sph->thawTopo();
    mesh::triangulateMesh(*sph);
    uint32_t s = 9001u;
    auto noise = [&s]() {
      s = s * 1664525u + 1013904223u;
      return double((s >> 8) & 0xffffffu) / double(0x1000000) * 2.0 - 1.0;
    };
    for (int v : sph->v) {
      float3 p = sph->v.co[v];
      if (p.length() > 1e-6f) {
        p *= 1.0f + 0.03f * float(noise());
        sph->v.co[v] = p;
      }
    }
    return sph;
  };

  struct Setting {
    float smoothness, weight;
  };
  const Setting settings[] = {
      {0.25f, 1.0f},
      {0.5f, 1.0f},
      {1.0f, 1.0f},
      {2.0f, 1.0f},
      {4.0f, 1.0f},
      {8.0f, 1.0f},
      {1.0f, 0.0f},
      {1.0f, 0.25f},
      {1.0f, 4.0f},
      {4.0f, 0.25f},
  };

  for (const Setting &set : settings) {
    Mesh *sph = makeNoisySphere();
    remesh::CrossFieldParams p;
    p.field_smoothness = set.smoothness;
    p.curvature_weight = set.weight;
    remesh::CrossFieldStats st = remesh::computeCrossField(*sph, p);

    long chi = chiOf(*sph);
    fprintf(stderr,
            "[sweep] smoothness=%.2f weight=%.2f sing=%d index_sum=%d 4chi=%ld\n",
            set.smoothness,
            set.weight,
            st.num_singularities,
            st.index_sum,
            4 * chi);
    TASSERT(chi == 2);
    TASSERT(st.index_sum == int(4 * chi)); // Gauss-Bonnet at every setting
    TASSERT(st.num_singularities > 0);     // sphere can't be combed
    litestl::alloc::Delete<Mesh>(sph);
  }
}

void testStrokeAlignment()
{
  Mesh *grid = mesh::makeGrid(12, 12, 1.0f);
  grid->thawTopo();

  // Pin a uniform stroke direction on every face.
  const float ang = 0.6f;
  float3 sdir(std::cos(ang), std::sin(ang), 0.0f);
  BuiltinAttr<float3, ".remesh.f.stroke_dir"> stroke;
  stroke.ensure(grid->f.attrs);
  for (int f : grid->f) {
    stroke[f] = sdir;
  }

  // Isolate the stroke: boundary-edge / curvature constraints would otherwise
  // fight the uniform pin on the grid's perimeter faces.
  remesh::CrossFieldParams p;
  p.use_sharp_features = false;
  p.use_curvature = false;
  remesh::CrossFieldStats st = remesh::computeCrossField(*grid, p);

  BuiltinAttr<float, ".remesh.f.theta"> theta;
  theta.ensure(grid->f.attrs);

  int n = 0;
  double maxerr = 0.0;
  for (int f : grid->f) {
    float3 X, Y, Nn;
    remesh::faceFrame(*grid, f, X, Y, Nn);
    float phi = std::atan2(sdir.dot(Y), sdir.dot(X)); // stroke angle in frame
    const double half_pi = 1.57079632679489661923;
    double d = double(theta[f]) - double(phi);
    // Reduce to the nearest π/2 representative ∈ (−π/4, π/4].
    d -= half_pi * std::round(d / half_pi);
    maxerr = std::fmax(maxerr, std::fabs(d));
    n++;
  }
  fprintf(stderr, "[grid] faces=%d maxerr=%.5f\n", n, maxerr);
  TASSERT(n > 0);
  TASSERT(maxerr < 1e-2);
  litestl::alloc::Delete<Mesh>(grid);
}

// A torus' field follows its curvature closely. Turning every face by 45 degrees
// has to flip the sign of the agreement and leave its weight alone.
void testFieldTargets()
{
  Mesh *torus = mesh::makeTorus(48, 32, 1.0f, 0.35f);
  torus->thawTopo();
  mesh::triangulateMesh(*torus);

  TASSERT(remesh::measureFieldTargets(*torus).weight == 0.0); // no layers yet
  remesh::CrossFieldParams p;
  remesh::computeCrossField(*torus, p);
  remesh::FieldTargetStats st = remesh::measureFieldTargets(*torus);
  fprintf(stderr, "[targets] agreement=%g weight=%g\n", st.agreement, st.weight);
  TASSERT(st.agreement > 0.95 && st.agreement <= 1.0 + 1e-6);
  TASSERT(st.weight > 0.0);

  BuiltinAttr<float, ".remesh.f.theta", AttrFlag::TEMP> theta;
  theta.ensure(torus->f.attrs);
  for (int f : torus->f) {
    theta[f] = theta[f] + 0.7853981633974483f;
  }
  remesh::FieldTargetStats flipped = remesh::measureFieldTargets(*torus);
  TASSERT(std::fabs(flipped.agreement + st.agreement) < 1e-5);
  TASSERT(flipped.weight == st.weight);

  // The layer is rewritten in full: without targets it has to read as empty.
  p.use_curvature = false;
  p.use_sharp_features = false;
  remesh::computeCrossField(*torus, p);
  TASSERT(remesh::measureFieldTargets(*torus).weight == 0.0);
  litestl::alloc::Delete<Mesh>(torus);
}

/** Angle in degrees between two field angles of one face, in 4-fold symmetry. */
double angleGap(double a, double b)
{
  const double half_pi = 1.57079632679489661923;
  double d = a - b;
  d -= half_pi * std::round(d / half_pi);
  return std::fabs(d) * 57.29577951308232;
}

/** Rotates @p m by 30 degrees around Z and then by 20 degrees around X. */
void rotateMesh(Mesh &m)
{
  const double a = 0.5235987755982988, b = 0.3490658503988659;
  for (int v : m.v) {
    float3 p = m.v.co[v];
    double x = std::cos(a) * p[0] - std::sin(a) * p[1];
    double y = std::sin(a) * p[0] + std::cos(a) * p[1];
    m.v.co[v] = float3(float(x),
                       float(std::cos(b) * y - std::sin(b) * p[2]),
                       float(std::sin(b) * y + std::cos(b) * p[2]));
  }
}

/** Angles are measured in each face's own frame, so the two fields of a rotated and
 * an unrotated cube compare face by face. */
void testRotatedCube()
{
  Mesh *m[2];
  remesh::CrossFieldStats st[2];
  for (int i = 0; i < 2; i++) {
    m[i] = mesh::createCube(12);
    m[i]->thawTopo();
    mesh::triangulateMesh(*m[i]);
    if (i == 1) {
      rotateMesh(*m[i]);
    }
    st[i] = remesh::computeCrossField(*m[i], remesh::CrossFieldParams());
  }
  BuiltinAttr<float, ".remesh.f.theta", AttrFlag::TEMP> ta, tb;
  ta.ensure(m[0]->f.attrs);
  tb.ensure(m[1]->f.attrs);
  double worst = 0.0;
  for (int f : m[0]->f) {
    worst = std::fmax(worst, angleGap(ta[f], tb[f]));
  }
  fprintf(stderr,
          "[rotated_cube] sing=%d/%d worst=%.3f deg\n",
          st[0].num_singularities,
          st[1].num_singularities,
          worst);
  TASSERT(st[0].num_singularities == 8);
  TASSERT(st[1].num_singularities == 8);
  TASSERT(worst < 1.0);
  litestl::alloc::Delete<Mesh>(m[0]);
  litestl::alloc::Delete<Mesh>(m[1]);
}

/** Sweeps spread the rim's curvature over the caps. Flatness is read before them, so
 * the caps stay flat and the remesh does not fail. */
void testCappedCylinderSweeps()
{
  const int segs[2] = {24, 64}, rows[2] = {8, 40};
  for (int shape = 0; shape < 2; shape++) {
    for (int sweeps : {0, 1, 10}) {
      Mesh *cyl = mesh::makeCylinder(segs[shape], rows[shape]);
      remesh::RemeshParams p;
      p.target_quad_count = 210;
      p.curvature_smooth_iters = sweeps;
      Mesh *out = remesh::QuadRemesh(*cyl, p);
      int faces = out ? int(out->f.count) : 0;
      fprintf(
          stderr, "[capped] segs=%d sweeps=%d faces=%d\n", segs[shape], sweeps, faces);
      TASSERT(faces > 100 && faces < 450);
      if (out) {
        litestl::alloc::Delete<Mesh>(out);
      }
      litestl::alloc::Delete<Mesh>(cyl);
    }
  }
}

} // namespace

int main()
{
  testTorusField();
  testSphereField();
  testSmoothnessSweep();
  testStrokeAlignment();
  testFieldTargets();
  testRotatedCube();
  testCappedCylinderSweeps();
  return retval;
}
