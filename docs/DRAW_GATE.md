# The draw gate: GFx cannot fill its dynamic vertex buffer inside `BeginScene`

Measured 2026-11-29, host slice only. Binary:
`C:\SkyrimN3DS_build\host_texfix3\run_tesv_slice_1288\tesv_slice.exe`
(6,903,296 B). Guest: retail `C:\skyr\TESV.exe` (image base `0x00400000`),
root `C:\SkyrimN3DS_build\harness_skyrim`.

New measurement (own dir, one process, timed dump at 600 s, exit via
`TESV_DUMP_AFTER_MS` watchdog):

```
OutDir: C:\SkyrimN3DS_build\agent_drawgate\run1
log:    trace.err (3,404,931 B)   elapsed 608.6 s, 53 presented frames
env:    TESV_MEMPROBE=1 TESV_D3D9_CAPS_PROBE=1 TESV_D3D9_SM3_GATE_PROBE=1
        TESV_D3D9_HDR_LDR_FALLBACK=1 TESV_D3D9_DEPTH_PAIR_PROBE=1
        TESV_D3D9_BUDGET_MB=92 TESV_FORCE_MENU=1 TESV_NATIVE_REG_GUARD=1
        N3DS_VCLOCK=1 N3DS_IRC_PATH=C:\SkyrimN3DS_build\ir_container\tesv.irc
        + TESV_D3D9_TRACE=1 TESV_MENU_TRACE=1 N3DS_PC_RING=1
        + TESV_DUMP_AFTER_MS=600000
arg:    C:\skyr\TESV.exe C:\SkyrimN3DS_build\harness_skyrim 2000000000 167772160
```

`TESV_D3D9_TRACE=1` adds one stderr line per COM call (caller + args). Guest
threads write stderr concurrently, so some lines are split; every number below
was cross-checked as a substring count and, where possible, against whole
frames split on the `BeginScene` prefix. A refused call prints **two** lines
(`[d3d9] ...` plus the `[d3d9-trace] diagnostic:` echo), which is why raw
message counts are double the real call counts.

Source citations name the function and quote the code, because
`source/d3d9_com.c` had **uncommitted changes** when this note was written
(`git status` dirty; `HEAD` = `1cbe13e`). In particular the rect-`Clear`
refusal quoted in §1/§2.3 exists in `HEAD` and in the measured binary, but the
working tree now contains a `d9_clear_rects` implementation (§5 item 2).
`lock_buffer`/`unlock` are identical in `HEAD` and in the working tree.

## 1. What the loop actually is

The loop is a **real D3D9 frame pump that presents**, not a draw-less idle
spin: 53 `Present` calls in 600 s. Frames 20–23 are **byte-identical**
(46,194 B each), i.e. one deterministic per-frame sequence:

| per frame (= per `BeginScene`) | count | note |
|---|---:|---|
| `BeginScene` / `EndScene` / `Present` | 1 / 1 / 1 | all `S_OK` |
| `Clear` (slot 43, rect) | 2 | both `caller=0x00cd5eb9`, both `D3DERR_NOTAVAILABLE` |
| `SetViewport` (47) | 5 | 3 engine full (2 × `0xcd5e8b` + 1 × `0xcd3605`) `S_OK`; 2 GFx sub-rect (`0xf8788a`) refused |
| `SetTextureStageState` (67) | 10 | 6 refused (2 × type 24, 1 × stage-1 `TEXCOORDINDEX=1` per GFx pass) |
| `SetTexture` (65) | 26 | all bound (`S_OK`) |
| `SetRenderState` / `SetSamplerState` | 75 / 19 | |
| `SetVertexDeclaration` / `SetVertexShader` / `SetPixelShader` | 3 / 6 / 6 | |
| `SetIndices` (104) | 2 | GFx `0x50007690` |
| **`VertexBuffer9::Lock` (11)** | **2** | both `this=0x50007680`, both `0x8876086c` |
| **`VertexBuffer9::Unlock` (12)** | **0** | never reached |
| **`SetStreamSource` (100)** | **0** | never reached |
| **`DrawPrimitive` / `DrawIndexedPrimitive`** | **0 / 0** | |

Over the whole run: 54 `BeginScene`, 53 `EndScene`, 53 `Present`, 108
`VertexBuffer9::Lock` lines (≈2/frame), **0** `Unlock`, **0**
`SetStreamSource`, **0** `DrawPrimitive`, **0** `DrawIndexedPrimitive`, **0**
`SetTexture: texture native is missing` (the 85,156 rejections the earlier note
blamed no longer occur; every measured `SetTexture` binds).

