#pragma once

/** Internal helpers shared by the QuadRemesh pipeline translation units
 * (remesh.cc, remesh_components.cc and remesh_sizing.cc). Not part of the
 * public remesh API; include remesh/remesh.h for that. */

#include "remesh/remesh.h"
#include "remesh/remesh_report.h"

#include "litestl/util/vector.h"

#include <cstdint>

namespace sculptcore::remesh::detail {

/** Deep-copies a mesh into a fresh triangle mesh that carries the input
 * constraint layers. Defined in remesh_components.cc. */
mesh::Mesh *buildTriCopy(mesh::Mesh &src);

/** Splits a mesh into face-connected sub-meshes, appended to @p pieces.
 * Defined in remesh_components.cc. */
void splitComponents(mesh::Mesh &work, litestl::util::Vector<mesh::Mesh *> &pieces);

/** Runs QuadRemesh on each piece at the shared scale @p L_quad and merges the
 * outputs. Defined in remesh_components.cc. */
mesh::Mesh *remeshPerComponent(litestl::util::Vector<mesh::Mesh *> &pieces,
                               const RemeshParams &params,
                               float L_quad,
                               RemeshProgressFn progress,
                               void *user,
                               RemeshRunReport *report);

/* Edge-length statistics feeding the Tier-9 auto heuristics + run report:
 * mean, median, and coefficient of variation (std/mean — irregularity). */
struct EdgeStats {
  float mean = 0.0f;
  float median = 0.0f;
  float cv = 0.0f;
};

/** Measures the edge-length statistics of @p m. Defined in remesh_sizing.cc. */
EdgeStats measureEdges(mesh::Mesh &m);

/** Coarsens @p m toward edge length @p L for the global solve. Defined in
 * remesh_sizing.cc. */
void decimateForSolve(mesh::Mesh &m, float L, uint32_t seed);

/** Returns the edge length that yields about @p target_quads faces over @p m.
 * Defined in remesh_sizing.cc. */
float countDerivedLength(mesh::Mesh &m, double target_quads, bool use_density);

/** Returns true when retry attempt @p a should replace @p b as the winner.
 * Compares lexicographically: success, then a feasible quantization, then fewer
 * pre-extraction folds, fewer inverted output faces and fewer singularities.
 * Strict, so the first of two equal attempts wins. Defined in remesh.cc. */
bool retryBetter(const RemeshRunReport::RetryAttempt &a,
                 const RemeshRunReport::RetryAttempt &b);

/** Records which retry rungs have fired; each fires at most once per run. */
struct RetryLadder {
  bool field_smoothness = false;
  bool curvature_smooth = false;
  bool density_gradation = false;
  bool pre_remesh = false;
  bool coarser_target = false;
};

/** Picks the next retry rung from the last attempt's outcome. Mutates @p cur and
 * returns the rung tag, or nullptr to stop because the result is acceptable or
 * the ladder is spent. An infeasible quantization goes to coarser_target before
 * any other rule. Defined in remesh.cc. */
const char *escalateParams(RemeshParams &cur,
                           RetryLadder &used,
                           const RemeshRunReport::RetryAttempt &last,
                           const RemeshRunReport &rep);

} // namespace sculptcore::remesh::detail
