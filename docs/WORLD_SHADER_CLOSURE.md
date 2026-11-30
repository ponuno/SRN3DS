# World shader closure (terrain, lighting, skinning, sky/water, blit/post)

Status: **static audit, gate wired, eight world runtime paths added
(2026-11-27).** This is the world-pack companion to
`docs/MENU_SHADER_CLOSURE.md` §0. It changes neither
`GetDeviceCaps`/`DevCaps` nor the renderer, and it claims no frame. Every
number below is re-derived from committed catalogs and the generated C tables;
`python tools/shaders/world_runtime_audit.py` is the single source.

## 0. Plan → runtime path

`tools/shaders/world_runtime_audit.py` reuses the global
`runtime_audit.py` parsers/validators and scopes them to the five world packs.
For every plan it joins:

* the pack catalog (`source/shader_packs/<pack>/plans.json`),
* pack plans reached from `docs/shader_plans.json` (the runtime rows that live
  in the shared document, e.g. `menu.composite.ps` for `blit_post`),
* `source/d3d9_pica_vs_*_table.inc` (exact-hash PICA VS + embedded `.shbin`),
* `source/d3d9_shader_plan_table.inc` (generated TEV/pica_vs descriptors),
* `source/shader_packs/<pack>/manifest.json` and `docs/shader_coverage.json`.

A `draw_enabled: 1` row passes only with `runtime: 1` (when claimed) **and** a
validated artifact: an exact-hash DVLB program whose pinned SHA-256 matches the
plan emitter, or a generated TEV descriptor whose own `draw_enabled` is 1.
TEV stages/passes/constant binding/textures and PICA VS lengths/registers/
varyings (≤ 7)/uniform bank (≤ c31) are validated in the same pass.

`tests/world_shader_audit_test.py` fails on an unmatched draw row, an invalid
descriptor, a draw-disabled plan with no stated reason, a manifest/plan
mismatch, or a coverage counter that disagrees with the committed plans. It is
registered in `tools/run_host_tests.ps1` and includes a negative check: deleting
the TEV row for `menu.composite.ps` must make the audit report it unmatched.

`tests/blit_vs_runtime_test.py` adds the byte-level gate for the six new
fullscreen-quad programs: DVLB/DVLE/DVLP, pinned SHA-256, main word count, and
(when a retail archive is mounted) a re-run of the 64-sample IR↔PICA
differential whose re-emitted `.shbin` must equal the committed bytes.

## 1. Per-pack summary

`plans` counts pack-owned rows plus the shared `docs` rows reachable from that
pack's census; `remaining` is `plans - runtime` (all explicitly
`draw_enabled: 0`, with a note). `refused` is the number of census hashes in the
pack that have no plan row at all.

| Pack | Plans | Draw-enabled | Runtime paths | Remaining (offline-only) | Census hashes | Refused |
|---|---:|---:|---:|---:|---:|---:|
| `terrain` | 138 | 0 | 0 | 138 TEV | 247 | 109 |
| `lighting` | 237 | 7 | 7 | 123 VS + 107 TEV | 4,991 | 4,754 |
| `skinning` | 202 | 4 | 4 | 104 VS + 94 TEV | 1,194 | 992 |
| `sky_water` | 45 | 0 | 0 | 45 TEV | 45 | 0 |
| `blit_post` | 69 | 7 | 7 | 2 VS + 59 TEV + 1 docs contract | 69 | 0 |
| **Total** | **691** | **18** | **18** | **673** | **6,546** | **5,855** |

`691 plans + 5,855 refused = 6,546 census hashes`; the five world packs
partition their census exactly. The global report is unchanged at
`6,659 hashes / 6,542 translated / 95 draw-enabled / 22 refused`; eight
census hashes moved from `translated` to `draw-enabled`.

Scope note: these 95 draw-enabled / 18 world runtime paths come from the
world-pack-only audit (`tools/shaders/world_runtime_audit.py`).  The
128 draw-enabled / 128 runtime paths / 30 PICA VS quoted in
`MENU_SHADER_RUNTIME.md` §4.1 are the menu-side closure view of the shared
`docs` + pack catalogs (`tools/shaders/runtime_audit.py`).  Different catalogs
and scopes; neither number replaces the other.

### Runtime rows (the only world draws that claim a path)

| Plan | Kind | Path | Proof |
|---|---|---|---|
| `lit.vs.0c1d7df0` | PICA VS | exact hash, 8 uniform rows | 3 varyings |
| `lit.vs.2516943c` | PICA VS | exact hash, 4 uniform rows | position only |
| `lit.vs.5b644ad2` | PICA VS | exact hash, 4 uniform rows | position only |
| `lit.vs.d156a5a0` | PICA VS | exact hash, 4 uniform rows | position only |
| `lit.vs.de0f8a34` | PICA VS | exact hash, 9 uniform rows | 3 varyings |
| `lit.vs.fffecd8a` | PICA VS | exact hash, 8 uniform rows | 3 varyings |
| `skin.vs.20f4db07` | PICA VS | exact hash, 16 rows (12 bone + WVP) | 2 varyings |
| `skin.vs.60dbd11a` | PICA VS | exact hash, 17 rows (12 bone + WVP) | 3 varyings |
| `skin.vs.f8ffaecd` | PICA VS | exact hash, 16 rows (12 bone + WVP) | 1 varying |
| `menu.composite.ps` | TEV | generated plan-table row | 1 stage, 1 texture |
| `blit.vs.c7ef0cd4` | PICA VS | `blit` table, c0, 248 B | 38 chunks |
| `blit.vs.31d368ce` | PICA VS | `blit` table, c0, 248 B | 10 chunks |
| `blit.vs.57e51db9` | PICA VS | `blit` table, c0..c3, 248 B | 3 chunks |
| `blit.vs.d48c8642` | PICA VS | `blit` table, c0..c5, 248 B | 2 chunks |
| `blit.vs.ce758c79` | PICA VS | `blit` table, c0..c2, 284 B | 1 chunk |
| `blit.vs.d6896494` | PICA VS | `blit` table, c0..c1, 292 B | 1 chunk |
| `lit.vs.b3a9babe` | PICA VS | `wide` table, c0, 400 B | 16 chunks, t2/t3 → tc0/tc1 |
| `skin.vs.8513aaac` | PICA VS | `wide` table, 17 rows, 636 B | 16 chunks, t2/t3 → tc0/tc1 |

