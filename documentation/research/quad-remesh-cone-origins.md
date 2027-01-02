# Where the quad remesher's extra cones come from

Measured 2027-01-02 on two sculpts that have an artist's retopology, Ace and DragonPrincess,
each reduced to 120,000 triangles. Fox, anime, fandisk and rockerarm have no artist mesh and
only contribute counts. No defaults were changed by this work.

## Corrections

Later measurements on the same day contradict parts of this note. They are recorded in
[the length-scale plan](../plans/quad-field-length-scale-2027-01-02-0140.md), which replaces the recommendations at the end.

- The field stage re-solves the angles after the field solve without the curvature or the creases
  (`solvePhaseField`). Every direction error below was measured after that step, so it includes the drift
  the step causes. Choosing a weight or a sweep count by direction error was therefore partly
  choosing for small drift. This covers 0.03 against 0.01, the effect of crease pins on
  direction, and the result at 40 sweeps.
- The artist-direction rows in the summary are not the best the pipeline can do. They went through the same
  re-solve. Keeping the curvature there gives about 6.9° on the dragon, below the 7.9° in that row.
- `quant_cone_lattice` makes edge loops spiral. On fandisk, alone, it raises the share of quads that one loop crosses twice
  from 12% to 80%. It should stay off until that is explained.
- Some runs here ended with an invalid integer grid because fold repair loosened it, and the
  note did not check. Their fold counts are too low.
- Crease pins are the second cause of extra cones, which the counts support. Their effect on direction is not known from these runs.
- The crease distance on fandisk does not respond to the field at all, so it does not show that pins are useless.

## Summary

- The curvature pull in the field solve is 30 to 100 times too strong. At the default weight
  smoothness only acts over about half an output quad, so the field copies curvature detail that
  the output cannot represent.
- Crease pins are the second cause. At the default 45° angle with no minimum chain length, they
  hard-pin about 2% of the faces of a sculpt, mostly on surface noise.
- Half of the field's cones land on cell centers. Extraction then patches each one and adds
  more irregular vertices, which doubles the count. `quant_cone_lattice` avoids this.
- Changing these together gives the artist's level of irregular vertices, fewer folds and
  better directions. The needed switches all exist today:
  `--fit-density 1 --cone-lattice 1 --curvature-weight 0.03 --sharp 0 --curvature-smooth-iters 10`.

| Ace | quads | field cones | irregular vertices | folds | direction error | area over 20° off |
|---|---|---|---|---|---|---|
| 10 curvature sweeps, otherwise defaults | 28073 | 392 | 930 | 473 | 13.0° | 20.2% |
| + `fit_density` | 30243 | 392 | 855 | 20 | 13.1° | 20.5% |
| + `quant_cone_lattice` | 22579 | 392 | 524 | 115 | 13.0° | 20.4% |
| + curvature weight 0.03, no crease pins | 22928 | 194 | 259 | 24 | 9.0° | 10.8% |
| artist's directions, sizes and lattice as above | 23422 | 211 | 271 | 34 | 5.0° | 1.7% |

| Dragon | quads | field cones | irregular vertices | folds | direction error | area over 20° off |
|---|---|---|---|---|---|---|
| 10 curvature sweeps, otherwise defaults | 19034 | 294 | 713 | 381 | 9.7° | 14.2% |
| + `fit_density` | 20957 | 294 | 671 | 110 | 10.2° | 15.4% |
| + `quant_cone_lattice` | 17597 | 294 | 420 | 217 | 10.5° | 15.7% |
| + curvature weight 0.03, no crease pins | 18030 | 173 | 255 | 29 | 8.6° | 10.1% |
| artist's directions, sizes and lattice as above | 17991 | 175 | 246 | 61 | 7.9° | 3.2% |

The artists' own meshes carry 257 and 220 cones. The last row is not
an upper limit (see Corrections). Direction error is the area-weighted angle to the artist's edges.

## Why smoothing the curvature did not fix it

The solve (`source/remesh/field/cross_field.cc`) minimizes one smoothness term per edge with
weight 1, plus one curvature term per triangle whose weight is the anisotropy ratio
`|k1 - k2| / (|k1| + |k2|)`. Two properties follow:

- The ratio ignores how strong the curvature is. A nearly flat cheek with faint noise pulls as
  hard as a ridge.
- The balance between the terms depends on the triangle size, not on the quad size. Curvature wins
  beyond roughly `sqrt(A / (w L²))` quad edges, where `A` is the mean triangle area, `w` the
  curvature weight and `L` the quad edge. On Ace that is 0.4 quad edges at weight 1, 2.5 at
  0.03 and 4.4 at 0.01.

Smoothing the curvature changes what the field copies, but the field still copies all of it.
Extra sweeps also erase real features: at 40 sweeps Ace's direction error rises to 16.3°.

The earlier tests missed this because they moved the balance too little. The Tier 4 grid
(`documentation/plans/quad-remeshing/filtering-tiers-0-4.md`) used smoothness 1 and 2 on
real models, and its widest sweep, on a sphere, stopped at 8. The counts need a factor of 10 to 30,
and the directions only improve at that setting once the crease pins are also off.

