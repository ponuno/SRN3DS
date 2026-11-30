# Terrain multi-pass resource proposals

Status: **validated data and host tooling only (2026-11-29).** No TEV
instructions were invented, no runtime path was added, and no terrain plan was
draw-enabled. The committed result is **103 resource-envelope-valid proposals,
0 runtime-valid, 0 executable**.

## 1. Re-derived census

The census was rebuilt with the pack's existing
`classify.build_refusals(terrain_classes.json, planned_hashes)` rather than by
copying the audit's counters. The generated refusal rows and
`source_table_sha256` agree byte-for-byte with `refusals.json`.

| Scope | Hashes | Chunks | `needs_multipass` | `stage_budget` |
|---|---:|---:|---:|---:|
| Full committed classification | 247 | 327 | 228 / 300 chunks | 19 / 27 chunks |
| Existing offline `plans.json` | 138 | 190 | — | — |
| Remaining refusals | 109 | 137 | **103 / 131 chunks** | **6 / 6 chunks** |

There is **no disagreement** with the supplied 2026-11-27 audit counts:
terrain has 138 offline plans, 0 draw-enabled plans, 0 runtime paths, 247 census
hashes and 109 remaining refusals. The often-quoted 228/19 pair describes the
full classification table *before* the 138 approximation plans are removed.

All 103 remaining `needs_multipass` hashes are `terrain.height_layers`, each
reads four sampler registers (`s0..s3`), and each has a static non-texture
instruction lower bound of 27..116. Forty-eight contain `rep`/`ifc` control
flow. Every hash has at least one original `def` register outside `c0..c7` and
at least one non-LDR value; nothing is silently clamped or quantized. A literal
`def` register number is not itself an external bind: the rejection is the
non-LDR value and the absent generic float4 materialisation path.

## 2. Why a separate proposal file

`source/shader_packs/terrain/multipass_plans.json` uses the new
`terrain-multipass-proposal/1` schema. It does **not** extend `plans.json`:

* `plans.json` is the `d9-shader-plan-v1` catalogue consumed by the approximation
  generator and generated runtime-table tooling. Its 138 rows intentionally
  remain single-pass approximations.
* A refusal hash is not a translated runtime plan. Putting these rows in
  `plans.json` would change coverage semantics and could invite accidental
  table generation or promotion.
* The proposal schema can explicitly say `stage_data: null`,
  `quality: proposal_only`, `executable: false` and name missing state. A
  runtime-plan schema must not pretend those reservations are TEV semantics.

No C file, generated `*_table.inc`, manifest counter or existing terrain plan
was changed.

## 3. Method

### Existing machinery reused

* `classify.build_refusals` re-derives the 103-hash work set.
* `tools/shaders/runtime_audit.py` supplies the shared six-stage, three-unit,
  eight-constant and four-pass descriptor limits and stage encoding checks.
* `tools/shaders/tev_sched.py` supplies the TEV source/function constants used
  by the validator (including stage-0 `PREVIOUS` and texture-source checks).
* `source/shader_packs/multipass_split_report.json` is lighting-only and uses
  the adapter's current two-texture limit. It is context, not terrain data.

`tev_sched.plan_shader` was **not** used to fabricate terrain stages. The
committed terrain table contains opcode histograms, not the instruction stream
needed to build its expression DAG. The scheduler's approximation path also
deliberately drops extra textures (`_drop_extra_textures`), which is not a
multi-pass decomposition. The checked canonical `E:\host_sm3` corpus and the
pack-default `F:\Skyrim\Data` archive were absent; this task did not open or
extract a retail archive.

### Conservative resource envelope

PICA has three texture units. The proposal reserves unit 2 for the previous
pass's intermediate, leaving two source samplers per shard:

* shard 0: `s0 -> unit 0`, `s1 -> unit 1`;
* shard 1: `s2 -> unit 0`, `s3 -> unit 1`;
* pass 1 has no previous intermediate; later passes bind it on unit 2.

For stage lower bound `D`, each shard receives `ceil(D/6)` consecutive windows
of at most six reserved TEV stage slots. The proposed organization is therefore

```text
P = ceil(4/2) * ceil(D/6) = 2 * ceil(D/6) passes
```

This is a **conservative resource envelope, not a proved minimum**. The
committed refusal's `minimum_passes: 2` is only the texture-only calculation
`ceil(4/3)`; it ignores both the stage lower bound and the accumulator's texture
slot. A real DAG scheduler may overlap or eliminate work, but no such proof is
committed.

Each pass conservatively references the `original_defs` constant set. Actual
per-pass liveness is unavailable, so the proposal lists every original `def`
register instead of inventing a smaller set. Non-final passes alternate
`terrain_rt_a`/`terrain_rt_b`, avoiding read/write feedback; the final pass
writes `guest_color_target`. The proposed UV is texcoord 0 and the proposed
sampler type is 2D, both explicitly marked `proposed_unmeasured` and rejected
until a material contract proves them.

