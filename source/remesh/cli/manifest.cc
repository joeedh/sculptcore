/** Writes the quad-remesh CLI's JSON manifest, plus the JSON string and
 * enum helpers it uses. */

#include "manifest.h"

#include "remesh_cli_config.h"

#include <cmath>
#include <cstdio>
#include <string>

namespace sculptcore::remesh::cli {

using litestl::math::float3;

namespace {

const char *jb(bool b)
{
  return b ? "true" : "false";
}

const char *ssName(remesh::StageStatus s)
{
  switch (s) {
  case remesh::StageStatus::Ok:
    return "ok";
  case remesh::StageStatus::Failed:
    return "failed";
  default:
    return "skipped";
  }
}

/** A number as JSON text: 9 significant digits, or null when it is not finite. */
struct Num {
  char s[32];

  explicit Num(double v)
  {
    std::snprintf(s, sizeof(s), std::isfinite(v) ? "%.9g" : "null", v);
  }
};

// Escape a string for embedding in a JSON double-quoted value. Critically this
// turns Windows path backslashes into `\\` (a bare `\s` is an invalid JSON
// escape that breaks strict parsers like JS JSON.parse).
std::string jstr(const std::string &s)
{
  std::string o;
  o.reserve(s.size() + 8);
  for (char c : s) {
    switch (c) {
    case '\\':
      o += "\\\\";
      break;
    case '"':
      o += "\\\"";
      break;
    case '\n':
      o += "\\n";
      break;
    case '\r':
      o += "\\r";
      break;
    case '\t':
      o += "\\t";
      break;
    default:
      if (static_cast<unsigned char>(c) < 0x20) {
        char buf[8];
        std::snprintf(buf, sizeof(buf), "\\u%04x", c);
        o += buf;
      } else {
        o += c;
      }
    }
  }
  return o;
}

} // namespace

bool writeManifest(const char *path,
                   const std::string &jsonName,
                   const std::string &objPath,
                   const std::string &inName,
                   const std::string &inPath,
                   int inVerts,
                   int inFaces,
                   int guideFaces,
                   const float3 &amin,
                   const float3 &amax,
                   const std::string &preset,
                   const remesh::RemeshParams &p,
                   const mesh::RemeshReport &r,
                   const mesh::RemeshReport &rin,
                   const remesh::RemeshRunReport &rep,
                   long long durationMs)
{
  std::FILE *f = std::fopen(path, "wb");
  if (!f)
    return false;

  auto f3 = [&](const float3 &v) {
    std::fprintf(f, "[%s, %s, %s]", Num(v[0]).s, Num(v[1]).s, Num(v[2]).s);
  };

  std::fprintf(f, "{\n");
  std::fprintf(f, "  \"schema\": \"remesh-manifest/1\",\n");
  std::fprintf(f, "  \"timestamp\": \"%s\",\n", jstr(jsonName).c_str());
  std::fprintf(f, "  \"git_commit\": \"%s\",\n", jstr(REMESH_CLI_GIT_COMMIT).c_str());
  std::fprintf(f, "  \"duration_ms\": %lld,\n", durationMs);

  std::fprintf(f, "  \"input\": {\n");
  std::fprintf(f, "    \"name\": \"%s\",\n", jstr(inName).c_str());
  std::fprintf(f, "    \"path\": \"%s\",\n", jstr(inPath).c_str());
  std::fprintf(f, "    \"verts\": %d,\n", inVerts);
  std::fprintf(f, "    \"faces\": %d,\n", inFaces);
  std::fprintf(f, "    \"guide_faces\": %d,\n", guideFaces);
  std::fprintf(f, "    \"components\": %d,\n", rin.component_count);
  std::fprintf(f, "    \"holes\": %d,\n", rin.boundary_loop_count);
  std::fprintf(f, "    \"manifold\": %s,\n", jb(rin.manifold));
  std::fprintf(f, "    \"aabb_min\": ");
  f3(amin);
  std::fprintf(f, ",\n    \"aabb_max\": ");
  f3(amax);
  std::fprintf(f, "\n  },\n");

  std::fprintf(f, "  \"params\": {\n");
  std::fprintf(f, "    \"preset\": \"%s\",\n", jstr(preset).c_str());
  std::fprintf(f, "    \"target_quad_count\": %d,\n", p.target_quad_count);
  std::fprintf(f, "    \"target_edge_length\": %s,\n", Num(p.target_edge_length).s);
  std::fprintf(f, "    \"use_curvature\": %s,\n", jb(p.use_curvature));
  std::fprintf(f, "    \"use_sharp_features\": %s,\n", jb(p.use_sharp_features));
  std::fprintf(f, "    \"sharp_angle\": %s,\n", Num(p.sharp_angle).s);
  std::fprintf(f, "    \"feature_hysteresis\": %s,\n", Num(p.feature_hysteresis).s);
  std::fprintf(f, "    \"feature_min_chain\": %d,\n", p.feature_min_chain);
  std::fprintf(f, "    \"use_density\": %s,\n", jb(p.use_density));
  std::fprintf(
      f, "    \"quantize_direct_rounding\": %s,\n", jb(p.quantize_direct_rounding));
  std::fprintf(
      f, "    \"untangle_field_max_dev\": %s,\n", Num(p.untangle_field_max_dev).s);
  std::fprintf(f, "    \"quant_inj_iters\": %d,\n", p.quant_inj_iters);
  std::fprintf(f, "    \"quant_seam_relax_iters\": %d,\n", p.quant_seam_relax_iters);
  std::fprintf(
      f, "    \"quant_local_untangle_iters\": %d,\n", p.quant_local_untangle_iters);
  std::fprintf(f, "    \"quant_cone_lattice\": %s,\n", jb(p.quant_cone_lattice));
  std::fprintf(f, "    \"quant_cone_lock_plus2\": %s,\n", jb(p.quant_cone_lock_plus2));
  std::fprintf(f, "    \"quant_eliminate\": %s,\n", jb(p.quant_eliminate));
  std::fprintf(f, "    \"quant_lattice_round\": %s,\n", jb(p.quant_lattice_round));
  std::fprintf(f, "    \"quant_ring_stretch\": %s,\n", Num(p.quant_ring_stretch).s);
  std::fprintf(f, "    \"reproject\": %s,\n", jb(p.reproject));
  std::fprintf(f, "    \"cap_odd_holes\": %s,\n", jb(p.cap_odd_holes));
  std::fprintf(f, "    \"smooth_iterations\": %d,\n", p.smooth_iterations);
  std::fprintf(f, "    \"smooth_strength\": %s,\n", Num(p.smooth_strength).s);
  std::fprintf(f, "    \"seed\": %u,\n", p.seed);
  std::fprintf(f, "    \"triage\": %s,\n", jb(p.triage));
  std::fprintf(f, "    \"triage_weld_rel\": %s,\n", Num(p.triage_weld_rel).s);
  std::fprintf(
      f, "    \"triage_min_component_frac\": %s,\n", Num(p.triage_min_component_frac).s);
  std::fprintf(
      f, "    \"input_hole_fill_max_frac\": %s,\n", Num(p.input_hole_fill_max_frac).s);
  std::fprintf(f, "    \"per_component\": %s,\n", jb(p.per_component));
  std::fprintf(f, "    \"curvature_smooth_iters\": %d,\n", p.curvature_smooth_iters);
  std::fprintf(
      f, "    \"curvature_smooth_lambda\": %s,\n", Num(p.curvature_smooth_lambda).s);
  std::fprintf(f, "    \"field_smoothness\": %s,\n", Num(p.field_smoothness).s);
  std::fprintf(f, "    \"curvature_weight\": %s,\n", Num(p.curvature_weight).s);
  std::fprintf(f, "    \"field_keep_targets\": %s,\n", jb(p.field_keep_targets));
  std::fprintf(f, "    \"field_feature_length\": %s,\n", Num(p.field_feature_length).s);
  std::fprintf(f, "    \"crease_weight\": %s,\n", Num(p.crease_weight).s);
  std::fprintf(f, "    \"singularity_cancel\": %s,\n", jb(p.singularity_cancel));
  std::fprintf(f,
               "    \"singularity_cancel_max_sep\": %s,\n",
               Num(p.singularity_cancel_max_sep).s);
  std::fprintf(f, "    \"auto_density\": %s,\n", jb(p.auto_density));
  std::fprintf(f, "    \"density_min\": %s,\n", Num(p.density_min).s);
  std::fprintf(f, "    \"density_max\": %s,\n", Num(p.density_max).s);
  std::fprintf(f, "    \"fit_density\": %s,\n", jb(p.fit_density));
  std::fprintf(f, "    \"fit_density_detail\": %s,\n", Num(p.fit_density_detail).s);
  std::fprintf(f, "    \"density_gradation\": %s,\n", Num(p.density_gradation).s);
  std::fprintf(f, "    \"density_gradation_iters\": %d,\n", p.density_gradation_iters);
  std::fprintf(f, "    \"pre_remesh\": %s,\n", jb(p.pre_remesh));
  std::fprintf(f, "    \"pre_remesh_target\": %s,\n", Num(p.pre_remesh_target).s);
  std::fprintf(f, "    \"pre_remesh_iters\": %d,\n", p.pre_remesh_iters);
  std::fprintf(f, "    \"pre_remesh_density\": %s,\n", jb(p.pre_remesh_density));
  std::fprintf(f, "    \"pre_remesh_gradation\": %s,\n", Num(p.pre_remesh_gradation).s);
  std::fprintf(
      f, "    \"pre_remesh_gradation_iters\": %d,\n", p.pre_remesh_gradation_iters);
  std::fprintf(f, "    \"pre_remesh_align\": %s,\n", Num(p.pre_remesh_align).s);
  std::fprintf(f, "    \"pre_remesh_field_cadence\": %d,\n", p.pre_remesh_field_cadence);
  std::fprintf(
      f, "    \"pre_remesh_bootstrap_iters\": %d,\n", p.pre_remesh_bootstrap_iters);
  std::fprintf(f, "    \"pre_remesh_smooth_iters\": %d,\n", p.pre_remesh_smooth_iters);
  std::fprintf(
      f, "    \"pre_remesh_smooth_lambda\": %s,\n", Num(p.pre_remesh_smooth_lambda).s);
  std::fprintf(
      f, "    \"pre_remesh_converge_eps\": %s,\n", Num(p.pre_remesh_converge_eps).s);
  std::fprintf(f,
               "    \"pre_remesh_preserve_features\": %s,\n",
               jb(p.pre_remesh_preserve_features));
  std::fprintf(
      f, "    \"pre_remesh_sharp_angle\": %s,\n", Num(p.pre_remesh_sharp_angle).s);
  std::fprintf(f, "    \"pre_remesh_trace\": %s,\n", jb(p.pre_remesh_trace));
  std::fprintf(f, "    \"pre_remesh_anchors\": %s,\n", jb(p.pre_remesh_anchors));
  std::fprintf(f, "    \"auto_retry\": %s,\n", jb(p.auto_retry));
  std::fprintf(f, "    \"max_attempts\": %d,\n", p.max_attempts);
  std::fprintf(f, "    \"fast_decimate\": %s,\n", jb(p.fast_decimate));
  std::fprintf(f, "    \"fast_quantize\": %s\n", jb(p.fast_quantize));
  std::fprintf(f, "  },\n");

  std::fprintf(f, "  \"output\": {\n");
  std::fprintf(f, "    \"path\": \"%s\",\n", jstr(objPath).c_str());
  std::fprintf(f, "    \"verts\": %d,\n", r.vert_count);
  std::fprintf(f, "    \"edges\": %d,\n", r.edge_count);
  std::fprintf(f, "    \"faces\": %d,\n", r.face_count);
  std::fprintf(f, "    \"quads\": %d,\n", r.quad_count);
  std::fprintf(f, "    \"tris\": %d,\n", r.tri_count);
  std::fprintf(f, "    \"ngons\": %d\n", r.ngon_count);
  std::fprintf(f, "  },\n");

  std::fprintf(f, "  \"validation\": {\n");
  std::fprintf(f, "    \"manifold\": %s,\n", jb(r.manifold));
  std::fprintf(f, "    \"manifold_error\": \"%s\",\n", jstr(r.manifold_error).c_str());
  std::fprintf(f, "    \"euler\": %d,\n", r.euler);
  std::fprintf(f, "    \"consistent_winding\": %s,\n", jb(r.consistent_winding));
  std::fprintf(f, "    \"non_manifold_edges\": %d,\n", r.non_manifold_edges);
  std::fprintf(f, "    \"boundary_edges\": %d,\n", r.boundary_edges);
  std::fprintf(f, "    \"degenerate_faces\": %d,\n", r.degenerate_faces);
  std::fprintf(f, "    \"inverted_faces\": %d,\n", r.inverted_faces);
  std::fprintf(f, "    \"all_quad\": %s,\n", jb(r.all_quad));
  std::fprintf(f, "    \"irregular_interior_verts\": %d,\n", r.irregular_interior_verts);
  std::fprintf(f, "    \"interior_vert_count\": %d,\n", r.interior_vert_count);
  std::fprintf(f, "    \"regular_interior_frac\": %s,\n", Num(r.regular_interior_frac).s);
  std::fprintf(f, "    \"component_count\": %d,\n", r.component_count);
  std::fprintf(f, "    \"boundary_loop_count\": %d,\n", r.boundary_loop_count);
  std::fprintf(f, "    \"boundary_dev_mean\": %s,\n", Num(r.boundary_dev_mean).s);
  std::fprintf(f, "    \"boundary_dev_max\": %s,\n", Num(r.boundary_dev_max).s);
  std::fprintf(f, "    \"input_dist_mean\": %s,\n", Num(r.input_dist_mean).s);
  std::fprintf(f, "    \"input_dist_max\": %s,\n", Num(r.input_dist_max).s);
  std::fprintf(f, "    \"reference_angle_mean\": %s,\n", Num(r.reference_angle_mean).s);
  std::fprintf(
      f, "    \"reference_angle_over20\": %s,\n", Num(r.reference_angle_over20).s);
  std::fprintf(f, "    \"reference_covered\": %s,\n", Num(r.reference_covered).s);
  std::fprintf(f, "    \"quad_strips\": %d,\n", r.quad_strips);
  std::fprintf(f, "    \"longest_strip\": %d,\n", r.longest_strip);
  std::fprintf(f, "    \"longest_strip_frac\": %s,\n", Num(r.longest_strip_frac).s);
  std::fprintf(f, "    \"crossed_twice_frac\": %s,\n", Num(r.crossed_twice_frac).s);
  std::fprintf(f, "    \"max_component_irregular\": %d,\n", r.max_component_irregular);
  std::fprintf(
      f, "    \"max_adjacent_area_ratio\": %s,\n", Num(r.max_adjacent_area_ratio).s);
  std::fprintf(
      f, "    \"max_adjacent_edge_ratio\": %s,\n", Num(r.max_adjacent_edge_ratio).s);
  std::fprintf(f, "    \"min_interior_angle\": %s,\n", Num(r.min_interior_angle).s);
  std::fprintf(f, "    \"min_angle_hist\": [");
  for (int i = 0; i < 9; i++)
    std::fprintf(f, "%s%d", i ? ", " : "", r.min_angle_hist[i]);
  std::fprintf(f, "],\n");
  std::fprintf(f, "    \"parametrization_folds\": %d,\n", r.parametrization_folds);
  std::fprintf(f, "    \"isolines_checked\": %s,\n", jb(r.isolines_checked));
  std::fprintf(f, "    \"spiral_isolines\": %d,\n", r.spiral_isolines);
  std::fprintf(f, "    \"open_isolines\": %d,\n", r.open_isolines);
  std::fprintf(f, "    \"closed_isolines\": %d\n", r.closed_isolines);
  std::fprintf(f, "  },\n");

  // Run report: per-stage status + solver stats (see remesh_report.h). The
  // pre-extraction fold count and min Jacobian come from the solve mesh, so they
  // live here (and are mirrored into validation.parametrization_folds).
  std::fprintf(f, "  \"run\": {\n");
  std::fprintf(f, "    \"success\": %s,\n", jb(rep.success));
  std::fprintf(f, "    \"failure_reason\": \"%s\",\n", jstr(rep.failure_reason).c_str());
  std::fprintf(f, "    \"pipeline_ms\": %lld,\n", rep.duration_ms);
  std::fprintf(f, "    \"num_singularities\": %d,\n", rep.num_singularities);
  std::fprintf(f, "    \"index_sum\": %d,\n", rep.index_sum);
  std::fprintf(f, "    \"field_solved_eigen\": %s,\n", jb(rep.field_solved_eigen));
  std::fprintf(f, "    \"field_close_pairs\": %d,\n", rep.field_close_pairs);
  std::fprintf(f, "    \"field_clutter_verts\": %d,\n", rep.field_clutter_verts);
  std::fprintf(f, "    \"cancel_attempted_pairs\": %d,\n", rep.cancel_attempted_pairs);
  std::fprintf(f, "    \"cancel_cancelled_pairs\": %d,\n", rep.cancel_cancelled_pairs);
  std::fprintf(f, "    \"cancel_reverted_rounds\": %d,\n", rep.cancel_reverted_rounds);
  std::fprintf(
      f, "    \"cancel_singularities_after\": %d,\n", rep.cancel_singularities_after);
  std::fprintf(
      f, "    \"field_agreement_solve\": %s,\n", Num(rep.field_agreement_solve).s);
  std::fprintf(
      f, "    \"field_agreement_final\": %s,\n", Num(rep.field_agreement_final).s);
  std::fprintf(f, "    \"density_fit_solved\": %s,\n", jb(rep.density_fit_solved));
  std::fprintf(f, "    \"density_fit_clamped\": %s,\n", Num(rep.density_fit_clamped).s);
  std::fprintf(
      f, "    \"density_fit_turn_error\": %s,\n", Num(rep.density_fit_turn_error).s);
  std::fprintf(f, "    \"parametrization_folds\": %d,\n", rep.parametrization_folds);
  std::fprintf(f, "    \"min_jacobian\": %s,\n", Num(rep.min_jacobian).s);
  std::fprintf(f, "    \"quantize_feasible\": %s,\n", jb(rep.quantize_feasible));
  std::fprintf(f, "    \"quantize_fallback\": %s,\n", jb(rep.quantize_fallback));
  std::fprintf(f, "    \"solve_faces\": %d,\n", rep.solve_faces);
  std::fprintf(f, "    \"derived_edge_length\": %s,\n", Num(rep.derived_edge_length).s);
  std::fprintf(f, "    \"quad_count_actual\": %d,\n", rep.quad_count_actual);
  std::fprintf(f, "    \"components_total\": %d,\n", rep.components_total);
  std::fprintf(f, "    \"components_remeshed\": %d,\n", rep.components_remeshed);
  std::fprintf(f, "    \"components_failed\": %d,\n", rep.components_failed);
  // Quantize-stage profile (plans/miq.md Q0): rounding rounds, solver-primitive
  // counts, and per-phase wall-clocks. Timing lives here (results.json), never
  // in the corpus metrics.csv (deterministic columns only).
  const remesh::QuantizeStats &qz = rep.quantize_stats;
  std::fprintf(f, "    \"quantize\": {\n");
  std::fprintf(f, "      \"rounds\": %d,\n", qz.iters);
  std::fprintf(f, "      \"classes\": %d,\n", qz.num_classes);
  std::fprintf(f, "      \"cut_sides\": %d,\n", qz.num_cut_edges);
  std::fprintf(f, "      \"residual\": %s,\n", Num(qz.max_integer_residual).s);
  std::fprintf(f, "      \"num_singularities\": %d,\n", qz.num_singularities);
  std::fprintf(f, "      \"spurious_pairs\": %d,\n", qz.spurious_pairs);
  std::fprintf(f, "      \"stopped_after\": %d,\n", qz.stopped_after);
  std::fprintf(f, "      \"cut_mode\": %d,\n", p.quant_cut_mode);
  std::fprintf(f, "      \"cut_seed\": %u,\n", unsigned(p.quant_cut_seed));
  std::fprintf(f, "      \"param_folds\": %d,\n", qz.parametrization_folds);
  std::fprintf(f, "      \"min_jacobian\": %s,\n", Num(qz.min_jacobian).s);
  std::fprintf(f, "      \"cone_gap_n\": %d,\n", qz.cone_gap_n);
  std::fprintf(f, "      \"cone_gap_over_quarter\": %d,\n", qz.cone_gap_over_quarter);
  std::fprintf(f, "      \"cone_gap_max\": %s,\n", Num(qz.cone_gap_max).s);
  std::fprintf(f, "      \"cone_gap_mean\": %s,\n", Num(qz.cone_gap_mean).s);
  std::fprintf(f, "      \"seamless_folds\": %d,\n", qz.seamless_folds);
  std::fprintf(
      f, "      \"seamless_folds_near_pairs\": %d,\n", qz.seamless_folds_near_pairs);
  std::fprintf(f, "      \"field_dev_mean_deg\": %s,\n", Num(qz.field_dev_mean_deg).s);
  std::fprintf(f, "      \"field_dev_max_deg\": %s,\n", Num(qz.field_dev_max_deg).s);
  std::fprintf(f, "      \"field_dev_frac\": %s,\n", Num(qz.field_dev_frac).s);
  std::fprintf(f, "      \"full_refactors\": %d,\n", qz.full_refactors);
  std::fprintf(f, "      \"updowns\": %d,\n", qz.updowns);
  std::fprintf(f, "      \"simp_refreshes\": %d,\n", qz.simp_refreshes);
  std::fprintf(f, "      \"back_solves\": %d,\n", qz.back_solves);
  std::fprintf(f, "      \"tier1b_probes\": %d,\n", qz.tier1b_probes);
  std::fprintf(f, "      \"tier1b_accepts\": %d,\n", qz.tier1b_accepts);
  std::fprintf(f, "      \"stiffen_fold_drop\": %d,\n", qz.stiffen_fold_drop);
  std::fprintf(f, "      \"tier3_movable\": %d,\n", qz.tier3_movable);
  std::fprintf(f, "      \"tier3_accepted\": %d,\n", qz.tier3_accepted);
  std::fprintf(f, "      \"tier3_fold_drop\": %d,\n", qz.tier3_fold_drop);
  std::fprintf(f, "      \"cones_lockset\": %d,\n", qz.cones_lockset);
  std::fprintf(f, "      \"cones_open\": %d,\n", qz.cones_open);
  std::fprintf(f, "      \"cones_outside\": %d,\n", qz.cones_outside);
  std::fprintf(f, "      \"cones_locked\": %d,\n", qz.cones_locked);
  std::fprintf(f, "      \"cone_lock_batches\": %d,\n", qz.cone_lock_batches);
  std::fprintf(f, "      \"cone_lock_unforced\": %d,\n", qz.cone_lock_unforced);
  std::fprintf(f, "      \"cone_shift_sum\": %s,\n", Num(qz.cone_shift_sum).s);
  std::fprintf(f, "      \"cone_shift_max\": %s,\n", Num(qz.cone_shift_max).s);
  std::fprintf(f, "      \"max_cone_residual\": %s,\n", Num(qz.max_cone_residual).s);
  std::fprintf(f, "      \"cone_lock_coincident\": %d,\n", qz.cone_lock_coincident);
  std::fprintf(f, "      \"max_loop_closure\": %s,\n", Num(qz.max_loop_closure).s);
  std::fprintf(f, "      \"elim_rows\": %d,\n", qz.elim_rows);
  std::fprintf(f, "      \"elim_rowless_open\": %d,\n", qz.elim_rowless_open);
  std::fprintf(
      f, "      \"elim_rowless_misoriented\": %d,\n", qz.elim_rowless_misoriented);
  std::fprintf(f, "      \"elim_rowless_multifan\": %d,\n", qz.elim_rowless_multifan);
  std::fprintf(f, "      \"elim_rowless_unlocked\": %d,\n", qz.elim_rowless_unlocked);
  std::fprintf(f, "      \"elim_pinned\": %d,\n", qz.elim_pinned);
  std::fprintf(f, "      \"elim_branches\": %d,\n", qz.elim_branches);
  std::fprintf(f, "      \"elim_branches_zero\": %d,\n", qz.elim_branches_zero);
  std::fprintf(f, "      \"elim_junctions\": %d,\n", qz.elim_junctions);
  std::fprintf(f, "      \"elim_free_cones\": %d,\n", qz.elim_free_cones);
  std::fprintf(f, "      \"elim_free_branches\": %d,\n", qz.elim_free_branches);
  std::fprintf(f, "      \"elim_root_relations\": %d,\n", qz.elim_root_relations);
  std::fprintf(f, "      \"elim_root_dependent\": %d,\n", qz.elim_root_dependent);
  std::fprintf(f, "      \"elim_root_div_max\": %d,\n", qz.elim_root_div_max);
  std::fprintf(f, "      \"elim_row_check\": %s,\n", Num(qz.elim_row_check).s);
  std::fprintf(f, "      \"closure_rows_violated\": %d,\n", qz.closure_rows_violated);
  std::fprintf(f, "      \"cone_row_violations\": %d,\n", qz.cone_row_violations);
  std::fprintf(f, "      \"elim_closure_exact\": %s,\n", jb(qz.elim_closure_exact));
  std::fprintf(f, "      \"elim_aborted\": %s,\n", jb(qz.elim_aborted));
  std::fprintf(f, "      \"elim_derived_sides\": %d,\n", qz.elim_derived_sides);
  std::fprintf(
      f, "      \"elim_derived_gap_max\": %s,\n", Num(qz.elim_derived_gap_max).s);
  std::fprintf(f,
               "      \"elim_derived_gap_mean\": %s,\n",
               Num(qz.elim_derived_sides > 0
                       ? qz.elim_derived_gap_sum / qz.elim_derived_sides
                       : 0.0)
                   .s);
  std::fprintf(f, "      \"elim_pivot_gap_max\": %s,\n", Num(qz.elim_pivot_gap_max).s);
  std::fprintf(f, "      \"elim_solve_check\": %s,\n", Num(qz.elim_solve_check).s);
  std::fprintf(f, "      \"gs_rounds\": %d,\n", qz.gs_rounds);
  std::fprintf(f, "      \"gs_converged\": %d,\n", qz.gs_converged);
  std::fprintf(f, "      \"gs_visits\": %d,\n", qz.gs_visits);
  std::fprintf(f, "      \"gs_touched_total\": %d,\n", qz.gs_touched_total);
  std::fprintf(f, "      \"gs_touched_max\": %d,\n", qz.gs_touched_max);
  std::fprintf(f, "      \"resort_full\": %d,\n", qz.resort_full);
  std::fprintf(f, "      \"resort_incr\": %d,\n", qz.resort_incr);
  std::fprintf(f, "      \"resort_keys\": %d,\n", qz.resort_keys);
  std::fprintf(f, "      \"total_ms\": %s,\n", Num(qz.total_ms).s);
  std::fprintf(f, "      \"setup_ms\": %s,\n", Num(qz.setup_ms).s);
  std::fprintf(f, "      \"initial_factor_ms\": %s,\n", Num(qz.initial_factor_ms).s);
  std::fprintf(f, "      \"arap_ms\": %s,\n", Num(qz.arap_ms).s);
  std::fprintf(f, "      \"rounding_ms\": %s,\n", Num(qz.rounding_ms).s);
  std::fprintf(f, "      \"round_assemble_ms\": %s,\n", Num(qz.round_assemble_ms).s);
  std::fprintf(f, "      \"round_refactor_ms\": %s,\n", Num(qz.round_refactor_ms).s);
  std::fprintf(f, "      \"round_updown_ms\": %s,\n", Num(qz.round_updown_ms).s);
  std::fprintf(f, "      \"round_backsolve_ms\": %s,\n", Num(qz.round_backsolve_ms).s);
  std::fprintf(f, "      \"convert_ms\": %s,\n", Num(qz.convert_ms).s);
  std::fprintf(f, "      \"gs_ms\": %s,\n", Num(qz.gs_ms).s);
  std::fprintf(f, "      \"tier1b_ms\": %s,\n", Num(qz.tier1b_ms).s);
  std::fprintf(f, "      \"stiffen_ms\": %s,\n", Num(qz.stiffen_ms).s);
  std::fprintf(f, "      \"tier3_ms\": %s,\n", Num(qz.tier3_ms).s);
  std::fprintf(f, "      \"lock_cones_ms\": %s,\n", Num(qz.lock_cones_ms).s);
  std::fprintf(f, "      \"elim_ms\": %s,\n", Num(qz.elim_ms).s);
  std::fprintf(f, "      \"lattice_unknowns\": %d,\n", qz.lattice_unknowns);
  std::fprintf(f, "      \"lattice_energy\": %s,\n", Num(qz.lattice_energy).s);
  std::fprintf(f, "      \"rings_found\": %d,\n", qz.rings_found);
  std::fprintf(f, "      \"rings_held\": %d,\n", qz.rings_held);
  std::fprintf(f, "      \"rings_refused\": %d,\n", qz.rings_refused);
  std::fprintf(f, "      \"lattice_collapsed\": %d\n", qz.lattice_collapsed);
  std::fprintf(f, "    },\n");
  // Extraction hole accounting (Tier 6): why each residual output boundary rim
  // was capped or left open.
  const remesh::ExtractStats &ex = rep.extract_stats;
  std::fprintf(f, "    \"extract\": {\n");
  std::fprintf(f, "      \"grid_verts\": %d,\n", ex.num_grid_verts);
  std::fprintf(f, "      \"arcs\": %d,\n", ex.num_arcs);
  std::fprintf(f, "      \"open_arcs\": %d,\n", ex.open_arcs);
  std::fprintf(f, "      \"nonquad_cells\": %d,\n", ex.nonquad_cells);
  std::fprintf(f, "      \"holes_capped\": %d,\n", ex.holes_capped);
  std::fprintf(f, "      \"holes_capped_odd\": %d,\n", ex.holes_capped_odd);
  std::fprintf(f, "      \"odd_rims_paired\": %d,\n", ex.odd_rims_paired);
  std::fprintf(f, "      \"holes_pinched_split\": %d,\n", ex.holes_pinched_split);
  std::fprintf(f, "      \"holes_open\": %d,\n", ex.holes_open);
  std::fprintf(f, "      \"holes_open_border\": %d,\n", ex.holes_open_border);
  std::fprintf(f, "      \"holes_open_odd\": %d,\n", ex.holes_open_odd);
  std::fprintf(f, "      \"holes_open_size\": %d,\n", ex.holes_open_size);
  std::fprintf(f, "      \"holes_open_untraced\": %d,\n", ex.holes_open_untraced);
  std::fprintf(f, "      \"cap_max_fan\": %d,\n", ex.cap_max_fan);
  std::fprintf(f, "      \"cones_z2\": %d,\n", ex.cones_z2);
  std::fprintf(f, "      \"cones_half\": %d,\n", ex.cones_half);
  std::fprintf(f, "      \"cones_mixed\": %d,\n", ex.cones_mixed);
  std::fprintf(f, "      \"cones_hi_z2\": %d,\n", ex.cones_hi_z2);
  std::fprintf(f, "      \"cones_hi_half\": %d,\n", ex.cones_hi_half);
  std::fprintf(f, "      \"cones_hi_mixed\": %d,\n", ex.cones_hi_mixed);
  std::fprintf(f, "      \"cones_lock_z2\": %d,\n", ex.cones_lock_z2);
  std::fprintf(f, "      \"cones_lock_off\": %d,\n", ex.cones_lock_off);
  std::fprintf(f, "      \"skip_fold\": %d,\n", ex.skip_fold);
  std::fprintf(f, "      \"skip_degenerate\": %d,\n", ex.skip_degenerate);
  std::fprintf(f, "      \"skip_span\": %d,\n", ex.skip_span);
  std::fprintf(f, "      \"rims_cone_benign\": %d,\n", ex.rims_cone_benign);
  std::fprintf(f, "      \"rims_cone_half\": %d,\n", ex.rims_cone_half);
  std::fprintf(f, "      \"rims_cone_half_fold\": %d,\n", ex.rims_cone_half_fold);
  std::fprintf(f, "      \"rims_fold\": %d,\n", ex.rims_fold);
  std::fprintf(f, "      \"rims_fold_cones\": %d,\n", ex.rims_fold_cones);
  std::fprintf(f, "      \"rims_reverted\": %d,\n", ex.rims_reverted);
  std::fprintf(f, "      \"rims_span\": %d,\n", ex.rims_span);
  std::fprintf(f, "      \"rims_unattributed\": %d\n", ex.rims_unattributed);
  std::fprintf(f, "    },\n");
  // Tier-8 retry trail: one entry per attempt (attempts_run == 0 when the
  // retry loop was off); attempts[winner] produced the output above.
  std::fprintf(f, "    \"retry\": {\n");
  std::fprintf(f, "      \"attempts_run\": %d,\n", rep.attempts_run);
  std::fprintf(f, "      \"winner\": %d,\n", rep.winner);
  std::fprintf(f,
               "      \"winner_escalation\": \"%s\",\n",
               rep.winner >= 0 ? rep.attempts[rep.winner].escalation : "");
  std::fprintf(f, "      \"attempts\": [");
  for (int i = 0; i < rep.attempts_run; i++) {
    const remesh::RemeshRunReport::RetryAttempt &a = rep.attempts[i];
    std::fprintf(f,
                 "%s\n        {\"escalation\": \"%s\", \"success\": %s, "
                 "\"quantize_feasible\": %s, "
                 "\"failure_reason\": \"%s\", \"folds\": %d, "
                 "\"singularities\": %d, \"inverted\": %d, "
                 "\"odd_residuals\": %d, \"edge_ratio\": %s, "
                 "\"from_original\": %s, \"duration_ms\": %lld, "
                 "\"field_smoothness\": %s, \"curvature_smooth_iters\": %d, "
                 "\"density_gradation\": %s, \"pre_remesh\": %s, "
                 "\"target_edge_length\": %s, \"target_quad_count\": %d}",
                 i ? "," : "",
                 a.escalation,
                 jb(a.success),
                 jb(a.quantize_feasible),
                 jstr(a.failure_reason).c_str(),
                 a.parametrization_folds,
                 a.num_singularities,
                 a.inverted_faces,
                 a.odd_residuals,
                 Num(a.max_adjacent_edge_ratio).s,
                 jb(a.from_original),
                 a.duration_ms,
                 Num(a.params.field_smoothness).s,
                 a.params.curvature_smooth_iters,
                 Num(a.params.density_gradation).s,
                 jb(a.params.pre_remesh),
                 Num(a.params.target_edge_length).s,
                 a.params.target_quad_count);
  }
  std::fprintf(f, "%s]\n", rep.attempts_run ? "\n      " : "");
  std::fprintf(f, "    },\n");
  std::fprintf(f, "    \"stages\": {\n");
  std::fprintf(f, "      \"copy\": \"%s\",\n", ssName(rep.copy));
  std::fprintf(f, "      \"triage\": \"%s\",\n", ssName(rep.triage));
  std::fprintf(f, "      \"pre_remesh\": \"%s\",\n", ssName(rep.pre_remesh));
  std::fprintf(f, "      \"cross_field\": \"%s\",\n", ssName(rep.cross_field));
  std::fprintf(f, "      \"singularity\": \"%s\",\n", ssName(rep.singularity));
  std::fprintf(f, "      \"quantize\": \"%s\",\n", ssName(rep.quantize));
  std::fprintf(f, "      \"extract\": \"%s\",\n", ssName(rep.extract));
  std::fprintf(f, "      \"reproject\": \"%s\"\n", ssName(rep.reproject));
  std::fprintf(f, "    }\n");
  std::fprintf(f, "  },\n");

  // Tier-1 input-triage counts (remesh/triage.h). `ran` is false when triage was
  // gated off; the count fields are then all zero.
  const remesh::TriageReport &tg = rep.triage_report;
  std::fprintf(f, "  \"triage\": {\n");
  std::fprintf(f, "    \"ran\": %s,\n", jb(tg.ran));
  std::fprintf(f, "    \"welded_verts\": %d,\n", tg.welded_verts);
  std::fprintf(f, "    \"removed_degenerate_faces\": %d,\n", tg.removed_degenerate_faces);
  std::fprintf(f, "    \"removed_duplicate_faces\": %d,\n", tg.removed_duplicate_faces);
  std::fprintf(f, "    \"removed_wire_edges\": %d,\n", tg.removed_wire_edges);
  std::fprintf(f, "    \"removed_components\": %d,\n", tg.removed_components);
  std::fprintf(f, "    \"removed_component_verts\": %d,\n", tg.removed_component_verts);
  std::fprintf(f, "    \"non_manifold_edges\": %d,\n", tg.non_manifold_edges);
  std::fprintf(f, "    \"non_manifold_verts\": %d,\n", tg.non_manifold_verts);
  std::fprintf(f, "    \"input_holes_filled\": %d,\n", tg.input_holes_filled);
  std::fprintf(f, "    \"input_holes_kept\": %d,\n", tg.input_holes_kept);
  std::fprintf(f, "    \"input_hole_fill_faces\": %d,\n", tg.input_hole_fill_faces);
  std::fprintf(f, "    \"thin_sampled_faces\": %d,\n", tg.thin_sampled_faces);
  std::fprintf(f, "    \"thin_paired_faces\": %d,\n", tg.thin_paired_faces);
  std::fprintf(f, "    \"thin_area_frac\": %s,\n", Num(tg.thin_area_frac).s);
  std::fprintf(f, "    \"thin_thickness\": %s,\n", Num(tg.thin_thickness).s);
  std::fprintf(f, "    \"thin_sheet\": %s\n", jb(tg.thin_sheet));
  std::fprintf(f, "  },\n");

  // Tier-9 pre-remesh A/B effect (remesh_report.h::PreRemeshEffect). `ran` is
  // false when the pre-pass was gated off; the fields are then all zero.
  const remesh::RemeshRunReport::PreRemeshEffect &pe = rep.pre_remesh_effect;
  std::fprintf(f, "  \"pre_remesh\": {\n");
  std::fprintf(f, "    \"ran\": %s,\n", jb(pe.ran));
  std::fprintf(f, "    \"verts_in\": %d,\n", pe.verts_in);
  std::fprintf(f, "    \"verts_out\": %d,\n", pe.verts_out);
  std::fprintf(f, "    \"faces_in\": %d,\n", pe.faces_in);
  std::fprintf(f, "    \"faces_out\": %d,\n", pe.faces_out);
  std::fprintf(f, "    \"mean_edge_in\": %s,\n", Num(pe.mean_edge_in).s);
  std::fprintf(f, "    \"mean_edge_out\": %s,\n", Num(pe.mean_edge_out).s);
  std::fprintf(f, "    \"edge_cv_in\": %s,\n", Num(pe.edge_cv_in).s);
  std::fprintf(f, "    \"fold90_in\": %d,\n", pe.fold90_in);
  std::fprintf(f, "    \"fold90_out\": %d,\n", pe.fold90_out);
  std::fprintf(f, "    \"fold180_in\": %d,\n", pe.fold180_in);
  std::fprintf(f, "    \"fold180_out\": %d,\n", pe.fold180_out);
  std::fprintf(f, "    \"degen_in\": %d,\n", pe.degen_in);
  std::fprintf(f, "    \"degen_out\": %d,\n", pe.degen_out);
  std::fprintf(f, "    \"iters_run\": %d,\n", pe.iters_run);
  std::fprintf(f, "    \"converged\": %s,\n", jb(pe.converged));
  std::fprintf(f, "    \"coarsen_bootstrap\": %s,\n", jb(pe.coarsen_bootstrap));
  std::fprintf(f, "    \"target_resolved\": %s,\n", Num(pe.target_resolved).s);
  std::fprintf(f, "    \"iters_resolved\": %d,\n", pe.iters_resolved);
  std::fprintf(f, "    \"bootstrap_resolved\": %d,\n", pe.bootstrap_resolved);
  std::fprintf(f, "    \"duration_ms\": %lld\n", pe.duration_ms);
  std::fprintf(f, "  }\n");
  std::fprintf(f, "}\n");

  std::fclose(f);
  return true;
}

} // namespace sculptcore::remesh::cli
