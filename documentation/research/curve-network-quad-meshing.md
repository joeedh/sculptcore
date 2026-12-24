# Interactive quad meshing from a drawn curve network

Overview of a proposed tool. The user draws curves on a surface mesh, and the enclosed regions are
filled with quads while they draw. Nothing here is implemented. An adversarial review on 2026-12-24
tested an earlier version of this design, and its surviving findings are folded in below.

## Requirements

1. **Visual feedback during construction.** The user sees useful feedback while a stroke is
   unfinished, while curves dangle, and before any region is closed.
2. **Dynamic number of curve cuts.** Split counts are re-solved over the whole network in real time.
   Existing counts are not frozen. Pinning a count is an optional extra.

## Why this is easier than automatic remeshing

- Automatic quad remeshing has to choose where singularities go and how they connect. Here the
  drawn network supplies most of that layout.
- The tool therefore needs no cross field, cut graph, seamless parameterization or quantizer.
- The remaining global unknown is one integer per curve segment: its number of quad edges.

## Terms

- **Node**: a curve endpoint, crossing or junction. A closed loop without one gets a seam node.
- **Segment**: a piece of curve between two nodes. It carries one integer count `n >= 1`, which
  the regions on both sides share. A mesh boundary that closes a region also becomes segments.
- **Region**: an area enclosed by segments that is eligible for filling.
- **Sector**: the wedge of one region at one node. It stores how many quads meet there, from 1 to 4.
- **Side**: a run of segments between two sectors whose value is not 2.
- **Dual graph**: a graph with one node per region and one link per segment, joining the regions
  on either side of that segment.
- **Absorber**: an extra dual node standing for everything that is not filled, including the space
  beyond the mesh boundary. It has no parity requirement.

## Network representation

- Curves are stored as 3D polylines with surface normals, separate from the base mesh's topology.
  - Drawing never cuts the base mesh. Face walks would also need `thawTopo()`, because the
    mesh's topology is frozen after a brush stroke.
  - Anchoring curves to face indices would break under dyntopo and quad remeshing.
- Loops are found combinatorially, by sorting the segments around each node in its tangent plane
  and tracing the boundaries.
- Both sides of the first loop on a closed surface are enclosed. A signed-area test against the
  surface normals rejects the outer side.
- Tracing alone cannot detect an isolated loop inside a region, or a loop that wraps a handle. Both
  need a separate check (see Open questions).

## Pipeline

1. Project the stroke onto the surface as it is drawn.
2. Update the provisional network, its loops and its sector values.
3. Solve the counts.
4. Choose a fill pattern for each region whose counts or sectors changed.
5. Place the pattern's vertices, then smooth and project them onto the surface.
6. Commit the provisional network when the stroke ends.

Steps 1 to 5 run during the stroke, on a provisional copy of the network.

## Feedback while drawing

- **Tick marks**: every segment shows its solved count as ticks, including dangling segments and the
  stroke in progress. This gives feedback from the first stroke.
- **Ghost fill**: the tool predicts how the current stroke will close, using a temporary curve from
  its tip to a likely target. It solves and draws the resulting regions in a distinct style.
- **Dangling curves**: a curve that ends inside a region has that region on both sides, so it does
  not affect parity. The region keeps its fill, and the curve is drawn on top as a pending split.
- **Islands**: an isolated loop inside a region is filled itself. The outer region keeps its old
  fill, marked as out of date, until a curve connects the two or an automatic cut is available.
- **Failure**: a region that cannot be filled keeps its last valid fill and shows a warning.

## Visual presentation

The user draws polylines over the mesh and sees them as curves projected onto its surface, together
with a real-time preview of the quads. Both are overlays on the original mesh, which stays visible.

- **Draw order**: surface, translucent quad fill, quad edges, curves, then ticks and handles. The
  overlays test depth against the surface but do not write it, so this order decides which overlay
  is on top.
- **Depth bias**: each layer is biased toward the viewer, by slightly more than the layer below it.
  - The WebGPU equivalent of `polygonOffset` is `depthBias` with `depthBiasSlopeScale`. The slope
    term is needed at grazing angles.
  - WebGPU allows a nonzero bias only on triangles, so curves and quad edges are drawn as ribbons.
  - The bias stays small, so curves on the far side of a thin part do not show through.