## Are our cones noise, or does the shape need them?

Both sculpts are close to mirror-symmetric, which gives a test that needs no artist: a cone the
shape calls for should appear on both sides. A match is a same-sign cone within two local quad
edges. Chance is the match rate after moving each artist cone 4 to 7 edges along the surface.

| field | cones (Ace / dragon) | mirrored | ours that are at an artist cone | chance |
|---|---|---|---|---|
| weight 1, pins | 381 / 298 | 62% / 78% | 27% / 27% | 16% / 20% |
| weight 0.03, pins | 242 / 199 | 52% / 56% | 35% / 40% | 19% / 22% |
| weight 0.03, no pins | 193 / 175 | 80% / 86% | 49% / 50% | 19% / 25% |
| artist's directions, before cancellation | 333 / 305 | 75% / 78% | 61% / 53% | 14% / 18% |

Most of today's cones are repeatable, so they come from the surface and not from random noise. They
respond to detail the artist ignored. With both changes, half of our cones sit where the artist
put one, which is close to what the artist's own directions score in the same test.

Of the artist's cones we still find 37% and 40%, where the artist's directions find 79% and
73%. The total is therefore right, and about half the positions are different.

## What the remaining gap is made of

These tests re-solve the field with extra information, starting from weight 0.01. The score is
the mean of `cos 4θ` against the artist, so 1 is aligned and 0 is unrelated.

| given to the solver | Ace | dragon |
|---|---|---|
| curvature only, weight 1 | 0.74 | 0.72 |
| curvature only, weight 0.01 | 0.82 | 0.81 |
| + artist's quad sizes | 0.84 | 0.84 |
| + sizes predicted from the sculpt's curvature | 0.82 | 0.81 |
| + artist's directions in 100 small patches (11% / 15% of the area) | 0.87 | 0.88 |
| + artist's directions in 300 small patches (29% / 38%) | 0.92 | 0.96 |

- Weighting by curvature strength and mesh scale instead of the plain ratio gave no clear gain
  over scaling the plain weight, although strength predicts agreement well (0.10 in the weakest
  fifth of the area, 0.96 in the strongest fifth, at a smoothing length of four edges on Ace).
- Density explains little. The artist's sizes add 0.02 to 0.03, and sizes predicted from the
  sculpt add nothing.
- Direction hints help most. What is left is mainly the artist's choice of where loops run, such
  as rings around the eyes and mouth. This is the part for guide strokes or a learned field.

## Crease pins

Requiring longer chains is not a sufficient fix. With `feature_min_chain` 10 the pinned faces
drop from 3009 to 339 on Ace and from 2211 to 325 on the dragon. Ace improves to 8.8°, but the
dragon goes to 14.9°, against 11.0° with no pins at the same weight of 0.01. Lowering the curvature
weight makes the pins matter more, because nothing nearby resists them.

On fandisk, which has real hard edges, the output's distance to the creases is the same with
and without pins (43 to 44, in units of 1e-4 of the model size). `use_sharp_features` also
controls open boundaries, so turning it off is not a safe default for open meshes.

## Other models

All runs use the pre-remesh, fitted sizes and the cone lattice. Each cell gives irregular
vertices, then folds.

| model | weight 1, pins | weight 0.03, pins | weight 0.03, no pins |
|---|---|---|---|
| fox | 679 / 139 | 383 / 83 | 309 / 61 |
| anime | 523 / 275 | 291 / 239 | 221 / 177 |
| fandisk | 322 / 0 | 46 / 0 | 52 / 0 |
| rockerarm | 182 / 2 | 58 / 0 | 46 / 0 |

Mean distance to the input stays within a few percent of the matching run or improves, except
on Ace, where it is 12% higher than with the strong curvature weight and equal to the run
without fitted sizes. It was not measured on anime, and the fox, fandisk and rockerarm distances are
from weight 0.01.

## Limits

- The weight was chosen on the same two sculpts it is judged on. Both are humanoid bodies. Any
  value from 0.1 to 0.01 beats the default on counts, and the dragon prefers 0.03 to 0.01.
- The best weight depends on triangle density until the term is rewritten in quad edges.
- Lower weights still leave clusters at the eye corners, and the face gets no eye or mouth rings.
- Every mesh checked came out with its faces reversed relative to the input. `reproject.cc`
  already notes that extraction does not keep the orientation. This is separate from the cones.

## Recommended next steps

Superseded by the length-scale plan. It uses a length of 5 quad edges instead of 2.5, and leaves the cone lattice off.

1. Rewrite the curvature term as `area / ℓ²` times the anisotropy ratio, with `ℓ` given in
   output quad edges (about 2.5), so that the setting no longer depends on the input mesh.
2. Make crease pins soft with the same length scale, or restrict them to edges that are
   sharp relative to their surroundings. Keep open boundaries separate from creases.
3. Turn on `fit_density` and `quant_cone_lattice` together with the new weight, after running the
   regression corpus. Each one alone has a cost that the others remove.
4. Add direction hints at eye, mouth and limb loops, from guide strokes first and a learned
   field later. The patch test above suggests that small coverage is enough to matter.
5. Keep the input's face orientation in the output.
