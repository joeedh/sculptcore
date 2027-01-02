/** System assembly, factorization and solves for computeQuantization: slot-map
 * recording, full and value-only assembly, the local Gauss-Seidel tier, and the
 * WASM (Eigen SimplicialLLT) and native (CHOLMOD) factor maintenance. */

#include "remesh/quantize/quantize_ilp_internal.h"

#include "litestl/util/vector.h"

#include "eigen/include/eigen5/Eigen/Sparse"
#include "eigen/include/eigen5/Eigen/SparseCholesky"

#ifndef WASM
#include <eigen/include/eigen5/Eigen/CholmodSupport>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <vector>

namespace sculptcore::remesh::quantize_internal {

namespace {

// Hessian of lam * || sum_i C[i] x_{cls[i]} - d ||^2: block (i,j) is C[i]^T C[j].
void addQuadPenalty(std::vector<Eigen::Triplet<double>> &trips,
                    int n,
                    const int *cls,
                    const M2 *C,
                    double lam)
{
  for (int i = 0; i < n; i++) {
    for (int j = 0; j < n; j++) {
      addBlock(trips, cls[i], cls[j], mul(transp(C[i]), C[j]), lam);
    }
  }
}
// The matching RHS term: lam * C[i]^T d per i.
void rhsQuadPenalty(Eigen::VectorXd &rhs,
                    int n,
                    const int *cls,
                    const M2 *C,
                    double dx,
                    double dy,
                    double lam)
{
  for (int i = 0; i < n; i++) {
    double rx, ry;
    mv(transp(C[i]), dx, dy, rx, ry);
    rhs[2 * cls[i] + 0] += lam * rx;
    rhs[2 * cls[i] + 1] += lam * ry;
  }
}
} // namespace

int QuantizeSolver::slotOf(int row, int col)
{
  const int *Ap = Acur.outerIndexPtr();
  const int *Ai = Acur.innerIndexPtr();
  const int *b = Ai + Ap[col];
  const int *e = Ai + Ap[col + 1];
  return int(std::lower_bound(b, e, row) - Ai);
}

void QuantizeSolver::recordSlots()
{
  const int nb = int(baseTripsW.size());
  baseSlotU.resize(nb);
  baseSlotV.resize(nb);
  for (int i = 0; i < nb; i++) {
    int r = baseTripsW[i].row(), c = baseTripsW[i].col();
    baseSlotU[i] = slotOf(2 * r + 0, 2 * c + 0);
    baseSlotV[i] = slotOf(2 * r + 1, 2 * c + 1);
  }
  pinSlots.resize(int(sys.pinClass.size()) * 2);
  for (int i = 0; i < int(sys.pinClass.size()); i++) {
    int c = sys.pinClass[i];
    pinSlots[2 * i + 0] = slotOf(2 * c + 0, 2 * c + 0);
    pinSlots[2 * i + 1] = slotOf(2 * c + 1, 2 * c + 1);
  }
  diagSlots.resize(N);
  for (int c = 0; c < N; c++) {
    diagSlots[c] = slotOf(c, c);
  }
  seamSlots.resize(64 * S);
  seamUnit.resize(64 * S);
  fixSlots.resize(32 * S);
  fixUnit.resize(32 * S);
  for (int s = 0; s < S; s++) {
    M2 A = Aop[s], B = Bop[s];
    int seamCls[4] = {g.clb[s], g.clb2[s], g.cla[s], g.cla2[s]};
    M2 seamC[4] = {B, negM(B), negM(A), A};
    int k = 64 * s;
    for (int i = 0; i < 4; i++) {
      for (int j = 0; j < 4; j++) {
        M2 mb = mul(transp(seamC[i]), seamC[j]);
        int rcl = seamCls[i], ccl = seamCls[j];
        seamSlots[k] = slotOf(2 * rcl + 0, 2 * ccl + 0);
        seamUnit[k++] = mb.a;
        seamSlots[k] = slotOf(2 * rcl + 0, 2 * ccl + 1);
        seamUnit[k++] = mb.b;
        seamSlots[k] = slotOf(2 * rcl + 1, 2 * ccl + 0);
        seamUnit[k++] = mb.c;
        seamSlots[k] = slotOf(2 * rcl + 1, 2 * ccl + 1);
        seamUnit[k++] = mb.d;
      }
    }
    int pcls[2][2] = {{g.clb[s], g.cla[s]}, {g.clb2[s], g.cla2[s]}};
    M2 pc[2] = {B, negM(A)};
    k = 32 * s;
    for (int p = 0; p < 2; p++) {
      for (int i = 0; i < 2; i++) {
        for (int j = 0; j < 2; j++) {
          M2 mb = mul(transp(pc[i]), pc[j]);
          int rcl = pcls[p][i], ccl = pcls[p][j];
          fixSlots[k] = slotOf(2 * rcl + 0, 2 * ccl + 0);
          fixUnit[k++] = mb.a;
          fixSlots[k] = slotOf(2 * rcl + 0, 2 * ccl + 1);
          fixUnit[k++] = mb.b;
          fixSlots[k] = slotOf(2 * rcl + 1, 2 * ccl + 0);
          fixUnit[k++] = mb.c;
          fixSlots[k] = slotOf(2 * rcl + 1, 2 * ccl + 1);
          fixUnit[k++] = mb.d;
        }
      }
    }
  }
  patternReady = true;
}

// bcur = base field RHS + each side's seam/fix penalty RHS, in assemble()'s
// historical accumulation order (the seam term contributes exact zeros).
void QuantizeSolver::assembleBcur()
{
  bcur = Eigen::VectorXd::Zero(N);
  for (int i = 0; i < M; i++) {
    bcur[2 * i + 0] = baseBu[i];
    bcur[2 * i + 1] = baseBv[i];
  }
  for (int s = 0; s < S; s++) {
    M2 A = Aop[s], B = Bop[s];
    int seamCls[4] = {g.clb[s], g.clb2[s], g.cla[s], g.cla2[s]};
    M2 seamC[4] = {B, negM(B), negM(A), A};
    rhsQuadPenalty(bcur, 4, seamCls, seamC, 0.0, 0.0, lam_seam);
    if (fixed[s]) {
      double kx = double(g.t_int[s][0]), ky = double(g.t_int[s][1]);
      int p1[2] = {g.clb[s], g.cla[s]};
      int p2[2] = {g.clb2[s], g.cla2[s]};
      M2 pc[2] = {B, negM(A)};
      rhsQuadPenalty(bcur, 2, p1, pc, kx, ky, lam_fix);
      rhsQuadPenalty(bcur, 2, p2, pc, kx, ky, lam_fix);
    }
  }
  for (int i = 0; i < int(coneLocked.size()); i++) {
    if (coneLocked[i]) {
      bcur[2 * coneCls[i] + 0] += lam_fix * double(coneK[i][0]);
      bcur[2 * coneCls[i] + 1] += lam_fix * double(coneK[i][1]);
    }
  }
}

// Base block-diagonal system (M4 stiffness on U and on V) + per-component pins
// + Tikhonov shift + the always-on seam penalty + the fix penalty for sides
// already locked. Writes Acur/bcur. First-call path only; later assembles go
// through assembleValues().
void QuantizeSolver::assemble()
{
  Clock::time_point t0 = Clock::now();
  std::vector<Eigen::Triplet<double>> trips;
  trips.reserve(baseTripsW.size() * 2 + S * 96 + N);
  for (const auto &tr : baseTripsW) {
    trips.emplace_back(2 * tr.row() + 0, 2 * tr.col() + 0, tr.value());
    trips.emplace_back(2 * tr.row() + 1, 2 * tr.col() + 1, tr.value());
  }
  for (int i = 0; i < int(sys.pinClass.size()); i++) {
    int c = sys.pinClass[i];
    trips.emplace_back(2 * c + 0, 2 * c + 0, 1.0e6);
    trips.emplace_back(2 * c + 1, 2 * c + 1, 1.0e6);
  }
  for (int c = 0; c < N; c++) {
    trips.emplace_back(c, c, eps);
  }
  for (int s = 0; s < S; s++) {
    M2 A = Aop[s], B = Bop[s];
    // Seamless: B (x_clb1 - x_clb2) - A (x_cla1 - x_cla2) = 0 ties the two
    // endpoint pairs to one shared translation.
    int seamCls[4] = {g.clb[s], g.clb2[s], g.cla[s], g.cla2[s]};
    M2 seamC[4] = {B, negM(B), negM(A), A};
    addQuadPenalty(trips, 4, seamCls, seamC, lam_seam);
    if (fixed[s]) {
      int p1[2] = {g.clb[s], g.cla[s]};
      int p2[2] = {g.clb2[s], g.cla2[s]};
      M2 pc[2] = {B, negM(A)};
      addQuadPenalty(trips, 2, p1, pc, lam_fix);
      addQuadPenalty(trips, 2, p2, pc, lam_fix);
    }
  }
  // Cone locks: lam_fix * ||x_c - k_c||^2 on the cone's pinned class.
  for (int i = 0; i < int(coneLocked.size()); i++) {
    if (coneLocked[i]) {
      trips.emplace_back(2 * coneCls[i] + 0, 2 * coneCls[i] + 0, lam_fix);
      trips.emplace_back(2 * coneCls[i] + 1, 2 * coneCls[i] + 1, lam_fix);
    }
  }
  assembleBcur();
  Acur.resize(N, N);
  Acur.setFromTriplets(trips.begin(), trips.end());
  Acur.makeCompressed();
  if (!patternReady) {
    recordSlots();
  }
  assemble_acc += msSince(t0);
}

// Value-only re-assembly over the recorded slots, replaying assemble()'s
// triplet-stream order so every slot accumulates identically.
void QuantizeSolver::assembleValues()
{
  Clock::time_point t0 = Clock::now();
  double *Av = Acur.valuePtr();
  std::memset(Av, 0, sizeof(double) * size_t(Acur.nonZeros()));
  const int nb = int(baseSlotU.size());
  for (int i = 0; i < nb; i++) {
    double v = baseTripsW[i].value();
    Av[baseSlotU[i]] += v;
    Av[baseSlotV[i]] += v;
  }
  for (int i = 0; i < int(pinSlots.size()); i++) {
    Av[pinSlots[i]] += 1.0e6;
  }
  for (int c = 0; c < N; c++) {
    Av[diagSlots[c]] += eps;
  }
  for (int s = 0; s < S; s++) {
    const int o = 64 * s;
    for (int k = 0; k < 64; k++) {
      Av[seamSlots[o + k]] += seamUnit[o + k] * lam_seam;
    }
    if (fixed[s]) {
      const int of = 32 * s;
      for (int k = 0; k < 32; k++) {
        Av[fixSlots[of + k]] += fixUnit[of + k] * lam_fix;
      }
    }
  }
  for (int i = 0; i < int(coneLocked.size()); i++) {
    if (coneLocked[i]) {
      Av[diagSlots[2 * coneCls[i] + 0]] += lam_fix;
      Av[diagSlots[2 * coneCls[i] + 1]] += lam_fix;
    }
  }
  assembleBcur();
  assemble_acc += msSince(t0);
}

void QuantizeSolver::assembleSystem()
{
  if (!patternReady) {
    assemble();
    return;
  }
  assembleValues();
}

// RHS-only assembly (base field + each locked side's fix penalty; the seam
// penalty, pins and Tikhonov shift contribute zero RHS). Cheap — no sparse build.
void QuantizeSolver::assembleRhs(Eigen::VectorXd &rhs)
{
  rhs = Eigen::VectorXd::Zero(N);
  for (int i = 0; i < M; i++) {
    rhs[2 * i + 0] = baseBu[i];
    rhs[2 * i + 1] = baseBv[i];
  }
  for (int s = 0; s < S; s++) {
    if (!fixed[s]) {
      continue;
    }
    double kx = double(g.t_int[s][0]), ky = double(g.t_int[s][1]);
    double rx, ry;
    mv(transp(Bop[s]), kx, ky, rx, ry); // B^T k at both clb endpoints
    rhs[2 * g.clb[s] + 0] += lam_fix * rx;
    rhs[2 * g.clb[s] + 1] += lam_fix * ry;
    rhs[2 * g.clb2[s] + 0] += lam_fix * rx;
    rhs[2 * g.clb2[s] + 1] += lam_fix * ry;
    mv(transp(negM(Aop[s])), kx, ky, rx, ry); // -A^T k at both cla endpoints
    rhs[2 * g.cla[s] + 0] += lam_fix * rx;
    rhs[2 * g.cla[s] + 1] += lam_fix * ry;
    rhs[2 * g.cla2[s] + 0] += lam_fix * rx;
    rhs[2 * g.cla2[s] + 1] += lam_fix * ry;
  }
  for (int i = 0; i < int(coneLocked.size()); i++) {
    if (coneLocked[i]) {
      rhs[2 * coneCls[i] + 0] += lam_fix * double(coneK[i][0]);
      rhs[2 * coneCls[i] + 1] += lam_fix * double(coneK[i][1]);
    }
  }
}

// Fold a newly-locked side's fix penalty into the kept Acur. Values only: the
// fix-penalty pattern is a subset of the always-present seam pattern, so every
// slot was recorded off the first assemble.
void QuantizeSolver::appendLockToSystem(int s)
{
  double *Av = Acur.valuePtr();
  const int o = 32 * s;
  for (int k = 0; k < 32; k++) {
    Av[fixSlots[o + k]] += fixUnit[o + k] * lam_fix;
  }
}

// Local Gauss-Seidel re-solve tier (plans/miq.md Q1, CoMISo Lesson 4).
// Active-set GS over the kept Acur, seeded at the newly-locked sides' class
// components: relax in index-sorted sweeps (deterministic — no hash-set
// order), push a component's structural neighbors whenever it moved by more
// than gs_tol, drain -> accept x, hit the visit cap -> escalate to the direct
// path. The system is SPD so GS always converges; the cap only decides where
// the local tier is worth it (the escalation rate is the Q5 decision data).
// gs_tol is decision-grade, not metric-grade: rounding only consumes x via
// sideAvg against tau ~ 0.3, and the loop's final solve is always direct.
void QuantizeSolver::appendConeLockToSystem(int i)
{
  double *Av = Acur.valuePtr();
  Av[diagSlots[2 * coneCls[i] + 0]] += lam_fix;
  Av[diagSlots[2 * coneCls[i] + 1]] += lam_fix;
}

bool QuantizeSolver::tryLocalSolve(const Vector<int> &newLocks,
                                   const Vector<int> *newCones)
{
  Clock::time_point t0 = Clock::now();
  stats.gs_rounds++;
  gsQ0.clear();
  for (int li = 0; newCones && li < int(newCones->size()); li++) {
    for (int k = 0; k < 2; k++) {
      int idx = 2 * coneCls[(*newCones)[li]] + k;
      if (!gsInQ[idx]) {
        gsInQ[idx] = 1;
        gsQ0.append(idx);
      }
    }
  }
  for (int li = 0; li < int(newLocks.size()); li++) {
    int s = newLocks[li];
    int cls[4] = {g.cla[s], g.cla2[s], g.clb[s], g.clb2[s]};
    for (int c = 0; c < 4; c++) {
      for (int k = 0; k < 2; k++) {
        int idx = 2 * cls[c] + k;
        if (!gsInQ[idx]) {
          gsInQ[idx] = 1;
          gsQ0.append(idx);
        }
      }
    }
  }
  std::sort(gsQ0.data(), gsQ0.data() + gsQ0.size());
  // Generous per-seed budget, hard-capped near one back-solve's work.
  const int cap = int(std::min<long long>(256ll * int(gsQ0.size()), 4ll * N));
  assembleRhs(gsRhs);
  const int *Ap = Acur.outerIndexPtr();
  const int *Ai = Acur.innerIndexPtr();
  const double *Av = Acur.valuePtr();
  gsSeenList.clear();
  Vector<int> *cur = &gsQ0, *nxt = &gsQ1;
  int visits = 0;
  bool converged = true;
  while (cur->size() > 0 && converged) {
    nxt->clear();
    for (int qi = 0; qi < int(cur->size()); qi++) {
      int i = (*cur)[qi];
      if (++visits > cap) {
        converged = false;
        break;
      }
      gsInQ[i] = 0;
      if (!gsSeen[i]) {
        gsSeen[i] = 1;
        gsSeenList.append(i);
      }
      // r_i = b_i - A_i . x over the symmetric column (== row) i.
      double r = gsRhs[i], diag = 0.0;
      for (int p = Ap[i]; p < Ap[i + 1]; p++) {
        int j = Ai[p];
        double a = Av[p];
        r -= a * x[j];
        if (j == i) {
          diag = a;
        }
      }
      if (diag <= 0.0) {
        continue; // never happens: Tikhonov shift keeps every diagonal > 0
      }
      double dx = r / diag;
      if (std::fabs(dx) <= gs_tol) {
        continue;
      }
      x[i] += dx;
      for (int p = Ap[i]; p < Ap[i + 1]; p++) {
        int j = Ai[p];
        if (j != i && !gsInQ[j]) {
          gsInQ[j] = 1;
          nxt->append(j);
        }
      }
    }
    std::sort(nxt->data(), nxt->data() + nxt->size());
    std::swap(cur, nxt);
  }
  // Reset the scratch flags (mid-sweep leftovers on escalation included).
  for (int qi = 0; qi < int(cur->size()); qi++) {
    gsInQ[(*cur)[qi]] = 0;
  }
  for (int qi = 0; qi < int(nxt->size()); qi++) {
    gsInQ[(*nxt)[qi]] = 0;
  }
  int touched = int(gsSeenList.size());
  for (int qi = 0; qi < touched; qi++) {
    gsSeen[gsSeenList[qi]] = 0;
  }
  stats.gs_visits += visits;
  stats.gs_touched_total += touched;
  stats.gs_touched_max = std::max(stats.gs_touched_max, touched);
  stats.gs_converged += converged ? 1 : 0;
  stats.gs_ms += msSince(t0);
  return converged;
}

#ifdef WASM
// WASM: Eigen SimplicialLLT has no rank update, so analyze once (the pattern is
// invariant — fix penalties land where the seam penalty already has entries and
// the injectivity pass only rescales) and factorize per round.
bool QuantizeSolver::solveAll(bool /*fullRefactor*/)
{
  assembleSystem();
  if (!analyzed) {
    solver.analyzePattern(Acur);
    if (solver.info() != Eigen::Success) {
      return false;
    }
    analyzed = true;
  }
  Clock::time_point t0 = Clock::now();
  solver.factorize(Acur);
  refactor_acc += msSince(t0);
  stats.full_refactors++;
  if (solver.info() != Eigen::Success) {
    return false;
  }
  return solveKept();
}
bool QuantizeSolver::solveKept()
{
  Clock::time_point t0 = Clock::now();
  Eigen::VectorXd sol = solver.solve(bcur);
  backsolve_acc += msSince(t0);
  stats.back_solves++;
  if (solver.info() != Eigen::Success || !allFinite(sol.data(), N)) {
    return false;
  }
  x = sol;
  return true;
}
// RHS-only solve against the kept factor (matrix unchanged since the last
// solveAll). Used by the ARAP inner iterations.
bool QuantizeSolver::solveRhs()
{
  assembleBcur();
  return solveKept();
}
// Multi-RHS solve against the kept factor (matrix unchanged); columns are
// replaced by their solutions. Used by the Tier-1b probe batch.
bool QuantizeSolver::solveBatch(Eigen::MatrixXd &B)
{
  Clock::time_point t0 = Clock::now();
  Eigen::MatrixXd X = solver.solve(B);
  backsolve_acc += msSince(t0);
  stats.back_solves++;
  if (solver.info() != Eigen::Success || !allFinite(X.data(), int(X.size()))) {
    return false;
  }
  B = X;
  return true;
}
// Probe-column RHS for the current g.t_int (same values solveAll would see).
void QuantizeSolver::probeRhs(Eigen::VectorXd &out)
{
  assembleBcur();
  out = bcur;
}
#else
// Native: CHOLMOD. Analyze the (pattern-invariant) system once, then maintain
// the factor incrementally. The greedy rounding loop's only per-round change
// is the newly-locked sides' fix penalty — a rank<=4 PSD term whose nonzeros
// are a subset of the always-present seam pattern — so each lock is a
// cholmod_updown(+1) instead of a full re-factorization. The initial L0 and
// the injectivity-pass refactors (base stiffness rescaled, not low-rank) stay
// full numeric factorizations of the assembled matrix.
//
// Dual-factor scheme (opt-in, params.use_supernodal): full refactors run on
// Lsuper, supernodal (BLAS-3) when CHOLMOD_AUTO picks it; cholmod_updown
// needs a simplicial LDL', so locks apply to Lsimp, a lazy simplicial clone
// refreshed once per refactor->updown transition. Lsolve = whichever factor
// holds every lock. Default is forced-simplicial (see use_supernodal).

// Full numeric factorization of the assembled Acur (analyze only the first
// time; the pattern never changes). Records the permutation the rank updates
// must follow and marks every currently-locked side as resident in the factor.
bool QuantizeSolver::factorFull()
{
  const Eigen::SparseMatrix<double> &Aref = Acur; // const view for viewAsCholmod
  auto sym = Aref.selfadjointView<Eigen::Lower>();
  cholmod_sparse Ac = Eigen::viewAsCholmod(sym);
  auto analyze = [&]() -> bool {
    Lsuper = cholmod_analyze(&Ac, &cc);
    if (!Lsuper || cc.status < CHOLMOD_OK) {
      return false;
    }
    dualFactor = Lsuper->is_super != 0;
    Pinv.resize(N);
    const int *Perm = reinterpret_cast<const int *>(Lsuper->Perm);
    for (int k = 0; k < N; k++) {
      Pinv[Perm[k]] = k;
    }
    return true;
  };
  if (!Lsuper && !analyze()) {
    return false;
  }
  Clock::time_point t0 = Clock::now();
  cholmod_factorize(&Ac, Lsuper, &cc);
  refactor_acc += msSince(t0);
  stats.full_refactors++;
  if (cc.status < CHOLMOD_OK) {
    return false;
  }
  if (dualFactor && Lsuper->minor < size_t(N)) {
    // Supernodal LL' breakdown (the system spans 1e-9..1e6 scales): fall back
    // to the simplicial LDL' single-factor path for the rest of the run.
    cholmod_free_factor(&Lsuper, &cc);
    if (Lsimp) {
      cholmod_free_factor(&Lsimp, &cc);
    }
    cc.supernodal = CHOLMOD_SIMPLICIAL;
    if (!analyze()) {
      return false;
    }
    Clock::time_point t1 = Clock::now();
    cholmod_factorize(&Ac, Lsuper, &cc);
    refactor_acc += msSince(t1);
    stats.full_refactors++;
    if (cc.status < CHOLMOD_OK) {
      return false;
    }
  }
  // A broken-down factorization is only a CHOLMOD warning, so test it here.
  if (Lsuper->minor < size_t(N)) {
    return false;
  }
  simpCurrent = false;
  Lsolve = Lsuper;
  for (int s = 0; s < S; s++) {
    factored[s] = fixed[s];
  }
  for (int i = 0; i < int(coneFactored.size()); i++) {
    coneFactored[i] = coneLocked[i];
  }
  return true;
}

// cholmod_updown(+1) for every side locked since the last factor/update. Each
// side contributes two rank-2 columns C = sqrt(lam_fix)*[B,-A]^T over its two
// endpoint class-pairs; rows are permuted into the factor's ordering (Pinv).
// A false return means the caller must fall back to a full refactor.
bool QuantizeSolver::applyPendingLocks()
{
  int pending = 0;
  for (int s = 0; s < S; s++) {
    pending += (fixed[s] && !factored[s]) ? 1 : 0;
  }
  for (int i = 0; i < int(coneFactored.size()); i++) {
    pending += (coneLocked[i] && !coneFactored[i]) ? 1 : 0;
  }
  if (pending == 0) {
    return true;
  }
  if (dualFactor && !simpCurrent) {
    // Refresh the simplicial clone off Lsuper's current numerics: one
    // copy + LL'->LDL' convert per refactor->updown transition.
    Clock::time_point tc = Clock::now();
    if (Lsimp) {
      cholmod_free_factor(&Lsimp, &cc);
    }
    Lsimp = cholmod_copy_factor(Lsuper, &cc);
    if (!Lsimp || cc.status < CHOLMOD_OK) {
      return false;
    }
    if (!cholmod_change_factor(CHOLMOD_REAL,
                               /*to_ll=*/0,
                               /*to_super=*/0,
                               /*to_packed=*/1,
                               /*to_monotonic=*/1,
                               Lsimp,
                               &cc) ||
        cc.status < CHOLMOD_OK)
    {
      return false;
    }
    convert_acc += msSince(tc);
    stats.simp_refreshes++;
    simpCurrent = true;
  }
  cholmod_factor *Lt = dualFactor ? Lsimp : Lsuper;
  Clock::time_point t0 = Clock::now();
  std::vector<Eigen::Triplet<double>> ct;
  const double sq = std::sqrt(lam_fix);
  int col = 0;
  auto emitPair = [&](int clb, int cla, const M2 &B, const M2 &A) {
    ct.emplace_back(Pinv[2 * clb + 0], col + 0, sq * B.a);
    ct.emplace_back(Pinv[2 * clb + 1], col + 0, sq * B.b);
    ct.emplace_back(Pinv[2 * cla + 0], col + 0, -sq * A.a);
    ct.emplace_back(Pinv[2 * cla + 1], col + 0, -sq * A.b);
    ct.emplace_back(Pinv[2 * clb + 0], col + 1, sq * B.c);
    ct.emplace_back(Pinv[2 * clb + 1], col + 1, sq * B.d);
    ct.emplace_back(Pinv[2 * cla + 0], col + 1, -sq * A.c);
    ct.emplace_back(Pinv[2 * cla + 1], col + 1, -sq * A.d);
    col += 2;
  };
  for (int s = 0; s < S; s++) {
    if (!fixed[s] || factored[s]) {
      continue;
    }
    emitPair(g.clb[s], g.cla[s], Bop[s], Aop[s]);
    emitPair(g.clb2[s], g.cla2[s], Bop[s], Aop[s]);
    factored[s] = 1;
  }
  // A cone lock is lam_fix on its class's two diagonals: two unit columns.
  for (int i = 0; i < int(coneFactored.size()); i++) {
    if (!coneLocked[i] || coneFactored[i]) {
      continue;
    }
    ct.emplace_back(Pinv[2 * coneCls[i] + 0], col + 0, sq);
    ct.emplace_back(Pinv[2 * coneCls[i] + 1], col + 1, sq);
    col += 2;
    coneFactored[i] = 1;
  }
  Eigen::SparseMatrix<double> C(N, col);
  C.setFromTriplets(ct.begin(), ct.end());
  C.makeCompressed();
  cholmod_sparse Cc = Eigen::viewAsCholmod(C);
  int ok = cholmod_updown(1, &Cc, Lt, &cc);
  updown_acc += msSince(t0);
  stats.updowns++;
  if (!ok || cc.status < CHOLMOD_OK) {
    return false;
  }
  Lsolve = Lt;
  return true;
}

bool QuantizeSolver::solveCurrent()
{
  Clock::time_point t0 = Clock::now();
  Eigen::VectorXd rhs;
  assembleRhs(rhs);
  cholmod_dense bc = Eigen::viewAsCholmod(rhs);
  cholmod_dense *xc = cholmod_solve(CHOLMOD_A, Lsolve, &bc, &cc);
  if (!xc || cc.status < CHOLMOD_OK) {
    return false;
  }
  const double *xd = reinterpret_cast<const double *>(xc->x);
  // A factor that broke down still solves, to NaN or infinity. Keep the last
  // finite x then.
  const bool ok = allFinite(xd, N);
  if (ok) {
    x = Eigen::Map<const Eigen::VectorXd>(xd, N);
  }
  cholmod_free_dense(&xc, &cc);
  backsolve_acc += msSince(t0);
  stats.back_solves++;
  return ok;
}

bool QuantizeSolver::solveAll(bool fullRefactor)
{
  // Pending = sides locked since the last factor/update; each costs 4 updown
  // columns. A big batch (early rounds) refactors faster than it updowns.
  int pending = 0, pendingCones = 0;
  for (int s = 0; s < S; s++) {
    pending += (fixed[s] && !factored[s]) ? 1 : 0;
  }
  for (int i = 0; i < int(coneFactored.size()); i++) {
    pendingCones += (coneLocked[i] && !coneFactored[i]) ? 1 : 0;
  }
  bool refactor =
      fullRefactor || !Lsuper || 4 * pending + 2 * pendingCones > updown_max_cols;
  if (!refactor && !applyPendingLocks()) {
    refactor = true; // clone/convert/updown failed -> rebuild from scratch
  }
  if (refactor) {
    assembleSystem();
    if (!factorFull()) {
      return false;
    }
  }
  return solveCurrent();
}
// RHS-only solve against the kept factor (matrix unchanged since the last
// solveAll). Used by the ARAP inner iterations.
bool QuantizeSolver::solveRhs()
{
  return solveCurrent();
}
// Multi-RHS solve against Lsolve (matrix unchanged); columns are replaced by
// their solutions. Used by the Tier-1b probe batch.
bool QuantizeSolver::solveBatch(Eigen::MatrixXd &B)
{
  Clock::time_point t0 = Clock::now();
  cholmod_dense bc = Eigen::viewAsCholmod(B);
  cholmod_dense *xc = cholmod_solve(CHOLMOD_A, Lsolve, &bc, &cc);
  if (!xc || cc.status < CHOLMOD_OK) {
    return false;
  }
  const double *xd = reinterpret_cast<const double *>(xc->x);
  for (int j = 0; j < int(B.cols()); j++) {
    for (int i = 0; i < int(B.rows()); i++) {
      B(i, j) = xd[size_t(j) * xc->d + i];
    }
  }
  cholmod_free_dense(&xc, &cc);
  backsolve_acc += msSince(t0);
  stats.back_solves++;
  return allFinite(B.data(), int(B.size()));
}
// Probe-column RHS for the current g.t_int (same values solveCurrent uses).
void QuantizeSolver::probeRhs(Eigen::VectorXd &out)
{
  assembleRhs(out);
}
#endif

// Per-round solve after locking a batch: fold the new locks into the kept
// system, try the local GS tier, escalate to the direct path on a cap. The
// direct path overwrites x wholesale, so a partial GS pass never leaks.
bool QuantizeSolver::solveRound(Vector<int> &newLocks, const Vector<int> *newCones)
{
  std::sort(newLocks.data(), newLocks.data() + newLocks.size());
  if (params.use_local_gs) {
    for (int i = 0; i < int(newLocks.size()); i++) {
      appendLockToSystem(newLocks[i]);
    }
    for (int i = 0; newCones && i < int(newCones->size()); i++) {
      appendConeLockToSystem((*newCones)[i]);
    }
    if (tryLocalSolve(newLocks, newCones)) {
      xIsLocal = true;
      return true;
    }
  }
  if (!solveAll(false)) {
    return false;
  }
  xIsLocal = false;
  return true;
}

void QuantizeSolver::releaseSolver()
{
#ifndef WASM
  if (Lsuper) {
    cholmod_free_factor(&Lsuper, &cc);
  }
  if (Lsimp) {
    cholmod_free_factor(&Lsimp, &cc);
  }
  cholmod_finish(&cc);
  stats.convert_ms = convert_acc;
#endif
}

} // namespace sculptcore::remesh::quantize_internal
