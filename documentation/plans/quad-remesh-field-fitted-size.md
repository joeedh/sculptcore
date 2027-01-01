# Fitting the quad size to the cross field

Status: built, off by default. Results are at the end. This is a first step toward item F1 in
documentation/plans/quad-remeshing-next-steps-2026-12-08-0358.md. The measurements behind it
are in documentation/research/learned-cross-field-and-curvature-reconstruction.md § 8.

## Problem

M4 integrates the cross field with one size everywhere, or with a size taken from curvature.
Where the field turns, a map that follows it must change size. The map folds when the
requested size does not. Choosing the size from the field removes most folds, but with a
curvature field it also makes the quads on a face too large.

## Design

A new stage runs after `cancelSingularityPairs` and the auto-density step, and before
`limitDensityGradation`. It solves one sparse linear system for the log size `p` per vertex
and writes the result to `.remesh.v.density` as `exp(-2p)`, clamped to
`density_min`/`density_max`. M4 and M5 already read that layer, so they do not change.

The energy has two terms:

- **Turning.** For each interior edge between faces f and g, let `turn` be the field's
  rotation across the edge after removing quarter turns, and `d` the step from the centroid
  of f to the centroid of g, unfolded into one plane. The gradient of `p` along `d` rotated
  by a quarter turn must equal `turn` up to a fixed sign. The gradient is the area-weighted
  mean over the two faces, which gives vertex k of a triangle the coefficient
  `0.5 * dot(opposite edge, d) / (Af + Ag)`. The triangle's own area cancels, so slivers do
  not blow up. The squared residual is weighted by `(Af + Ag) / 3 / |d|^2`.
- **Detail.** `weight / L^2 * area * (p - q)^2` pulls `p` toward `q`, the log size implied by
  the density layer that exists when the stage starts. `L` is the mean quad edge,
  `L_quad / sqrt(mean density)`, so the weight has no units. `L_quad` alone is the edge length
  at density 1, which auto-density roughly halves.

Two further terms keep the system solvable:

- The gradient of `p` along `d` itself is pulled to zero with weight 0.01. Without it, a
  vertex that belongs to one face is almost undetermined and can absorb the whole residual.
- A tiny diagonal pull toward `q` covers loose vertices and a detail weight of 0.

An edge contributes only when it has exactly two faces with opposite winding, and when `|d|`
and `Af + Ag` are not near zero. If the solve fails, the existing density stays.

### Scale and quad count

Auto-density puts flat areas exactly at `density_min`, so an absolute clamp would cut off
everything larger than `q`. The stage therefore shifts `p` until the area-weighted mean
density is 1, and clamps afterwards. `L_quad` absorbs the shift:

- In count mode it is derived again from the target count.
- Otherwise the requested length is taken as the mean quad edge, and `L_quad` is rescaled to
  keep the quad count that this implies. Per-component runs take this path.

### Where the detail size comes from

- **Painted density** is used when `use_density` is set, the layer exists, and the pre-remesh
  has not overwritten it. Painted density then wins over `auto_density`.
- **Auto-density** is generated in every other case, once, at the mean quad edge length.
  Setting `auto_density` as well changes nothing.

Without the new flag, every existing code path stays as it is.

Parameters, both reflected and exposed in remesh_cli:

| Param | Default | Meaning |
|---|---|---|
| `fit_density` | `false` | run the stage, and consume the density it writes |
| `fit_density_detail` | `0.002` | weight of the detail term, chosen in step 5 |

## Evidence from the prototype

Sculpts decimated to 120,000 triangles, curvature field with 10 smoothing sweeps, pre-remesh
off. The prototype wrote its sizes through `--guide-density` and allowed a wider size range
than the default clamps. Its detail weight counts twice as much as the built one.

| Sizing | Ace folds | Ace head quads | Dragon folds |
|---|---|---|---|
| Even | 473 | 2385 | 381 |
| Auto-density | 282 | 2450 | 392 |
| Fitted, no detail term | 12 | 780 | 139 |
| Fitted, detail 0.001 | 49 | 2599 | 150 |
| Fitted, detail 0.01 | 50 | 3017 | 196 |

## Steps

1. `source/remesh/field/fit_density.{h,cc}` with the solve.
2. Wire it into remesh.cc, `RemeshParams`, the bindings and generated TypeScript, the
   manifest, the CLI, the debug app (parameters, subprocess arguments, checkbox),
   tools/remesh_corpus.mjs and documentation/quad-remeshing.md.