- **Following the surface**: bias hides depth fighting, but it cannot fix a long segment or a large
  quad that cuts beneath a curved surface. Curves and preview quads are therefore subdivided for
  display and their points projected onto the mesh. These extra points are not part of the output.
- **Hidden parts**: the surface hides them by default. An optional x-ray mode shows them.
- **Render path**: the overlays draw with the mesh, as `LiteMesh`'s box-modeling overlays do. The
  `encodeOverlaysCB` path does not have the scene's depth, so it cannot hide them behind the mesh.

## Solving the counts

### Hard constraints

- Every count is at least 1.
- Every filled disk region has an even boundary total of at least 4. Evenness is necessary and
  sufficient for a quad mesh to exist topologically. The minimum rules out cases such as a two-sided
  region with counts (1, 1).
- Making every count even and large enough always works, so a network without pins always has a
  solution.

### Cost

- **Edge length**: the squared difference from the ideal count, `length / target edge length`.
- **Fill quality**: a cost per region for mismatched opposite sides, extra singularities and similar
  defects. It belongs in the main solve because edge length alone rarely gives regular fills. In a
  rough simulation of isolated four-sided regions, opposite sides matched in 16% of cases at about 8
  edges per side and in 3% at 20.
- **Change**: `w * abs(n - previous)`, where `previous` is the last solve's count.

### Algorithm

1. Start from the previous counts. New segments start at their rounded ideal count.
2. If any region is odd, repair parity by minimum-weight matching of the odd regions over shortest
   dual paths. A region may also pair with the absorber. A segment crossed by two paths switches
   parity twice, so it does not change.
3. Raise counts in steps of 2 where a region's total is below 4.
4. Reduce the full cost by local search. Each move preserves parity:
   - Change one segment by 2.
   - Change every segment along a closed dual loop by 1.
   - Change every segment along a dual path that starts and ends at the absorber by 1.

Matching is exact when the cost is a sum of convex per-segment terms, which a brute-force comparison
over 1500 random instances confirmed. The quality cost couples segments, so the full solve is a
heuristic. Bi-directed minimum-deviation flow is a candidate exact replacement.

### Stability

- The change cost uses an absolute difference so that repeated solves settle. By the triangle
  inequality, a converged result remains a local minimum when it becomes `previous`. A quadratic
  change cost lets counts creep while the pointer is still.
- `previous` refers to the last solve rather than to the start of the drag. A drag-start reference
  gives no hysteresis between frames, so a count can flicker near a rounding threshold.
- The weight `w` may grow with distance from the cursor, but it must be capped. Under the
  edge-length cost alone, a single step happens once the count is more than `(w + 1) / 2` from its
  ideal, and a step of 2 once it is more than `1 + w / 2` away. A large `w` would freeze distant
  counts and break requirement 2.
- Results still depend on the path of a drag, within that lag. A "recompute counts" action solves
  without the change cost.
- Some popping is unavoidable. A segment between two filled regions cannot change by 1 alone, so it
  either jumps by 2 or changes other segments with it. Fills should animate the transition.
- Pattern choice needs its own hysteresis, because interiors can otherwise pop when a region
  crosses a pattern's validity limit.

### Counts as document state

- Counts depend on history, so they are saved with the network and captured in undo snapshots.
  Redo restores the saved result instead of solving again.
- Search budgets are iteration counts in a fixed order, never wall-clock time, so results do not
  depend on machine speed. An unconverged search continues on the next frame and finishes on commit.
- A new node snaps to an existing tick when one is close, and the two halves inherit the exact
  counts. Otherwise the count is divided by length. Merged segments add their counts.
- Pins can make a network infeasible. The tool then reports the affected regions and the pins
  around them.

## Sectors and singularities

- A sector's value starts as its angle divided by 90 degrees, rounded and limited to 1 to 4, with
  hysteresis. The user can override it.
- An interior node's valence is the sum of its sector values, so a four-way crossing and a clean
  T-junction are both regular.
- For a disk region with sector values `q`, the interior sum of `4 - valence` equals
  `4 - sum(2 - q)`.
  - A triangle needs a net valence-3 vertex, and a pentagon needs a net valence-5 vertex.
  - An L-shaped region has five sectors of 1 and one of 3, so it needs no net singularity. Counting
    its inward corner as an ordinary corner would add two valence-5 vertices.
