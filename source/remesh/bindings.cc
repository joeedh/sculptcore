#include "remesh/bindings.h"
#include "remesh/remesh_params.h"

#include "litestl/binding/binding.h"
#include "litestl/binding/binding_constructor_builder.h"

// RemeshParams binding body lives here (out-of-line) so remesh_params.h stays
// free of the binding headers (model: dyntopo/bindings.cc).

// The BIND_STRUCT_* macros expand to `binding::Bind<...>`, so the `litestl`
// namespace must be visible (dyntopo's bindings.cc gets this transitively
// through mesh.h; we don't include it).
using namespace litestl;

namespace sculptcore::remesh {

litestl::binding::types::Struct<RemeshParams> *RemeshParams::defineBindings()
{
  using namespace litestl::binding;
  types::Struct<RemeshParams> *st = new types::Struct<RemeshParams>(
      "sculptcore::remesh::RemeshParams", sizeof(RemeshParams));

  BIND_STRUCT_DEFAULT_CONSTRUCTOR(st);
  BIND_STRUCT_COPY_CONSTRUCTOR(st); // crosses the seam by value

  BIND_STRUCT_MEMBER(st, target_quad_count);
  BIND_STRUCT_MEMBER(st, target_edge_length);
  BIND_STRUCT_MEMBER(st, use_curvature);
  BIND_STRUCT_MEMBER(st, use_sharp_features);
  BIND_STRUCT_MEMBER(st, sharp_angle);
  BIND_STRUCT_MEMBER(st, feature_hysteresis);
  BIND_STRUCT_MEMBER(st, feature_min_chain);
  BIND_STRUCT_MEMBER(st, use_density);
  BIND_STRUCT_MEMBER(st, quantize_direct_rounding);
  BIND_STRUCT_MEMBER(st, untangle_field_max_dev);
  BIND_STRUCT_MEMBER(st, quant_inj_iters);
  BIND_STRUCT_MEMBER(st, quant_seam_relax_iters);
  BIND_STRUCT_MEMBER(st, quant_local_untangle_iters);
  BIND_STRUCT_MEMBER(st, quant_cone_lattice);
  BIND_STRUCT_MEMBER(st, quant_cone_lock_plus2);
  BIND_STRUCT_MEMBER(st, quant_eliminate);
  BIND_STRUCT_MEMBER(st, quant_lattice_round);
  BIND_STRUCT_MEMBER(st, quant_ring_stretch);
  BIND_STRUCT_MEMBER(st, reproject);
  BIND_STRUCT_MEMBER(st, cap_odd_holes);
  BIND_STRUCT_MEMBER(st, smooth_iterations);
  BIND_STRUCT_MEMBER(st, smooth_strength);
  BIND_STRUCT_MEMBER(st, seed);
  BIND_STRUCT_MEMBER(st, triage);
  BIND_STRUCT_MEMBER(st, triage_weld_rel);
  BIND_STRUCT_MEMBER(st, triage_min_component_frac);
  BIND_STRUCT_MEMBER(st, input_hole_fill_max_frac);
  BIND_STRUCT_MEMBER(st, per_component);
  BIND_STRUCT_MEMBER(st, curvature_smooth_iters);
  BIND_STRUCT_MEMBER(st, curvature_smooth_lambda);
  BIND_STRUCT_MEMBER(st, field_smoothness);
  BIND_STRUCT_MEMBER(st, curvature_weight);
  BIND_STRUCT_MEMBER(st, field_keep_targets);
  BIND_STRUCT_MEMBER(st, field_feature_length);
  BIND_STRUCT_MEMBER(st, crease_weight);
  BIND_STRUCT_MEMBER(st, singularity_cancel);
  BIND_STRUCT_MEMBER(st, singularity_cancel_max_sep);
  BIND_STRUCT_MEMBER(st, auto_density);
  BIND_STRUCT_MEMBER(st, density_min);
  BIND_STRUCT_MEMBER(st, density_max);
  BIND_STRUCT_MEMBER(st, fit_density);
  BIND_STRUCT_MEMBER(st, fit_density_detail);
  BIND_STRUCT_MEMBER(st, density_gradation);
  BIND_STRUCT_MEMBER(st, density_gradation_iters);
  BIND_STRUCT_MEMBER(st, pre_remesh);
  BIND_STRUCT_MEMBER(st, pre_remesh_target);
  BIND_STRUCT_MEMBER(st, pre_remesh_iters);
  BIND_STRUCT_MEMBER(st, pre_remesh_density);
  BIND_STRUCT_MEMBER(st, pre_remesh_gradation);
  BIND_STRUCT_MEMBER(st, pre_remesh_gradation_iters);
  BIND_STRUCT_MEMBER(st, pre_remesh_align);
  BIND_STRUCT_MEMBER(st, pre_remesh_field_cadence);
  BIND_STRUCT_MEMBER(st, pre_remesh_bootstrap_iters);
  BIND_STRUCT_MEMBER(st, pre_remesh_smooth_iters);
  BIND_STRUCT_MEMBER(st, pre_remesh_smooth_lambda);
  BIND_STRUCT_MEMBER(st, pre_remesh_converge_eps);
  BIND_STRUCT_MEMBER(st, pre_remesh_preserve_features);
  BIND_STRUCT_MEMBER(st, pre_remesh_sharp_angle);
  BIND_STRUCT_MEMBER(st, pre_remesh_trace);
  BIND_STRUCT_MEMBER(st, pre_remesh_anchors);
  BIND_STRUCT_MEMBER(st, auto_retry);
  BIND_STRUCT_MEMBER(st, max_attempts);
  BIND_STRUCT_MEMBER(st, fast_decimate);
  BIND_STRUCT_MEMBER(st, fast_quantize);

  return st;
}

void registerBindings(litestl::binding::BindingManager &manager)
{
  manager.add(RemeshParams::defineBindings());
}

} // namespace sculptcore::remesh