### Totals

| Proposed passes | Hashes |
|---:|---:|
| 10 | 1 |
| 14 | 1 |
| 16 | 2 |
| 18 | 2 |
| 20 | 6 |
| 22 | 5 |
| 24 | 10 |
| 26 | 15 |
| 28 | 11 |
| 30 | 14 |
| 32 | 19 |
| 34 | 4 |
| 36 | 5 |
| 38 | 4 |
| 40 | 4 |
| **Total** | **103 hashes / 2,916 passes** |

## 4. Representative pass tables

`W` is the number of six-work-item windows per shard. Every window is repeated
once for `s0/s1` and once for `s2/s3`. All passes use the listed original `def`
set; units 0/1 are source samplers and unit 2 is the preceding RT after pass 1.

### `terrain.multipass.ccbc7892` — `D=27`, `W=5`, 10 passes

Full SHA-256 starts `ccbc78925ca05e3a`; constants: `c9=(0.08,-0.04,2,-1)`.

| Pass | Shard | Work items / reserved stages | Read -> write |
|---:|---|---|---|
| 1 | s0/s1 | 0..5 / 0..5 | none -> `terrain_rt_a` |
| 2 | s0/s1 | 6..11 / 0..5 | `terrain_rt_a` -> `terrain_rt_b` |
| 3 | s0/s1 | 12..17 / 0..5 | `terrain_rt_b` -> `terrain_rt_a` |
| 4 | s0/s1 | 18..23 / 0..5 | `terrain_rt_a` -> `terrain_rt_b` |
| 5 | s0/s1 | 24..26 / 0..2 | `terrain_rt_b` -> `terrain_rt_a` |
| 6 | s2/s3 | 0..5 / 0..5 | `terrain_rt_a` -> `terrain_rt_b` |
| 7 | s2/s3 | 6..11 / 0..5 | `terrain_rt_b` -> `terrain_rt_a` |
| 8 | s2/s3 | 12..17 / 0..5 | `terrain_rt_a` -> `terrain_rt_b` |
| 9 | s2/s3 | 18..23 / 0..5 | `terrain_rt_b` -> `terrain_rt_a` |
| 10 | s2/s3 | 24..26 / 0..2 | `terrain_rt_a` -> guest target |

### `terrain.multipass.2f1cd3bf` — median `D=83`, `W=14`, 28 passes

Full SHA-256 starts `2f1cd3bf61dd471b`; constants:
`c18=(0.08,-0.04,2,-1)`.

| Passes | Shard | Work-item windows | Final window |
|---:|---|---|---|
| 1..14 | s0/s1 | 0..5, 6..11, ..., 72..77 | pass 14: 78..82 / stages 0..4 -> `terrain_rt_b` |
| 15..28 | s2/s3 | 0..5, 6..11, ..., 72..77 | pass 28: 78..82 / stages 0..4 -> guest target |

### `terrain.multipass.510fc549` — `D=116`, `W=20`, 40 passes

Full SHA-256 starts `510fc549a868143a`; constants:
`c24=(0.08,-0.04,2,-1)`.

| Passes | Shard | Work-item windows | Final window |
|---:|---|---|---|
| 1..20 | s0/s1 | 0..5, 6..11, ..., 108..113 | pass 20: 114..115 / stages 0..1 -> `terrain_rt_b` |
| 21..40 | s2/s3 | 0..5, 6..11, ..., 108..113 | pass 40: 114..115 / stages 0..1 -> guest target |

These tables reserve resources only. `stage_data` is null in every committed
pass because the instruction-to-TEV lowering does not exist.

## 5. What validates, and what is rejected

The validator separates the arithmetic/resource envelope from the executable
port contract. It checks:

* exact coverage of the 103 refusal hashes and source hashes;
* consecutive, non-overlapping stage windows, at most six stages per pass;
* source-sampler partitions, unique physical units, at most three hardware
  units, and consistent sampler/unit assignments;
* previous-RT producer/consumer agreement, ping-pong targets and no feedback;
* resolved per-pass depth/guest-state contracts;
* at most eight constants, valid registers/values and no silent quantization;
* when `stage_data` is supplied, the shared TEV encoding checks, stage-0
  `PREVIOUS` refusal and bound texture-source units;
* the current port's four-pass/two-texture limits and named missing state.

**Validated:** all 103 proposals have internally consistent resource envelopes;
all 2,916 pass rows stay within six stages/three units/eight constants. The
validator also accepts a synthetic supported one-pass/one-texture fixture,
proving that acceptance is not hard-coded.

**Rejected:** all 103 executable contracts. `reason_counts` in the JSON counts
hashes carrying each code.

