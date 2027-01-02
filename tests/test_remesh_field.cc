// M2 test: the 4-RoSy cross-field solve.
//
//  - Torus  (χ=0): a curvature-aligned field is singularity-free → Σindex==0.
//  - Sphere (χ=2): you can't comb a sphere → Σindex == 4χ == 8 (Poincaré–Hopf);
//    the umbilic surface exercises the smoothest-eigenvector fallback.
//  - Flat grid + uniform stroke: every face is hard-pinned, so the recovered θ
//    aligns to the stroke (validates the constraint plumbing + θ recovery).
//  - Flat regions: a rotated cube gets the field of an unrotated one, and a capped
//    cylinder gives a mesh whatever the number of curvature sweeps.
//
// feature_length (weights by length instead of per face):
//  - The field does not depend on the density, scale or triangle shape of the input.
//  - A clean sphere has 8 cones at every density.
//  - Painted sizes act like a shorter quad edge, and open edges hold the field.
//  - Creases of a noisy sphere add fewer cones than pinning them does.
#include "test_util.h"

#include "litestl/math/vector.h"
#include "litestl/util/alloc.h"
#include "mesh/attribute_builtin.h"
#include "mesh/mesh.h"
#include "mesh/mesh_shapes.h"
#include "mesh/utils/mesh_validate.h"
#include "mesh/utils/triangulate.h"
#include "remesh/field/constraints.h"
#include "remesh/field/cross_field.h"
#include "remesh/remesh.h"
#include "remesh/remesh_params.h"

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
using litestl::util::Vector;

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

/** A box of 2 by 2 by 3 with edges rounded to a radius of 0.5. */
Mesh *makeRoundedBox(int dimen)
{
  Mesh *m = mesh::createCube(dimen, 2.0f, 0.0f);
  m->thawTopo();
  for (int v : m->v) {
    float3 p = m->v.co[v];
    p[2] *= 1.5f;
    float3 core(std::clamp(p[0], -0.5f, 0.5f),
                std::clamp(p[1], -0.5f, 0.5f),
                std::clamp(p[2], -1.0f, 1.0f));
    m->v.co[v] = core + (p - core).normalized() * 0.5f;
  }
  mesh::triangulateMesh(*m);
  return m;
}

remesh::CrossFieldParams lengthParams(float quad)
{
  remesh::CrossFieldParams p;
  p.feature_length = 5.0f;
  p.target_edge_length = quad;
  return p;
}

/** One arm of the field on every face, in 3D, with the face's centre and area. */
struct FieldSample {
  float3 pos, normal, arm;
  double area;
};

Vector<FieldSample> sampleField(Mesh &m)
{
  Vector<FieldSample> out;
  BuiltinAttr<float, ".remesh.f.theta", AttrFlag::TEMP> theta;
  theta.ensure(m.f.attrs);
  for (int f : m.f) {
    float3 X, Y, N, c(0.0f, 0.0f, 0.0f);
    remesh::faceFrame(m, f, X, Y, N);
    int c0 = m.l.c[m.f.l[f]], cc = c0, n = 0;
    do {
      c += m.v.co[m.c.v[cc]];
      n++;
      cc = m.c.next[cc];
    } while (cc != c0);
    out.append(FieldSample{c * (1.0f / float(n)),
                           N,
                           X * std::cos(theta[f]) + Y * std::sin(theta[f]),
                           0.5 * double(mesh::faceNewellNormal(m, f).length())});
  }
  return out;
}

/** Share of @p a's area where its field is within @p deg of @p b's at the nearest
 * face centre. */
double
fieldOverlap(const Vector<FieldSample> &a, const Vector<FieldSample> &b, double deg)
{
  double good = 0.0, total = 0.0;
  for (const FieldSample &s : a) {
    const FieldSample *near = nullptr;
    float best = 1e30f;
    for (const FieldSample &t : b) {
      float3 d = t.pos - s.pos;
      float d2 = d.dot(d);
      if (d2 < best) {
        best = d2;
        near = &t;
      }
    }
    double ang = std::atan2(double(near->arm.dot(s.normal.cross(s.arm))),
                            double(near->arm.dot(s.arm)));
    total += s.area;
    good += angleGap(ang, 0.0) <= deg ? s.area : 0.0;
  }
  return total > 0.0 ? good / total : 0.0;
}

