# Menu VS constants c4/c5: what the engine sends, and why the bridge never sees it

Status: **investigation complete; patch proposed, not applied.** Written
2026-11-29 in the `SRN3DS` tree. No source, test or runner file was edited for
this note; no engine run was started by this investigation. All guest addresses
below come from a read-only scan of `C:\skyr\TESV.exe` with
`tools/analysis/menu_vs_constants_scan.py`.

Question: how does the engine intend to supply vertex constants **c4/c5** to the
`menu.generic.vs` program it binds for the menu draw, and why does the bridge's
`constants_mask` never show them?

Short answer:

* the program really does read c4/c5 (`dp4 texcoord0.xy, position, c4/c5`);
* the draw that runs (`IDirect3DDevice9` vtable slot 0x30 rect method) uploads
  **only** `SetVertexShaderConstantF(c0, 4)` and never c4/c5 — the bridge is not
  dropping anything;
* GFx does own a two-row c4/c5 upload, but it belongs to the *batch/fill* draw
  method, which this run never calls;
* D3D9 defines every unwritten vertex-shader float constant as **0**, so retail
  runs this same draw with `c4 = c5 = 0`, i.e. `texcoord0 = (0,0)` for every
  vertex;
* therefore the bridge's refusal is stricter than D3D9 and can never be
  satisfied on this path. The fix belongs in `menu_vs_state()` (COM), not in the
  plan/emitter and not in the constant path.

---

## 1. Measured facts

### 1.1 Host run (already collected, quoted verbatim)

Log `C:\SkyrimN3DS_build\host_draw3\run_tesv_slice_7096\frames_185925.err.log`:

```text
860: [d3d9] SetTextureStageState: stage 0 type 24 (value 0) is not implemented; only COLOROP/...
861: [d3d9] SetTextureStageState: stage 1 TEXCOORDINDEX 1 is not implemented; stage 0 accepts 0..7 and stage 1 only 0
862: [d3d9] SetTextureStageState: stage 1 type 24 (value 0) is not implemented; only COLOROP/...
865: [d3d9] DrawPrimitive: menu.generic.vs: texgen dp4 needs vertex constants c4 and c5
     (constants_mask=0xf decl pos=1 uv=0 colour=1 tc0=0)
869: [d3d9] Present: frame=1 draws=0 refused=1
```

Draw-trace run `host_quietdraw\run_tesv_slice_13128\drawtrace_183909.err.log`
shows the same draw with the selector's hashes, and the `SetViewport` refusal
that the same function issues (`[d3d9] SetViewport: only the full
render-target viewport is implemented`, lines 851/858, before the draw at 862):

```text
[d3d9-shader-trace] draw=DrawPrimitive vs_hash=4999d5438e8c7758...d3314ce6db
  vs_plan=menu vs_program=cpu:menu ps_hash=8240aa9bf52e12bd...f322982
  ps_plan=menu.gfx.ps.8240aa9b ps_program=tev:menu.gfx.ps.8240aa9b passes=1
  refusal=menu.generic.vs: texgen dp4 needs vertex constants c4 and c5
```

Coordinator's instrumented run (2026-11-29 19:14, 34 s, stops at the first menu
draw) — this is the decisive dynamic measurement:

| Observation | Result |
|---|---|
| `SetVertexShaderConstantF` calls per frame | exactly **one**: `c0+4` |
| `SetVertexShaderConstantF` refusals | none |
| `StateBlock::Capture` / `Apply` | **0 calls** |
| `SetTransform` for texture stages | never called (the bridge would log it) |
| bound declaration | `pos=1 uv=0 colour=1` |
| stage-0 `TEXCOORDINDEX` | `0` (no TCI flags) |

So the guest uploads four registers per frame and nothing else. `0xf` is a
faithful observation, not a lost write.

### 1.2 Guest image: the slot number in the ticket is off by two

The real `d3d9.h` order (which is also the order of `slot_names[DEVICE]` in
`source/d3d9_com.c`) is `CreateVertexShader = 91`, `SetVertexShader = 92`,
`GetVertexShader = 93`, **`SetVertexShaderConstantF = 94`** (byte offset
`0x178`). The ticket's "slot 92" is `SetVertexShader`; the guest disassembly
agrees with the real order (`0x00f88384: mov eax,[edx+0x16c]` = 91
`CreateVertexShader`, `0x00f87e47: mov edx,[edx+0x144]` = 81 `DrawPrimitive`).

### 1.3 Guest image: which function issues the refused draw

