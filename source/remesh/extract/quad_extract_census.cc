/** Diagnostic census for the quad extractor's holes. Classifies every cone by the
 * lattice class of its chart position, and attributes each spurious output rim to
 * the skipped work faces and cones around it. Reads only; the extracted mesh is
 * unchanged. Feeds the Phase 0 gate of plans/quad-dual-extraction-2026-12-05-2328.md. */

#include "remesh/extract/quad_extract_internal.h"

#include "mesh/attribute_builtin.h"
#include "mesh/mesh.h"

#include "litestl/math/vector.h"
#include "litestl/util/string.h"
#include "litestl/util/vector.h"

#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <unordered_map>

namespace sculptcore::remesh::extract_internal {

using sculptcore::mesh::BuiltinAttr;

namespace {

int latticeClass(float2 p)
{
  auto whole = [](double x) { return std::fabs(x - std::floor(x + 0.5)) < 1e-3; };
  auto half = [](double x) { return std::fabs(x - std::floor(x) - 0.5) < 1e-3; };
  if (whole(p[0]) && whole(p[1]))
    return 0;
  if (half(p[0]) && half(p[1]))
    return 1;
  return 2;
}

double chartArea(const float2 P[3])
{
  return (double(P[1][0]) - P[0][0]) * (double(P[2][1]) - P[0][1]) -
         (double(P[2][0]) - P[0][0]) * (double(P[1][1]) - P[0][1]);
}

/** Skipped work faces joined across shared edges, with the totals a rim's cause
 * is read from. */
struct SkipPatch {
  int fold = 0, degenerate = 0, span = 0;
  double area = 0.0; // net signed chart area
  Vector<int> cones; // work verts with a nonzero pole index
};

/** Buckets 3D points into cubic cells of a fixed size. Items are ints: a face
 * id, or `~v` for a cone vertex v. */
struct PointHash {
  double inv = 1.0;
  std::unordered_map<uint64_t, Vector<int>> cells;

