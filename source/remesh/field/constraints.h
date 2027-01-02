#pragma once

/* Per-face direction constraints for the cross-field solve (M2).
 *
 * Gathers, for each face, a 4-RoSy target direction expressed as a unit complex
 * c = exp(i·4·φ) in the face's own tangent frame (so the four cross arms are
 * φ, φ+π/2, φ+π, φ+3π/2). Hard constraints (user stroke / sharp / boundary
 * edges) pin the face; soft constraints (principal curvature, weighted by
 * anisotropy) pull on it. See documentation/plans/quad-remeshing/index.md. */

#include "litestl/util/vector.h"

namespace sculptcore::mesh {
struct Mesh;
}

namespace sculptcore::remesh {

struct CrossFieldParams;

/** Weight of a hard constraint in the field solves, on the same scale as the
 * smoothness weight of one edge. */
inline constexpr double kHardPinWeight = 1.0e3;

/* One face's constraint. (cx, cy) is exp(i·4·φ) in the face frame, and is shorter
 * than 1 where the targets it averages disagree; (0,0) means unconstrained. is_hard faces
 * are pinned (solver fixes c_f to the target); soft faces add a quadratic data term
 * scaled by weight. */
struct FaceConstraint {
  float cx = 0.0f, cy = 0.0f;
  float weight = 0.0f;
  bool is_hard = false;
};

/* Fill `out` (indexed by face id, sized to m.f.capacity()) with per-face
 * constraints. Reads .remesh.f.stroke_dir (optional) and computes curvature +
 * feature tags (M1) as needed. Faces are visited via the shared faceFrame().
 * Also writes every face's (cx, cy, weight) to the temp layer
 * `.remesh.f.field_target`, with zeros where a face has no target, and
 * (pull, hard) to `.remesh.f.field_pull`. The pull is the face's weight times the
 * length of its target, divided by field_smoothness. hard is 1 or 0. */
void gatherConstraints(mesh::Mesh &m,
                       const CrossFieldParams &params,
                       litestl::util::Vector<FaceConstraint> &out);

/** How well `.remesh.f.theta` follows the targets in `.remesh.f.field_target`. */
struct FieldTargetStats {
  double agreement = 0.0; // weighted mean of cos 4(theta - target), in [-1, 1]
  double weight = 0.0;    // sum of face area times target weight
};

/** Measures the current field against the targets of the last gatherConstraints
 * call on @p m. Returns zeros when either layer is missing. */
FieldTargetStats measureFieldTargets(mesh::Mesh &m);

} // namespace sculptcore::remesh
