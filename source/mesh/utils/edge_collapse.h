#pragma once

/* Edge collapse: merges the two endpoints of an edge into a single vertex,
 * welding adjacent geometry. Faces incident to the collapsed edge that
 * become degenerate (e.g. triangles, where two corners would coincide)
 * are removed; their two remaining edges are merged into one shared edge.
 * Larger faces simply lose one corner.
 *
 * The kept vertex is `e.vs[0]` (v_keep); `e.vs[1]` (v_kill) is removed.
 * Optionally the kept vertex's position can be set to a user-provided
 * blended location.
 *
 * Topology change for a typical interior triangle-mesh collapse:
 *   dV = -1, dE = -3, dF = -2  -> dchi = 0 (preserves Euler char).
 * For collapses on a boundary or quad-only mesh the deltas differ but
 * the change in chi remains consistent with the local topology change.
 *
 * No new boundary loops are introduced: when a triangle collapses, its
 * two non-collapsed edges are merged (their radial cycles spliced),
 * so any face that was on the far side of one of those edges remains
 * attached to the surviving merged edge.
 *
 * Implementation strategy: we reconstruct rather than splice cycles by
 * hand. We gather all faces touching either endpoint, kill them, kill
 * the edges incident to v_kill, kill v_kill, then recreate each face
 * with v_kill mapped to v_keep (dropping faces that go degenerate or
 * duplicate). This relies entirely on the public Euler operators in
 * `Mesh`, so the disk/radial cycles stay self-consistent.
 */

#include "../mesh.h"
#include "../mesh_base.h"
#include "../mesh_iter.h"
#include "../mesh_proxy.h"
#include "attr_interp.h"
#include "collapse_debug.h"

#include "litestl/math/vector.h"
#include "litestl/util/error.h"
#include "litestl/util/set.h"
#include "litestl/util/vector.h"

#include "../napi/napi_log.h"

#include <cstdint>
#include <optional>
#include <span>

