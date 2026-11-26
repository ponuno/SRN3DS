# Handoff — Skyrim 2011 → New 3DS port (`SRN3DS`)

This is the working context for the next agent. Read this, then `docs/PORT_LOG.md`
(the append-only journal) and `docs/DEVICE_BRINGUP.md` (real emulator runs).

## What the project is

Recompiled/lifted Skyrim (TESV 1.9.32.0.8, x86) running on New 3DS:
- the guest PE is lifted to C/IR (`source/lift*`, `staged/`), imports are bound to
  host shims (`source/win32_*.c`, `source/d3dx_*`), D3D9 is reimplemented on top
  of a PICA200/citro3d backend (`source/d3d9_*`).
- There is also a parallel, honest **menu-SWF** pipeline (Scaleform SWF parsing,
  tessellation, A8 glyph atlas, real D3D9 draws on the host COM demo).
- Shipping target is a CIA (`tools/build_cia.ps1`); `.3dsx` is used for Azahar.

## Non-negotiable rules

- `DevCaps` is exactly `0x00082000`. No fake `HWTRANSFORMANDLIGHT`, no fake SM3.
  `CheckDeviceFormat`/`CheckDepthStencilMatch` must answer truthfully.
- Measurement-only probes are env/flag gated, log `MEASUREMENT ONLY ... not
  shippable`, and never become defaults. Never fabricate pixels/widths/cubes.
- No game EXE/DLL/assets in git; generated dirs are ignored.
- Fix the first divergent layer; add a minimal regression that fails before it.
- Run targeted tests, then `tools\run_host_tests.ps1`; report separately what ran
  on Azahar. Never claim a frame/pixel result without it.
- `docs/PORT_LOG.md` is append-only, numbered rows. Add one row per landed layer.

## Commands (Windows)

```powershell
# host suite (use E: because C: has hit "no space on device")
$env:HOST_CLANG_JOBS='8'
powershell -ExecutionPolicy Bypass -File tools\run_host_tests.ps1 `
  -TesvIrc F:\Skyrim\ir\tesv.irc `
  -TesvSliceGen E:\Skyrim_N3DS_build\live_arm_check2\gen `
  -TesvExe F:\Skyrim\TESV.exe -AllowDiagnosticFault `
  -OutDir E:\host_full -TestTimeoutSec 300

# targeted
... -Only com,render_texture,cube_rt -OutDir E:\host_t -TestTimeoutSec 300

# ARM build (TESV) / com build: -NoClean for incremental, -Jobs for parallel make
powershell -ExecutionPolicy Bypass -File tools\build.ps1 -Mode tesv -NoClean -Jobs 8 `
  -TesvGen E:\Skyrim_N3DS_build\live_arm_check2\gen -TesvArmSteps 2000000000 `
  -ForceMemProbe -Isolated d3dxNN
powershell -ExecutionPolicy Bypass -File tools\build.ps1 -Mode com -Isolated name

# CIA from an ELF
powershell -ExecutionPolicy Bypass -File tools\build_cia.ps1 `
  -Elf dist\Skyrim_N3DS_tesv_d3dxNN\...elf -Out build_cia\....cia
