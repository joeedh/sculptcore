#pragma once

/** Measures one mesh against another: the distance between two surfaces, and how
 * far a quad mesh's edges turn away from a reference quad mesh's. Pulls in
 * spatial/spatial.h like closest_point.h, so only targets that link the `spatial`
 * library can include it. */

#include "../mesh.h"
#include "closest_point.h"
#include "litestl/util/vector.h"
#include "mesh_validate.h"
#include "spatial/spatial.h"

#include <algorithm>
#include <cmath>

namespace sculptcore::mesh {

/** Distances as fractions of the reference's bounding-box diagonal; -1 = unset. */
struct SurfaceDistance {
  float mean = -1.0f; // area-weighted over the reference
  float max = -1.0f;
};

/**
 * Measures the distance from @p ref's surface to the nearest point of @p test.
 * Every reference triangle is sampled at least once, and large ones on a regular
 * grid, so a coarse reference still gets about 50k samples. Builds a spatial tree
 * on @p test, which adds the tree's own attributes to it.
 */
static inline SurfaceDistance surfaceDistance(Mesh &ref, Mesh &test)
{
  using math::float3;

  SurfaceDistance sd;
  if (ref.f.count == 0 || test.f.count == 0) {
    return sd;
  }
  constexpr double kSamples = 50000.0;
  constexpr int kMaxSteps = 256;

  float3 lo(0.0f, 0.0f, 0.0f), hi(0.0f, 0.0f, 0.0f);
  bool first = true;
  for (int v : ref.v) {
    float3 p = ref.v.co[v];
    for (int i = 0; i < 3; i++) {
      lo[i] = first ? p[i] : std::min(lo[i], p[i]);
      hi[i] = first ? p[i] : std::max(hi[i], p[i]);
    }
    first = false;
  }
  const double diag = double((hi - lo).length());

  auto forTris = [&](auto &&fn) {
    for (int f : ref.f) {
      int c0 = ref.l.c[ref.f.l[f]];
      float3 a = ref.v.co[ref.c.v[c0]];
      for (int c = ref.c.next[c0]; ref.c.next[c] != c0; c = ref.c.next[c]) {
        float3 b = ref.v.co[ref.c.v[c]], d = ref.v.co[ref.c.v[ref.c.next[c]]];
        fn(a, b, d, 0.5 * double((b - a).cross(d - a).length()));
      }
    }
  };
  double total = 0.0;
  forTris([&](float3, float3, float3, double area) { total += area; });
  if (total <= 0.0 || diag <= 0.0) {
    return sd;
  }

  spatial::SpatialTree tree(&test);
  tree.buildAll();
  double sum = 0.0, worst = 0.0;
  forTris([&](float3 a, float3 b, float3 c, double area) {
    int k = int(std::ceil(std::sqrt(area * kSamples / total)));
    k = std::clamp(k, 1, kMaxSteps);
    const double w = area / (double(k) * double(k));
    const float s = 1.0f / (3.0f * float(k));
    auto sample = [&](int i, int j) {
      float3 p = a + (b - a) * (float(i) * s) + (c - a) * (float(j) * s);
      ClosestPointResult h = findClosestPoint(tree, p);
      if (h.hit) {
        sum += w * double(h.dist);
        worst = std::max(worst, double(h.dist));
      }
    };
    // The centroids of the k * k equal triangles the grid cuts this one into.
    for (int i = 0; i < k; i++) {
      for (int j = 0; i + j < k; j++) {
        sample(3 * i + 1, 3 * j + 1);
        if (i + j < k - 1) {
          sample(3 * i + 2, 3 * j + 2);
        }
      }
    }
  });
  sd.mean = float(sum / total / diag);
  sd.max = float(worst / diag);
  return sd;
}

/** Edge-direction error against a reference quad mesh; -1 = unset. */
struct DirectionError {
  float mean_deg = -1.0f; // area-weighted, in [0, 45]
  float over20 = -1.0f;   // area share that is off by more than 20 degrees
  float covered = -1.0f;  // area share of the quads that could be compared
};

namespace detail {

/** Finds quad @p f's centre, unit normal, area and the unit direction that fits
 * its two mid-lines best modulo 90 degrees. @p skew is how far the mid-lines are
 * from a right angle, in degrees. Returns false for other faces and when the quad
 * is degenerate. */
static inline bool quadDirection(Mesh &m,
                                 int f,
                                 math::float3 &center,
                                 math::float3 &normal,
                                 math::float3 &dir,
                                 float &area,
                                 float &skew)
{
  using math::float3;
  int li = m.f.l[f];
  if (m.l.size[li] != 4) {
    return false;
  }
  float3 p[4];
  int c = m.l.c[li];
  for (int i = 0; i < 4; i++, c = m.c.next[c]) {
    p[i] = m.v.co[m.c.v[c]];
  }
  center = (p[0] + p[1] + p[2] + p[3]) * 0.25f;
  normal = (p[2] - p[0]).cross(p[3] - p[1]);
  float len = normal.length();
  area = 0.5f * len;
  if (len < 1e-20f) {
    return false;
  }
  normal = normal * (1.0f / len);
  float3 u = (p[1] + p[2] - p[0] - p[3]) * 0.5f;
  float3 v = (p[2] + p[3] - p[0] - p[1]) * 0.5f;
  float3 x = u - normal * u.dot(normal);
  float lu = x.length();
  if (lu < 1e-20f) {
    return false;
  }
  x = x * (1.0f / lu);
  float3 y = normal.cross(x);
  float ang = std::atan2(v.dot(y), v.dot(x));
  float lv = std::hypot(v.dot(x), v.dot(y));
  constexpr float kDeg = 57.29577951308232f;
  skew = std::fabs(std::fabs(ang) * kDeg - 90.0f);
  float t = 0.25f * std::atan2(lv * std::sin(4.0f * ang), lu + lv * std::cos(4.0f * ang));
  dir = x * std::cos(t) + y * std::sin(t);
  return true;
}

} // namespace detail

/**
 * Measures the angle between each quad of @p test and the nearest quad of
 * @p ref, modulo 90 degrees. A quad has no usable reference when the nearest one
 * is further than 1.5 typical edges, faces more than 45 degrees away, or is
 * skewed by more than 30 degrees; `covered` reports the rest. Builds a spatial
 * tree on @p ref, which adds the tree's own attributes to it.
 */
static inline DirectionError directionError(Mesh &ref, Mesh &test)
{
  using litestl::util::Vector;
  using math::float3;

  DirectionError de;
  Vector<float> areas;
  float3 c, n, d;
  float area, skew;
  for (int f : ref.f) {
    if (detail::quadDirection(ref, f, c, n, d, area, skew)) {
      areas.append(area);
    }
  }
  if (areas.size() == 0) {
    return de;
  }
  std::sort(areas.data(), areas.data() + areas.size());
  const float reach = 1.5f * std::sqrt(areas[int(areas.size()) / 2]);

  spatial::SpatialTree tree(&ref);
  tree.buildAll();
  double total = 0.0, used = 0.0, sum = 0.0, over = 0.0;
  for (int f : test.f) {
    if (!detail::quadDirection(test, f, c, n, d, area, skew)) {
      continue;
    }
    total += double(area);
    ClosestPointResult h = findClosestPoint(tree, c);
    float3 rc, rn, rd;
    float rarea, rskew;
    if (!h.hit || h.dist > reach ||
        !detail::quadDirection(ref, h.face, rc, rn, rd, rarea, rskew) || rskew >= 30.0f ||
        std::fabs(rn.dot(n)) < 0.7f)
    {
      continue;
    }
    rd = rd - n * rd.dot(n);
    double a = std::atan2(double(rd.cross(d).dot(n)), double(rd.dot(d))) * 57.29577951308232;
    a = std::fabs(a - 90.0 * std::round(a / 90.0));
    used += double(area);
    sum += double(area) * a;
    over += a > 20.0 ? double(area) : 0.0;
  }
  if (used > 0.0) {
    de.mean_deg = float(sum / used);
    de.over20 = float(over / used);
  }
  de.covered = total > 0.0 ? float(used / total) : 0.0f;
  return de;
}

} // namespace sculptcore::mesh