  static uint64_t key(int64_t x, int64_t y, int64_t z)
  {
    return (uint64_t(x & 0x1fffff) << 42) | (uint64_t(y & 0x1fffff) << 21) |
           uint64_t(z & 0x1fffff);
  }
  int64_t cell(float c) const { return int64_t(std::floor(double(c) * inv)); }
  void insert(float3 p, int item)
  {
    cells[key(cell(p[0]), cell(p[1]), cell(p[2]))].append(item);
  }
  template <typename F> void near(float3 p, F &&visit) const
  {
    int64_t cx = cell(p[0]), cy = cell(p[1]), cz = cell(p[2]);
    for (int64_t dx = -1; dx <= 1; dx++)
      for (int64_t dy = -1; dy <= 1; dy++)
        for (int64_t dz = -1; dz <= 1; dz++) {
          auto it = cells.find(key(cx + dx, cy + dy, cz + dz));
          if (it == cells.end())
            continue;
          for (int item : it->second)
            visit(item);
        }
  }
};

float3 faceCentroid(Mesh &m, int f)
{
  int c0 = m.l.c[m.f.l[f]], cc = c0, n = 0;
  double s[3] = {0, 0, 0};
  do {
    float3 p = m.v.co[m.c.v[cc]];
    for (int i = 0; i < 3; i++)
      s[i] += p[i];
    n++;
    cc = m.c.next[cc];
  } while (cc != c0);
  return float3(float(s[0] / n), float(s[1] / n), float(s[2] / n));
}

} // namespace

void censusCones(QuadExtractCtx &ctx)
{
  Mesh &m = ctx.m;
  ExtractStats &stats = ctx.stats;
  ctx.coneClass.resize(int(m.v.capacity()));
  for (int i = 0; i < ctx.coneClass.size(); i++)
    ctx.coneClass[i] = -1;
  if (!m.v.attrs.has(mesh::AttrType::SHORT, litestl::util::string(".remesh.v.pole_index")))
    return;
  BuiltinAttr<short, ".remesh.v.pole_index"> pole;
  pole.ensure(m.v.attrs);
  const bool hasLock =
      m.v.attrs.has(mesh::AttrType::SHORT, litestl::util::string(".remesh.v.cone_lock"));
  BuiltinAttr<short, ".remesh.v.cone_lock", mesh::AttrFlag::TEMP> lock;
  if (hasLock)
    lock.ensure(m.v.attrs);
  // The class survives the chart transitions (a quarter rotation plus an integer
  // shift), so the first corner reached decides it.
  for (int f : m.f) {
    int c[3];
    float2 P[3];
    float3 X[3];
    getTri(m, ctx.guv, f, c, P, X);
    for (int j = 0; j < 3; j++) {
      int v = m.c.v[c[j]];
      if (pole[v] == 0 || ctx.coneClass[v] >= 0)
        continue;
      int k = latticeClass(P[j]);
      ctx.coneClass[v] = char(k);
      if (std::abs(int(pole[v])) == 1)
        (k == 0 ? stats.cones_z2 : k == 1 ? stats.cones_half : stats.cones_mixed)++;
      else
        (k == 0 ? stats.cones_hi_z2 : k == 1 ? stats.cones_hi_half : stats.cones_hi_mixed)++;
      if (hasLock && (lock[v] == 1 || lock[v] == 2))
        (k == 0 ? stats.cones_lock_z2 : stats.cones_lock_off)++;
    }
  }
}

void censusRims(QuadExtractCtx &ctx,
                const Vector<Vector<int>> &rims,
                const Vector<char> &rimSized,
                const Vector<char> &rimBorder)
{
  Mesh &m = ctx.m;
  Mesh &o = *ctx.out;
  ExtractStats &stats = ctx.stats;

  for (int f : m.f)
    switch (ctx.faceSkip[f]) {
    case SKIP_FOLD:
      stats.skip_fold++;
      break;
    case SKIP_DEGENERATE:
      stats.skip_degenerate++;
      break;
    case SKIP_SPAN:
      stats.skip_span++;
      break;
    default:
      break;
    }

  Vector<int> patchOf;
  patchOf.resize(int(m.f.capacity()));
  for (int i = 0; i < patchOf.size(); i++)
    patchOf[i] = -1;
  Vector<int> coneMark; // last patch a cone vert was counted in
  coneMark.resize(int(m.v.capacity()));
  for (int i = 0; i < coneMark.size(); i++)
    coneMark[i] = -1;
  Vector<SkipPatch> patches;
  Vector<int> stack;
  for (int f0 : m.f) {
    if (ctx.faceSkip[f0] == SKIP_NONE || patchOf[f0] >= 0)
      continue;
    int pid = int(patches.size());
    patches.append(SkipPatch());
    patchOf[f0] = pid;
    stack.clear();
    stack.append(f0);
    while (stack.size()) {
      int f = stack[stack.size() - 1];
      stack.pop_back();
      SkipPatch &pa = patches[pid];
      int c[3];
      float2 P[3];
      float3 X[3];
      getTri(m, ctx.guv, f, c, P, X);
      pa.area += chartArea(P);
      char why = ctx.faceSkip[f];
      (why == SKIP_FOLD ? pa.fold : why == SKIP_DEGENERATE ? pa.degenerate : pa.span)++;
      for (int j = 0; j < 3; j++) {
        int v = m.c.v[c[j]];
        if (ctx.coneClass[v] >= 0 && coneMark[v] != pid) {
          coneMark[v] = pid;
          pa.cones.append(v);
        }
        for (int r = m.c.radial_next[c[j]]; r != c[j]; r = m.c.radial_next[r]) {
          int g = m.l.f[m.c.l[r]];
          if (ctx.faceSkip[g] != SKIP_NONE && patchOf[g] < 0) {
            patchOf[g] = pid;
            stack.append(g);
          }
        }
      }
    }
  }

  // Cell size: twice the mean output edge length, so one 27-cell query covers the
  // 1.5-edge attribution radius used below.
  double edgeSum = 0.0;
  int edgeN = 0;
  for (int e : o.e) {
    edgeSum += len3(sub3(o.v.co[o.e.vs[e][1]], o.v.co[o.e.vs[e][0]]));
    edgeN++;
  }
  double meanEdge = edgeN ? edgeSum / edgeN : 1.0;
  if (meanEdge <= 0.0)
    meanEdge = 1.0;
  PointHash hash;
  hash.inv = 1.0 / (2.0 * meanEdge);
  Vector<float3> itemPos; // face centroids by face id; cones read m.v.co
  itemPos.resize(int(m.f.capacity()));
  for (int f : m.f)
    if (ctx.faceSkip[f] != SKIP_NONE) {
      itemPos[f] = faceCentroid(m, f);
      hash.insert(itemPos[f], f);
    }
  for (int v : m.v)
    if (ctx.coneClass[v] >= 0)
      hash.insert(m.v.co[v], ~v);

  Vector<int> rimPatchMark, rimConeMark;
  rimPatchMark.resize(patches.size());
  for (int i = 0; i < rimPatchMark.size(); i++)
    rimPatchMark[i] = -1;
  rimConeMark.resize(int(m.v.capacity()));
  for (int i = 0; i < rimConeMark.size(); i++)
    rimConeMark[i] = -1;
  Vector<int> hitPatches, hitCones;
  for (int li = 0; li < int(rims.size()); li++) {
    if (!rimSized[li] || rimBorder[li])
      continue;
    const Vector<int> &loop = rims[li];
    int n = int(loop.size());
    double rimEdge = 0.0;
    for (int i = 0; i < n; i++)
      rimEdge += len3(sub3(o.v.co[loop[(i + 1) % n]], o.v.co[loop[i]]));
    rimEdge /= n;
    double radius = 1.5 * std::min(rimEdge, meanEdge);
    hitPatches.clear();
    hitCones.clear();
    auto addCone = [&](int v) {
      if (rimConeMark[v] != li) {
        rimConeMark[v] = li;
        hitCones.append(v);
      }
    };
    for (int i = 0; i < n; i++) {
      float3 p = o.v.co[loop[i]];
      hash.near(p, [&](int item) {
        float3 q = item >= 0 ? itemPos[item] : m.v.co[~item];
        if (len3(sub3(q, p)) > radius)
          return;
        if (item < 0) {
          addCone(~item);
          return;
        }
        int pid = patchOf[item];
        if (rimPatchMark[pid] != li) {
          rimPatchMark[pid] = li;
          hitPatches.append(pid);
        }
      });
    }
    int fold = 0, span = 0;
    double area = 0.0;
    for (int pid : hitPatches) {
      const SkipPatch &pa = patches[pid];
      fold += pa.fold + pa.degenerate;
      span += pa.span;
      area += pa.area;
      for (int v : pa.cones)
        addCone(v);
    }
    int z2 = 0, offLattice = 0;
    for (int v : hitCones)
      (ctx.coneClass[v] == 0 ? z2 : offLattice)++;

    if (!hitPatches.size() && !hitCones.size())
      stats.rims_unattributed++;
    else if (offLattice) {
      stats.rims_cone_half++;
      if (fold)
        stats.rims_cone_half_fold++;
    }
    else if (z2 == 1 && !(n & 1))
      stats.rims_cone_benign++;
    else if (z2)
      stats.rims_fold_cones++;
    else if (!fold)
      stats.rims_span++;
    else if (area <= 0.0)
      stats.rims_reverted++;
    else
      stats.rims_fold++;
  }
}

} // namespace sculptcore::remesh::extract_internal