One measured frame (`trace.err` line 7769 onward, first GFx pass abbreviated;
the steady frame contains two such passes):

```
BeginScene                caller=00cda642 -> 0x00000000
SetRenderTarget           caller=00ce7ee8 -> 0x00000000
SetDepthStencilSurface    caller=00ce7f98 -> 0x00000000
SetViewport  (full)       caller=00cd5e8b -> 0x00000000
Clear count=1 rect        caller=00cd5eb9 -> 0x8876086a   rect clear refused
SetRenderState            caller=00cdf468 -> 0x00000000
GetRenderTarget / Surface GetDesc / Release        caller=00f8759*  (GFx)
SetViewport (sub-rect)    caller=00f8788a -> 0x8876086a   refused, ignored
SetRenderState x9, SetSamplerState x10, STS x5     caller=00f87*  (decl/VS/PS/freq)
SetVertexDeclaration 0x50007370, SetVertexShader 0x500073b0
SetPixelShader 0x50007540, SetStreamSourceFreq 0x0001, SetIndices 0x50007690
SetPixelShader 0x500075f0, Set*ShaderConstantF
IDirect3DVertexBuffer9::Lock this=0x50007680 off=0x00000000 bytes=0xf0 flags=0x1000 -> 0x8876086c
SetPixelShader 0, SetVertexShader 0, SetTexture 0
SetSamplerState           caller=00a62429
EndScene                  caller=00cd229a -> 0x00000000
Present                   caller=00ce7e03 -> 0x00000000
```

Frame 20 starts with `SetViewport/0xcd5e8b`, `Clear/0xcd5eb9`,
`SetRenderState/0xcdf468`, then GFx pass A (`0xf8788a` .. `Lock/0xf827ca`),
`SetTexture/0x896e02` ×16, a second engine `SetViewport+Clear` pair, the engine's
fixed-function pass (`0xcdf2cd`, `SetTransform/0xcd32d1`, `0xcd34cc`,
`SetViewport/0xcd3605`), then GFx pass B (`0xf8788a` .. `Lock/0xf827ca`),
`SamplerState/0x00a62429`, `EndScene/0xcd229a`, `Present/0xce7e03`. Both GFx
passes stop at the vertex-buffer lock; neither reaches `SetStreamSource` or a
draw.

**Important correction to `docs/HANDOFF_NEXT.md` / `docs/TESV_PROBE_ROUTE.md`:**
the older 20-minute `host_gapfix_run` log (`152,017` rect `Clear`, `173,307`
`SetViewport` refusals, `85,156` rejected binds, `0` `BeginScene`) is **not
reproduced** by the texfix3 binary. In this run the first `Clear`/`SetViewport`/
`SetTextureStageState` occur *inside* the first `BeginScene` (line 7769) — there
is not a single such call before it. The old draw-less spin was a frame that
never reached `BeginScene`; the current binary reaches real frames. Whether the
texfix3 texture-publish fix or trace-induced timing produced that change is not
separated here (see §7).

## 2. Guest call chain

### 2.1 The per-frame semaphore handshake (this is `[sync] ... caller=006a0935`)

`0x006a0935` is **not** a D3D9 release. It is the return address of
`KERNEL32!ReleaseSemaphore` inside the small signal thunk at `0x006a0920`, one
signal per frame from the main thread:

```
006a0920  56                push esi
006a0921  8b7104            mov esi,[ecx+4]
006a0924  8b4614            mov eax,[esi+0x14]
006a0927  6a00              push 0
006a0929  83c614            add esi,0x14
006a092c  6a01              push 1
006a092e  50                push eax
006a092f  ff1560b10601      call [0x106b160]     ; KERNEL32!ReleaseSemaphore
006a0935  85c0              test eax,eax         ; <-- "caller=006a0935"
006a0937  740a              je   0x6a0943
006a0939  83c604            add  esi,4
006a093c  56                push esi
006a093d  ff1550b10601      call [0x106b150]     ; KERNEL32!InterlockedIncrement
006a0943  5e / c3           pop esi; ret
```

Its caller `0x0069d153` is in `0x0069cbd0`, the frame handshake (wait, tick,
signal, menu update):

