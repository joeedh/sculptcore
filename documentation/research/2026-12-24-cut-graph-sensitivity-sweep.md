# Cut-graph sensitivity sweep (2026-12-24)

Measures how much the choice of cut graph changes the folds and cone placement that the
quantizer produces, without running the solver to completion.

## Question

- The cut graph (`source/remesh/param/cut_graph.cc`) tags the cotree of a dual spanning
  forest as cut edges. Every tree has the same cut count (V + 2g − 1 per closed
  component), but different trees give different seam layouts and a different integer
  basis for the quantizer.
- Does the tree choice move the number of folds or the placement of cones in the
  integer-grid map?

## Method

- Five tree modes (`CutTreeMode`): DFS (production), BFS, shuffled DFS, random spanning
  tree (Kruskal over randomly ordered dual edges), and a field-weighted tree (Kruskal
  that prefers zero-period edges, so cuts follow the field).
- Nine arms per asset: dfs, bfs, three seeds each of dfs-shuf and rand-tree, and
  field-tree. The `--arms dfs` filter is a prefix match, so it also selects dfs-shuf.
- Every run stops after rounding (`--quant-stop 3`): after cone locks and integer
  rounding, before Tier-1b seam relaxation, injectivity stiffening and Tier-3 fold
  repair. Full runs are not needed to read folds and cones, and several corpus assets do
  not solve to completion.
- Measurements per run: `seamless_folds` (after the real-valued seamless solve),
  `param_folds` (after rounding), `cone_gap_*` (distance of each lock-set cone's chart
  position to the nearest Z² point, in cells), and `rounds`.
- `cone_lattice` is off by default, so lockCones does nothing in these runs. The cone
  gap is therefore the position the unconstrained solve gives the cones.
- Driver: `tools/cut_graph_sweep.mjs`. Output: `tests/remesher-results/cut-sweep*/cut_sweep.csv`
  (gitignored).

## Results

Each cell is the range over the nine arms. DFS is the production arm.

| asset | cut sides | classes | singularities | seamless folds | folds after rounding (DFS) | cones over 0.25 cell | rounds |
|---|---|---|---|---|---|---|---|
| simple-closed | 1801 | 3602 | 20 | 3 | 3 (3) | 30–70% of 20 | 25–39 |
| fandisk | 6474 | 12948 | 82 | 0 | 0–2 (1) | 46–61% of 82 | 83–121 |
| rockerarm | 10045 | 20090 | 84 | 7 | 7–12 (7) | 43–55% of 84 | 98–129 |
| fox | 19622 | 39295 | 616 | 25 | 53–80 (63) | 48–57% of 589 | 645–775 |
| anime-girl | 64032 | 133540 | 475 | 274–275 | 352–405 (405) | 46–54% of 463 | 514–607 |
| AnimeGirl2_manifold | 62913 | 125890 | 485 | 172–173 | 193–225 (209) | 48–53% of 473 | 492–597 |

- Cut sides and class counts are identical across modes on every asset.
- Seamless folds do not depend on the cut. The one-fold wobble on anime-girl and the
  manifold asset is floating-point ordering.
- Folds after rounding vary with the tree. Anime-girl spans 352–405 and the manifold
  asset 193–225, a spread of roughly 15% of the midpoint. No mode wins on every asset,
  and the field-weighted tree was no better than random.
- Rounding adds folds. Fox goes from 25 to 53–80 and anime-girl from 274 to 352–405.
- About half the cones sit more than 0.25 cell off the lattice in every arm. A uniform
  random position would give about 80% over 0.25 cell and a mean gap of 0.38, and the
  observed mean gap is 0.33–0.40. The cones are somewhat closer to the lattice than
  random, but the tree does not move them.
- Each anime-girl-sized arm took 90–220 s at stop 3. The other assets took under 40 s.

### Manifold anime-girl

- `AnimeGirl2_manifold.obj` was run with the anime-girl corpus flags (15000 target
  quads, pre-remesh on).
- Against the original anime-girl asset, seamless folds drop from about 275 to about 172
  and folds after rounding from 352–405 to 193–225. Singularity counts barely change
  (475 to 485), and so does the fraction of cones off the lattice.
- The two inputs may differ in more than manifoldness (vertex and face counts differ),
  so the drop is not attributed to manifoldness alone.

## What this does and does not show

- Measured: the cut tree changes the integer basis of the rounding and moves folds by a
  modest amount, and it does not change the seamless solve.
- Measured: the cut count and class count are fixed by topology, so a different spanning
  tree cannot free degrees of freedom.
- Hypothesis, not tested: a cut with fewer seams than V + 2g − 1 would give the rounding
  fewer integer unknowns. It needs the quantizer and elimination to accept uncut cycles
  around regular vertices, which they currently do not.
- Hypothesis, not tested: seamless folds come from the field and mesh (curl, pole pairs,
  triangle quality), since they are cut-invariant. A per-fold measurement at
  `--quant-stop 1` against field curl, 1-ring triangle quality and distance to the
  nearest pole would test it. Measurements on 2027-01-01 support the curl part: fitting the
  quad size to the field removed 56 to 94% of these folds. See § *Results on sculpts with an
  artist retopology* in
  documentation/research/learned-cross-field-and-curvature-reconstruction.md.

## Reproduce

```
node make.mjs build native
node tools/cut_graph_sweep.mjs --stop 3 --seeds 3 --timeout 900
node tools/cut_graph_sweep.mjs --input AnimeGirl2_manifold.obj --like anime-girl \
    --stop 3 --out tests/remesher-results/cut-sweep-manifold
```