`menu.composite.ps` is a shared `docs` row reachable from a `blit_post` census
hash. There is still no `terrain`/`sky_water` runtime draw.

## 2. The six new fullscreen-quad paths

Generator: `python tools/blit_vs_emit.py --data <Data>`. It reuses the
skinning/lighting emitter and verifier (`source/shader_packs/skinning/
pica_vs_emit.py`) as a library; it does not fork the ISA lowering.

For each `pica_vs` row in `source/shader_packs/blit_post/plans.json`:

1. decode the retail `Skyrim - Shaders.bsa` chunk to canonical vs_3_0 IR;
2. lower outputs to PICA's `position`/`texcoord0..2` (`lower_varyings`);
3. run 256 deterministic samples of IR vs emitted PICA, requiring
   `max |dpos| <= 1e-4` and every kept varying within the same bound;
4. compile with the real picasso assembler and pin the `.shbin` SHA-256.

Only programs the *existing generic loader* can bind are promoted
(`draw_enabled: 1`, `runtime: 1`): inputs `position`+`texcoord0`, one
`texcoord0` varying, identity uniform bank, no dropped output. Promoted rows
live in `source/d3d9_pica_vs_blit_table.inc` /
`..._blit_shbin.inc` and are admitted by `d9_pica_vs_count/at/lookup` in
`source/d3d9_pica_vs.c`.

| Plan (exact vs_3_0 SHA-256) | Chunks | Uniform rows | `.shbin` bytes | Pinned `.shbin` SHA-256 |
|---|---:|---:|---:|---|
| `blit.vs.c7ef0cd4` `c7ef0cd44146…` | 38 | 1 | 248 | `73432d9f1218…` |
| `blit.vs.31d368ce` `31d368cecad5…` | 10 | 1 | 248 | `73432d9f1218…` |
| `blit.vs.57e51db9` `57e51db9dfcc…` | 3 | 4 | 248 | `69f5212e685f…` |
| `blit.vs.d48c8642` `d48c8642ffa0…` | 2 | 6 | 248 | `3976efb6c48c…` |
| `blit.vs.ce758c79` `ce758c790d96…` | 1 | 3 | 284 | `7767e7e3ceee…` |
| `blit.vs.d6896494` `d68964943e95…` | 1 | 2 | 292 | `5a9b287a19f8…` |

`c7ef0cd4` and `31d368ce` are different D3D bytecode hashes that lower to the
same PICA program and therefore the same `.shbin` bytes; both keys are kept
because the runtime lookup is exact-hash. Total added embedded bytes: 1,568.

Two `blit_post` VS stay `draw_enabled: 0` with a named limitation:

* `blit.vs.4d155cd6` (1 chunk) writes `texcoord1`;
* `blit.vs.c43418bb` (3 chunks) writes `texcoord1,2` and drops `texcoord3,4`.

Both are emitted and numerically verified (`max |dpos| = 0`) but
`d9_pica_vs_declare` binds usage index 0 of each attribute only, so promoting
them would silently feed the PS the wrong varying. They need a wider varying
loader plus a paired PS contract, not a counter change.

## 2b. Wide-varying paths (paired PS rank contract)

`tools/vs_wide_emit.py` promotes the two 16-chunk VS that write D3D
TEXCOORD2/TEXCOORD3:

| Plan | Chunks | Bank | `.shbin` bytes | Pinned SHA-256 | Map |
|---|---:|---|---:|---|---|
| `lit.vs.b3a9babe` | 16 | identity, 5 rows | 400 | `ad58098a97d8…` | t2→tc0, t3→tc1 |
| `skin.vs.8513aaac` | 16 | 4-bone, 17 rows | 636 | `9419e3ca6835…` | t2→tc0, t3→tc1 |

The rank rule is shared with the PS side: the retail PS family in
`shadersfx\shaders001.fxp` that samples exactly `{t2,t3}` (12 distinct blobs,
e.g. `ui.ps.a5712176`) already stores `textures[].texcoord_reg = 1` for t3.
The VS packs the same ascending rank, so `t2` and `t3` arrive on the slots
the PS reads. The plan keeps `varying_map`/`contract_outputs`, states
`paired_ps_texcoord_rank_map` as a precondition, and is `quality: exact`
because the component values are unchanged (the same rule the skinning packed
representatives use).

