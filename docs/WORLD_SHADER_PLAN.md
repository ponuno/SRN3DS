# World shader and renderer plan (after the draw gate)

Status: **plan only**. Nothing in this document is measured on hardware, in
Azahar or as a frame. The numbers are the committed audits
(`docs/WORLD_SHADER_CLOSURE.md` 2026-11-27, `docs/SHADERS.md`,
`docs/MENU_SHADER_RUNTIME.md`); the run-time facts below come from host slice
logs dated 2026-11-29 and are quoted with their log.

Legend for effort: **S** = under an hour, **M** = a working day, **L** = 1-2
days, **XL** = needs a design decision first.

## 0. Where the world stands (measured, 2026-11-29)

| Fact | Evidence |
|---|---|
| The engine reaches `BeginScene`, `Present` and a texture bind inside the frame | `long_175249.err.log`: `BeginScene` at 505 s, `published texture 05f (1024x1024 fmt=28 pool=0) ... inside BeginScene` |
| No `DrawPrimitive`/`DrawIndexedPrimitive` has been observed on the host yet | every run so far reports `draws=0` |
| The pre-frame stage costs ~400,000 refused calls (~505 s) | `quiet: 400000 repeated diagnostics suppressed, 19 distinct` |
| The dominant refusals are `SetTextureStageState stage 0/1 type 24 (value 0)` and stage-1 `TEXCOORDINDEX 1` | `named_180504.err.log` |
| A full logical viewport is refused when the depth-pair probe scales the target | `SetViewport: ... (requested x=0 y=0 w=400 h=240 minz=0 maxz=1)` refused because the target is 512x1024 |
| World shader runtime paths: 18 of 691 plans; 5,855 of 6,546 census hashes have no plan | `WORLD_SHADER_CLOSURE.md` §1 |

`type 24` is not a `D3DTEXTURESTAGESTATETYPE` value (the enum ends at
`D3DTSS_CONSTANT` = 19), so retail D3D9 answers `D3DERR_INVALIDCALL` for it and
Skyrim ignores the result. The refusal is therefore **correct behaviour**; only
the returned code is imprecise (the bridge answers `D3DERR_NOTAVAILABLE`).

## P0 - make the first frame honest (blocks everything else)

### P0.1 First `DrawPrimitive` / `DrawIndexedPrimitive` (**M**, in flight)

The in-scene vertex-buffer lock is already accepted (`d3d9_core.c`,
`d3d9_com.c`, `tests/null_backend_smoke.c`). Acceptance: a host log shows a
draw, and the draw is either submitted through a validated plan or refused by
name. A refusal is an acceptable outcome **only** if it names the missing layer.

Test: `tests/null_backend_smoke.c` (in-scene lock/write/unlock/draw) plus the
engine run.

### P0.2 Scaled-target viewport (**S**)

`set_viewport()` compares the requested rectangle against the *storage* size of
the render target. With `TESV_D3D9_DEPTH_PAIR_PROBE=1` the target is 512x1024
while the logical frame is 400x240, so the engine's own full-frame viewport is
refused and every frame is preceded by 100k+ refusals.

Fix: accept a viewport equal to the logical presentation size when the target is
a scaled probe target, mapping it to the full storage rect; keep refusing any
other rectangle by name. New `tests/d3d9_viewport_scale_smoke.c`: full logical
rect accepted and mapped, sub-rect still refused, unscaled target unchanged.

### P0.3 Return-code fidelity for an invalid stage-state type (**S**)

Answer `D3DERR_INVALIDCALL` (0x8876086c) for a type outside the D3D9 enum
instead of `D3DERR_NOTAVAILABLE`, and keep naming the stage/type/value. This is
a fidelity fix, not a gate: the engine ignores the result.

Test: extend `tests/com_smoke.c` or the stage-state test with type 24.

## P1 - unblock the measured world vertex paths

### P1.1 Multi-texcoord loader (usage index > 0) (**M**)

`d9_pica_vs_declare` accepts only `usage index 0`. 15 emitted-verified wide VS
use `TEXCOORD1..4`, and the menu/UI closure refuses them for that reason. Scope:
map declaration entries with usage index > 0 to the plan's declared varying
slots, refuse by name when the program does not declare the slot, and keep the
`<= 7` varying limit validated.