void testLengthDensity()
{
  Vector<FieldSample> fine;
  int cones = 0;
  for (int dimen : {48, 24, 12}) {
    Mesh *m = makeRoundedBox(dimen);
    remesh::CrossFieldStats st = remesh::computeCrossField(*m, lengthParams(0.05f));
    Vector<FieldSample> here = sampleField(*m);
    if (dimen == 48) {
      fine = here;
      cones = st.num_singularities;
    }
    double share = fieldOverlap(here, fine, 2.0);
    fprintf(stderr,
            "[length_density] faces=%d sing=%d within 2 deg=%.4f\n",
            st.num_faces,
            st.num_singularities,
            share);
    TASSERT(cones == 8);
    TASSERT(st.num_singularities == cones);
    TASSERT(share >= 0.95);
    litestl::alloc::Delete<Mesh>(m);
  }
}

void testLengthScale()
{
  Mesh *a = makeRoundedBox(16), *b = makeRoundedBox(16);
  for (int v : b->v) {
    b->v.co[v] *= 1000.0f;
  }
  remesh::computeCrossField(*a, lengthParams(0.05f));
  remesh::computeCrossField(*b, lengthParams(50.0f));
  BuiltinAttr<float, ".remesh.f.theta", AttrFlag::TEMP> ta, tb;
  ta.ensure(a->f.attrs);
  tb.ensure(b->f.attrs);
  double worst = 0.0;
  for (int f : a->f) {
    worst = std::fmax(worst, angleGap(ta[f], tb[f]));
  }
  fprintf(stderr, "[length_scale] worst=%.5f deg\n", worst);
  // A factor of 1024 gives 0.0003 degrees, so this is rounding in the positions.
  TASSERT(worst < 0.5);
  litestl::alloc::Delete<Mesh>(a);
  litestl::alloc::Delete<Mesh>(b);
}

void testLengthSphere()
{
  for (int dimen : {10, 20, 40}) {
    Mesh *m = mesh::createCube(dimen, 2.0f, 1.0f);
    m->thawTopo();
    mesh::triangulateMesh(*m);
    remesh::CrossFieldStats st = remesh::computeCrossField(*m, lengthParams(0.05f));
    fprintf(stderr,
            "[length_sphere] faces=%d sing=%d eigen=%d\n",
            st.num_faces,
            st.num_singularities,
            st.solved_eigen);
    TASSERT(st.num_singularities == 8);
    litestl::alloc::Delete<Mesh>(m);
  }
}

/** A painted density of 4 halves the local quad edge, so it must equal half the edge. */
void testLengthPaintedDensity()
{
  Mesh *a = makeRoundedBox(16), *b = makeRoundedBox(16);
  BuiltinAttr<float, ".remesh.v.density"> density;
  density.ensure(b->v.attrs);
  for (int v : b->v) {
    density[v] = 4.0f;
  }
  remesh::CrossFieldParams p = lengthParams(0.1f);
  p.use_density = true;
  remesh::computeCrossField(*a, lengthParams(0.05f));
  remesh::computeCrossField(*b, p);
  BuiltinAttr<float, ".remesh.f.theta", AttrFlag::TEMP> ta, tb;
  ta.ensure(a->f.attrs);
  tb.ensure(b->f.attrs);
  double worst = 0.0;
  for (int f : a->f) {
    worst = std::fmax(worst, angleGap(ta[f], tb[f]));
  }
  fprintf(stderr, "[length_density_map] worst=%.5f deg\n", worst);
  TASSERT(worst < 0.01);
  litestl::alloc::Delete<Mesh>(a);
  litestl::alloc::Delete<Mesh>(b);
}