The loader itself is widened in the same pass: `D9PicaVsAttr` now carries a
D3D `usage_index`, and `d9_pica_vs_declare` matches `TEXCOORDn` against the
declaration's `TEXCOORDn` instead of always index 0. That unlocks the 15
emitted-verified lighting/skinning VS that read `TEXCOORD1..4` once their
output envelope and PS pair are certified; none is promoted by this change.
`pica_vs_runtime_smoke` covers both directions (TEXCOORD1 binds, TEXCOORD0
does not satisfy a TEXCOORD1 input).

## 2c. Wide VS certification (15 loader-ready programs)

`tools/vs_wide_certify.py` re-derives, for every emitted-verified world VS that
reads `TEXCOORD1..4`, the envelope, the 256-sample differential and every
retail PS that shares its technique key. The committed record is
`source/shader_packs/wide_vs_certification.json`; a test fails if a program is
draw-enabled with a non-`ok` verdict.

**0 of 15 are promotable today.** The loader is ready, but no pair is a full
runtime path:

| Blocker | Programs | Exact cause |
|---|---:|---|
| `ps_reads_color1` | 6 | paired PS samples COLOR1; PICA TEV has one primary colour and the VS packs/drops it |
| `vs_attr_source_unsupported` | 4 | stale certifier verdict (4 rows still in `wide_vs_certification.json`): it flags every VS reading TANGENT0/BINORMAL0 (D3D usage 6/7); its stated reason "`D9SkinVertex` has no source field" no longer matches the code (see below) |
| `ps_not_runtime` | 3 | paired PS is refused or draw 0 (`bda33984`, `8fce433c`) |
| `no_ps_partner` | 2 | no PS chunk shares the technique key |

Verified against `source/d3d9_pica_vs.h` / `d3d9_pica_vs.c` at this base:
`D9_PICA_VS_ATTR_NORMAL = 5`, `TANGENT = 6`, `BINORMAL = 7` are **attribute ids**
(alongside POSITION 0, BLENDWEIGHT 1, BLENDINDICES 2, TEXCOORD 3, COLOR 4;
`D9_PICA_VS_MAX_ATTRS = 16`).  `attr_usage()` maps them to D3D usage 3/6/7,
`d9_pica_vs_declare()` matches declaration elements by that usage, and
`attr_source()` reads `D9SkinVertex.nx` / `.tx` / `.bx`.  `D9SkinVertex` now has
`tx,ty,tz` and `bx,by,bz` (`source/d3d9_vertex.h`), and `fetch_plain()` in
`source/d3d9_core.c` decodes TANGENT0/BINORMAL0 on the non-skinned PICA VS
fetch path; the skinned fetch still leaves those three floats zero.  So the old
`vs_input_not_loadable` blocker is gone.  The four `vs_attr_source_unsupported`
verdicts still committed in `source/shader_packs/wide_vs_certification.json`
come from `tools/vs_wide_certify.py`, which rejects every VS with usage 6/7 and
repeats the old "no source field" reason; that reason is stale relative to the
code.  The committed `ok: 0` has not been re-derived here — **требует проверки**
(re-run the certifier/runtime audit after its source check is reconciled).
None of the 15 is draw-enabled in the committed record.

## 2d. PS dependent read (`06aa117c`/`14db34d7`) design

Both 16-chunk PS compute the second sample's UV from the first sample
(`ps_dependent_texture_read`). PICA's texture units take their coordinate from
an interpolated VS varying only; TEV stages cannot write a texture coordinate.
A two-pass RT therefore does **not** solve it: pass 1 can produce an offset
image, but pass 2's sampler still has no way to consume it per pixel.

Viable designs, in cost order:

1. **CPU/software fallback for the two PS only** (L, 1–2 days): keep the
   draw as an offscreen bounded tile (e.g. 64×64 RGBA8), read back, run the
   original SM3 in the host/ARM software PS interpreter (`d3d9_shader.c` +
   `ir_exec`), and upload the result. Registers: s0 at `tc0`; offset
   `(s0.rg - 0.5) * c0.xy`; s1 at `tc0 + offset`. No new TEV stage is needed;
   the cost is the readback and CPU fill for ~32 chunks/frame.
2. **Vertex-displaced mesh** (L): subdivide the affected quad and displace its
   UVs in the VS; PICA has no vertex texture fetch, so the distortion texture
   must be uploaded as a uniform grid (not viable at real resolutions).
3. **Declared approximation** (current): single centre tap. Already what the
   pack records; it stays `draw_enabled: 0`.

Recommendation: option 1 behind a frame-budget flag; do not claim a runtime
path until the readback cost is measured.

## 2e. Lighting PS `def` literal blocker

The blit-pack rewrite (fold an out-of-range `def` lane into a derived `c7` via
`constant_ops`) produces valid TEV descriptors, and the runtime already has
`d9_set_derived_constants`/`d9_shader_plan_build_constants`. But for lighting
PS the device path is gated earlier: `d3d9_pica_tev_preflight_pixel` parses the
original SM3 and rejects `def` outside RGBA8 before any plan row is consulted.
Adding a plan-table row alone would be a fake runtime path (audit green,
device refusal). The real fix is a translator-level fold:

* replace the offending `def` lane with a derived register cN;
* emit a `constant_ops` producer (`pack`/`negate` of c0) into the plan;
* make `d9_pica_tev` and the plan generator agree on the same N and op;
* add samples for the folded literal.