Files: `source/d3d9_pica_vs.c/.h`, `docs/PICA_BACKEND.md` (note), new
`tests/pica_vs_texcoord_index_smoke.c`.

Acceptance: an index-0..4 declaration passes validation when the plan declares
the slots; an undeclared slot is a named refusal; the emitted program selection
is byte-identical for index-0-only plans.

### P1.2 `fetch_skin` submission in the core (**M**)

`d3d9_core` never calls the skinned fetch, so 13 of 17 world VS are refused even
when a PICA VS path exists. Scope: build the `D9SkinVertex` array for
`D3DUSAGE_*` skinned declarations (BLENDWEIGHT0/BLENDINDICES0), pass the
program's uniform bank, and refuse by name when the declaration has no
tangent/binormal or the plan has no runtime path.

Files: `source/d3d9_core.c`, new `tests/d3d9_skin_submit_smoke.c`.

Acceptance: a skinned draw reaches `draw_pica_vs` with the packed declaration and
the 4-bone/WVP bank; a non-skinned declaration still uses the plain fetch; both
directions of the refusal are named.

### P1.3 TANGENT/BINORMAL in the skin vertex (**M**, needs P1.2)

`D9SkinVertex` has no tangent/binormal, which blocks `COLOR1` consumers and the
wide VS family. Changing the struct touches every backend that packs attributes,
so it needs its own smoke test per backend (null, citro3d header-only).

## P2 - close the cheap TEV gaps

| Item | Effort | Effect |
|---|---|---|
| `COLOR1` as primary+secondary TEV, or an explicit `quality: approx` plan | M | 6 plans stop being refused; 1 plan approximates a 2-texture colour blend (max err 0.94-0.97 against 0.10, so it must be labelled approximate) |
| `def` fold per lane into named constants | M | removes the "fake path" risk; prerequisite for the 10-chunk PS |
| `nrm` / `rcp` / `lrp` lowering | M | 9 refused 10-chunk PS start translating |

Tests: `tests/pica_tev_smoke.c`, `tests/world_shader_audit_test.py` (the audit
must keep failing on unmatched draw rows).

## P3 - the expensive structural work

| Item | Effort | Why it cannot be avoided |
|---|---|---|
| Multi-pass texture splitting for lighting PS that sample > 2 units | L | PICA TEV has 3 units, the measured lighting PS uses 4-7 samplers; per-pass texture handles and stage routing in `D9ShaderPlanPass` |
| Terrain multipass (103 `needs_multipass` refusals) | L | terrain has 0 runtime paths and 138 offline plans; multipass + stage budget is the only route |
| CPU/software fallback for 16/32-chunk PS | L | two PS families cannot be expressed in one TEV pass; the fallback is tile 64x64 RGBA8 with readback and a frame budget flag |
| Material contract for the 94 skinning TEV plans | M | normal/tangent preconditions live in NIF/material data that the loader does not parse yet |

## P4 - ordering the 5,855 unplanned hashes

Do **not** translate by hash order. Rank by observed frequency in real scenes:
the engine loads `shadersfx\%s\%03d\V0%s.fxp` / `P0%s.fxp`, so the set of
reachable `(name, index, stage)` triples can be recorded from the host slice and
joined with the census. That ranking turns "5,855 remaining" into "the N that a
loading screen and a first cell actually use".

Effort: **M** for the recorder + join; then translate the head of the list.

## Dependency order

```
P0.1 (draw) ─┬─ P0.2 (viewport)   [independent, do first: removes 100k refusals/frame]
             ├─ P0.3 (return code)
             ├─ P1.1 (texcoord loader)
             └─ P1.2 (fetch_skin) ── P1.3 (tangent/binormal)
P1.* ── P2 (TEV gaps) ── P3 (multi-pass, terrain, CPU fallback)
P4 ranks whatever P1-P3 leaves unplanned.
```

## What this plan does not claim

* No frame, no Azahar run, no New 3DS result.
* No widening of `GetDeviceCaps`/`DevCaps`; SM3 stays a measurement probe.
* The 18 world runtime paths are static-audit rows; a runtime path is only
  "connected" when a host log shows the draw, and shippable only after a
  PICA/Azahar pixel proof.

## Status 2026-11-29 (18:30): what P1-P2 actually changed

