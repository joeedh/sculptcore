# Interactive quad meshing from a drawn curve network

Overview of a proposed tool. The user draws curves on a surface mesh, and every enclosed
region is filled with quads. Split counts are re-solved over the whole network on each edit.
Nothing here is implemented, and the performance statements are expectations to be measured.

## Why this is easier than automatic remeshing

- Automatic quad remeshing has to choose where singularities go and how they connect. Here the
  drawn network supplies most of that layout.
- The tool therefore needs no cross field, cut graph, seamless parameterization or quantizer.
- The remaining global unknown is one integer per curve segment: its number of quad edges.

## Terms

- **Node**: a curve endpoint, crossing or junction.
- **Segment**: a piece of curve between two nodes. It carries one integer count `n >= 1`, which
  the regions on both sides share.
- **Region**: a connected piece of surface bounded by segments.
- **Corner**: a node where a region's boundary turns. A region's sides run between its corners,
  so one side can contain several segments.
- **Dual graph**: a graph with one node per region and one link per segment, joining the regions
  on either side of that segment.
- **Absorber**: an extra dual node standing for everything that is not filled, including unfilled
  regions and the space beyond the mesh boundary. It has no parity requirement.

## Pipeline

1. Project the stroke onto the surface, snap its ends, and split any segments it meets.
2. Update the regions, and find each region's corners.
3. Solve the segment counts over the whole network.
4. Choose a fill pattern for each region whose counts or corners changed.
5. Map the patterns onto the surface, then smooth and reproject the vertices.

## Solving the counts

### Constraint

A disk region can be filled with quads if and only if its total boundary count is even (a
practical fill also needs at least four boundary edges). Making every count even satisfies
every region, so a network without pinned counts always has a solution.

### Exact solve for parity and edge length

1. Give each segment the ideal count `length / target edge length`.
2. Give each segment a convex cost made of its distance from the ideal count and its distance from
   the previous count. Start from the cheapest integer.
3. Collect the regions whose boundary total is odd.
4. Weight each dual link by the extra cost of moving that segment to its cheapest count of the
   opposite parity.
5. Pair the odd regions by minimum-weight matching over shortest dual paths. A region may also
   pair with the absorber.
6. Switch the parity of every segment crossed by the chosen paths.

The result is optimal for this cost. A segment with the same region on both sides counts twice in
that region, so it never affects parity.

### Quality refinement

Parity guarantees a fill but not a good one. A second pass adds a cost per region, for example for
mismatched opposite sides or for counts that no simple pattern supports. These costs couple
several segments, so matching no longer applies and the pass uses local search:

- Change one segment by 2.
- Change every segment along a closed dual loop by 1.
- Change every segment along a dual path that starts and ends at the absorber by 1.

Each move preserves parity, so every intermediate state is valid and the search can stop at a time
budget. It finds a good solution rather than a guaranteed optimum.

### Stability while dragging

- The previous-count cost gives hysteresis, so counts do not flicker at rounding thresholds.
- Weighting that cost by distance from the cursor keeps changes near the edit.
- A user can pin a segment's count. Pins can make the network infeasible, in which case the tool
  reports the affected regions and the pins that surround them.

## Corners and singularities

- A drawn node is not necessarily singular. Its valence is the number of quads that meet there,
  summed over the corners of the surrounding regions. A four-way crossing is regular, and so is a
  T-junction whose straight side is treated as a pass-through.
- Corners start from an angle threshold with hysteresis, and the user can override them.
- The corner count fixes the net singularity inside a region. With convex corners only, a triangle
  needs a net valence-3 vertex, a four-sided region needs none, and a pentagon needs a net
  valence-5 vertex.
- A four-sided region with mismatched opposite sides typically gains a valence 3-5 pair.

## Filling a region

- **Four sides, matching counts**: a regular grid.
- **Three or five sides**: one central singular vertex, with a spoke to each side. Side `i` has
  count `s[i] = p[i-1] + p[i+1]`, where `p` holds the spoke lengths and indices wrap. The pattern
  works when the solved `p` values are positive integers. For a triangle, this means an even total
  with each side shorter than the other two combined.
- **Other cases**: patterns with more singularities, chosen by a cost on their number and placement.
- **Regions that are not disks**: an automatic cut, or a request for another curve.

## Geometry

- Each region is mapped from a flat polygon with one side per region side, for example with a
  harmonic map.
- The map depends on the boundary curves and corners, not on the counts. It can be cached, so a
  count change only re-evaluates the pattern.
- Dragging a curve rebuilds the maps only for the regions that touch it. This step is more likely to
  limit the frame rate than the integer solve.
- Large or strongly curved regions will show the most distortion. Smoothing and reprojection help,
  and adding a curve is the user's direct fix.

## Main risks

- Fill quality on awkward count combinations.
- Corner classification that disagrees with the user's intent.
- Visible popping when distant counts change.
- Map cost and distortion on large regions.

## Suggested build order

1. Curve network, region extraction and corner classification.
2. Exact parity solve with the previous-count cost.
3. Fills for three, four and five sides, with cached maps.
4. Quality refinement and pinned counts.
5. Six-sided regions, non-disk regions and wider pattern coverage.

## Related work

These are cited from memory and should be checked before being relied on.

- Takayama et al. 2013, "Sketch-Based Generation and Editing of Quad Meshes": the closest match to
  this tool.
- Takayama et al. 2014, "Pattern-Based Quadrangulation for N-Sided Patches": the fill step.
- Pietroni et al. 2021, "Reliable Feature-Line Driven Quad-Remeshing" (QuadWild): patch layouts with
  counts chosen by an integer program.
