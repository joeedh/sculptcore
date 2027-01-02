#include "remesh/field/constraints.h"
#include "remesh/field/cross_field.h"
#include "remesh/field/curvature.h"
#include "remesh/field/feature_tag.h"

#include "mesh/attribute_builtin.h"
#include "mesh/mesh.h"
#include "mesh/utils/mesh_validate.h"

#include "litestl/math/vector.h"
#include "litestl/util/string.h"

#include <algorithm>
#include <cmath>

namespace sculptcore::remesh {

using litestl::math::float2;
using litestl::math::float3;
using litestl::util::Vector;
using sculptcore::mesh::AttrFlag;
using sculptcore::mesh::AttrType;
using sculptcore::mesh::BuiltinAttr;
using sculptcore::mesh::Mesh;

namespace {
// World axis least aligned with N (deterministic tie-break X<Y<Z).
float3 ambientAxis(const float3 &N)
{
  float ax = std::fabs(N[0]), ay = std::fabs(N[1]), az = std::fabs(N[2]);
  if (ax <= ay && ax <= az)
    return float3(1.0f, 0.0f, 0.0f);
  if (ay <= az)
    return float3(0.0f, 1.0f, 0.0f);
  return float3(0.0f, 0.0f, 1.0f);
}

// A face is flat when the curvature at one corner, times the bounding-box
// diagonal, is below this. One corner is enough because the others can lie on a
// crease: a fan cap has a single flat vertex.
constexpr float FLAT_CURV = 0.5f;
// Weight of a flat face's pull toward its region's direction, comparable to one
// edge of smoothness.
constexpr float FLAT_W = 1.0f;
// Faces of one planar region lie within 1 degree of the normal of its first face.
constexpr float REGION_COS = 0.99984770f;
// A region's border edge counts as an outline when it bends by over 30 degrees.
constexpr float OUTLINE_COS = 0.86602540f;
// Below this mean length the outline has no common direction, as on a round cap.
constexpr double OUTLINE_MIN_LEN = 0.3;
// A surface whose mean anisotropy is below this is nearly round, and its curvature
// directions are noise.
constexpr double ROUND_ANISO = 0.01;

/** Writes to @p dir, for each face of a planar region that holds a flat face, the
 * direction its field should take. That is the mean direction of the region's outline
 * in 4-fold symmetry. A region without a clear one takes the world axis least aligned
 * with its normal. */
void planarRegionDirs(Mesh &m, const Vector<bool> &flat, Vector<float3> &dir)
{
  const int fcap = int(m.f.capacity());
  Vector<float3> normal;
  Vector<bool> seen;
  normal.resize(fcap);
  seen.resize(fcap);
  dir.resize(fcap);
  for (int f : m.f) {
    float3 X, Y;
    faceFrame(m, f, X, Y, normal[f]);
    seen[f] = false;
    dir[f] = float3(0.0f, 0.0f, 0.0f);
  }

  Vector<int> region;
  for (int f0 : m.f) {
    if (!flat[f0] || seen[f0]) {
      continue;
    }
    const float3 N = normal[f0];
    float3 X = ambientAxis(N);
    X = X - N * X.dot(N);
    X = X * (1.0f / std::fmax(X.length(), 1e-20f));
    const float3 Y = N.cross(X);

    double cx = 0.0, cy = 0.0, outline = 0.0;
    region.clear();
    region.append(f0);
    seen[f0] = true;
    for (int i = 0; i < int(region.size()); i++) {
      int c0 = m.l.c[m.f.l[region[i]]], cc = c0;
      do {
        int cr = m.c.radial_next[cc];
        bool is_outline = true;
        if (cr != cc && m.c.radial_next[cr] == cc) {
          int f2 = m.l.f[m.c.l[cr]];
          float d = normal[f2].dot(N);
          is_outline = d < OUTLINE_COS;
          if (d > REGION_COS && !seen[f2]) {
            seen[f2] = true;
            region.append(f2);
          }
        }
        if (is_outline) {
          int e = m.c.e[cc];
          float3 d = m.v.co[m.e.vs[e][1]] - m.v.co[m.e.vs[e][0]];
          double len = d.length();
          double ang = 4.0 * std::atan2(double(d.dot(Y)), double(d.dot(X)));
          cx += len * std::cos(ang);
          cy += len * std::sin(ang);
          outline += len;
        }
        cc = m.c.next[cc];
      } while (cc != c0);
    }

    float3 D = X;
    if (std::sqrt(cx * cx + cy * cy) > OUTLINE_MIN_LEN * outline) {
      double ang = std::atan2(cy, cx) / 4.0;
      D = X * float(std::cos(ang)) + Y * float(std::sin(ang));
    }
    for (int f : region) {
      dir[f] = D;
    }
  }
}
} // namespace

void gatherConstraints(Mesh &m,
                       const CrossFieldParams &params,
                       Vector<FaceConstraint> &out)
{
  m.recalc_normals();

  const int fcap = int(m.f.capacity());
  out.resize(fcap);
  for (int i = 0; i < fcap; i++) {
    out[i] = FaceConstraint{};
  }

  // M1 inputs, computed on demand.
  Vector<float> raw_curvature;
  if (params.use_curvature) {
    computeCurvature(m,
                     CurvatureParams{params.curvature_smooth_iters,
                                     params.curvature_smooth_lambda,
                                     &raw_curvature});
  }
  if (params.use_sharp_features) {
    computeFeatureTags(
        m, params.sharp_angle, params.feature_hysteresis, params.feature_min_chain);
  }

  BuiltinAttr<float3, ".remesh.v.kmax_dir"> kmax_dir;
  BuiltinAttr<float2, ".remesh.v.k"> kval;
  BuiltinAttr<bool, ".remesh.e.is_sharp"> is_sharp;
  BuiltinAttr<bool, ".remesh.e.is_boundary"> is_boundary;
  if (params.use_curvature) {
    kmax_dir.ensure(m.v.attrs);
    kval.ensure(m.v.attrs);
  }
  if (params.use_sharp_features) {
    is_sharp.ensure(m.e.attrs);
    is_boundary.ensure(m.e.attrs);
  }

  // Optional user stroke direction (per face); absent on most meshes.
  bool have_stroke =
      m.f.attrs.has(AttrType::FLOAT3, litestl::util::string(".remesh.f.stroke_dir"));
  BuiltinAttr<float3, ".remesh.f.stroke_dir"> stroke;
  if (have_stroke) {
    stroke.ensure(m.f.attrs);
  }

  auto cross4 = [](float ang, float &cx, float &cy) {
    cx = std::cos(4.0f * ang);
    cy = std::sin(4.0f * ang);
  };

  // Mesh scale: bbox diagonal, so the flatness curvature test is scale-free
  // (flat ⇔ radius of curvature ≫ object size ⇔ kmax * diag small).
  float bbmin[3], bbmax[3];
  bool bbinit = false;
  for (int v : m.v) {
    float3 p = m.v.co[v];
    for (int i = 0; i < 3; i++) {
      if (!bbinit || p[i] < bbmin[i])
        bbmin[i] = p[i];
      if (!bbinit || p[i] > bbmax[i])
        bbmax[i] = p[i];
    }
    bbinit = true;
  }
  float bbdiag = bbinit ? std::sqrt((bbmax[0] - bbmin[0]) * (bbmax[0] - bbmin[0]) +
                                    (bbmax[1] - bbmin[1]) * (bbmax[1] - bbmin[1]) +
                                    (bbmax[2] - bbmin[2]) * (bbmax[2] - bbmin[2]))
                        : 1.0f;
  if (bbdiag < 1e-8f)
    bbdiag = 1.0f;

  Vector<bool> flat_face;
  Vector<float3> flat_dir;
  if (params.use_curvature) {
    flat_face.resize(fcap);
    for (int f : m.f) {
      bool is_flat = false;
      int c0 = m.l.c[m.f.l[f]], cc = c0;
      do {
        is_flat = is_flat || raw_curvature[m.c.v[cc]] * bbdiag < FLAT_CURV;
        cc = m.c.next[cc];
      } while (cc != c0);
      flat_face[f] = is_flat;
    }
    planarRegionDirs(m, flat_face, flat_dir);
  }

  // Weights by length. See CrossFieldParams::feature_length.
  const double feature =
      double(params.feature_length) * double(params.target_edge_length);
  const bool by_length = params.feature_length > 0.0f && params.target_edge_length > 0.0f;
  const bool have_density =
      by_length && params.use_density &&
      m.v.attrs.has(AttrType::FLOAT, litestl::util::string(".remesh.v.density"));
  BuiltinAttr<float, ".remesh.v.density"> density;
  if (have_density) {
    density.ensure(m.v.attrs);
  }
  double area_sum = 0.0, aniso_sum = 0.0;
  bool nearly_round = by_length && params.use_curvature;

  for (int f : m.f) {
    float3 X, Y, N;
    faceFrame(m, f, X, Y, N);

    // Soft direction: the corners' curvature directions, weighted by anisotropy.
    float sx = 0.0f, sy = 0.0f;
    int nverts = 0;
    if (params.use_curvature) {
      int c0 = m.l.c[m.f.l[f]], cc = c0;
      do {
        int v = m.c.v[cc];
        float kmin = kval[v][0], kmax = kval[v][1];
        float aniso =
            std::fabs(kmax - kmin) / (std::fabs(kmax) + std::fabs(kmin) + 1e-6f);
        float3 kd = kmax_dir[v];
        float ang = std::atan2(kd.dot(Y), kd.dot(X));
        float cx, cy;
        cross4(ang, cx, cy);
        sx += aniso * cx;
        sy += aniso * cy;
        nverts++;
        cc = m.c.next[cc];
      } while (cc != c0);
    }
    const bool flat = params.use_curvature && flat_face[f];

    // Hard constraints: user stroke (always) + sharp/boundary creases (only on
    // non-flat faces — pinning a flat crease-bounded disk circumferentially
    // makes a non-quad-meshable +1 cone; flat faces follow their region).
    float hx = 0.0f, hy = 0.0f;
    bool has_hard = false;
    if (have_stroke) {
      float3 s = stroke[f];
      if (s.length() > 1e-8f) {
        float ang = std::atan2(s.dot(Y), s.dot(X));
        float cx, cy;
        cross4(ang, cx, cy);
        hx += cx;
        hy += cy;
        has_hard = true;
      }
    }
    // Hard constraints: sharp/boundary creases, but only on non-flat faces.
    // Pinning a flat crease-bounded cap circumferentially cones it at its center,
    // and a +1 cone on the cap axis makes a circumferential body loop wind 360°,
    // collapsing the cylinder-body param. Flat caps follow their region instead
    // (cones move to the rim, keeping the body griddable).
    if ((params.use_sharp_features || by_length) && !flat) {
      int c0 = m.l.c[m.f.l[f]], cc = c0;
      do {
        int e = m.c.e[cc];
        int cr = m.c.radial_next[cc];
        bool pin = by_length ? cr == cc || m.c.radial_next[cr] != cc
                             : e != ELEM_NONE && (is_sharp[e] || is_boundary[e]);
        if (pin) {
          float3 d = m.v.co[m.e.vs[e][1]] - m.v.co[m.e.vs[e][0]];
          if (d.length() > 1e-12f) {
            float ang = std::atan2(d.dot(Y), d.dot(X));
            float cx, cy;
            cross4(ang, cx, cy);
            hx += cx;
            hy += cy;
            has_hard = true;
          }
        }
        cc = m.c.next[cc];
      } while (cc != c0);
    }
    if (has_hard) {
      float len = std::sqrt(hx * hx + hy * hy);
      if (len > 1e-8f)
        out[f] = FaceConstraint{hx / len, hy / len, 1.0f, true};
      nearly_round = false;
      continue;
    }

    // Flat face, no hard pin: pulled to one direction per planar region, so a cap
    // grids instead of swirling into a +1 cone (the index moves to the rim).
    if (flat) {
      float3 g = flat_dir[f];
      float ang = std::atan2(g.dot(Y), g.dot(X));
      float cx, cy;
      cross4(ang, cx, cy);
      out[f] = FaceConstraint{cx, cy, FLAT_W, false};
      nearly_round = false;
      continue;
    }

    if (by_length) {
      double d = 0.0;
      double tx = 0.0, ty = 0.0, weight = 0.0;
      int corners = 0;
      int c0 = m.l.c[m.f.l[f]], cc = c0;
      do {
        int e = m.c.e[cc];
        d += have_density ? std::fmax(double(density[m.c.v[cc]]), 1e-6) : 1.0;
        corners++;
        if (params.use_sharp_features && is_sharp[e]) {
          float3 dir = m.v.co[m.e.vs[e][1]] - m.v.co[m.e.vs[e][0]];
          double w = double(params.crease_weight) * dir.length() / feature;
          double ang = 4.0 * std::atan2(double(dir.dot(Y)), double(dir.dot(X)));
          tx += w * std::cos(ang);
          ty += w * std::sin(ang);
          weight += w;
          nearly_round = false;
        }
        cc = m.c.next[cc];
      } while (cc != c0);
      d /= double(corners);
      tx *= std::sqrt(d);
      ty *= std::sqrt(d);
      weight *= std::sqrt(d);

      if (nverts > 0) {
        double area = 0.5 * double(mesh::faceNewellNormal(m, f).length());
        double w = double(params.curvature_weight) * d * area / (feature * feature);
        double aniso = std::sqrt(double(sx) * sx + double(sy) * sy) / nverts;
        tx += w * sx / nverts;
        ty += w * sy / nverts;
        weight += w * aniso;
        area_sum += area;
        aniso_sum += area * aniso;
      }
      if (weight > 0.0) {
        out[f] =
            FaceConstraint{float(tx / weight), float(ty / weight), float(weight), false};
      }
      continue;
    }

    // Curved face: soft curvature constraint, anisotropy-weighted so a soft pull
    // never overpowers the per-edge smoothness term (≈ 1 per interior edge).
    if (params.use_curvature) {
      float len = std::sqrt(sx * sx + sy * sy);
      if (len > 1e-8f && nverts > 0) {
        out[f] = FaceConstraint{
            sx / len, sy / len, params.curvature_weight * len / float(nverts), false};
      }
    }
  }

  // Only curved faces with soft pulls are left here, so nothing else is dropped.
  if (nearly_round && aniso_sum < ROUND_ANISO * area_sum) {
    for (int f : m.f) {
      out[f] = FaceConstraint{};
    }
  }

  BuiltinAttr<float3, ".remesh.f.field_target", AttrFlag::TEMP> target;
  target.ensure(m.f.attrs);
  BuiltinAttr<float2, ".remesh.f.field_pull", AttrFlag::TEMP> pull;
  pull.ensure(m.f.attrs);
  const double inv_smooth = 1.0 / std::fmax(double(params.field_smoothness), 1e-12);
  for (int f : m.f) {
    const FaceConstraint &fc = out[f];
    target[f] = float3(fc.cx, fc.cy, fc.weight);
    double w = fc.is_hard ? kHardPinWeight : double(fc.weight);
    double len = std::sqrt(double(fc.cx) * fc.cx + double(fc.cy) * fc.cy);
    pull[f] = float2(float(w * len * inv_smooth), fc.is_hard ? 1.0f : 0.0f);
  }
}

FieldTargetStats measureFieldTargets(Mesh &m)
{
  FieldTargetStats st;
  if (!m.f.attrs.has(AttrType::FLOAT3, litestl::util::string(".remesh.f.field_target")) ||
      !m.f.attrs.has(AttrType::FLOAT, litestl::util::string(".remesh.f.theta")))
  {
    return st;
  }
  BuiltinAttr<float3, ".remesh.f.field_target", AttrFlag::TEMP> target;
  BuiltinAttr<float, ".remesh.f.theta", AttrFlag::TEMP> theta;
  target.ensure(m.f.attrs);
  theta.ensure(m.f.attrs);

  double sum = 0.0;
  for (int f : m.f) {
    float3 t = target[f];
    double w = 0.5 * double(mesh::faceNewellNormal(m, f).length()) * double(t[2]);
    double a = 4.0 * double(theta[f]);
    sum += w * (std::cos(a) * double(t[0]) + std::sin(a) * double(t[1]));
    st.weight += w;
  }
  st.agreement = st.weight > 0.0 ? sum / st.weight : 0.0;
  return st;
}

} // namespace sculptcore::remesh
