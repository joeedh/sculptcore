#pragma once

/* Cut graph for seamless parametrization (M4).
 *
 * A dual spanning forest is grown over the faces through interior manifold
 * edges — one tree per connected component — and the complementary cotree edges
 * are tagged as cuts in .remesh.e.is_cut. The non-cut face adjacency of each
 * component is then a tree (a topological disk), which is exactly what makes
 * the per-face gauge rotation in seamless_param well defined, and every
 * interior vertex — hence every singularity and every handle loop — is incident
 * to at least one cut edge (the faces around an interior vertex form a cycle
 * the tree cannot fully contain), so all field holonomy is opened.
 *
 * XXX: the cotree cut is correct but non-minimal (it cuts every non-tree edge).
 * A minimal cut — shortest singularity-connecting paths plus a 2g homology basis
 * (tree/cotree leaf-trimming, Bommes 2009) — would mean far fewer seams and a
 * lighter M5 quantization; revisit when wiring M5/M6. */

#include "litestl/util/vector.h"

#include <cstdint>

namespace sculptcore::mesh {
struct Mesh;
}

namespace sculptcore::remesh {

/** How the dual spanning forest is grown. DFS is the production mode; the rest
 * exist to measure how much the choice of cut changes the quantizer's result. */
enum class CutTreeMode : int {
  DFS = 0,          // depth-first from the component root, corner order
  BFS = 1,          // breadth-first from the component root, corner order
  DFS_SHUFFLED = 2, // depth-first with the neighbor order shuffled by seed
  RANDOM_TREE = 3,  // Kruskal over randomly ordered dual edges (seeded)
  FIELD_TREE = 4,   // Kruskal preferring zero-period edges, so cuts follow the field
};

struct CutGraphParams {
  CutTreeMode mode = CutTreeMode::DFS;
  uint32_t seed = 1;
};

struct CutGraphStats {
  int num_cut_edges = 0;     // cotree (cut) interior edges
  int num_tree_edges = 0;    // dual spanning-tree (non-cut) interior edges
  int num_singularities = 0; // interior verts with nonzero .remesh.v.pole_index
};

/* Tag cut edges in .remesh.e.is_cut (bool, TEMP). Spans every component; a
 * component's tree roots at its first singular vertex's face when
 * .remesh.v.pole_index is present, else at its lowest-index face. The Kruskal
 * modes ignore the roots. FIELD_TREE reads @p period (per-edge period jump,
 * indexed by edge) and falls back to RANDOM_TREE when it is null. */
CutGraphStats buildCutGraph(mesh::Mesh &m,
                            const CutGraphParams &params = {},
                            const litestl::util::Vector<int> *period = nullptr);

} // namespace sculptcore::remesh