3. `tests/test_remesh_fit_density.cc`, with fields planted directly because M3 re-solves the
   field from its periods:
   - A flat annulus with a radial field, a constant `q` and wide clamps gives a size
     proportional to the radius.
   - A large detail weight returns `q`.
   - A vertex with one face gets a size close to its neighbours.
   - A grid whose field turns along x has over 50 seamless folds with even sizes, and fewer
     than a tenth of that with fitted ones.
   - A torus through `QuadRemesh` gets larger quads on the outside than on the inside. With
     the flag off it does not. This covers the wiring.
4. Replace the solve in tools/sdf_field/fit_size.py with the same discretisation, which has
   no 4% bias.
5. Measure on both sculpts, the fox, anime-girl and the implicit shapes. Sweep the detail
   weight and the clamps, and report folds per quad. Leave the default and the presets off
   until the results are reviewed.

## Not included

- Two sizes per vertex, one along each field direction. The prototype's turning residual is
  about 35% lower. It needs a second size channel in M4 and M5 that swaps across quarter-turn
  cuts.
- Moving cones. With the cones fixed, a single size per vertex is determined by them apart
  from the detail term.

## Results

Measured on 2027-01-01 with the default clamps and a detail weight of 0.002. The sculpts are
decimated to 120,000 triangles. Folds are those left in the final map. Fitting does not move
cones, so their counts are equal in every pair.

| Model | Quads, even | Quads, fitted | Folds, even | Folds, fitted |
|---|---|---|---|---|
| Ace, 0 sweeps | 28433 | 30806 | 152 | 7 |
| Ace, 10 sweeps | 28073 | 30243 | 473 | 20 |
| Ace, 40 sweeps | 24136 | 27527 | 291 | 34 |
| Ace, 10 sweeps, pre-remesh | 26360 | 28475 | 184 | 84 |
| Dragon, 0 sweeps | 21233 | 21585 | 261 | 37 |
| Dragon, 10 sweeps | 19034 | 20957 | 381 | 110 |
| Dragon, 40 sweeps | 18020 | 22219 | 361 | 110 |
| Dragon, 10 sweeps, pre-remesh | 20072 | 21555 | 123 | 22 |
| anime-girl, pre-remesh | 18115 | 18170 | 331 | 183 |
| Fox, pre-remesh, seed 1 | 18037 | 19624 | 48 | 42 |
| Fox, pre-remesh, seed 2 | 17522 | 19857 | 50 | 36 |
| Fox, pre-remesh, seed 3 | 18210 | 18853 | 81 | 35 |
| fandisk | 17200 | 16386 | 1 | 0 |
| rockerarm | 18166 | 19037 | 4 | 0 |

The implicit shapes from tools/sdf_field (five shapes, clean and heavy damage, seed 1, 10
sweeps, fixed edge length) go from 197 folds in total to 32. No shape gets more folds.

- **Quad count.** Most runs exceed their target with even sizes, and fitting usually adds
  more: up to 23% on these models and 39% on the implicit shapes. The targets are 23,400 for
  Ace, 18,400 for the dragon and 15,000 for the rest. Part of the drop in folds could come
  from the extra quads, but the drop is far larger than the increase on the sculpts.
- **Detail.** Ace's head has 2,342, 2,385 and 2,108 quads with even sizes at 0, 10 and 40
  sweeps. Fitted sizes give it 3,069, 2,603 and 2,670. The artist used 6,384.
- **Detail weight.** At 10 sweeps, 0.0005 leaves 1,715 quads on the head and 0.01 leaves 37
  folds on Ace and 137 on the dragon. 0.002 keeps the head without adding folds on Ace, but
  it costs folds on the dragon: 110, against 49 at 0.0005.
- **Wide clamps (0.1 to 32).** Without the pre-remesh they leave 6 to 34 folds on the
  sculpts. With it they usually hurt, and the fox reaches 328 to 680 folds, because the
  pre-remesh reads the same limits. Applying them to the fitted sizes alone lowers folds in
  about as many runs as it raises them, so the fit has no limits of its own.
- **Seeds.** The seed changes nothing in the runs without pre-remesh, so those rows say
  nothing about the spread between runs.

The fox and anime-girl gain least. They also have many cones for their size, which this stage
leaves alone. The presets do not use `fit_density` yet.
