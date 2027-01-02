// M5 test: integer quantization (spiral elimination).
//
//  - Grid: a flat singularity-free disk — every cut translation is already ~0,
//    so quantization is trivially integral and every one-ring loop closes.
//  - Cylinder (uncapped tube): one homology loop carries a genuine non-integer
//    translation that quantization must snap; integrality + loop closure prove
//    the integer-grid map is valid.
//  - Torus: two homology loops, the hardest singularity-free case; both must
//    snap to integers and every one-ring must close (no spirals).
//  - Determinism: two identical tori quantize to identical diagnostics.
//  - Local-GS parity: the Q1 local Gauss-Seidel tier engages, converges, and
//    leaves every lock decision (per-edge integer translation) identical to the
//    direct path.
//  - Direct rounding: the Q4 one-shot strategy (round everything off the
//    seamless solve, zero greedy rounds) stays feasible on the clean fixtures,
//    and greedy never loses to it on fold count.
//  - Over-constrained fallback: a starved penalty ramp cannot reach integrality;
//    the pass must still return a valid (non-integer) result, not crash.
//  - Cone lattice: with QuantizeParams::cone_lattice every locked cone lands on
//    Z^2 and the map stays feasible; with the flag off the same fixture has a
//    cone off Z^2. A pillow (only K = 2 cones) leaves one cone unforced, two
//    runs agree, and DIRECT ignores the flag.
//  - Closure elimination: the per-fan rows telescope on the realized map, and
//    integers derived from random free unknowns close every row exactly.
//    Rounding under elimination closes every row exactly under GREEDY and
//    DIRECT, a forced split chain dislocates GREEDY but not elimination, and
//    an aborted build falls back to cone locks. Tier-1b moves free unknowns
//    under elimination without adding a fold or breaking a row.
//  - Fold repair keeps the grid: stiffening a folded patch never leaves the map
//    outside the tolerance when it started inside.
//  - Non-finite solve: a solution with a NaN is reported as unsolved and
//    infeasible, with finite statistics.
#include "test_util.h"

#include "litestl/math/vector.h"
#include "litestl/util/alloc.h"
#include "mesh/attribute_builtin.h"
#include "mesh/mesh.h"
#include "mesh/mesh_shapes.h"
#include "mesh/utils/triangulate.h"
#include "obj_load.h"
#include "remesh/field/cross_field.h"
#include "remesh/quantize/quantize_ilp.h"
#include "test_config.h"

#include <cmath>
#include <cstdio>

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

