/** The cone stages of computeQuantization: classifying vertices into the cone
 * lock set (documentation/plans/quad-cone-lattice-2026-12-06-1158.md). */

#include "remesh/quantize/quantize_ilp_internal.h"
#include "remesh/quantize/t_mesh.h"

#include "mesh/attribute_builtin.h"
#include "mesh/mesh.h"

#include "litestl/util/string.h"

namespace sculptcore::remesh::quantize_internal {

void QuantizeSolver::classifyCones()
{
  coneVert.clear();
  coneCls.clear();
  BuiltinAttr<short, ".remesh.v.cone_lock", AttrFlag::TEMP> state;
  state.ensure(m.v.attrs);
  for (int v : m.v) {
    state[v] = CONE_NONE;
  }
  const bool hasPole =
      m.v.attrs.has(AttrType::SHORT, litestl::util::string(".remesh.v.pole_index"));
  BuiltinAttr<short, ".remesh.v.pole_index"> pole;
  if (hasPole) {
    pole.ensure(m.v.attrs);
  }

  // The corner each vertex is first reached through in ascending face order, so
  // a cone's pinned class comes from its lowest-index face.
  Vector<int> vcorner;
  vcorner.resize(int(m.v.capacity()));
  for (int i = 0; i < int(vcorner.size()); i++) {
    vcorner[i] = -1;
  }
  for (int f : m.f) {
    int c0 = m.l.c[m.f.l[f]], cc = c0;
    do {
      if (vcorner[m.c.v[cc]] < 0) {
        vcorner[m.c.v[cc]] = cc;
      }
      cc = m.c.next[cc];
    } while (cc != c0);
  }

  for (int v : m.v) {
    int c = vcorner[v];
    if (c < 0) {
      continue;
    }
    int pi = hasPole ? int(pole[v]) : 0;
    int K;
    float2 T;
    if (!vertexHolonomy(m, c, sys.periodEC, nullptr, K, T)) {
      if (pi != 0) {
        state[v] = CONE_OPEN;
        stats.cones_open++;
      }
      continue;
    }
    // K = +-1 always locks; K = 2 locks only the valence-6 cone (index -2), since
    // the extractor has no doublet handling for index +2.
    bool lock = K == 1 || K == 3 || (K == 2 && pi == -2);
    if (lock) {
      state[v] = CONE_UNLOCKED;
      coneVert.append(v);
      coneCls.append(sys.cornerClass[c]);
      stats.cones_lockset++;
    } else if (K != 0 || pi != 0) {
      state[v] = CONE_OUTSIDE;
      stats.cones_outside++;
    }
  }
}

} // namespace sculptcore::remesh::quantize_internal
