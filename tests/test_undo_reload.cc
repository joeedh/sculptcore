/**
 * MeshLog replay on a mesh read back from an undo copy (Mesh::serialize_undo).
 *
 * The app's default tool undo writes the whole scene to a buffer and reads it back, which
 * replaces the mesh under the log. Each test here logs a step, reloads the mesh and
 * replays the step on the new one, then compares it with a mesh that was never reloaded.
 */

#include "test_util.h"

#include "dyntopo/dyntopo.h"
#include "litestl/math/vector.h"
#include "litestl/util/alloc.h"
#include "litestl/util/span.h"
#include "mesh/attr_weights.h"
#include "mesh/deform_pool.h"
#include "mesh/mesh.h"
#include "mesh/mesh_serialize.h"
#include "meshlog/meshlog_base.h"
#include "spatial/spatial.h"

#include <cstdio>
#include <cstring>
#include <sstream>
#include <string>

test_init;

#define TASSERT(expr)                                                                    \
  do {                                                                                   \
    if (!(expr)) {                                                                       \
      retval = 1;                                                                        \
      fprintf(stderr, "%s:%d: %s failed\n", __FILE__, __LINE__, #expr);                  \
      fflush(stderr);                                                                    \
    }                                                                                    \
  } while (0)

using namespace sculptcore;
using namespace sculptcore::mesh;
using namespace sculptcore::meshlog;
using litestl::math::float3;
using litestl::util::span;
using litestl::util::string;
using litestl::util::Vector;

namespace {

Mesh *makeTriGrid(int n)
{
  Mesh *m = litestl::alloc::New<Mesh>("undo reload grid");
  Vector<int> grid;
  grid.resize(n * n);
  for (int y = 0; y < n; y++) {
    for (int x = 0; x < n; x++) {
      grid[y * n + x] = m->make_vertex(
          float3(float(x) / float(n - 1) - 0.5f, float(y) / float(n - 1) - 0.5f, 0.0f));
    }
  }
  for (int y = 0; y < n - 1; y++) {
    for (int x = 0; x < n - 1; x++) {
      int a = grid[y * n + x], b = grid[y * n + x + 1];
      int c = grid[(y + 1) * n + x + 1], d = grid[(y + 1) * n + x];
      int t0[3] = {a, b, c};
      int t1[3] = {a, c, d};
      m->make_face(std::span<int>(t0, 3));
      m->make_face(std::span<int>(t1, 3));
    }
  }
  return m;
}

/** For a grid of 9 or more a side. Leave free slots spread over the domains, so that a compacting copy renumbers. */
void punchHoles(Mesh &m)
{
  for (int v : {3, 17, 30}) {
    m.kill_vertex(v);
  }
}

/** Replace `m` with what readMesh makes of its undo copy. */
void reload(Mesh *&m)
{
  std::stringstream out(std::ios::in | std::ios::out | std::ios::binary);
  m->serialize_undo = true;
  TASSERT(serial::writeMesh(*m, out));

  Mesh *loaded = litestl::alloc::New<Mesh>("undo reload mesh");
  std::istringstream in(out.str(), std::ios::binary);
  TASSERT(serial::readMesh(*loaded, in));
  litestl::alloc::Delete(m);
  m = loaded;
}

/** Every live element's index and the bytes of its attributes. Leaves out what differs
 * between a mesh and its copy: TEMP attributes, weight slots, the normals, which loading a
 * mesh computes again, and the boundary flags, which it sets on every element. */
std::string dump(Mesh &m)
{
  std::string out;
  ElemData *eds[5] = {&m.v, &m.e, &m.c, &m.l, &m.f};
  for (ElemData *ed : eds) {
    out += "domain " + std::to_string(int(ed->domain)) + " count " +
           std::to_string(ed->count) + "\n";
    for (AttrRef &ref : ed->attrs.attrs) {
      const char *name = ref.name.c_str();
      const bool boundary = std::strncmp(name, ".boundary.", 10) == 0;
      const bool normals =
          std::strcmp(name, "normals") == 0 || std::strcmp(name, ".face.normal") == 0;
      if ((ref.flag & AttrFlag::TEMP) || ref.type == AttrType::WEIGHTS || boundary ||
          normals)
      {
        continue;
      }
      out += ref.name.c_str();
      for (int i : *ed) {
        out += " " + std::to_string(i) + ":";
        if (ref.type == AttrType::BOOL) {
          out += static_cast<BoolAttrView *>(ref.data)->get(i) ? "1" : "0";
          continue;
        }
        ref.data->materializeElem(i);
        const auto *bytes = static_cast<const uint8_t *>(
            static_cast<const AttrDataBase *>(ref.data)->getElemData(i));
        char hex[3];
        for (size_t b = 0; b < size_t(ref.data->elemSize); b++) {
          snprintf(hex, sizeof(hex), "%02x", bytes[b]);
          out += hex;
        }
      }
      out += "\n";
    }
  }
  return out;
}

void remesh(Mesh &m, MeshLog &log, float3 center, unsigned seed)
{
  dyntopo::DynTopoParams p;
  p.l_max = 0.08f;
  p.l_min = 0.05f;
  p.mode = dyntopo::DynTopoMode::Both;

  log.beginStep(true);
  log.setActiveMesh(&m);
  dyntopo::DynTopoStats st =
      dyntopo::runDyntopoRemesh(m, center, 0.25f, p, seed, log.callbacks());
  log.endStep();
  TASSERT(st.splits > 0);
}

/** Two logged remesh steps on a mesh with free slots. With `reloads` set, the mesh is
 * reloaded before every undo and redo. */
void replay(bool reloads, bool withTree, Vector<std::string> &states)
{
  Mesh *m = makeTriGrid(9);
  punchHoles(*m);

  MeshLog log;
  log.setActiveMesh(m);
  states.append(dump(*m));
  remesh(*m, log, float3(-0.1f, -0.1f, 0.0f), 11u);
  states.append(dump(*m));
  remesh(*m, log, float3(0.15f, 0.1f, 0.0f), 12u);
  states.append(dump(*m));

  auto step = [&](bool redo) {
    if (reloads) {
      reload(m);
    }
    spatial::SpatialTree *tree = nullptr;
    if (withTree) {
      tree = litestl::alloc::New<spatial::SpatialTree>("undo reload tree", m);
      tree->leaf_limit = 32;
      tree->buildAll();
    }
    if (redo) {
      log.redo(m, tree);
    } else {
      log.undo(m, tree);
    }
    if (tree) {
      litestl::alloc::Delete(tree);
    }
    states.append(dump(*m));
  };
  step(false);
  step(false);
  step(true);
  step(true);
  step(false);

  TASSERT(m->validateAndRepair() == 0);
  litestl::alloc::Delete(m);
}

void testRemeshReplay()
{
  for (bool withTree : {false, true}) {
    Vector<std::string> plain, reloaded;
    replay(false, withTree, plain);
    replay(true, withTree, reloaded);

    TASSERT(plain.size() == reloaded.size());
    for (int i = 0; i < int(plain.size()); i++) {
      TASSERT(plain[i] == reloaded[i]);
    }
  }
}

/** A mesh and its copy put new elements in the same slots, so a redo that runs a tool
 * again on the copy leaves the numbering the later steps were logged with. */
void testCopyAllocatesAlike()
{
  Mesh *m = makeTriGrid(9);
  punchHoles(*m);

  std::stringstream out(std::ios::in | std::ios::out | std::ios::binary);
  m->serialize_undo = true;
  TASSERT(serial::writeMesh(*m, out));
  Mesh copy;
  std::istringstream in(out.str(), std::ios::binary);
  TASSERT(serial::readMesh(copy, in));

  TASSERT(copy.v.capacity() == m->v.capacity());
  TASSERT(copy.topo_stamp == m->topo_stamp);
  for (int i = 0; i < 8; i++) {
    TASSERT(copy.make_vertex(float3(0.0f)) == m->make_vertex(float3(0.0f)));
  }
  litestl::alloc::Delete(m);
}

/** Undo and redo bring back the id of the topology they restore, on the mesh and on a
 * reloaded one. An edit made after an undo gets an id of its own. */
void testTopologyId()
{
  for (bool reloads : {false, true}) {
    Mesh *m = makeTriGrid(9);
    punchHoles(*m);

    MeshLog log;
    const uint64_t start = m->topologyId();
    remesh(*m, log, float3(-0.1f, -0.1f, 0.0f), 11u);
    const uint64_t first = m->topologyId();
    remesh(*m, log, float3(0.15f, 0.1f, 0.0f), 12u);
    const uint64_t second = m->topologyId();
    TASSERT(start != first && first != second);

    auto step = [&](bool redo, uint64_t id) {
      if (reloads) {
        reload(m);
      }
      m->topo_cache.ensureRing1(*m);
      redo ? log.redo(m, nullptr) : log.undo(m, nullptr);
      TASSERT(m->topologyId() == id);
      TASSERT(!m->topo_cache.valid(*m));
    };
    step(false, first);
    step(false, start);
    step(true, first);
    step(true, second);
    step(false, first);

    remesh(*m, log, float3(0.1f, -0.1f, 0.0f), 13u);
    const uint64_t other = m->topologyId();
    TASSERT(other != start && other != first && other != second);
    step(false, first);

    // An edit that the log did not see keeps the older ids invalid
    m->make_vertex(float3(3.0f, 0.0f, 0.0f));
    log.undo(m, nullptr);
    TASSERT(m->topologyId() != start && m->topologyId() != first);
    litestl::alloc::Delete(m);
  }
}

/** The modeling tools and the reorder of the layout are steps of their own. */
void testToolTopologyId()
{
  Mesh *m = makeTriGrid(9);
  auto *tree = litestl::alloc::New<spatial::SpatialTree>("undo reload tree", m);
  tree->leaf_limit = 32;
  tree->buildAll();
  MeshLog log;

  auto replay = [&](uint64_t before) {
    const uint64_t after = m->topologyId();
    TASSERT(after != before);
    log.undo(m, tree);
    TASSERT(m->topologyId() == before);
    log.redo(m, tree);
    TASSERT(m->topologyId() == after);
    log.undo(m, tree);
  };

  const uint64_t start = m->topologyId();
  log.reorderForLocality(tree);
  replay(start);

  m->f.select.set(0, true);
  Vector<float> normal;
  log.extrudeRegion(m, normal);
  replay(start);

  litestl::alloc::Delete(tree);
  litestl::alloc::Delete(m);
}

void setRun(Mesh &m, int v, int group, float weight)
{
  DeformWeight w{group, weight};
  ensureVertWeights(m, "weights").setRun(v, span<const DeformWeight>(&w, 1));
}

float weightOf(Mesh &m, int v, int group)
{
  return findVertWeights(m, "weights").weight(v, group);
}

int auditWeights(Mesh &m)
{
  Vector<WeightSlot> roots;
  findVertWeights(m, "weights").collectRoots(roots);
  return m.deformPool().auditRefcounts(span<const WeightSlot>(roots.data(), roots.size()));
}

/** The reloaded mesh has a new weight pool, while the log's rows name slots of the old. */
void testWeights()
{
  Mesh *m = makeTriGrid(5);
  const int wire = m->make_vertex(float3(2.0f, 0.0f, 0.0f));
  // The spare run takes a slot that the copy leaves out, so the slots do not line up
  setRun(*m, wire, 9, 0.75f);
  setRun(*m, wire, 7, 0.5f);
  setRun(*m, 0, 1, 0.25f);

  MeshLog *log = litestl::alloc::New<MeshLog>("undo reload log");
  log->setActiveMesh(m);

  // Step 1 kills a vertex, step 2 changes a weight on one that lives on
  log->beginStep(true);
  m->kill_vertex(wire, log->callbacks());
  log->endStep();
  log->beginStep(true);
  log->callbacks()->onVertChange(0);
  setRun(*m, 0, 2, 1.0f);
  log->endStep();

  reload(m);
  TASSERT(weightOf(*m, 0, 2) == 1.0f);
  log->undo(m, nullptr);
  TASSERT(weightOf(*m, 0, 1) == 0.25f);
  TASSERT(weightOf(*m, 0, 2) == 0.0f);
  log->undo(m, nullptr);
  TASSERT(weightOf(*m, wire, 7) == 0.5f);
  TASSERT(auditWeights(*m) == 0);

  reload(m);
  log->redo(m, nullptr);
  log->redo(m, nullptr);
  TASSERT(weightOf(*m, 0, 2) == 1.0f);
  log->undo(m, nullptr);
  TASSERT(weightOf(*m, 0, 1) == 0.25f);

  litestl::alloc::Delete(log);
  litestl::alloc::Delete(m);
}

/** An attribute removed before the reload can still be put back after it. */
void testDetachedAttr()
{
  Mesh *m = makeTriGrid(9);
  punchHoles(*m);
  AttrRef &ref = m->v.attrs.ensure(AttrType::FLOAT, "heat", true);
  AttrData<float> &heat = *ref.get_data<float>();
  for (int v : m->v) {
    heat[v] = float(v) * 0.5f;
  }

  const int stash = m->detachAttr(int(VERTEX), int(m->v.attrs.attrs.size()) - 1);
  TASSERT(stash >= 0);
  reload(m);
  TASSERT(!m->v.attrs.has(AttrType::FLOAT, "heat"));
  TASSERT(m->reattachAttr(stash) >= 0);

  AttrData<float> &back =
      *m->v.attrs.find_attribute(AttrType::FLOAT, "heat").get_data<float>();
  for (int v : m->v) {
    TASSERT(back[v] == float(v) * 0.5f);
  }

  // The entry stays, as reattached, so the ids of later ones do not move
  reload(m);
  TASSERT(m->attrStash.size() == 1);
  TASSERT(m->reattachAttr(stash) == -1);
  litestl::alloc::Delete(m);
}

/** Without the flag the blob is what a saved file holds: compact, and format version 6. */
void testSavedFormUnchanged()
{
  Mesh *m = makeTriGrid(9);
  punchHoles(*m);
  std::stringstream out(std::ios::in | std::ios::out | std::ios::binary);
  TASSERT(serial::writeMesh(*m, out));

  Mesh loaded;
  std::istringstream in(out.str(), std::ios::binary);
  TASSERT(serial::readMesh(loaded, in));
  TASSERT(loaded.v.count == m->v.count);
  for (int i = 0; i < loaded.v.count; i++) {
    TASSERT(!loaded.v.freemap[i]);
  }

  // The version follows the file header: 8 bytes of magic, the flags, 3 of file version
  uint32_t version = 0;
  const std::string bytes = out.str();
  std::memcpy(&version, bytes.data() + 12, sizeof(version));
  TASSERT(version == 6);
  litestl::alloc::Delete(m);
}

} // namespace

int main()
{
  setvbuf(stdout, nullptr, _IONBF, 0);

  testRemeshReplay();
  testCopyAllocatesAlike();
  testTopologyId();
  testToolTopologyId();
  testWeights();
  testDetachedAttr();
  testSavedFormUnchanged();

  return test_end();
}