`tools/analysis/menu_vs_constants_scan.py --movcall` resolves the MSVC COM-call
shape (`mov reg,[vtbl+4*slot]; ...; call reg`). The renderer object's vtable is
at `0x011ad518` (found by searching `.rdata` for the code pointer); its slot
`0x30` is `0x00f874c0`, a body that runs to `0x00f87e60`.

That body is the refused draw. Its device calls, in order:

| Address | Device slot | Argument evidence |
|---|---|---|
| `0x00f8787c` | 47 `SetViewport` | viewport struct built from the clipped rect |
| `0x00f879c5`..`0x00f87d87` | 57 `SetRenderState` (14x) | |
| `0x00f87a2b`..`0x00f87add` | 69 `SetSamplerState` (9x) | stages 0 and 1 |
| `0x00f87af2` | 67 `SetTextureStageState` | `(edi=0, ebx=1 D3DTSS_COLOROP, ebx=1)` — accepted, not logged |
| `0x00f87c01` | 67 `SetTextureStageState` | `(0, D3DTSS_TEXCOORDINDEX=0x0B, 0)` — accepted, not logged |
| `0x00f87c16` | 67 `SetTextureStageState` | `(0, D3DTSS_TEXTURETRANSFORMFLAGS=0x18, 0)` — log line 1 |
| `0x00f87c2b` | 67 `SetTextureStageState` | `(1, 0x0B, 1)` — log line 2 |
| `0x00f87c40` | 67 `SetTextureStageState` | `(1, 0x18, 0)` — log line 3 |
| `0x00f87ca2` | 87 `SetVertexDeclaration` | `[ebp+0x60]` |
| `0x00f87cbf` | 92 `SetVertexShader` | `[ebp+0x74]` (the selected VS object) |
| `0x00f87e47` | 81 `DrawPrimitive` | `(D3DPT_TRIANGLESTRIP=5, start=[ebp+0x2ec], 2)` |

The four `SetTextureStageState` calls (`0x00f87c01/16/2b/40`, with `edi = 0`,
`ebx = 1`) reproduce **exactly, in order**, the three log lines above (the
`TEXCOORDINDEX 0` call is accepted silently by the bridge). The `SetViewport`
refusal that immediately precedes the draw in the drawtrace log is the
`0x00f8787c` call. This identifies the draw function beyond reasonable doubt.

**Inside that whole body there is no `SetVertexShaderConstantF` call site.**
A window scan over `0x00f874c0..0x00f87e60` for slot 94 returns nothing.

The only VS-constant write on the path is an internal call:

```text
00f87d71: lea  ecx,[ebp+0x248]   ; computed 4x4 ortho/scale matrix
00f87d77: push ecx
00f87d78: mov  ecx,ebp
00f87d7a: call 0x00f85f30        ; <- uploads the WVP
```

and `0x00f85f30` is the GFx MVP uploader:

```text
00f85fa1: push 4                 ; Vector4fCount = 4
00f85faf: push edx               ; &matrix
00f85fb2: push 0                 ; StartRegister = 0
00f85fb8: push ebx               ; device
00f86001: mov eax,[ecx+0x178]    ; SetVertexShaderConstantF
00f86007: call eax
```

(the general path of the same function repeats it at `0x00f8614a` with
`StartRegister = 0`, count `4`). That is the `c0+4` the instrumented run logs,
and it is the only writer of the mask.

### 1.4 Guest image: GFx does have a c4/c5 upload — on a different method

`0x00f846e0` is a two-row constant uploader: it writes one `float4` per call,
`start = arg2`, then `start = arg2 + 1`:

```text
00f84717: mov  ebx,[esp+0x28]    ; arg2 = start register
00f8471f: push 1                 ; count = 1
00f8472c: push edx               ; data
00f84730: push ebx               ; start
00f84735: push eax               ; device
00f84738: mov eax,[ecx+0x178]    ; SetVertexShaderConstantF(start, row, 1)
00f8473e: call eax
...
00f8475e: inc  ebx
00f84765: push ebx               ; start + 1
00f84767: mov eax,[ecx+0x178]
00f8476d: call eax
```

Its only call sites are inside the *batch/fill* draw method `0x00f85a90`, and
they pass the start register as an immediate:

