/** QuadRemesh input copying and per-component remeshing: buildTriCopy,
 * splitComponents, and the remeshPerComponent driver that runs QuadRemesh on
 * each face-connected piece and merges the outputs and reports. */

#include "remesh/remesh.h"
#include "remesh/remesh_internal.h"
#include "remesh/remesh_params.h"
#include "remesh/remesh_report.h"

#include "mesh/attribute_builtin.h"
#include "mesh/mesh.h"
#include "mesh/utils/triangulate.h"

#include "litestl/util/alloc.h"
#include "litestl/util/map.h"
#include "litestl/util/vector.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace sculptcore::remesh {

using namespace litestl;
using mesh::Mesh;

namespace detail {

/* Deep-copy @p src's positions + face topology into a fresh triangle mesh, and
 * (Tier 1b) carry the input constraint layers across by vertex map. The pipeline
 * mutates its working mesh (thaw, TEMP field/param attrs, triangulation,
 * recomputed normals), but QuadRemesh's contract is that the caller's input is
 * left intact for undo — so the stages run on this copy, never on `input`.
 *
 * Copied constraint layers (INPUT layers only, never the computed
 * .remesh.v.pole_index): .remesh.v.density (float) + .remesh.v.pole_pinned (bool)
 * by vmap, and .remesh.f.stroke_dir (float3) onto the 1:1 work faces, preserved
 * through the fan via triangulateFaceFanCb. Absent layers add nothing — a
 * geometry-only input takes the plain triangulateMesh path (byte-identical to
 * pre-Tier-1). TODO(M6h): barycentrically transfer the input's per-vertex attrs
 * onto the OUTPUT at extraction's source face/bary (a separate cross-mesh pass). */
Mesh *buildTriCopy(Mesh &src)
{
  src.thawTopo();

  Mesh *work = alloc::New<Mesh>("Mesh QuadRemesh work");

  // Tier 1b: input constraint layers (copy input layers only).
  bool have_density =
      src.v.attrs.has(mesh::AttrType::FLOAT, util::string(".remesh.v.density"));
  bool have_pinned =
      src.v.attrs.has(mesh::AttrType::BOOL, util::string(".remesh.v.pole_pinned"));
  bool have_stroke =
      src.f.attrs.has(mesh::AttrType::FLOAT3, util::string(".remesh.f.stroke_dir"));

  mesh::BuiltinAttr<float, ".remesh.v.density"> srcDensity, dstDensity;
  mesh::BuiltinAttr<bool, ".remesh.v.pole_pinned"> srcPinned, dstPinned;
  mesh::BuiltinAttr<math::float3, ".remesh.f.stroke_dir"> srcStroke, dstStroke;
  if (have_density) {
    srcDensity.ensure(src.v.attrs);
    dstDensity.ensure(work->v.attrs);
  }
  if (have_pinned) {
    srcPinned.ensure(src.v.attrs);
    dstPinned.ensure(work->v.attrs);
  }
  if (have_stroke) {
    srcStroke.ensure(src.f.attrs);
    dstStroke.ensure(work->f.attrs);
  }

  util::Vector<int> vmap;
  vmap.resize(int(src.v.capacity()));
  for (int v : src.v) {
    int nv = work->make_vertex(src.v.co[v]);
    vmap[v] = nv;
    if (have_density)
      dstDensity[nv] = srcDensity[v];
    if (have_pinned)
      dstPinned.set(nv, srcPinned[v]);
  }

  util::Vector<int> vs;
  for (int f : src.f) {
    // Outer boundary only; our inputs carry no holes (list_count > 1).
    int li = src.f.l[f];
    int c0 = src.l.c[li];
    vs.clear();
    int cc = c0;
    do {
      vs.append(vmap[src.c.v[cc]]);
      cc = src.c.next[cc];
    } while (cc != c0);
    if (vs.size() >= 3) {
      int nf = work->make_face(vs);
      if (have_stroke)
        dstStroke[nf] = srcStroke[f];
    }
  }

  if (have_stroke) {
    // Fan each face with the attr-preserving path so stroke_dir survives onto
    // every fan triangle. Same fan topology as triangulateMesh ⇒ geometry is
    // unchanged; only the carried face attr differs.
    util::Vector<int> faces;
    for (int f : work->f) {
      faces.append(f);
    }
    for (int f : faces) {
      mesh::triangulateFaceFanCb(*work, f);
    }
  } else {
    mesh::triangulateMesh(*work);
  }
  work->recalc_normals();
  return work;
}

/* Tier 6.4: split @p work into face-connected sub-meshes (union-find over the
 * edge graph), carrying the input constraint layers like buildTriCopy. Verts in
 * face-less components are dropped — they cannot produce quads. */
void splitComponents(Mesh &work, util::Vector<Mesh *> &pieces)
{
  int vcap = int(work.v.capacity());
  util::Vector<int> uf;
  uf.resize(vcap);
  for (int v : work.v) {
    uf[v] = v;
  }
  auto find = [&uf](int v) {
    while (uf[v] != v) {
      uf[v] = uf[uf[v]]; // path halving
      v = uf[v];
    }
    return v;
  };
  for (int e : work.e) {
    int a = find(work.e.vs[e][0]), b = find(work.e.vs[e][1]);
    if (a != b) {
      uf[a] = b;
    }
  }

  util::Map<int, int> rootPiece; // component root -> piece index
  for (int f : work.f) {
    int r = find(work.c.v[work.l.c[work.f.l[f]]]);
    if (!rootPiece.contains(r)) {
      rootPiece.insert(r, int(pieces.size()));
      pieces.append(alloc::New<Mesh>("Mesh QuadRemesh component"));
    }
  }
  if (pieces.size() < 2) {
    return;
  }

  bool have_density =
      work.v.attrs.has(mesh::AttrType::FLOAT, util::string(".remesh.v.density"));
  bool have_pinned =
      work.v.attrs.has(mesh::AttrType::BOOL, util::string(".remesh.v.pole_pinned"));
  bool have_stroke =
      work.f.attrs.has(mesh::AttrType::FLOAT3, util::string(".remesh.f.stroke_dir"));
  mesh::BuiltinAttr<float, ".remesh.v.density"> srcDensity;
  mesh::BuiltinAttr<bool, ".remesh.v.pole_pinned"> srcPinned;
  mesh::BuiltinAttr<math::float3, ".remesh.f.stroke_dir"> srcStroke;
  if (have_density) {
    srcDensity.ensure(work.v.attrs);
  }
  if (have_pinned) {
    srcPinned.ensure(work.v.attrs);
  }
  if (have_stroke) {
    srcStroke.ensure(work.f.attrs);
  }

  util::Vector<int> vmap;
  vmap.resize(vcap);
  util::Vector<int> vs;
  for (int pi = 0; pi < int(pieces.size()); pi++) {
    Mesh *dst = pieces[pi];
    mesh::BuiltinAttr<float, ".remesh.v.density"> dstDensity;
    mesh::BuiltinAttr<bool, ".remesh.v.pole_pinned"> dstPinned;
    mesh::BuiltinAttr<math::float3, ".remesh.f.stroke_dir"> dstStroke;
    if (have_density) {
      dstDensity.ensure(dst->v.attrs);
    }
    if (have_pinned) {
      dstPinned.ensure(dst->v.attrs);
    }
    if (have_stroke) {
      dstStroke.ensure(dst->f.attrs);
    }
    for (int v : work.v) {
      int r = find(v);
      if (!rootPiece.contains(r) || rootPiece.lookup(r) != pi) {
        continue;
      }
      int nv = dst->make_vertex(work.v.co[v]);
      vmap[v] = nv;
      if (have_density) {
        dstDensity[nv] = srcDensity[v];
      }
      if (have_pinned) {
        dstPinned.set(nv, srcPinned[v]);
      }
    }
    for (int f : work.f) {
      int c0 = work.l.c[work.f.l[f]];
      if (rootPiece.lookup(find(work.c.v[c0])) != pi) {
        continue;
      }
      vs.clear();
      int cc = c0;
      do {
        vs.append(vmap[work.c.v[cc]]);
        cc = work.c.next[cc];
      } while (cc != c0);
      int nf = dst->make_face(vs);
      if (have_stroke) {
        dstStroke[nf] = srcStroke[f];
      }
    }
    dst->recalc_normals();
  }
}

} // namespace detail

