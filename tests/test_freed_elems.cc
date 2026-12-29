// Mesh helpers on a mesh whose low element numbers were freed, as dynamic
// topology leaves it: live numbers then run past the live count.
#include "test_util.h"

#include "mesh/attribute.h"
#include "mesh/boundary.h"
#include "mesh/mesh.h"
#include "mesh/mesh_path.h"
#include "mesh/uvgen.h"

#include <cmath>
#include <cstdio>
#include <span>

test_init;

using namespace sculptcore::mesh;
using namespace litestl::math;
using litestl::util::Vector;
namespace bnd = sculptcore::mesh::boundary;

static constexpr int SIDE = 8;
static constexpr int CUT_ROWS = 2;
static constexpr int LIVE_FACES = SIDE * (SIDE - CUT_ROWS);

// A flat grid of quads with its first rows removed; rows were made in order, so
// the freed numbers are the low ones
static void buildCutGrid(Mesh &m)
{
  const int w = SIDE + 1;
  for (int y = 0; y < w; y++) {
    for (int x = 0; x < w; x++) {
      m.make_vertex(float3(float(x), float(y), 0.0f));
    }
  }
  for (int y = 0; y < SIDE; y++) {
    for (int x = 0; x < SIDE; x++) {
      int vs[4] = {y * w + x, y * w + x + 1, (y + 1) * w + x + 1, (y + 1) * w + x};
      for (int i = 0; i < 4; i++) {
        if (m.find_edge(vs[i], vs[(i + 1) % 4]) == ELEM_NONE) {
          m.make_edge(vs[i], vs[(i + 1) % 4]);
        }
      }
      m.make_face(std::span<int>(vs, 4));
    }
  }

  for (int f = 0; f < CUT_ROWS * SIDE; f++) {
    m.kill_face(f);
  }
  Vector<int> edges;
  for (int e : m.e) {
    if (m.v.co[m.e.vs[e][0]][1] < CUT_ROWS || m.v.co[m.e.vs[e][1]][1] < CUT_ROWS) {
      edges.append(e);
    }
  }
  for (int e : edges) {
    m.kill_edge(e);
  }
  for (int v = 0; v < CUT_ROWS * w; v++) {
    m.kill_vertex(v);
  }
}

static int lastOf(ElemData &ed)
{
  int last = ELEM_NONE;
  for (int i : ed) {
    last = i;
  }
  return last;
}

static int firstOf(ElemData &ed)
{
  return *ed.begin();
}

static bool near(float a, float b)
{
  return std::abs(a - b) < 1e-4f;
}

// Every live face keeps the same nonzero UV area, inside the unit square
static bool uvsAreEven(Mesh &m, const char *name)
{
  if (!m.c.attrs.has(AttrType::FLOAT2, name)) {
    return false;
  }
  auto *uv = m.c.attrs.find_attribute(AttrType::FLOAT2, name).get_data<float2>();
  float want = 0.0f;
  for (int f : m.f) {
    float area = 0.0f;
    int c0 = m.l.c[m.f.l[f]], c = c0;
    do {
      float2 a = (*uv)[c], b = (*uv)[m.c.next[c]];
      if (!(a[0] > -1e-4f && a[0] < 1.0001f && a[1] > -1e-4f && a[1] < 1.0001f)) {
        return false;
      }
      area += 0.5f * (a[0] * b[1] - b[0] * a[1]);
      c = m.c.next[c];
    } while (c != c0);
    area = std::abs(area);
    if (want == 0.0f) {
      want = area;
    }
    if (!(area > 1e-5f) || std::abs(area - want) > want * 0.01f) {
      return false;
    }
  }
  return true;
}