| Call site | Pushed start register | Meaning |
|---|---:|---|
| `0x00f85b85` (textured branch, after PS #4/#5 selection) | `4` | c4/c5 |
| `0x00f85bc6` (untextured branch, after PS #2/#3 selection) | `4` | c4/c5 |
| `0x00f85c0f` (guarded by `cmp dword ptr [ebx+0x30],0`, a fill matrix) | `4` | c4/c5 |
| `0x00f85c30` (second matrix `[ebx+0x54]`) | `6` | c6/c7 |

`0x00f85a90` is reached from the renderer's *fill/primitive* virtual slots:
`0x78` (`0x00f86f90`, call at `0x00f8701f`) and `0x7c` (`0x00f86240`, call at
`0x00f862a2`). Those slots are not executed in the measured run; the executed
slot is `0x30`.

Whole-image scan for the slot-94 shape finds 55 sites; only four are inside the
GFx code window (`0xf80000..0xf90000`) and all four are the two helpers above
(`0xf84738`, `0xf84767` in `0x00f846e0`; `0xf86001`, `0xf8614a` in `0x00f85f30`).

### 1.5 Plan and emitter data: the shader genuinely reads c4/c5

`source/shader_packs/ui/generated/menu.gfx.vs.4999d543.v.pica` (generated and
numerically verified by `source/shader_packs/ui/menu_vs_emit.py` against the
D3D `vs_3_0` reference interpreter, 256 samples):

```text
dp4 outpos.x, c0, v0
dp4 outpos.y, c1, v0
dp4 outpos.z, c2, v0
dp4 outpos.w, c3, v0
dp4 outtc0.x, c4, v0
dp4 outtc0.y, c5, v0
mov outclr, v1
```

`source/shader_packs/ui/plans.json` for `menu.gfx.vs.4999d543` records
`uniform_rows: 6` (c0..c5), inputs `position` + `color`, outputs
`position`/`color`/`texcoord0`. So the plan, the emitter and
`vs_cpu_safe()`'s `uvgen=1` all agree: `texcoord0` comes from c4/c5 and from
nothing else. The plan is **not** wrong, and there is no stream-UV variant in
play (see 1.1: the declaration has no UV element at all).

---

## 2. Mechanism (determined)

Call chain of the measured draw (static addresses, confirmed by the log order):

```text
GFx renderer vtable 0x011ad518 slot 0x30 = 0x00f874c0  ("rect" draw)
  0x00f844d0   clip/scale the rect
  0x00f84ec0   SetPixelShaderConstantF(c0, ARGB colour)        [slot 109, 0x1b4]
  0x00f87af2   SetTextureStageState(0, COLOROP, 1)                    [slot 67]
  0x00f8787c   SetViewport(clipped rect)                       [slot 47]
  0x00f87bb3   4x SetTexture(stage 0..3)                         [slot 65]
  0x00f87c01   SetTextureStageState(0, TEXCOORDINDEX, 0)
  0x00f87c16   SetTextureStageState(0, TEXTURETRANSFORMFLAGS, 0)   <-- log line 1
  0x00f87c2b   SetTextureStageState(1, TEXCOORDINDEX, 1)           <-- log line 2
  0x00f87c40   SetTextureStageState(1, TEXTURETRANSFORMFLAGS, 0)   <-- log line 3
  0x00f87ca2   SetVertexDeclaration(pos+colour, no uv)
  0x00f87cbf   SetVertexShader(menu.generic.vs 4999d543, uvgen=1)
  0x00f87ccb   SetPixelShader (via 0x00f859e0)
  0x00f87d52   0x00f84ec0 -> SetPixelShaderConstantF(c0, colour)
  0x00f87d7a   0x00f85f30 -> SetVertexShaderConstantF(0, wvp, 4)   <-- c0..c3 only
  0x00f87de5   write 4 SHORT2 positions into the dynamic VB, unlock
  0x00f87e47   DrawPrimitive(D3DPT_TRIANGLESTRIP, start, 2)
```

* The engine's *intent* for c4/c5 is the fill/texgen matrix, uploaded as two
  rows (`0x00f846e0`, start = 4 and 6) by the batch/fill method
  (`0x00f85a90`, slots 0x78/0x7c).
* The draw that actually runs is the rect method (slot 0x30). It computes the
  same kind of rect/UV data in registers and writes the quad, but it never
  uploads the texgen rows. **The bridge therefore does not drop c4/c5 — the
  guest never sends them for this draw.**
* Under D3D9, a vertex-shader float constant register that the application has
  never written reads as **0**. Retail consequently executes this program with
  `c4 = c5 = 0`, so `texcoord0 = (0,0)` for all four vertices and the draw
  samples texel (0,0) of the bound texture. The colour of the fill comes from
  `SetPixelShaderConstantF(c0, ARGB)` (`0x00f84ec0`), not from the UV, which is
  why a solid/fade rect is not visibly broken in retail.

### 2.1 Not determined

1. **Whether the rect method expects a caller to have uploaded c4/c5.** Slot
   0x30 is a virtual method, and its dispatcher (GFx display-list/batch core)
   was not located; there is no static call site (`call 0x00f874c0` count: 0)
   and no dynamic evidence either way. What *is* determined is that on the
   measured path nothing uploads them, so the draw is executed with zeros.
2. **Whether the 16-byte vertex write is the full quad.** `0x00f82760(4,4)` is
   followed by a single 16-byte store; the exact vertex format (`SHORT2`
   position only, stride 4) is inferred, not proven. It does not affect the
   c4/c5 question because the declaration carries no UV element.

Experiments that would settle (1), all cheap and none requiring a new build
feature:

* in the existing instrumented COM build, log the guest return address
  (`[esp]` at the thunk) for every `SetVertexShaderConstantF` and for
  `DrawPrimitive`, then map it with `tools/analysis/menu_vs_constants_scan.py
  --dis`; one 30 s run answers whether *any* caller ever writes c4/c5 before
  this draw;
* set a one-shot log on `0x00f846e0` entry (`StartRegister` argument) and on
  `0x00f874c0` entry; a run where the rect draw happens first proves the order
  beyond doubt;
* if a debugger is acceptable, break on the guest `SetVertexShaderConstantF`
  thunk, capture one rect frame, and walk one level up the guest stack.

---

## 3. What retail produces, and why the gate is wrong

With `c4 = c5 = 0`:

```text
texcoord0.x = dot(position, (0,0,0,0)) = 0
texcoord0.y = dot(position, (0,0,0,0)) = 0
```

so every fragment samples `(0,0)` of texture stage 0/1. For the measured
one-draw frame this is benign (solid fade/tint rect, colour in PS c0). For a
textured quad it would be a visibly degenerate image — retail accepts that
because the path is not used for textured quads.

Our bridge already models this exactly: `d9_clear_vs_constants_f()` zeroes
`vs_constants_f` on create/reset, and `fetch_raw()` computes the texgen from
`vs_constants_f[4..5]` (`source/d3d9_core.c:3893-3900`). The only thing that
prevents the draw is the *gate* in `source/d3d9_com.c`:

```c
3052:    if(g.vs->menu.backend_uvgen&&(g.constants_mask&0x30u)!=0x30u){
...
3066:        return D9_UNSUPPORTED;
3067:    }
```

That gate treats "c4/c5 were never written" as a missing capability. It is not:
it is the D3D9 default, and on the only executed menu path it is the *normal*
case. A refusal there can never be satisfied, which is why every frame is
refused forever (`draws=0 refused=N`).

---

## 4. Patch proposal (for the coordinator; not applied here)

File `source/d3d9_com.c`, function `menu_vs_state()`, lines 3052-3067. Replace
the refusal with a named, `N3DS_D3D9_QUIET`-collapsed diagnostic and let the
draw proceed with the D3D9 default zeros. Nothing else changes: no caps field,
no new plan, no new backend path, no change to `MaxVertexShaderConst`, and the
`c0..c3` clip check at line 3962 still runs.

```c
    if(g.vs->menu.backend_uvgen&&(g.constants_mask&0x30u)!=0x30u){
        /* D3D9 defines every vertex-shader float constant as 0 until the guest
         * writes it.  The measured GFx menu rect draw uploads only the WVP
         * (SetVertexShaderConstantF c0+4); retail therefore runs this
         * program's texgen with c4=c5=0 and writes texcoord0=(0,0).  The core
         * already reads the zeroed bank, so the draw is defined and drawable.
         * Record the case by name instead of refusing: on this path the gate
         * can never be satisfied.  N3DS_D3D9_QUIET collapses the repeat. */
        unsigned tc=8u;int have_tc=0;char note[D9_MENU_SHADER_REASON_MAX];
        if(g.device&&!d9_get_texture_stage_state(g.device,0,D9_TSS_TEXCOORDINDEX,&tc))have_tc=1;
        snprintf(note,sizeof note,
                 "%s: texgen c4/c5 were never uploaded; D3D9 default zeros give "
                 "texcoord0=(0,0) (constants_mask=0x%x decl pos=%u uv=%u colour=%u tc0=%s%u)",
                 g.vs->menu.id,g.constants_mask,
                 decl->position!=UINT32_MAX,decl->uv!=UINT32_MAX,
                 decl->color!=UINT32_MAX,have_tc?"":"?",have_tc?tc:8u);
        d3d_log("menu.generic.vs",note);
    }
    return 0;
```

Notes for the apply:

* keep the existing comment above the block or fold it into the new one — it
  already predicted this case ("a declaration with uv plus TEXCOORDINDEX 0
  means the engine expects stream UVs, not texgen"), but the measured draw has
  *no* uv element, so the texgen is genuinely used, with zeros;
* use `d3d_log`, not `d3d_fail`: a successful draw must not leave
  `d9_com_last_diagnostic()` describing a failure;
* do **not** "fix" this by making the core substitute identity/UV-rect maths:
  that would invent a value D3D9 does not define and would silently change
  every textured texgen draw.

Two adjacent D3D9-legality gaps found by the same scan are **deliberately not
part of this patch** (they are not needed to unblock the draw, and each needs
its own measurement):

* `D3DTSS_TEXTURETRANSFORMFLAGS` (type 24, value 0 = `D3DTTFF_DISABLE`) is
  refused although 0 is the default and is inert with a vertex shader bound;
* `SetTextureStageState(stage 1, TEXCOORDINDEX, 1)` is refused ("stage 1 only
  0"), although with a vertex shader bound the stage texcoord index has no
  effect on the sample.

---

## 5. Test proposal

### 5.1 New case (this gate has no test today)

`tests/tev_com_smoke.c` already owns the COM draw gate and has a mock backend
whose `mock_draw()` sees the decoded `D9Vertex` array, so the new case belongs
there, after the FVF 0x142 block (line ~311):

1. create a texgen VS (`build_menu_vs(..., texgen=1, ...)`, uvgen=1) and bind a
   declaration with POSITION + COLOR0 and **no** UV element (e.g. FVF 0x142 is
   not usable because it carries tex1; build an explicit declaration or use
   FVF 0x152/`D3DDECLUSAGE` list with pos+color only);
2. upload **only** c0..c3 (`SetVertexShaderConstantF(0, rows, 4)`);
3. `BeginScene` + `DrawPrimitive` must return `D3D_OK` (not
   `D3DERR_NOTAVAILABLE`) and the mock must see one draw;
4. the vertices handed to `mock_draw()` must have `u == 0.0f && v == 0.0f`
   (the recorded D3D9 default), and the run log must contain the named
   `texgen c4/c5 were never uploaded; D3D9 default zeros` line exactly once
   per distinct reason (quiet collapse);
5. then upload c4/c5 explicitly (`SetVertexShaderConstantF(4, rows, 2)`) and
   assert the decoded `u/v` equal the matrix product for each vertex — this is
   the anti-regression for "someone made the fix by ignoring the bank".

### 5.2 Existing tests

* **`tests/tev_com_smoke.c` line 299-311** is the closest existing coverage:
  it uploads c0..c7 (line 193, `{0, DATA, 8}`) and asserts that the texgen VS
  draw is still refused for a *different* reason (`PICA` / `vertex shader` /
  `CPU transform`). It must keep passing unchanged — if it starts failing, the
  patch widened the gate instead of only removing the c4/c5 refusal.
* **`tests/menu_vs_family_smoke.c`** (`backend_uvgen == 1`, real dumped
  `6186c545`/`4999d543` bytes) is the anti-regression for the plan bit: the
  patch must not touch `vs_cpu_safe()` or `backend_uvgen`.
* **`tests/two_stage` / `tests/pica_tev`** cover "constants reach the TEV/core
  bank"; they catch a fix that stops forwarding c4/c5 to the core.
* No existing test asserts the `texgen dp4 needs vertex constants c4 and c5`
  text (checked: `tests/*.c`, `tests/*.py`), so a regression that re-adds the
  refusal would only be caught by 5.1(3).

---

## 6. Reproduction commands used here (read-only)

```powershell
# every device-vtable call site of SetVertexShaderConstantF, with context
python tools\analysis\menu_vs_constants_scan.py --movcall --slots 94

# the executed draw function: all device calls in 0x00f874c0..0x00f87e60
python tools\analysis\menu_vs_constants_scan.py --movcall --ctx 0 `
  --slots 47,57,65,67,69,81,87,92,94,109 --window 0x00f874c0 0x00f87e60

# the MVP uploader and the two-row texgen uploader
python tools\analysis\menu_vs_constants_scan.py --dis 0x00f85f30 0x00f86020
python tools\analysis\menu_vs_constants_scan.py --dis 0x00f846e0 0x00f84780

# the emitted, numerically verified program (c4/c5 usage)
type source\shader_packs\ui\generated\menu.gfx.vs.4999d543.v.pica
```

Wall time for this investigation: ~18 minutes (19:00-19:18 local), single
process, no engine run, no ARM build, no test suite.
