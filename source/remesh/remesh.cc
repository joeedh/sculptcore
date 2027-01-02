/** QuadRemesh pipeline driver: quadRemeshAttempt runs one full pipeline pass,
 * and the public QuadRemesh wraps it in the Tier-8 retry ladder. The copy,
 * per-component and sizing helpers live in remesh_components.cc and
 * remesh_sizing.cc (declared in remesh_internal.h). */

#include "remesh/remesh.h"
#include "remesh/preremesh.h"
#include "remesh/remesh_internal.h"
#include "remesh/remesh_params.h"
#include "remesh/remesh_report.h"
#include "remesh/triage.h"

#include "remesh/extract/quad_extract.h"
#include "remesh/extract/reproject.h"
#include "remesh/field/constraints.h"
#include "remesh/field/cross_field.h"
#include "remesh/field/density.h"
#include "remesh/field/fit_density.h"
#include "remesh/field/singularity_adjust.h"
#include "remesh/quantize/quantize_ilp.h"

#include "dyntopo/dyntopo_trace.h"

#include "mesh/mesh.h"
#include "mesh/utils/mesh_validate.h"

#include "litestl/util/alloc.h"
#include "litestl/util/vector.h"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace sculptcore::remesh {

using namespace litestl;
using mesh::Mesh;
using namespace detail;

/* One full pipeline run. The public QuadRemesh below wraps this in the Tier-8
 * retry loop; with auto_retry off it is called exactly once (legacy path). */