namespace sculptcore::mesh {

using litestl::util::SuccessOrError;

/** Why collapseEdge returned false. */
enum class CollapseRefusal {
  None,
  /** The edge id is out of range or freed. */
  Invalid,
  /** The endpoints share more neighbours than the edge has faces. */
  Link,
  /** The edge belongs to an isolated tetrahedron; collapsing it would duplicate a face. */
  Tet,
  /** A surviving face would flip or fold against its neighbour. */
  Inversion,
};

/* Created / killed element ids, for the dyntopo driver and the meshlog. */
struct EdgeCollapseResult {
  int v_keep = ELEM_NONE;
  int killed_vert = ELEM_NONE;
  CollapseRefusal refusal = CollapseRefusal::None;
  /** On a Link refusal of an edge with two triangles: the shared neighbours that are not apexes
   * of those triangles. Each one closes a 3-cycle with the edge that is not a face. */
  litestl::util::Vector<int, 4> link_extra;
  litestl::util::Vector<int, 8> created_faces;
  litestl::util::Vector<int, 8> created_edges; /* edges incident to v_keep that are new */
  litestl::util::Vector<int, 10> killed_faces;
  litestl::util::Vector<int, 10> killed_edges;
};

namespace detail_collapse {

/* Number of faces on the radial cycle of `edge` (0 = wire, 1 = boundary,
 * 2 = interior manifold, >2 = non-manifold). */
static inline int edgeRadialFaceCount(Mesh &m, int edge)
{
  int c0 = m.e.c[edge];
  if (c0 == ELEM_NONE) {
    return 0;
  }
  int n = 0, cc = c0;
  do {
    n++;
    cc = m.c.radial_next[cc];
  } while (cc != c0);
  return n;
}

static inline int64_t faceKey(const litestl::util::Vector<int, 16> &verts)
{
  /* Order-invariant key: rotate so smallest first, then pick the lexicographically
   * smaller of forward/reverse. This dedupes faces regardless of starting corner
   * or winding. */
  int n = int(verts.size());
  if (n == 0)
    return 0;
  int min_i = 0;
  for (int i = 1; i < n; i++) {
    if (verts[i] < verts[min_i])
      min_i = i;
  }
  litestl::util::Vector<int, 10> fwd, rev;
  for (int i = 0; i < n; i++)
    fwd.append(verts[(min_i + i) % n]);
  rev.append(fwd[0]);
  for (int i = n - 1; i >= 1; i--)
    rev.append(fwd[i]);
  bool useFwd = true;
  for (int i = 1; i < n; i++) {
    if (fwd[i] != rev[i]) {
      useFwd = fwd[i] < rev[i];
      break;
    }
  }
  uint64_t h = 1469598103934665603ull;
  const auto &use = useFwd ? fwd : rev;
  for (int v : use) {
    h ^= uint64_t(uint32_t(v));
    h *= 1099511628211ull;
  }
  return int64_t(h);
}

/** True when triangles (a, c, d) and (b, c, d) both exist, i.e. with the triangles (a, b, c) and
 * (a, b, d) they close an isolated tetrahedron. */
static inline bool tetOnEdge(Mesh &m, int a, int b, int c, int d)
{
  if (m.v.e[c] == ELEM_NONE) {
    return false;
  }
  int ecd = ELEM_NONE;
  for (int e2 : EdgeOfVertIter(&m, c, m.v.e[c])) {
    int o = (m.e.vs[e2][0] == c) ? m.e.vs[e2][1] : m.e.vs[e2][0];
    if (o == d) {
      ecd = e2;
      break;
    }
  }
  if (ecd == ELEM_NONE || m.e.c[ecd] == ELEM_NONE) {
    return false;
  }
  bool hasA = false, hasB = false;
  int c0 = m.e.c[ecd], cc = c0;
  do {
    if (m.l.size[m.c.l[cc]] == 3) {
      int apex = m.c.v[m.c.next[m.c.next[cc]]];
      hasA |= apex == a;
      hasB |= apex == b;
    }
    cc = m.c.radial_next[cc];
  } while (cc != c0);
  return hasA && hasB;
}

} /* namespace detail_collapse */

/* Collapse `edge`. The vertex at `e.vs[edge][0]` is kept (its position
 * optionally replaced by `merged_co`); the vertex at `e.vs[edge][1]`
 * is removed. `edge` must be a live edge — the caller is responsible for
 * validating it; this does not.
 *
 * When `prevent_inversion` is set, the collapse is refused (returning false,
 * mesh untouched) if welding the two endpoints to the merged position would
 * flip the orientation of any surviving incident face — a purely geometric
 * defect the topological link condition cannot see. Defaults off so existing
 * callers are unchanged; the dyntopo remesh path opts in. */
static inline SuccessOrError<"edge_collapse", "failed to collapse edge">
collapseEdge(Mesh &m,
             int edge,
             std::optional<litestl::math::float3> merged_co = std::nullopt,
             float blend = 0.0f,
             EdgeCollapseResult *out = nullptr,
             MeshCallbacks *cb = nullptr,
             bool prevent_inversion = false)
{
  using namespace litestl;
  using namespace litestl::util;

  if (edge < 0 || edge >= int(m.e.capacity()) || m.e.freemap[edge]) {
    if (out) {
      out->refusal = CollapseRefusal::Invalid;
    }
    return false;
  }

  int v_keep = m.e.vs[edge][0];
  int v_kill = m.e.vs[edge][1];
  if (out) {
    out->v_keep = v_keep;
    out->killed_vert = v_kill;
  }
  if (v_keep == v_kill) {
    /* Self-loop: just remove. */
    if (out) {
      out->killed_vert = ELEM_NONE;
      out->killed_edges.append(edge);
    }
    m.kill_edge(edge, cb);
    return true;
  }

  /* Link condition: an excess of vertices common to the one-rings of v_keep
   * and v_kill (more than the number of faces on the edge) means a triangle
   * not incident to the edge would fold onto itself, producing a non-manifold
   * result. Refuse such collapses (leaving the mesh untouched). */
  {
    int faceCount = detail_collapse::edgeRadialFaceCount(m, edge);
    Set<int, 18> nbrKeep;
    if (m.v.e[v_keep] != ELEM_NONE) {
      for (int e2 : EdgeOfVertIter(&m, v_keep, m.v.e[v_keep])) {
        int o = (m.e.vs[e2][0] == v_keep) ? m.e.vs[e2][1] : m.e.vs[e2][0];
        nbrKeep.add(o);
      }
    }
    Vector<int, 8> common;
    int killValence = 0;
    if (m.v.e[v_kill] != ELEM_NONE) {
      for (int e2 : EdgeOfVertIter(&m, v_kill, m.v.e[v_kill])) {
        killValence++;
        int o = (m.e.vs[e2][0] == v_kill) ? m.e.vs[e2][1] : m.e.vs[e2][0];
        if (o == v_keep) {
          continue;
        }
        if (nbrKeep.contains(o)) {
          common.append(o);
        }
      }
    }
    // The apexes of the edge's two faces, when both are triangles.
    int apex[2] = {ELEM_NONE, ELEM_NONE};
    if (faceCount == 2) {
      int c0 = m.e.c[edge];
      int cs[2] = {c0, m.c.radial_next[c0]};
      for (int i = 0; i < 2; i++) {
        if (m.l.size[m.c.l[cs[i]]] == 3) {
          apex[i] = m.c.v[m.c.next[m.c.next[cs[i]]]];
        }
      }
      if (apex[0] == ELEM_NONE || apex[1] == ELEM_NONE) {
        apex[0] = apex[1] = ELEM_NONE;
      }
    }
    if (int(common.size()) > faceCount) {
      if (out) {
        out->refusal = CollapseRefusal::Link;
        if (apex[0] != ELEM_NONE) {
          for (int o : common) {
            if (o != apex[0] && o != apex[1]) {
              out->link_extra.append(o);
            }
          }
        }
      }
      return false;
    }
    // The count test passes an isolated tetrahedron, whose collapse would stack one
    // face on another. Its vertices all have valence 3, which keeps the lookup cheap.
    if (apex[0] != ELEM_NONE && killValence == 3 && int(nbrKeep.size()) == 3 &&
        detail_collapse::tetOnEdge(m, v_keep, v_kill, apex[0], apex[1]))
    {
      if (out) {
        out->refusal = CollapseRefusal::Tet;
      }
      return false;
    }
  }

  /* Geometric inversion guard: refuse the collapse if welding both endpoints to
   * the merged position P flips any surviving incident face. P is merged_co if
   * given, else v_keep stays put. A face touching both endpoints collapses to a
   * sliver and is removed, so it is exempt; every other incident face has its
   * v_keep/v_kill corner(s) moved to P, and a sign flip of its Newell normal
   * (before vs after) means it folded over its far edge. */
  if (prevent_inversion) {
    using litestl::math::float3;
    float3 P = merged_co.has_value() ? merged_co.value() : m.v.co[v_keep];
    /* Newell normals of f before (nb) and after (na) welding both endpoints to
     * P. Returns false for a sliver (touches both endpoints — removed by the
     * collapse, so it has no "after"). */
    auto faceNormals = [&](int f, float3 &nb, float3 &na) -> bool {
      int li = m.f.l[f], c0 = m.l.c[li], cc = c0;
      bool hasKeep = false, hasKill = false;
      do {
        int vv = m.c.v[cc];
        hasKeep |= (vv == v_keep);
        hasKill |= (vv == v_kill);
        cc = m.c.next[cc];
      } while (cc != c0);
      if (hasKeep && hasKill) {
        return false; /* collapses to a sliver and is removed */
      }
      nb = float3(0.0f, 0.0f, 0.0f);
      na = float3(0.0f, 0.0f, 0.0f);
      cc = c0;
      do {
        int cn = m.c.next[cc];
        int v1 = m.c.v[cc], v2 = m.c.v[cn];
        float3 b1 = m.v.co[v1], b2 = m.v.co[v2];
        float3 a1 = (v1 == v_keep || v1 == v_kill) ? P : b1;
        float3 a2 = (v2 == v_keep || v2 == v_kill) ? P : b2;
        nb[0] += (b1[1] - b2[1]) * (b1[2] + b2[2]);
        nb[1] += (b1[2] - b2[2]) * (b1[0] + b2[0]);
        nb[2] += (b1[0] - b2[0]) * (b1[1] + b2[1]);
        na[0] += (a1[1] - a2[1]) * (a1[2] + a2[2]);
        na[1] += (a1[2] - a2[2]) * (a1[0] + a2[0]);
        na[2] += (a1[0] - a2[0]) * (a1[1] + a2[1]);
        cc = cn;
      } while (cc != c0);
      return true;
    };
    Set<int, 18> checked;
    Vector<int, 18> star; /* surviving (non-sliver) faces touching either endpoint */
    Vector<float3, 18> star_nb, star_na;

    for (int side = 0; side < 2; side++) {
      int v = side == 0 ? v_keep : v_kill;
      if (m.v.e[v] == ELEM_NONE) {
        continue;
      }
      for (int ei2 : EdgeOfVertIter(&m, v, m.v.e[v])) {
        int cc0 = m.e.c[ei2];
        if (cc0 == ELEM_NONE) {
          continue;
        }
        int cc = cc0;
        do {
          int f = m.l.f[m.c.l[cc]];
          if (checked.add(f)) {
            float3 nb, na;
            if (faceNormals(f, nb, na)) {
              if (nb.dot(na) < 0.0f) {
                if (out) {
                  out->refusal = CollapseRefusal::Inversion;
                }
                return false; /* face folds over its own far edge */
              }
              star.append(f);
              star_nb.append(nb);
              star_na.append(na);
            }
          }
          cc = m.c.radial_next[cc];
        } while (cc != cc0);
      }
    }

    /* Inter-face fold guard: a collapse can crease the surface between two
     * faces without flipping either one's own normal. Group every surviving
     * face around each post-collapse edge — mapping v_kill→v_keep merges edges
     * (v_kill,x) into (v_keep,x), so the two neighbors of a removed sliver
     * land in one group — and reject if any pair that wasn't folded before
     * (normal dot >= 0) is folded after. Faces outside the star keep their
     * current normal (they contain neither endpoint, so they don't move). */
    struct FoldEntry {
      uint64_t key;
      int face;
      float3 nb, na;
    };
    Vector<FoldEntry, 8> ents;
    auto mapv = [&](int vv) { return vv == v_kill ? v_keep : vv; };
    for (int si = 0; si < int(star.size()); si++) {
      int f = star[si];
      int li = m.f.l[f], c0 = m.l.c[li], cc = c0;
      do {
        int v1 = mapv(m.c.v[cc]), v2 = mapv(m.c.v[m.c.next[cc]]);
        if (v1 != v2) {
          uint64_t key = v1 < v2 ? (uint64_t(uint32_t(v1)) << 32) | uint32_t(v2)
                                 : (uint64_t(uint32_t(v2)) << 32) | uint32_t(v1);
          ents.append({key, f, star_nb[si], star_na[si]});
          for (int cc2 = m.c.radial_next[cc]; cc2 != cc; cc2 = m.c.radial_next[cc2]) {
            int g = m.l.f[m.c.l[cc2]];
            if (!checked.contains(g)) {
              float3 ng(0.0f, 0.0f, 0.0f);
              int gli = m.f.l[g], gc0 = m.l.c[gli], gc = gc0;
              do {
                int gn = m.c.next[gc];
                float3 b1 = m.v.co[m.c.v[gc]], b2 = m.v.co[m.c.v[gn]];
                ng[0] += (b1[1] - b2[1]) * (b1[2] + b2[2]);
                ng[1] += (b1[2] - b2[2]) * (b1[0] + b2[0]);
                ng[2] += (b1[0] - b2[0]) * (b1[1] + b2[1]);
                gc = gn;
              } while (gc != gc0);
              ents.append({key, g, ng, ng});
            }
          }
        }
        cc = m.c.next[cc];
      } while (cc != c0);
    }
    for (int i = 0; i < int(ents.size()); i++) {
      for (int j = i + 1; j < int(ents.size()); j++) {
        if (ents[i].key != ents[j].key || ents[i].face == ents[j].face) {
          continue;
        }
        if (ents[i].nb.dot(ents[j].nb) >= 0.0f && ents[i].na.dot(ents[j].na) < 0.0f) {
          if (out) {
            out->refusal = CollapseRefusal::Inversion;
          }
          return false;
        }
      }
    }
  }

#if SCULPTCORE_COLLAPSE_DEBUG
  /* Snapshot the 2-ring patch around the edge before mutating, so a collapse
   * that introduces a hole/non-manifold edge can be replayed in isolation. */
  collapse_debug::PatchSnapshot _cdbg_snap;
  collapse_debug::capture(m, edge, _cdbg_snap);
#endif

  // The blend and merged_co below overwrite v_keep, so the log must capture it first
  if (cb && cb->onVertChange) {
    cb->onVertChange(v_keep);
  }

  /* Optionally blend the survivor's attributes toward v_kill before the merge
   * (0 = keep v_keep unchanged, 0.5 = midpoint). Reads v_kill, so it must run
   * before v_kill is killed below. Position is overridden by merged_co if set. */
  if (blend > 0.0f) {
    // The survivor's position ends up at merged_co, not at the blend of the two
    // endpoints. The merge policies (attr_merge.h) must reconstruct a
    // snapshot/rest column against where the vertex actually ends up.
    const litestl::math::float3 *mco =
        merged_co.has_value() ? &merged_co.value() : nullptr;
    interpAttrs(m.v.attrs, v_keep, v_keep, v_kill, blend, &m, mco);
  }

  /* Snapshot the attrs of every edge incident to either endpoint (keyed by the
   * far vertex) so the merged/recreated edges can re-inherit them — collapse
   * kills v_kill's edges and rebuilds, which would otherwise drop boundary source
   * flags (seam/sharp) on a feature curve being coarsened. */
  Vector<int, 16> edgeFlagOther;
  Vector<AttrRowSnapshot, 16> edgeFlagSnap;
  auto recordEdgeFlags = [&](int vi) {
    if (m.v.e[vi] == ELEM_NONE)
      return;
    for (int ei : EdgeOfVertIter(&m, vi, m.v.e[vi])) {
      int o = (m.e.vs[ei][0] == vi) ? m.e.vs[ei][1] : m.e.vs[ei][0];
      if (o == v_kill || o == v_keep)
        continue; /* the collapsed/cross edge */
      AttrRowSnapshot s;
      snapshotAttrRow(m.e.attrs, ei, s);
      edgeFlagOther.append(o);
      edgeFlagSnap.append(std::move(s));
    }
  };
  recordEdgeFlags(v_keep);
  recordEdgeFlags(v_kill);

  /* 1. Gather all faces touching either endpoint, recording their vertex
   *    sequences. Use a set to avoid adding the same face twice (a face
   *    can touch both endpoints). */
  Vector<int, 12> facesToRebuild;
  Set<int, 16> faceSet;

  auto gatherFaces = [&](int vi) {
    if (m.v.e[vi] == ELEM_NONE)
      return;
    for (int ei : EdgeOfVertIter(&m, vi, m.v.e[vi])) {
      int c0 = m.e.c[ei];
      if (c0 == ELEM_NONE)
        continue;
      int cc = c0;
      do {
        int li = m.c.l[cc];
        int fi = m.l.f[li];
        if (faceSet.add(fi)) {
          facesToRebuild.append(fi);
        }
        cc = m.c.radial_next[cc];
      } while (cc != c0);
    }
  };
  /* Only faces touching v_kill need rebuilding — faces touching only
   * v_keep are unchanged by the merge. */
  gatherFaces(v_kill);

  /* Snapshot vertex sequences (outer list only — we don't recreate holes) plus
   * each face's attr row and per-corner rows (keyed by vertex), so the rebuilt
   * faces keep their `group` / `uv` / etc. instead of make_face's value-init. */
  struct FaceSnap {
    AttrRowSnapshot face;
    Vector<int, 8> cverts;
    Vector<AttrRowSnapshot, 8> csnaps;
  };
  Vector<Vector<int, 8>, 8> faceVerts;
  Vector<FaceSnap, 10> faceSnaps;
  for (int fi : facesToRebuild) {
    Vector<int, 8> seq;
    FaceSnap fs;
    snapshotAttrRow(m.f.attrs, fi, fs.face);
    int li = m.f.l[fi];
    int c0 = m.l.c[li];
    int cc = c0;
    do {
      seq.append(m.c.v[cc]);
      fs.cverts.append(m.c.v[cc]);
      AttrRowSnapshot cs;
      snapshotAttrRow(m.c.attrs, cc, cs);
      fs.csnaps.append(std::move(cs));
      cc = m.c.next[cc];
    } while (cc != c0);
    faceVerts.append(std::move(seq));
    faceSnaps.append(std::move(fs));
  }

  /* 2. Kill all gathered faces. */
  for (int fi : facesToRebuild) {
    if (out) {
      out->killed_faces.append(fi);
    }
    m.kill_face(fi, cb);
  }

  /* 3. Kill all edges incident to v_kill (including `edge` itself, which
   *    is now wire). Walking the disk while killing requires care: snapshot
   *    first. */
  Vector<int, 16> edgesToKill;
  if (m.v.e[v_kill] != ELEM_NONE) {
    for (int ei : EdgeOfVertIter(&m, v_kill, m.v.e[v_kill])) {
      edgesToKill.append(ei);
    }
  }

  /* Also any wire edges incident to v_keep that go to v_kill (already
   * captured above since both endpoints are walked). */
  for (int ei : edgesToKill) {
    /* Edge may already be gone if collapse reduced something earlier;
     * guard with freemap. */
    if (!m.e.freemap[ei]) {
      if (out) {
        out->killed_edges.append(ei);
      }
      m.kill_edge(ei, cb);
    }
  }

  /* 4. Kill v_kill (now isolated). Its edges are already gone, so kill_vertex
   *    just fires onVertKill (for the meshlog) and releases. */
  if (!m.v.freemap[v_kill]) {
    m.kill_vertex(v_kill, cb);
  }

  /* 5. Optional: update kept vertex position. */
  if (merged_co.has_value()) {
    m.v.co[v_keep] = merged_co.value();
  }

  /* Snapshot v_keep's neighbors (by the other endpoint, so slot reuse can't
   * fool it) so created_edges can be reported by an O(valence) diff rather than
   * an O(total edges) freemap scan. All new edges of a collapse are incident to
   * v_keep. */
  Set<int, 12> keepBefore;
  if (out && m.v.e[v_keep] != ELEM_NONE) {
    for (int ei : EdgeOfVertIter(&m, v_keep, m.v.e[v_keep])) {
      keepBefore.add((m.e.vs[ei][0] == v_keep) ? m.e.vs[ei][1] : m.e.vs[ei][0]);
    }
  }

  /* 6. Remap face sequences (v_kill -> v_keep), drop degenerates and
   *    duplicates, then rebuild. */
  Set<int64_t, 20> rebuiltKeys;
  int prev_f = ELEM_NONE; // keep the rebuilt faces contiguous in DRAM
  for (int fidx = 0; fidx < int(faceVerts.size()); fidx++) {
    auto &seq = faceVerts[fidx];
    FaceSnap &fs = faceSnaps[fidx];
    Vector<int, 16> remapped;
    for (int v : seq) {
      int rv = (v == v_kill) ? v_keep : v;
      /* Skip consecutive duplicates. */
      if (!remapped.isEmpty() && remapped[remapped.size() - 1] == rv)
        continue;
      remapped.append(rv);
    }
    /* Wrap-around duplicate. */
    while (remapped.size() >= 2 && remapped[0] == remapped[remapped.size() - 1]) {
      remapped.pop_back();
    }
    /* Also dedupe non-adjacent repeats (a quad with v_keep already adjacent
     * to v_kill on opposite corners would yield a degenerate). */
    {
      Set<int, 18> seen;
      bool repeat = false;
      for (int v : remapped) {
        if (!seen.add(v)) {
          repeat = true;
          break;
        }
      }
      if (repeat)
        continue;
    }
    if (remapped.size() < 3)
      continue;

    int64_t key = detail_collapse::faceKey(remapped);
    if (!rebuiltKeys.add(key))
      continue;

    int f = m.make_face(std::span<int>(remapped.data(), remapped.size()), cb, prev_f);
    prev_f = f;

    /* Carry the original face's attrs + corners. A rebuilt corner now at v_keep
     * was originally v_kill (faces with both endpoints went degenerate above),
     * so look its snapshot up by the original vertex. */
    restoreAttrRow(m.f.attrs, f, fs.face);
    int li = m.f.l[f];
    int cc0 = m.l.c[li], cc = cc0;
    do {
      int nv = m.c.v[cc];
      int orig = (nv == v_keep) ? v_kill : nv;
      for (int i = 0; i < int(fs.cverts.size()); i++) {
        if (fs.cverts[i] == orig) {
          restoreAttrRow(m.c.attrs, cc, fs.csnaps[i]);
          break;
        }
      }
      cc = m.c.next[cc];
    } while (cc != cc0);

    if (out) {
      out->created_faces.append(f);
    }
  }

  /* Re-apply the snapshotted edge attrs (boundary source flags) onto v_keep's
   * edges, matched by the far vertex — restores flags onto merged/recreated
   * feature-curve edges. When a triangle collapses, the v_keep–C and v_kill–C
   * edges weld into one survivor (both keyed by far=C): restore the first row,
   * then UNION the bool feature flags of the rest so a sharp/seam carried by
   * v_kill–C isn't dropped in favor of a plain v_keep–C. */
  if (m.v.e[v_keep] != ELEM_NONE) {
    for (int ei : EdgeOfVertIter(&m, v_keep, m.v.e[v_keep])) {
      int o = (m.e.vs[ei][0] == v_keep) ? m.e.vs[ei][1] : m.e.vs[ei][0];
      bool first = true;
      for (int k = 0; k < int(edgeFlagOther.size()); k++) {
        if (edgeFlagOther[k] != o)
          continue;
        if (first) {
          restoreAttrRow(m.e.attrs, ei, edgeFlagSnap[k]);
          first = false;
        } else {
          unionBoolAttrRow(m.e.attrs, ei, edgeFlagSnap[k]);
        }
      }
    }
  }

  /* Wedge-aware corner fix-up at the survivor, for every float-backed corner
   * layer (UV maps, corner colors, direction fields, …). The rebuilt
   * kill-fan corners restored v_kill's values verbatim while the untouched
   * keep-fan corners still hold v_keep's, so the merged vertex would read as
   * a discontinuity in every corner field — for UVs that surfaces as
   * spurious derived chart edges, for anything else as a hard seam the
   * collapse invented. The killed faces that held BOTH endpoints carry one
   * (kill, keep) value pair per wedge; set every corner at v_keep to its
   * wedge's blended value, matched by value proximity to either side of a
   * pair. Proximity is also the UV-chart rule: a corner whose value matches
   * no pair belongs to a chart touching only one endpoint and keeps its
   * restored value (its corners agree, so it derives no spurious boundary). */
  if (m.v.e[v_keep] != ELEM_NONE) {
    for (int ai = 0; ai < int(m.c.attrs.attrs.size()); ai++) {
      AttrRef &cattr = m.c.attrs.attrs[ai];
      if (!cattr.data ||
          (cattr.flag & (AttrFlag::TOPO | AttrFlag::NOCOPY | AttrFlag::NOINTERP)) ||
          cattr.merge == AttrMerge::NONE || cattr.merge == AttrMerge::COPY_SRC0)
      {
        continue;
      }
      detail::type_dispatch(cattr.type, [&]<typename T>() {
        using litestl::math::float2;
        using litestl::math::float3;
        using litestl::math::float4;
        if constexpr (std::is_same_v<T, float> || std::is_same_v<T, float2> ||
                      std::is_same_v<T, float3> || std::is_same_v<T, float4>)
        {
          auto cellVal = [ai](const AttrRowSnapshot &snap) {
            T v{};
            if (ai < int(snap.cells.size()) && snap.cells[ai].present) {
              std::memcpy(&v, snap.cells[ai].bytes, sizeof(T));
            }
            return v;
          };
          auto dist2 = [](const T &a, const T &b) {
            if constexpr (std::is_same_v<T, float>) {
              return (a - b) * (a - b);
            } else {
              return (a - b).lengthSqr();
            }
          };
          Vector<T, 4> pairKill, pairKeep;
          for (FaceSnap &fs : faceSnaps) {
            int ik = -1, ip = -1;
            for (int i = 0; i < int(fs.cverts.size()); i++) {
              if (fs.cverts[i] == v_kill) {
                ik = i;
              }
              if (fs.cverts[i] == v_keep) {
                ip = i;
              }
            }
            if (ik >= 0 && ip >= 0) {
              pairKill.append(cellVal(fs.csnaps[ik]));
              pairKeep.append(cellVal(fs.csnaps[ip]));
            }
          }
          if (pairKill.isEmpty()) {
            return; /* no face held both endpoints (wire-ish) — leave as-is */
          }
          auto *data = static_cast<AttrData<T> *>(cattr.data);
          const float eps2 = 1e-8f;
          for (int ei : EdgeOfVertIter(&m, v_keep, m.v.e[v_keep])) {
            int c0 = m.e.c[ei];
            if (c0 == ELEM_NONE) {
              continue;
            }
            int cc = c0;
            do {
              if (m.c.v[cc] == v_keep) {
                const T u = data->safe_get(cc);
                int best = -1;
                float bestD = eps2;
                for (int k = 0; k < int(pairKill.size()); k++) {
                  const float dk = dist2(u, pairKill[k]);
                  const float dp = dist2(u, pairKeep[k]);
                  const float d = dk < dp ? dk : dp;
                  if (d <= bestD) {
                    bestD = d;
                    best = k;
                  }
                }
                if (best >= 0) {
                  data->materialize(cc);
                  (*data)[cc] = pairKeep[best] * (1.0f - blend) + pairKill[best] * blend;
                }
              }
              cc = m.c.radial_next[cc];
            } while (cc != c0 && cc != ELEM_NONE);
          }
        }
      });
    }
  }

  /* Report edges that became live during the rebuild (the merged/new edges
   * incident to v_keep). */
  if (out && m.v.e[v_keep] != ELEM_NONE) {
    for (int ei : EdgeOfVertIter(&m, v_keep, m.v.e[v_keep])) {
      int o = (m.e.vs[ei][0] == v_keep) ? m.e.vs[ei][1] : m.e.vs[ei][0];
      if (!keepBefore.contains(o)) {
        out->created_edges.append(ei);
      }
    }
  }

#if SCULPTCORE_COLLAPSE_DEBUG
  /* Compare the post-collapse neighborhood against the captured before-census;
   * dump a replayable OBJ if a hole or non-manifold edge appeared. */
  collapse_debug::checkAndDump(m, _cdbg_snap);
#endif

  return true;
}

} /* namespace sculptcore::mesh */
