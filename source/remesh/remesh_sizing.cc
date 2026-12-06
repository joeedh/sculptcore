/** QuadRemesh sizing and presets: edge-length measurement, the solve-resolution
 * decimation pre-pass, count-mode edge-length derivation, target resolution
 * (resolveTargetEdgeLength / resolvePreRemeshTarget) and the named presets. */

#include "remesh/preremesh.h"
#include "remesh/remesh.h"
#include "remesh/remesh_internal.h"
#include "remesh/remesh_params.h"

#include "mesh/attribute_builtin.h"
#include "mesh/mesh.h"

#include "litestl/util/vector.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace sculptcore::remesh {

using namespace litestl;
using mesh::Mesh;

namespace detail {

EdgeStats measureEdges(Mesh &m)
{
  double sum = 0.0, sum2 = 0.0;
  util::Vector<float> lens;
  lens.ensure_capacity(m.e.count);
  for (int e : m.e) {
    float l = (m.v.co[m.e.vs[e][0]] - m.v.co[m.e.vs[e][1]]).length();
    sum += l;
    sum2 += double(l) * double(l);
    lens.append(l);
  }
  EdgeStats s;
  int n = lens.size();
  if (!n) {
    return s;
  }
  double mean = sum / n;
  s.mean = float(mean);
  if (mean > 1e-20) {
    double var = sum2 / n - mean * mean;
    s.cv = float(std::sqrt(std::fmax(var, 0.0)) / mean);
  }
  std::nth_element(lens.begin(), lens.begin() + n / 2, lens.end());
  s.median = lens[n / 2];
  return s;
}

/* Global uniform-remesh pre-pass: coarsen `m` toward edge length `L` so the
 * heavy global solve runs on a tractable triangle count. BK remesh + a few
 * tangential relaxation sweeps (the global solve folds where curvature
 * concentrates; smoothing evens the triangulation -> fewer parametrization
 * folds). align=0 = classic isotropic relaxation (Tier 9 lifts it to a
 * field-aligned blend). Geometry only — the quads are reprojected onto the
 * full-res original afterward, so mild tangential drift here is fine. */
void decimateForSolve(Mesh &m, float L, uint32_t seed)
{
  // Step toward L in <=2.5x jumps: one giant leap (dense scan -> coarse solve
  // res) collapses through features faster than relaxation can recover,
  // folding the surface the field solve then has to live with.
  float mean = measureEdges(m).mean;
  while (mean > 0.0f && 2.5f * mean < L) {
    bkRemeshToTarget(m, 2.5f * mean, seed);
    float next = measureEdges(m).mean;
    if (next <= mean) {
      break;
    }
    mean = next;
  }
  bkRemeshToTarget(m, L, seed);
  tangentialSmooth(m, 5, 0.5f, 0.0f);
}

/* L = sqrt(integral of density dA / N): the edge length at which an
 * integer-grid lattice over `m` yields ~@p target_quads faces (density scales
 * quad size as 1/sqrt(d), so N = integral(d dA) / L^2). Face fan areas are
 * weighted by the mean corner density when @p use_density and the layer
 * exists; d = 1 otherwise. Returns 0 on degenerate input. */
float countDerivedLength(Mesh &m, int target_quads, bool use_density)
{
  if (target_quads <= 0) {
    return 0.0f;
  }
  bool weight = use_density &&
                m.v.attrs.has(mesh::AttrType::FLOAT, util::string(".remesh.v.density"));
  mesh::BuiltinAttr<float, ".remesh.v.density"> density;
  if (weight) {
    density.ensure(m.v.attrs);
  }

  double A = 0.0;
  util::Vector<int> vs;
  for (int f : m.f) {
    int li = m.f.l[f];
    int c0 = m.l.c[li];
    vs.clear();
    int cc = c0;
    do {
      vs.append(m.c.v[cc]);
      cc = m.c.next[cc];
    } while (cc != c0);
    if (vs.size() < 3) {
      continue;
    }
    double area2 = 0.0;
    const math::float3 &p0 = m.v.co[vs[0]];
    for (int i = 1; i + 1 < vs.size(); i++) {
      area2 += double((m.v.co[vs[i]] - p0).cross(m.v.co[vs[i + 1]] - p0).length());
    }
    double d = 1.0;
    if (weight) {
      double dsum = 0.0;
      for (int v : vs) {
        dsum += double(density[v]);
      }
      d = dsum / vs.size();
    }
    A += 0.5 * area2 * d;
  }
  if (A <= 0.0) {
    return 0.0f;
  }
  return float(std::sqrt(A / double(target_quads)));
}

} // namespace detail

