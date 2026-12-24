#include "remesh/param/cut_graph.h"

#include "mesh/attribute_builtin.h"
#include "mesh/mesh.h"

#include "litestl/util/string.h"
#include "litestl/util/vector.h"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace sculptcore::remesh {

using litestl::util::Vector;
using sculptcore::mesh::AttrFlag;
using sculptcore::mesh::AttrType;
using sculptcore::mesh::BuiltinAttr;
using sculptcore::mesh::Mesh;

namespace {
// True for an interior, manifold (exactly two faces) edge; fills fa/fb.
inline bool interiorEdge(Mesh &m, int e, int &fa, int &fb)
{
  int c1 = m.e.c[e];
  if (c1 == ELEM_NONE) {
    return false;
  }
  int c2 = m.c.radial_next[c1];
  if (c2 == c1 || m.c.radial_next[c2] != c1) {
    return false;
  }
  fa = m.l.f[m.c.l[c1]];
  fb = m.l.f[m.c.l[c2]];
  return fa != fb;
}

inline uint32_t hashMix(uint32_t x)
{
  x ^= x >> 16;
  x *= 0x7feb352dU;
  x ^= x >> 15;
  x *= 0x846ca68bU;
  x ^= x >> 16;
  return x;
}

// Disjoint-set over face ids for the Kruskal modes.
struct FaceDsu {
  Vector<int> parent;
  void init(int n)
  {
    parent.resize(n);
    for (int i = 0; i < n; i++) {
      parent[i] = i;
    }
  }
  int find(int a)
  {
    while (parent[a] != a) {
      parent[a] = parent[parent[a]];
      a = parent[a];
    }
    return a;
  }
  bool unite(int a, int b)
  {
    a = find(a);
    b = find(b);
    if (a == b) {
      return false;
    }
    parent[a] = b;
    return true;
  }
};
} // namespace

CutGraphStats buildCutGraph(Mesh &m, const CutGraphParams &params, const Vector<int> *period)
{
  CutGraphStats stats;
  const int fcap = int(m.f.capacity());

  BuiltinAttr<bool, ".remesh.e.is_cut", AttrFlag::TEMP> is_cut;
  is_cut.ensure(m.e.attrs);

  // Every interior manifold edge starts cut; the dual tree frees its branches.
  for (int e : m.e) {
    is_cut.set(e, false);
    int fa, fb;
    if (interiorEdge(m, e, fa, fb)) {
      is_cut.set(e, true);
    }
  }

  const bool haveSingularities =
      m.v.attrs.has(AttrType::SHORT, litestl::util::string(".remesh.v.pole_index"));
  BuiltinAttr<short, ".remesh.v.pole_index"> pole;
  if (haveSingularities) {
    pole.ensure(m.v.attrs);
    for (int v : m.v) {
      stats.num_singularities += pole[v] != 0 ? 1 : 0;
    }
  }

  const CutTreeMode mode = params.mode;
  if (mode == CutTreeMode::RANDOM_TREE || mode == CutTreeMode::FIELD_TREE) {
    // Kruskal over the dual edges: free the edges that join two face trees.
    // Key = (weight << 55) | (random << 32) | edge, so the sort is deterministic.
    const bool fieldWeighted = mode == CutTreeMode::FIELD_TREE && period != nullptr;
    std::vector<uint64_t> keys;
    for (int e : m.e) {
      int fa, fb;
      if (!interiorEdge(m, e, fa, fb)) {
        continue;
      }
      const uint64_t w = fieldWeighted && e < int(period->size()) && (*period)[e] != 0 ? 1 : 0;
      const uint64_t rnd = hashMix(uint32_t(e) ^ hashMix(params.seed)) & 0x7FFFFFu;
      keys.push_back((w << 55) | (rnd << 32) | uint64_t(uint32_t(e)));
    }
    std::sort(keys.begin(), keys.end());
    FaceDsu dsu;
    dsu.init(fcap);
    for (uint64_t k : keys) {
      const int e = int(uint32_t(k & 0xFFFFFFFFu));
      int fa, fb;
      interiorEdge(m, e, fa, fb);
      if (dsu.unite(fa, fb)) {
        is_cut.set(e, false);
      }
    }
  } else {
    // Dual spanning forest per component: tree edges are freed (non-cut),
    // cotree stays cut. A single-rooted tree would leave every other component
    // fully cut, exploding the quantize side count.
    Vector<char> visited;
    visited.resize(fcap);
    for (int i = 0; i < fcap; i++) {
      visited[i] = 0;
    }
    const bool bfs = mode == CutTreeMode::BFS;
    const bool shuffle = mode == CutTreeMode::DFS_SHUFFLED;
    uint32_t rngState = hashMix(params.seed ^ 0x9e3779b9u);
    auto nextRand = [&]() {
      rngState = hashMix(rngState + 0x9e3779b9u);
      return rngState;
    };
    Vector<int> stack;
    Vector<int> nbr; // (edge, face) pairs gathered around one face
    auto spanComponent = [&](int root) {
      visited[root] = 1;
      stack.clear();
      stack.append(root);
      int head = 0;
      while (head < int(stack.size())) {
        int f;
        if (bfs) {
          f = stack[head++];
        } else {
          f = stack.pop_back();
        }
        nbr.clear();
        int c0 = m.l.c[m.f.l[f]], cc = c0;
        do {
          int e = m.c.e[cc];
          int cr = m.c.radial_next[cc];
          if (cr != cc && m.c.radial_next[cr] == cc) {
            int fb = m.l.f[m.c.l[cr]];
            if (fb != f && !visited[fb]) {
              nbr.append(e);
              nbr.append(fb);
            }
          }
          cc = m.c.next[cc];
        } while (cc != c0);
        if (shuffle) {
          for (int i = int(nbr.size()) / 2 - 1; i > 0; i--) {
            int j = int(nextRand() % uint32_t(i + 1));
            std::swap(nbr[2 * i], nbr[2 * j]);
            std::swap(nbr[2 * i + 1], nbr[2 * j + 1]);
          }
        }
        for (int i = 0; i + 1 < int(nbr.size()); i += 2) {
          int fb = nbr[i + 1];
          if (!visited[fb]) {
            is_cut.set(nbr[i], false);
            visited[fb] = 1;
            stack.append(fb);
          }
        }
      }
    };

    // Components with singularities root at their first singular vertex's face.
    if (haveSingularities) {
      for (int v : m.v) {
        if (pole[v] == 0) {
          continue;
        }
        int e0 = m.v.e[v];
        if (e0 == ELEM_NONE) {
          continue;
        }
        int c = m.e.c[e0];
        if (c == ELEM_NONE) {
          continue;
        }
        int froot = m.l.f[m.c.l[c]];
        if (!visited[froot]) {
          spanComponent(froot);
        }
      }
    }

    // Singularity-free components root at their lowest-index face.
    for (int f : m.f) {
      if (!visited[f]) {
        spanComponent(f);
      }
    }
  }

  for (int e : m.e) {
    int fa, fb;
    if (!interiorEdge(m, e, fa, fb)) {
      continue;
    }
    if (is_cut[e]) {
      stats.num_cut_edges++;
    } else {
      stats.num_tree_edges++;
    }
  }
  return stats;
}

} // namespace sculptcore::remesh
