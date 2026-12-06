#pragma once

/** Internal state and stage functions shared by the translation units of the
 * quad extractor (quad_extract.cc, quad_extract_lattice.cc, quad_extract_caps.cc).
 * Holds the small geometry helpers, the re-gauged chart and its per-triangle
 * accessor, and the QuadExtractCtx that carries state from stage to stage.
 * Included only by .cc files. */

#include "remesh/extract/quad_extract.h"

#include "mesh/mesh.h"

#include "litestl/math/vector.h"
#include "litestl/util/vector.h"

#include <cmath>
#include <cstdint>

namespace sculptcore::remesh::extract_internal {

using litestl::math::float2;
using litestl::math::float3;
using litestl::util::Vector;
using sculptcore::mesh::Mesh;

inline double dot2(float2 a, float2 b)
{
  return double(a[0]) * b[0] + double(a[1]) * b[1];
}
inline float2 sub2(float2 a, float2 b)
{
  return float2(a[0] - b[0], a[1] - b[1]);
}
// Discrete CCW rotation by k*90 degrees (gauge/period automorphism of the lattice).
inline float2 rot2(int k, float2 p)
{
  switch (k & 3) {
  case 0:
    return p;
  case 1:
    return float2(-p[1], p[0]);
  case 2:
    return float2(-p[0], -p[1]);
  default:
    return float2(p[1], -p[0]);
  }
}
inline float3 cross3(float3 a, float3 b)
{
  return float3(
      a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]);
}
inline float3 sub3(float3 a, float3 b)
{
  return float3(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
}
inline double distPtSeg3(float3 p, float3 a, float3 b)
{
  float3 ab = sub3(b, a), ap = sub3(p, a);
  double L2 = double(ab[0]) * ab[0] + double(ab[1]) * ab[1] + double(ab[2]) * ab[2];
  double t =
      L2 > 0.0
          ? (double(ap[0]) * ab[0] + double(ap[1]) * ab[1] + double(ap[2]) * ab[2]) / L2
          : 0.0;
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  return std::sqrt(std::pow(double(p[0]) - (a[0] + t * ab[0]), 2.0) +
                   std::pow(double(p[1]) - (a[1] + t * ab[1]), 2.0) +
                   std::pow(double(p[2]) - (a[2] + t * ab[2]), 2.0));
}
inline double len3(float3 a)
{
  return std::sqrt(double(a[0]) * a[0] + double(a[1]) * a[1] + double(a[2]) * a[2]);
}
inline float3 norm3(float3 a)
{
  double l = len3(a);
  if (l < 1e-30)
    return float3(0, 0, 0);
  return float3(float(a[0] / l), float(a[1] / l), float(a[2] / l));
}
inline float3 bary3(float3 a, float3 b, float3 c, double u, double v, double w)
{
  return float3(float(double(a[0]) * u + double(b[0]) * v + double(c[0]) * w),
                float(double(a[1]) * u + double(b[1]) * v + double(c[1]) * w),
                float(double(a[2]) * u + double(b[2]) * v + double(c[2]) * w));
}
inline bool baryOf(const float2 P[3], float2 q, double &u, double &v, double &w)
{
  float2 v0 = sub2(P[1], P[0]), v1 = sub2(P[2], P[0]), v2 = sub2(q, P[0]);
  double d00 = dot2(v0, v0), d01 = dot2(v0, v1), d11 = dot2(v1, v1);
  double d20 = dot2(v2, v0), d21 = dot2(v2, v1);
  double den = d00 * d11 - d01 * d01;
  if (std::fabs(den) < 1e-20) {
    u = 1;
    v = 0;
    w = 0;
    return false;
  }
  v = (d11 * d20 - d01 * d21) / den;
  w = (d00 * d21 - d01 * d20) / den;
  u = 1.0 - v - w;
  return true;
}

inline bool nearInt(double x, double eps)
{
  return std::fabs(x - std::floor(x + 0.5)) < eps;
}

/** Fills `guv` (indexed by corner) with the stored .remesh.c.uv rotated by each
 * face's +gauge_rot*90, which gives one coherent chart over the cut-open disk. */
void regaugeChart(Mesh &m, Vector<float2> &guv);

/** Reads triangle f's corners, gauged chart coordinates and 3D positions. Each
 * face uses its own gauged chart with no perturbation, so shared-edge crossings
 * agree to solve precision and weld in 3D. */
inline void
getTri(Mesh &m, const Vector<float2> &guv, int f, int c[3], float2 P[3], float3 X[3])
{
  int li = m.f.l[f];
  c[0] = m.l.c[li];
  c[1] = m.c.next[c[0]];
  c[2] = m.c.next[c[1]];
  for (int i = 0; i < 3; i++) {
    P[i] = guv[c[i]];
    X[i] = m.v.co[m.c.v[c[i]]];
  }
}

/** A grid-line segment between two pooled nodes. */
struct Seg {
  int a, b;
};
/** A port lying strictly inside mesh edge e, emitted by face f at parameter t. */
struct BInc {
  int e, f;
  double t;
  int node;
};
/** A directed grid arc from lattice root g to lattice root h. */
struct Arc {
  int g, h;
  float3 tan;
};

/** Why `clipGridLines` emitted nothing for a work face. */
enum FaceSkip : char { SKIP_NONE = 0, SKIP_FOLD, SKIP_DEGENERATE, SKIP_SPAN };

/** Carries the extractor's state from one stage to the next. */
struct QuadExtractCtx {
  Mesh &m;
  const ExtractParams &params;
  ExtractStats &stats;

  Vector<float2> guv;    // re-gauged chart, indexed by corner
  Vector<char> faceSkip; // FaceSkip per work face, filled by clipGridLines
  Vector<char> coneClass; // per work vert: 0 Z^2, 1 half, 2 mixed; -1 for non-cones
  double tol = 0.0;   // 3D weld tolerance
  double invcell = 0.0;

  // Node pool: welded grid vertices and ports.
  Vector<float3> gvpos;
  Vector<char> nodeLat;
  Vector<float3> gvnrm;

  Vector<Seg> segs;
  Vector<BInc> bincs;

  int NG = 0; // node count once clipping is done

  // Arc rotation system.
  Vector<Arc> arcs;
  Vector<Vector<int>> gvArcs;
  Vector<int> posInRing;
  Vector<int> twin;

  Mesh *out = nullptr;
};

/** Clips every unfolded triangle against the integer grid lines, filling the
 * node pool, `segs` and `bincs`. */
void clipGridLines(QuadExtractCtx &ctx);

/** Unions cut-edge ports, contracts port chains into arcs and sorts each grid
 * vertex's arcs into a CCW rotation system. Requires ctx.NG > 0. */
void buildArcGraph(QuadExtractCtx &ctx);

/** Allocates ctx.out and emits one quad per grid cell of the rotation system. */
void walkCells(QuadExtractCtx &ctx);

/** Classifies each boundary rim of ctx.out and caps the spurious ones. */
void capHoles(QuadExtractCtx &ctx);

/** Counts the cones (`pole_index != 0`) by the lattice class of their gauged
 * chart position (integer, half-integer, or mixed per axis) and records each
 * vertex's class in `coneClass`. */
void censusCones(QuadExtractCtx &ctx);

/** Attributes each sized, non-border rim in `rims` to the skipped work faces and
 * cones near it and counts the rims by cause into the `rims_*` stats. Runs before
 * capping mutates the rims. */
void censusRims(QuadExtractCtx &ctx,
                const Vector<Vector<int>> &rims,
                const Vector<char> &rimSized,
                const Vector<char> &rimBorder);

} // namespace sculptcore::remesh::extract_internal