```

### Fast iteration (measured 2026-11-26)

`run_host_tests.ps1` keeps a **shared clang object cache** (default
`E:\host_objcache`, override `HOST_OBJ_CACHE`). Each `(relative source,
content, flags, clang build)` compiles once; every test, worktree and agent
links from it.

- Full suite (145 tests + Python): **145 s** warm, previously ~25 min.
- Targeted 3 tests: **19 s** warm / 27 s cold; add `-SkipPython` for an 8 s
  loop (most of the rest is the one-time vcvars import).
- Do not run the full suite per iteration. Use `-Only a,b,c` (optionally
  `-SkipPython`); run the full suite once before the final commit of a layer.
- **Parallel suite (measured 2026-11-27 on main `12b2b9e`; 130 `Add-Test`
  registrations -> 133 C targets because the menu_closure/ir_equiv/pilot
  fixtures are absent here, plus 10 Python tests; Python venv passed
  explicitly):**
  `tools\run_host_tests_parallel.ps1 -Jobs 4` runs the fixed-path serial shard
  first, then shards the remaining C targets and runs the Python block once
  alongside them. `tesv_slice`/`tesv_slice_cube_probe` stay serial (fixed
  `E:\skyr\TESV.exe` and `%APPDATA%` INI seeds); the serial phase does not
  overlap anything.
  - Sequential `run_host_tests.ps1` (Python after C): 142 passed, 1 diagnostic,
    0 failed; wall **97.3 s**.
  - `-Jobs 1`: 142 passed, 1 diagnostic, 0 failed; one C shard **85.0 s**,
    Python 24.7 s overlapped; wall **89.2 s**.
  - `-Jobs 4`: same totals; serial 4.7 s, shards 36.9-39.3 s, Python 37.7 s
    overlapped, total **44.3 s**; wall **48.0 s**.
  - C-only **85.0 s -> 44.0 s** (~1.9x); end-to-end ~1.9-2.0x. On a quieter
    machine the same tip pair was **72.0 s -> 34.6 s** (2.1x): other worktree
    builds change the wall time, the pass/diagnostic counts never do. After the
    final rebase onto `dddd3f7`, `-Jobs 4` was **37.5 s** (41.4 s wall), same
    142+1/0.
  - `run_host_tests.ps1 -ListTests` prints `TEST <name>` lines without building;
    the parallel script also caches per-test seconds in
    `E:\host_objcache\host_test_times.json` for the next balance.
  - `-SkipPython` still wins for a single layer; it now also drops the
    conditional `ir_container_growth_test.py` (that test previously ran even
    with the switch and wrote the fixed `build_ir_container`).
  - Child logs are read with `FileShare.ReadWrite` plus a retry: `Start-Process
    -RedirectStandardOutput` keeps its handle open a moment after `HasExited`,
    and reading too early aborted a 4-shard run with "file in use". Children
    also receive `-AllowDiagnosticFault`, so the accepted `tesv_slice`
    diagnostic no longer makes each shard print "Failing because..." / exit 2.
- **Landing an agent branch:** `tools\land_agent.ps1 -Branch <b> -Worktree <wt>`
  cherry-picks commits in order. A conflict confined to `docs/PORT_LOG.md` is
  auto-resolved by `tools/resolve_port_log.py` (agent rows appended after the
  last numbered row, renumbered, all existing lines/EOL kept; it prints
  `kept N existing lines, appended M row(s) as K`); any other conflicted file
  aborts the pick, prints the paths and restores main. It pushes only with
  `-Push` (`-NoPush` forces it off). Add `-Tests a,b` or `-Full` to gate the
  landing on the host suite. Verified in a throwaway clone: an agent row 242
  landed as 243 beside main's concurrent 242, targeted `host` PASSed, the rerun
  skipped on the `cherry picked from` trailer, a `README.md` conflict aborted
  with main untouched, and `-DryRun` picked nothing. The resolver needs a
  native Windows Python; the script now skips the devkitPro/MSYS2 `python` on
  PATH (it cannot open `E:\` paths) and uses `py -3` or `-Python`.
- ARM: `-NoClean -Jobs 8` is safe (shader/bin2s dependencies are explicit in
  the Makefile). Measured full `-Mode com -Jobs 8` build: **12 s** (was ~2 min).
  Full clean only when flags or generated inputs change.
- The cache is content-addressed and safe to share between worktrees. Delete
  `E:\host_objcache` to force a clean rebuild.
- A fresh worktree does not get the gitignored `staged/` headers; copy them
  from the main tree or every lift/COM target fails on `rt_table.h`. If the
  worktree has no `.venv`, pass `-Python <main-tree>\.venv\Scripts\python.exe`
  to the parallel/landing scripts.
- Triage a census log with **`python tools/census_report.py <log>`** instead of
  grepping megabytes of trace: it prints the first fault with context, per-method
  call/result counts, common diagnostics, depth binds, the last trace lines and
  the unresolved-import count (~40 lines).
- Timebox each layer to ~20–25 minutes. If it is not solved, commit the honest
  partial state plus the exact blocker and return it; do not spend an hour
  before the first commit. A clean partial commit is cheap to continue from.

Azahar install/run (SD card is `%APPDATA%\Azahar\sdmc`):
- `"C:\Program Files\Azahar\azahar.exe" -i <cia>` installs;
- for emulator debugging, drag the `.3dsx` into Azahar; automation of its GUI is
  unreliable, ask the user to double-click the title.
- Device logs: `sdmc:/Skyrim_N3DS_tesv.log` (rc/exit), and
  `sdmc:/Skyrim_N3DS_stderr.log` (mirrored stderr).

## Current state (2026-11-26, current `main`)

- Latest ARM: `d3dx42`, `.3dsx` 2,349,980 B SHA256
  `804e704741bc9d31ef27cb329a0a45b89ed11f54da08694aab93d743caa20054`.
- Host suite: **149 passed, 1 diagnostic, 0 failed** in ~150-200 s warm.
  The diagnostic is `tesv_slice` (reporting a documented guest fault, not a
  render result).
- No Azahar frame or pixel proof exists. The device boots far enough to load
  BSAs and initialise the renderer, then stops on honest gates.

### TESV route (the hard blocker)

Measurement-only `TESV_D3D9_DEPTH_PAIR_PROBE=1` (SD flag
`sdmc:/Skyrim/tesv_depth_pair_probe.flag`) creates a retained 512x1024 back
buffer and Present scales it to 400x240. With it, the host census now:

- binds the engine's 512x1024 depth to the implicit 512x1024 target
  (`Depth=0x50002060 512x1024 RenderTarget=0x50002030 512x1024 Implicit=1`),
  `SetDepthStencilSurface -> S_OK`;
- runs four `BeginScene`/`EndScene`/`Present` cycles with `S_OK`, 64
  `SetTexture`, 1756 `CreateVertexShader`, 744 `CreateVertexDeclaration`;
- reaches **no Draw call yet** and then faults at
  `Guest fault at 00f520e0: unknown function/import` (after a 29 ms Sleep).
- `SetSamplerState(stage=0,type=8,value=0)` returns `INVALIDCALL`; a separate
  track owns that audit.
- The depth pair is fixed only under the measurement probe; the shipping path
  still refuses the 400x240-vs-512x1024 pair honestly. HW T&L and SM3 remain
  measurement-only flips.

### Device (Azahar) state

- `GUEST_MAX_SLABS=32` fixed a 9th-slab `VirtualAlloc commit failed: 4104 KiB`.
- heap (`__ctru_heap_size`) is 96 MiB, guest budget 92 MiB.
- Path mapper accepts `C:\Skyrim\...` and `sdmc:/Skyrim\...` (mixed separators,
  trailing `\`), stripping a duplicated `Skyrim` component.
- With `sdmc:/Skyrim/tesv_caps_probe.flag` present, the runner sets
  `TESV_D3D9_CAPS_PROBE`, `TESV_D3D9_SM3_GATE_PROBE`,
  `TESV_D3D9_SHADER_SKIP_PROBE`; `sdmc:/Skyrim/tesv_depth_pair_probe.flag`
  adds `TESV_D3D9_DEPTH_PAIR_PROBE` (all measurement-only). The last observed
  run passes T&L/SM3 and faults at
  `Guest fault at 00000030: unmapped guest memory` (NULL renderer pointer
  after shader creation) — see `docs/DEVICE_BRINGUP.md`.

### Menu SWF pipeline (works on host)

- Real `Update.bsa/StartMenu.swf`: 216 records, 71 sprites, 53 shape records.
- 57,480 tessellated vertices; fills produce 57,484 batch vertices /
  86,160 indices, submitted as **one 16-bit indexed `DrawPrimitiveUP`** on the
  COM demo; `expanded_vertices=0`, FVF `0x142`, A8 64x64 atlas.
- Layers done: SWF summary/display list, shape tessellation, glyph
  rasterisation (4x4), atlas packing, text layout, quad/index batch, solid
  fills + per-vertex gradients, clip-mask rectangles and culling, HTML style
  runs, AVM action inventory (53 `Stop`, no `Goto`).
- Text records reference imported fonts 34/41 (`$EverywhereFont`,
  `$EverywhereMediumFont`, URL `gfxfontlib.swf`); no exact-id match exists in
  `Interface/fonts_en.swf`, so real text glyphs are 0 and the pipeline reports
  named refusals. Face-to-font mapping is not implemented.
- `StartMenu` has zero bitmap tags and zero clip masks; bitmap tags are decoded
  but not sampled.

### Device/backend coverage (shippable where stated)

- D3D9 COM: state blocks, implicit swap chain, EVENT queries, private data,
  cursor/palette state, clip planes/status, texture update (UpdateTexture/
  UpdateSurface/ColorFill), RT readback (front buffer refused), Reset in place.
- Render targets: LDR downgrade for float RTs under
  `TESV_D3D9_HDR_LDR_FALLBACK` (measurement policy), bounded native storage,
  depth descriptors, cube RT faces (`C3D_RenderTargetCreateFromTex`), RT-cube
  sampling readiness, cube-face readback.
- Textures: A8 (`GPU_A8`), cube create/upload/delete on PICA, volume create/
  upload (PICA has no 3D texture mode -> named refusal), texcache eviction/
  rehydration, budget-pressure trim.
- PICA: cube sampling (`d9shader_cube.v.pica`), menu-text TEV plan, embedded
  depth; SM3/T&L remain refused.

## What to do next (priority)

1. **Depth/RT pair**: make the engine's 512x1024 colour target real (create a
   matching render target/group and bind it) or make the implicit back buffer
   match the engine's expectation with a scaled Present. Then stop the
   `BeginUsingRenderTargetGroup` recursion (return a hard failure or a valid
   group) and re-run the census until `SetTexture`/draw/`Present`.
2. **Device run**: use `E:\azahar_run\Skyrim_N3DS_tesv_lazy_depth.3dsx` with
   the `tesv_caps_probe.flag`. The `0x30` NULL is diagnosed in
   `docs/DEVICE_BRINGUP.md`: the second renderer-init group was NULL after a
   256x256 PICA render-target allocation failed, because every explicit target
   also paid for a full-size depth attachment. Explicit targets now get
   `DEPTH24_STENCIL8` lazily on `SetDepthStencilSurface`; the next log shows
   either the next layer or the free-VRAM numbers.
3. **Menu**: face-to-font mapping or the GDI/system-font provider, bitmap fill
   sampling, partial clip-mask tessellation; then a PICA path for the menu
   batch (TEV/vertex colour) and a real frame.
4. Keep the honest gates honest: solving (1) does not mean advertising SM3/T&L;
   measurement flags must stay out of shipping defaults.

## Gotchas

- `docs/PORT_LOG.md` has had mixed CRLF/LF churn. Edit it with a script that
  preserves the current EOL; keep one row per layer and renumber conflicts after
  merges (agent branches are often based on older mains).
- Prefer Python script files over PowerShell inline `-c` strings for edits with
  quotes/backticks; the shell mangles them.
- `source/tesv_slice_main.c` must include `<unistd.h>` only inside `#ifdef
  __3DS__` (Windows host clang has no such header).
- `tools/run_host_tests.ps1` gates `tesv_slice`/`tesv_slice_cube_probe` sources on
  the generated slice contents; do not unconditionally link the probe slices.
- GitHub SSH (`ssh.github.com:443`) intermittently times out; retry the push.
- Agents work in `C:\Users\vasya\Documents\Skyrim_N3DS_wt\<name>` worktrees;
  never edit the main tree while a full suite runs.