namespace {

/* Append @p src's verts + faces into @p dst (geometry only — the per-component
 * outputs carry no consumed attrs; the caller recalcs normals once). */
void appendMesh(Mesh &dst, Mesh &src)
{
  util::Vector<int> vmap;
  vmap.resize(int(src.v.capacity()));
  for (int v : src.v) {
    vmap[v] = dst.make_vertex(src.v.co[v]);
  }
  util::Vector<int> vs;
  for (int f : src.f) {
    int c0 = src.l.c[src.f.l[f]];
    vs.clear();
    int cc = c0;
    do {
      vs.append(vmap[src.c.v[cc]]);
      cc = src.c.next[cc];
    } while (cc != c0);
    dst.make_face(vs);
  }
}

/* Tier 6.4: fold one successful sub-run's report into the per-component
 * aggregate — statuses max-merge (Failed > Ok > Skipped), counters/timings
 * sum, feasibility flags AND, extrema min/max-merge. */
void mergeComponentReport(RemeshRunReport &dst, const RemeshRunReport &src, bool first)
{
  auto status = [](StageStatus &d, StageStatus s) {
    if (int(s) > int(d)) {
      d = s;
    }
  };
  status(dst.pre_remesh, src.pre_remesh);
  status(dst.cross_field, src.cross_field);
  status(dst.singularity, src.singularity);
  status(dst.quantize, src.quantize);
  status(dst.extract, src.extract);
  status(dst.reproject, src.reproject);

  dst.num_singularities += src.num_singularities;
  dst.index_sum += src.index_sum; // Poincare-Hopf: 4-chi sums over components
  dst.field_solved_eigen = dst.field_solved_eigen || src.field_solved_eigen;
  dst.field_close_pairs += src.field_close_pairs;
  dst.field_clutter_verts += src.field_clutter_verts;
  dst.cancel_attempted_pairs += src.cancel_attempted_pairs;
  dst.cancel_cancelled_pairs += src.cancel_cancelled_pairs;
  dst.cancel_reverted_rounds += src.cancel_reverted_rounds;
  dst.cancel_singularities_after += src.cancel_singularities_after;
  const double fieldW = dst.field_target_weight + src.field_target_weight;
  if (fieldW > 0.0) {
    auto mix = [&](double &d, double s) {
      d = (d * dst.field_target_weight + s * src.field_target_weight) / fieldW;
    };
    mix(dst.field_agreement_solve, src.field_agreement_solve);
    mix(dst.field_agreement_final, src.field_agreement_final);
  }
  dst.field_target_weight = fieldW;
  dst.density_fit_solved = (first || dst.density_fit_solved) && src.density_fit_solved;
  dst.density_fit_clamped = std::max(dst.density_fit_clamped, src.density_fit_clamped);
  dst.density_fit_turn_error =
      std::max(dst.density_fit_turn_error, src.density_fit_turn_error);
  dst.parametrization_folds += src.parametrization_folds;
  dst.solve_faces += src.solve_faces;
  dst.min_jacobian =
      first ? src.min_jacobian : std::fmin(dst.min_jacobian, src.min_jacobian);
  dst.quantize_feasible =
      first ? src.quantize_feasible : (dst.quantize_feasible && src.quantize_feasible);
  dst.quantize_fallback = dst.quantize_fallback || src.quantize_fallback;

  QuantizeStats &dq = dst.quantize_stats;
  const QuantizeStats &sq = src.quantize_stats;
  if (first) {
    dq = sq;
  } else {
    // Face-count weights stand in for area, which QuantizeStats does not keep.
    const double wd = double(dq.num_faces), ws = double(sq.num_faces);
    if (wd + ws > 0.0) {
      dq.field_dev_mean_deg = (dq.field_dev_mean_deg * wd + sq.field_dev_mean_deg * ws) / (wd + ws);
      dq.field_dev_frac = (dq.field_dev_frac * wd + sq.field_dev_frac * ws) / (wd + ws);
    }
    dq.field_dev_max_deg = std::fmax(dq.field_dev_max_deg, sq.field_dev_max_deg);
    dq.num_faces += sq.num_faces;
    dq.num_corners += sq.num_corners;
    dq.num_classes += sq.num_classes;
    dq.num_cut_edges += sq.num_cut_edges;
    dq.max_integer_residual = std::fmax(dq.max_integer_residual, sq.max_integer_residual);
    dq.max_loop_closure = std::fmax(dq.max_loop_closure, sq.max_loop_closure);
    dq.min_jacobian = std::fmin(dq.min_jacobian, sq.min_jacobian);
    dq.parametrization_folds += sq.parametrization_folds;
    dq.iters += sq.iters;
    dq.solved = dq.solved && sq.solved;
    dq.feasible = dq.feasible && sq.feasible;
    dq.num_singularities += sq.num_singularities;
    dq.spurious_pairs += sq.spurious_pairs;
    dq.seamless_folds += sq.seamless_folds;
    dq.seamless_folds_near_pairs += sq.seamless_folds_near_pairs;
    dq.full_refactors += sq.full_refactors;
    dq.updowns += sq.updowns;
    dq.simp_refreshes += sq.simp_refreshes;
    dq.back_solves += sq.back_solves;
    dq.tier1b_probes += sq.tier1b_probes;
    dq.tier1b_accepts += sq.tier1b_accepts;
    dq.stiffen_fold_drop += sq.stiffen_fold_drop;
    dq.tier3_movable += sq.tier3_movable;
    dq.tier3_accepted += sq.tier3_accepted;
    dq.tier3_fold_drop += sq.tier3_fold_drop;
    dq.cones_lockset += sq.cones_lockset;
    dq.cones_open += sq.cones_open;
    dq.cones_outside += sq.cones_outside;
    dq.cones_locked += sq.cones_locked;
    dq.cone_lock_batches += sq.cone_lock_batches;
    dq.cone_lock_unforced += sq.cone_lock_unforced;
    dq.cone_shift_sum += sq.cone_shift_sum;
    dq.cone_shift_max = std::fmax(dq.cone_shift_max, sq.cone_shift_max);
    dq.max_cone_residual = std::fmax(dq.max_cone_residual, sq.max_cone_residual);
    dq.cone_lock_coincident += sq.cone_lock_coincident;
    dq.lock_cones_ms += sq.lock_cones_ms;
    dq.elim_rows += sq.elim_rows;
    dq.elim_rowless_open += sq.elim_rowless_open;
    dq.elim_rowless_misoriented += sq.elim_rowless_misoriented;
    dq.elim_rowless_multifan += sq.elim_rowless_multifan;
    dq.elim_rowless_unlocked += sq.elim_rowless_unlocked;
    dq.elim_pinned += sq.elim_pinned;
    dq.elim_branches += sq.elim_branches;
    dq.elim_branches_zero += sq.elim_branches_zero;
    dq.elim_junctions += sq.elim_junctions;
    dq.elim_free_cones += sq.elim_free_cones;
    dq.elim_free_branches += sq.elim_free_branches;
    dq.elim_root_relations += sq.elim_root_relations;
    dq.elim_root_dependent += sq.elim_root_dependent;
    dq.elim_root_div_max = std::max(dq.elim_root_div_max, sq.elim_root_div_max);
    dq.elim_row_check = std::fmax(dq.elim_row_check, sq.elim_row_check);
    dq.closure_rows_violated += sq.closure_rows_violated;
    dq.cone_row_violations += sq.cone_row_violations;
    dq.elim_closure_exact = dq.elim_closure_exact && sq.elim_closure_exact;
    dq.elim_aborted = dq.elim_aborted || sq.elim_aborted;
    dq.elim_ms += sq.elim_ms;
    dq.lattice_unknowns += sq.lattice_unknowns;
    dq.lattice_energy += sq.lattice_energy;
    dq.rings_found += sq.rings_found;
    dq.rings_held += sq.rings_held;
    dq.rings_refused += sq.rings_refused;
    dq.lattice_collapsed += sq.lattice_collapsed;
    dq.elim_selftest_failures += sq.elim_selftest_failures;
    dq.elim_derived_gap_max = std::fmax(dq.elim_derived_gap_max, sq.elim_derived_gap_max);
    dq.elim_derived_gap_sum += sq.elim_derived_gap_sum;
    dq.elim_derived_sides += sq.elim_derived_sides;
    dq.elim_pivot_gap_max = std::fmax(dq.elim_pivot_gap_max, sq.elim_pivot_gap_max);
    dq.elim_solve_check = std::fmax(dq.elim_solve_check, sq.elim_solve_check);
    dq.gs_rounds += sq.gs_rounds;
    dq.gs_converged += sq.gs_converged;
    dq.gs_visits += sq.gs_visits;
    dq.gs_touched_total += sq.gs_touched_total;
    dq.gs_touched_max = std::max(dq.gs_touched_max, sq.gs_touched_max);
    dq.resort_full += sq.resort_full;
    dq.resort_incr += sq.resort_incr;
    dq.resort_keys += sq.resort_keys;
    dq.total_ms += sq.total_ms;
    dq.setup_ms += sq.setup_ms;
    dq.initial_factor_ms += sq.initial_factor_ms;
    dq.arap_ms += sq.arap_ms;
    dq.rounding_ms += sq.rounding_ms;
    dq.round_assemble_ms += sq.round_assemble_ms;
    dq.round_refactor_ms += sq.round_refactor_ms;
    dq.round_updown_ms += sq.round_updown_ms;
    dq.round_backsolve_ms += sq.round_backsolve_ms;
    dq.convert_ms += sq.convert_ms;
    dq.gs_ms += sq.gs_ms;
    dq.tier1b_ms += sq.tier1b_ms;
    dq.stiffen_ms += sq.stiffen_ms;
    dq.tier3_ms += sq.tier3_ms;
  }

  ExtractStats &de = dst.extract_stats;
  const ExtractStats &se = src.extract_stats;
  if (first) {
    de = se;
  } else {
    de.num_grid_verts += se.num_grid_verts;
    de.num_quads += se.num_quads;
    de.num_arcs += se.num_arcs;
    de.open_arcs += se.open_arcs;
    de.nonquad_cells += se.nonquad_cells;
    de.holes_capped += se.holes_capped;
    de.holes_capped_odd += se.holes_capped_odd;
    de.odd_rims_paired += se.odd_rims_paired;
    de.holes_pinched_split += se.holes_pinched_split;
    de.holes_open += se.holes_open;
    de.holes_open_border += se.holes_open_border;
    de.holes_open_odd += se.holes_open_odd;
    de.holes_open_size += se.holes_open_size;
    de.holes_open_untraced += se.holes_open_untraced;
    de.cap_max_fan = std::max(de.cap_max_fan, se.cap_max_fan);
    de.cones_z2 += se.cones_z2;
    de.cones_half += se.cones_half;
    de.cones_mixed += se.cones_mixed;
    de.cones_hi_z2 += se.cones_hi_z2;
    de.cones_hi_half += se.cones_hi_half;
    de.cones_hi_mixed += se.cones_hi_mixed;
    de.cones_lock_z2 += se.cones_lock_z2;
    de.cones_lock_off += se.cones_lock_off;
    de.skip_fold += se.skip_fold;
    de.skip_degenerate += se.skip_degenerate;
    de.skip_span += se.skip_span;
    de.rims_cone_benign += se.rims_cone_benign;
    de.rims_cone_half += se.rims_cone_half;
    de.rims_cone_half_fold += se.rims_cone_half_fold;
    de.rims_fold += se.rims_fold;
    de.rims_fold_cones += se.rims_fold_cones;
    de.rims_reverted += se.rims_reverted;
    de.rims_span += se.rims_span;
    de.rims_unattributed += se.rims_unattributed;
    de.ok = de.ok && se.ok;
  }

  // PreRemeshEffect: census counts sum; the per-run scalars (means, resolved
  // targets/iters) keep the first piece's values.
  auto &dp = dst.pre_remesh_effect;
  const auto &sp = src.pre_remesh_effect;
  if (first) {
    dp = sp;
  } else if (sp.ran) {
    dp.ran = true;
    dp.verts_in += sp.verts_in;
    dp.faces_in += sp.faces_in;
    dp.verts_out += sp.verts_out;
    dp.faces_out += sp.faces_out;
    dp.fold90_in += sp.fold90_in;
    dp.fold180_in += sp.fold180_in;
    dp.degen_in += sp.degen_in;
    dp.fold90_out += sp.fold90_out;
    dp.fold180_out += sp.fold180_out;
    dp.degen_out += sp.degen_out;
    dp.iters_run = std::max(dp.iters_run, sp.iters_run);
    dp.converged = dp.converged && sp.converged;
    dp.coarsen_bootstrap = dp.coarsen_bootstrap || sp.coarsen_bootstrap;
    dp.duration_ms += sp.duration_ms;
  }
}

/* Maps a sub-run's local 0..100 progress into the global [8,99] band for
 * component idx of total. */
struct CompProgress {
  RemeshProgressFn fn = nullptr;
  void *user = nullptr;
  int idx = 0, total = 1;
};

void compProgressThunk(void *user, int pct, const char *stage)
{
  auto *cp = static_cast<CompProgress *>(user);
  int g = 8 + (cp->idx * 100 + pct) * 91 / (cp->total * 100);
  cp->fn(cp->user, g, stage);
}

} // namespace