int main()
{
  {
    Mesh m;
    buildCutGrid(m);
    test_assert(m.f.count == LIVE_FACES);
    test_assert(lastOf(m.v) >= m.v.count);
    test_assert(lastOf(m.e) >= m.e.count);
    test_assert(lastOf(m.c) >= m.c.count);
    test_assert(lastOf(m.f) >= m.f.count);

    float3 mn, mx;
    m.calcAABB(&mn, &mx);
    test_assert(near(mn[1], CUT_ROWS) && near(mx[1], SIDE) && near(mx[0], SIDE));
  }
  {
    // One chart, then one chart per face
    Mesh m;
    buildCutGrid(m);
    int charts = generateUVFromSeams(&m, "uv");
    fprintf(stderr, "no-seam charts=%d\n", charts);
    test_assert(charts == 1);
    test_assert(uvsAreEven(m, "uv"));

    m.markAllSeams();
    for (int e : m.e) {
      test_assert(bnd::edgeFlag(&m, bnd::EDGE_SEAM, e));
    }
    charts = generateUVFromSeams(&m, "uv2");
    fprintf(stderr, "all-seam charts=%d\n", charts);
    test_assert(charts == LIVE_FACES);
    test_assert(uvsAreEven(m, "uv2"));
  }
  {
    // Marking a path from corner to corner of what is left
    Mesh m;
    buildCutGrid(m);
    const int a = firstOf(m.v), b = lastOf(m.v);
    const int steps = SIDE + (SIDE - CUT_ROWS);
    Vector<int> path;
    test_assert(shortestEdgePath(&m, a, b, path));
    test_assert(int(path.size()) == steps + 1);
    test_assert(!shortestEdgePath(&m, 0, b, path));
    test_assert(m.markEdgePath(a, b, 0, 1) == steps);

    Vector<int> idx;
    Vector<float> co;
    m.featureVerts(0, idx, co);
    test_assert(int(idx.size()) == steps + 1);
  }
  {
    // Vertex colors
    Mesh m;
    buildCutGrid(m);
    m.addAttr(1, int(AttrType::FLOAT4), int(AttrUse::COLOR));
    m.fillVertexColorFromPosition();
    Vector<float> out;
    m.vertexColor(firstOf(m.v), out);
    test_assert(near(out[0], 0.0f) && near(out[1], 0.0f));
    m.vertexColor(lastOf(m.v), out);
    test_assert(near(out[0], 1.0f) && near(out[1], 1.0f) && near(out[2], 0.0f));
    m.vertexColor(0, out);
    test_assert(near(out[0], 1.0f) && near(out[1], 1.0f) && near(out[2], 1.0f));
  }
  {
    // Face groups
    Mesh m;
    buildCutGrid(m);
    const int last = lastOf(m.f);
    m.default_group_id = 1;
    m.ensureFaceGroups();
    auto *data = m.f.attrs.find_attribute(AttrType::INT, "group").get_data<int>();
    (*data)[last] = 7;
    test_assert(m.maxFaceGroup() == 7);
    test_assert(m.newFaceGroupId() == 8);
    test_assert(m.faceGroup(last) == 7);
    test_assert(m.faceGroup(0) == 0);

    Vector<int> faces;
    m.facesInGroup(7, faces);
    test_assert(faces.size() == 1 && faces[0] == last);
    faces.clear();
    m.facesInGroup(1, faces);
    test_assert(int(faces.size()) == LIVE_FACES - 1);
  }
  {
    // Material slots
    Mesh m;
    buildCutGrid(m);
    const int last = lastOf(m.f);
    Vector<int> faces, slots;
    m.facesWithMaterial(0, faces);
    test_assert(int(faces.size()) == LIVE_FACES && faces[faces.size() - 1] == last);

    faces.clear();
    faces.append(last);
    m.setFacesMaterial(faces, 3);
    test_assert(m.faceMaterial(last) == 3);
    test_assert(m.maxFaceMaterial() == 3);
    m.facesMaterialSlots(faces, slots);
    test_assert(slots.size() == 1 && slots[0] == 3);

    faces.clear();
    m.facesWithMaterial(3, faces);
    test_assert(faces.size() == 1 && faces[0] == last);
    faces.clear();
    m.facesWithMaterial(0, faces);
    test_assert(int(faces.size()) == LIVE_FACES - 1);
  }
  return test_end();
}