static mesh::Mesh *quadRemeshAttempt(mesh::Mesh &input,
                                     const RemeshParams &params,
                                     RemeshProgressFn progress,
                                     void *user,
                                     RemeshRunReport *report)
{
#define PROG(pct, stage)                                                                 \
  do {                                                                                   \
    if (progress)                                                                        \
      progress(user, (pct), (stage));                                                    \
  } while (0)

  auto t_start = std::chrono::steady_clock::now();
  auto elapsedMs = [&]() -> long long {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now() - t_start)
        .count();
  };

  PROG(0, "copy");
  Mesh *work = buildTriCopy(input);
  if (report)
    report->copy = StageStatus::Ok;

  // Tier 1: optional input triage (weld near-coincident verts, drop degenerate
  // faces / tiny components, detect non-manifold). Defaults on; on clean input
  // it is a no-op (byte-identical), so the merge stays behavior-preserving.
  TriageReport tr;
  if (params.triage) {
    PROG(6, "triage");
    TriageParams tp;
    tp.weld_rel = params.triage_weld_rel;
    tp.min_component_frac = params.triage_min_component_frac;
    triageMesh(*work, tp, tr);
    if (report)
      report->triage = StageStatus::Ok;
  }

  // Tier 6.3: pre-solve input hole policy — fill tiny input boundary loops so
  // they don't seed spurious boundary constraints in the field solve. Large
  // boundaries stay open (the extract cap path classifies them as border).
  if (params.input_hole_fill_max_frac > 0.0f) {
    PROG(7, "hole_fill");
    fillInputHoles(*work, params.input_hole_fill_max_frac, tr);
  }

  // Resolve the operative quad edge length: explicit target_edge_length, or
  // derived from target_quad_count (L = sqrt(integral of density dA / N)).
  // Count mode refines L further below as the work mesh / density evolve.
  const bool count_mode = params.target_edge_length <= 0.0f;
  float L_quad = resolveTargetEdgeLength(*work, params);

  // Tier 6.6: detect-only thin double-sided sheet check. Opposing sheets closer
  // than half a quad edge can't be resolved at L_quad (the field/param see both
  // sides in one cell) — flagged as known-poor in the report, never repaired.
  if (params.triage) {
    detectThinSheets(*work, 0.5f * L_quad, tr);
  }
  if (report)
    report->triage_report = tr;

  // Tier 6.4: remesh disconnected components independently so one component's
  // field/singularities can't leak into another's solve. Sub-runs inherit the
  // globally resolved L_quad (explicit-length mode — triage / hole fill /
  // count-mode sizing already ran globally above); failed pieces are dropped.
  if (params.per_component) {
    util::Vector<Mesh *> pieces;
    splitComponents(*work, pieces);
    if (pieces.size() > 1) {
      PROG(8, "components");
      Mesh *merged = remeshPerComponent(pieces, params, L_quad, progress, user, report);
      for (Mesh *p : pieces) {
        alloc::Delete<Mesh>(p);
      }
      alloc::Delete<Mesh>(work);
      PROG(100, merged ? "done" : "failed");
      if (report) {
        report->duration_ms = elapsedMs();
        if (merged) {
          report->success = true;
          report->derived_edge_length = L_quad;
          report->quad_count_actual = merged->f.count;
          report->validation = mesh::remeshValidate(*merged);
          report->validation.parametrization_folds = report->parametrization_folds;
          report->validation_filled = true;
        }
      }
      return merged;
    }
    for (Mesh *p : pieces) {
      alloc::Delete<Mesh>(p);
    }
  }

  // Tier 9 (9d): field-aligned input pre-remesh — clean the working
  // triangulation's flow before the field solve. Sentinel knobs (target=0,
  // iters=0, bootstrap=-1) auto-resolve from the measured input; explicit
  // values always win.
  bool pre_remeshed = false;
  // 9g: the original full-res surface, kept alive from the pre-pass (anchor
  // source) through the final reproject (snap target). null = no anchors.
  Mesh *pre_full = nullptr;
  // Fast mode: coarsen the working copy to solve resolution before any global
  // solve, so field/param/quantize scale with the output complexity instead of
  // the input. Setting pre_remeshed routes the reproject onto the ORIGINAL.
  if (params.fast_decimate && !params.pre_remesh) {
    EdgeStats es = measureEdges(*work);
    float L_solve = std::fmax(0.8f * L_quad, 0.5f * es.median);
    if (es.mean > 0.0f && es.mean < 0.9f * L_solve) {
      PROG(14, "fast_decimate");
      decimateForSolve(*work, L_solve, params.seed);
      pre_remeshed = true;
    }
  }
  if (params.pre_remesh) {
    PROG(14, "pre_remesh");
    auto t_pre = std::chrono::steady_clock::now();

    EdgeStats es = measureEdges(*work);

    // Target: explicit > output resolution (count mode: 0.7x the quad edge,
    // floored at half the median input edge — see resolvePreRemeshTarget;
    // inlined here to reuse L_quad and es).
    float L_pre = params.pre_remesh_target > 0.0f
                      ? params.pre_remesh_target
                      : (count_mode ? std::fmax(0.7f * L_quad, 0.5f * es.median)
                                    : params.target_edge_length);
    // Edge budget (auto targets only — explicit pre_remesh_target wins):
    // the pre-pass may not coarsen away more than 20% of the edges it
    // receives. E scales ~1/L^2, so E_out/E_in >= 0.8 ==> L <= mean/sqrt(0.8).
    const bool budgeted = params.pre_remesh_target <= 0.0f && es.mean > 0.0f;
    float L_budget = budgeted ? es.mean / std::sqrt(0.8f) : 0.0f;
    if (budgeted) {
      L_pre = std::fmin(L_pre, L_budget);
    }
    mesh::FoldCounts fin = mesh::countGeometricFolds(*work);
    int verts_in = work->v.count, faces_in = work->f.count;

    // "Noisy" = measurable fold density or degenerate faces: distrust the
    // input's features/field longer (more bootstrap), expect more settle iters.
    bool noisy = fin.fold90 > work->e.count / 100 || fin.degenerate_faces > 0;
    float ratio = es.mean > 1e-20f ? es.mean / L_pre : 1.0f;
    float travel = std::fabs(std::log2(ratio < 1e-6f ? 1e-6f : ratio));

    int iters = params.pre_remesh_iters;
    if (iters <= 0) {
      // More resolution travel (|log2(mean/L)|) and more noise ⇒ more outer
      // iters; converge_eps stops clean inputs earlier regardless.
      iters = 3;
      if (travel > 1.0f)
        iters++;
      if (travel > 2.0f)
        iters++;
      if (noisy || es.cv > 0.6f)
        iters++;
    }
    int bootstrap = params.pre_remesh_bootstrap_iters;
    if (bootstrap < 0) {
      bootstrap = noisy ? 4 : (fin.fold90 == 0 && es.cv < 0.3f ? 1 : 2);
    }

    // Dense-input coarsen bootstrap: the rough field solve is the expensive
    // piece (it scales with V), so when the input sits far below the pre-pass
    // target, BK-coarsen once field-free before the loop.
    bool coarsen = es.mean > 0.0f && es.mean < 0.5f * L_pre;
    if (coarsen) {
      decimateForSolve(*work, L_pre, params.seed);
    }

    PreRemeshParams pp;
    pp.iters = iters;
    pp.target = L_pre;
    pp.density = params.pre_remesh_density;
    pp.gradation = params.pre_remesh_gradation;
    pp.gradation_iters = params.pre_remesh_gradation_iters;
    pp.align = params.pre_remesh_align;
    pp.field_cadence = params.pre_remesh_field_cadence;
    pp.bootstrap_iters = bootstrap;
    pp.seed = params.seed;
    pp.smooth_iters = params.pre_remesh_smooth_iters;
    pp.smooth_lambda = params.pre_remesh_smooth_lambda;
    pp.density_min = params.density_min;
    if (budgeted) {
      // Same budget for local coarsening: the density floor bounds the largest
      // local BK target (L_pre / sqrt(density_min)) at L_budget.
      float r = L_pre / L_budget;
      pp.density_min = std::fmax(params.density_min, r * r);
    }
    pp.density_max = params.density_max;
    pp.converge_eps = params.pre_remesh_converge_eps;
    pp.preserve_features = params.pre_remesh_preserve_features;
    pp.sharp_angle = params.pre_remesh_sharp_angle;
    if (params.pre_remesh_anchors && params.reproject) {
      pre_full = buildTriCopy(input);
      pp.source = pre_full;
    }
    dyntopo::DynTopoTrace trace;
    if (params.pre_remesh_trace) {
      pp.trace = &trace;
    }
    PreRemeshStats ps;
    preRemesh(*work, pp, &ps);
    pre_remeshed = true;
    if (params.pre_remesh_trace) {
      dyntopo::printTraceSummary(trace, "pre-conv");
    }

    if (report) {
      report->pre_remesh = StageStatus::Ok;
      auto &pe = report->pre_remesh_effect;
      pe.ran = true;
      pe.verts_in = verts_in;
      pe.faces_in = faces_in;
      pe.verts_out = work->v.count;
      pe.faces_out = work->f.count;
      pe.mean_edge_in = es.mean;
      pe.edge_cv_in = es.cv;
      pe.mean_edge_out = measureEdges(*work).mean;
      pe.fold90_in = fin.fold90;
      pe.fold180_in = fin.fold180;
      pe.degen_in = fin.degenerate_faces;
      mesh::FoldCounts fout = mesh::countGeometricFolds(*work);
      pe.fold90_out = fout.fold90;
      pe.fold180_out = fout.fold180;
      pe.degen_out = fout.degenerate_faces;
      pe.iters_run = ps.iters_run;
      pe.converged = ps.converged;
      pe.coarsen_bootstrap = coarsen;
      pe.target_resolved = L_pre;
      pe.iters_resolved = iters;
      pe.bootstrap_resolved = bootstrap;
      pe.duration_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - t_pre)
                           .count();
    }
  }

  // M2 cross field -> M3 singularity adjust -> M5 quantization (M5 rebuilds the
  // cut graph / seamless map internally). Mirrors test_remesh_extract's proven
  // sequence.
  PROG(25, "cross_field");
  CrossFieldParams cp;
  cp.use_curvature = params.use_curvature;
  cp.use_sharp_features = params.use_sharp_features;
  cp.sharp_angle = params.sharp_angle;
  cp.feature_hysteresis = params.feature_hysteresis;
  cp.feature_min_chain = params.feature_min_chain;
  cp.seed = params.seed;
  cp.curvature_smooth_iters = params.curvature_smooth_iters;
  cp.curvature_smooth_lambda = params.curvature_smooth_lambda;
  cp.field_smoothness = params.field_smoothness;
  cp.curvature_weight = params.curvature_weight;
  cp.feature_length = params.field_feature_length;
  cp.target_edge_length = L_quad;
  cp.crease_weight = params.crease_weight;
  cp.use_density = params.use_density && !params.auto_density;
  CrossFieldStats cfs = computeCrossField(*work, cp);
  if (report) {
    report->cross_field = StageStatus::Ok;
    report->solve_faces = work->f.count;
    report->num_singularities = cfs.num_singularities;
    report->index_sum = cfs.index_sum;
    report->field_solved_eigen = cfs.solved_eigen;
    SingularityPairStats sps = findSingularityPairs(*work, 2);
    report->field_close_pairs = sps.close_pairs;
    report->field_clutter_verts = sps.clutter_verts;
    FieldTargetStats fts = measureFieldTargets(*work);
    report->field_agreement_solve = fts.agreement;
    report->field_target_weight = fts.weight;
  }

  PROG(45, "singularity");
  SingularityAdjustParams sap;
  sap.seed = params.seed;
  sap.keep_targets = params.field_keep_targets;
  adjustSingularities(*work, sap);
  if (report)
    report->singularity = StageStatus::Ok;

  // Tier 5: annihilate sub-resolution noise pairs while the field is still
  // cheap to edit. L_quad is the pre-density estimate; the gate needs scale only.
  if (params.singularity_cancel) {
    SingularityCancelParams scp;
    scp.target_edge_length = L_quad;
    scp.max_sep = params.singularity_cancel_max_sep;
    scp.seed = params.seed;
    scp.keep_targets = params.field_keep_targets;
    SingularityCancelStats scs = cancelSingularityPairs(*work, scp);
    if (report) {
      report->cancel_attempted_pairs = scs.attempted_pairs;
      report->cancel_cancelled_pairs = scs.cancelled_pairs;
      report->cancel_reverted_rounds = scs.reverted_rounds;
      report->cancel_singularities_after = scs.num_singularities;
    }
  }
  if (report) {
    report->field_agreement_final = measureFieldTargets(*work).agreement;
  }

  // Tier 3: build / bound the sizing field before the seamless param reads it.
  // 3a auto-density generates .remesh.v.density from the smoothed curvature; 3b
  // bounds its gradient. Both default off (no field / no limiting). auto_density
  // implies density consumption (ORed into qp.use_density below).
  const bool consume_density =
      params.use_density || params.auto_density || params.fit_density;
  // Quads to produce; 0 keeps the requested edge length.
  double plan_quads = count_mode ? double(params.target_quad_count) : 0.0;
  if (params.fit_density) {
    const bool painted =
        params.use_density &&
        work->v.attrs.has(mesh::AttrType::FLOAT, util::string(".remesh.v.density")) &&
        !(params.pre_remesh && params.pre_remesh_density);
    if (!count_mode) {
      // A fixed edge length is the mean quad edge, before any painted density.
      float root = countDerivedLength(*work, 1.0, painted) / L_quad;
      plan_quads = double(root) * double(root);
    }
    DensityFitParams fp;
    fp.edge_length = countDerivedLength(*work, plan_quads, false);
    fp.detail_weight = params.fit_density_detail;
    fp.density_min = params.density_min;
    fp.density_max = params.density_max;
    if (!painted) {
      DensityParams dpa;
      dpa.target_edge_length = fp.edge_length;
      dpa.density_min = params.density_min;
      dpa.density_max = params.density_max;
      dpa.curvature_smooth_iters = params.curvature_smooth_iters;
      dpa.curvature_smooth_lambda = params.curvature_smooth_lambda;
      generateAutoDensity(*work, dpa);
    }
    DensityFitStats fs;
    fitDensityToField(*work, fp, &fs);
    if (report) {
      report->density_fit_solved = fs.solved;
      report->density_fit_clamped = fs.clamped_area;
      report->density_fit_turn_error = fs.turn_error;
    }
    float L_new = countDerivedLength(*work, plan_quads, true);
    if (L_new > 0.0f) {
      L_quad = L_new;
    }
  } else if (params.auto_density) {
    DensityParams dpa;
    dpa.target_edge_length = L_quad;
    dpa.density_min = params.density_min;
    dpa.density_max = params.density_max;
    dpa.curvature_smooth_iters = params.curvature_smooth_iters;
    dpa.curvature_smooth_lambda = params.curvature_smooth_lambda;
    generateAutoDensity(*work, dpa);
    if (count_mode) {
      // L and the auto field are mutually dependent (s = k*L vs
      // L = sqrt(integral d dA / N)) — iterate the scalar fixed point.
      for (int it = 0; it < 3; it++) {
        float L_new = countDerivedLength(*work, params.target_quad_count, true);
        if (L_new <= 0.0f) {
          break;
        }
        bool settled = std::fabs(L_new - L_quad) <= 0.02f * L_quad;
        L_quad = L_new;
        if (settled) {
          break;
        }
        dpa.target_edge_length = L_quad;
        generateAutoDensity(*work, dpa);
      }
    }
  } else if (count_mode) {
    // Re-derive on the current geometry: the pre-remesh shifted the surface
    // area (and a painted density field) the initial estimate used.
    float L_new = countDerivedLength(*work, params.target_quad_count, consume_density);
    if (L_new > 0.0f) {
      L_quad = L_new;
    }
  }
  if (params.density_gradation > 0.0f) {
    limitDensityGradation(*work,
                          L_quad,
                          params.density_gradation,
                          params.density_gradation_iters,
                          params.density_min,
                          params.density_max);
    // The limiter only ever raises density — recompute L once so the count
    // target still holds under the gradation-widened field.
    if (plan_quads > 0.0 && consume_density) {
      float L_new = countDerivedLength(*work, plan_quads, true);
      if (L_new > 0.0f) {
        L_quad = L_new;
      }
    }
  }

  PROG(65, "quantize");
  QuantizeParams qp;
  qp.target_edge_length = L_quad;
  // auto_density implies use_density — the seamless param / quantizer are gated
  // on use_density, so a generated field would otherwise be silently ignored.
  qp.use_density = consume_density;
  qp.rounding = params.quantize_direct_rounding || params.fast_quantize
                    ? RoundingStrategy::DIRECT
                    : RoundingStrategy::GREEDY;
  qp.untangle_field_max_dev = double(params.untangle_field_max_dev);
  if (params.fast_quantize) {
    // Cheap refinement tier: looser greedy locking (fewer rounds, a few extra
    // poles), BLAS-3 factorization on large systems, minimal post-rounding
    // cleanup. untangle_fold_threshold stays default — it must match the
    // extraction fold gate or extraction receives an untangleable map.
    qp.confidence_radius = 0.5;
    qp.use_supernodal = work->f.count > 50000;
    qp.inj_iters = 5;
    qp.seam_relax_iters = 0;
    qp.local_untangle_iters = 0;
  }
  if (params.quant_inj_iters >= 0)
    qp.inj_iters = params.quant_inj_iters;
  if (params.quant_seam_relax_iters >= 0)
    qp.seam_relax_iters = params.quant_seam_relax_iters;
  if (params.quant_local_untangle_iters >= 0)
    qp.local_untangle_iters = params.quant_local_untangle_iters;
  qp.cone_lattice = params.quant_cone_lattice;
  qp.cone_lock_plus2 = params.quant_cone_lock_plus2;
  qp.eliminate = params.quant_eliminate || params.quant_lattice_round;
  qp.lattice_round = params.quant_lattice_round;
  qp.ring_stretch = params.quant_ring_stretch;
  qp.cut.mode = CutTreeMode(params.quant_cut_mode);
  qp.cut.seed = params.quant_cut_seed;
  qp.stop_after = QuantizeStop(params.quant_stop_after);
  QuantizeStats qs = computeQuantization(*work, qp);
  bool quantFallback = false;
  if (params.fast_quantize && !params.quantize_direct_rounding && !qs.feasible) {
    quantFallback = true;
    // DIRECT couldn't reach an integral map — pay for one greedy run rather
    // than extracting a spiraled lattice.
    qp.rounding = RoundingStrategy::GREEDY;
    qs = computeQuantization(*work, qp);
  }
  if (report) {
    report->quantize = qs.solved ? StageStatus::Ok : StageStatus::Failed;
    report->parametrization_folds = qs.parametrization_folds;
    report->min_jacobian = qs.min_jacobian;
    report->quantize_feasible = qs.feasible;
    report->quantize_fallback = quantFallback;
    report->quantize_stats = qs;
    report->derived_edge_length = L_quad;
  }

  if (qs.stopped_after != 0) {
    PROG(100, "failed");
    if (report) {
      report->failure_reason = "stopped_after_quantize";
      report->duration_ms = elapsedMs();
    }
    if (pre_full) {
      alloc::Delete<Mesh>(pre_full);
    }
    alloc::Delete<Mesh>(work);
    return nullptr;
  }

  // M6: extract the integer-lattice preimage, then snap onto the input surface.
  PROG(80, "extract");
  ExtractParams ep;
  ep.cap_odd_holes = params.cap_odd_holes;
  ExtractStats st;
  Mesh *out = extractQuadMesh(*work, ep, st);

  if (!out) {
    PROG(100, "failed");
    if (report) {
      report->extract = StageStatus::Failed;
      report->failure_reason = "extract_no_lattice";
      report->duration_ms = elapsedMs();
    }
    if (pre_full) {
      alloc::Delete<Mesh>(pre_full);
    }
    alloc::Delete<Mesh>(work);
    return nullptr; // clean failure: no integer-grid map / no lattice points
  }
  if (report) {
    report->extract = StageStatus::Ok;
    report->quad_count_actual = out->f.count;
    report->extract_stats = st;
  }

  if (params.reproject) {
    PROG(92, "reproject");
    ReprojectParams rp;
    rp.smooth_iterations = params.smooth_iterations;
    rp.smooth_lambda = params.smooth_strength;
    // One extra [smooth -> snap] pass when smoothing, else a single pure snap.
    rp.iterations = params.smooth_iterations > 0 ? 2 : 1;
    if (pre_remeshed) {
      // The work geometry diverged from the input (the pre-remesh moved every
      // vertex) — snap onto the ORIGINAL full-res surface so the output
      // recovers the detail the pass smoothed away. With anchors (9g) the
      // pre-pass copy doubles as the snap target and `work` seeds the walks.
      Mesh *full = pre_full ? pre_full : buildTriCopy(input);
      if (pre_full) {
        rp.anchor_work = work;
      }
      reprojectToSurface(*out, *full, rp);
      if (!pre_full) {
        alloc::Delete<Mesh>(full);
      }
    } else {
      reprojectToSurface(*out, *work, rp);
    }
    if (report)
      report->reproject = StageStatus::Ok;
  }

  PROG(100, "done");
  if (report) {
    report->success = true;
    report->duration_ms = elapsedMs();
    // Self-contained validation for Tier-8's in-process retry (skipped on the
    // no-report path). The pre-extraction fold count can't be derived from the
    // output, so copy it in from the quantize stats.
    report->validation = mesh::remeshValidate(*out);
    report->validation.parametrization_folds = qs.parametrization_folds;
    report->validation_filled = true;
  }
  if (pre_full) {
    alloc::Delete<Mesh>(pre_full);
  }
  alloc::Delete<Mesh>(work);
  return out;