Estimate **M** (half a day) in `d3d9_pica_tev.c` + `lighting_plans.py`; the
five 10-chunk `lighting.approx.*` plans already carry the measured loss note,
so once the fold exists the descriptor itself is ready.

## 2f. Runtime draw trace (`N3DS_SHADER_DRAW_TRACE=1`)

`d3d9_shader.c` formats one stderr line per draw:
`draw=<method> vs_hash=… vs_plan=… vs_program=<index>:<pinned shbin SHA>
ps_hash=… ps_plan=… ps_program=tev:<id>|cpu:menu passes=<n>
refusal=<reason|null>`. `d3d9_com.c` resolves the bound objects at the draw
gate and after the core call; it never changes the gate result. The pure
formatter is covered by `tests/shader_draw_trace_smoke.c` (194 checks over the
whole PICA catalog, including the five GFx menu programs).

`docs/shader_draw_trace.json` is the synthetic resolution table for all 23
committed draws (18 world + 5 menu). Every one resolves to a concrete program:
17 exact-hash PICA VS, 1 TEV plan row, 5 menu CPU-safe helpers.

The trace also exposes a real limit: `d3d9_core` submits every active PICA VS
through `draw_skinned()` → `fetch_skin()`, which requires BLENDWEIGHT0 and
BLENDINDICES0. Non-bone programs therefore resolve at the gate but the core
refuses before submission (`"PICA VS skinned draw: the declaration lost
BLENDWEIGHT0/BLENDINDICES0"`). The trace record marks those rows
`complete: false`; 13 of the 17 world VS rows are in that class (6 blit, 6
lighting reps, 2 wide identity-bank). Making them factual needs a non-skinned
fetch/pack path in `d3d9_core.c`, which this change does not touch. The menu
programs use the CPU-safe helper path and are complete; `menu.composite.ps` is
the one complete TEV draw.

A real slice was not run in this timebox; the resolution table plus the C
formatter test are the committed evidence.

## 2g. This round: `def` fold and COLOR1 feasibility

Two requested promotions were investigated end-to-end and **not** promoted;
the blockers are structural, not counters:

* **`def` fold does not unblock the 10-chunk block by itself.** The nine
  refused 10-chunk lighting hashes fail the planner *before* the literal:
  `nrm` (53fe44bb, 6b95db62, d8a0ed61, f43b6dc2), `rcp` (997083d1, a47654d2,
  c2b26bfe) and `lrp` (c157fddc). `compile.plan_ps(ignore_def_range=True)`
  returns no plan for them, so a plan row would still be a fake path.
* **The five 10-chunk `lighting.approx.*` plans cannot be promoted as the
  rendered descriptor.** Their `stage_data` is a reduced base-lit recipe
  (`constants [3,4,5,9]`, no literal), while the device renders the translated
  *original* PS. PICA's documented policy is “derive, do not clamp”
  (`bsa_ps.py`; `tests/tev_translate_smoke.c` asserts an out-of-[0,1] `def` is
  refused), so clamping the lane is not acceptable. A truthful promotion needs
  the translated stages serialized back into the plan plus literal
  `constant_ops` (M), not a table row.
* **COLOR1 has no PICA TEV carrier.** PICA exposes one primary colour and
  `d3d9_pica_citro3d.map_source` has no `FRAG_PRIMARY` mapping; all six
  candidate PS read both COLOR0 and COLOR1 and their plans keep the COLOR1
  term. Packing color1 into color0's alpha only works if the PS ignores COLOR0
  alpha, which it does not. The honest options are (a) rewrite the paired PS
  plan to drop the COLOR1 term and promote the pair as `quality: approx` with
  a measured error, or (b) keep the VS off. No pair has a COLOR0-only PS plan
  today, so **0 promoted**.

Order of work that actually unblocks these: opcode lowering (`nrm/rcp/lrp`)
for the 10-chunk queue → translated-stage-to-plan serializer + literal
`constant_ops` → PS-plan COLOR1-drop with measured error.

## 2h. Opcode lowering probe: the block is the texture budget, not only opcodes

Ran the scheduler over the eight lighting 10-chunk refusals with the
approximation path and a two-texture cap:

```
plan_shader(ir, approx_only=True, max_textures=2)
53fe44bb/6b95db62/a47654d2/c157fddc  q=approx stages=1 tex=1  max|err|=0.864
997083d1/d8a0ed61                     q=approx stages=1 tex=1  max|err|=0.885
c2b26bfe/f43b6dc2                     q=approx stages=1 tex=1  max|err|=0.969
```

All eight fall back to one dominant texture because the source PS sample
**4–7 distinct samplers** (`53fe44bb` uses s0,s1,s2,s3,s4,s5,s6;
`c2b26bfe` s0..s4; `997083d1`/`c157fddc` s0..s3), while PICA TEV has three
texture units and `d3d9_pica_tev` accepts two. `lrp` is already exactly
expressible (a synthetic `lrp` plan comes out `quality: exact`, error 0), and
the scheduler already carries named `nrm/rcp/rsq/pow/cmp` approximations; the
0.86–0.97 errors come from dropping the extra textures, not from the opcode
lowering.