```
0069d137  8b0d0883b301      mov  ecx,[0x1b38308]
0069d13d  e80e380000        call 0x6a0950        ; Wait([obj+4+0x14], INFINITE)
0069d142  8b0d0883b301      mov  ecx,[0x1b38308]
0069d148  e8e3390000        call 0x6a0b30
0069d14d  8b0d0883b301      mov  ecx,[0x1b38308]
0069d153  e8c8370000        call 0x6a0920        ; signal (the [sync] release h=509)
0069d158  8d4c240f          lea  ecx,[esp+0xf]
0069d15c  e8df690500        call 0x6f3b40
0069d16e  8b0d48352e01      mov  ecx,[0x12e3548] ; UI manager singleton
0069d174  e817fd3b00        call 0xa5ce90
```

In the older `host_gapfix_run` log the same pump also printed six
`[sync] set h=52d..534` lines (`SetEvent` on the eight `kind=3` events it
created); this texfix3 run prints **no** `[sync] set` line at all, another
measured difference between the two loops.

### 2.2 Frame begin / end / present wrappers (all checked)

```
00cda634  8b4738            mov eax,[edi+0x38]      ; device
00cda639  8b91a4000000      mov edx,[ecx+0xa4]      ; slot 41 BeginScene
00cda640  ffd2              call edx
00cda642  85c0              test eax,eax            ; CHECKED
00cda644  7d05              jge  0xcda64b
00cda646  32c0 / 5f / 59 / c3   xor al,al; pop edi; pop ecx; ret   ; BeginFrame fails

00cd2291  8b91a8000000      mov edx,[ecx+0xa8]      ; slot 42 EndScene
00cd2298  ffd2              call edx
00cd229a  85c0              test eax,eax            ; CHECKED
00cd229c  7d04              jge  0xcd22a2

00ce7df5  8b5144            mov edx,[ecx+0x44]      ; slot 17 Present
00ce7e01  ffd2              call edx
00ce7e03  33c9              xor  ecx,ecx            ; CHECKED via setge
00ce7e05  85c0              test eax,eax
00ce7e07  0f9dc1            setge cl
```

`SetRenderTarget` (`0x00ce7eb0`) and `SetDepthStencilSurface` (`0x00ce7f70`)
are cached per target, which is why each appears **once in the whole 53-frame
run** (frame 1), not once per frame.

### 2.3 The rect `Clear` + `SetViewport` helper (`0x00cd5d00`) — result ignored

Both `Clear` and the non-full `SetViewport` come from `0x00cd5d00` /
`0x00f874c0`; the engine's own pair is the *last two calls* of `0x00cd5d00`:

```
00cd5e7b  8d9670040000      lea  edx,[esi+0x470]    ; VIEWPORT9 on the stack
00cd5e81  52 / 50           push edx; push eax      ; (this, pViewport)
00cd5e83  8b81bc000000      mov  eax,[ecx+0xbc]     ; slot 47 SetViewport
00cd5e89  ffd0              call eax
00cd5e8b  d98694030000      fld  dword [esi+0x394]  ; <-- result NOT tested
...
00cd5ead  52                push edx                ; pRects (one RECT on stack)
00cd5eae  6a01              push 1                  ; Count = 1
00cd5eb0  50                push eax                ; this
00cd5eb1  8b81ac000000      mov  eax,[ecx+0xac]     ; slot 43 Clear
00cd5eb7  ffd0              call eax
00cd5eb9  5f / 5d / 5e / 5b   pop edi; pop ebp; pop esi; pop ebx   ; <-- epilogue
00cd5ebd  83c410            add  esp,0x10
00cd5ec0  c20800            ret  8
```

`0x00cd5eb9` is the first epilogue instruction: **EAX (`D3DERR_NOTAVAILABLE`)
is discarded**. The rect clear of a 1-element RECT list is refused with
`0x8876086a` twice per frame and nothing in the engine reacts. (Measured
binary = `HEAD` `1cbe13e`; the working tree now has `d9_clear_rects`.)

`0x00cd5d00` is reached from `0x00cd9ab2` inside `0x00cd98a0`, the
render-target-group routine that also calls `0x00ce7d40` (render-target slot
release) three times; `0x00cd98a0` is therefore "bind the current target group,
then set viewport + clear it".

### 2.4 The GFx (Scaleform) batch path — the gate

`0x00f8xxxx` is Scaleform GFx (the image contains GFx ActionScript messages
such as `"Error: %s, GFx_SpriteGotoAndPlay needs one arg"` at `0x1102797`).

`0x00f82760` = "reserve N vertices in the dynamic buffer":