namespace detail {

/* Tier 6.4 driver: run QuadRemesh on each piece with the shared global scale
 * and merge the outputs. Failed pieces are dropped + counted; returns nullptr
 * only when every piece fails (failure_reason = the first piece's tag). */
Mesh *remeshPerComponent(util::Vector<Mesh *> &pieces,
                         const RemeshParams &params,
                         float L_quad,
                         RemeshProgressFn progress,
                         void *user,
                         RemeshRunReport *report)
{
  RemeshParams sub = params;
  sub.per_component = false;
  sub.triage = false;                  // ran globally on the work mesh
  sub.input_hole_fill_max_frac = 0.0f; // ran globally on the work mesh
  sub.target_edge_length = L_quad;     // one shared global scale, no count mode
  sub.auto_retry = false;              // Tier 8 retries the whole run, not pieces

  Mesh *merged = alloc::New<Mesh>("Mesh QuadRemesh merged");
  int total = int(pieces.size()), done = 0, failed = 0;
  std::string firstFailure;
  bool first = true;
  for (int i = 0; i < total; i++) {
    CompProgress cp{progress, user, i, total};
    RemeshRunReport sr;
    Mesh *piece_out = QuadRemesh(*pieces[i],
                                 sub,
                                 progress ? compProgressThunk : nullptr,
                                 progress ? &cp : nullptr,
                                 report ? &sr : nullptr);
    if (!piece_out) {
      failed++;
      if (firstFailure.empty()) {
        firstFailure = sr.failure_reason;
      }
      continue;
    }
    appendMesh(*merged, *piece_out);
    alloc::Delete<Mesh>(piece_out);
    done++;
    if (report) {
      mergeComponentReport(*report, sr, first);
      first = false;
    }
  }
  if (report) {
    report->components_total = total;
    report->components_remeshed = done;
    report->components_failed = failed;
  }
  if (done == 0) {
    alloc::Delete<Mesh>(merged);
    if (report) {
      report->failure_reason =
          firstFailure.empty() ? "per_component_all_failed" : firstFailure;
    }
    return nullptr;
  }
  merged->recalc_normals();
  return merged;
}

} // namespace detail

} // namespace sculptcore::remesh