| Named reason | Hashes | Missing state / artifact |
|---|---:|---|
| `pass_count_exceeds_port_limit` | 103 | `larger_pass_dispatch` (10..40 > 4) |
| `port_texture_unit_budget_exceeded` | 103 | `third_texture_binding` (adapter materialises 2) |
| `per_pass_texture_rebinding_missing` | 103 | `per_pass_texture_handles` |
| `per_pass_render_target_binding_missing` | 103 | `per_pass_render_target` |
| `intermediate_texture_feedback_missing` | 103 | `sampleable_intermediate_feedback` |
| `tev_stage_semantics_missing` | 103 | `terrain_stage_lowering` |
| `pass_composition_unresolved` | 103 | `pass_composition_program` |
| `depth_contract_missing` | 103 | `per_pass_depth_contract` |
| `named_float4_constant_bank_missing` | 103 | `generic_float4_constant_bank` |
| `non_ldr_constant_value` | 103 | `generic_float4_constant_upload` |
| `external_constant_register_map_missing` | 103 | `guest_constant_register_map` |
| `texture_coordinate_contract_missing` | 103 | `measured_per_sampler_uv_contract` |
| `sampler_type_contract_missing` | 103 | `measured_sampler_type_contract` |
| `normal_basis_prebake_missing` | 103 | `normal_basis_prebake` |
| `material_contract_missing` | 103 | `terrain_material_contract` |
| `unsupported_opcodes_lowering_missing` | 103 | `opcode_lowering` |
| `control_flow_lowering_missing` | 48 | `control_flow_lowering` |
| `intermediate_precision_unproved` | 103 | `hdr_intermediate_or_measured_error` |

The regression test also mutates valid input and requires these specific
negative results: `stage_budget_exceeded` (7 stages),
`texture_unit_budget_exceeded` (4 units),
`texture_slot_reused_inconsistently` (duplicate slot),
`texture_sampler_shard_mismatch` (wrong sampler in a slot),
`intermediate_producer_mismatch`, `constant_window_exceeded` (9 constants),
`constant_register_outside_generic_window` (external c9), `stage0_reads_previous`,
and `texture_source_unit_unbound`.

The constant window is eight descriptor slots. The menu-only `c0..c7` external
bank and internal ambient `c8` fold documented in `PICA_BACKEND.md` are not a
general terrain float4 upload path.

## 6. Reproduce and test

```powershell
python source\shader_packs\terrain\multipass.py
python source\shader_packs\terrain\multipass.py --check
python source\shader_packs\terrain\multipass.py --validate
python tests\terrain_multipass_test.py
python source\shader_packs\terrain\test_terrain_classes.py
python source\shader_packs\terrain\test_approximate_plans.py
python tests\world_shader_audit_test.py
```

`--validate` intentionally exits 1 while proposals are rejected and prints the
named reason histogram. `--check` exits 0 when the committed data and its
rejection record are reproducible.

### Host verification (2026-11-29)

The independent read-only tests ran concurrently (five worker processes on the
8-logical-CPU workstation); these are per-process wall times, not CPU times.

| Command | Summary | Wall |
|---|---|---:|
| `terrain/multipass.py` (regenerate) | 103 proposals / 131 chunks / 2,916 passes written | 0.824 s |
| `tests/terrain_multipass_test.py` | 29,282 checks, 0 failures; 103 proposals / 2,916 passes | 0.531 s |
| `terrain/test_terrain_classes.py` | 8 tests OK, 1 skipped (canonical IR absent) | 0.351 s |
| `terrain/test_approximate_plans.py` | 8 tests OK, 1 skipped (retail archive absent) | 0.330 s |
| `tests/world_shader_audit_test.py` | 21 checks, 0 failures; 18 world draws / 18 runtime paths | 0.664 s |
| `terrain/multipass.py --check` | PASS; 103 proposals reproducible and correctly rejected | 0.509 s |
| `terrain/multipass.py --validate` | 103 rejected / 103 resource-valid / 0 executable; expected exit 1 | 0.451 s |

`python -m py_compile source/shader_packs/terrain/multipass.py tests/terrain_multipass_test.py`
also completed without output. No engine,
Azahar, hardware or full-suite run was performed.

## 7. Explicitly not claimed

* No emitted TEV stage semantics or instruction-to-stage mapping.
* No minimum pass count, original-shader equivalence, pixel parity, numeric
  error bound, compression ratio, frame rate or fill-rate measurement.
* No proof that RGBA8 intermediates preserve HDR/intermediate precision.
* No measured sampler roles, UV routing, external constant register map or live
  material binding.
* No renderer rewrite, runtime dispatch, texture-handle/target-binding support,
  Azahar run, hardware run, engine frame or new draw path.
* No change to `draw_enabled`, `runtime`, `GetDeviceCaps`/`DevCaps`, generated
  runtime tables or the existing 138 approximation plans.