Promoting these needs **multi-pass texture splitting**: each pass may bind at
most two units, with an accumulator blend for the remaining terms. A
one-dominant-texture plan at ~0.9 error is not a meaningful runtime path and
stays off. Estimate **L** (pass decomposition + per-pass texture budget); the
opcode work is not the blocker.

## 2i. Multi-pass texture-splitting pilot (`53fe44bb`)

`tools/multipass_split.py` probed all eight refused 10-chunk lighting PS with
256 samples and the scheduler's two-texture cap:

| Hash | Samplers | Passes if split 2/unit | Best 2-texture error | Executable |
|---|---|---:|---:|---|
| `53fe44bb` (pilot) | s0..s6 | 4 | 0.972 | no |
| `6b95db62` | s0..s4 | 3 | 0.972 | no |
| `c157fddc` | s0..s4 | 3 | 0.972 | no |
| `c2b26bfe` | s0..s4 | 3 | 0.972 | no |
| `997083d1` | s0..s3 | 2 | 0.943 | no |
| `a47654d2` | s0..s3 | 2 | 0.972 | no |
| `f43b6dc2` | s0..s3 | 2 | 0.972 | no |
| `d8a0ed61` | s0..s2 | 2 | 0.943 | no |

Two independent reasons block promotion:

1. **Runtime contract.** `d9_draw_plan_passes` replays the draw once per pass
   with the same `d->texture`/`d->texture1`; the COM layer stores only stage 0
   and 1 textures (`SetTexture` maps to `g.tex`/`g.tex1`). A pass cannot
   rebind s2..s6, so a 4-pass plan would still sample the same two textures.
   Executing a texture split needs per-pass texture handles in
   `D9ShaderPlanPass`, core binding for them, and COM storage for stages > 1 —
   `d3d9_core.c` is owned by another agent this round, so this is recorded as
   blocked rather than half-implemented.
2. **The two-texture reduction is a different shader.** Even with 256 samples
   the best 2-texture plan is 0.94–0.97 max error (the dominant-texture
   fallback), far above the 0.10 review bar. A split that keeps two terms and
   drops five is not a runtime path.

**Fill-rate note for the eventual design:** 53fe44bb would need 4 passes;
at the 240×400 device surface (~96k px) that is ~384k shaded pixels per
affected surface, plus an RGBA8 blend target (rounding at every accumulate).
The 2–4 pass hashes would cost 2–4×. This must be measured before claiming a
frame.

**Promoted: 0 of 8.** The pilot stays `draw_enabled: 0` with the exact reasons
above; the feasibility record is
`source/shader_packs/multipass_split_report.json` and
`tests/multipass_split_test.py` keeps it honest.

## 3. Top-30 world plans by frequency

By census chunk count (`manifest.json` `hashes[3]`); status is the committed
state, and `needs` names the concrete missing feature. This is the work queue,
most frequent first.

| # | Chunks | Pack | SHA-256 | Kind | Plan | Needs |
|---:|---:|---|---|---|---|---|
| 1 | 38 | `blit_post` | `c7ef0cd44146` | vs | `blit.vs.c7ef0cd4` | closed (runtime) |
| 2 | 16 | `lighting` | `b3a9babe7949` | vs | `lit.vs.b3a9babe` | closed (runtime, wide rank contract) |
| 3 | 16 | `skinning` | `06aa117c6779` | ps | — | `ps_dependent_texture_read`: dataflow scheduler (sample coordinate from another sample) |
| 4 | 16 | `skinning` | `14db34d71a4b` | ps | — | same dataflow scheduler |
| 5 | 16 | `skinning` | `8513aaac88ef` | vs | `skin.vs.8513aaac` | closed (runtime, wide rank contract) |
| 6 | 10 | `blit_post` | `31d368cecad5` | vs | `blit.vs.31d368ce` | closed (runtime) |
| 7 | 10 | `lighting` | `53fe44bbf0df` | ps | — | PS `def` literal rewrite (outside RGBA8 [0,1]) |
| 8 | 10 | `lighting` | `5c6bfb974a97` | ps | `lighting.approx.5c6bfb97` | runtime TEV slot for an offline approximation |
| 9 | 10 | `lighting` | `6b95db62925c` | ps | — | PS `def` literal rewrite |
| 10 | 10 | `lighting` | `997083d1e3f0` | ps | — | PS `def` literal rewrite |
| 11 | 10 | `lighting` | `a47654d2b4aa` | ps | — | PS `def` literal rewrite |
| 12 | 10 | `lighting` | `bf65fd8352df` | ps | `lighting.contract.bf65fd83` | runtime TEV descriptor (recipe only) |
| 13 | 10 | `lighting` | `c157fddc8095` | ps | — | PS `def` literal rewrite |
| 14 | 10 | `lighting` | `c2b26bfeb2b3` | ps | — | PS `def` literal rewrite |
| 15 | 10 | `lighting` | `cb4019103c40` | ps | `lighting.approx.cb401910` | runtime TEV slot for an offline approximation |
| 16 | 10 | `lighting` | `d223dc0698a3` | ps | `lighting.approx.d223dc06` | runtime TEV slot for an offline approximation |
| 17 | 10 | `lighting` | `d8a0ed61a53d` | ps | — | PS `def` literal rewrite |
| 18 | 10 | `lighting` | `e37fdbba22b6` | ps | `lighting.approx.e37fdbba` | runtime TEV slot for an offline approximation |
| 19 | 10 | `lighting` | `e737715b5028` | ps | `lighting.approx.e737715b` | runtime TEV slot for an offline approximation |
| 20 | 10 | `lighting` | `f43b6dc2e147` | ps | — | PS `def` literal rewrite |
| 21 | 10 | `skinning` | `954fb18dd8c8` | ps | — | PS `def` literal rewrite |
| 22 | 10 | `skinning` | `e4db6c8a1835` | ps | `skin.ps.e4db6c8a` | runtime TEV descriptor (recipe only) |
| 23 | 9 | `lighting` | `cfbba75c4130` | ps | — | PS opcode lowering (`nrm/rcp/rsq/pow/cmp/branch`) |
| 24 | 8 | `lighting` | `032687db8217` | ps | — | PS `def` literal rewrite |
| 25 | 8 | `lighting` | `32e4418ba35e` | ps | — | PS `def` literal rewrite |
| 26 | 8 | `lighting` | `3d8aaa6bb2f9` | vs | `lit.vs.3d8aaa6b` | wider varying loader (2nd/3rd texcoord remap) |
| 27 | 8 | `lighting` | `4445b3f44030` | vs | `lit.vs.4445b3f4` | wider varying loader + dropped colour1 |
| 28 | 8 | `lighting` | `5e5c1dfefb3d` | ps | — | PS `def` literal rewrite |
| 29 | 8 | `lighting` | `5fb795186c47` | ps | — | PS `def` literal rewrite |
| 30 | 8 | `lighting` | `6682cb26c1f0` | ps | — | PS `def` literal rewrite |

