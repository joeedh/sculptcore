/** Driver for the quad extractor: re-gauges the chart, sets the weld tolerance,
 * applies the global fold-fraction gate, then runs the lattice and cap stages
 * (quad_extract_lattice.cc, quad_extract_caps.cc) and the final Euler backstop. */

#include "remesh/extract/quad_extract.h"
#include "remesh/extract/quad_extract_internal.h"

#include "mesh/attribute_builtin.h"
#include "mesh/mesh.h"

#include "litestl/math/vector.h"
#include "litestl/util/alloc.h"
#include "litestl/util/vector.h"

#include <algorithm>
#include <cmath>

namespace sculptcore::remesh {

namespace extract_internal {

using sculptcore::mesh::AttrFlag;
using sculptcore::mesh::BuiltinAttr;

void regaugeChart(Mesh &m, Vector<float2> &guv)
{
  BuiltinAttr<float2, ".remesh.c.uv", AttrFlag::TEMP> uv;
  uv.ensure(m.c.attrs);

  // Re-gauge to the globally-coherent chart. The stored uv is un-gauged (each
  // face rotated back by -R_f*90), so on a curved, non-trivial-topology surface
  // the per-face charts spiral and the uv range collapses. Rotating each corner
  // by +R_f*90 recovers the gauged class variable, which is identical across
  // every non-cut edge -> one coherent chart over the cut-open disk, so lattice
  // enumeration and a 3D-position weld stay robust.
  BuiltinAttr<short, ".remesh.f.gauge_rot", AttrFlag::TEMP> gauge_rot;
  gauge_rot.ensure(m.f.attrs);
  guv.resize(int(m.c.capacity()));
  for (int f : m.f) {
    int R = ((int(gauge_rot[f]) % 4) + 4) % 4;
    int c0 = m.l.c[m.f.l[f]], cc = c0;
    do {
      guv[cc] = rot2(R, uv[cc]);
      cc = m.c.next[cc];
    } while (cc != c0);
  }
}

} // namespace extract_internal

using namespace extract_internal;

mesh::Mesh *extractQuadMesh(Mesh &m, const ExtractParams &params, ExtractStats &stats)
{
  m.thawTopo();
  if (m.f.count == 0)
    return nullptr;

  QuadExtractCtx ctx{m, params, stats};
  regaugeChart(m, ctx.guv);

  // ---- bounding box → weld tolerance + hash cell size ----
  float3 bbmin = m.v.co[*m.v.begin()], bbmax = bbmin;
  for (int v : m.v) {
    float3 p = m.v.co[v];
    for (int i = 0; i < 3; i++) {
      bbmin[i] = std::min(bbmin[i], p[i]);
      bbmax[i] = std::max(bbmax[i], p[i]);
    }
  }
  double diag = len3(sub3(bbmax, bbmin));
  double tol = params.weld_tol * (diag > 0 ? diag : 1.0);
  if (tol <= 0)
    tol = 1e-7;
  double invcell = 1.0 / (2.0 * tol);
  ctx.tol = tol;
  ctx.invcell = invcell;

  // Global feasibility gate (plan: gate M5 behind a feasibility check). A
  // trustworthy integer-grid map folds only in the singularity 1-rings — a few
  // percent of faces. A high fold fraction means the seamless/quantize solve
  // tangled (typically a high-resolution input against a fine target); rasterizing
  // it produces runaway, non-manifold output, so bail cleanly and let the caller
  // retry with a coarser target rather than emit garbage.
  {
    const double kMaxFoldFraction = 0.10;
    int nfold = 0, ntot = 0;
    for (int f : m.f) {
      int c[3];
      float2 P[3];
      float3 X[3];
      getTri(m, ctx.guv, f, c, P, X);
      double a = (double(P[1][0]) - P[0][0]) * (double(P[2][1]) - P[0][1]) -
                 (double(P[2][0]) - P[0][0]) * (double(P[1][1]) - P[0][1]);
      ntot++;
      if (a <= 1e-9)
        nfold++;
    }
    if (ntot > 0 && double(nfold) > kMaxFoldFraction * double(ntot)) {
      stats.ok = false;
      return nullptr;
    }
  }

  clipGridLines(ctx);
  censusCones(ctx);

  int NG = int(ctx.gvpos.size());
  if (NG == 0)
    return nullptr;
  ctx.NG = NG;

  buildArcGraph(ctx);
  walkCells(ctx);
  capHoles(ctx);

  Mesh *out = ctx.out;
  out->recalc_normals();

  // Backstop: a trustworthy grid map welds to a quad mesh with F ~ V (Euler).
  // If anything above still produced F >> V the map tangled beyond repair; bail
  // cleanly so the caller retries coarser rather than handing back garbage.
  if (out->v.count > 0 && double(out->f.count) > 4.0 * double(out->v.count)) {
    stats.ok = false;
    litestl::alloc::Delete<Mesh>(out);
    return nullptr;
  }

  stats.ok = stats.num_quads > 0;
  return out;
}

} // namespace sculptcore::remesh