using namespace detail;

float resolveTargetEdgeLength(mesh::Mesh &m, const RemeshParams &params)
{
  if (params.target_edge_length > 0.0f) {
    return params.target_edge_length;
  }
  float L = countDerivedLength(
      m, params.target_quad_count, params.use_density || params.auto_density);
  return L > 0.0f ? L : 0.1f;
}

float resolvePreRemeshTarget(mesh::Mesh &m, const RemeshParams &params)
{
  if (params.pre_remesh_target > 0.0f) {
    return params.pre_remesh_target;
  }
  // Count mode: a touch finer than the quad edge (a few solve tris per output
  // quad), floored at half the median input edge so the pre-pass never
  // refines the input more than ~4x — finer quads come from the lattice.
  EdgeStats es = measureEdges(m);
  float L = params.target_edge_length > 0.0f
                ? params.target_edge_length
                : std::fmax(0.7f * resolveTargetEdgeLength(m, params), 0.5f * es.median);
  // Edge budget: an auto target may not coarsen away more than 20% of the
  // input edges. E scales ~1/L^2, so E_out/E_in >= 0.8 ==> L <= mean/sqrt(0.8).
  float L_budget = es.mean > 0.0f ? es.mean / std::sqrt(0.8f) : 0.0f;
  return L_budget > 0.0f ? std::fmin(L, L_budget) : L;
}

const char *remeshPresetName(int i)
{
  static const char *names[] = {"organic-clean",
                                "organic-noisy",
                                "messy-character",
                                "scan",
                                "hard-surface",
                                "cad",
                                "fast"};
  return (i >= 0 && i < int(sizeof(names) / sizeof(names[0]))) ? names[i] : nullptr;
}

/* Preset deltas encode the tier sweep results: feature_min_chain=3 everywhere
 * (the gate-7 "safe quality knob"), hysteresis only paired with it on the
 * noisy/scan bundles, and auto_retry only on inputs expected to misbehave.
 * cap_odd_holes is default-on (watertight); no bundle turns it off. */
bool applyRemeshPreset(RemeshParams &params, const char *name)
{
  RemeshParams base;
  // Sizing + determinism are orthogonal to the preset character.
  base.target_quad_count = params.target_quad_count;
  base.target_edge_length = params.target_edge_length;
  base.seed = params.seed;
  base.feature_min_chain = 3;
  base.auto_density = true;

  if (std::strcmp(name, "organic-clean") == 0) {
    base.curvature_smooth_iters = 1;
  } else if (std::strcmp(name, "organic-noisy") == 0) {
    base.curvature_smooth_iters = 2;
    base.field_smoothness = 2.0f;
    base.feature_hysteresis = 0.2618f; // ~15deg, paired with min_chain
    base.pre_remesh = true;
    base.auto_retry = true;
  } else if (std::strcmp(name, "messy-character") == 0) {
    base.curvature_smooth_iters = 2;
    base.triage_min_component_frac = 0.01f;
    base.input_hole_fill_max_frac = 0.05f;
    base.per_component = true;
    base.pre_remesh = true;
    base.auto_retry = true;
  } else if (std::strcmp(name, "scan") == 0) {
    base.curvature_smooth_iters = 2;
    base.field_smoothness = 2.0f;
    base.feature_hysteresis = 0.2618f;
    base.triage_min_component_frac = 0.01f;
    base.input_hole_fill_max_frac = 0.05f;
    base.pre_remesh = true;
    base.auto_retry = true;
  } else if (std::strcmp(name, "hard-surface") == 0) {
    base.sharp_angle = 0.5235988f; // 30deg: catch real shallow bevels
    base.density_gradation = 0.3f; // smooth size flow around fillets
  } else if (std::strcmp(name, "cad") == 0) {
    // Tessellated solids (STEP/STL exports): crisp features, skinny tri
    // strips on cylinders, often multi-part assemblies.
    base.sharp_angle = 0.5235988f;
    base.density_gradation = 0.3f;
    base.per_component = true;                // isolate each solid's solve
    base.pre_remesh = true;                   // re-flow the anisotropic tessellation
    base.pre_remesh_sharp_angle = 0.5235988f; // pin the same shallow bevels
  } else if (std::strcmp(name, "fast") == 0) {
    // Preview-quality speed bundle: solve on a decimated copy, cheap quantize
    // tier, no retry. singularity_cancel stays on (it is a net time win).
    base.curvature_smooth_iters = 1;
    base.fast_decimate = true;
    base.fast_quantize = true;
  } else {
    return false;
  }
  params = base;
  return true;
}

} // namespace sculptcore::remesh
