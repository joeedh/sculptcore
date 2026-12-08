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
  dual-segmentation quad extraction. On hold: its Phase 0 found that
  half-integer cones, not folds, cause the extractor's holes, so the cone-lattice
  plan comes first.
- [../quad-cone-lattice-2026-12-06-1158.md](../quad-cone-lattice-2026-12-06-1158.md):
  locks every cone to the integer lattice in M5 quantization. Its Phase 0c found
  M5's seam transitions rotated the wrong way at every cone; that is fixed, and
  the filtering-tier gates listed in its follow-ups need re-checking.
- [../quad-closure-elimination-2026-12-07-2330.md](../quad-closure-elimination-2026-12-07-2330.md):
  eliminates M5's loop-closure and cone constraints exactly before rounding, so
  cone positions and the cut's free cycles are the only integers rounded and
  every side translation is derived. Built behind `quant_eliminate` (off by
  default); its Phase 4 gate failed on folds, holes and time.
- [../quad-remeshing-next-steps-2026-12-08-0358.md](../quad-remeshing-next-steps-2026-12-08-0358.md):
  candidate next steps after the cone-lattice, elimination, Tier-5 and Tier-9
  work, with evidence, cost and a suggested order. Revised the same day with a
  section on what can be guaranteed and one on the seamless-map stage.