The next VS-only work is therefore **not** opcode work: it is a runtime loader
that binds more than one texcoord attribute/varying and a PS-side remap that
matches it. The next large block is **PS** work (literal rewrite, then a
dataflow scheduler), which is why no further world draw was promoted this
round: each would have been a half-path.

## 4. Holes found and closed

1. **No world-scoped gate.** The global `pica_runtime_audit_test.py` proved the
   union of all packs, but a world-only regression (manifest/coverage vs plan)
   had no owner. Added `tools/shaders/world_runtime_audit.py` and
   `tests/world_shader_audit_test.py` (negative draw-row removal included).
2. **`blit_post` generator desync.** `pack_plans.py` still asked for
   `draw_enabled: 1` on six curated exact copies/clears, while the committed
   catalog and `refusals.json` say `exact_draw_enabled: 0` (they have no
   runtime slot). Regenerating would have resurrected six “green” draw rows.
   The generator now forces catalog-only and appends the same
   `Catalog-only: … no shared runtime slot` reason as the committed notes.
   It also preserves committed `emitted-verified` rows (and their pinned
   `.shbin`/promotion) so a regeneration cannot silently undo a runtime path;
   `pack_plans.py --check` reproduces the committed catalog byte-for-byte.
3. **105 silent skinning PICA VS rows.** They are `emitted-verified` with a
   pinned `.shbin` but are not one of the three certified runtime
   representatives. Their notes now say why.
4. **Stale lighting reason.** 124 off VS notes claimed the runtime contract
   “only carries skinning and GFx menu programs”, which stopped being true when
   the six lighting reps landed. The note now names the six lighting reps.
5. **Counter/manifest drift.** The gate joins every manifest plan row (kind +
   draw status) and re-derives the per-pack coverage `draw_enabled` and
   `unique_hashes`, so a hand-edited plan cannot leave a stale counter behind.
6. **The most frequent world shader had no artifact.** All eight `blit_post`
   `pica_vs` rows were `codegen: pending`. `tools/blit_vs_emit.py` now emits,
   numerically verifies and pins them; six are runtime-enabled because the
   existing loader can bind them unchanged. The two that cannot are still
   emitted and carry the exact missing loader feature in their note.

## 5. Honest remaining gaps

These are documented refusals/offline plans, not hidden draw paths:

* `terrain` — 138 port-lite TEV plans (`quality: approx`) are draw 0; 109
  hashes have no plan (`needs_multipass` 103, `stage_budget` 6).
* `sky_water` — all 45 TEV plans are draw 0; this is the pack the menu audit
  deliberately demoted (catalog-only, no shared runtime slot).
* `lighting` — 123/130 PICA VS programs are emitted-verified but outside the
  seven-slot runtime catalog; 107 TEV plans are offline recipes; 4,754 hashes
  have no plan, including 22 VS with 8–9 varyings
  (`too_many_vs_varyings`). Promoting more VS needs the multi-texcoord loader
  above, not a new ALU opcode.
* `skinning` — 104/108 PICA VS are emitted-verified but outside the four-slot
  runtime catalog; 94 TEV plans need the material contract; 992 hashes have no
  plan. The 16-chunk PS pair `06aa117c`/`14db34d7` needs a dataflow scheduler
  (dependent texture read), not a single missing opcode.
* `blit_post` — 59 TEV plans are offline; the six exact copies remain
  catalog-only. Two PICA VS (`4d155cd6`, `c43418bb`) need the wider varying
  loader. The family's 55 chunks of fullscreen-quad VS now have a runtime path.

## 6. Verification