#undef PROG
}

/* Tier 8a retry machinery. Each escalation rung fires at most once per run;
 * the rules read the previous attempt's report and bump exactly one knob. */
namespace {

void coarsenTarget(RemeshParams &cur)
{
  if (cur.target_edge_length > 0.0f) {
    cur.target_edge_length *= 1.25f;
  } else {
    cur.target_quad_count = std::max(500, int(0.7f * float(cur.target_quad_count)));
  }
}

void fillRetryAttempt(RemeshRunReport::RetryAttempt &a,
                      const RemeshParams &p,
                      const char *escalation,
                      const RemeshRunReport &rep)
{
  a.params = p;
  a.escalation = escalation;
  a.from_original = true;
  a.success = rep.success;
  a.quantize_feasible = rep.quantize_feasible;
  a.failure_reason = rep.failure_reason;
  a.parametrization_folds = rep.parametrization_folds;
  a.num_singularities =
      p.singularity_cancel ? rep.cancel_singularities_after : rep.num_singularities;
  a.inverted_faces = rep.validation_filled ? rep.validation.inverted_faces : 0;
  a.odd_residuals =
      rep.extract_stats.holes_open_odd +
      (rep.extract_stats.holes_capped_odd - rep.extract_stats.odd_rims_paired);
  a.max_adjacent_edge_ratio =
      rep.validation_filled ? rep.validation.max_adjacent_edge_ratio : 0.0f;
  a.duration_ms = rep.duration_ms;
}

} // namespace