```
00f82794  8b4638            mov  eax,[esi+0x38]     ; write cursor
00f8279d  3bd9              cmp  ebx,ecx
00f827a9  b800100000        mov  eax,0x1000         ; D3DLOCK_NOOVERWRITE
00f827b5  b800200000        mov  eax,0x2000         ; or D3DLOCK_DISCARD at 0
...
00f827ba  8b0a              mov  ecx,[edx]          ; VB vtable
00f827bc  8b492c            mov  ecx,[ecx+0x2c]     ; slot 11 Lock
00f827bf  50                push eax                ; flags
00f827c0  8d442418          lea  eax,[esp+0x18]
00f827c4  50                push eax                ; &data
00f827c5  57                push edi                ; bytes
00f827c6  53                push ebx                ; offset
00f827c7  52                push edx                ; this
00f827c8  ffd1              call ecx
00f827ca  85c0              test eax,eax            ; CHECKED
00f827cc  7c22              jl   0xf827f0          ; failure -> return 0, no cursor result
00f827f9  ...               ; success: store locked pointer + offset
```

The two callers (tri-list and the 4-vertex quad path) gate *the whole batch* on
that 0 return:

```
00f865fd  e85ec1ffff        call 0xf82760           ; tri-list batch, stride 0x14
00f86602  85c0              test eax,eax
00f86604  0f845e040000      je   0xf86a68          ; -> epilogue, skip everything
...
00f867e8  56 / 52 / 6a04    push count; push start; push 4 (TRIANGLESTRIP)
00f867ed  8b8144010000      mov  eax,[ecx+0x144]    ; slot 81 DrawPrimitive
00f867f3  ffd0              call eax

00f87e0e  e84da9ffff        call 0xf82760           ; quad: push 4 (stride); push 4 (count) = 16 B
00f87e13  85c0              test eax,eax
00f87e15  743e              je   0xf87e55          ; -> epilogue, skip everything
00f87e1f  8910 / 894804 / ..                       ; one 16-byte vertex written to [eax]
00f87e34  e8e7a9ffff        call 0xf82820           ; Unlock + SetStreamSource
00f87e47  8b9244010000      mov  edx,[edx+0x144]    ; slot 81 DrawPrimitive
00f87e4d  6a02 / 51 / 6a05  push 2; push start; push 5 (TRIANGLEFAN)
00f87e53  ffd2              call edx
00f87e55  pop edi / pop esi / pop ebp / pop ebx     ; epilogue
```

`0x00f82820` is the "apply" step: `[[vb]]+0x30` (slot 12 `Unlock`), then
`[device vtable+0x190]` (slot 100 `SetStreamSource`). Because the lock fails,
neither runs — which is exactly the measured `Unlock = 0`, `SetStreamSource = 0`.

The engine's stage-state calls around the batch are also unchecked (`EAX` is
overwritten by the next `mov eax,[ebp+0x1ac]` at `0xf87c0e/23/38/4d`).

### 2.5 Why the lock fails: the bridge refuses every in-scene buffer lock

`source/d3d9_com.c:1601` (`lock_buffer`):

```c
if(!o||(o->kind!=VB&&o->kind!=IB)||o->lock_guest||g.phase||
   offset>=o->bytes||flags&~0x3010u)return D9_INVALID;
```

and `source/d3d9_com.c:1628` (`unlock`):

```c
if(!o||!o->lock_guest||(g.phase&&o->kind!=TEX))return D9_INVALID;
```