```
python tools/shader_packs.py check                     # 6 packs, 6659 hashes, OK
python source/shader_packs/blit_post/pack_plans.py --check
                                                       # catalog reproducible
python tools/shaders/world_runtime_audit.py            # 18/18 world draws, 0 holes
python tests/world_shader_audit_test.py                # 21 checks, 0 failures
python tests/blit_vs_runtime_test.py                   # 108 checks, 0 failures
python tests/vs_wide_runtime_test.py                   # 33 checks, 0 failures
python tests/wide_vs_certification_test.py             # 109 checks, 0 failures
python tests/shader_draw_resolution_test.py            # 41 checks, 23 draws
python tests/pica_runtime_audit_test.py                # 136/136, 38 VS programs
python tests/tev_sched_test.py                         # 10 tests, OK
python tools/shaders/plan_verify.py --data E:\SteamLibrary\steamapps\common\Skyrim\Data
                                                       # 115 entries, symbolic pass
tools/run_host_tests.ps1 -Only pica_vs_runtime         # 280 checks passed
```

`lift`/`com` could not be built in this worktree because the generated
`staged/fpu.c` is absent (`run_host_tests.ps1` resolves it at compile time);
`staged/` is produced by `tools/stage_upstream.py` and was deliberately not
touched here. The compile failure is a missing generated input, not a shader
regression.

## 2j. Explicit `quality: approx` COLOR1 contract (host measured)

Outcome **(b)** was implemented; PICA200 still has no second interpolated
primary-colour carrier.  `D9TEV_PLAN_COLOR1_APPROX` is an exact-hash,
pre-baked-plan policy bit.  The unmarked gate still names `COLOR1` /
`FRAG_PRIMARY` as a refusal.  The marked gate accepts only two reduced shapes:
`MODULATE(PREV, COLOR1)` or `INTERPOLATE(PREV, COLOR1, COLOR1.a)` on a side
becomes `REPLACE(PREV)`; an alpha-only multiply keeps the RGB pass-through.
Any other COLOR1 shape is `color1-approx-shape`, and combining the policy with
the menu ambient fold is `color1-approx-contract`.

`source/shader_packs/lighting/color1_approx.py` measured the four paired PS
against their retail ps_3_0 IR with 4,096 deterministic samples per hash:
RGBA texels/varyings/material constants in `[0,1]`, point positions in
`[-2,2]`, directions in `[-1,1]`, final RGBA clamped to `[0,1]`.  The declared
tolerance is **1.0 absolute per RGBA channel** (deliberately coarse; not
parity).  Maximum absolute errors were `ui.ps.15c553db` **0.995953**,
`ui.ps.b8f4e53c` **0.996101**, `ui.ps.c5d8f0a0` **0.612150**, and
`ui.ps.fdbc428b` **1.000000**.  The latter two already omitted COLOR1 in their
simplified descriptors; the record makes that loss explicit.  The b8f4e53c
override also removes unused external c1 (no emitted stage reads it).

The six paired VS rows remain draw-refused by name:
`lit.vs.2b6fc858`, `lit.vs.5102e34f`, `lit.vs.7bf75173`,
`lit.vs.810e8155`, `lit.vs.d526784f`, and `lit.vs.ef6207ba` are not in the
runtime PICA VS catalog.  Twelve other runtime TEV rows that still contain
unmarked `FRAG_PRIMARY` remain named refusals outside this exact-hash
contract; `color1_approx_report.json` enumerates them.  No VS was promoted.
No frame, Azahar run, hardware run, capability change, or parity result is
claimed.

## Wide VS re-certification after P1.3 (host only, 2026-11-29)

Re-ran `tools/vs_wide_certify.py` against
`C:\SkyrimN3DS_build\harness_skyrim\Data` with
`PICASSO=C:\msys64\opt\devkitpro\tools\bin\picasso.exe`.  The tool overwrites
`source/shader_packs/wide_vs_certification.json` in place (there is no output
flag); the pre-run record is preserved outside the tree at
`C:\Users\vasya\AppData\Local\Temp\opencode\old_wide_vs_certification_20261129.json`.
The valid baseline took 28.5 s and the corrected run took 31.1 s.  All 15
256-sample numeric proofs and picasso assemblies pass, but **0 of 15 are
promotable** and all 15 stay `draw_enabled: 0`.  **Nothing was promoted**; no
runtime/generated table was changed or regenerated.

Three stale certifier behaviours were corrected:

* the pair envelope now comes from the source D3D outputs, not the
  already-lowered `entry["outputs"]` (14 envelopes changed);
* TANGENT0/BINORMAL0 are accepted as sourced after P1.3; only higher tangent or
  binormal indices retain `vs_attr_source_unsupported` (the four old rows now
  become `no_ps_partner`);
* a measured, generated `quality: approx` COLOR1-drop contract is attached to
  its PS partner and quoted in the refusal.  It does **not** weaken the strict
  promotion rule: a raw COLOR1 reader is still `ps_reads_color1`, never `ok`.

| Verdict | Before | After |
|---|---:|---:|
| `ps_reads_color1` | 6 | 6 |
| `ps_not_runtime` | 3 | 3 |
| `no_ps_partner` | 2 | 6 |
| `vs_attr_source_unsupported` | 4 | 0 |
| `ok` | 0 | 0 |

Classification below describes the certifier refusal.  `data` means the PS-side
plan/approximation data exists; `runtime` means a new translator/runtime layer
is needed; `blocked` means the retail package has no same-technique PS partner.