namespace detail {

bool retryBetter(const RemeshRunReport::RetryAttempt &a,
                 const RemeshRunReport::RetryAttempt &b)
{
  if (a.success != b.success) {
    return a.success;
  }
  if (a.quantize_feasible != b.quantize_feasible) {
    return a.quantize_feasible;
  }
  if (a.parametrization_folds != b.parametrization_folds) {
    return a.parametrization_folds < b.parametrization_folds;
  }
  if (a.inverted_faces != b.inverted_faces) {
    return a.inverted_faces < b.inverted_faces;
  }
  return a.num_singularities < b.num_singularities;
}

} // namespace detail

namespace detail {

const char *escalateParams(RemeshParams &cur,
                           RetryLadder &used,
                           const RemeshRunReport::RetryAttempt &last,
                           const RemeshRunReport &rep)
{
  // Fold tolerance scales with the solve mesh; the floor keeps tiny meshes sane.
  const int fold_limit = std::max(10, rep.solve_faces > 0 ? rep.solve_faces / 100 : 10);
  const bool noisy_folds = last.parametrization_folds > fold_limit;
  // Pole budget: ~5% of the realized (or requested) quad count.
  const int pole_denom =
      rep.quad_count_actual > 0 ? rep.quad_count_actual : cur.target_quad_count;

  // An infeasible quantization leaves sides off their integers, which no
  // field-side rung addresses; a coarser target re-rounds with more slack.
  if (last.success && !last.quantize_feasible && !used.coarser_target) {
    used.coarser_target = true;
    coarsenTarget(cur);
    return "coarser_target";
  }
  if (noisy_folds && !used.field_smoothness) {
    used.field_smoothness = true;
    cur.field_smoothness *= 2.0f;
    return "field_smoothness";
  }
  if (last.num_singularities > std::max(4, pole_denom / 20) && !used.curvature_smooth) {
    used.curvature_smooth = true;
    cur.curvature_smooth_iters = std::max(2, cur.curvature_smooth_iters * 2);
    cur.singularity_cancel = true;
    return "curvature_smooth";
  }
  if (last.success && last.max_adjacent_edge_ratio > 4.0f && !used.density_gradation) {
    // Steeper limiting = LOWER growth-rate cap; the field must also be consumed
    // (auto_density) or the tightened gradation would never reach the quantizer.
    used.density_gradation = true;
    cur.density_gradation =
        cur.density_gradation > 0.0f ? 0.6f * cur.density_gradation : 0.3f;
    cur.auto_density = cur.auto_density || !cur.fit_density;
    return "density_gradation";
  }
  if (noisy_folds && !used.pre_remesh) {
    // Folds persist after the smoothness rung — clean the input triangulation.
    used.pre_remesh = true;
    cur.pre_remesh = true;
    return "pre_remesh";
  }
  if (last.success && last.odd_residuals > 2 && !used.coarser_target) {
    used.coarser_target = true;
    coarsenTarget(cur);
    return "coarser_target";
  }
  if (!last.success) {
    // Outright failure with no metric rule left: walk the fallback ladder.
    if (!used.field_smoothness) {
      used.field_smoothness = true;
      cur.field_smoothness *= 2.0f;
      return "field_smoothness";
    }
    if (!used.pre_remesh) {
      used.pre_remesh = true;
      cur.pre_remesh = true;
      return "pre_remesh";
    }
    if (!used.coarser_target) {
      used.coarser_target = true;
      coarsenTarget(cur);
      return "coarser_target";
    }
  }
  return nullptr;
}

} // namespace detail