Host evidence only; no frame, no Azahar and no hardware run.

### P1.1 - multi-texcoord loader (done, narrower than the item assumed)

The premise was stale: `d9_pica_vs_declare()` already compared
`D9PicaVsAttr.usage_index` (landed with the wide-VS pass). What was missing was
the rest of the contract, and one real hole: the packed fetch would have fed
`texcoord0`'s uv into `v3..v6` for a declaration that carries other indices.

Now: `D9PicaVsLoader.usage_index` is recorded, the plan entry is matched by
usage **and** index, every unmapped/duplicate index is a named refusal, the
declared-slot budget is the audit's 7, and `d9_pica_vs_gate()`/`pack_vertex()`
refuse when the packed fetch cannot source a mapped slot (it can source index 0
only). Index 0 is never substituted for another index.
`tests/pica_vs_texcoord_index_smoke.c` = 50 checks; a FNV-1a fingerprint
`0xe447929a0f001baa` over all 38 committed programs proves index-0 declarations
keep identical mapping, mask, stride, permutation, packed bytes and `.shbin`
selection. All 15 wide VS still stay undrawn at the gate - giving them a source
is P1.3 (`D9SkinVertex`), not this item.

### P1.2 - skinned submission (done; the submit itself already existed)

`fetch_skin()`, `fetch_plain()` and `draw_pica_vs_batch()` were already in
`d3d9_core.c` (commit `1cbe13e`), so `WORLD_SHADER_CLOSURE.md` §2f was stale.
The work closed the remaining **unnamed** refusals: a bone program that reads
TANGENT0/BINORMAL0, TEXCOORDn>0 or COLORn>0; an empty recorded loader contract;
a stream/stride below the bone+position layout. `fetch_skin()` now zero-fills the
decoded vertex, so the documented "tangent/binormal zero" is real.
`tests/d3d9_skin_submit_smoke.c` = 142 checks.

Found and fixed while testing (outside that agent's writable set, fixed by the
coordinator): `d9_decl_from_fvf()` tested the XYZRHW bit instead of
`D3DFVF_POSITION_MASK` (0x00e), so `XYZB1`/`XYZB5` were silently admitted as
transformed `POSITIONT` FLOAT4. It is now a named refusal
("blended-position FVF ... needs a skinned declaration and a verified PICA VS"),
covered by new `gfxmesh_core` cases.

### P2 - COLOR1 (outcome b: explicit approximate plan, not parity)

PICA200 has one interpolated primary colour and the citro3d mapper has no
secondary-colour source, so no second varying is claimed. Four exact-hash PS
plans get an explicit `D9TEV_PLAN_COLOR1_APPROX` lowering
(`MODULATE(PREV,COLOR1) -> REPLACE(PREV)`, `INTERPOLATE(PREV,COLOR1,COLOR1.a) ->
REPLACE(PREV)`, alpha-only multiplication keeps RGB); unmarked COLOR1 stays a
named refusal, and other marked shapes fail as `color1-approx-shape` /
`color1-approx-contract`.

Measured contract (4,096 deterministic samples per PS against the retail IR
evaluator): max per-channel error 0.996 / 0.996 / 0.612 / 1.000, mean 0.326 /
0.251 / 0.028 / 0.619, declared tolerance 1.0, `quality=approx`, `parity=0`.
`tests/pica_tev_color1_smoke.c` = 515 checks, and 111 non-COLOR1 plans stay
byte-identical.

Still refused: the six paired VS (`lit.vs.2b6fc858`, `5102e34f`, `7bf75173`,
`810e8155`, `d526784f`, `ef6207ba`) whose exact hashes are not in the runtime
PICA VS catalog, and twelve PS outside the exact-hash approximation contract.

### Suites

Full host/Python suite after all three items: **227 passed, 0 diagnostic,
0 failed** (`C:\SkyrimN3DS_build\host_full_1829`), up from 224.

### Not done yet

P0.2 (scaled-target viewport) and P0.3 (invalid-type return code) are unchanged:
the run-time evidence is in `DEVICE_TEST_CHECKLIST.md` and the host logs - a
full 400x240 viewport is still refused when the depth-pair probe scales the
target to 512x1024, and `type 24` still answers `D3DERR_NOTAVAILABLE` instead of
`D3DERR_INVALIDCALL`.