| Plan | Before -> after | Class | Current reason key |
|---|---|---|---|
| `lit.vs.2b6fc858` | `ps_reads_color1` -> same | data | C1-15c553db |
| `lit.vs.475db3a3` | `no_ps_partner` -> same | blocked | no PS chunk shares the technique key 672663 |
| `lit.vs.5102e34f` | `ps_reads_color1` -> same | data | C1-15c553db |
| `lit.vs.5c915b8e` | `no_ps_partner` -> same | blocked | no PS chunk shares the technique key 148375 |
| `lit.vs.7bf75173` | `ps_reads_color1` -> same | data | C1-c5d8f0a0 |
| `lit.vs.810e8155` | `ps_reads_color1` -> same | data | C1-c5d8f0a0 |
| `lit.vs.91edbfd1` | `ps_not_runtime` -> same | runtime | PNR-bda33984 |
| `lit.vs.b376c937` | `ps_not_runtime` -> same | runtime | PNR-bda33984 |
| `lit.vs.d1c92b1a` | `ps_not_runtime` -> same | runtime | PNR-8fce433c |
| `lit.vs.d526784f` | `ps_reads_color1` -> same | data | C1-b8f4e53c |
| `lit.vs.ef6207ba` | `ps_reads_color1` -> same | data | C1-fdbc428b |
| `skin.vs.7800effd` | `vs_attr_source_unsupported` -> `no_ps_partner` | blocked | no PS chunk shares the technique key 33555459 |
| `skin.vs.80c76b45` | `vs_attr_source_unsupported` -> `no_ps_partner` | blocked | no PS chunk shares the technique key 33555474 |
| `skin.vs.8be5cabf` | `vs_attr_source_unsupported` -> `no_ps_partner` | blocked | no PS chunk shares the technique key 33555475 |
| `skin.vs.e54c8f75` | `vs_attr_source_unsupported` -> `no_ps_partner` | blocked | no PS chunk shares the technique key 33555458 |

Verbatim tool reasons for the grouped keys:

* **C1-15c553db:** `paired PS 15c553db samples COLOR1; explicit quality:approx drop contract exists (4096 samples, max RGBA error 0.995953, parity=0), but this certifier requires a PS that reads no COLOR1`
* **C1-c5d8f0a0:** `paired PS c5d8f0a0 samples COLOR1; explicit quality:approx drop contract exists (4096 samples, max RGBA error 0.612150, parity=0), but this certifier requires a PS that reads no COLOR1`
* **C1-b8f4e53c:** `paired PS b8f4e53c samples COLOR1; explicit quality:approx drop contract exists (4096 samples, max RGBA error 0.996101, parity=0), but this certifier requires a PS that reads no COLOR1`
* **C1-fdbc428b:** `paired PS fdbc428b samples COLOR1; explicit quality:approx drop contract exists (4096 samples, max RGBA error 1.000000, parity=0), but this certifier requires a PS that reads no COLOR1`
* **PNR-bda33984:** `paired PS bda33984 has no draw-enabled runtime plan`
* **PNR-8fce433c:** `paired PS 8fce433c has no draw-enabled runtime plan`

`C.plan_ps()` independently returns `unsupported_opcode: rcp` for both PNR
hashes, so those three rows need opcode lowering/a runtime plan, not a counter
change.  The six `data` rows already have the explicit approximate PS contract,
but it is not a no-COLOR1 pair under this certifier's rule.

Independent of the pair verdict, none of these 15 exact VS hashes is in the
executable PICA VS catalog, and the current packed fetch sources semantic index
0 only (TEXCOORD1..4 still have no `D9SkinVertex` field).  A future `ok` pair
would therefore still need runtime registration and a wide fetch layer before
it could draw.  `tools/vs_wide_emit.py` targets only `b3a9babe`/`8513aaac`, and
`vs_contract_emit.py emit-runtime` admits only exact index-0 identity contracts;
neither documented emitter can promote these 15 as-is.

Verification summary lines:

```
wide_vs_certification_test: 109 checks, 0 failures (15 programs, 0 promotable)
vs_wide_runtime_test: 33 checks, 0 failures (2 wide programs)
world_shader_audit_test: 21 checks, 0 failures (18 world draw-enabled, 18 runtime paths, 5 packs)
pica_runtime_audit_test: 6 checks, 0 failures (136 draw-enabled, 136 runtime paths, 38 VS programs)
pica_vs_texcoord_index: 50 checks passed
```

`tests/wide_vs_runtime_test.py` is absent from this tree; the committed wide
record gate is `tests/wide_vs_certification_test.py`.  No engine, Azahar,
hardware, frame, parity, or capability result is claimed.

## 2k. Terrain multi-pass resource proposals (2026-11-29)

`classify.build_refusals` re-derives 109 remaining terrain hashes / 137 chunks:
103 `needs_multipass` / 131 chunks and 6 `stage_budget` / 6 chunks, with no
disagreement from the committed audit. `source/shader_packs/terrain/multipass_plans.json`
and `multipass.py` record 103 conservative resource
envelopes (2,916 proposed passes, 10..40 per hash) plus a named-reason
validator. All 103 envelopes fit six stages / three units / eight constants;
0 are runtime-valid or executable because pass dispatch, per-pass texture/RT
binding, float4 constants, stage lowering and material/normal contracts are
missing. See `docs/TERRAIN_MULTIPASS.md` and `tests/terrain_multipass_test.py`.
No C, generated runtime table, draw flag, frame or parity result changed.