`g.phase` is `1` from `BeginScene` to `EndScene` and `2` until `Present`
(`begin_scene` `d3d9_com.c:2152`, `end_scene` `2166`, `present` `4470`). So a
**vertex/index buffer lock is only accepted outside any scene**, while a
*texture* lock is explicitly allowed in-scene (`d3d9_core.c:1276`: "LockRect is
legal inside BeginScene"). The refusal is silent (no `d3d_fail`), which is why
the log has no `[d3d9] Lock:` line at all.

Measured lock arguments: `offset=0x0,0xf0,0x1e0,…,0x2a30`, `bytes=0xf0`,
`flags=0x1000` (`D3DLOCK_NOOVERWRITE`) on `0x50007680`, the buffer created by
`CreateVertexBuffer` from `0x00f82667` (`len=0xc0000, usage=0x208
DYNAMIC|WRITEONLY, FVF=0, pool=0`). Its creation log line even states the
intended contract:

```
[d3d9] CreateVertexBuffer: DYNAMIC accepted as CPU-staged storage;
        every Lock/Unlock is copied and upload is deferred to the draw
```

Every condition in `lock_buffer` other than `g.phase` is satisfied by the
measured call, so `g.phase` is the rejecting term.

## 3. Is the loop "legitimately not drawing"?

No. It is a complete, successful frame that enumerates GFx geometry:

* `BeginScene` → target/depth → clear → GFx state block → `SetIndices` →
  `SetVertexShader`/`SetPixelShader` (created objects, `S_OK`) →
  **`VertexBuffer9::Lock` fails** → GFx returns from the batch routine with
  `je` to its epilogue (`0xf86604`, `0xf87e15`) → state reset → `EndScene` →
  `Present` (`S_OK`). This happens twice per frame (two GFx passes).
* The 85,156 `SetTexture: texture native is missing` refusals that the earlier
  note blamed are **gone** in this binary (0 occurrences); the textures bind
  and the frame proceeds.
* The engine's own 3D pass in this configuration issues only a
  fixed-function state flush (`0xcdf468`, `0xcdf2cd`), `SetTransform`
  (`0xcd32d1`/`0xcd34cc`) and a full `SetViewport` (`0xcd3605`). It never
  binds a stream, so with `TESV_FORCE_MENU=1` (menu only, no world) it has
  nothing to submit. The only guest code that *wants* to draw is GFx.

So the loop is not a UI composite that has nothing to draw: it is a UI
composite whose vertex batch is dropped by a port refusal.

## 4. What is checked vs ignored (measured)

| call | guest site | result handling |
|---|---|---|
| `Clear` (rect) | `0x00cd5eb7`, ret `0x00cd5eb9` | **ignored** (immediate epilogue) |
| `SetViewport` (engine, full) | `0x00cd5e83`, ret `0x00cd5e8b` | **ignored** |
| `SetViewport` (GFx, sub-rect) | `0x00f87888`, ret `0x00f8788a` | **ignored** |
| `SetTextureStageState` ×5/pass | `0xf87afe…0xf87c4d` | **ignored** (EAX overwritten) |
| `SetRenderTarget` / `SetDepthStencil` | `0xce7ed7` / `0xce7f96` | checked (`jl` → false), cached |
| `BeginScene` / `EndScene` / `Present` | `0xcda640` / `0xcd2298` / `0xce7e01` | checked |
| `VertexBuffer9::Lock` | `0xf827c8`, ret `0xf827ca` | **checked, and it gates the draw** |

Consequence: rect `Clear`, sub-rect `SetViewport` and the three extra stage
states are **not** the draw gate — the engine/Gfx ignore their HRESULTs and
continue. They are pixel-correctness bugs only.

## 5. Ranked next steps

1. **(Recommended) Accept in-scene `IDirect3DVertexBuffer9::Lock` /
   `Unlock` for `D3DUSAGE_DYNAMIC` buffers.** Change `lock_buffer()` to allow
   `g.phase==1` when `o->usage & 0x200` (`D3DUSAGE_DYNAMIC`) and the flags are
   `D3DLOCK_DISCARD|D3DLOCK_NOOVERWRITE`; make `unlock()` accept the same class
   (it already allows textures in-scene). This is exactly what D3D9 permits and
   what GFx's `0xf82760` needs; it unblocks 108 measured lock attempts per 600 s
   and with them `0xf82820` (Unlock + `SetStreamSource`) and the two
   `DrawPrimitive` sites at `0xf867ed` / `0xf87e47`.
   Test: extend the buffer-lock test to cover in-scene DYNAMIC lock/unlock,
   the non-DYNAMIC refusal, and the flag mask; assert the first
   `DrawPrimitive` appears (`TESV_DRAW_PROBE=1` / `TESV_D3D9_CAPTURE_DRAWS`).
2. Rect `Clear` (`pRects`/Count) — needed for the background pixels of every
   frame (2 per frame refused), but it can never produce a draw. **Already
   implemented in the working tree** (`d9_validate_clear_rects` +
   `d9_clear_rects`, in-scene `g.phase==1` path in `clear()`); it was not part
   of the measured binary and is not re-measured here.
3. `D3DTSS_TEXTURETRANSFORMFLAGS` (type 24, value 0 = `D3DTTFF_DISABLE`) and
   stage-1 `TEXCOORDINDEX=1`. The value-0 cases are the D3D9 default and are
   no-ops; accepting them removes 6 refused stage-state calls per frame (4 ×
   type 24 + 2 × stage-1 `TEXCOORDINDEX`, 321 calls over the run) without
   changing truth.
4. Non-full `SetViewport` (GFx sets a viewport smaller than the 512x1024
   depth-pair target; the values are not logged). Ignored by the guest, so it
   is a correctness/scissor item, not the draw gate.
5. Nothing else in the measured set is a candidate: `Bink` is only
   `_BinkSetSoundSystem` returning NULL for audio; render-target creation and
   `GetRenderTargetData` are not called in the loop; there is no menu-state
   gate on the draw path (GFx submits; the port refuses the buffer lock).

## 6. Reproduction

```powershell
# single process, own OutDir, ~10 min, exits by itself at TESV_DUMP_AFTER_MS
$env:TESV_D3D9_TRACE='1'; $env:TESV_DUMP_AFTER_MS='600000'
tesv_slice.exe C:\skyr\TESV.exe C:\SkyrimN3DS_build\harness_skyrim 2000000000 167772160
# then count with substring matches (lines interleave between guest threads):
#   '::BeginScene slot=41'            -> 54
#   '::Present slot=17'               -> 53
#   'VertexBuffer9::Lock slot=11'     -> 108   (all -> 0x8876086c)
#   '::SetStreamSource slot=100'      -> 0
#   '::DrawPrimitive slot=81'         -> 0
```

## 7. What this report does NOT prove

* That lifting the in-scene buffer-lock refusal actually yields a
  `DrawPrimitive`: no source was changed for this investigation (doc-only
  task). The gate is proven; the post-gate result is not.
* Whether that first draw then passes `shader_gate()` (`d3d9_com.c:4059`) and
  the backend. The GFx VS/PS objects exist (`SetVertexShader 0x500073b0`,
  `SetPixelShader 0x50007540` returned `S_OK`), but no draw has ever been
  submitted, so nothing about its pixel output is measured.
* Why the older `host_gapfix_run` binary never left its draw-less spin. The
  texfix3 run differs in at least two variables (binary version, trace-induced
  timing); the 152k-clear loop is **not** reproduced and the cause of the
  difference is not attributed.
* The actual RECT and VIEWPORT numbers: the bridge logs only the pointers
  (`0x1d20fef0`, `0x1d20fd64`), so the refused rectangles are unknown.
* The role of the two GFx passes per frame — most likely the depth-pair
  probe's two targets, not verified.
* The `TESV_DRAW_PROBE` note at `d3d9_com.c:2505` ("gates the draw on the high
  byte of its first argument") was not re-measured here; in this run the
  wrapper is reached and stops at the buffer lock before any argument gate
  could matter.
* Nothing here is a frame, an Azahar result or a New 3DS result. Host only.

## Status after the fix (2026-11-29 18:00)

Two of the open items above are now closed in the working tree, and one
instrumentation gap is closed:

* **In-scene buffer lock (the gate itself).** `d9_buffer_lock()` no longer
  refuses inside `BeginScene`/`EndScene`, and `lock_buffer()`/`unlock()` drop
  the `g.phase` guard. Buffers are host-backed, so the lock needs no backend
  work on any backend. `tests/null_backend_smoke.c` now asserts the measured
  sequence (lock with `D3DLOCK_NOOVERWRITE`, write, unlock, draw) instead of
  the old refusal. A first `DrawPrimitive` is **not yet observed**; the host
  pre-frame stage (~400,000 refusals, ~505 s) has to finish first.
* **The refused RECT and VIEWPORT numbers are now logged.** `SetViewport`
  prints the requested `x,y,w,h,minz,maxz` in its refusal, and
  `d3d9_core.c` prints stage, D3DTSS type and value for every refused
  `SetTextureStageState` (previously only the type name list). A core
  diagnosis that already starts with the method name is no longer prefixed
  twice (`[d3d9] SetTextureStageState: SetTextureStageState: ...`).
* **Rectangle `Clear`** is implemented (queued and in-scene paths, clipping,
  `Count=0`, scissor-backed colour clears) and covered by
  `tests/d3d9_clear_rect_smoke.c`; citro3d rectangle depth/stencil clears stay
  a named `D3DERR_NOTAVAILABLE` refusal.

Consequences for this document's earlier statements:

* "The 152k-clear loop is not reproduced" is consistent with the refusals
  being replaced by accepted calls: an accepted clear logs nothing, so the
  loop is no longer visible in the log at all. Measure engine progress by
  `BeginScene`/`Present`/draw counts, not by clear-refusal lines.
* The "2 x type 24" refusal in the per-frame table is now printable as
  `stage <n> type 24 (value <v>)`, which is what the measurement should quote
  from now on.