/** The rims of an open tube hold the field without the sharp features switch. */
void testLengthOpenEdges()
{
  Mesh *m = mesh::makeCylinder(32, 12, 0.5f, 1.0f, false);
  m->thawTopo();
  mesh::triangulateMesh(*m);
  remesh::CrossFieldParams p = lengthParams(0.05f);
  p.use_sharp_features = false;
  p.use_curvature = false;
  remesh::CrossFieldStats st = remesh::computeCrossField(*m, p);
  TASSERT(!st.solved_eigen);
  BuiltinAttr<float, ".remesh.f.theta", AttrFlag::TEMP> theta;
  theta.ensure(m->f.attrs);
  double worst = 0.0;
  int rim = 0;
  for (int e : m->e) {
    int c = m->e.c[e];
    if (c == ELEM_NONE || m->c.radial_next[c] != c) {
      continue;
    }
    int f = m->l.f[m->c.l[c]];
    float3 X, Y, N, d = m->v.co[m->e.vs[e][1]] - m->v.co[m->e.vs[e][0]];
    remesh::faceFrame(*m, f, X, Y, N);
    worst = std::fmax(worst, angleGap(theta[f], std::atan2(d.dot(Y), d.dot(X))));
    rim++;
  }
  fprintf(stderr, "[length_open] rim=%d worst=%.3f deg\n", rim, worst);
  TASSERT(rim == 64);
  TASSERT(worst < 1.0);
  litestl::alloc::Delete<Mesh>(m);
}

/** Cones of a sphere whose radius is noisy enough to bend some edges by over 45
 * degrees. @p crease is the crease weight, or negative to pin those edges. */
int noisySphereCones(double crease)
{
  Mesh *m = mesh::createCube(24, 2.0f, 1.0f);
  m->thawTopo();
  mesh::triangulateMesh(*m);
  uint32_t s = 77u;
  for (int v : m->v) {
    s = s * 1664525u + 1013904223u;
    double n = double((s >> 8) & 0xffffffu) / double(0x1000000) * 2.0 - 1.0;
    m->v.co[v] *= 1.0f + 0.015f * float(n);
  }
  remesh::CrossFieldParams p = lengthParams(0.05f);
  p.use_sharp_features = crease != 0.0;
  p.crease_weight = crease < 0.0 ? 1.0e6f : float(crease);
  remesh::CrossFieldStats st = remesh::computeCrossField(*m, p);
  TASSERT(st.index_sum == 8);
  litestl::alloc::Delete<Mesh>(m);
  return st.num_singularities;
}

void testLengthNoisyCreases()
{
  int none = noisySphereCones(0.0), soft = noisySphereCones(1.0),
      hard = noisySphereCones(-1.0);
  fprintf(stderr, "[length_creases] cones none=%d soft=%d pinned=%d\n", none, soft, hard);
  TASSERT(hard - none >= 10);
  TASSERT(soft - none < (hard - none) / 2);
}

/** A torus-like ring cut into even triangles, and into triangles 8 times as long one way.
 */
void testLengthStretched()
{
  Vector<FieldSample> even;
  for (int run = 0; run < 3; run++) {
    const int major = run == 0 ? 96 : (run == 1 ? 384 : 32);
    const int minor = run == 0 ? 32 : (run == 1 ? 16 : 88);
    Mesh *m = mesh::makeTorus(major, minor, 1.0f, 0.35f);
    m->thawTopo();
    for (int v : m->v) {
      float3 p = m->v.co[v];
      m->v.co[v] = float3(p[0], p[1] + 0.3f * p[0] * p[2], p[2] + 0.4f * p[0] * p[1]);
    }
    mesh::triangulateMesh(*m);
    remesh::CrossFieldParams p = lengthParams(0.05f);
    p.use_sharp_features = false;
    remesh::CrossFieldStats st = remesh::computeCrossField(*m, p);
    Vector<FieldSample> here = sampleField(*m);
    if (run == 0) {
      even = here;
    }
    double share = fieldOverlap(here, even, 5.0);
    fprintf(stderr,
            "[length_stretched] %dx%d sing=%d within 5 deg=%.4f\n",
            major,
            minor,
            st.num_singularities,
            share);
    TASSERT(st.num_singularities == 0);
    TASSERT(share >= 0.95);
    litestl::alloc::Delete<Mesh>(m);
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
  testLengthDensity();
  testLengthScale();
  testLengthSphere();
  testLengthPaintedDensity();
  testLengthOpenEdges();
  testLengthNoisyCreases();
  testLengthStretched();
  return retval;
}
