# Fitting the quad size to the cross field

Status: steps 1 to 4 are built. Step 5, the wider measurements, is still running. This is a first step toward item F1 in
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
| `fit_density_detail` | `0.001` | weight of the detail term (provisional until step 5) |

## Evidence from the prototype

Sculpts decimated to 120,000 triangles, curvature field with 10 smoothing sweeps, pre-remesh
off. The prototype wrote its sizes through `--guide-density` and allowed a wider size range
than the default clamps.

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