namespace {

remesh::QuantizeStats runQuantize(Mesh *m, float target, double tol = 1e-3)
{
  m->thawTopo();
  mesh::triangulateMesh(*m);
  remesh::CrossFieldParams p;
  remesh::computeCrossField(*m, p);
  remesh::QuantizeParams qp;
  qp.target_edge_length = target;
  qp.integer_tol = tol;
  return remesh::computeQuantization(*m, qp);
}

void testGridQuantize()
{
  Mesh *g = mesh::makeGrid(16, 16, 1.0f);
  g->thawTopo();
  mesh::triangulateMesh(*g);
  remesh::CrossFieldParams p;
  p.use_sharp_features = false;
  p.use_curvature = false;
  remesh::computeCrossField(*g, p);
  remesh::QuantizeParams qp;
  qp.target_edge_length = 0.1f;
  remesh::QuantizeStats st = remesh::computeQuantization(*g, qp);

  fprintf(stderr,
          "[grid] classes=%d cut=%d int_res=%.3e loop=%.3e min_jac=%.4f iters=%d "
          "solved=%d feasible=%d\n",
          st.num_classes,
          st.num_cut_edges,
          st.max_integer_residual,
          st.max_loop_closure,
          st.min_jacobian,
          st.iters,
          st.solved,
          st.feasible);
  TASSERT(st.solved);
  TASSERT(st.num_classes > 0);
  TASSERT(st.feasible);
  TASSERT(st.max_integer_residual < 1e-3);
  TASSERT(st.max_loop_closure < 1e-6); // integer loops close exactly
  litestl::alloc::Delete<Mesh>(g);
}

void testCylinderQuantize()
{
  Mesh *c = mesh::makeCylinder(32, 8, 0.5f, 2.0f, /*capped=*/false);
  remesh::QuantizeStats st = runQuantize(c, 0.15f);
  fprintf(stderr,
          "[cylinder] classes=%d cut=%d int_res=%.3e loop=%.3e min_jac=%.4f iters=%d "
          "solved=%d feasible=%d\n",
          st.num_classes,
          st.num_cut_edges,
          st.max_integer_residual,
          st.max_loop_closure,
          st.min_jacobian,
          st.iters,
          st.solved,
          st.feasible);
  TASSERT(st.solved);
  TASSERT(st.feasible);
  TASSERT(st.max_integer_residual < 1e-3);
  TASSERT(st.max_loop_closure < 1e-6);
  litestl::alloc::Delete<Mesh>(c);
}

void testTorusQuantize()
{
  Mesh *t = mesh::makeTorus(48, 32, 1.0f, 0.35f);
  remesh::QuantizeStats st = runQuantize(t, 0.1f);
  fprintf(stderr,
          "[torus] classes=%d cut=%d int_res=%.3e loop=%.3e min_jac=%.4f iters=%d "
          "solved=%d feasible=%d\n",
          st.num_classes,
          st.num_cut_edges,
          st.max_integer_residual,
          st.max_loop_closure,
          st.min_jacobian,
          st.iters,
          st.solved,
          st.feasible);
  TASSERT(st.solved);
  TASSERT(st.feasible);
  TASSERT(st.max_integer_residual < 1e-3);
  TASSERT(st.max_loop_closure < 1e-6);
  litestl::alloc::Delete<Mesh>(t);
}

void testDeterminism()
{
  Mesh *a = mesh::makeTorus(48, 32, 1.0f, 0.35f);
  Mesh *b = mesh::makeTorus(48, 32, 1.0f, 0.35f);
  remesh::QuantizeStats sa = runQuantize(a, 0.1f);
  remesh::QuantizeStats sb = runQuantize(b, 0.1f);
  fprintf(stderr,
          "[determinism] classes(a,b)=(%d,%d) int_res(a,b)=(%.3e,%.3e)\n",
          sa.num_classes,
          sb.num_classes,
          sa.max_integer_residual,
          sb.max_integer_residual);
  TASSERT(sa.num_classes == sb.num_classes);
  TASSERT(sa.num_cut_edges == sb.num_cut_edges);
  TASSERT(sa.feasible == sb.feasible);
  TASSERT(std::fabs(sa.max_integer_residual - sb.max_integer_residual) < 1e-12);
  TASSERT(std::fabs(sa.max_loop_closure - sb.max_loop_closure) < 1e-12);
  litestl::alloc::Delete<Mesh>(a);
  litestl::alloc::Delete<Mesh>(b);
}

void testLocalGsParity()
{
  // Q1 (plans/miq.md): the local Gauss-Seidel tier must engage, drain at least
  // once, and leave every lock decision identical to the direct path — the
  // per-edge integer translations are the decisions, so compare them all.
  Mesh *a = mesh::makeTorus(48, 32, 1.0f, 0.35f);
  Mesh *b = mesh::makeTorus(48, 32, 1.0f, 0.35f);
  auto run = [](Mesh *m, bool local_gs) {
    m->thawTopo();
    mesh::triangulateMesh(*m);
    remesh::CrossFieldParams p;
    remesh::computeCrossField(*m, p);
    remesh::QuantizeParams qp;
    qp.target_edge_length = 0.1f;
    qp.use_local_gs = local_gs;
    return remesh::computeQuantization(*m, qp);
  };
  remesh::QuantizeStats sg = run(a, true);
  remesh::QuantizeStats sd = run(b, false);
  fprintf(stderr,
          "[gs-parity] gs: rounds=%d converged=%d visits=%d touched_max=%d "
          "res=%.3e | direct: res=%.3e\n",
          sg.gs_rounds,
          sg.gs_converged,
          sg.gs_visits,
          sg.gs_touched_max,
          sg.max_integer_residual,
          sd.max_integer_residual);
  TASSERT(sg.solved && sd.solved);
  TASSERT(sg.feasible && sd.feasible);
  TASSERT(sg.gs_rounds > 0);    // the tier engaged
  TASSERT(sg.gs_converged > 0); // and drained within the cap at least once
  TASSERT(sd.gs_rounds == 0);   // the control really ran the direct path
  // Q2: converged GS rounds re-key only the touched sides; the direct path
  // (and every escalated round) re-keys everything.
  TASSERT(sg.resort_incr > 0);
  TASSERT(sd.resort_incr == 0);
  TASSERT(sd.resort_full > 0);
  BuiltinAttr<litestl::math::int2, ".remesh.e.translation_q", AttrFlag::TEMP> ta, tb;
  ta.ensure(a->e.attrs);
  tb.ensure(b->e.attrs);
  int diffs = 0;
  for (int e : a->e) {
    if (ta[e][0] != tb[e][0] || ta[e][1] != tb[e][1]) {
      diffs++;
    }
  }
  TASSERT(diffs == 0); // identical integer-grid decisions
  litestl::alloc::Delete<Mesh>(a);
  litestl::alloc::Delete<Mesh>(b);
}

void testDirectRounding()
{
  // Q4 (plans/miq.md): DIRECT locks every side at once off the initial seamless
  // solve (zero greedy rounds) and must still reach a feasible integer-grid map
  // on the clean fixtures; GREEDY is the quality default and must never lose to
  // the one-shot path on fold count.
  auto run = [](Mesh *m, float target, bool plain_field, remesh::RoundingStrategy strat) {
    m->thawTopo();
    mesh::triangulateMesh(*m);
    remesh::CrossFieldParams p;
    if (plain_field) {
      p.use_sharp_features = false;
      p.use_curvature = false;
    }
    remesh::computeCrossField(*m, p);
    remesh::QuantizeParams qp;
    qp.target_edge_length = target;
    qp.rounding = strat;
    return remesh::computeQuantization(*m, qp);
  };
  struct Fixture {
    const char *name;
    float target;
    bool plain_field;
    Mesh *mg, *md;
  };
  Fixture fixtures[] = {
      {"grid", 0.1f, true, mesh::makeGrid(16, 16, 1.0f), mesh::makeGrid(16, 16, 1.0f)},
      {"cylinder",
       0.15f,
       false,
       mesh::makeCylinder(32, 8, 0.5f, 2.0f, false),
       mesh::makeCylinder(32, 8, 0.5f, 2.0f, false)},
      {"torus",
       0.1f,
       false,
       mesh::makeTorus(48, 32, 1.0f, 0.35f),
       mesh::makeTorus(48, 32, 1.0f, 0.35f)},
  };
  for (Fixture &f : fixtures) {
    remesh::QuantizeStats sg =
        run(f.mg, f.target, f.plain_field, remesh::RoundingStrategy::GREEDY);
    remesh::QuantizeStats sd =
        run(f.md, f.target, f.plain_field, remesh::RoundingStrategy::DIRECT);
    fprintf(stderr,
            "[direct:%s] direct: iters=%d loop=%.3e folds=%d feasible=%d | "
            "greedy: iters=%d folds=%d feasible=%d\n",
            f.name,
            sd.iters,
            sd.max_loop_closure,
            sd.parametrization_folds,
            sd.feasible,
            sg.iters,
            sg.parametrization_folds,
            sg.feasible);
    // DIRECT really took the one-shot path and still produced a valid map.
    TASSERT(sd.solved);
    TASSERT(sd.iters == 0);
    TASSERT(sd.feasible);
    TASSERT(sd.max_integer_residual < 1e-3);
    TASSERT(sd.max_loop_closure < 1e-6);
    // The oracle: greedy must never be worse than direct.
    TASSERT(sg.solved && sg.feasible);
    TASSERT(sg.parametrization_folds <= sd.parametrization_folds);
    litestl::alloc::Delete<Mesh>(f.mg);
    litestl::alloc::Delete<Mesh>(f.md);
  }
}

void testOverConstrainedFallback()
{
  // Starve the penalty ramp (tiny max_lambda, few rounds): the solver cannot pull
  // the torus's genuine homology translations onto integers, so it must report
  // feasible=false yet still return a usable, finite, non-crashing result.
  Mesh *t = mesh::makeTorus(48, 32, 1.0f, 0.35f);
  t->thawTopo();
  mesh::triangulateMesh(*t);
  remesh::CrossFieldParams p;
  remesh::computeCrossField(*t, p);
  remesh::QuantizeParams qp;
  qp.target_edge_length = 0.1f;
  qp.max_lambda = 1e-3;
  remesh::QuantizeStats st = remesh::computeQuantization(*t, qp);
  fprintf(stderr,
          "[overconstrained] cut=%d int_res=%.3e loop=%.3e min_jac=%.4f solved=%d "
          "feasible=%d\n",
          st.num_cut_edges,
          st.max_integer_residual,
          st.max_loop_closure,
          st.min_jacobian,
          st.solved,
          st.feasible);
  TASSERT(st.solved);            // linear solves still succeed
  TASSERT(!st.feasible);         // integrality unreachable -> fallback path
  TASSERT(st.num_cut_edges > 0); // there were sides to quantize
  TASSERT(std::isfinite(st.max_integer_residual)); // valid, non-crashing result
  litestl::alloc::Delete<Mesh>(t);
}

/** Max distance from Z^2 over the corners of every vertex whose
 * .remesh.v.cone_lock equals `state` (1 locked, 2 unlocked), and how many such
 * vertices there are and how many sit off Z^2 by more than 1e-4. */
double coneLatticeDist(Mesh *m, short state, int &count, int &off)
{
  using litestl::math::float2;
  BuiltinAttr<float2, ".remesh.c.uv", AttrFlag::TEMP> uv;
  uv.ensure(m->c.attrs);
  BuiltinAttr<short, ".remesh.v.cone_lock", AttrFlag::TEMP> lock;
  lock.ensure(m->v.attrs);
  litestl::util::Vector<double> dist;
  dist.resize(int(m->v.capacity()));
  for (int i = 0; i < int(dist.size()); i++) {
    dist[i] = -1.0;
  }
  for (int f : m->f) {
    int c0 = m->l.c[m->f.l[f]], cc = c0;
    do {
      int v = m->c.v[cc];
      if (lock[v] == state) {
        float2 p = uv[cc];
        double d = std::fmax(std::fabs(p[0] - std::round(p[0])),
                             std::fabs(p[1] - std::round(p[1])));
        dist[v] = std::fmax(dist[v], d);
      }
      cc = m->c.next[cc];
    } while (cc != c0);
  }
  double r = 0.0;
  count = off = 0;
  for (int v : m->v) {
    if (dist[v] >= 0.0) {
      count++;
      off += dist[v] > 1e-4 ? 1 : 0;
      r = std::fmax(r, dist[v]);
    }
  }
  return r;
}

remesh::QuantizeStats runConeQuantize(Mesh *m,
                                      float target,
                                      bool coneLattice,
                                      bool plus2 = false,
                                      remesh::RoundingStrategy strat =
                                          remesh::RoundingStrategy::GREEDY,
                                      bool curvature = true)
{
  m->thawTopo();
  mesh::triangulateMesh(*m);
  remesh::CrossFieldParams p;
  p.use_curvature = curvature;
  remesh::computeCrossField(*m, p);
  remesh::QuantizeParams qp;
  qp.target_edge_length = target;
  qp.cone_lattice = coneLattice;
  qp.cone_lock_plus2 = plus2;
  qp.rounding = strat;
  return remesh::computeQuantization(*m, qp);
}

/** A pillow: two bulged sheets over the square [-1, 1]^2 sewn along their
 * border. Its cross field has four index +2 cones at the corners. */
Mesh *makePillow(int n, float h)
{
  using litestl::math::float3;
  using litestl::util::Vector;
  Mesh *m = litestl::alloc::New<Mesh>("Mesh Pillow");
  const int k = n + 1;
  Vector<int> top, bot;
  top.resize(k * k);
  bot.resize(k * k);
  for (int j = 0; j < k; j++) {
    for (int i = 0; i < k; i++) {
      float x = 2.0f * float(i) / float(n) - 1.0f, y = 2.0f * float(j) / float(n) - 1.0f;
      float b = h * (1.0f - x * x) * (1.0f - y * y);
      bool rim = i == 0 || j == 0 || i == n || j == n;
      top[j * k + i] = m->make_vertex(float3(x, y, b));
      bot[j * k + i] = rim ? top[j * k + i] : m->make_vertex(float3(x, y, -b));
    }
  }
  Vector<int> vs;
  for (int j = 0; j < n; j++) {
    for (int i = 0; i < n; i++) {
      int q[4] = {j * k + i, j * k + i + 1, (j + 1) * k + i + 1, (j + 1) * k + i};
      vs.clear();
      for (int c = 0; c < 4; c++) {
        vs.append(top[q[c]]);
      }
      m->make_face(vs);
      vs.clear();
      for (int c = 3; c >= 0; c--) {
        vs.append(bot[q[c]]);
      }
      m->make_face(vs);
    }
  }
  m->recalc_normals();
  return m;
}

void printCones(const char *name, const remesh::QuantizeStats &st, Mesh *m)
{
  int nl, offl, nu, offu;
  double dl = coneLatticeDist(m, 1, nl, offl);
  double du = coneLatticeDist(m, 2, nu, offu);
  fprintf(stderr,
          "[%s] lockset=%d locked=%d batches=%d unforced=%d coincident=%d "
          "shift=%.3f/%.3f cone_res=%.3e | locked %d (off %d, max %.3e) unlocked %d "
          "(off %d, max %.3e) | int_res=%.3e loop=%.3e folds=%d solved=%d feasible=%d\n",
          name,
          st.cones_lockset,
          st.cones_locked,
          st.cone_lock_batches,
          st.cone_lock_unforced,
          st.cone_lock_coincident,
          st.cone_shift_sum,
          st.cone_shift_max,
          st.max_cone_residual,
          nl,
          offl,
          dl,
          nu,
          offu,
          du,
          st.max_integer_residual,
          st.max_loop_closure,
          st.parametrization_folds,
          st.solved,
          st.feasible);
}

/** Cone locks put every lock-set cone of a UV sphere and of Simple.obj on Z^2;
 * the flag-off control shows each fixture has a cone off Z^2 to begin with. */
void testConeLattice()
{
  struct Fixture {
    const char *name;
    float target;
    Mesh *(*make)();
  };
  Fixture fixtures[] = {
      {"cone:sphere", 0.1f, []() { return mesh::makeUVSphere(24, 32, 1.0f); }},
      {"cone:simple",
       0.2f,
       []() -> Mesh * {
         char path[2048];
         std::snprintf(path, sizeof(path), "%s/Simple.obj", SCULPTCORE_ASSETS_DIR);
         return mesh::loadObj(path);
       }},
  };
  for (Fixture &f : fixtures) {
    Mesh *off = f.make();
    Mesh *on = f.make();
    if (!off || !on) {
      fprintf(stderr, "[%s] could not build the fixture\n", f.name);
      retval = 1;
      continue;
    }
    remesh::QuantizeStats so = runConeQuantize(off, f.target, false);
    remesh::QuantizeStats sn = runConeQuantize(on, f.target, true);
    printCones(f.name, so, off);
    printCones(f.name, sn, on);
    int nl, offl, nu, offu;
    coneLatticeDist(off, 2, nu, offu);
    TASSERT(so.cones_locked == 0 && nu == so.cones_lockset);
    TASSERT(offu > 0); // the control has a cone off Z^2
    double dl = coneLatticeDist(on, 1, nl, offl);
    TASSERT(sn.cones_locked > 0);
    TASSERT(nl == sn.cones_locked);
    TASSERT(dl <= 1e-4);
    TASSERT(sn.max_cone_residual < 1e-4);
    TASSERT(sn.solved && sn.feasible);
    TASSERT(sn.max_loop_closure < 1e-6);
    litestl::alloc::Delete<Mesh>(off);
    litestl::alloc::Delete<Mesh>(on);
  }
}

/** With a curvature-free field a pillow has only its four K = 2 corner cones,
 * so with cone_lock_plus2 its one closed component locks three and reports the
 * fourth as unforced. */
void testConeLatticePillow()
{
  Mesh *m = makePillow(16, 0.3f);
  remesh::QuantizeStats st = runConeQuantize(
      m, 0.1f, true, /*plus2=*/true, remesh::RoundingStrategy::GREEDY, /*curvature=*/false);
  printCones("cone:pillow", st, m);
  TASSERT(st.cones_lockset == 4);
  TASSERT(st.cone_lock_unforced == 1);
  TASSERT(st.cones_locked == st.cones_lockset - 1);
  TASSERT(st.solved && st.feasible);
  TASSERT(st.max_loop_closure < 1e-6);
  litestl::alloc::Delete<Mesh>(m);
}

/** Two cone-lattice runs on the same sphere agree on every count and
 * residual. */
void testConeLatticeDeterminism()
{
  Mesh *a = mesh::makeUVSphere(24, 32, 1.0f);
  Mesh *b = mesh::makeUVSphere(24, 32, 1.0f);
  remesh::QuantizeStats sa = runConeQuantize(a, 0.1f, true);
  remesh::QuantizeStats sb = runConeQuantize(b, 0.1f, true);
  TASSERT(sa.cones_locked == sb.cones_locked);
  TASSERT(sa.cone_lock_batches == sb.cone_lock_batches);
  TASSERT(sa.cone_lock_unforced == sb.cone_lock_unforced);
  TASSERT(sa.cone_lock_coincident == sb.cone_lock_coincident);
  TASSERT(sa.cone_shift_sum == sb.cone_shift_sum);
  TASSERT(sa.max_cone_residual == sb.max_cone_residual);
  TASSERT(sa.max_integer_residual == sb.max_integer_residual);
  TASSERT(sa.max_loop_closure == sb.max_loop_closure);
  TASSERT(sa.parametrization_folds == sb.parametrization_folds);
  TASSERT(sa.feasible == sb.feasible);
  litestl::alloc::Delete<Mesh>(a);
  litestl::alloc::Delete<Mesh>(b);
}

/** Cone locks apply to GREEDY only: DIRECT on the sphere gives the same map
 * with the flag on as with it off. */
void testConeLatticeDirect()
{
  Mesh *a = mesh::makeUVSphere(24, 32, 1.0f);
  Mesh *b = mesh::makeUVSphere(24, 32, 1.0f);
  auto direct = remesh::RoundingStrategy::DIRECT;
  remesh::QuantizeStats so = runConeQuantize(a, 0.1f, false, false, direct);
  remesh::QuantizeStats sn = runConeQuantize(b, 0.1f, true, false, direct);
  printCones("cone:direct-off", so, a);
  printCones("cone:direct-on", sn, b);
  TASSERT(sn.cones_locked == 0);
  TASSERT(so.max_integer_residual == sn.max_integer_residual);
  TASSERT(so.max_loop_closure == sn.max_loop_closure);
  TASSERT(so.parametrization_folds == sn.parametrization_folds);
  TASSERT(so.feasible == sn.feasible);
  BuiltinAttr<litestl::math::int2, ".remesh.e.translation_q", AttrFlag::TEMP> ta, tb;
  ta.ensure(a->e.attrs);
  tb.ensure(b->e.attrs);
  int diffs = 0;
  for (int e : a->e) {
    if (ta[e][0] != tb[e][0] || ta[e][1] != tb[e][1]) {
      diffs++;
    }
  }
  TASSERT(diffs == 0);
  litestl::alloc::Delete<Mesh>(a);
  litestl::alloc::Delete<Mesh>(b);
}

/** Runs quantize with the elimination self-test on and prints its counters. */
struct ElimRun {
  bool eliminate = false;
  remesh::RoundingStrategy strat = remesh::RoundingStrategy::GREEDY;
  bool splitChain = false;
  bool abort = false;
  double maxLambda = -1.0;
  bool localGs = true;
  int seamRelaxIters = -1;
};

remesh::QuantizeStats runElim(
    const char *name, Mesh *m, float target, bool plus2, bool curvature, ElimRun opt = {})
{
  m->thawTopo();
  mesh::triangulateMesh(*m);
  remesh::CrossFieldParams p;
  p.use_curvature = curvature;
  remesh::computeCrossField(*m, p);
  remesh::QuantizeParams qp;
  qp.target_edge_length = target;
  qp.cone_lock_plus2 = plus2;
  qp.elim_selftest = 8;
  qp.eliminate = opt.eliminate;
  qp.rounding = opt.strat;
  qp.test_split_chain = opt.splitChain;
  qp.test_elim_abort = opt.abort;
  qp.use_local_gs = opt.localGs;
  if (opt.seamRelaxIters >= 0) {
    qp.seam_relax_iters = opt.seamRelaxIters;
  }
  if (opt.maxLambda > 0.0) {
    qp.max_lambda = opt.maxLambda;
  }
  remesh::QuantizeStats st = remesh::computeQuantization(*m, qp);
  fprintf(stderr,
          "[%s] rows=%d rowless open=%d mis=%d multi=%d unlocked=%d pinned=%d "
          "branches=%d zero=%d "
          "junctions=%d free_cones=%d free_branches=%d relations=%d dependent=%d div=%d "
          "row_check=%.3e violated=%d cone_viol=%d exact=%d aborted=%d selftest_fail=%d "
          "lockset=%d locked=%d folds=%d tier1b=%d/%d solve_check=%.3e "
          "derived_gap_max=%.3f pivot_gap_max=%.3f "
          "int_res=%.3e loop=%.3e solved=%d feasible=%d gs=%d updowns=%d refactors=%d\n",
          name,
          st.elim_rows,
          st.elim_rowless_open,
          st.elim_rowless_misoriented,
          st.elim_rowless_multifan,
          st.elim_rowless_unlocked,
          st.elim_pinned,
          st.elim_branches,
          st.elim_branches_zero,
          st.elim_junctions,
          st.elim_free_cones,
          st.elim_free_branches,
          st.elim_root_relations,
          st.elim_root_dependent,
          st.elim_root_div_max,
          st.elim_row_check,
          st.closure_rows_violated,
          st.cone_row_violations,
          int(st.elim_closure_exact),
          int(st.elim_aborted),
          st.elim_selftest_failures,
          st.cones_lockset,
          st.cones_locked,
          st.parametrization_folds,
          st.tier1b_accepts,
          st.tier1b_probes,
          st.elim_solve_check,
          st.elim_derived_gap_max,
          st.elim_pivot_gap_max,
          st.max_integer_residual,
          st.max_loop_closure,
          int(st.solved),
          int(st.feasible),
          st.gs_rounds,
          st.updowns,
          st.full_refactors);
  return st;
}

/** The closure rows telescope on any realized map, and random free unknowns
 * derive integers that close every row exactly. The disk has no free branch,
 * the uncapped cylinder one (its two boundary loops share the virtual root),
 * the torus two with a dependent root relation, and the pillow's relation over
 * four 180-degree cones is divided by (1 + i)^2. One sphere pole holds the
 * gauge pin and the other is outside the lock set, so the sphere's rows hang
 * off the virtual root and it has no relation. */
void testElimination()
{
  struct Fixture {
    const char *name;
    float target;
    bool plus2, curvature;
    Mesh *(*make)();
    int freeBranches, relations, dependent, divMax;
  };
  Fixture fixtures[] = {
      {"elim:grid",
       0.1f,
       false,
       false,
       []() { return mesh::makeGrid(16, 16, 1.0f); },
       0,
       0,
       0,
       0},
      {"elim:cylinder",
       0.15f,
       false,
       true,
       []() { return mesh::makeCylinder(32, 8, 0.5f, 2.0f, /*capped=*/false); },
       1,
       0,
       0,
       0},
      {"elim:torus",
       0.1f,
       false,
       true,
       []() { return mesh::makeTorus(48, 32, 1.0f, 0.35f); },
       2,
       1,
       1,
       0},
      {"elim:sphere",
       0.1f,
       false,
       true,
       []() { return mesh::makeUVSphere(24, 32, 1.0f); },
       0,
       0,
       0,
       0},
      {"elim:pillow",
       0.1f,
       true,
       false,
       []() { return makePillow(16, 0.3f); },
       0,
       1,
       0,
       2},
  };
  for (Fixture &f : fixtures) {
    Mesh *m = f.make();
    remesh::QuantizeStats st = runElim(f.name, m, f.target, f.plus2, f.curvature);
    TASSERT(!st.elim_aborted);
    TASSERT(st.elim_rows > 0);
    TASSERT(st.elim_row_check < 1e-8);
    TASSERT(st.elim_selftest_failures == 0);
    if (f.freeBranches == 2) {
      TASSERT(st.cones_lockset == 0); // the torus field has no cone
    }
    TASSERT(st.elim_free_branches == f.freeBranches);
    TASSERT(st.elim_root_relations == f.relations);
    TASSERT(st.elim_root_dependent == f.dependent);
    TASSERT(st.elim_root_div_max == f.divMax);
    TASSERT(st.closure_rows_violated == 0);
    litestl::alloc::Delete<Mesh>(m);
  }
}

/** An elimination that fails its build falls back to GREEDY with cone locks
 * and reports the abort. */
void testElimAbort()
{
  Mesh *m = mesh::makeUVSphere(24, 32, 1.0f);
  ElimRun opt;
  opt.eliminate = true;
  opt.abort = true;
  remesh::QuantizeStats st = runElim("elim:abort", m, 0.1f, false, true, opt);
  TASSERT(st.elim_aborted);
  TASSERT(st.cones_locked > 0);
  TASSERT(st.solved && st.feasible);
  TASSERT(st.max_loop_closure < 1e-6);
  litestl::alloc::Delete<Mesh>(m);
}

/** Under elimination both rounding strategies round every free cone and pick
 * integers that close every row exactly, and the incremental solves agree
 * with a refactor. GREEDY reaches them; DIRECT, which rounds every free
 * unknown at once off the seamless solve, need not. All four pillow cones
 * land on Z^2. */
void testElimRounding()
{
  struct Fixture {
    const char *name;
    float target;
    bool plus2, curvature;
    Mesh *(*make)();
  };
  Fixture fixtures[] = {
      {"elim-round:grid",
       0.1f,
       false,
       false,
       []() { return mesh::makeGrid(16, 16, 1.0f); }},
      {"elim-round:cylinder",
       0.15f,
       false,
       true,
       []() { return mesh::makeCylinder(32, 8, 0.5f, 2.0f, /*capped=*/false); }},
      {"elim-round:torus",
       0.1f,
       false,
       true,
       []() { return mesh::makeTorus(48, 32, 1.0f, 0.35f); }},
      {"elim-round:sphere",
       0.1f,
       false,
       true,
       []() { return mesh::makeUVSphere(24, 32, 1.0f); }},
      {"elim-round:pillow", 0.1f, true, false, []() { return makePillow(16, 0.3f); }},
  };
  for (Fixture &f : fixtures) {
    // GREEDY on the local-GS tier, GREEDY on the direct updown path, DIRECT.
    for (int k = 0; k < 3; k++) {
      ElimRun opt;
      opt.eliminate = true;
      opt.localGs = k == 0;
      opt.strat =
          k < 2 ? remesh::RoundingStrategy::GREEDY : remesh::RoundingStrategy::DIRECT;
      Mesh *m = f.make();
      remesh::QuantizeStats st = runElim(f.name, m, f.target, f.plus2, f.curvature, opt);
      TASSERT(!st.elim_aborted);
      TASSERT(st.solved);
      TASSERT(st.elim_closure_exact);
      // Every free cone rounds; a pinned one is on Z^2 through the pin.
      TASSERT(st.cones_locked >= st.elim_free_cones);
      TASSERT(st.cones_locked <= st.elim_free_cones + st.elim_pinned);
      // Updown on the 1e6-penalty system drifts by ~1e-6; a lock missing from
      // the incremental path would move x by a rounding shift (0.1-0.5).
      TASSERT(st.elim_solve_check < 1e-4);
      if (f.plus2) {
        TASSERT(st.cones_locked == 4);
      }
      if (k < 2) {
        TASSERT(st.feasible);
        TASSERT(st.max_loop_closure < 1e-6);
        int nl, offl;
        coneLatticeDist(m, 1, nl, offl);
        TASSERT(nl == st.cones_locked && offl == 0);
      }
      litestl::alloc::Delete<Mesh>(m);
    }
  }
}

/** Two elimination runs on the same sphere make the same integer decisions. */
void testElimDeterminism()
{
  Mesh *a = mesh::makeUVSphere(24, 32, 1.0f);
  Mesh *b = mesh::makeUVSphere(24, 32, 1.0f);
  ElimRun opt;
  opt.eliminate = true;
  remesh::QuantizeStats sa = runElim("elim-det:a", a, 0.1f, false, true, opt);
  remesh::QuantizeStats sb = runElim("elim-det:b", b, 0.1f, false, true, opt);
  TASSERT(sa.iters == sb.iters);
  TASSERT(sa.cones_locked == sb.cones_locked);
  TASSERT(sa.cone_shift_sum == sb.cone_shift_sum);
  TASSERT(sa.max_integer_residual == sb.max_integer_residual);
  TASSERT(sa.parametrization_folds == sb.parametrization_folds);
  BuiltinAttr<litestl::math::int2, ".remesh.e.translation_q", AttrFlag::TEMP> ta, tb;
  ta.ensure(a->e.attrs);
  tb.ensure(b->e.attrs);
  int diffs = 0;
  for (int e : a->e) {
    if (ta[e][0] != tb[e][0] || ta[e][1] != tb[e][1]) {
      diffs++;
    }
  }
  TASSERT(diffs == 0);
  litestl::alloc::Delete<Mesh>(a);
  litestl::alloc::Delete<Mesh>(b);
}

/** With a starved penalty ramp the map misses integrality under elimination
 * too, but its integer targets still close every row. */
void testElimOverConstrained()
{
  Mesh *t = mesh::makeTorus(48, 32, 1.0f, 0.35f);
  ElimRun opt;
  opt.eliminate = true;
  opt.maxLambda = 1e-3;
  remesh::QuantizeStats st = runElim("elim:overconstrained", t, 0.1f, false, true, opt);
  TASSERT(st.solved);
  TASSERT(!st.feasible);
  TASSERT(std::isfinite(st.max_integer_residual));
  TASSERT(st.elim_closure_exact);
  litestl::alloc::Delete<Mesh>(t);
}

/** GREEDY forced to round two sides of one branch to integers that disagree
 * leaves a dislocation; elimination rounds the branch as one unknown. */
void testElimSplitChain()
{
  Mesh *a = mesh::makeUVSphere(24, 32, 1.0f);
  Mesh *b = mesh::makeUVSphere(24, 32, 1.0f);
  ElimRun greedy;
  greedy.splitChain = true;
  ElimRun elim;
  elim.eliminate = true;
  elim.splitChain = true;
  remesh::QuantizeStats sg = runElim("elim-split:greedy", a, 0.1f, false, true, greedy);
  remesh::QuantizeStats se = runElim("elim-split:elim", b, 0.1f, false, true, elim);
  TASSERT(sg.closure_rows_violated > 0);
  TASSERT(!sg.elim_closure_exact);
  TASSERT(se.elim_closure_exact);
  TASSERT(se.closure_rows_violated == 0);
  litestl::alloc::Delete<Mesh>(a);
  litestl::alloc::Delete<Mesh>(b);
}

/** Displaces every vertex radially by a deterministic hash in [-amp, amp]. */
void addRadialNoise(Mesh *m, float amp)
{
  for (int v : m->v) {
    uint32_t h = uint32_t(v) * 2654435761u;
    h ^= h >> 15;
    h *= 2246822519u;
    h ^= h >> 13;
    float t = float(h & 0xffff) / 65535.0f * 2.0f - 1.0f;
    litestl::math::float3 p = m->v.co[v];
    float len = p.length();
    if (len > 0.0f) {
      float k = 1.0f + amp * t / len;
      m->v.co[v] = litestl::math::float3(p[0] * k, p[1] * k, p[2] * k);
    }
  }
  m->recalc_normals();
}

/** Tier-1b under elimination moves free unknowns: on a noisy sphere it probes,
 * never adds a fold, and leaves every row closed. */
void testElimTier1b()
{
  Mesh *a = mesh::makeUVSphere(36, 48, 2.0f);
  Mesh *b = mesh::makeUVSphere(36, 48, 2.0f);
  addRadialNoise(a, 0.02f);
  addRadialNoise(b, 0.02f);
  ElimRun off;
  off.eliminate = true;
  off.seamRelaxIters = 0;
  ElimRun on;
  on.eliminate = true;
  remesh::QuantizeStats so = runElim("elim-1b:off", a, 0.1f, false, true, off);
  remesh::QuantizeStats sn = runElim("elim-1b:on", b, 0.1f, false, true, on);
  TASSERT(so.tier1b_probes == 0);
  TASSERT(sn.tier1b_probes > 0);
  TASSERT(sn.parametrization_folds <= so.parametrization_folds);
  if (sn.tier1b_accepts > 0) {
    TASSERT(sn.parametrization_folds < so.parametrization_folds);
  }
  TASSERT(sn.elim_closure_exact);
  TASSERT(sn.feasible == so.feasible);
  litestl::alloc::Delete<Mesh>(a);
  litestl::alloc::Delete<Mesh>(b);
}

/** Stiffening pulls against the lock penalties, so it loosens the grid. On this
 * sphere repair reaches fewer folds at a residual of 4e-5, from 5e-6 before it. With
 * a tolerance between the two that result must be rejected, and with the
 * default tolerance repair must still remove folds. */
void testRepairKeepsGrid()
{
  auto run = [](bool lattice, double tol, int injIters) {
    Mesh *m = mesh::makeUVSphere(24, 32, 2.0f);
    addRadialNoise(m, 0.02f);
    m->thawTopo();
    mesh::triangulateMesh(*m);
    remesh::CrossFieldParams p;
    p.use_curvature = true;
    remesh::computeCrossField(*m, p);
    remesh::QuantizeParams qp;
    qp.target_edge_length = 0.05f;
    qp.cone_lattice = lattice;
    qp.integer_tol = tol;
    qp.inj_iters = injIters;
    qp.local_untangle_iters = 0;
    remesh::QuantizeStats st = remesh::computeQuantization(*m, qp);
    fprintf(
        stderr,
        "[repair] lattice=%d tol=%g iters=%d res=%.3e cone=%.3e folds=%d feasible=%d\n",
        int(lattice),
        tol,
        injIters,
        st.max_integer_residual,
        st.max_cone_residual,
        st.parametrization_folds,
        int(st.feasible));
    litestl::alloc::Delete<Mesh>(m);
    return st;
  };
  for (bool lattice : {false, true}) {
    for (double tol : {1e-5, 1e-4}) {
      remesh::QuantizeStats before = run(lattice, tol, 0);
      remesh::QuantizeStats after = run(lattice, tol, 25);
      TASSERT(before.feasible);
      TASSERT(after.feasible);
      TASSERT(after.parametrization_folds <= before.parametrization_folds);
      if (tol == 1e-4) {
        TASSERT(after.parametrization_folds < before.parametrization_folds);
      }
    }
  }
}

/** A NaN position at one vertex makes the solution NaN. The quantizer has to stop
 * and say so. Comparisons with NaN are false, so its checks pass by default. */
void testNonFiniteSolve()
{
  for (bool lattice : {false, true}) {
    Mesh *m = mesh::makeUVSphere(12, 16, 1.0f);
    m->thawTopo();
    mesh::triangulateMesh(*m);
    remesh::CrossFieldParams p;
    remesh::computeCrossField(*m, p);
    for (int v : m->v) {
      m->v.co[v] = litestl::math::float3(std::nanf(""), 0.0f, 0.0f);
      break;
    }
    remesh::QuantizeParams qp;
    qp.target_edge_length = 0.2f;
    qp.cone_lattice = lattice;
    remesh::QuantizeStats st = remesh::computeQuantization(*m, qp);
    fprintf(stderr,
            "[non-finite] lattice=%d solved=%d feasible=%d folds=%d min_jac=%g res=%g\n",
            int(lattice),
            int(st.solved),
            int(st.feasible),
            st.parametrization_folds,
            st.min_jacobian,
            st.max_integer_residual);
    TASSERT(!st.solved);
    TASSERT(!st.feasible);
    TASSERT(std::isfinite(st.min_jacobian));
    TASSERT(std::isfinite(st.max_integer_residual));
    litestl::alloc::Delete<Mesh>(m);
  }
}

} // namespace

int main()
{
  testGridQuantize();
  testCylinderQuantize();
  testTorusQuantize();
  testDeterminism();
  testLocalGsParity();
  testDirectRounding();
  testOverConstrainedFallback();
  testConeLattice();
  testConeLatticePillow();
  testConeLatticeDeterminism();
  testConeLatticeDirect();
  testElimination();
  testElimAbort();
  testElimRounding();
  testElimDeterminism();
  testElimOverConstrained();
  testElimSplitChain();
  testElimTier1b();
  testRepairKeepsGrid();
  testNonFiniteSolve();
  return retval;
}
