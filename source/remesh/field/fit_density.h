#pragma once

namespace sculptcore::mesh {
struct Mesh;
}

namespace sculptcore::remesh {

struct DensityFitParams {
  /* Mean quad edge length. Makes the detail weight independent of scale. */
  float edge_length = 0.1f;
  /* Strength of the pull toward the sizes already in .remesh.v.density. */
  float detail_weight = 2e-3f;
  /* Clamp on the written density, whose area-weighted mean is 1 before clamping. */
  float density_min = 0.25f;
  float density_max = 4.0f;
};

struct DensityFitStats {
  bool solved = false;
  /* Part of the surface area whose size hit a clamp. */
  float clamped_area = 0.0f;
  /* RMS turning that the unclamped sizes do not follow, in radians per quad edge. */
  float turn_error = 0.0f;
};

/** Replaces .remesh.v.density with the quad sizes that the cross field needs.
 *
 * Quads can follow a field that turns only if their size changes: the gradient of the log
 * size is the field's turning rate, rotated by a quarter turn. This solves for one size per
 * vertex by least squares, with a weak pull toward the sizes in the layer, which count as
 * uniform when it is missing. Reads .remesh.f.theta and needs a triangle mesh.
 *
 * Leaves the layer as it is and returns false if there is no field or the solve fails.
 * See documentation/plans/quad-remesh-field-fitted-size.md. */
bool fitDensityToField(mesh::Mesh &m,
                       const DensityFitParams &params,
                       DensityFitStats *stats = nullptr);

} // namespace sculptcore::remesh
