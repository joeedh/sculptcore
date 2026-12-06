# Quad-Remesh Filtering & Robustness — Tiered Implementation Plan

Prefiltering / filtering / robustness improvements for the quad remesher
(`source/remesh/`), targeting **organic / Meshy-generated**, **scanned /
photogrammetry**, and **messy character** meshes, with **adaptive density**.
CAD / hard-surface is *not* a primary target — which is why feature-graph
cleanup is the last *filter* tier.

Background and trade-off analysis:
[research/quad-remeshing-filtering.md](../../research/quad-remeshing-filtering.md).
Shipped pipeline being extended: [quad-remeshing.md](../../quad-remeshing.md).

**Process:** each tier is implemented, tested, then **paused for review** before
the next begins. Tiers are additive. Knob defaults are decided per knob on merit
at the tier's review gate — correctness-critical passes (e.g. Tier 3b gradation)
default **on**; destructive cleanup (Tier 1 triage) defaults **off** until
validated. Each tier's param table records the chosen default.

The tiers live in separate files:
[Tiers 0 to 4](filtering-tiers-0-4.md), [Tiers 5 and 6](filtering-tiers-5-6.md),
[Tiers 7 and 8](filtering-tiers-7-8.md) and [Tier 9](filtering-tier-9.md).
[index.md](index.md) lists every quad remesher plan.

## Roadmap & rationale

The derivative-order hierarchy (positions 0th, normals 1st, curvature 2nd) makes
the cross field the noisiest stage, so the *filter* budget goes on the derived
field, not geometry. But for **messy character meshes**, two non-filter concerns
dominate quality and so come first: you can't tell if a filter helped without
**metrics**, and bad input **topology** poisons every later stage.

| Tier | Theme | Kind | Why here |
|---|---|---|---|
| **0** | Quality metrics + ugly-char corpus + stats plumbing | measurement | Can't evaluate any later tier without it; unblocks the capstone's retry decisions. |
| **1** | Input triage / repair (scoped) | topology | Garbage topology poisons curvature→field→param. Biggest lever for *messy* inputs. |
| **2** | Curvature tensor filtering + integration radius | field filter | Highest-leverage low-risk denoise for organic+scanned; no geometry change. |
| **3** | Auto curvature-density + gradation limiting | sizing | Generates a size field (small at face/folds, large on torso) + bounds its per-edge growth ratio. |
| **4** | Smoothness/alignment master knob | field filter | Dial smoothness up to suppress noise-born singularities. |
| **5** | Singularity pair cancellation | field cleanup | Removes residual +k/−k clutter Tier 2 didn't eliminate. Gated on whether it's needed. |
| **6** | Boundary / thin-part / component policy | topology policy | Eyelids, mouth holes, cuffs, accessories, double-sided sheets — a big character lever. |
| **7** | Feature-graph hysteresis + pruning | field filter | **Last filter tier** (CAD off-target). Cleans noisy hard constraints. |
| **8** | Retry/robustness policy + presets | orchestration | Capstone: turns knobs into an automatic policy; needs Tier 0 metrics + all knobs. |
| **9** | Field-aligned input pre-remesh | geometry (input) | The only tier that remeshes the *input triangulation* — cleans its flow before the field solve. **Exec order: early** (after Tier 1, before Tier 2); numbered last to avoid renumbering in-flight tiers and so it can use Tier 2's smoothed curvature + Tier 0's metrics. |

## Per-param surface area (repeats whenever a `RemeshParams` field is added)

1. `source/remesh/remesh_params.h` — field + default + ≤3-line doc comment.
2. `source/remesh/bindings.cc` — `BIND_STRUCT_MEMBER(st, <field>)`.
3. The owning **stage** struct (e.g. `CrossFieldParams` in `field/cross_field.h`,
   `QuantizeParams` in `quantize/quantize_ilp.h`) + its consumer `.cc`.
4. `source/remesh/remesh.cc` — thread `params.<field>` into the stage struct.
5. `source/remesh/cli/remesh_cli.cc` — `--flag` parse + pass-through + usage line.
6. `source/debug/remesh_app.cc` — `runRemesh` arg builder, `get_params` print,
   `set_param` handler.
7. `source/debug/remesh_ui.cc` — one ImGui widget.
8. `scripts/lite-mesh/litemesh.ts` — `opts.<camelCase>` mapping (host TS path).
9. **`scripts/lite-mesh/litemesh_ops.ts`** — `QuadRemeshLiteMeshOp` declares its
   **own** input properties (`tooldef().inputs`) and its `exec` **always passes
   every field**, overriding the bound struct's defaults (class doc at
   `litemesh_ops.ts:585`). Add a property here *and* in the exec mapping. Its
   defaults already **diverge** from C++ (e.g. `useSharpFeatures`/`reproject`);
   for each new knob explicitly decide whether the **C++ default** or an
   **app-UI default** is authoritative, and document it inline.

**Defaults:** decided per knob at its tier's review gate, not by blanket rule.
Destructive cleanup (Tier 1 triage) stays **off** until gate 1 validates it on
the corpus; correctness-critical filters (e.g. Tier 3b gradation in the pre-pass)
default **on**.

---

## Cross-tier closeout (once, at the end)

**DONE 2026-06-12 — see the gate-8 decision in [filtering-tiers-7-8.md](filtering-tiers-7-8.md) for the item-by-item results.**

- Update the **Parameters** table in [quad-remeshing.md](../../quad-remeshing.md) and
  the CLI `--help` block with every new flag.
- `node make.mjs build native && node make.mjs test native` green; `npx tsgo
  --noEmit` clean if `litemesh*.ts` changed.
- WASM smoke (`node make.mjs build wasm`) — `RemeshParams` crosses the seam, so
  every new field must be in `bindings.cc`.
- Strip remaining `CLAUDENOTE:` comments; keep only permanent ≤3-line notes.
