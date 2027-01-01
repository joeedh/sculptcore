#include "remesh/field/fit_density.h"
#include "remesh/field/cross_field.h"
#include "remesh/param/seamless_internal.h"

#include "mesh/attribute_builtin.h"
#include "mesh/mesh.h"

#include "litestl/math/vector.h"
#include "litestl/util/string.h"
#include "litestl/util/vector.h"

#include "eigen/include/eigen5/Eigen/Sparse"
#include "eigen/include/eigen5/Eigen/SparseCholesky"

#include <algorithm>
#include <cmath>
#include <vector>

namespace sculptcore::remesh {

using litestl::math::float3;
using litestl::util::Vector;
using sculptcore::mesh::AttrFlag;
using sculptcore::mesh::AttrType;
using sculptcore::mesh::BuiltinAttr;
using sculptcore::mesh::Mesh;

namespace {

constexpr double HALF_PI = 1.57079632679489661923;
// Share of the turning weight that holds the size still along the other axis.
constexpr double GROWTH_WEIGHT = 1e-2;
// Keeps vertices that no equation reaches at their detail size.
constexpr double GAUGE_WEIGHT = 1e-8;

double dot(const float3 &a, const float3 &b)
{
  return double(a[0]) * b[0] + double(a[1]) * b[1] + double(a[2]) * b[2];
}

struct FaceData {
  bool valid = false;
  int v[3];
  double area = 0.0;
  float3 X, Y, N, center;
};

/** The equation of one edge: sum(turn[k] * p[v[k]]) = rhs, and the size change along the
 * step between the two face centers, sum(grow[k] * p[v[k]]). */
struct EdgeRow {
  int v[6];
  double turn[6], grow[6];
  double rhs, weight;
};

bool buildRow(Mesh &m,
              int e,
              const Vector<FaceData> &faces,
              const BuiltinAttr<float, ".remesh.f.theta"> &theta,
              EdgeRow &row)
{
  int fa, fb;
  if (!interiorEdge(m, e, fa, fb)) {
    return false;
  }
  // Faces with opposite winding have no common turning direction.
  int ca = m.e.c[e], cb = m.c.radial_next[ca];
  if (m.c.v[ca] == m.c.v[cb] || !faces[fa].valid || !faces[fb].valid) {
    return false;
  }
  const FaceData &A = faces[fa], &B = faces[fb];
  const float3 origin = m.v.co[m.c.v[ca]];
  float3 T = m.v.co[m.c.v[cb]] - origin;
  const double len = std::sqrt(dot(T, T));
  if (len < 1e-20) {
    return false;
  }
  T *= float(1.0 / len);

  // The center step in the plane of both faces, unfolded around the edge.
  const float3 SA = A.N.cross(T), SB = B.N.cross(T);
  const float3 da = A.center - origin, db = B.center - origin;
  const double dt = dot(db, T) - dot(da, T);
  const double ds = dot(db, SB) - dot(da, SA);
  const double d2 = dt * dt + ds * ds;
  const double area = A.area + B.area;
  if (d2 < 1e-6 * len * len || area < 1e-6 * len * len) {
    return false;
  }

  const double rho = std::atan2(dot(T, B.Y), dot(T, B.X)) -
                     std::atan2(dot(T, A.Y), dot(T, A.X));
  const double raw = double(theta[fb]) - double(theta[fa]) - rho;
  row.rhs = raw - HALF_PI * std::round(raw / HALF_PI);
  row.weight = area / (3.0 * d2);

  for (int side = 0; side < 2; side++) {
    const FaceData &F = side ? B : A;
    const float3 step = T * float(dt) + (side ? SB : SA) * float(ds);
    const float3 cross = F.N.cross(step);
    for (int k = 0; k < 3; k++) {
      const float3 opp = m.v.co[F.v[(k + 2) % 3]] - m.v.co[F.v[(k + 1) % 3]];
      const int i = side * 3 + k;
      row.v[i] = F.v[k];
      row.turn[i] = -0.5 * dot(opp, step) / area;
      row.grow[i] = -0.5 * dot(opp, cross) / area;
    }
  }
  return true;
}

} // namespace

bool fitDensityToField(Mesh &m, const DensityFitParams &params, DensityFitStats *stats)
{
  DensityFitStats st;
  if (stats) {
    *stats = st;
  }
  if (!m.f.attrs.has(AttrType::FLOAT, litestl::util::string(".remesh.f.theta")) ||
      params.edge_length <= 0.0f || m.v.count == 0)
  {
    return false;
  }
  BuiltinAttr<float, ".remesh.f.theta"> theta;
  theta.ensure(m.f.attrs);

  const bool have_detail =
      m.v.attrs.has(AttrType::FLOAT, litestl::util::string(".remesh.v.density"));
  const double dmin = std::max(double(params.density_min), 1e-6);
  const double dmax = std::max(double(params.density_max), dmin);

  Vector<int> index;
  index.resize(int(m.v.capacity()));
  int n = 0;
  for (int v : m.v) {
    index[v] = n++;
  }

  Eigen::VectorXd area = Eigen::VectorXd::Zero(n);
  Vector<FaceData> faces;
  faces.resize(int(m.f.capacity()));
  double total = 0.0;
  for (int f : m.f) {
    FaceData &F = faces[f];
    int c = m.l.c[m.f.l[f]], c0 = c, corners = 0;
    do {
      if (corners < 3) {
        F.v[corners] = m.c.v[c];
      }
      corners++;
      c = m.c.next[c];
    } while (c != c0);
    if (corners != 3) {
      continue;
    }
    const float3 a = m.v.co[F.v[0]], b = m.v.co[F.v[1]], d = m.v.co[F.v[2]];
    const float3 normal = (b - a).cross(d - a);
    F.area = 0.5 * std::sqrt(dot(normal, normal));
    F.center = (a + b + d) * (1.0f / 3.0f);
    faceFrame(m, f, F.X, F.Y, F.N);
    F.valid = F.area > 0.0 && std::isfinite(F.area);
    if (!F.valid) {
      continue;
    }
    total += F.area;
    for (int k = 0; k < 3; k++) {
      area[index[F.v[k]]] += F.area / 3.0;
    }
  }
  if (!(total > 0.0)) {
    return false;
  }

  // Detail size: the log size implied by the incoming density.
  Eigen::VectorXd q = Eigen::VectorXd::Zero(n);
  if (have_detail) {
    BuiltinAttr<float, ".remesh.v.density"> density;
    density.ensure(m.v.attrs);
    for (int v : m.v) {
      q[index[v]] = -0.5 * std::log(std::clamp(double(density[v]), dmin, dmax));
    }
  }

  std::vector<EdgeRow> rows;
  rows.reserve(size_t(m.e.count));
  for (int e : m.e) {
    EdgeRow row;
    if (buildRow(m, e, faces, theta, row)) {
      for (int &v : row.v) {
        v = index[v];
      }
      rows.push_back(row);
    }
  }

  std::vector<Eigen::Triplet<double>> trips;
  trips.reserve(rows.size() * 21 + size_t(n));
  Eigen::VectorXd rhs = Eigen::VectorXd::Zero(n);
  for (const EdgeRow &r : rows) {
    for (int i = 0; i < 6; i++) {
      rhs[r.v[i]] += r.weight * r.turn[i] * r.rhs;
      for (int j = 0; j < 6; j++) {
        // Only the lower triangle is read by the solver.
        if (r.v[i] >= r.v[j]) {
          trips.emplace_back(r.v[i],
                             r.v[j],
                             r.weight * (r.turn[i] * r.turn[j] +
                                         GROWTH_WEIGHT * r.grow[i] * r.grow[j]));
        }
      }
    }
  }
  const double L = double(params.edge_length);
  const double detail = std::max(0.0, double(params.detail_weight)) / (L * L);
  for (int i = 0; i < n; i++) {
    const double w = detail * area[i] + GAUGE_WEIGHT;
    trips.emplace_back(i, i, w);
    rhs[i] += w * q[i];
  }

  Eigen::SparseMatrix<double> H(n, n);
  H.setFromTriplets(trips.begin(), trips.end());
  Eigen::SimplicialLDLT<Eigen::SparseMatrix<double>> solver;
  solver.compute(H);
  if (solver.info() != Eigen::Success) {
    return false;
  }
  Eigen::VectorXd p = solver.solve(rhs);
  if (solver.info() != Eigen::Success || !p.allFinite()) {
    return false;
  }

  double err = 0.0;
  for (const EdgeRow &r : rows) {
    double x = -r.rhs;
    for (int i = 0; i < 6; i++) {
      x += r.turn[i] * p[r.v[i]];
    }
    err += r.weight * x * x;
  }
  st.turn_error = float(std::sqrt(err / total) * L);

  // Center the sizes before clamping. The caller's edge length absorbs the shift.
  const double lowest = p.minCoeff();
  double mean = 0.0;
  for (int i = 0; i < n; i++) {
    mean += area[i] * std::exp(-2.0 * (p[i] - lowest));
  }
  const double shift = 0.5 * std::log(mean / total) - lowest;

  BuiltinAttr<float, ".remesh.v.density", AttrFlag::TEMP> density;
  density.ensure(m.v.attrs);
  double clamped = 0.0;
  for (int v : m.v) {
    const int i = index[v];
    const double d = std::exp(-2.0 * (p[i] + shift));
    if (d < dmin || d > dmax) {
      clamped += area[i];
    }
    density[v] = float(std::clamp(d, dmin, dmax));
  }
  st.clamped_area = float(clamped / total);
  st.solved = true;
  if (stats) {
    *stats = st;
  }
  return true;
}

} // namespace sculptcore::remesh
