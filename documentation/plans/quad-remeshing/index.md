# Quad Remesher Plans

This folder holds the two main quad remesher plans, each split into several
files. The shipped implementation is described in
[../../quad-remeshing.md](../../quad-remeshing.md).

## Implementation plan (milestones M1 to M6, complete)

- [implementation-overview.md](implementation-overview.md): context, status,
  critical files, module layout and attribute schema.
- [implementation-milestones.md](implementation-milestones.md): milestones M1
  (curvature and features) through M6 (quad extraction and reprojection).
- [implementation-testing-and-integration.md](implementation-testing-and-integration.md):
  testing strategy, key references, risks, and integration with the host repo.

## Filtering and robustness plan (Tiers 0 to 9, complete)

- [filtering-overview.md](filtering-overview.md): goals, the tier roadmap, the
  checklist for adding a `RemeshParams` field, and the cross-tier closeout.
- [filtering-tiers-0-4.md](filtering-tiers-0-4.md): quality metrics and corpus,
  input triage, curvature smoothing, automatic density, and the smoothness knob.
- [filtering-tiers-5-6.md](filtering-tiers-5-6.md): singularity pair
  cancellation, and the boundary, thin-part and component policy.
- [filtering-tiers-7-8.md](filtering-tiers-7-8.md): feature-graph hysteresis,
  and the retry policy and presets.
- [filtering-tier-9.md](filtering-tier-9.md): the field-aligned input
  pre-remesh.

## Related plans

- [../miq.md](../miq.md): MIQ rounding and quantizer performance work.
- [../quad-dual-extraction-2026-12-05-2328.md](../quad-dual-extraction-2026-12-05-2328.md):
  dual-segmentation quad extraction (draft).