- Regions with a sector of 3 or 4 are split automatically by an internal helper curve.

## Filling a region

The fill set must cover every even total of at least 4 before dynamic counts are enabled. Otherwise
regions flip between filled and empty as counts move.

- **Four sides, matching counts**: a regular grid.
- **Three or five sides**: one central singular vertex, with a spoke to each side. Side `i` has
  count `s[i] = p[i-1] + p[i+1]`, where `p` holds the spoke lengths and indices wrap. The pattern
  works when the solved `p` values are positive integers. Counts (10, 5, 5) have an even total but
  fail, because one spoke has length 0.
- **Other counts on two to six sides**: a fallback in the style of Takayama et al. 2014, cached by
  reduced input. The paper reports about 30 ms per patch, which is too slow to run for many regions
  per frame.
- **No sides or one side**: virtual corners are added first. A smooth closed loop is the common case.
- **More than six sides**: split by helper curves.

## Geometry

- Vertices on a segment are placed once, by arc length, and both neighbouring regions use them. This
  keeps seams closed.
- Interior vertices start from a simple interpolation of the region's boundary. They are then
  smoothed and projected onto the surface, as in Takayama et al. 2013.
- The cost of smoothing and projection follows the number of output quads, with a logarithmic
  factor for the base mesh.
- A harmonic map per region was rejected as the default. It scales with the base mesh, and dragging a
  curve invalidates it on every frame. The litestl benchmarks report about 4 s to factor a related
  system with 500,000 rows. A map on a decimated proxy remains a fallback if distortion demands it.
- Projection can jump to the wrong sheet on thin parts, so it uses a normal filter.

## Fit with the codebase

Reusable:

- `findClosestPoint` (source/mesh/utils/closest_point.h) queries an existing `SpatialTree` and has a
  normal filter.
- `SpatialTree::castRay` handles stroke picking.
- `reprojectToSurface` (source/remesh/extract/reproject.h) shows the smooth-and-snap loop. It builds
  a new tree on every call, so live preview should not call it directly.

Missing:

- a curve-on-surface representation and its persistence
- the matching solver and local search
- the fill patterns
- a batched preview draw path, since the host's `makeDrawLine` creates one object per line
- pipeline depth bias, since the existing `polygonOffset` uniform is a constant shader offset with no
  slope term

## Open questions

- How to detect isolated loops and handle-wrapping loops cheaply without cutting the base mesh.
- How to predict a stroke's closure well enough that the ghost fill helps rather than distracts.
- Whether local search is good enough, or the flow-based solver is needed.
- Whether smoothing and projection hold up on large, thin or strongly curved regions.
- What US patent US9349216B2 claims. It shares its title with Takayama et al. 2013, and its claims
  should be reviewed before copying that tool's autocompletion or spine sketching.

## Suggested build order

1. Measure pattern smoothing, projection and a batched preview on a multi-million-triangle mesh in
   WASM. Revisit the geometry approach if this misses the frame budget.
2. Polyline network with open ends, sector values, and ticks on every segment.
3. Fill set that covers every even total of at least 4, including virtual corners.
4. Deterministic count solve with the quality and change costs, plus saved counts and undo.
5. Ghost fill, pending splits and island handling during a stroke.
6. Pins, automatic cuts for non-disk regions, helper curves for more than six sides and for inward
   corners.

## Related work

The review checked the first three entries against the papers. The other entries were not all read
in full, so check them before relying on the details.

- Takayama et al. 2013, "Sketch-Based Generation and Editing of Quad Meshes": the closest match for
  the interface. The user sets counts per side, and there is no global solve.
- Takayama et al. 2014, "Pattern-Based Quadrangulation for N-Sided Patches": covers two to six sides
  for any even total.
- Pietroni et al. 2021, "Reliable Feature-Line Driven Quad-Remeshing" (QuadWild): a global integer
  program with hard parity and soft regularity, on convex patches with three to six sides.
- Tarini 2021: closed-form fills that match the spoke formula above.
- Mitchell 1997: interval assignment, including dual-graph matching for even-sum constraints.
- Bi-directed minimum-deviation flow, 2023: reported to solve QuadWild's count problem exactly in a
  small fraction of its time.