mesh::Mesh *QuadRemesh(mesh::Mesh &input,
                       const RemeshParams &params,
                       RemeshProgressFn progress,
                       void *user,
                       RemeshRunReport *report)
{
  if (!params.auto_retry) {
    return quadRemeshAttempt(input, params, progress, user, report);
  }

  const int cap = std::clamp(params.max_attempts, 1, RemeshRunReport::MAX_RETRY_ATTEMPTS);
  RemeshParams cur = params;
  cur.auto_retry = false;
  detail::RetryLadder used;
  const char *escalation = "initial";

  RemeshRunReport::RetryAttempt trail[RemeshRunReport::MAX_RETRY_ATTEMPTS];
  int n = 0, best_idx = -1;
  Mesh *best = nullptr;
  RemeshRunReport best_rep;

  while (n < cap) {
    RemeshRunReport rep;
    Mesh *out = quadRemeshAttempt(input, cur, progress, user, &rep);
    const int idx = n++;
    fillRetryAttempt(trail[idx], cur, escalation, rep);
    if (best_idx < 0 || detail::retryBetter(trail[idx], trail[best_idx])) {
      if (best) {
        alloc::Delete<Mesh>(best);
      }
      best = out;
      best_rep = rep;
      best_idx = idx;
    } else if (out) {
      alloc::Delete<Mesh>(out);
    }
    if (n >= cap) {
      break;
    }
    escalation = detail::escalateParams(cur, used, trail[idx], rep);
    if (!escalation) {
      break;
    }
  }

  if (report) {
    *report = best_rep;
    for (int i = 0; i < n; i++) {
      report->attempts[i] = trail[i];
    }
    report->attempts_run = n;
    report->winner = best_idx;
  }
  return best;
}

} // namespace sculptcore::remesh
