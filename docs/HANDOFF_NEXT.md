# Next-session handoff вЂ” 2026-11-29

Read this first, then `docs/HANDOFF.md` (current-state section),
`docs/CIA_INSTALL.md`, `docs/AZAHAR_MENU.md` and `docs/VRAM_BUDGET.md`.

## Continuation 2026-12-04 (evening): load chain reached 00690f90 on device; load task never dispatches

Goal: cell != 0 + Present with draws in Azahar (device).  Present with draws is
long done (frame=6400 draws=12800, long runs 38k+ frames, zero faults).
Remaining: the cell load itself.

**Chain progress (FIRST time on device, run dec03t_aot877 = 877 AOT, untrimmed
ini):** `enter 0078a0a0` (t=3422) -> `006dc680` (3428.1) -> `00690f90`
(3428.2) - then the log stops: no `00a4b5c0` (load start), ldreq=5485fea0
pending, ldctx=0, cell=0, inload=1 forever, while Present continues
(frame=37200 draws=74400, run killed at TimeoutSec=7200).

**Host reference (cell_hybrid1.err.log 9541-9567):** `enter 00690f90
from=0069dcd5` (t=199.9) -> ~50ms of frames + one `[file] A ...pex` -> `enter
00a4b5c0 from=00691008` (t=250.2).  So the load start runs on a loader WORKER
via the task queue, ~50ms after 00690f90 on the host.

**Disassembly facts (TESV.exe, capstone):**
- `00690f90`: `ecx=[0x1b2e868]` (load ctx global); if 0 -> return true
  instantly; if `[ecx+0x2c]!=0` -> **spin `Sleep(0)` until cleared**
  (0x690fa0-0x690fb5); then `ctx->vt[0](1)`, `[0x1b2e868]=0`.
- `00691000`: thin thunk - `push esi; mov esi,ecx; call 0xa4b5c0` - 0xa4b5c0
  IS the load start (host `from=00691008` = return addr of that call).
- Task model: static descriptors (0x10cdd60, 0x10cdd6c) hold fn pointers;
  workers (body 0x00a4b4a0, threads 9-12 = h=607-60a, created by 0xa4b53b in
  0x00a4b500) dispatch via 0xa4bb00.  Only 4 code refs to 0x1b2e868:
  0x690f92/0x690fad/0x690fc2 (00690f90) and 0x6982a5 (the creator: ctx ctor
  0xa4b470, `[ctx]=0x10cdd60`, then post via 0xa4b500).  Task B (0x10cdd6c)
  posted at 0x69dd68; a DIRECT `call 0xa4b5c0` sits at 0x69dd80 (host second
  00a4b5c0, from=0069dd85, t=286).
- Device worker thread 9 picks task this=010cdd60 (disp=006965b0), creates
  h=507 (0xa5b26b), then logs NOTHING - never reaches the h=504 release
  (0xa59840; host thread 9 creates h=543 **initial=1** max=1 @0xaf90dd +
  h=545/547 events, then releases h=504 at 0xa59851 and wakes thread 8).

**Sync handshake divergence (device-only):** 2641 `[sync] release REFUSED
count=1 max=1` from threads 11/12 (caller 00a4e2ee = ReleaseSemaphore
([ecx+0x34],1,0)); host: 0 REFUSED, 21 ok releases, 2 sems created with
initial=1 (device: 0).  Tokens h=536/538 posted on device are never consumed
(nobody even waits on them).

**Sleep(0) logging trap:** `s_Sleep` (win32_shims.c ~947) logs `Sleep(0) from
...` ONLY when `N3DS_FRAME_TRACE` is set (not in the cfg allowlist yet), so the
00690f90 spin is INVISIBLE in device logs.  `[sync] Sleep 1 ms` lines are
capped at 400.  Do not conclude "no spin" from missing Sleep lines.

**ini trim REGRESSION (reverted):** trimming harness
`Documents/My Games/Skyrim/Skyrim.ini` [Archive] to
Shaders/Interface/Textures/Meshes caused a per-script probe storm: 1889+
individual `.pex` reads at ~0.63 reads/s (each ~1.6s through Azahar+shim) in
phase 0x644e50, vs 2 pex reads total with the full list.  Entry into 0x644e50
was ~1600s in BOTH - the trim saved nothing.  Full list restored verbatim from
`harness_skyrim/Skyrim.ini` (List: Update, Misc, Shaders, Interface, Textures,
Meshes, Animations; List2: Voices, VoicesExtra).  Loose DATA/SCRIPTS holds only
4 files; the pex reads come out of Interface.bsa.

**New probes (committed, in source/n3ds_lift_runtime.c):** 0x00691000 added to
the [menu] va[] table; 00690f90 entry now prints
`[menu] loadwait g=%08x flag2c=%02x vt0=%08x` (ctx global, its busy flag, the
dispatch target).  This is decisive on the spin-vs-task question.

**dec03u build (installed, content 0955e3b3):** sel_dec03i = 1505 AOT
(sel_dec03h 816 + 689), ARM built via build_dec03u.sh (MAKE_RC=0), CIA
installed+verified.  Hot owners measured in the device stall that are STILL
NOT in sel_dec03i (batch8 TODO): 0x402290 0x409080 0x454020 0x4e9940 0x642f30
0x646773 0x646c72 0x687e10 0x86a3a0 0x91d870 0x9241a0 0x9258a0 0x9278e0
0x93f050 0x9e24e0 0xa49c60 0xb083e0 0xba0cb0 0xbc3a20 0xbe5130 0xc3e3a0
(0x401710 = lift overhead, 0x690f90 = the spin itself - not useful to AOT).

**Last run:** dec03u_cell (dec03u + full ini) ended cleanly (rc=0, no fault)
at beat t=1511s - closed by hand during machine switch.  Needs a restart.

**Next steps:**
1. Restart the run (see PORT_LOG entry dec03v for the exact command):
   tools/run_azahar_engine.ps1 with App = content\0955e3b3.app, Name
   dec03u_cell, TimeoutSec 7200, cwd=SRN3DS.  Full ini must stay.  Chain
   expected ~t=3400; watch for `[menu] loadwait` and `enter 00691000`:
   - `flag2c=1` -> the main thread IS spinning in 00690f90; then xref who
     clears `[ctx+0x2c]` (load-engine region 0x42xxxx/0x435xxx; ctx created in
     0x698280's caller) or repair the flag.
   - `enter 00691000` fires but no `00a4b5c0` -> impossible by construction
     (thunk) - recheck the probe order.
   - neither -> add probes at 0x006965b0 (first task disp) and 0x69dd68
     (task B post) and rerun.
2. Consider `N3DS_FRAME_TRACE` in the cfg allowlist (n3ds_env_cfg.c) to make
   Sleep(0) spins visible.
3. batch8 (the 21 owners above) via tools/ir_make_hybrid.py with
   --functions C:/SkyrimN3DS_build/analysis/tesv/functions.json + sel_dec03i ->
   gen_dec03j -> ARM build -> CIA -> install.
4. On cell != 0: confirm Present with draws>0 on the cell, then close the goal.

## Continuation 2026-12-03 (evening): the host debug loop is fast again

The 2026-12-03 morning inventory listed the C: artifacts but the local gen was
still the Nov-28 one (`live_arm_check2\gen`, one AOT entry), so every host
slice run died early:

* `Guest fault at 009a4af0: unknown function/import` (~28 s in), then, after
  that address was lifted, `Guest fault at 00a7dce0: unknown function/import`
  after ~1 s -- the documented tail-call-entry class.  Root cause on this
  machine: **the host slice build never bound `g_fns`**.  `n3ds_ir_bind()`
  only runs when the gen defines the strong `g_ir_table` symbol; a plain
  `lift.py` gen does not, so `n3ds_ir_end()` was 0 for every non-AOT address,
  the slice IR tier and the `N3DS_IR_GAP_MAX` tail-call fallback were inert,
  and only the IRC + the compiled AOT bodies were reachable.

The fix is the same table the hybrid flow already emits:

```
python tools/emit_slice_ir_table.py     C:/SkyrimN3DS_build/analysis/slice_dec03/slice_functions.json     C:/SkyrimN3DS_build/analysis/slice_dec03/gen
HOST_CLANG_JOBS=4 powershell -File tools/run_host_tests.ps1 -Only tesv_slice     -SkipPython -BuildOnly -TesvSliceGen C:\SkyrimN3DS_buildnalysis\slice_dec03\gen     -TesvIrc C:\SkyrimN3DS_build\ir_container	esv.irc -OutDir C:\SkyrimN3DS_build\speed_dec03
```

`tools/emit_slice_ir_table.py` (new) writes `gen/tesv_ir_table.c` (27 180
IrFnEntry rows, extent = max block end, sorted-unique checked) from
`slice_functions.json`; it matches the `tesv_*.c` glob so `run_host_tests`
links it without script changes, and the strong symbol overrides the weak
extern in `n3ds_lift_runtime.c`.

Measured on this laptop (i5-10300H, 4C/8T, `HOST_CLANG_JOBS=4`):

* slice regen: `slice_pe --root entry --max-functions 30000 --max-insns
  4000000 --extra-root 0x9a4af0 --extra-root 0xa90d10 --extra-root 0xcd7120
  --extra-root 0xce45d0` -> 2m39s; `staged/lift.py` 4m06s (27 179 lifted,
  1 rejected `junk int1`); cold rebuild of the 247 MB gen ~9 min; warm
  rebuild after the ir-table edit 23 s; a table-only rebuild 2 s.
* run (devlike probe set, guest+D3D9 512 MiB, 3e9 steps): startup completes
  with **no guest fault in ~6 s** and reaches the engine's own
  "Failed to initialize renderer." branch when the caps/SM3 probes are off;
  with the full devlike set it runs to `Present: frame=3900 draws=7832
  refused=0` in 182 s and `frame=4200 draws=12305` in 194 s, then faults at
  `000000a0` unmapped (the known stream/accessor wall, not a harness issue).
* Dropping `TESV_MENU_TRACE`/`TESV_INI_TRACE`/`N3DS_PC_RING`/`N3DS_PC_HIST`
  changed the time-to-wall by <10 % (182 s -> 194 s, different frame count);
  the interpretation itself, not the tracing, dominates here.  The caps and
  SM3-gate probes are **required** for device creation (without them the
  engine cleanly exits with "Failed to initialize renderer." after 5 s).
* `tools/run_cell_probe_budget.ps1` now falls back to the C: irc path when
  `E:` is absent and has a `-Fast` switch (keeps fault regs + memprobe, drops
  the per-call tracing); its marker polling scans only new log bytes instead
  of a full `Select-String` every 400 ms.

One-command loop verified: `tools/fast_slice.ps1 -OutDir
C:\SkyrimN3DS_build\slice_fast_dec03 -Gen
C:\SkyrimN3DS_buildnalysis\slice_dec03\gen -Irc
C:\SkyrimN3DS_build\ir_container	esv.irc` -> build 2 s, then a 280 s run
with zero guest faults (its default budget is 160 MiB + shader-skip probe, so
draws are refused by design there; use `run_cell_probe_budget.ps1 -D3d9BudgetMB 512`
for the budget-isolated configuration above).

`tools/grow_tesv_slice.ps1` was started and then stopped during this work
(it duplicates the manual ir-table fix; iteration 1 of
`C:\SkyrimN3DS_buildnalysis\growth_dec03` lifted 27 179 / rejected 1
before the stop).  Its per-iteration cost here is slice ~2.6 min + lift
~4 min + compile ~9 min; the `emit_slice_ir_table.py` route needs none of
that unless a *new* root must be lifted.

## Continuation 2026-12-03: host is the 4-core laptop again

Measured 2026-12-03 via `Win32_ComputerSystem`/`Win32_Processor`/
`Win32_VideoController`/`Win32_LogicalDisk`: **Lenovo 81Y4 (IdeaPad Gaming 3
15IMH05), Intel Core i5-10300H 4 C / 8 T @ 2.5 GHz, 15.9 GiB DDR4-2933
(2x8 GB), GeForce GTX 1650 Ti 4 GB + Intel UHD, Windows 11 build 26300.9974**.
Only `C:` exists (446 GB total, 165 GB free). Present locally:
`C:\SkyrimN3DS_build\harness_skyrim` (with the retail BSAs and ESMs),
`C:\SkyrimN3DS_build\live_arm_check2\gen`, `C:\SkyrimN3DS_build\ir_container\
tesv.irc` (62.7 MB), `C:\skyr\TESV.exe`, and Azahar's virtual SD at
`%APPDATA%\Azahar\sdmc` (`Skyrim` -> `C:\SkyrimN3DS_build\harness_skyrim`).
Toolchains present: `C:\msys64\opt\devkitpro` (devkitARM 16.1.0, libctru,
tex3ds), `C:\llvm-mingw` (clang 23.1.6), `C:\OpenDSP`, repo `.venv` (Python
3.14.2). Azahar is **2126.1.2** in `C:\Program Files\Azahar`. No physical New
3DS run is claimed; the 3DS evidence in this file remains Azahar-only.

Use `HOST_CLANG_JOBS=4` (8 logical CPUs; `8` only for a pure compile). Do not
run a host cell replay and an Azahar boot concurrently on 4 cores. The
2026-11-30 Ryzen 7 7700 / 31.1 GiB / RX 7900 XTX numbers and the `D:`/`E:`
paths in older entries were measured on a different machine and keep that
attribution. `AGENTS.md`, `docs/DEBUGGING.md`, `docs/HANDOFF.md` and
`docs/DEVICE_TEST_CHECKLIST.md` now carry this host.

## Continuation 2026-12-02: wide TEXCOORD1 FLOAT1 is valid D3D9 input

The remaining device refusal class is:

```text
[d3d9] DrawIndexedPrimitive: PICA VS wide fetch:
       TEXCOORD1 declaration type 0 requires FLOAT2
```

Exact guard: `decode_wide_texcoords()` in `source/d3d9_core.c` rejected every
wide TEXCOORD element whose declaration type was not `D9_DECL_FLOAT2`.  Type 0
is `D3DDECLTYPE_FLOAT1` (`source/d3d9_vertex.h`).  `d9_pica_vs_declare()` and
`d9_pica_vs_unsourced()` enforced the same FLOAT2-only rule earlier, but the
device reaches the fetch guard because the declaration can change after the
shader gate; the cached loader no longer matches the active declaration.

A FLOAT1 vertex element feeding a two-component shader input is legal D3D9:
the missing second component is the D3D default 0.  `d9_decl_decode()` already
sets `out[1]=0` for FLOAT1.  The fix keeps the loader's declared type FLOAT1,
packs two components, and fills the missing y with 0.  FLOAT3/FLOAT4/integer
wide sources remain named refusals because their truncation/normalisation is
not part of this measured contract.

Measured before: the 512 MiB D3D / 512 MiB guest, 3e9-step cell replay reached
frame 4700 and `004352d0` with `draws=10121 refused=79`; the wide-FLOAT1 class
was the visible refusal (5 lines plus the quiet-cap line).  After the fix the
host menu replay reaches frame 900 with `draws=3864 refused=0`; the cell replay
with the new binary was not run concurrently with the active Azahar boot (see
the disk-contention caveat below).  The host unit test
`pica_vs_flat_draw` (123 checks) draws the real `lit.vs.bfb524a4` wide program
with TEXCOORD1 FLOAT1 and asserts `u1=x`, `v1=0`, and a two-component loader.

## Continuation 2026-12-02: fast host cell harness - D3D9 budget isolation

### Measured: the host `0xceb2c0` null is the D3D9 resource budget

The host null dereference at `0xceb2c0` (device tree, guest 512 MiB) is caused
by the null-backend D3D9 resource budget, not the engine's guest heap.

* `TESV_D3D9_BUDGET_MB=32`: reaches the budget wall, a vertex/index buffer
  creation returns `-2`, and the engine dereferences the null descriptor.
* `TESV_D3D9_BUDGET_MB=128`: still faults at `0xceb2c0`.  The last wall is
  `used=134,217,228 / 134,217,728`; 154 `budget trim` calls, 177
  `tex_trims`, 87 `tex_trim_evictions`, 348 `CreateTexture` log lines.  The
  sampled `used` is monotonic from 128,862,940 to 134,217,676 with **zero**
  decreases; the trim candidate set is empty, so eviction cannot recover it.
* `TESV_D3D9_BUDGET_MB=512` + guest 512 MiB: **no fault** at 3e9 steps.
  211.6 s wall, frame 4700, `004352d0` fired at virtual t=202.833 ms.
  D3D9 budget peak was only **45,477,764 / 536,870,912** bytes, with **0**
  budget trims and **0** `[buf]` overruns.  The 50 traced samples rise from
  37,452,756 to 45,477,764 and never decrease.  Guest used was ~96.9 MB at
  frame 4500; newlib fields are host-zero.  This is evidence that the
  `0xceb2c0` fault was a host-only D3D budget artifact.  The device-site
  `0x00ce0110` fault is not proven to have the same cause.

The device has the same one-line knob: `sdmc:/Skyrim/tesv_d3d9_budget.txt`
currently contains `32` and is read at startup into `TESV_D3D9_BUDGET_MB`.
Changing it to `128`/`512` is a device experiment, not a host claim.

### Disk-contention caveat

Do **not** run a host cell replay and an Azahar device boot at the same time on
this host.  Both read the same multi-GB BSAs on `E:`, and the concurrent host
scan made the device boot pathologically slow (no Present for ~10 min).  Run
them sequentially, or accept that the device timing is invalid.

### Fast device-tree replay command

The reusable runner is `tools/run_cell_probe_budget.ps1`.  It keeps the
devlike probe set, exposes the guest budget and D3D9 budget, and can print
`d3d9_memory_used` at each Present with `TESV_D3D9_BUDGET_TRACE=1`:

```powershell
tools\run_cell_probe_budget.ps1 `
  -RunDir E:\Skyrim_N3DS_build\host_budget_trace2\run_tesv_slice_18400 `
  -TesvExe E:\azahar_sd\Skyrim_riverwood\TESV.exe `
  -TesvRoot E:\azahar_sd\Skyrim_riverwood `
  -Budget 536870912 -Steps 3000000000 `
  -D3d9BudgetMB 512 `
  -IrcPath E:\azahar_sd\Skyrim_riverwood\ir\tesv.irc `
  -MaxSec 1800 -SetEnv TESV_D3D9_BUDGET_TRACE=1 `
  -Log C:\path\to\cell_run
```

The `tesv_slice.exe` argv guest budget is now capped at 1 GiB for host
experiments (previously 256 MiB); the device path still uses the measured
profile budget.  The 3e9-step run reaches the cell gate
(`RiverwoodSleepingGiantIn`), fires `004352d0`, and presents 4,700 frames in
~212 s with no fault.  The later long run was stopped at 70.9 s / frame 1000
when the device budget run started; that stop is not a host result.
## Continuation 2026-12-02 17:40: budget-128 cell hits newlib again; pool-backed swap pages

With the D3D9 budget at 128, the cell gets past the old D3D null but faults at
frame 99177 on host backing, then on `addr=4` at `eip=00f537f0`:

```
newlib_used=98,512,952  newlib_free=2,019,272  arena=100,532,224
guest_used=58,322,027   guest_peak=58,350,699
irdec=4,980,736 (arena 4,194,304 + slots 786,432), retired=0, evac_events=61
swap_compressed=33,553,124  swap_blob_linear=8,388,527/8,388,608
swap_tab=524,288  swap_tab_linear=0
tex_guest=16,144,696  tex_gpu=15,724,800
irc=1,711,992  bsa=1,769,236  d3d9_obj_table=1,802,240  d3d9_device=1,453,128
```

Exact guest split from the fault `[guest] map` dump:
`58,322,027 = backed 48,394,240 + slab meta 4,807,787 + regions 5,120,000`.

Exact newlib items that can be attributed from the tag:

| item | bytes |
|---|---:|
| swap blobs in newlib (`33,553,124 - 8,388,527`) | 25,164,597 |
| swap table (`tab_linear=0`) | 524,288 |
| IR decode arena + slots | 4,980,736 |
| IRC container (index + cache) | 1,711,992 |
| BSA resident (index + page cache) | 1,769,236 |
| texture guest store | 16,144,696 |
| D3D9 object table | 1,802,240 |
| D3D9 device | 1,453,128 |
| guest slab metadata | 4,807,787 |
| guest regions (thread stacks/TEB/TLS) | 5,120,000 |
| **sum** | **63,478,700** |

`98,512,952 - 63,478,700 = 35,034,252` remains for guest slab pages still
backed by newlib, host thread stacks (256 KiB each), allocator overhead and
unlisted allocations.  The tag does not print page-pool occupancy, so it
cannot split that residual exactly; with the 22 regions mostly thread stacks
and ~5 MiB of host stacks, roughly 30 MB is newlib guest pages and the 32 MiB
pool holds ~18 MB (about 13-14 MiB free).  That estimate is why the chosen
lever is the pool, not linear headroom.

Options considered:

| lever | expected newlib saving | risk |
|---|---:|---|
| swap blobs linear 8 -> 16/24 MiB (`N3DS_SWAP_LINEAR_MB`) | <= ~5.8 MiB: only ~7.9 MiB linear is free and blob placement keeps a 2 MiB reserve | uses the same linear headroom as texture upload staging; a large `linearAlloc` upload can fail |
| shrink guest pool 32 -> 24 MiB | ~0: frees 8 MiB linear for blobs but moves 8 MiB of guest pages back to newlib | strictly worse fragmentation; reject |
| TEX_GUEST 16 -> 12 MiB | ~4 MiB | already in the running device test; not duplicated |
| **route anonymous swap blocks through the already-reserved guest page pool** | **up to ~13 MiB at this point** (pool free bound; every new/restored page keeps 4 KiB out of newlib) | pool is shared with file pages/bridges, but evictable anon pages return to it; fallback is unchanged calloc |

Implemented: `guest_swap_block()` now calls `guest_page_block()`, which takes a
4 KiB block from the pool installed by `guest_set_page_pool()` and falls back
to `calloc`; `guest_swap_recycle`, `guest_swap_disable` and
`guest_slab_release` return such blocks through `guest_page_block_free` /
`page_block_free` instead of `free()`.  No cfg key changes; the 32 MiB pool is
already reserved, so this spends pool free pages rather than linear free bytes.

Host `guest_swap_smoke`: 2048/2048 anonymous pages come from the pool across an
evict/restore cycle, i.e. **8,388,608 B kept out of newlib**; byte-exact
restore, budget refusal and ASan all pass.

### dec02y: pool-backed swap pages (packaged, not installed)

`dec02y` is built from HEAD `00b9758`, which includes the visual agent's
`eefb93e` FLOAT1-wide-TEXCOORD fix and this lever, with the dec02x pipeline
(`live_arm_check2\gen`, 96x48, `TESV_ARM_STEPS=2000000000`):

* CIA `E:\cia_menu\Skyrim_N3DS_tesv_96x48_dec02y.cia`, 1,820,096 B,
  SHA-256 `538b8882aa4c1e6c283702e006a9874c98db2ff1d734e5d7fc2bc468ad8677f5`
* ELF `dist\Skyrim_N3DS_tesv_dec02y\Skyrim_N3DS_tesv_dec02y.elf`,
  14,835,948 B, SHA-256
  `d70b023d8bc257d3fd0d6fe265e0aa1c461c8699c4f5a896ba6955b7adf4040b`
* 3DSX 4,273,444 B, SHA-256
  `c74ed267075024af61a0ca0680380cb847058068849e71147be4373dba233a7b`;
  build source hash `cdac1c03cc49ef1c19db0c64a20ce638be006da620c964f3f37b7e6f7fbec038`.
* ELF contains `irdec_evac_events`, `swap_blob_linear_bytes` and
  `guest_page_block`.  No new cfg key: the lever uses the already-reserved
  pool.  Cfg unchanged from the running budget-128 cell test:

```
# sdmc:/Skyrim/tesv_d3d9_budget.txt: 128
N3DS_SWAP=1
N3DS_SWAP_BUDGET_MB=32
N3DS_GUEST_TARGET_MB=12
N3DS_SWAP_LINEAR_MB=8
N3DS_TEX_GUEST_LIMIT=16M   # keep 12M while the TEX12M run is the active test
N3DS_TEX_GPU_LIMIT=16M
N3DS_TEX_RELEASE_MANAGED_STORE=1
N3DS_IR_CACHE_MB=4
N3DS_MEM_EVERY=2000
```

Not installed and not run.  No cell or memory claim.

## Continuation 2026-12-02 19:05: garbage VB vtable at 0xceb2c0 - lock window over the heap

The TEX_GUEST=12M/budget-128 run passed the backing OOM (newlib free 9.17 MB)
and faulted locking a vertex buffer:

```
regs eax=00000000 ... ecx=ab68e20b ... eip=00ceb2c0
unmapped addr=ab68e237  (ecx+0x2c)
caller: 0xce46f8..0xce470b, return 0xce4710
```

Static trace: `0xce46f8` loads `arg1 = [descriptor+8]`, then calls the
`0xceb2c0` bridge, which does `eax=[esp+8]`, `ecx=[eax]` (vtable),
`eax=[ecx+0x2c]` (Lock).  `create_vb` writes `*out=0` before every failure and
returns `out = 0x50002000 + index*16`, whose first word is
`0x50000000 + kind*0x200`.  A failed create therefore produces a null lock
(the host 32/128 behaviour: `*out=0`, rc=-2), not a garbage vtable.  A garbage
vtable means the descriptor or the COM stub was overwritten, not that
`CreateVertexBuffer` left `*out` uninitialized.

Found in the shim: `lock_addr(o) = 0x31000000 + object_index * 4 MiB`.
Object indices 60..123 therefore map their guest lock window inside the
`0x40000000` heap slab; index 76 is `0x44000000-0x443fffff`, and the fault
run's first backing-OOM page was `0x4438d780` inside exactly that window.
`guest_map()` checks regions but not slabs, so a large texture lock there
replaced live heap pages for the duration of the lock; descriptor writes were
then lost or read back as texture/vertex bytes.  With 1609 live objects and
the budget-128/TEX12 run, those window indices are reachable.  This is more
consistent with the garbage vtable than swap corruption: the COM object table
(`0x50000000`) and lock windows are `guest_map` regions, not swapped slabs,
and the pool lever has no path that frees or aliases region memory.

Fix: 60 lock slots below the heap (`0x31000000..0x3EFFFFFF`), allocated from a
free list.  `lock_buffer`, `lock_texture`, cube/volume/surface locks and
`unlock` all use `lock_map`/`lock_unmap`; `destroy_obj` releases a leaked
window; exhaustion returns `D3DERR_OUTOFMEMORY` instead of corrupting memory.

Host evidence: `gfxmesh_com` creates 80 VBs and locks each; every returned
address is below `0x40000000` and is readable/writable.  Under the old
formula object 76 would return `0x44000000` and fail the test.  `color_com`
and `d3d9_scene_release` pass; `device_reset` fails at line 257 on this HEAD
with or without the change (pre-existing refcount failure, stashed A/B).

### dec02z: free-list lock windows (packaged, not installed)

`dec02z` is built from HEAD `aa4b093` (includes `eefb93e`, the pool-backed swap
lever and this lock fix) with the dec02x pipeline (`live_arm_check2\gen`,
96x48, `TESV_ARM_STEPS=2000000000`):

* CIA `E:\cia_menu\Skyrim_N3DS_tesv_96x48_dec02z.cia`, 1,820,608 B,
  SHA-256 `38908a08949dead79731c8387cdf38344beaabd4e5b8d55746b65a3c169f163d`
* ELF `dist\Skyrim_N3DS_tesv_dec02z\Skyrim_N3DS_tesv_dec02z.elf`,
  14,837,680 B, SHA-256
  `6dd589c99e09fe98afd66e01498513bb35cfb182a886bb13c58c6b43aa0f70d9`
* 3DSX 4,273,764 B, SHA-256
  `ac236702dd189b678f029822c0a02ac16e9a762760b5633df4e37a85f8c8726e`;
  build source hash `6ad4155846e7e407b85f6c51a1b0ad5cd8d50a51af6bc31dbe1cc21e424ac4ac`.
* ELF contains `irdec_evac_events`, `swap_blob_linear_bytes`,
  `guest_page_block`.  No new cfg key.

Cfg for the next cell run (budget file stays 128; keep the TEX setting of the
run being continued):

```
# sdmc:/Skyrim/tesv_d3d9_budget.txt: 128
N3DS_SWAP=1
N3DS_SWAP_BUDGET_MB=32
N3DS_GUEST_TARGET_MB=12
N3DS_SWAP_LINEAR_MB=8
N3DS_TEX_GUEST_LIMIT=12M   # 16M if the TEX12M run is abandoned
N3DS_TEX_GPU_LIMIT=16M
N3DS_TEX_RELEASE_MANAGED_STORE=1
N3DS_IR_CACHE_MB=4
N3DS_MEM_EVERY=2000
```

If `0xceb2c0` persists on dec02z, keep `TESV_FAULT_REGS=1`, `N3DS_PC_RING=1`,
`N3DS_PC_HIST=1` and add one targeted diagnostic: on the first VB/IB lock,
print the COM guest address, its `[guest]` vtable word, the owning slab/region
and the lock window.  Do not change budget/TEX/swap in the same run.

## Continuation 2026-12-02 22:42: 8M lever failed; new wall is the IR container cache

`dec02z` + `TEX_GUEST=8M` (same build/cfg otherwise, budget 128) did **not**
gain newlib headroom; it traded 4 MB of guest store for GPU churn:

| frame | newlib used / free | tex_guest (peak) | evictions_gpu | swap_compressed | cell / ws / inload |
|---:|---|---:|---:|---:|---|
| 94,000 | 56,571,032 / 1,166,184 | 2,057,504 | 0 | 27,443,739 | 0 / 0 / 1 |
| 98,000 | 56,531,584 / 1,213,824 | 2,057,504 | 0 | 27,377,970 | 0 / 0 / 1 |
| 99,044 | — | — | — | — | `552078f0` / 0 / 1 |
| **99,761 fault** | **98,155,616 / 2,356,128** | 7,690,016 (8,384,352) | **317** | 33,554,051 | `552078f0` / 0 / 1 |

The cell load wave is unchanged: newlib rises 56.5 -> 98.2 MB between 98k and
the fault (~42 MB), so the texture budget is not the lever. 8M added 317 GPU
evictions, 91 managed-store reallocs (all nondiscard), 2,872
`rehydration requires a MANAGED CPU store` lines, and the COM table reached
`d3d9_obj_live=8192` (table exhausted).

First fault (emulator-side, no guest regs):

```
Guest fault at 00cdd3c0: IR container: cache error (sdmc:/Skyrim/ir/tesv.irc)
irc_records=255  (cache cap 256, 2 MiB)
```

So the next wall is the **IR container cache** (256 records / 2 MiB), not guest
RAM. Next one-variable experiments: raise `N3DS_IRC_CACHE_RECORDS` and/or
`N3DS_IRC_CACHE_BYTES` (currently 2 MiB/256), then the COM object table
(8192 x 220 B; exhausted at the fault). Cell pointer `552078f0` is measured,
but `ws=0` / `inload=1` throughout; nothing is claimed.

## Continuation 2026-12-02 15:20: cell fault is now a null deref, not memory

`dec02w` (pinned-block IR evacuation, HEAD `38201f0`) met every evac target and
moved the wall: `irdec_bytes=4,980,736`, `irdec_retired_bytes=0`,
`irdec_evac_events=59`, every `irdec_evac_skip_*` 0.  Newlib at the fault was
`73,263,200` used / `6,080,416` free (`dec02v`: 82.1 MB) — so the fault is
**not** host-heap exhaustion.  The cell pointer and load call still fire:

```
[cellprobe] frame=99104 holder=541d4ce0 cell=552078f0 ws=0 grid=551f4088 inload=1
[menu] enter 004352d0 from=0043a3b9 a0=1
[guest] unmapped addr=00000000 bytes=4 last_call=00ce0110 irc_fn=00ce0110
        irc_block=00ce027f ir_ip=00ce18af
[guest] esp=1d20fdd0 stack=00000003 00000000 00000010 0000000c 00000750 00000120
```

Static disassembly of `TESV.exe` (image base 0x400000, capstone):
`0xce0110` saves `edi=[esp+0x20]`, reads `[edi+8]`/`[edi+0xc]`/`[edi+0x14]`/
`[edi+0x2c]`, runs a float loop (fld/fmul/fadd) over a strided array and calls
`0xf52240`; later `0xce185f` does `mov ecx,[eax+8]; mov ecx,[ecx+edi*4]`,
`0xce1862 test ecx,ecx`, and the faulting block starts at `0xce18af`
(`lea edx,[esp+0x10]; push edx; call ecx` at `0xce18b4`).  A zero `ecx` (or a
zero table entry feeding it) gives a fetch/read at 0.

Host replay (`tesv_slice.exe`) reproduced the same class in **482.7 s** (8 min,
vs ~78 min on device) at a *different* site, and the register dump explains it:

```
eip=00ceb2c0 eax=0 ... ret[1d20fe48]=00ce4710
[buf] MEASUREMENT ONLY budget exceeded used=33554080 limit=33554432 bytes=2232
[cvb] MEASUREMENT ONLY len=2232 usage=8 fvf=00000000 pool=1 rc=-2
```

`0xceb2dd` is `mov ecx,[eax]` with `eax=0`; the caller `0xce46f8..0xce470b`
loads `eax=[ebp+0x10]`, `ebp=[ebp+8]`, then calls `0xceb2c0` (the
`IDirect3DVertexBuffer9::Lock` bridge).  So the host fault is a failed
`CreateVertexBuffer` under the 32 MiB D3D9 probe budget → null VB descriptor,
the same class already documented below (`MAX_BUFFERS` fix / budget).  The
device log has **no** `[buf]`/`rc=-2` lines, so the device null is not yet
proven to be that budget path; it may be a different null field.

Next measured step (host, ~8 min per run): replay on the device tree
(`E:\azahar_sd\Skyrim_riverwood`, same TESV.exe + nine full BSAs + INIs) with
`TESV_D3D9_BUDGET_MB=128` and a 512 MiB guest budget, `TESV_FAULT_REGS=1`,
`N3DS_PC_RING=1`, `N3DS_PC_HIST=1`; register dump + block ring will name the
null source.

### dec02x: device fault/PC diagnostics reachable from cfg (packaged, not installed)

The three keys were outside `source/n3ds_env_cfg.c`'s allowlist, so a CIA could
not turn them on.  The allowlist now includes `TESV_FAULT_REGS`,
`N3DS_PC_RING`, `N3DS_PC_HIST` and `N3DS_IP_WATCH`.  The code reads exactly
`N3DS_IP_WATCH`; there is no `TESV_IP_WATCH`.  All four are measurement-only and
change no capability; no D3D9 probe/capability key was added.

`device_cfg` now parses those lines from a cfg file, applies them, and still
rejects an unknown key.  `tesv_fault_regs` installs the same PC-note hook as
`win32_thread.c` and asserts the fault dump contains the `[guest] regs ...`
block, the process ring, the per-thread 96-entry ring and `[hist] fault`.

The register block and both rings already printed under `TESV_FAULT_REGS`.  The
histogram did not on device: its only dump call lived in the host-only `_WIN32`
watchdog.  The fault path now calls `guest_pc_hist_dump_and_reset(stderr,
"fault")`, a no-op unless `N3DS_PC_HIST` is set, so one run reports the hot
4 KiB buckets.

`dec02x` is built with the dec02w pipeline and generator
(`live_arm_check2\gen`), `-MemProfile 96x48`, `TESV_ARM_STEPS=2000000000`:

* CIA `E:\cia_menu\Skyrim_N3DS_tesv_96x48_dec02x.cia`, 1,819,072 B,
  SHA-256 `12c2515632cddd6ac3190ff5092e5db6865199e1e5b1fa302cd1f3b17fb3a528`
* ELF `dist\Skyrim_N3DS_tesv_dec02x\Skyrim_N3DS_tesv_dec02x.elf`,
  14,824,228 B, SHA-256
  `3eea0f7ccde07583aab3343681ecaa0afd092cb493c9aa2e482f52fbe16938f5`
* 3DSX 4,272,776 B, SHA-256
  `092178d7bfceea346ee230bff59af35b6caee91e0493b8d1f1ce3d684cf4fd82`;
  build source hash `8ab2fb44a58bd8ee0f8819ab812c948f9417ebd06667bd5ef3e16b37471260f1`.
* ELF contains `TESV_FAULT_REGS`, `N3DS_PC_RING`, `N3DS_PC_HIST`,
  `N3DS_IP_WATCH` and `irdec_evac_events`.

Cfg lines to add for the run (keep IR4/TEX/swap unchanged):

```
TESV_FAULT_REGS=1
N3DS_PC_RING=1
N3DS_PC_HIST=1
# optional, only when a specific block address is already suspected:
N3DS_IP_WATCH=0x00ce0110
```

Not installed and not run.  No cell or memory claim.

## Continuation 2026-12-02: menu refusal root causes (host measured)

Device baseline is the archived `dec02v` stderr (null-backend measurement run,
cell reached, `cell=552078f0`): 5,676 `texcoord1 is not an input`, 1,313
`menu indexed draw rejected by the backend`, 328 `requires per-vertex COLOR0`,
65 anisotropic sampler refusals (expected), and 652
`D3DXLoadSurfaceFromMemory` non-LDR-source lines.  Nothing below claims a
visible menu or the cell; those need real Azahar/citro lines.

### 1. `lit.vs.19a5aa4f`: TEXCOORD1 is genuinely unread

`source/shader_packs/lighting/plans.json` gives the plan's `inputs` as
position0 (v0), texcoord0 (v1), color0 (v2).  Its outputs map texcoord5 ->
texcoord1 and color1 -> texcoord2; the shader never declares or reads a
TEXCOORD1 input.  Therefore the measured declaration's `texcoord1` element is
extra, not a mis-mapped v1.  The strict final loop used to refuse it because
TEXCOORD is a usage the plan reads at index 0.

`d9_pica_vs_declare()` now keeps the exact (usage,index) matching and, for a
program that reads only semantic index 0, ignores extra unread declaration
elements (the standard shared-Scaleform declaration).  It still refuses by name
when the required index-0 slot is absent ("declaration has no texcoord0 element
(required as v...)"), and a program that reads any index > 0 keeps the strict
exact-set rule.  Test `pica_vs_texcoord_index` (57 checks) now pins the measured
device-style declaration position/normal/texcoord0/texcoord1/FLOAT4 color (plus
texcoord5) against the real `19a5aa4f` program and asserts TEXCOORD0, not
TEXCOORD1, feeds v1.

### 2. Indexed draws: `null_draw_menu_indexed` required tex0 unconditionally

Exact guard: `source/d3d9_null.c:null_draw_menu_indexed()` rejected every
`tex0 == NULL` draw unconditionally, while its non-indexed sibling already
required a texture only when the plan samples one.  Solid GFx shapes use a
fixed-function plan with `textures == 0`, so the compact indexed path passed
`NULL` and every such draw returned -1; `d3d9_core.c` then reported the generic
`menu indexed draw rejected by the backend`.  The guard now follows
`state->pixel_shader->textures` (0 passes NULL; unit 1/2 must be bound).

The supported path is now complete:
* compact 32-bit UP index lists are range-checked and converted to the same
  16-bit PICA list (PICA indexed 8/16-bit);
* a compact plan with `textures > 1` receives its ready unit-1 texture instead
  of the previous hard-coded `NULL`;
* a plan selected for the expanded path is assigned to `menu_use`, so a
  32-bit/oversized fallback no longer silently drops the menu TEV stage.

`menu_indexed_draw`, `menu_indexed_fvf` (now proves the untextured
`textures==0, tex0==NULL` draw is recorded) and the new
`menu_color_default` pass.

### 3. Missing COLOR0: D3D9 default white, not a different material

`fetch_raw()` already decodes an absent COLOR0 as rgba=(1,1,1,1), which is the
D3D9 default vertex colour.  The menu TEV plan's sources stay PRIMARY, so the
draw is the same material with white.  The old refusal was removed and replaced
by a bounded one-time diagnostic: `menu TEV plan reads COLOR0 but the
declaration has no color; using the D3D9 default white vertex colour (not a
refusal)`.  New `tests/menu_color_default_smoke.c` draws an A8 text plan with
position/texcoord only and asserts every submitted vertex is white.

### 4. D3DX non-LDR source: measured as 32-bit LDR, not HDR

The diagnostic now prints the numeric format and names common D3DFMTs.  Static
inspection of the two `TESV.exe` call sites (thunk `0x00fc2b52`) shows the
source format argument is `0x1C` (A8) or `0x20` (A8B8G8R8) with destination
A8R8G8B8.  The A8B8G8R8/X8B8G8R8 -> A8R8G8B8/X8R8G8B8 byte-reversed conversion
is exact (swap R/B) and is implemented; `d3dx_surface_shims` now covers it.
`0x1C`/A8 remains a named non-LDR refusal because the engine's intended RGB
expansion for alpha-only memory is not proven.  No DXT or
A16B16G16R16F source was observed at those call sites.

### 5. Host menu-tree before/after (null backend, no pixel claim)

Same `E:\harness_menu_trim` tree and devlike env; `member is not the fixed CPU
transform` is 0 lines in both.  At frame 900:

| run | draws | refused | tries |
|---|---:|---:|---:|
| before (HEAD 834291c binary) | 1,222 | 1,544 | 2,766 |
| after | 1,985 | **0** | 1,985 |

The visible before refusals were the capped `menu indexed draw rejected by the
backend` class; after that class is gone.  The host menu tree does not load the
cell, so the 5,676/328 classes are covered by the unit tests above rather than
by this tree.  A 240 s host cell replay with
`sStartingCell=RiverwoodSleepingGiantInn` reached `release h=504` and 6,500
Present frames but not `cell=`/`00876f60`; a longer run (482.7 s) then reached
the `006982c0` cell gate (`RiverwoodSleepingGiantIn`) and faulted at
`00000000: unmapped guest memory` before any cell/D3DX draw.  Neither is a cell
result.

### 6. Unchanged blocker

`rcp` (`shadersfx\lighting\059\p401.fxp`, 440 words, per-pixel reciprocal)
remains `reason=24` / `rcp-source-not-representable`: the sources are computed
temporaries and TEV has no per-pixel reciprocal, loop, pow or cmp.  No fake
fragment path was added.

## Continuation 2026-12-02 (latest): why dec02v did not evacuate - pool/untracked

Device dec02v (evacuation build), frame 22000:

```
irdec_bytes=9,175,040 = arena 4,194,304 + slot 786,432 + retired 4,194,304
irdec_evac_bytes=0 irdec_evac_total=0
```

Exactly one arena retired and no evacuation.  The ARM ELF rules out the
weak-fallback/inlining theory: `exec_block` calls the strong
`n3ds_ir_ctl_acquire/enter/leave`.  The remaining global guard is
`g_untracked`: a single execution whose `n3ds_ir_ctl_acquire()` returned NULL
(the fixed 64-entry pool was exhausted by blocked/nested frames or leaked by
threads killed before `exec_block` returned) makes `evacuate_current()` return
-1 for the whole run.

Fix in `ir_decode.c`:

* When the pool is empty, `n3ds_ir_ctl_acquire()` first **reclaims a stale
  control** (non-detached, arena pointer/gen matches neither the current nor a
  live retired arena: its thread is gone) and otherwise allocates a **dynamic
  control** from the same allocator as the evacuation copies (linear heap on
  device, malloc on host).  Only a real allocation failure now sets
  `g_untracked`, so evacuation depends on neither the 64-frame pool nor newlib.
* New cumulative counters, reported by the mem tag:
  `irdec_evac_skip_untracked`, `_pool`, `_cap`, `_malloc`, `_mismatch`, plus
  `irdec_evac_events` (controls detached, even when their remaining range is
  empty - a worker blocked in a host call is a zero-byte event).  The next
  device run names the exact guard if any remains and proves evac engaged even
  when `evac_total` is 0.
* Evacuation copies and dynamic controls are allocated from the **linear heap**
  on device (`linearAlloc`), not newlib, so a nearly full newlib cannot disable
  evac.
* Dynamic controls are `memset` before use, freed when stale and reclaimed,
  freed at leave, and freed by `ctl_reset`; stale static controls return to the
  fixed pool under the arena generation check.
* The flush decision is now made from the **active control list**, not the
  global `g_cur_pins` counter.  A control leaked by a killed thread could leave
  that counter permanently above the number of matching controls, so every
  flush saw a mismatch, retired the arena and never evacuated - the exact
  dec02v shape.  `evac_mismatch` now only means the active list changed between
  the planning and copy passes (the cooperative scheduler makes that
  impossible; it is a guard, not a normal path).  `evac == 0` alone means the
  arena can be reused.

Host reproduction, now through the **real** `exec_block` path rather than the
manual ctl API: a guest `rep movsb` block runs with the yield hook set to fill
the decode cache.  The hook flushes while the block is suspended in
`do_string`; the block's remaining word is evacuated, the string copy finishes
from the copied words, and no arena retires.  The fixed pool is deliberately
drained (64 controls entered) before the run:

```
ir cache flush exec_block: PASS (evac_total=100 events=1 retired=0, string copy complete)
ir cache flush smoke: PASS (2 flushes, ..., retired=0 evac=48/1048576)
```

The exec_block case also asserts all five skip counters are zero and
`evac_events>0`.

Expected on the next build: `irdec_evac_events>0`, `irdec_retired_bytes=0`,
`irdec_bytes` 4,980,736 at IR4 / 9,961,472 at IR8, and all
`irdec_evac_skip_*` zero.  `irdec_evac_total` may be 0 when every pinned block
is blocked in a host dispatch (its range is published empty); the event counter
is the engagement proof.  If a skip counter is nonzero, it names the remaining
guard.  Build `dist/Skyrim_N3DS_tesv_memevac7` contains this fix (cfg unchanged:
TEX 16M/16M, release, swap 32/12, IR4).

## Continuation 2026-12-02 (latest): pinned-block evacuation for the IR arena

### dec02u (IR4) measured: retirement, not the free, was the leak

```
frame=70000: irdec 13,369,344 = arena 4,194,304 + slot 786,432 + retired 8,388,608 (2)
frame=76000: irdec 17,563,648 = arena 4,194,304 + slot 786,432 + retired 12,582,912 (3)
```

The retired count grows one 4 MiB arena per flush cycle.  The per-arena
`retired_free_unpinned()` only frees when the suspended block **leaves**; the
cell-load worker sits blocked inside a decoded block (host semaphore / a long
`rep` yield) for minutes, so retirement remains the real behavior.  The
`irdec_slot_bytes=786432` matches the live 4 MiB arena exactly, confirming the
retired **slot** table freeing works; the arena is the cost.

### Evacuation design (`source/ir_exec.c`, `source/ir_core.{c,h}`, `ir_decode.c`)

Every `exec_block()` now acquires an `IrExecCtl` from a fixed 64-entry pool
(no allocation per block) and registers its remaining word range `[p,end)`:

* The interpreter only moves `p` forward.  Branch targets leave the block
  through `*nextp`/`dispatch`; no opcode reads words before `p`.  Therefore a
  flush may copy **only the remaining range from the current PC**, not the
  whole block.  `IR_OP_STRING` publishes `p/end` before `do_string()` (which
  can call `n3ds_ir_yield_poll()` and suspend the block) and reloads them after
  it returns, so a copy made while the thread is suspended is picked up.
* Before every `dispatch()` the block publishes an **empty** range
  (`IR_STREAM_DONE()`): a dispatch is the block's last action and it will not
  read the stream again, so a blocked host call costs zero evacuated bytes.
* `arena_flush()` calls `evacuate_current()`: for every control still pointing
  at `g_arena` it mallocs one buffer, copies `[p,end)`, repoints `ctl->p/end`
  at the copy, marks the control detached, and then reuses the arena in place
  (memset + slot clear).  No retired arena.
* The copy buffers come from the **linear heap** on the device (`linearAlloc`),
  not newlib, so evacuation still works when the cell has driven newlib to its
  wall; the host uses malloc.  A linear allocation failure falls back to
  retirement and is counted as `_malloc`.
* Bounds: total copy per flush is capped at **1 MiB** (`irdec_evac_cap`); if the
  cap is exceeded, an allocation fails, or a block has no control (pool
  exhausted / `g_untracked`), the old retire path is used.  Retired arenas are
  still freed per-arena as a safety net.
* Arena generations (`g_arena_gen`) prevent a leaked control from a killed
  thread from matching reused arena memory.  `n3ds_ir_ctl_leave()` frees the
  per-block buffer and adjusts `irdec_evac_bytes`.

New tag fields: `irdec_evac_bytes` (live copies), `irdec_evac_total`
(cumulative), `irdec_evac_cap`.

### Host measurement

`tests/ir_cache_flush_smoke.c` now pins a control across two flushes and reads
the words after the flush:

```
ir cache flush smoke: PASS (2 flushes, live block preserved,
  live=77824 arena=65536 slots=12288 retired=0 evac=48/1048576)
```

i.e. `retired=0` (no retired arena), 48 B evacuated (the 3 remaining words),
copied words byte-identical to the pre-flush snapshot, and `evac_bytes` back to
0 after the control leaves.  `guest_swap`, `mem_stats`, `device_stats`,
`device_cfg`, `texture_store_release` and the ARM tesv 96x48 build pass.

### Expected device result

At **IR4** (the in-progress dec02u cfg): `irdec_bytes` should be
`4,194,304 + 786,432 = 4,980,736` steady, `irdec_retired_bytes=0`,
`irdec_evac_bytes` a few hundred bytes at most.  At **IR8**: `9,961,472` and
retired 0.  This removes the 8-12 MB retired growth independently of how long a
worker stays blocked.  The cfg is unchanged; IR4 is now a pure win
(`4.98 MB` vs `9.96 MB`) if the cell run is otherwise healthy.

## Continuation 2026-12-02 (later, after dec02t): IR arena bound + swap table to linear

First periodic device tag (dec02t frame=70000, pre-cell, host-context SP fix working):

```
guest_used=38018155 guest_peak=39648363
newlib_used=79399280 newlib_free=3040912 newlib_arena=82440192
irc_bytes=1706888 irdec_bytes=19922944 irdec_blocks=89293
tex_guest=1576840 tex_gpu=7452928 tex_store_released=1485628
tex_store_reallocs=7 tex_store_realloc_nondiscard=7
tex_evictions_gpu=0 linear_fail_n=0
bsa_resident=1769236 bsa_index=1467448
swap_compressed=20017704 swap_ratio_pct=219
d3d9_obj_table=1802240 d3d9_device=1453128
```

This tag also validates the MANAGED-store release on device: `tex_guest` is
only 1,576,840 B (not the 16 MiB cap), `tex_store_released=1,485,628` with just
7 reallocations, `tex_gpu=7,452,928`, `tex_evictions_gpu=0` and
`linear_fail_n=0`.  The init `newlib_used=18,753,768` matches the COM-table
prediction (18,753,704 plus the 64 B of new Texture policy fields).

### IR cache: the budget is per arena, but a global-liveness flush kept two

`irdec_bytes=19,922,944` is exactly
`arena(8,388,608) + slots(1,572,864) + retired(9,961,472)`: one executing
arena plus one retired *arena + slot table*.  `arena_flush()` used
`n3ds_ir_blocks_live()==0` as its quiescence test.  That counter is global: one
guest thread suspended inside a block from an older arena made every later
flush retire the current arena too, and `retired_free_all()` could only run
when *all* guest threads were quiescent.  With a long-lived suspended block
there is effectively always one retired pair.

Fix in `source/ir_core.{c,h}` + `source/ir_decode.c`:

* `n3ds_ir_block_enter/leave(const void *stream)` now passes the decoded
  `IrExecBlock.stream`; `ir_decode.c` installs a pin hook that increments the
  owning arena's count (current or retired).  AOT/container streams outside
  every IR arena are ignored.
* `arena_flush()` reuses the current arena in place when `g_cur_pins==0`, even
  if other threads are live in a retired arena.  No allocation, no retirement.
* `retired_free_unpinned()` releases each retired arena as soon as its own last
  block leaves (called at flush and at every fetch), instead of waiting for
  global quiescence.
* The retired **slot table** is freed at retirement; a suspended block executes
  decoded words and never consults slots.  Retired cost is therefore the arena
  only (8 MiB, not 9.96 MiB).

Expected steady device value: `irdec_bytes ~= 9,961,472` (arena+slots) instead
of 19,922,944; worst case with a block suspended in the flushed arena is
18,350,080, and that extra arena is released when its block returns.  Expected
saving **~9.96 MiB**, and a flush no longer needs a transient second arena
under newlib pressure (the old `IR: block does not fit the decode cache`
failure mode at 4/8 MiB).

Host regression (`tests/ir_cache_flush_smoke.c`): with a block pinned in the
first arena, the second flush must reuse the current arena
(`retired_bytes == arena_bytes`, exactly one retired arena), the pinned words
are unchanged, and after the pin is released the retired arena is gone
(`retired_bytes == 0`).  PASS: `2 flushes, live block preserved,
live=77824 arena=65536 slots=12288 retired=0`.

### Swap table reclaimed and moved to linear; blobs capped at 8 MiB in linear

The compressed blobs were 20,017,704 B live, but the swap also holds a
`SwapEntry` table (16 B/entry).  The measured run made 156,001 swaps out and
145,305 in, so the table had grown on cumulative churn while only ~10k blobs
were live: cap 262,144 = **4,194,304 B** that `swap_compressed` does not report.
Two changes:

* `tab_insert` now reclaims tombstones: when dead slots dominate it rehashes at
  the smallest cap that holds the live set instead of doubling.  `swap_tab_bytes`
  in the next tag reports the actual size (expected ~0.26 MiB at 10k live).
* On the device the table is allocated with `linearAlloc` (memset, since linear
  is not zeroed), keeping **8 MiB of linear free** for textures/arenas; any
  failure or a smaller free margin falls back to `calloc`.  The table is freed
  with `linearFree` on grow/disable.  New opt-out `N3DS_SWAP_TABLE_LINEAR=0`
  (default on for the device) and new fields `swap_tab_bytes`,
  `swap_tab_linear`.

Expected saving: **up to ~4.19 MiB** of newlib at the old 262,144-entry table;
the tombstone reclaim should keep the table far smaller (the linear move then
also costs less linear).

### Blobs: capped linear placement plus the table move

The 28,759,756 B blob store at the dec02t cell fault is live compressed data
(222% ratio), not overhead, and it is the cheap store.  The measured live set
is `swap_out 351,573 - swap_in 336,173 = ~15,400 pages`, i.e. ~1.9 KB per live
blob, so most blobs are large enough to place individually:

* `guest_swap_store()` now allocates a blob of **>= 512 B** with `linearAlloc`
  when the moved bytes stay under `N3DS_SWAP_LINEAR_MB` (default **8 MiB**) and
  at least 2 MiB of linear remains; every other blob (and every failure) stays
  on `malloc`.  A `SwapEntry` state bit records the placement so
  fetch/discard/forget/disable release it with the matching allocator.  The
  move is therefore bounded and graceful: if the cap or reserve is reached the
  page still compresses into newlib.
* Expected newlib saving: **up to 8 MiB** of the 28.7 MB blob store; the
  remaining ~20 MB stays in newlib unless the cap is raised or the guest pool
  is reduced.  New fields `swap_blob_linear_bytes` / `swap_blob_linear_cap`
  report the actual move.
* Linear budget: 16 MiB free after the 32 MiB pool; 8 MiB cap + 2 MiB reserve
  + the (now small) table + textures.  If `linear_fail_n` rises, lower
  `N3DS_SWAP_LINEAR_MB` to 4 (or 0) as the first fallback; do not raise it
  before checking `swap_blob_linear_bytes`.

Do not lower `N3DS_SWAP_BUDGET_MB` as a "saving": the budget is not what is
resident, and pages refused by the budget stay resident at 4 KiB each instead
of ~1.9 KB compressed.

### Other items

`d3d9_device=1,453,128 B` (was 1,440,840; the Texture struct grew by the store
policy fields): candidate for lazy per-device suballocations, ~0.2-0.4 MiB.
`bsa_resident=1,769,236` (9 archives) is small; leave it.  `irc_bytes=1,706,888`
is the container index+cache; small.  `swap_target=3072` but
`swap_resident=4910` pages: the safe-point eviction only runs between blocks
and the target is 12 MiB; not a host-heap item by itself, but the resident
pages are guest memory.

Recommended cfg for the next run:

```cfg
N3DS_TEX_GPU_LIMIT=16M
N3DS_TEX_GUEST_LIMIT=16M
N3DS_TEX_RELEASE_MANAGED_STORE=1
N3DS_SWAP_TABLE_LINEAR=1
N3DS_SWAP_LINEAR_MB=8
N3DS_IR_CACHE_MB=8
N3DS_SWAP=1
N3DS_SWAP_BUDGET_MB=32
N3DS_GUEST_TARGET_MB=12
```

Watch `irdec_bytes` (expect ~9.96 MB, retired 0 or one arena),
`swap_tab_bytes`/`swap_tab_linear`, `swap_blob_linear_bytes`, `linear_fail_n`,
and `newlib_free` at the next pre-cell snapshot.  No device result is claimed
for the change yet.

Expected total on the next run (relative to the dec02t fault tag):
`irdec_bytes` 19,922,944 -> ~9,961,472 (up to 18.35 MB if a block stays
suspended in the flushed arena); swap table 4.19 MB -> ~0.26 MB (plus its
linear move); up to 8 MB of the 28.76 MB blob store -> linear.  So newlib
should recover roughly **18-22 MB** at the cell peak.  If the tag still shows
`irdec_retired_bytes>0` at a cell-fault snapshot, the guaranteed bound is
`N3DS_IR_CACHE_MB=4` (see the evacuation section at the top: IR4 is now a clean
4,980,736 B with retired 0, not the old 9.2 MB worst case).

## Continuation 2026-12-02 (later): host-context SP bug, and the MANAGED store release

### Root cause of the corrupt 64-bit aggregate fields: a 4-mod-8 host-context SP

The dec02s `[guest] map` and `mem tag=fault` numbers are **not** heap corruption.
The 32-bit fields are sane; every 64-bit field read the same or a shifted value.
The printed values are shifted 32-bit words:

```
newlib_used  385851375107101128 = 0x055ad1c8_055ad1c8  (real 89,838,024 twice)
tex_guest     18620126341506792 = 0x004226e8_004226e8  (real 4,335,336 twice)
irdec_arena   36028797018963968 = 0x00800000_00000000  (real 8,388,608 high)
d3d9_obj_table 7740561865559304 = 0x001b8000_005bcd08  (real 1,802,240 high)
slab_backed      17179869184    = 0x00000004_00000000
```

That is an AAPCS 64-bit vararg alignment failure, not stored data: newlib's
`va_arg` aligns the register-save area pointer to 8, and a **4-mod-8 incoming
SP** makes it read one word off.  The caller side is correct: the ARM ELF
passes the cast value with `ldrd r2,[...]` straight to `fprintf`, and
`guest_swap_stats` memcpy's a full 128 B `GuestSwapStats`.  No format/argument
type mismatch was found (every printed 64-bit field is cast to
`unsigned long long`); the 4-mod-8 SP is the trigger.  The trigger is in
`source/win32_hostctx.c` (ARM manual switch backend, the one the device uses):

* the switch restores `vpop {d8-d15}` (64 B) + `pop {r4-r11, pc}` (36 B) = **100 B**;
* the initial frame was `HCTX_ARM_FRAME = 104` and `sp = top - 104`;
* therefore a new guest host context began with `SP = top - 4`, i.e. 4-mod-8.

Every host C function reached from that guest thread (loader, streamer, the
faulting worker) then ran with a misaligned stack.  Main-thread snapshots (the
dec02q `mem tag=init`) were aligned and sane; late snapshots taken on a worker
were not.  This is the same failure the `[beat] sp8=` field was added for.

Fix (`source/win32_hostctx.c`): `HCTX_ARM_FRAME` is now 100, exactly the bytes
the switch restores, with `_Static_assert(HCTX_ARM_LR + 4 == HCTX_ARM_FRAME)`.
The resumed SP is `top` (8-byte aligned) again.  This is a host/ABI fix, not a
guest-memory fix: the next run's 64-bit fields are the first trustworthy
`tex_guest`/`swap_compressed`/`bsa_range_cache`/`d3d9_*` numbers.

The ILP32 `GuestMemory` offsets (measured with
`clang -m32 -Xclang -fdump-record-layouts-complete`) rule out a write past
`slabs[]`: `regions[64]` 0..767, `slabs[32]` 768..3839, `count` 3840, `used`
3844, `limit` 3848, `swap` 3852, `slab_meta` 3856, `slab_backed` 3864,
`slab_backed_peak` 3872, `backing_failures` 3880, `last_fault` 3888,
`last_io_error` 3896, ..., `fault_handler` 3984, sizeof 3992.  `GuestSlab` is
96 B; the swap stats are a separate calloc'd `struct GuestSwap` (`st` at
offset 4208).  Any overflow of `slabs[]` would hit `count/used/limit` first,
and those are the sane fields.  `guest_dump_slab_map()` now also prints a
32-bit-only check line (`sp8=`, `used_le_limit=`, `slab_backed_le_used=`, ...)
plus `slab_backed_words=hi:lo`, so the next log can distinguish bad data from a
bad 64-bit print without relying on `%llu`.  Correction from dec02t: `sp8` is
the C frame pointer mod 8 and is normally 4 on this ABI, so 4 is expected; the
six invariant flags are the signal (all 1 in dec02t, with sane aggregates).

`GuestSwapStats` (ILP32, now with the table fields) is 136 B: `pages_out` 0,
`pages_in` 8, `pages_dropped` 16, `bytes_out` 24, `bytes_in` 32,
`compressed_total` 40, `compressed_live` 48, `fail_no_memory` 56,
`fail_budget` 64, `fail_incompressible` 72, `fail_unsafe` 80,
`fail_reissued` 88, `resident_pages` 96, `target_pages` 104,
`budget_bytes` 112, `tab_bytes` 120, `tab_linear` 128, `enabled` 132.  Its
source is the `st` member at offset 4216 inside the calloc'd
`struct GuestSwap` (after `tmp[4144]` and the table-allocator flag), so a `tmp`
overflow would hit `st` first; `LZ4_compress_fast_extState` is passed
`sizeof w->tmp` and `LZ4_decompress_safe` is passed `SWAP_PAGE`, and the only
heap writes are `memcpy(blob, w->tmp, len)` with `len < SWAP_PAGE`.

### MANAGED CPU store released after GPU publish (the 16 MiB lever)

`source/d3d9_core.c` now implements the 3DS policy (device default on, cfg key
`N3DS_TEX_RELEASE_MANAGED_STORE`, `0` for an A/B run):

* `release_managed_store()` runs after a successful publish (`publish_texture_store`
  / a direct `UnlockRect` / `d3d9_texture_surface_unlocked`).  It requires a
  MANAGED 2D texture, all GPU levels uploaded, no lock, no level view, no pin,
  and a ready GPU entry;
* `d9_texcache_drop_guest()` frees the CPU store through the cache callback, so
  `tex_guest`, `guest_bytes`, `t->pixels` and the host heap all drop together.
  The GPU copy is marked `no_evict`: it is authoritative and cannot be evicted
  into a silent content loss.  Explicit `Release` still removes it;
* a later `LockRect`/`GetSurfaceLevel` calls `ensure_texture_store()`, which
  allocates one zeroed CPU store, re-adds it to the cache (normal rehydration
  resumes), clears `no_evict`, and sets `keep_store` so a dynamic texture cannot
  churn allocate/free every frame.  A non-`D3DLOCK_DISCARD` lock is logged once
  and counted (`tex_store_realloc_nondiscard`): the pre-lock contents are not
  restorable (no GPU readback), which is the documented semantic cost;
* level-surface views take a `views` count (`d9_texture_view_retain/release`
  from `GetSurfaceLevel`/view destroy), so a live view's `pixels` pointer can
  never dangle;
* `EvictManagedResources` treats an already-released store as a no-op success
  instead of a named refusal, and `rehydrate_texture()` names the released case
  rather than failing generically.

New mem-tag fields: `tex_store_released`, `tex_store_reallocs`,
`tex_store_realloc_nondiscard` (cumulative).  `tex_guest` is the live effect.

Host evidence (`tests/texture_store_release_smoke.c`, new, 239 checks):
published MANAGED store 256 -> 0 B, GPU copy stays; `EvictManagedResources`
succeeds; a later lock reallocates exactly one zeroed store and keeps it; a live
level view blocks the release; a released texture still binds.  A controlled
bulk run creates 64 x 256x256 MANAGED textures: **16,777,728 B of CPU store
released** with a **peak live CPU store of 0 B** while all 64 GPU copies
(16,777,216 B accounting) stay resident.  Existing `texture_runtime`,
`texture_update`, `texture_surface`, `d3d9_texture_bind`, `com`, `private_data`,
`com_postcaps`, `graphics` pass with the policy off (host default).

Recommended device cfg for the next cell run (one change from dec02s):

```cfg
N3DS_TEX_GPU_LIMIT=16M
N3DS_TEX_GUEST_LIMIT=16M
N3DS_TEX_RELEASE_MANAGED_STORE=1   # device default; set 0 for the A/B
N3DS_IR_CACHE_MB=8
N3DS_SWAP=1
N3DS_SWAP_BUDGET_MB=32
N3DS_GUEST_TARGET_MB=12
```

The cache's `gpu_bytes` is accounted at RGBA bytes while the linear heap holds
ETC1/ETC1A4 (4-8 bpp), so 16M of accounting is far below 16 MiB of linear
storage; if `linear_fail_n` rises anyway, the first fallback is `12M`.  Watch
`tex_guest` (should stay near 0 after the first publishes), `tex_gpu`,
`tex_evictions_gpu`, `tex_pinned_refusals` and `linear_fail_n`.

## Continuation 2026-12-02 (host, 07:xx): host-heap inventory, 10.9 MiB COM-table saving

No device run was touched.  Everything below is host/static measurement plus a
host-test-verified source change; the device agent's `mem tag=` line is still
the only source for the *live* `.pixels`/swap/BSA numbers.

### Measured inventory of the host heap (96 MiB newlib, ILP32 layout)

The gap at the cell fault is `newlib_used - guest_used ≈ 59.4 MiB`.  Sizes below
are **measured**, either from the mem-tag fields or by dumping the actual
`sizeof` of the structures on the 32-bit (ILP32/AAPCS) target with
`clang -m32 -Xclang -fdump-record-layouts-complete` over the real translation
units:

| Consumer | Bytes (ILP32) | Kind | mem-tag field |
|---|---:|---|---|
| Guest pages | 39.9 MiB measured at the fault | guest | `guest_used` |
| Guest slab/page metadata | 4,135,752 B at 32 MiB used | fixed host | `[guest] map meta=` |
| **COM object table (8192 slots)** | **was 13,271,040 B; now 1,802,240 B** | fixed host | new `d3d9_obj_table`/`d3d9_obj_slot` |
| `D9Device` struct | 1,440,840 B | fixed host | new `d3d9_device` |
| Texture CPU stores (`t->pixels`) | cap `N3DS_TEX_GUEST_LIMIT` = 16 MiB | live host | `tex_guest` |
| Decoded-IR arena (8 MiB) + slots | 8,388,608 + 1,572,864 = 9,961,472 B | fixed host | `irdec_*` |
| IRC container index + record cache | 1,477,176 + ≤~182,522 B | fixed host | `irc_*` |
| BSA index + page caches (9 archives) | ~1.4 MiB + 288 KiB | live host | `bsa_index`, `bsa_page_cache` |
| BSA range cache (8 MiB cap) | measured separately | live host | `bsa_range_cache` |
| Cooked stream | **off** (`N3DS_STREAM=0`) | — | `stream_*` |
| Swap compressed pages | budget 32 MiB | live host | `swap_compressed` |
| D3DX/CPU surface shadows | ≤ `SURFACE_BUDGET` 8 MiB | live host | new `d3d9_surface` |
| per-state-block COM state | 1,952 B each | live host | (not counted) |

Struct sizes that matter: `Obj` 1620 -> **220 B** (32-bit), `D9Device`
1,440,840 B, `Texture` 356 B, `Target` 80 B, `D9ComStateBlock` 1952 B,
`ObjShaderState` (lazy) 896 B, `D9PrivateEntry[16]` (lazy) 512 B.

The object table is a **lifetime** slot count, not a live-object count:
`new_obj()` consumes `g.next++` for every `Create*` and never reuses a slot, so
8192 slots are paid for from `d9_com_init` regardless of the live set.

### Cross-check against the device `mem tag=init` (dec02q, measured elsewhere)

`docs/MENU_FAST_BUILD.md` (commit `47fe49f`) records the first real device tag,
before any cell texture work:

```text
newlib_used=30222504 newlib_arena=31698944 newlib_free=1476440
guest_used=5261611
irc_bytes=1477176 irdec_bytes=9961472 irdec_arena_bytes=8388608
tex_guest_limit=16777216 tex_gpu_limit=12582912
[guest] map meta=3850091 slab_backed=18239488 used=25169771
```

That independently confirms the inventory above: `irc_bytes` and `irdec_bytes`
match the computed 1,477,176 and 9,961,472 B exactly, and the old fixed graphics
overhead (`8192 x 1620` + `D9Device` 1,440,840 = 14,712,480 B) plus IR/IRC
(11,438,648 B) accounts for ~26.15 MB of the 30.22 MB `newlib_used`.  The
post-change prediction for the same point is therefore `newlib_used` ~19.3 MB
(object table 1,802,240 B instead of 13,271,040 B).  This is a prediction from
measured structure sizes, **not** a device result; the next build's
`d3d9_obj_table` field is the confirmation.

`meta=3,850,091` is 24 B per reserved 4 KiB page (~160k pages, i.e. the slab VA
reservations).  Of that, 16 B/page is the per-slab `SlabAlloc` registry
(`source/guest.c:497`), over-provisioned at one allocation per page
(~2.45 MiB here).  Growing it from a small capacity returns ~2.45 MiB, but it
is a guest paging path; it is listed, not changed.

### Change: shader/private state moved out of every COM object

`source/d3d9_com.c` used to embed, in *every* of the 8192 `Obj` slots:

* `D9TevProgram tev` (276 B) + `int has_tev`,
* `D9MenuShaderMatch menu` (384 B) + three flags,
* `char menu_backend_why[224]`,
* `D9PrivateEntry private_data[16]` (512 B).

All six are now one lazily allocated `ObjShaderState *shader` (only VS/PS
objects) and one lazily allocated `D9PrivateEntry *private_data` (only a
resource that actually calls `SetPrivateData`).  Failure paths are preserved:
`CreatePixelShader`/`CreateVertexShader` return `OUTMEM` if the 896 B detail
cannot be allocated, `SetPrivateData` returns `OUTMEM` if the 512 B slot array
cannot be allocated, and both are freed in `destroy_obj`/`d9_com_shutdown`.

Measured saving: `(1620 - 220) x 8192 = 11,468,800 B = 10.94 MiB`, minus
`n_shaders x 896 B` (a cell load has hundreds, not thousands, so the net is
~10 MiB).  Host guard: `_Static_assert(sizeof(Obj) <= 256)` on 32-bit, and
`tests/com_object_table_smoke.c` now asserts the measured slot size and exact
table size (it had been stale since `MAX_OBJECTS` went 2048 -> 8192; it failed
before this change and passes now: `8186 handles, 280 B/slot` on the 64-bit
host).  ARM ELF check (`dist/Skyrim_N3DS_tesv_memobj`, 96x48):
`d9_com_start` contains `mov r0,#8192; mov r1,#220; bl calloc`, i.e. the device
build allocates 1,802,240 B for the table (was 13,271,040 B).

### New mem-tag visibility

Two of the largest host consumers had **no field at all**, which is why the
"newlib minus guest" remainder could not be attributed.  The mem tag now ends
the texture block with:

```
d3d9_obj_table=<bytes> d3d9_obj_slot=<bytes> d3d9_obj_live=<count>
d3d9_device=<bytes> d3d9_surface=<bytes>
```

`d3d9_obj_table` is `8192 x d3d9_obj_slot` while the COM session is live.
`d3d9_surface` is the measured `g.surface_bytes` (D3DX/offscreen/lockable-depth
CPU shadows, ≤8 MiB).  These let the next device `mem tag=` close the ledger
without guessing.

### Ranked host-heap levers (measured where possible)

1. **COM object table — DONE, -10.94 MiB.** Fixed, behaviour-neutral, host
   tested.
2. **Texture CPU stores — implemented in the section above.** The MANAGED
   store is now released after publish (device default) and reallocated on a
   later lock; `tex_guest`/`tex_store_released` show the effect.  The old
   retain-forever behaviour is still available with
   `N3DS_TEX_RELEASE_MANAGED_STORE=0` for the A/B.
3. **Swap compressed pages** are in the same heap as the failing 4 KiB
   `swap_block` calloc.  `N3DS_SWAP_BUDGET_MB`/`N3DS_GUEST_TARGET_MB` are cfg
   only; `swap_compressed` in the incoming mem line says how much is real.
4. **IR decode - bounded per arena in the section above.**  The 19.9 MB was
   one live pair plus one retired arena; per-arena pins now free the retired
   arena and reuse the current one when unpinned.  Keep IR8; `N3DS_IR_CACHE_MB=4`
   is now a viable A/B because a flush no longer needs a transient second arena
   when the current arena is unpinned (4 MiB: ~5.0 live pair + 4.2 retired arena
   = ~9.2 MB worst case).
5. **D3DX/CPU surface shadows ≤8 MiB.** `SURFACE_BUDGET`/`LOCK_STRIDE` in
   `d3d9_com.c` are compile-time; lower only with a measured `d3d9_surface` at
   the cell fault.
6. **BSA range cache (8 MiB cap).** Pure read cache; if the device line shows a
   large `bsa_range_cache`, 2-4 MiB costs only re-reads.  No code yet.
7. **`D9Device` 1.37 MiB / targets 2048 x 80 B.** Low value; leave.
8. **Thread stacks are guest memory**, not host newlib (host context stacks are
   192 KiB on ARM only for host calls, not per guest thread).
9. **Guest slab registry - ~2.45 MiB measured by construction.** `meta` is
   24 B per reserved page and 16 B of that is the `SlabAlloc` array sized for
   one allocation per page, while the guest makes far fewer `VirtualAlloc`
   reservations.  Growing that registry from a small capacity would return
   ~2.45 MiB; it touches the guest paging path, so it needs its own test pass.


## Continuation 2026-12-02 (morning): the 3D menu fog VS is executable

### Measured refusal named: `lit.vs.19a5aa4f`

The host menu tree (`E:\harness_menu_trim`, `run_cell_probe_devlike` env) was
run with the diagnostic `[menu-vs] draw refusal` line.  The first (and only)
draw refused by the fixed-CPU-transform gate in that window was:

```text
[menu-vs] draw refusal #1 sha=19a5aa4f57be45fd4aa72a66b181b177ccef31a6ff1babf5cdcf35b56408a508 words=180 ps=6fef9f9b2ee93fa5b47a587edc1b6cd7b0dd2b4e1a75f600dcbeb88d566ec423 psmenu=-
```

The 180-word `vs_3_0` is `shadersfx\shaders001.fxp` key `0x00800083`
(`Update.bsa` has the 384/390-word wind variants).  Decoded with
`tools/vs3_disasm.py`:

```text
dcl position0 v0; dcl texcoord0 v1; dcl color0 v2
...
mad      o1.xy, v1, c4.zwzw, c4      ; texcoord0 = v1 * c4.zw + c4.xy
mov      o2, v2                       ; color0 = vertex colour
mad _sat r0.y, r0.x, c4.yyyy, -c4.xxxx
pow      r1.x, r0.yyyy, c4.zzzz       ; fog factor
...
mad      o3.xyz, r0.yyyy, r0.yzww, c5 ; color1 = lerp(FogNear, FogFar, fog)
mov      o3.w, r0.yyyy
mov      o4.x, c6.wwww                ; texcoord5 = fog amount
```

The paired PS is `ui.ps.6fef9f9b`, a TEV plan that reads only
POSITION/TEXCOORD0/COLOR0, so the VS fog outputs (`color1`, `texcoord5`) are
not consumed by that draw.

### What was missing (and is now wired)

1. The contract already existed and was numerically verified in
   `source/shader_packs/lighting/plans.json` (`lit.vs.19a5aa4f`, quality
   `approx`: texcoord5->texcoord1, color1 packed into texcoord2), but
   `tools/vs_contract_emit.py emit-runtime` only promoted `quality: exact`
   rows, so it was never in `d3d9_pica_vs_contract_table.inc`.
2. The measured declaration carries `COLOR0` as **FLOAT4** (`D9_DECL_FLOAT4`),
   while the plan's colour slot was `UBYTE4N`.  `d9_pica_vs_declare()` now
   accepts a menu-program (`bone_rows == 0`) FLOAT3/FLOAT4 colour and packs it
   as float RGBA (missing alpha is the D3D default 1).
3. `draw_pica_vs_batch()` refused any texture/pixel shader ("no fragment-stage
   contract yet").  `D9PicaVsDraw` now carries the already-validated TEV plan,
   the draw state, the two textures and the TEV constant bank; the citro3d
   `draw_pica_vs` applies `d9_pica_citro3d_apply_tev_ex()` around the same VS
   submit.  The VS-only skinning submit is unchanged (`tev == NULL`).

The four menu-3D rows `lit.vs.{19a5aa4f,20d17633,9ed41037,d6017dc6}` are
runtime-enabled as **declared approximations**; the gate logs the exact
approximation once:

```text
[d3d9] PICA VS lit.vs.19a5aa4f: declared approximation: texcoord5->texcoord1, color1->texcoord2 packed (the paired pixel plan must read the moved varying)
```

### Host measurement (no device claim)

Same `E:\harness_menu_trim` tree, `TESV_D3D9_SHADER_SKIP_PROBE=0`,
`TESV_D3D9_BUDGET_MB=32`, 96x48 device-build source:

```text
hostvs8 (before fragment stage):
  Present: frame=2600 draws=2600 refused=8374 tries=10974
hostvs10 (after, final):
  Present: frame=2600 draws=4566 refused=6532 tries=11098
  [d3d9-null] draw_pica_vs: MEASUREMENT ONLY: verified PICA VS submission
              recorded; the host null backend does not rasterise it  (2291 lines)
  member is not the fixed CPU transform                                  (0 lines)
```

The 2D UI draw count is unchanged (`draws=700` at `frame=700` in both runs);
the incremental draws are the previously refused 3D member.  The host null
backend does **not** rasterise, so no pixel/frame is claimed.  The ARM build
(`tools/build.ps1 -Mode tesv -MemProfile 96x48`) links
`build_tesv/Skyrim_N3DS_tesv.elf` with the new citro fragment path; no device
run was started.

### Remaining measured gaps

* `bfb524a4f36a...` (384 words, 7 Update.bsa keys) is now emitted by
  `tools/menu3d_update_emit.py` (which scans `Update.bsa` with
  `_load_packages(include_update=True)`) and enabled through a separate
  `d3d9_pica_vs_menu3d_table.inc` tier: 125 instructions, shbin
  `faeedd2b…`, `quality: approx` (color1 packed into texcoord2, sincos
  Taylor).  It is outside the six-pack census by design; the host menu tree
  did not draw it (only `19a5aa4f` was submitted), so its device effect is
  unmeasured.
* `cd34e497680e...` (390 words, keys `0x7/0x8`) is now enabled through the
  same menu3d tier with a **paired-PS color carrier**: `primary_color=1`
  maps `color1` to `outclr` and drops `color0` (126 instructions, shbin
  `65bf09b6…`).  The paired PS `b8f4e53c` declares `color1` and `texcoord3`;
  its TEV approximation is draw-enabled and replaces the rcp result with
  1.0.  `texcoord0/1/3` remain emitted; this is a declared approximation.
* `5e26c2ae` (exact) was already in the UI runtime table; its plan metadata
  was stale (`runtime: 0`).  `5abb071a` (texcoord3->texcoord2) and
  `48dd9028` (color1->color; paired PS `b81f407f` reads color1 only) are
  now promoted, as are the already-committed `0c652cc5`/`7d4ce3f5`
  (texcoord2->texcoord1).
* The six-pack census is unchanged (`Update.bsa` is not added to the global
  manifest scan; it adds 1,726 chunks and would change every pack partition).
  The Update menu tier has its own table and report.
* **rcp**: the runtime preflight rejected PS `9864ff47…`
  (`shadersfx\lighting\059\p401.fxp`, key `0x431`, 440 words / 64
  instructions) with `reason=24` (`rcp-source-not-representable`).  It
  contains `rep/endrep`, two `texld`, `rsq`+`rcp` on a normalized temporary,
  `pow`, `cmp` and `lrp`; `rcp` sources are computed `r5.w`/`r7.w`, not a
  `def` literal.  The exact `rcp`-literal fold in
  `shader_packs/lighting/rcp_lowering.py` cannot apply, and TEV has no
  per-pixel reciprocal/loop/pow/cmp.  A runtime path would need a fragment
  program or a precomputed lookup texture; neither exists in the current
  single-pass TEV plan.  The named refusal stands with the exact hash.

### Follow-up host run (same tree, after the Update/UI promotion)

```text
hostvs10 (before): Present frame=2600 draws=4566 refused=6532 tries=11098
hostvs13 (final):  Present frame=2600 draws=4648 refused=6696 tries=11344
verified PICA VS submission recorded: 2531 lines
member is not the fixed CPU transform: 0 lines
[menu-vs] pica draw #1 vs=lit.vs.19a5aa4f ps=6fef9f9b…
[shader] PICA preflight reject sha=9864ff47… words=440 reason=24
```

The 2D-only frames are identical in the before/after runs (`frame=100..500`:
`draws=frame refused=frame`); the extra draws/refusals from frame ~550 are
the menu 3D member.  `bfb524a4`/`cd34e497`/`5abb071a`/`48dd9028` were not
drawn by this menu tree (no `pica draw` line), so their runtime contracts
are host-unit-tested (`pica_vs_flat_draw`: 106 checks incl. the 7-input/14-row
bfb submit; `pica_vs_texcoord_index`: 49 checks; `pica_vs_runtime`: 328)
but not visually measured.  The only draw diagnostic is the pre-existing
`menu indexed draw rejected by the backend`.

No device result is claimed from these host numbers.  The active Riverwood
run was not touched.


## Continuation 2026-12-01 (late night): the device OOM is a contiguous host bridge

### Measured device state (dec01z, 7200 s, HEAD `29235db`, cfg target 12 / swap 32)

* Reaches the BSTask pool: `release h=504 count=1 thread=9 caller=00a59851`,
  `holder=541d4a10`, `grid=5483c350`.
* Then dies: `Guest fault at 64070040: guest memory backing failed: out of memory`,
  thread 9 terminates, the app keeps presenting (`draws=0`), `singleton=0`,
  `cell=0`, `inload=1`.
* **No `[guest] backing nomem` line exists in that log** - the fault did not come
  from `page_back()`'s limit/no-evict/calloc paths (those log).  It came from
  `slab_prepare()`'s contiguous bridge `calloc` for a multi-page range.
* The address is page 4 of the `0x64070000` 5 MiB commit
  (`[mem] VirtualAlloc reserve: 5120 KiB at 64070000`, commit 5120 KiB).

### Host measured controls (same BSA tree, device-ish envelope)

* `hostdev1`/`hostdev2`: guest budget 92 MiB (`96468992`), swap target 12 /
  budget 32, **no** 512 MiB probe: no fault, pool reached, 90 `Present` lines,
  `draws=0`.  The 92 MiB guest budget alone is not the device wall.
* Adding the device cfg texture/VRAM keys on the host (`N3DS_TEX_GUEST_LIMIT=16M`,
  `N3DS_VRAM_LIMIT=6M`, `N3DS_TARGET_VRAM_LIMIT=4352K`, ...) makes the host run
  fault at `00000030` right after `0x696810` - a host null-backend artifact, so
  the host is not a faithful stand-in for the citro texture path.
* `hostmin4` (extracted 191 `Data/Interface` files incl. `loadingmenu.swf` + the
  7.3 MB trim master): no fault at the 160 MiB host budget, but no `Present`
  either; the pool thread closes after the eight `[rt-site]` targets and the app
  stalls.  The minimal menu tree is still not a path to a menu frame.
* `N3DS_GUEST_MAP=1` slab map at ~40 MiB used (full tree): image/file slabs,
  `0x40000000` 3.3 MiB backed, `0x54070000` 5.7 MiB, and `0x64070000` backed as
  **one 663-page (2.7 MiB) allocation** - the bridge.  Anonymous resident was
  7.2 MiB, below the 12 MiB target, so swap never ran (`out=0`).

### Fix + diagnostics in this commit

* `zero_guest()` in `win32_shims.c`: HEAP_ZERO_MEMORY (`HeapAlloc`,
  `HeapReAlloc`, `LocalAlloc`) zeroes one page at a time, so a multi-MiB
  zero-init never asks for a contiguous bridge.
* The native `memset`/`memcpy` fast path copies one page at a time for the same
  reason.
* Diagnostics: `N3DS_GUEST_MAP=1` (cfg allowlisted) prints the per-slab map
  every 8 MiB of guest growth; the first fault prints the map plus
  `mallinfo()` (newlib arena/used/free); VirtualAlloc reserve/commit lines now
  carry the guest caller address.

Host validation of the fix (same full BSA tree, 92 MiB, swap 12/32,
`N3DS_GUEST_MAP=1`): pool reached (`release h=504`), 6,900 `Present` frames,
no fault, fast path active.  The `0x64070000` slab now shows 39 backed pages in
37 single-page allocations plus one 2-page allocation - the 663-page bridge is
gone.

### dec02b/dec02c: the arena ceiling is the 96 MiB OS heap area, not the exheader

Both device runs measure the same newlib ceiling, two minutes in, before any
fault:

```
[guest] map used=33557611 limit=96468992 ... resident=1877 target=3072
[guest] newlib arena=68304896 used=68243776 free=61120
```

First hypothesis is retracted: the exheader **already** requests the New3DS
178 MiB region.  `tools/cia/template.rsf` has `SystemModeExt : 178MB`
(line 87, "New3DS Exclusive Process Settings") and `build_cia.ps1` refuses an
RSF without it.  Adding a duplicate line made makerom fail
(`Item 'SystemModeExt' is already set`); the deduplicated rebuild (dec02c)
produced a **byte-identical exheader** to dec02b
(SHA-256 `e4dcbd36...`, flags `00 03 00 00 00 00 10 00`) and the same
68,304,896 B arena.

The 65.1 MiB figure is the `96x24` split inside the OS heap area
(0x08000000..0x0E000000, 96 MiB): the 24 MiB linear heap is carved out of the
same 96 MiB, leaving ~68 MiB for newlib (measured).
So the next lever is the memory **profile**, not the exheader.  `136x8` is not
CIA-buildable: `tesv_slice_main.c` rejects `TESV_HEAP_MIB > 96` with
"libctru OS_HEAP_AREA is 0x08000000..0x0E000000 = 96 MiB; a larger
__ctru_heap_size fails svcControlMemory in __system_allocateHeaps before main".
The heap is therefore hard-capped at 96 MiB, and the only remaining profile
move is `-MemProfile 96x8` (linear heap 24 -> 8), which should lift the arena
from 68.3 to ~84 MiB.  The build script's 128x16/132x12/136x8 profiles are for
other routes, not the CIA.

Measured 96x8 build (dec02e, `__ctru_linear_heap_size` verified as 8 MiB in the
ELF `.data`): the arena is **byte-for-byte the same 68,304,896 B** as 96x24.
So the linear heap is not part of the newlib arena cap; it is mapped elsewhere.

Important correction: `mallinfo().arena` is the *current brk*, not a proven
ceiling.  The map shows it growing 36.4 -> 43.9 -> 52.3 -> 68.3 MiB with only
~60 KiB free *at each dump*; the next large malloc can still `sbrk`.  The old
contiguous-bridge `calloc` (now page-chunked) and one earlier 4 KiB `calloc`
at guest `used=41.7 MiB` are the only proven hard failures.  A long run with
the fixed build is the test now, not more profile theory.

Remaining host-heap levers: the texture CPU copies (`t->pixels`, host `calloc`,
capped by `N3DS_TEX_GUEST_LIMIT=16M`; 8M is being tested) and the IR decode
cache (`N3DS_IR_CACHE_MB=8`, which must stay 8: 4 MiB previously produced
`IR: block does not fit the decode cache`).  The BSA indexes are only 1.4 MiB
total and are not a memory lever.

`bbcda66` adds a stderr startup line `[mem] region=... free=... n3ds=...
heap=... linear=... arena=...KiB linear_free=...KiB`; dec02f measures the
granted region and linear free space to decide whether the unused part of the
178 MiB region can back a second guest page pool.

### Fastcrt is inert on the device (measured dec02e)

Same trace points, same units (`ms` of virtual clock):

```
dec01z: 00649820 t=506.859ms -> 0078a0a0 t=4738.945ms   (4232.086 ms)
dec02e: 00649820 t=462.485ms -> 0078a0a0 t=4692.461ms   (4229.976 ms)
```

The host fast-path experiment dropped the same delta from ~167 ms to ~104 ms,
but the device delta is unchanged.  The device executes this phase through the
IR container/AOT path, whose inline call cache never re-enters
`n3ds_rt_dispatch`, so the native `memset`/`memcpy` hooks do not run there.
A device-side speed-up needs the hook at the AOT/container level (or a host
thunk the container calls), not at the function entry.  The page-chunked
`zero_guest()` in the Win32 heap shims still applies on device.

### Next lever if dec02c still runs out: the archive list

The device `Skyrim.ini` mounts nine archives:

```
sResourceArchiveList = Misc, Shaders, Textures, Interface, Animations, Meshes, Sounds
sResourceArchiveList2 = Voices, VoicesExtra
```

Measured on device: parsing them costs ~10.4 s (Misc 0.7, Textures 1.4,
Animations 1.0, Meshes 3.0, Sounds 1.2, Voices 3.4) and every miss scans all
nine (`resolve 'NullStream'` took 10.9 s).

Measured on the host with `TESV_BSA_OVERLAY_TRACE=1`, the complete in-memory
index for all nine archives is only **1,467,448 B (~1.4 MiB)**:

```
Misc        16,434 files   168,036 B
Shaders        122 files     1,396 B
Textures    18,670 files   184,752 B
Interface      197 files     1,616 B
Animations   7,366 files   131,168 B
Meshes      23,424 files   202,420 B
Sounds       4,917 files    97,996 B
Voices      61,211 files   674,788 B
VoicesExtra    438 files     5,276 B
```

So trimming the archive list is a **speed** lever (~10 s parse + the 10.9 s
scan per miss), not a memory lever.  The ~35 MiB non-guest newlib usage must
come from elsewhere: the texture CPU copies (`t->pixels`, host `calloc`, capped
by `N3DS_TEX_GUEST_LIMIT=16M`), the IR decode cache (`N3DS_IR_CACHE_MB=8`), the
IR container cache and thread stacks.

No menu/frame claim without `00876f60` or `Present draws>0` from Azahar.

## Continuation 2026-12-01 (night): the post-gate NULL is vertex-buffer creation

### Azahar menu attempt status (2026-12-01 13:2x)

* Build: fresh 96x24 CIA from the current source (`..._dec01.cia`, SHA-256
  `9b9ba3ec...`; caps-only variant `48fb2365...` with
  `sdmc:/Skyrim/tesv_caps_only.flag` = HW T&L on, shader-skip off).
* `dec01` (tesv_caps_probe.flag) passed the gate but never reached the
  renderer: `Present: frame=6800 draws=0 refused=0 tries=0`,
  `menustate frame=27600 singleton=0 inload=1`, StartMenu 0 - a startup-time
  problem, not a shader rejection.
* The caps-only flag alone **regressed the gate**:
  `GetDeviceCaps: device type is not D3DDEVTYPE_HAL` ->
  `Failed to initialize renderer` -> `ExitProcess(0)` at ~52 s.  A flag matrix
  (caps_probe + caps_only, then caps_probe only) is running to isolate which
  combination passes the gate while keeping shader-skip off.
* Matrix result (measured): **the gate needs the SM3 gate probe**.  Caps-only
  alone fails as above; with **both flags** the log shows the SM3 patch
  `[sm3-probe] 0x00c6e23b 7D 0A -> EB 0A`, no renderer failure, the engine
  stays alive through a 300 s budget, and `shader-skip probe active = 0` (the
  caps-only block overrides the shader-skip probe to 0).  0 StartMenu/Present
  in 300 s (startup time).  The 1200 s fast-tree run uses this flag
  combination.
* Fast-tree run (both flags, 1200 s, start 13:34:45, fault log 13:54:35):
  gate passed, then `[menu] name="Interface/LoadingMenu.swf"` - and a new
  blocker: `Guest fault at 0094a9ce: IR: block does not fit the decode cache`.
  StartMenu 0, Present 0.  The device cfg had no `N3DS_IR_CACHE_MB`, so the
  runtime default **4 MiB** arena was used; the next run raises it to 8 MiB
  (16 MiB fallback).  This is the first device run that reaches LoadingMenu.swf
  with shader-skip off - a startup-time/IR-cache issue, not a renderer refusal.
* Fast tree for the next Azahar run: loose `Data` (73,489 files, 7.54 GB) +
  7,324,358 B trimmed master + empty `[Archive]` + no `sStartingCell`; host
  measurements say this reaches the menu ~6x faster than the full master.

### Host cell path: the render-target table fills because no texture is freed (14:2x)

Instrumented the create/destroy path (`N3DS_RT_TRACE=1`, plus a `[rt-leak]`
probe on the first eight refused `CreateTexture` calls):

* the 128 targets are reached quickly; afterwards every
  `CreateTexture(D3DUSAGE_RENDERTARGET)` is refused
  (`render-target table exhausted`) - 12,438 refusals in a 600 s window;
* at that moment the COM layer holds **398 live TEXTURE objects, 121 of them
  render-target textures**;
* the guest did call `IUnknown::Release` on textures **167 times**, but the
  measured refcount never reached zero (`to-zero=0`, `destroyed=0`), so no
  texture (and therefore no target slot) is ever freed.

One leak candidate was fixed and covered: `Release` of a texture, cube, volume,
render target or depth surface inside `BeginScene/EndScene` used to return
`D9_INVALID`, and the COM wrapper destroyed the object anyway, orphaning the
resource.  All four paths now return `D9_RELEASE_FAILED` so the COM layer
defers them to `Present`; `tests/d3d9_scene_release_smoke.c` pins the contract
(200 in-scene create/release cycles fit the 128-slot table).  That fix does
**not** explain this stall: the measured releases never reach refcount zero in
the first place, so the deferred path is not even entered.

`MAX_TARGETS` was then raised 128 -> 512 as a one-variable measurement (D3D9
has no such table limit; on the device the 4.25 MiB target-VRAM budget is the
real guard).  Result (measured, 600 s window):
* table exhaustion is **0**; live render-target textures grow to **192** and
  the guest starts freeing again (514 texture releases, 242 reaching refcount
  zero), so 128 was simply below what the engine asks for;
* the engine then loads `Interface/MessageBox.swf` twice (it never got that
  far before) and the next refusal is different:
  952 x `CreateTexture: budget trim is not allowed inside BeginScene/EndScene`
  - the device memory budget needs to evict an unused texture, which the core
  refused to do mid-frame.

`budget_reserve()` now allows the trim inside a scene: the candidate scan
already skips frame-pinned and bound textures, which are the only ones a
queued command can still reference.  `tests/budget_trim_smoke.c` covers an
in-scene create that evicts the unpinned LRU copy while the bound texture stays
resident.  Result (measured, 700 s window): the trim errors disappear, but the
engine then creates render targets until the **512-slot** table is full
(8,257 refusals, 505 live render-target textures) and stalls again at the same
loading point.  So the table size only moves the wall; the engine asks for a
new render-target texture at a steady rate and never frees the successful ones.

### Device: the BSA-tree run reads data, then dies on the IR decode cache (15:0x)

Measured on the `dec01b` run on the full BSA tree (249,371,467 B master +
archives), both flags, `N3DS_IR_CACHE_MB=8`:

* it reads normally: last beats `io=26.1MiB`, 94,906,777 guest blocks,
  `host=293,828 ms` (~4.9 min), `frames=0 draws=0`, with the last host calls
  `CreateFileA` / `GetFileAttributesExA` / `CloseHandle` - not enumeration;
* then it exits with **`Guest fault at 009ca6e0: IR: block does not fit the
  decode cache`**.  The loose-tree run died at `0094a9ce` with the same text,
  so this is not a single fixed function and 8 MiB did not fix it.

The generic text is the fallback from `n3ds_ir_fetch_block()`; the actual
reason was not printed.  `source/ir_decode.c` now logs it
(`[ir] decode failed: arena_flush rc=… used/cap … idx_full=…`) so the next run
names whether the flush could not reclaim (live blocks in other threads) or
the slot index was full.  A retry with `N3DS_IR_CACHE_MB=16` (config only) is
running; 32 is the fallback.

### Device: 16 MiB IR clears the decode fault, then guest backing OOM (15:1x)

Measured on the same BSA tree with `N3DS_IR_CACHE_MB=16` (installed
`24bd3eed.app`, both flags):

* the IR block fault is **gone** (`IR cache: blocks=53852 bytes=7078800
  hits=48195171 misses=53852 evicted=0`), i.e. 8 MiB was a real capacity
  shortfall (`evicted=8380480` at the 8 MiB fault);
* the next stop is **`Guest fault at 41c92000: guest memory backing failed:
  out of memory`**, with `guest_used=55.8 MB`, `app_region=178 MiB
  free=51 MiB` at exit and `io=23.3 MiB`, `frames=0 draws=0`.

So the device now needs two things at once: an IR arena above 8 MiB and enough
process memory for the guest backing.  12 MiB is the next compromise to test;
the source build also carries the IR failure diagnostic and the
`tesv_cell_probe.flag` for the first Present.

Result with `dec01c` at `N3DS_IR_CACHE_MB=12` (measured): the IR fault does
not recur (`evicted=0`, no `[ir] decode failed:` line), and the stop is
`Guest fault at 41c8a000: guest memory backing failed: out of memory` after
`io=23.2 MiB`, `frames=0 draws=0`, `guest_used=55,770,219`.  The exit stats
show the swap one failure: `[swap] ... resident=7320 target=8192
fail(nomem=1 ...)` and `[mem] pages ... failures 1`; `va backed` is 45,156 KiB
with 660,736 KiB reserved.  So the wall is a single host backing allocation at
the 178 MiB process region, not the guest budget (92 MiB) and not the IR cache.
The diagnostic value of IR 8 is that it is the only configuration that prints
the real decode-cache failure reason; that run is next.

Named cause (`dec01e` + `[guest] backing nomem:` log): at IR 12 the failure is
**`swap_block`** - `guest_swap_block()`'s 4 KiB `calloc` returned NULL while
`swap=1`.  So the process is at the host heap ceiling for a single page
allocation, not hitting the 92 MiB guest limit and not the 32 MiB swap target
(`resident=7320` pages < `target=8192`, `out=0` - no page was ever evicted).
The lever is free host memory: a lower `N3DS_GUEST_TARGET_MB` makes the swap
evict earlier, and a smaller IR arena frees 4-8 MiB.

IR 8 itself is different: the arena fill forces `arena_flush()`, which
allocates a **second** arena of the same size when another thread is executing
a block; with 8 MiB that transient allocation is exactly what the memory
headroom cannot provide.  The new early-flush log names that path.

Verbatim, `dec01e`:

```text
[ir] decode failed: early arena_flush rc=-1 used=8380424 cap=8388608 blocks=62373 live=73 evicted=8380424 (009f5a56)
Guest fault at 009f5a56: IR: block does not fit the decode cache
[guest] backing nomem: swap_block used=55774315 limit=96468992 slab_backed=46243840 base=40000000 page=7307 swap=1
Guest fault at 41c8b000: guest memory backing failed: out of memory
```

Both are host allocation failures: the first needs a second 8 MiB arena with
73 blocks live; the second needs 4 KiB with 7,321 resident pages and no
eviction yet (`out=0`).  The applied lever is to make the swap evict earlier
(`N3DS_GUEST_TARGET_MB=16`, `N3DS_SWAP_BUDGET_MB=24`, IR 8) so the flush has
room; that run is in progress.

### Device: Clear fix works, but no draws; the sync cap was never set (16:3x)

`dec01g` on the BSA tree (IR 8, target 16, budget 24), ~5 minutes:

* `[swap] enabled: compressed_budget=24 MiB resident_target=16 MiB`;
* `Clear:` refusal lines **0** (the full-surface fallback works), no fault;
* `Present` runs at ~48 fps, but every line is `draws=0 refused=0 tries=0`;
* `[cellprobe]` 26 lines, all `holder=0 cell=0 ws=0 singleton=0 view=0
  inload=1`; last movie `Interface/LoadingMenu.swf`; `io≈27.3 MiB` and growing
  only ~0.2 MiB/min.

So the engine presents frames but issues no renderer work and stays in the
loading state.  One concrete difference from every host run that got further:
**the host cell runner sets `N3DS_SYNC_TIMEOUT_MS=50`**, the cap that turns a
missed worker wakeup into `WAIT_TIMEOUT` so the engine re-checks; the device
cfg never set it.  A run with that key (cfg only, no rebuild) is next.

The first attempt proved the key was not allowlisted: the device log said
`[cfg] ignored 1 line(s): unknown key, malformed, or over the 48-entry
capacity (applied 9)`.  `N3DS_SYNC_TIMEOUT_MS` and
`N3DS_SYNC_DEADLOCK_RECOVER` are now in `source/n3ds_env_cfg.c`
`supported_keys` (`5822ce2`, with a `device_cfg` assertion), so a rebuilt CIA
can apply the same workaround the host runs used.

Measured with `dec01h` and the key applied (`[cfg] N3DS_SYNC_TIMEOUT_MS=50`):

* **no** `WAIT_TIMEOUT` in 830 `[sync]` lines; the logged GFx wait still shows
  `ms=4294967295` (the cap does not reach that wait);
* the run is far slower (io 0.2 MiB and 32M blocks in 50 s, against 27.8 MiB and
  Present frames at 5 minutes without the key) and then faults at
  `00000000: unmapped guest memory`.

So the host workaround is not applicable to the device as-is; the cfg key was
removed again.  The next device measurement is a thread dump
(`TESV_DUMP_AFTER_MS=300000`) to see what the loading threads are blocked on
instead of guessing.

### Device thread dump: a GFx worker waits forever on semaphore 0x504 (16:5x)

With the sync cap removed and `TESV_DUMP_AFTER_MS=300000`, the dump fired:

```text
[hang] current=9 last_call=00f52483 ir_ip=00f524ab live_threads=9
[hang] thread id=1 ... note=Wait caller=00b9f1ba a0=0000050c a1=00000001 ms=4294967295
[hang] thread id=8 state=blocked handle=606 start=00a5ac30 ... wait=504
       note=Wait caller=00a5ac42 a0=00000504 a1=00000001 ms=4294967295
[hang] thread id=9 state=running ... note=Sleep caller=00401755
[hang] sync 0x504 semaphore count=0 max=1
```

Progress samples: `io` 26.2 -> 27.3 -> 28.4 MiB, blocks 102M -> 281M -> 443M
(so the guest is **not** frozen), `frames` 211 -> 12,921 -> 24,440, but
`draws/tries` stay 0 and `[cellprobe]` stays `inload=1` with zero cell.

Disassembly of the waiter at `0xa5ac30`: `WaitForSingleObject([ebx+8], INFINITE)`
then `ReleaseMutex([ebx+0xc])` then a loop releasing `n` objects - a
container/queue teardown helper.  A binary semaphore (count 0, max 1) is held
by someone who never releases it, so this thread never reaches the release
loop.

`source/win32_sync.c` now keeps a bounded history of semaphore create/acquire/
release events and prints the history of any semaphore that blocks an INFINITE
wait at count 0 (`d307fac`), naming the threads and guest callers of the last
operations.  That is the next device run.

Measured with `dec01i` (600 s):

```text
[sync] block thread=8 n=1 all=0 ms=4294967295 caller=00a5ac42 h=504(sem)
[sync] sem history h=504 (6 events, oldest first)
[sync]   C count=0 thread=1 caller=00000000
```

* `0x504` was **created at count 0 by thread 1**, and there is **no acquire and
  no release** for it anywhere in the run - nobody ever posts it, so thread 8's
  INFINITE wait can never complete;
* `0x50c` is not the problem: thread 10 releases it (`caller=00b9da1c`), as do
  `0x535`/`0x537` from thread 1;
* the dump again shows main thread 1 waiting on `0x50c`, thread 8 on `0x504`,
  thread 9 running; `live_threads=9`; `Present` 321 lines, all `draws=0
  tries=0`; io 29.2 MiB; no fault.

So the no-draws state is a **missing post on a count-0 semaphore created by the
main thread**, not an all-thread deadlock.  `dec01j` logs the guest caller of
the create (`255231e`) so the creator's subsystem can be identified from the
disassembly.

Measured creator site (`dec01j`): `[sync] sem create h=504 caller=00a5b071
thread=1 initial=0 max=1`.

Disassembly of `0xa5b050` (the constructor): `CreateSemaphoreA(NULL, 0, 1, NULL)`
stored at `[this+8]`, a counter at `[this+0xc]`, capacity at `[this+0x18]`, an
array at `[this+0x20]`, vtable `0x110dc44`.  The matching post **exists** in the
same class: `0xa59840` does `ReleaseSemaphore([esi+8], 1, NULL)`, and the
"locked teardown" path `0xa5ac30` first does `WaitForSingleObject([ebx+8],
INFINITE)`, then `InterlockedDecrement([ebx+0xc])`, then releases the queued
objects.  So this is a producer/consumer queue whose producer never pushes
anything - the consumer (thread 8) waits forever.

The main thread's own wait (`0xb9f1ba`) is a different handshake: at `0xb9f180`
it calls `CreateSemaphoreA(NULL, 0, 1, NULL)`, passes the handle to
`0xb9a9d0` (async work with a completion semaphore) and then waits INFINITE for
it; the completion path releases it at `0xb9da16`.  The dump shows that release
did arrive for `0x50c` from thread 10 in an earlier run, so that handshake can
complete; the queue post for `0x504` never does.

### Sync-cap bug: the env was read once, before the device cfg (17:3x)
`wait_common_raw()` cached `N3DS_SYNC_TIMEOUT_MS` on the **first** wait.  On the
device the cfg is applied after some waits have already happened, so the cached
"disabled" state persisted for the whole run - the dump showed thread 8
`timed=0 ms=4294967295` while the cfg line was applied, and there was never a
`WAIT_TIMEOUT`.  Fixed in `ce7b197`: the cap is re-checked until it applies and
logs `[sync] INFINITE waits capped at 50 ms`.  A `dec01k` run tests whether the
cap now reaches these waits.

Result (`dec01k`, 600 s): the line prints once and the cap **works** (399
worker waits on `h=505` returned with no release), but it is **not a usable
workaround**:

* thread 8 (the BSTaskManager pool starter) times out on `h=504`, resumes all
  six suspended workers and calls `ExitThread(0)`;
* the workers then spin on the empty `h=505` queue (`Sleep(1)` loops);
* `Present` = 0, `[cellprobe]` = 0 lines, `io` collapses to 0.2 MiB (against
  29.2 MiB without the cap) and the run ends in `Guest fault at 00000000:
  unmapped guest memory`.

So the missing piece is a **task submission**: `h=504` is the pool's "work
available" semaphore, created at count 0 by the main thread, and neither it nor
`h=505` is ever posted because no BSTask is queued.  The main thread is itself
blocked on its own completion semaphore `0x50c` (created in the submit helper at
`0xb9f180`, released from `0xb9da16`).  The next comparison is the host cell
path, which does render: the same create/post call sites (`0xa5b071` create,
`0xa5984b` post) must appear there, naming the submission that never happens on
the device.

Measured on the host cell path (180 s, late-state, device profile):

* the pool semaphores are created at the same sites (`h=504` @ `0xa5b071`,
  `h=505` @ `0xa5b0b3`) and the workers block on `h=505` at `0xa5aeac`, exactly
  as on the device;
* **the host posts `h=504`**: `[sync] release h=504 count=1 thread=12
  caller=00a59851` - the pool's own post (instruction after the
  `ReleaseSemaphore` call in `0xa59840`), executed by a *worker* thread;
* `h=50c` is released by thread 10 at `0xb9da1c` (the loader completion);
* `h=505` is not released in the same window (workers take work from the queue
  posted on `0x504`).

The only direct caller of the pool post `0xa59840` is `0x699212` (start-up
initialisation), so on the device the start-up path (or the worker that should
reach it) never gets there while main waits on `0x50c`.

### Sync bug: closing one handle freed a named object (17:5x)

The engine opens the same named object more than once; our `win32_sync_close()`
freed the slot on the first close, so another open handle (or a thread waiting
on that handle) could see the slot reused (`sem create h=50c` appears twice in
one device run).  `SyncObject.handles` now refcounts create-by-name and open,
and the object is freed only when the last handle closes (`be7da9f`); the
`sync` test asserts the Windows semantics (3 handles: close one, the name stays
openable, last close frees).  A `dec01l` run tests whether this changes the
loading stall.

Result (`dec01l`): the refcount path is not exercised on the device - every
`close` was a full free, and `h=50c` was create -> close -> create, not two
live handles.  The stall is unchanged (`h=504`/`h=505` releases 0, starter
blocked, six workers suspended, `Present` 312 lines all `draws=0 tries=0`,
io 29.0 MiB, `holder=0 inload=1`).

### Host vs device thread creation (18:0x)

`CreateThread` now logs the guest caller (`M32(c->r[4])`).  Host cell path:

```text
h=600..605 start=00a5b000 caller=00a5b106   (6 pool workers, suspended)
h=606      start=00a5ac30 caller=00a5b13a   (pool starter)
h=607/608  start=00a4b4a0 caller=00a4b53b   (loader workers)
h=609      start=00f4f240 caller=00f5010e   (suspended, high-text renderer)
h=60a..60c start=00a4b4a0 caller=00a4b53b
```

Device (same CIA family, `dec01l`): only `h=600..605`, `h=606`, `h=607/608`.
**The `0xf4f240` thread (caller `0xf5010e`) is never created, and the device
never spawns the extra `0xa4b4a0` loader threads.** On the host that renderer
thread is what posts the pool gate (`release h=504 ... caller=00a59851`), which
is exactly the post the device never gets.  So the divergence is upstream of the
renderer: the start-up path that creates the `0xf4f240` thread is not reached
while main waits on its loader completion (`0x50c`).

Correction (trace `d75c8cf`): the `0xf4f240` thread is **not** a renderer.  The
host trace shows the conditional string at `0x1272b38` is `"BGS_LOGO.BIK"`, and
`0xf500f0` spawns a thread that plays the intro logo video and waits for it
(`WaitForSingleObject([esi+0x28], INFINITE)`).  Host ordering (measured):

```text
t=19084ms enter 00b9a9d0 / 00b9f760   (loader handshake)
t=22.8s   enter 00f500f0 / 00f4f240   (Bink logo thread, str="BGS_LOGO.BIK")
t=23.1s   enter 00b9a9d0 / 00b9f760   again
```

A device that skips the logo is fine; the trace points were added to `dec01m`
to see whether the device's loader handshake returns and whether the logo string
is empty.  The pool post (`release h=504`) still comes from *some* thread on the
host (thread 12) and never on the device.

Measured (`dec01m`, device, ~16x slower than the host):

```text
t=304585ms enter 00b9a9d0 / 00b9f760     (host: 19.084 s)
t=466659ms enter 00f500f0 a0=010cd560    (host: 22.865 s)
[menu]   str1272b38=010cd560 "BGS_LOGO.BIK"
enter 00f4f240 = 0   enter 0069db7c = 0   second 00b9a9d0 = never
```

So the device **does** reach the spawner with the same non-empty logo string,
but the thread is never created: `0xf50108` calls `CreateThread`, and the
engine then waits forever on the video completion semaphore.  Our `CreateThread`
is therefore failing silently on the device, and that is the next thing logged
(`2a6bc07`: every failure prints `reason=stack-too-large|no-slot|
guest-stack-teb|host-context`).

Correction (`dec01n`): the logo thread **is** created after all -
`[thread] CreateThread h=60b start=00f4f240 flags=4 suspends=1
caller=00f5010e`, then `resume h=60b prev=1 now=0`, and the video stub reports
`_BinkOpen ... empty clip`.  The thread signals completion:
`[sync] release h=539 count=1 thread=13 caller=00f4fc61`, the engine continues
(`Present` restarts at `frame=1` and climbs to `frame=18200`) and menu traces
resume with `prog=1`.

Two anomalies appear right after the video:

* the `[menu] t=` values become nonsense (e.g. `t=68946251009228800ms`) - the
  host clock used for the trace went backwards relative to `menu_t0`
  (unsigned underflow), so the trace timing after the intro is unusable;
* the tracer reports `enter ffffffff from=00000002` with impossible state
  (`mode=2/0 prog=1`), i.e. a dispatch to `0xffffffff` happens after the intro.

Still `draws=0 refused=0 tries=0`, `holder=0 inload=1`, StartMenu 0.  So the
`CreateThread` hypothesis is disproven; the next question is what the engine
does after the intro's `release h=539` and why it never issues a draw.

Traced ordering with the startup functions added (`dec01o`, 700 s):

```text
t=24301ms   enter 0069d1d0 from=00f56836      (init function)
t=308930ms  enter 00b9a9d0 / 00b9f760         (loader handshake)
t=469931ms  enter 00f500f0 a0=010cd560        (logo spawn)
t=…underflow enter ffffffff from=00000002     (bad dispatch)
t=…underflow enter 00a4e31e / 006f4045 from=00000002
00699100 = 0                                   (pool-post startup function never entered)
release h=504 = 0, release h=505 = 0
```

So the pool post site `0x699100` is never reached, and the only event between
the completed intro and that missing function is a **dispatch to 0xffffffff** -
a thread body returning without `ExitThread` - after which menu-code entries run
with `from=00000002` (a stack word, not a return address).  `ad33948` prints the
stack at that dispatch (`[menu] BAD-DISPATCH -1 esp=… d0..d7`) to identify which
thread returned without exiting.

### Trace contradiction resolved: it was a garbled vararg print (19:5x)

`dec01s` (check moved before the filter) still prints no `BAD-DISPATCH`, while
the `enter ffffffff` row remains - and that row is corrupted in **every** field
(`t=` underflow, `from=00000002`, nonsense `flag94`, zero `a0/a1/ecx`).  That is
the known AAPCS vararg bug: `menu_trace()` prints a 64-bit `t=` first, and a
4-mod-8 stack garbles every argument after it.  So the row was a **valid
dispatch printed from a misaligned frame**, not a dispatch to `-1`; the address
filter correctly passed the real address and the top-of-function `-1` check
correctly did not fire.

`menu_trace()` now carries `__attribute__((force_align_arg_pointer))`
(`2137b03`), so post-intro trace lines are trustworthy.  Consequences: the
earlier "thread returned to -1" theory is withdrawn (the exit fix stays as a
guarded correctness measure but is not the device blocker), and the
`t=` underflow was never a clock problem.

Correction: `force_align_arg_pointer` is x86-only; `dec01t`'s `.text` is
byte-identical to `dec01s` and the ARM prologue is unchanged.  The actual fix
(`3726827`) removes every 64-bit vararg from the row - `t=` prints as two
32-bit values (`%lu.%03lums`) - so a misaligned caller can no longer corrupt
the remaining arguments.

The real open question is unchanged: the device never enters `0x699960` /
`0x699100`, so the pool post never happens.

Host trace (aligned, `hostorder2`) names the caller of the init callback:

```text
[menu] t=27.679ms enter 00f500f0 from=0069db81 …        (intro spawn)
[menu] t=27.743ms enter 00699960 from=00a4bb02 …        (init callback)
[menu] t=27.743ms enter 00699100 from=00699974 …        (pool post)
[sync] release h=504 count=1 thread=12 caller=00a59851
```

`0xa4bb02` lies in `0xa4bad0`, a small helper that calls the object's virtual
init method (`call [eax+4]` at `0xa4bb00`), i.e. `0x699960` **is** that virtual
method; the helper itself is called from the loader thread body (thread start
`0xa4b4a0`).  So on the host a loader thread runs the init callback and the pool
gets its first task.  On the device the loader threads are created
(`h=607/608 start=00a4b4a0`) but evidently never reach `0xa4bad0`; it was added
to the trace (`a1b36a1`) to confirm that.

`dec01u` (coherent trace, 700 s): no `ffffffff` row any more, `t=` values are
sane, but `00699960` = 0, `00699100` = 0, `release h=504` = 0, `Present`
`frame=11000 draws=0`.  The last traced menu activity is `00a5d370 from=006f4045`
repeating and `00649820 from=0069db92` after the intro.  (`stderr` lines from
different threads are not strictly ordered, so the tail is not a timeline; the
counts are the reliable part.)

`dec01v` (helper traced): `0xa4bad0` **is entered 4 times**, always from the
loader-thread trampoline return `00a4b4a9`, at `t=306.3/316.5/473.35/473.36 s`
with `mode=0/0 a0=ffffffff`; the next traced event is the intro at 478.9 s.
`00699960` is still never entered - the virtual call at `0xa4bb00` does not land
on the pool-init method on the device.  After the intro the engine returns to
`0x69db92` and continues (`00649820 from=0069db92`, `006f44a0 from=00a4e31e`,
`00a5d370 from=006f4045`), so main is not stuck at the video.  Dump at 300 s:
7 live threads, worker 8 blocked on `0x504`, six pool workers suspended (the
`0xa4b4a0` loader threads only appear later, from 306 s).  `Present` 28300
frames, `draws=0`, `holder=0 inload=1`, io 28.8 MiB.

`645d086` prints the helper's object/vtable/slot-1 at every entry
(`[menu]   init-helper esi=… vtable=… slot1=…`) so the device's actual virtual
target can be compared with the host's `0x699960`.

`dec01x` (probe reads `ecx` = `this`): the four entries are **identical on host
and device** - `this=010cdd60 vtable=00691000 slot1=003ba5b8`,
`this=01124a4c vtable=00b9f650 slot1=8b573446`,
`this=010d0cdc vtable=006f3d30 slot1=e8404e8d` (twice).  The "vtable" is a
*code pointer* and "slot1" is code bytes, i.e. the entry object is pre-init:
`0xa4bad0` reads `ecx` into `esi` and then calls `[[esi]+4]`, which is only
meaningful after the object installs its real table (inside the `0x6ebc10` call
or a later iteration).  So the entry probe cannot distinguish the platforms,
and `0x699960` (if it ever runs) is downstream of that call - a probe belongs at
`0xa4bb00`, after `0x6ebc10`.

Important profile difference: the host run that showed `enter 00699960 from=
00a4bb02` used the loose trim tree (`E:\harness_fast2`), while the device runs
the full BSA tree (`E:\azahar_sd\Skyrim`, 249 MB master + archives).  The
agent's host run with a different gen (`cell_fcd3`) drew 6,357 primitives at
frame 2,100 - i.e. host rendering depends on the profile/tree, another reason
the two sides must be compared on the same tree.

### Same-tree comparison: host runs the pool init, device blocks before it (20:3x)

Host on the **same BSA tree** (`-Root E:\azahar_sd\Skyrim`): `0x699960`,
`0x699100` and `release h=504` all happen at t=127 ms, in this order:

```text
00f500f0 (intro)              t=12.7 ms
00649820 from=0069db92        (sub-init, returns in ~1 ms)
00690f90 from=0069dcd5
008e1950 from=0069dcda
00691410 from=0069dd79        (spawns the init task -> release h=504, thread 9)
```

The device enters `00649820 from=0069db92` (t=482.6 ms) and never enters
`0078a0a0` - the instruction right after that call returns - nor `00690f90`,
`008e1950`, `00691410`.  So on the device **main is stuck inside `0x649820`**,
the sub-init that on the host completes in about a millisecond.
`0x649820` calls a dozen managers (`0x644e50`, `0x6470d0`, `0x64b720`,
`0x64b640`, `0x64f0c0`, `0xbbaa90`, `0x64e9d0`, `0xba7b40`, `0xbbedc0`,
`0xbbb1d0`, `0x649520`, `0x648f20`, `0x648f70`); those entries were added to the
trace (`d035c9c`) to name the one that blocks.

Host profile caveat: the same BSA tree run through `tools/fast_slice.ps1`
(different gen, no `N3DS_SYNC_TIMEOUT_MS`) **also** stalled after `00644e50`
for the whole 120 s window, while the `run_cell_probe_devlike.ps1` run (which
sets `N3DS_SYNC_TIMEOUT_MS=50`) passed `0x649820` and reached the pool init.
That points at the missed-wakeup workaround again: the host may only pass this
init because of the 50 ms cap, and the device (cap removed) blocks there.  A
host run on the same tree **without** the cap is the discriminating test; if it
blocks at `0x649820` too, the device stall is the same scheduler issue and the
remaining work is a workaround that does not break the pool start (the plain
50 ms cap made the pool starter exit prematurely, `dec01k`).

Correction (no-cap host run): it is **not** a stall at all.  The same sub-init
takes a very long time and then returns:

```text
with cap:     00649820 t=13.989 ms -> 0078a0a0 t=127.179 ms   (~113 s)
without cap:  00649820 t=18.520 ms -> 0078a0a0 t=185.286 ms   (~167 s)
```

So `0x649820`/`0x644e50` alone costs 2-3 minutes on the host; at the device's
~16x rate that is ~30-45 minutes, and every device window so far (700 s) ended
before it finished.  The device is **not stuck** there; the run was too short.
A 3600 s device run is the next measurement.  (The 2-3 minute host cost for this
single init is itself the dominant startup delay and a separate target.)

What that host time consists of: during the `0x649820` window the engine
presents the loading screen and advances `Present frame` 1 -> 600 (~3.6 fps),
with only ~157 log lines (39 `[io]` 64 KiB reads, 78 d3d9 lines, a few
`[cellprobe]`/`[menupresent]`).  So the cost is guest execution while a worker
loads, not host-call latency; the BSA overlays themselves are parsed once per
archive (`ov_archive_open` caches `state`).

### Device passes the slow init in the 3600 s run (21:3x)

The 1-hour run got through it and reached the pool init:

```text
enter 0078a0a0 from=0069db97     (return from 0x649820)
enter 00691410 from=0069dd79     (spawn init task)
enter 00699960 from=00a4bb02
enter 00699100 from=00699974
[sync] release h=504 count=1 thread=9 caller=00a59851
```

So the BSTaskManager pool finally receives its first task on the device.
Progress markers at that point: `[cellprobe] holder=541d4a10` (player holder
created; earlier it was 0), `cell=0 ws=0 singleton=0 view=0 inload=1`,
`Present frame=191000 draws=0 tries=0`, and `Interface/LoadingMenu.swf` plus
`Interface/KinectMenu.swf` loaded.  The run was still loading when sampled; the
slow init alone accounted for tens of minutes of device wall time.

Caveat: `[menu] t=` is `unsigned long` milliseconds since the first trace; it
was observed at 4.7 s / 5.6 s late in a ~50-minute run, so the tracer base is
reset at some re-init - use the event order and the counters, not `t=`, across
re-inits.

### 3600 s result: 4232 s inside the init, then a guest OOM (21:4x)

The full callee order and the measured cost:

```text
00649820  t=506.859 s
00644e50  t=506.863 s
006470d0  t=3676.320 s
0064b720/0064b640/0064f0c0/00bbaa90/0064e9d0/00ba7b40/00bbedc0/
00bbb1d0/00649520/00648f20/00648f70   t=4688.69..4738.94 s
0078a0a0  t=4738.945 s          <- returns from 0x649820
00690f90  t=4746.219 s
008e1950  t=5641.559 s
00691410  t=5641.584 s          -> spawns the task
00699960  t=5641.657 s
00699100  t=5641.658 s
release h=504 count=1 thread=9 caller=00a59851
```

`0x649820` costs 4232.086 s (~70 min) on the device; the host no-cap cost is
166.766 s, so the device is ~25.4x slower there (37x with the capped host run).
`release h=505` stays 0.

Then the run dies on guest memory:

```text
[guest] backing nomem: calloc used=41737323 limit=96468992 … page=4194304 swap=182
Guest fault at 004b6560: guest memory backing failed: out of memory
[thread] id=9 start=00a4b4a0 terminated without returning (Guest fault …)
```

The `slab_backed/base` fields are garbage (`base=0`, `page=4194304`), so the
faulting slab pointer is suspicious, but the immediate cause is a failed 4 KiB
`calloc` - host heap exhaustion again, now after ~35.6 MiB of I/O and 304,400
presented frames (`draws=0`, `holder=541d4a10`, `cell=0 inload=1`).

Next device profile to try: lower `N3DS_GUEST_TARGET_MB` (12) and raise
`N3DS_SWAP_BUDGET_MB` (32) so more guest pages are compressed instead of
resident; also worth checking whether the `base=0/page=4194304` slab is a real
bug in the page-back path (s invalid) rather than plain heap pressure.

### Native CRT fast paths: only a partial win (22:2x)

The PC histogram of the slow init is dominated by CRT pages (`0xf52200` 37-44M
blocks, `0xf52400` 36M, `0xf52e00` 22M) plus `0xa51c00` (43M).  Disassembly:
`0xf52240` = `memset`, `0xf52e30` = `memcpy`, `0xf520f0` = `strchr`.

A dispatcher fast path (`n3ds_rt_dispatch`) now executes `memset`/`memcpy`
natively with exact cdecl effects (`eax=dst`, `esp+=4`) and a strict guard:
only on a real `call` site (checked via `n3ds_rt_last_from`), never on a tail
`jmp`.  The first version lacked that check and unwound a frame too many - the
engine left the normal path and spun in `0xc68400` (413M blocks); after the fix
the normal path is restored (`0x649820` at t=12.4 ms, `0x78a0a0`, `release
h=504` all present).

Measured limitation: the fast path fires (logged `[fastcrt] memset n=128 …`)
but the histogram stays dominated by the same pages, because the bulk of these
calls execute through the **AOT/container inline call cache**, which never
enters `n3ds_rt_dispatch`.  To affect that traffic the hook has to sit at the
call site/AOT level (or the container must call a host thunk), not at the
function entry.

### Minimal menu tree test: missing LoadingMenu.swf stalls before Present (23:0x)

Built `E:\harness_menu_min` (loose `Data/Interface` 191 files/2.3 MB + the
7,324,358 B trim master + Documents/LocalAppData + `ir` junction) and ran the
host menu path on it.  Result: **no `Present` line at all** in 180 s,
`0x649820`/`0x69960`/`release h=504` all absent; the six pool workers sit on
`h=505`; the log shows `bsa-overlay skip 'Skyrim - Interface.bsa'` and the
interface files it did read (`controls\pc\*.txt`, `RendererInfo.txt`).

Cause: the loose `Interface` copy does **not** contain `LoadingMenu.swf` (it
lives inside `Skyrim - Interface.bsa` in the full tree), so the engine never
builds the loading screen and never presents.  A minimal menu package therefore
needs the menu SWFs extracted from the archive (at least `LoadingMenu.swf`,
`fonts_en.swf`, `MessageBox.swf`), not just the loose sample files.

Correction to that last point: `IR_OP_CALL` always goes through `dispatch()`,and the measured effect is real - the same init dropped from **167 s to 104 s**
(`00649820 t=11.7 ms -> 0078a0a0 t=115.3 ms`) with the guarded fast path.  The
remaining hot pages are not CRT: `0xa51c00` (43M blocks, a hash/string lookup
helper), `0x8c0600`, `0xa43e00`, `0xa50a00`, `0xa3ce00` - the next optimization
target.

### Runtime fix: a thread body returning to -1 now exits the thread (18:5x)

`n3ds_rt_dispatch()` was executing `0xffffffff` as guest code.  The clean-room
thread stub uses -1 as the fake return address, so a returning thread body was
left running at -1 with a consumed stack (the source of the `from=00000002`
menu entries).  `236d10c` unwinds the thread through the `ExitThread` path
(`n3ds_lift_exit(0)`, guarded by `n3ds_lift_exit_available()`), and `36a469f`
adds a bounded log line `[thread] guest thread body returned to -1; exiting the
thread`.  `thread`, `sync` and `d3d9_texture_bind` tests pass.  `dec01q` tests
the device effect.

Host ordering with the same trace points (measured): `0x69d1d0` at 1.9 s,
`0xb9f760` 22.7 s, `0xf500f0` 27.11 s, **`0x699100` 27.19 s** (called from
`0x699974`), and the pool post follows immediately (`release h=504` once).
Device ordering: `0x69d1d0` 24.3 s, `0xb9f760` 308.9 s, `0xf500f0` 469.9 s,
`0x699100` never within 700 s.  So between the intro spawn and the pool-post
function the device diverges from the host; `0x699530` (the function whose call
site at `0x699974` enters `0x699100`) was added to the trace to see how far the
device gets.

### Device: rectangle depth clears were refused every frame (16:2x)

The device console showed an endless stream of

```text
[d3d9] Clear: rectangle depth/stencil clear requires a scissored depth/stencil clear;
       this backend does not provide a scissored depth/stencil clear
```

`d9_clear_rects()` required `ops.depth_clear_rect`, which the PICA backend does
not implement, so every engine depth clear with an explicit rectangle list was
refused - and logged (an SD write each time).

Fixed:

* a single rectangle that clips to the whole surface now takes the plain
  full-surface depth clear (identical pixels); a smaller rectangle keeps the
  named refusal; the colour path does the same via `ops.target_clear`;
* `Clear` joined the per-method diagnostic cap (64 lines).

New regression case in `tests/d3d9_clear_rect_smoke.c`: a backend with
`depth_clear_rect == NULL` accepts the full-surface rectangle (and performs one
full depth clear) and refuses a half-surface one.

### Renderer: the phase gate refused work real D3D9 accepts (16:2x)

Measured on the host cell path with the shader-skip probe off:

* `DrawIndexedPrimitive: no device or the draw is outside BeginScene/EndScene`
  - the engine issues about **2 draws per frame outside** Begin/EndScene;
* `SetPixelShaderConstantF: cannot set pixel-shader constants after EndScene`
  **722,102** times and 400k+ vertex-constant refusals in one run.

Real D3D9 accepts both.  `TESV_D3D9_LATE_STATE=1` now (a) accepts shader
constants in any phase and (b) opens an implicit scene for draws outside one,
closing it at Present.  Measured effect on the same run: `outside BeginScene`
dropped to 5 lines and `after EndScene` to 0, the log fell from ~50-120 MB to
11 MB, while `draws` stayed at 1/frame and `refused` at ~2/frame - the
remaining refusals are capability gaps, not phase errors:

* `pixel plan ui.ps.…: pass 0 texture stage 0 is not bound`
* `indexed draw exceeds the expanded 4,096-vertex limit; a 16-bit menu-indexed backend is required`
* `menu TEV plan requires per-vertex COLOR0; the declaration has no color`

On the device the switch is on by default; on the host it stays opt-in so the
existing phase-refusal tests keep their contract.

### Host menu path renders, but never reads MainMenuCell (17:0x)

Menu path on `E:\harness_menu_trim` (trim master that **contains**
`MainMenuCell`, body at 1,623,845), device-like profile
(`TESV_D3D9_BUDGET_MB=32`, `N3DS_TARGET_VRAM_LIMIT=4352K`, shader-skip off) and
`TESV_D3D9_LATE_STATE=1`, `TESV_READ_WATCH` on that record:

* the four ESM open attempts resolve (`rc=0`), but **0** `.esm` mappings, **0**
  page-fill reads and therefore **0** hits on the `MainMenuCell` body;
* `[cellprobe] frame=537/1000`: `holder=541db5e0 cell=00000000 ws=00000000
  grid=547b2c10 singleton=41e9c850 view=424ae410 inload=0`;
* rendering works in this profile: `Present frame=1000 draws=1928 refused=1999
  tries=3927` and **no** `outside BeginScene` / `after EndScene` refusals with
  late-state on;
* `[menu] enter 00876f60` appears once at `t=42.8 s` with `mode=2/2 inload=1
  singleton=0` - that is the StartMenu object being created during loading, not
  the menu frame.

So the menu shortcut renders UI but has no world data: it never loads
`Skyrim.esm`, which is why `cell` stays 0 and `MainMenuCell` can never appear
in this path.  The menu-with-cell goal requires the normal start-up path (the
one that loads the master, as the `sStartingCell` runs do) to reach the menu.

### Device milestone: with swap eviction the engine reaches Present (16:1x)

With the swap keys finally effective (`dec01f`, cfg IR 8 MiB,
`N3DS_GUEST_TARGET_MB=16`, `N3DS_SWAP_BUDGET_MB=24`):

* `[swap] enabled: compressed_budget=24 MiB resident_target=16 MiB` (the
  control line that proves the cfg is applied);
* the previous early-flush and guest-backing faults **do not occur**;
* the engine enters a Present loop: `[d3d9] Present: frame=21600 draws=0
  refused=0 tries=0 rc=0x0`, `io≈26.7 MiB`, no fault;
* `[cellprobe] frame=21500 holder=00000000 cell=00000000 ws=00000000
  singleton=00000000 view=00000000 inload=1`: still loading, player holder not
  created, no world;
* the last movies are `Interface/fonts_en.swf` and `Interface/LoadingMenu.swf`.

`draws=0 refused=0 tries=0` means the engine issues **no draw at all** - not
that draws are refused.  So this run proves the device can present frames with
the new memory profile, but it is still the loading screen with no renderer
work, not the main menu.

### Device bug found: the swap cfg keys were ignored (16:0x)

The first target-16/12 runs changed nothing because the cfg keys never
reached the swap: the log showed `[cfg] N3DS_GUEST_TARGET_MB=12` next to
`[swap] enabled: compressed_budget=32 MiB resident_target=32 MiB`.  Root
cause: on the device `N3DS_SWAP` is unset, so `guest_swap_configure()`
returned "not requested" **before** parsing the two keys, and `swap_start()`
fell back to a hard-coded 32/32.

Fixed in `d7867d2`: `guest_swap_configure_ex(m, default_on)` treats an unset
`N3DS_SWAP` as enabled on the device and still parses
`N3DS_SWAP_BUDGET_MB`/`N3DS_GUEST_TARGET_MB`; `tests/guest_swap_smoke.c` now
asserts 16 MiB budget / 24 MiB target from the keys with `N3DS_SWAP` unset
(the host `guest_swap_configure()` still returns "not requested").  A rebuild
(`dec01f`) is required, because the installed title predates the fix.

### Device: the loose tree starves in directory enumeration (15:0x)

Measured on the `dec01b` run (fast loose tree, both flags, IR 8 MiB) from
`sdmc:/Skyrim_N3DS_wd.log` and `Skyrim_N3DS_stderr.log`:

* beats for over two hours: `io=0.0MiB frames=0 draws=0 tries=0`,
  `inside=kernel32.dll!FindNextFileA@ff00012c` (and `FindFirstFileA@ff000128`),
  guest block count 187M and rising, `host=7.8M ms`;
* `[slow] host call kernel32.dll!FindNextFileA (ff00012c) blocked 615..1267 ms`
  - about **one second per directory entry**;
* the loose tree's largest directories are 6,120 files
  (`textures/terrain/tamriel`, `dlc2solstheimworld`) and 3,060
  (`meshes/terrain/tamriel`), measured on `E:\Skyrim_N3DS_fast_sd\Skyrim\Data`.

The device enumerator is `opendir/readdir + stat` per entry, so thousands of
entries cost hours before the first file byte is read.  This is not a
renderer/IR result: no draw, no frame, no read.  The loose tree was a host
convenience; the BSA tree avoids it (the engine reads archive indexes).  The
device run was switched to the full BSA tree with the same CIA, flags and
IR value.

### Host: which call retains the long-lived textures (15:0x)

Probe counters at the 2,048-target/budget wall (747 live render-target
textures):

* `GetSurfaceLevel(RT)=747` - exactly one surface view per render-target
  texture;
* `GetContainer(TEX)=0`, `GetTexture=0`, `GetDepthStencil=0`;
* `GetRenderTarget=1600` (retains the current surface, not the texture).

The measured holders were still: bound sampler slots 0, live state blocks 0,
view parents 576.  A per-site reference bitmask probe was added to name the
remaining reference; result pending.

Result of the bitmask probe (same 2,048 run): per-site retain totals were
`view=766 bind=13696 qi=747 addref=1227 gettex=0 stateblock=0 container=0
other=0`, and **every one of the 569 textures at refcount 3 had the mask
`view + QueryInterface + AddRef`**.  `QueryInterface` was called exactly 747
times - once per render-target texture - and `AddRef` 1,227 times.  So the
engine takes a QueryInterface reference and an AddRef reference on each
render-target texture during the load and does not release them while the
loading screen is still active; the surface view is the third reference.  That
is consistent with an engine wrapper that holds both the texture and base
texture interfaces for the duration of the load, not with a leak in one of our
Get* returns.  Whether those references are dropped when the loading screen
finishes cannot be observed until the load completes.

Counter-test with `TESV_D3D9_QI_WEAK=1` (QueryInterface does not AddRef;
measurement-only, default off): `qi=0`, the textures settle at refcount **2**
(`view + AddRef`, 571 of them) and the live target count stays at 569, so the
QueryInterface reference is not the keeper - the engine's own `AddRef` is.
Releases reaching zero rose from 242 to 420, but the render-target growth
continued.  The switch stays as an opt-in diagnostic only.

### Host device-profile run: no Present after half an hour (16:0x)

With the device values (`TESV_D3D9_BUDGET_MB=32`, `N3DS_TARGET_VRAM_LIMIT=4352K`,
shader-skip probe off) the cell path ran for ~28 minutes:

* `Guest fault` 0, `render-target table exhausted` 0 (the target table is not
  the wall in this profile);
* ~45,000 `CreateTexture: budget trim … no rehydratable candidates` refusals
  (the engine's `NiRenderedTexture` creations, tolerated);
* `[menu]` traces stop at host `t=44.9 s`, `prog=86`; `frames=0` - **Present
  was never called**, so the loading screen is not rendering at all;
* the last non-budget lines are `[sync] set/release` traffic from threads
  1/9/13/14 (including `release h=536 REFUSED ... max=1` and wakes on
  `h=52d/535`).

So the cell load is not merely slow: the engine never reaches a Present, and
it keeps asking for rendered textures.  This profile's log grows by ~4 MB/min,
which is why the per-method diagnostic cap was added for the device.

### Measurement hygiene: the cell runner had the shader-skip probe ON (15:5x)

`E:\Skyrim_N3DS_build\run_cell_probe_big.ps1` (used for every host cell run so
far) sets `TESV_D3D9_SHADER_SKIP_PROBE=1`.  That probe refuses any draw whose
shader has no executable code, so those runs can say nothing about rendering:
`draws/refused` there is the probe, not the renderer (the same mistake the
menu runs already documented).  A device-like runner
(`run_cell_probe_devlike.ps1`) now uses the device values:
`TESV_D3D9_SHADER_SKIP_PROBE=0`, `TESV_D3D9_BUDGET_MB=32`,
`N3DS_TARGET_VRAM_LIMIT=4352K`.  Any earlier cell-run draw figure must be read
as "with the skip probe on".

### Who creates the render-target textures: Gamebryo rendered textures (15:4x)

A per-call-site histogram (`[rt-site]`) shows **one** caller for every
`CreateTexture(D3DUSAGE_RENDERTARGET)`:

* return address `0x00ceca5e`, the call after `call [eax+0x5c]` in the helper
  whose failure path logs the string at VA `0x115a390`:
  **`NiDX9RenderedTextureData::CreateSurf> Failed CreateImageSurface - %s`**;
* first calls: 1024x1024, `levels=1`, `pool=0`, format `0x6f` (R16F) and
  `0x15` (A8R8G8B8).

So these are Gamebryo `NiRenderedTexture` objects from loaded NIFs, not a
renderer/pool probe.  The failure path only logs the message and returns 0
(non-fatal), so the later table/budget refusals are tolerated by the engine;
they are a symptom of loading many NIFs, not proof of the loading stall.
This also means the device's small VRAM budget will simply refuse them and log,
which is the engine's normal path.

### Reference counts at the 512-target wall (measured)

At the first refusals the COM layer held:

* 540 live TEXTURE objects, 505 of them render-target textures;
* 395 live surface views; 150 textures at refcount 1, 2 at refcount 2, and
  **388 at refcount 3** (no object above 3);
* holders counted directly: bound sampler slots 0, live state blocks 0,
  surface-view parents 395.

So each long-lived render-target texture is kept by a **surface view** (one
extra reference) plus one more reference that is neither a bound slot nor a
state block.  The guest did issue 981 texture releases, but only 242 ever
reached refcount zero, and the engine keeps creating a new render-target
texture at a steady rate.  Whether the extra reference is the engine's own
(surface/container handle) or ours is the open question; the next run raises
`MAX_TARGETS` to 2048 to see whether the live count plateaus (engine needs a
legitimate pool) or grows without bound (a leak on our side).

Result (`MAX_TARGETS=2048`, 700 s window): no table exhaustion, but the live
count does **not** plateau - it reaches **747 render-target textures / 782 live
textures** and then hits the host device budget instead
(`budget trim: ... used 419,287,166/419,430,400 ... no rehydratable candidates
remain`, 21,737 refusals), plus
`sampleable texture table exhausted (1024 entries)` 528 times.  The run still
stops at the same loading point (host `t~41 s`, `prog=86`).  So the engine asks
for render-target textures without bound in this phase; a larger table only
moves the wall to the next resource.  This looks like a reference we never
release, not a legitimate pool.

That pattern is a **VRAM probe** hypothesis: a real D3D9 title sizes its
render-target pool by creating targets until the device refuses.  On the host
the null backend has
400 MiB and `N3DS_TARGET_VRAM_LIMIT` unset, so every probe "succeeds" and its
texture object is leaked by the probe loop; on the device the 4.25 MiB target
budget refuses at ~17 targets, which is the behaviour the engine expects.  The
next host run therefore repeats the cell path with the device's
`N3DS_TARGET_VRAM_LIMIT=4352K` (one variable) to test that reading.

### Menu path: the master path is now resolvable, loading not yet observed

`path_for()` rejected any absolute path whose drive letter was not the
`C:\Skyrim`/`F:\Skyrim` virtual root, so the normal start-up path's
`<root>\DATA\Skyrim.esm` never resolved.  Absolute paths that are inside the
configured sandbox root are now accepted (resolved relative to it; `..` and
paths outside the root stay rejected; `win32_save_paths` covers both).

Measured on `E:\harness_menu_full` (full master, 500 s wall): the ESM open
attempts now resolve (`E:\harness_menu_full\DATA\Skyrim.esm` -> path rc=0,
4 attempts including the virtual-root alias), but no `.esm` mapping was created
and the `MainMenuCell` body watch (offset 51,080,763) saw **0** reads in that
window.  The run also stopped being a pure GFx menu: it sat in loader activity
(`inload=1`, `mode=2/2`) at host `t~57 s` when the window ended, so the full
master load needs a much longer window before any conclusion.

### Host cell path: which numbers are host time, not guest time

`[menu] t=` in the trace is host elapsed milliseconds since the first menu
trace, not guest time.  Earlier notes that read it as guest time (for example
"deadlock at guest t=57.2 s") are corrected above.

### Host cell-side facts (2026-12-01 13:2x)

* Cell path (`sStartingCell`): the engine opens the master through the virtual
  path `C:\Skyrim\DATA\Skyrim.esm` -> `E:\harness_fast2/DATA/Skyrim.esm`
  (`rc=0`); the absolute host path is rejected first, then retried virtually.
  No `.esm` mapping was created in the observed window and the `REFR
  0x00013419` body watch saw 0 reads before the loading screen stalled
  (`t~47 s`, `prog=86`).
* Longer cell window (1500 s wall) shows **no further menu-trace calls** past
  host `t=46.7 s` (`prog=86`, `inload=0`, `singleton=0`); the `[menu] t=` field
  is host elapsed time since the first menu trace, not guest time.  The sync
  log keeps showing `[sync] set/release` traffic from threads 1/9/13/14 until
  the end - so this is **not a silent deadlock**.  Right after the last menu
  trace the log fills with
  `[d3d9] CreateTexture: render-target table exhausted (128 entries)`
  (58,841 occurrences in the 1500 s window, no other d3d9 error at that rate).
  That is the only visible guest-visible failure in the stall window and is
  now being instrumented with a create/destroy trace (`N3DS_RT_TRACE=1`).
* Menu path (no `sStartingCell`): the master is **not opened/read/mapped** at
  all; the menu (singleton/view nonzero) is GFx-only and its current cell via
  the player holder is 0.  With the shader-skip probe off the host menu draws
  437k primitives, so the renderer works; there is simply no world data in
  this path.

### Review fixes (2026-12-01 12:xx): scheduler semantics and compressed references

External review of `27c3e89..c004b7fa` found two defects that made earlier
conclusions unreliable; both are fixed and covered:

* **Scheduler:** `idle_until_deadline()` had an unconditional
  `if (best - now > 250) return 0;`, which could declare a deadlock while a
  healthy worker was sleeping toward a later timer.  Reverted: a far finite
  deadline is waited for again (the virtual clock still jumps to it when
  enabled).  Regression: `tests/win32_thread_smoke.c` case 7 creates a worker
  that sleeps 300 ms and only then signals an auto-reset event; main waits
  `INFINITE` and must wake with `WAIT_OBJECT_0`.  `-Only thread,sync` passes.
  Consequence: the earlier `t=41.4 s` "deadlock recovery" result is withdrawn -
  the run may simply have been waiting on a far timer or a blocking host I/O;
  only the 50 ms cap (`N3DS_SYNC_TIMEOUT_MS`) ever forced progress.
* **Parsers:** `esm_trim.py` parsed `REFR/ACHR/ACRE` bodies as raw bytes even
  when the record carried the compressed flag `0x40000` (zlib + u32 size),
  silently losing `NAME`/`XTEL`.  It now uses one `record_body()` helper for
  CELL and placed references.  New `tools/esm_trim_compressed_check.py` builds
  a synthetic compressed REFR and cross-checks `cell_pack.Plugin.body()` versus
  `esm_trim.record_body()` plus a real-plugin scan; it passes.  Measured: the
  vanilla `Skyrim.esm` and the three DLC masters contain **0 compressed
  REFR/ACHR/ACRE** records (only CELL records are compressed), so this fix does
  not change the current trim output; the re-trim produced 7,324,228 B (the
  older 7,324,750 B artifact came from an earlier tool/config revision).
* Methodology note (adopted): a single experiment should change data or
  runtime, not both, and success must be defined before the run.  The next
  architectural A/B is one door reference: `REFR 0x00013419` with base
  `0x00029cb0` and destination `0x00013424`, full master and identical assets,
  comparing the engine's resolved base/destination for loose versus prepared
  data.

The long-standing `Guest fault at 00000000` after `gate s0` is solved to the
next layer.  Measured chain on the host trimmed-master + loose-data path:

* `0xce45d0` is not a file-stream reader.  Its "block" is a D3D9 buffer
  descriptor: engine `0xceecb0` (renderer vtable `0x0115abd4` slot `+0x10`)
  computes `size = file->array[0] * stride` and calls
  `IDirect3DDevice9::CreateVertexBuffer(len, usage=8, fvf=[file+0xc],
  pool=1, &out, 0)`; the result is stored at descriptor `+8`, size at `+0x14`.
  `0xce45d0` then calls `0xceb2c0`, which is
  `IDirect3DVertexBuffer9::Lock` (vtable slot `+0x2c`).  A NULL `out` makes
  `Lock` fault at 0.  The earlier "NiTriShapeData RTTI type confusion" reading
  was a misparse; `0x01118c0c` is the renderer's buffer-factory vtable.
* Root cause 1: the bridge's vertex/index buffer table was **32 slots**
  (`MAX_BUFFERS=32` in `source/d3d9_core.c`).  The cell load keeps far more
  than 32 buffers alive because COM releases are deferred to `Present`, so
  `create_buffer()` returned `D9_MEMORY` and the guest locked a NULL buffer.
  Fixed: `MAX_BUFFERS=1024`.
* Root cause 2: `create_vb`/`create_ib` (`source/d3d9_com.c`) and
  `create_buffer()` (`source/d3d9_core.c`) refused to run inside
  `BeginScene/EndScene`.  D3D9 permits resource creation there (the engine
  streams cell geometry mid-frame); both guards removed (same rule the
  texture path already documented).
* After those two fixes the 0-fault moves past `HUDMenu.gfx` and several more
  buffers (`len=432/792/3204/2232`).  Next gate is the device budget:
  `[buf] used=96468656 limit=96468992 bytes=700 scene=0` with
  `TESV_D3D9_BUDGET_MB=92` (the probe runner's value).  Host runs for
  diagnosis now use 400 MiB; `MAX_BUFFERS`/budget refusals are logged by a
  rate-limited `[buf]` probe.
* Texture-budget gate fixed (measured 2026-12-01 09:0x): the automatic trim
  only considered cube/volume GPU copies, so the ~260 D3DX MANAGED 2D textures
  of a cell could never be evicted and the 92 MiB create failed at
  `used=96468656 limit=96468992 bytes=700`.  `budget_trim_candidate()` in
  `source/d3d9_core.c` now also walks `MAX_TEXTURES` (same guards: not RT,
  not bound/locked/pinned, guest copy + rehydrate token present).  Re-run of
  the trimmed master on the fast root (`E:\harness_fast2`, same 92 MiB cap):
  **zero `[buf]` budget refusals**, `tex_trims=11`,
  `tex_trim_evictions=52`, `tex_evictions_gpu=52`,
  `guest_used=88213740/96468992`, `tex_gpu` peak `61229312` (was `76812800`).
  `tests/budget_trim_smoke.c` now covers a MANAGED 2D texture (LRU evict +
  rebind rehydrate) and passes.
* MessageBox at the loading screen (still open): a call probe
  (`N3DS_CALL_PROBE`, added to both dispatch tiers) shows
  `0xc92330(type=0x1c) -> 0xc91ba0` returning 0, while earlier layouts
  (4, 0x1a) returned objects.  Substituting the type (`TESV_MSGBOX_TYPE_ALT`,
  0x1c -> 0x1a) only moves the NULL to other layouts (5, 0x15), so the box
  constructor failure is state-dependent, not layout-specific.  The
  `TESV_MSGBOX_GUARD` skip makes the loading screen continue but it then
  measures text on a NULL format (`0xcabafc` -> `0xcb20e7`).  Both patches are
  measurement-only and verify the original bytes before writing.
* Why the box was NULL (measured 2026-12-01 09:3x, block trace + shim log):
  - `CreateTexture: render-target creation failed`: the message-box backdrop RT
    is created **inside EndScene**, and `d9_create_render_texture()` /
    `create_target_sized()` refused `d->scene`.  D3D9 permits resource
    creation there; the guard was removed (the active target is untouched).
  - next: `texture table exhausted (128 entries)` - `MAX_TEXTURES` raised to
    1024 and `D9TEXCACHE_MAX_ENTRIES` to 2048 (`budget_trim`,
    `texcache_limits_core`, `texcache_pinning` tests still pass);
  - next: `COM object table exhausted (2048 objects)` - `MAX_OBJECTS` raised
    to 8192.
  - after those the box object is created; the next NULL is the GFx text
    metrics provider in `0xcb20a0` (`0xcabaf0` returns 0 -> `[eax]` at
    `0xcb20e7`).  A measurement-only fake NULL vtable
    (`N3DS_NULL_VTABLE=1`: map 0..0x4000, `[0]=0x1000`, every slot ->
    image stub `0x5eadd0` = `xor eax,eax; ret`) gets past it.  With it the
    loading screen continues: `[menu] enter 006f3f00 ... mode=1/1 prog=75
    inload=0 phase=1` at guest `t=46.6 s` (run cut at 340 s wall).  No world
    frame is claimed yet; the longer run is in progress.
  - the longer run then **blocks with CPU=0** at host `t=57.2 s` (after
    `prog=75`): thread 1 waits on semaphore `h=536` (`caller` return
    `0x6f3f53` = `WaitForSingleObject` at `0x6f3f51`) and worker 9 waits on
    event `h=52b` (`0xa59095` = wait at `0xa5908f`).  A second 1800 s run
    deadlocks even earlier, at host `t=42.872 s`, `mode=2/2 inload=1`, before the
    message box; the engine never polls input there, so the periodic-Enter
    test could not fire.  In the early run `[sync] release h=536` never
    appears at all (in the later one it appears once, from thread 9 at
    `0xa4e2ee`).  Both stalls have all guest threads blocked and CPU=0.
    This is consistent with a **worker-pool lost wakeup / job-event
    mismatch** in the loading path, not with a modal dialog (that hypothesis
    was tested and is not supported by the earlier stall).
  - diagnostic: `N3DS_SYNC_TIMEOUT_MS=<n>` caps `INFINITE` waits so a missed
    wakeup becomes a `WAIT_TIMEOUT` the engine can re-check.  With 1000 ms the
    trimmed+fast run **gets past both stalls**: it reaches host `t=57.2 s`,
    creates `Interface/MessageBox.swf` at host `t=57.45 s`, then faults at
    `0xbf800090` (`last_call=0xcabaf0`, `ir_ip=0xcabafc`): the GFx text-metrics
    accessor returned `0xbf800060` (a float-bit pointer, `-1.0f` family) from
    `[ecx+4]` and `0xcb20a0` dereferenced `+0x30`.  So the wait cap converts
    the deadlock into real forward progress.
  - `TESV_TEXT_METRICS_ZERO=1` (measurement-only, verifies the 13-byte
    `0xcabaf0` prologue) forces that accessor to `xor eax,eax; ret`, making all
    text metrics zero so the layout does not dereference a garbage handle.
    Measured: the patch does **not** take effect on this path - the fault line
    still reports `last_call=0xcabaf0 ir_ip=0xcabaf0 irc_block=0xcb20b7`, because
    the function is executed from the **predecoded IR container**, not from
    guest memory.  The fault moves to `0xbf80008c` (`[ecx+4]` holds
    `0xbf80005c`, a float-bit pointer).  So guest-code patches only affect
    AOT/freshly decoded code, not container-owned blocks.
  - next measurement: `N3DS_IRC_ENABLE=0` disables the container, forcing
    decode from patched guest memory (the metrics stub and the force-menu
    patches then apply).  Measured: it is **not usable** - the run fails at
    0.1 s with `Guest fault at 01016d70: unknown indirect function`, so the
    slice build depends on container preentries for normal dispatch.
    Guest-code measurement patches therefore cannot reach
    container-owned blocks; a real fix has to be in the data/Gfx path, not in
    a guest-code stub.
  - `TESV_GFX_TEXT_GUARD=1` implements the same accessor as a **host
    stand-in inside `n3ds_rt_dispatch`** (which both tiers consult, including
    the container's calls).  It preserves the guest semantics for real
    pointers (`tag[+1] != 0` -> `[val+0x30]`), returns the payload for value
    tags, and substitutes a fake provider for a pointer payload outside the
    mapped range (`0x10000000..0x7fffffff`); it then pops the return address
    because the guest accessor ends in `ret`.
  - measured limitation: the host stand-in **never fired** for the failing
    call.  The container executes `0xcac1da -> 0xcb20a0 -> 0xcabaf0` with its
    own internal call dispatch, which does not consult `n3ds_rt_dispatch`;
    only calls that cross tier boundaries (AOT <-> container, guest <-> host)
    reach the hook.  So a GFx fix cannot be delivered as a dispatch hook.
  - because the engine writes `-1.0f`-family floats where the text path
    expects a provider and dereferences `+0x30`, the null-vtable page setup
    now also maps **0xbf800000..0xbf801000** and fills every word with the
    fake provider pointer `0x3000` (whose vtable `0x3100` is the image
    `xor eax,eax; ret` stub).  Measured: the layout then **calls address
    0x3000 directly** (`Guest fault at 00003000: unknown indirect function`),
    so both dispatch tiers now also treat `0x3000`/`0x3100` as a no-op that
    returns 0 and pops the return address.  This is the last
    container-independent way to keep the layout alive; a real GFx fix still
    needs the provider created correctly.
  - milestone (measured): with `N3DS_NULL_VTABLE` + fake provider page + 1 s
    wait cap the run is **fault-free** for 900 s wall: `Present: frame=600`,
    `draws=0 refused=1787` (the runner's shader-skip probe refuses every draw),
    loading screen oscillates `prog=77..86 inload=0`, guest `t=53.7 s`, zero
    `Guest fault`.  The 1 s wait cap costs a large slowdown (~17x wall:guest);
    a 50 ms cap is being measured next so the same path can run long enough
    to finish the load.
  - 50 ms cap measure: still **zero faults**, `Present` continues, but the
    loading screen oscillates `prog=77..86 inload=0` and the run only reaches
    guest `t=55.4 s` in the wall window (host CPU ~25%: the emulator is waiting,
    not computing).  This is consistent with the message box being modal and
    the loading screen waiting for a key.  A run with the periodic synthetic
    Enter (`TESV_AUTO_ENTER_MS=20000`, `TESV_AUTO_ENTER_EVERY_MS=8000`) plus
    the 50 ms wait cap is testing that hypothesis; the `[input] auto Enter`
    lines prove the injection reaches the game's DirectInput path.
  - Enter-test result (measured): the periodic Enter fired (222 `[input]`
    lines), and the run then faults at `0x1072aae1` (one byte past the mapped
    image end, `0x106a31a`) on worker 9: `last_call=0xff06001c`,
    `irc_fn=0x00a6b110`, `ir_ip=0x00a6995b`.  So dismissing the box reaches a
    callback/function pointer that lies just outside the image - a new layer
    (dialog OK action), not the text layout.
  - performance measurement: with the 1 s wait cap the engine presents at
    ~1.5 s/frame (frame=600 in 900 s wall); the 50 ms cap is still slow
    because every `INFINITE` wait is polled.  The cap is a diagnostic
    workaround; a real deadlock recovery (only when no thread is runnable)
    is required before any device run can be timed.
  - scheduler fix (measured next): `idle_until_deadline()` now returns 0 when
    no guest thread is runnable and the earliest timer is more than 250 ms
    away, and `N3DS_SYNC_DEADLOCK_RECOVER=1` turns the resulting "all guest
    threads blocked" into a **single `WAIT_TIMEOUT` for the current waiter**
    instead of aborting.  This breaks the cycle once, without polling every
    wait; a run with it (no `N3DS_SYNC_TIMEOUT_MS`) is in progress.
  - measured result of that scheduler fix: it does **not** unstick the stall.
    The run freezes at guest `t=41.4 s` (log stops, zero faults, 500 `Present`
    frames before it), so the stall is not the `block_current` deadlock path
    or the main-thread hand-off; it is most likely a blocking host I/O call
    (ReadFile) or a wait that never enters the scheduler.  The 50 ms cap stays
    the only workaround that keeps the run moving, at a large speed cost.
  - `TESV_AUTO_ENTER_MS` gained `TESV_AUTO_ENTER_EVERY_MS` (periodic real
    VK_RETURN through `g.down[]`/DirectInput, `source/win32_input.c`) for the
    case where the loading screen does poll input and a dialog must be
    dismissed.
* MESG discriminator (measured 2026-12-01 09:2x): a trim built without the
  MESG signature (`esm_trim.py ... --keep-sig GMST,GLOB,RACE,CLAS,WRLD,QUST`,
  7,270,067 B, 118 nodes) removes the MessageBox fault entirely but reproduces
  the older HUD fault at `0xa0` (`eip=0x71f540`, `ecx=0`,
  `last_block_pc=0x42f138`).  With MESG (7,324,750 B) the HUD passes and the
  loading `MessageBox.swf` is reached.  The box is therefore driven by MESG
  data, and dropping MESG only trades one blocker for the other.
* Next fault (0x98) was **a missing loose mesh**:
  `0x7482e4: or dword [eax+0x98], 0x200000` with `eax=0`, where `eax` is the
  file handle returned by the `GetFile`-style helper `0xaf5820`.  Its lookup
  key is the static string at `0x010aa198`:
  `Actors\Character\_1stPerson\Skeleton.NIF` (the helper prefixes `meshes\`
  from `0x107c2a8`).  That file was absent from the loose set.  Extracting it
  from the Meshes BSA removed the 0x98 fault entirely.
* With the skeleton present the engine reaches the **loading screen** at
  `t~74 s`: it creates `Interface/MessageBox.swf` (the loading/tip box) and
  `0xc92330 -> 0xc91ba0` returns NULL; `0xc8fc90` is then called with
  `ecx=0` and faults at `+0x30`.  A measurement-only null page
  (`N3DS_NULL_PAGE=1` in `source/tesv_slice_main.c`) gets past that instance
  and then dies on a null indirect call, so the NULL object itself is the
  problem, not the `[+0x30]` read.
  A second measurement-only patch (`TESV_MSGBOX_GUARD=1`, same file) rewrites
  the three `0x69b11f/0x69b129/0x69b144` helper calls to `xor eax,eax` so a
  null message box yields 0 instead of a fault; the goal is to see whether the
  cell load then completes to the world.  It verifies the original `E8 rel32`
  bytes and refuses otherwise.
* Loose-data repair (measured): the all-NIF-replacement experiment had
  hard-linked 1,023 `meshes\*.nif` files to one farmhouse door.  All were
  re-extracted from the Meshes BSA.  The loose set was then completed with a
  full `--prefix meshes\` extraction: **42,047/42,050 files, 3,988,512,624 B**
  from 13 archives (~21.5k NIF/DDS/HKX; the three `markarthtemp.txt` entries
  fail with a truncated stream in the retail BSA).  Before that the set had
  ~1,034 NIFs, so every missing mesh was a potential NULL-file crash.
  With the complete set the same trimmed run is far slower: 900 s wall only
  reached guest `t=86.3 s`, still `mode=2/2 inload=1`, no fault (the meshes
  that used to fail instantly now actually parse, so the guest work grew).
  The partial 1k-NIF set remains the fast diagnostic path.
* Update.esm was tested (added to `Plugins.txt`): the MessageBox failure does
  not change, so a missing official master is not the trigger.  It was removed
  again to keep the run reproducible.
* Note: `E:\harness_loose_all`/`_all2`/`_ok` are the **pre-fix** extraction
  (NIFs start with zlib bytes, `clouds.nif` absent) - do not use them.

## Continuation 2026-11-30 (night, later): gate passes, post-gate NULL is a port bug

The INI cache fix (previous section) makes `sStartingCell` resolve from the
file.  Measured on the host cell path:

```
[ini] Get "General" "sStartingCell" -> "RiverwoodSleepingGiantInn" (file "Documents\My Games\Skyrim\Skyrim.INI")
[menu] gate s0=500232cb len=25 "RiverwoodSleepingGiantIn" s1=... len=0 "" s2=... len=0 ""
Guest fault at 00000000: unmapped guest memory
[thread] id=11 start=00a4b4a0 terminated without returning (...)
```

* The gate's editor-ID lookup is **not** the failure: main continues past
  `0x6982c0` into `0x431b00` (`inload=1`), while thread 11 dies.
* The **full 249 MB master reproduces the same fault** (gate at `t=282 s`,
  then the identical thread-11 NULL).  So the trimmed master is *not* the
  cause of this layer.
* Fault detail: block ring ends in `0xc9df30` (a 24-byte bounds-checked array
  accessor) called from `0xce45d0` with `ecx=0x5711bbd0` (container) and
  index `0x573e4001` — a value that looks like a byte offset (0x573e4000 + 1)
  from the archive/stream path, not an array index.  The accessor returns 0
  (`jae`), the caller dereferences `[ebp+0x10]` with `ebp=0`.
* `0xce45d0` calls `0xcec3b0`, compares a `u16` at `[esi+0x18]`, then
  `[ecx+0x34]`/`[ecx+0x98]` virtuals; the bad index arrives as its 4th stack
  argument (`[esp+0x60]`).  This is the archive/BSA read path, not the form
  table.
* Trim experiment: `esm_trim.py --keep-form` was added; `0x7` (Player NPC) is
  real and now kept, `0x14` (PlayerRef) is not in the master (runtime-created).
  Keeping `0x7` is **not** proven: that configuration waited forever on
  semaphore `h=537` in `0x690f90` before the gate, so it is not the shipping
  trim.  The no-player trim is restored at `E:\harness_cell\Data\Skyrim.esm`
  (`skyrim_trim_noplayer.esm` is the same file).
* Startup AOT: a 60 s `N3DS_PC_HIST=1`+`N3DS_PC_RING=1` window (48 buckets,
  443,547,914 block entries) mapped to 281 slice functions; `tools/ir_select.py
  --limit 400 --aot-bytes 2 MiB --force-aot 0x9a4af0,0xa90d10` produced 283
  AOT functions (1.15 MiB projected, `partition: OK`, `lifted 283 rejected 0`)
  in `E:\Skyrim_N3DS_build\cell_top400\gen`.  Note: the histogram needs the
  **PC ring** enabled too, otherwise `guest_pc_ring_note` never runs and the
  dump is empty; `run_host_tests`/`fast_slice` set it, the ad-hoc driver did not.
* Azahar: a 96x8 `.3dsx` from `gen_cell02` boots (SRV/APT calls at t=3.9 s,
  no exception).  A top-400 build (`Skyrim_N3DS_tesv_azcell400.3dsx`,
  4,632,312 B) ran for ~10 min: `[beat] t=2289s`, `frame=79440`,
  `Present: frame=8700 draws=0 refused=17397`, `singleton=0`, IP samples
  `0x7712bf/0x644170/0xba0d2a/0xa4b0f7` — still in the loading path, no world.
  It was stopped to free the CPU for the host diagnostics below.  The device
  beat's 64-bit fields are garbled (`blocks=7.4e17`, `host=1.7e15`) by the known
  `sp8=` 4-byte stack misalignment, so only the 32-bit fields are trustworthy.
* BSA discriminator: with an empty `[Archive]` the gate still resolves and the
  run proceeds further, but faults at `0x000000a0` (after opening
  `Interface/Exported/HUDMenu.gfx` and three `0x4352d0(1)` load calls).  The
  post-gate `0x00000000` fault is therefore specific to the archive/BSA read
  path, not to the cell lookup or the trim.
  `TESV_BSA_OVERLAY=0` reproduces the `0x0` fault, so the shim overlay is not
  the cause; the engine's own archive read is.
* **Loose data is the fastest bypass (measured).**  New
  `tools/bsa_extract.py` (PC side) extracted Interface (191 files), ShadersFX
  (123), the 175 cell NIFs and the two referenced DDS files (491 files,
  36,992,358 B; Interface/Shaders/ShadersFX/NIFs) into
  `E:\harness_loose\Data`.  With that root and an
  empty archive list the gate is reached in **5.8 s** (trimmed master) instead
  of 140 s with BSAs, and in **90 s** with the full master (vs 282 s
  full+BSAs).  So the BSA directory walk dominates the startup, not the cell.
* The trimmed master + loose data then faults at `0xa0` in the UI/GFx layer
  (`HUDMenu.gfx` opens, `saved this` type 2, pc ring `0x71f540/0x42f129`), so
  the trim is missing a form the HUD path needs.  The **full master + loose
  data passes the gate** (`[d3d9] Present: frame=100 draws=0 refused=100`, then
  cell-load `CreateVertexBuffer/CreateIndexBuffer` + VirtualAlloc + sync), but
  a longer run faults at **`0x98`** (t=107 s) with `ecx=0`, `eax=1`, pc ring
  `0xaf5656..0xaf58d1` (GFx) → `0x7482e4`, and a bogus `saved this=18200000`
  (`0x18200000` is a size/flag, not a pointer).  The player-trim + loose run
  reproduces `0x98`, so this is the next layer after the archive path, not a
  missing player.  No world frame is claimed.
* Two independent blockers were named at that point: the engine's **BSA read
  path** (`0x0` at the block-index accessor) and the **loose/UI cell-load path**
  (`0x98`/`0xa0`).  The second one is now explained: `tools/bsa_extract.py`
  ignored the **archive-level 0x4 compression flag** and the **embedded name**
  (Textures.bsa flags 0x107, Meshes.bsa 0x87), so every loose NIF/DDS was the
  raw zlib stream (with its 4-byte original-size prefix) or a name-prefixed
  blob.  The first two extracted NIFs began `bd 57 00 00 78 9c`, not
  `Gamebryo File Format`.  After the fix a probe entry is a real
  `Gamebryo File Format, Ve…` NIF (22,461 B) and a `DDS ` texture (43,848 B).
  The `0xa0`/`0x98` faults were therefore caused by the malformed loose data.
* The corrected extractor (archive-level 0x4 compression, full 32-bit offsets,
  embedded name when 0x100) extracted **73,467/73,470** entries
  (7,576,094,682 B; three Markarth `.txt` entries fail with a truncated
  stream).  Probe entries are a real `Gamebryo File Format` NIF (22,461 B)
  and a `DDS ` texture (43,848 B).
* Re-run of the full master + valid loose data, with `Data\Strings` linked:
  - the missing `Strings` directory was a real fault: without it the run died
    at `0x8` with `ebp` pointing at the `.data` string `"ENGLISH"`;
  - with it the run reaches `0x6982c0`/`gate s0` (same 25-char name) and then
    faults at `0x0` on thread 9 with **the same stream chain**
    (`frame[+78]=0xcd73fc`, accessor `0xc9df30`, caller `0xce45d0`), even
    though the root contains **no `.bsa` at all**.  `0xce45d0` ends in
    `ret 0x28` (10 arguments) and the caller pushes 10, so the signature is
    not the mismatch; its 5th argument (from the streaming request struct) is
    a buffer pointer/size where the callee indexes a block table.
  - So the `0x0` blocker is a **port stream/request bug**, not the archive
    reader; the archive path has its own, separate failure.  No world frame is
    claimed.
* A stream fallback probe was tried and **removed**: a hook in
  `n3ds_rt_dispatch` for `0xc9df30` that rewrites an out-of-range index to 0
  (`TESV_STREAM_INDEX_FALLBACK=1`, measurement only) never fired; the accessor
  is reached through a dispatch path outside that hook, so it is not a working
  instrument.  The `0x0` fault therefore still stands after the gate.
* Fast trimmed path with UI forms: `esm_trim.py --keep-form 0x7
  --keep-sig GMST,GLOB,RACE,CLAS,WRLD,QUST,MESG` gives a 7,324,750 B master;
  with valid loose data it reaches `gate s0` at **t=72.7 s** (host) and then
  hits the **same `0x0` stream fault** on thread 9 — not the old `0xa0`.  So
  once the HUD's quest/message records exist, the stream bug is the common
  blocker for both the trimmed and full masters.  This trim is the best device
  artifact candidate (roughly 2–3 h to the gate at the measured device block
  rate, versus ~8–9 h for the 249 MB master), but it does not pass `0x0`.
* Night device runs (`azcell400b`, full/trimmed masters, valid loose data,
  top-400 AOT).  The device `t=`/`host=` fields are **system uptime**, not run
  duration, so they cannot be used as wall clocks.
  - Full master: the guest ended with
    `Guest fault at 64050040: guest memory backing failed: out of memory`
    (`ld=5685KiB`); the watchdog also kept writing
    `blocks=157,542,021` frozen with `inside=kernel32.dll!ReadFile@ff0000f0`
    (a long/blocked file read) after the guest fault.  The 249 MB form
    database plus loose loading does not fit the 96 MiB heap / 48 MiB target.
  - Trim-ui (7,324,750 B) + loose: reached `blocks≈132,501,992`,
    `ld=2613KiB`, **no `gate s0`**, then stopped producing beats; stopped
    manually.  No device gate timing exists.
  - Logs are appended across Azahar runs and an old run's watchdog can keep
    writing after its guest faulted; for the next device experiment remove
    `Skyrim_N3DS_*.log` first and keep exactly one emulator instance.
  - No device frame or world is claimed.  The device must use a trimmed
    master; the host trim-ui path (gate at 72.7 s) still dies at `0x0`.
* Negative (measured): INI toggles do not move the `0x0` fault.  With the
  trim-ui root, `[BackgroundLoad] bUseBackgroundFileLoader=0` (read back as 0),
  `bBackgroundCellLoads=0`, `[General] bUseOptimizedTextureLoading=0` and
  `iNumHWThreads=1` (read back as 1) still reach the gate at ~64.6 s and then
  die in the same thread-9 `0x0` stream fault.  It is therefore not the
  background file loader, optimized texture loading or the HW thread count.
* AOT test: forcing `0xcd7120` into the AOT tier (`ir_select --force-aot`,
  hybrid with 0x9a4af0/0xa90d10/0xcd7120) still faults at `0x0` with the same
  stream chain, and the AOT PC ring shows the full request loop
  (`0xcd7120 … 0xcd73df → 0xcd7424 …`).  So the caller's IR decode is not the
  cause.  The callee `0xce45d0` is not in `functions.json` (a discovery gap),
  so `--force-aot` rejects it; testing it in AOT needs a slice rebuilt with
  `--extra-root 0xce45d0`.
* Follow-up AOT test: the callee `0xce45d0` is a discovery gap, so the slice
  was rebuilt with `slice_pe --extra-root 0x9a4af0 --extra-root 0xa90d10
  --extra-root 0xcd7120 --extra-root 0xce45d0` and the hybrid forced all four
  into AOT.  The run still faults at `0x0`; the AOT PC ring walks
  `0xce4610 … 0xce46f8` (the deref after the accessor).  Both tiers therefore
  reproduce it exactly: this is **not** an IR/AOT decode bug, it is the stream
  request/accessor semantics (5th argument / block table) that must be
  understood next.
* IP-watch on `0xce4642` (the callee block that reads `[esp+0x60]` = arg5)
  produced **0 hits** under the AOT callee: the block hook does not cover that
  label in generated code.  Capturing arg5 needs a different hook (or the IR
  tier with the same address).  The stack dump width is now 34 words behind
  `N3DS_IP_WATCH` (bounded), enough to reach `+0x60` when the label fires.
* Static ABI check (negative): the calls inside `0xce45d0` that could shift its
  frame all carry matching stack cleanup: `[edi+0xa0]` = `0xce20a0`
  (`ret 8`), `0xcec3b0` (`ret 4`), `0xc9df30` (`ret 4`), `0xceb270` (`ret 8`).
  A missing cdecl cleanup / `ret N` mismatch is therefore **not** supported;
  the next lead is the value loaded at `0xce464e` (`[esp+0x60]`, arg5) in the
  faulting instance itself, not the cleanup.
* **Correction to the "bad block index" reading.**  With the AOT caller, the
  AOT callee and a probe inside the generated accessor, the accessor receives
  `esp=1ce0fe54 arg=0 this=555bb360 cnt=1 entry0=557f4de8` and returns that
  valid entry.  The fault then happens inside `0xceb2c0` (memory-stream buffer
  resize): its virtual read fails, `[obj+0x40]` stays 0, and the caller
  dereferences the null buffer.  So the block-index/ABI theory is wrong; the
  real blocker is the **stream fill / memory-stream buffer**, not the block
  table.  Generated-code probes are local build inputs (E:\...), not repo
  changes; the repo diagnostics are the `N3DS_IP_WATCH` stack dump only.
* Stream root cause, measured with generated-code probes (build inputs only):
  - CORRECTION (2026-12-01 07:56): this is **not** a file stream and not a
    zeroed resource block.  The "block" is a renderer buffer descriptor and
    the fault is a **failed `CreateVertexBuffer`**.
  - measured chain: engine `0xceecb0` (vtable `0x0115abd4+0x10`) computes
    `size = file->array[0] * stride` (`0x24 * 4 = 0x90`) and calls
    `device->CreateVertexBuffer(len, usage=8, fvf=0, pool=1, &out, 0)`
    (`+cp 0x68` on the D3D device vtable).  The returned VB is stored in the
    descriptor at `+8` and `size` at `+0x14`; `0xce45d0` then calls
    `0xceb2c0` = `IDirect3DVertexBuffer9::Lock` (slot `+0x2c`).  When `&out`
    stays 0 the lock call does `mov ecx,[0]` and faults at 0.
  - probe output: ten `CreateVertexBuffer` calls succeed (`len=144`,
    `1680`, `1708`, `700`, `224`, `19368`, `11700`, `rc=0`) and the next two
    `len=144` calls return `rc=-2` (`D9_MEMORY`) with `*out=0`.  So the
    guest + shim call is correct; the device ran out of budget.
  - two over-strict in-scene guards were removed (D3D9 permits resource
    creation/locking inside BeginScene/EndScene): `create_vb`/`create_ib`
    in `source/d3d9_com.c` no longer reject on `g.phase`, and
    `create_buffer()` in `source/d3d9_core.c` no longer rejects on
    `d->scene`.  The remaining failure is `budget_has_room()` in
    `create_buffer` (`used > limit`), which the next probe measures.
  - earlier "RTTI/NiTriShapeData type confusion" reading was a misparse:
    `0x01118c0c` is the engine renderer's buffer-factory vtable whose slots
    `+0x10/+0x14` are real code `0x00ceecb0/0x00ceed40`.
  - first real fix (measured): the bridge had a **32-slot** vertex/index
    buffer table (`MAX_BUFFERS=32`).  The cell load creates well over 32 live
    buffers (COM releases are deferred to `Present`), so `create_buffer`
    returned `D9_MEMORY` and the guest locked a NULL buffer.  `MAX_BUFFERS`
    is now 1024; a rate-limited `[buf]` probe names the two remaining refusal
    paths (budget vs table full).
  - after that fix the same 0-fault moved past `HUDMenu.gfx` and more
    geometry (`len=432/792/3204/2232`), then stopped on the device budget:
    `used=96468656 limit=96468992 bytes=700 scene=0` (`TESV_D3D9_BUDGET_MB=92`
    comes from the probe runner).  The next experiment raises the host budget
    to 400 MB to separate "budget too small for this load" from a real leak.
* Loose-data repair (measured): the all-NIF-replacement experiment had
  hard-linked 1,023 `meshes\*.nif` files to one farmhouse door (Windows
  hard-link limit 1024).  All 1,023 were re-extracted from the Meshes BSA with
  `tools/bsa_extract.py --list-file`; nine further meshes that the previous
  loose set lacked (`sky\clouds.nif`, `sky\atmosphere.nif`,
  `water\water2048.nif`, ...) were extracted too.  Loose data is valid again.
  - the block table entry that reaches `0xceb2c0` is **zeroed**
    (`blk=557f4c80 f0=0 f4=0 f8=0 fc=0 f10=0 f14=0x90`), so the caller
    pushes `arg0 = [blk+8] = 0` and `mov ecx,[0]` faults at 0.  Earlier blocks
    in the same run have real source pointers (`f8=50007840`, `f14=size`), so
    the failure is a specific uninitialised block, not the whole table.
  - the ensure object's first dword is `0x01118c0c`, which is the RTTI/source
    string `...\Gamebryo\CoreLibs\NiMain\NiTriShapeData.cpp` followed by a
    pointer table (`0x00ac34d0`, `0x00ac34c0`, `0x005eadd0`...).  The engine
    therefore calls a "virtual method" through RTTI bytes on an object whose
    type is NiTriShapeData, not a file stream: a type/resource-boundary
    confusion in the loose-file mesh path.
  - next: implement/inspect the resource block source used by the engine's
    BSResource stream for loose files; the port currently hands the stream a
    zero-initialised 144-byte block.
* Menu frame (graphics): a fresh `-Mode menu` build (`menunight`) runs on Azahar
  and reports `MENU_FRAME_STATUS=SUBMISSION_PASS_FRAME_PRESENTED`
  (`checks=36 errors=0`, `PICA_DRAW indices=86292` hash match,
  `Present: frame=1 draws=1`).  The archived screenshot is however **white**
  through both `PrintWindow` and `CopyFromScreen` on this host (the
  2026-11-29 screenshot is not present here), so a visible frame is **not**
  claimed; either the OpenGL capture path or the one-stage `menu_text` TEV
  plan still loses the fill colour.
* IP-watch on the stream call block (`N3DS_IP_WATCH=0xcd73df`, the block that
  pushes the 10 args to `0xce45d0`) with a 20-word stack dump per hit: 12 hits,
  all thread 9.  The request entries read
  `{name, offset=0, buffer, flags=1}` (e.g. `name=0x55322300`,
  `buffer=0x550049b8`), and the last hit before the fault still has offset 0.
  So the bad block index is not the request's offset field in that instance;
  it is loaded from the callee's frame and is most consistent with a stack
  slot shift/mismatch inside `0xce45d0`, not with a corrupt request entry.
  The dump is behind `N3DS_IP_WATCH` only (bounded to 64 hits/address).
* Async file I/O: `ReadFile` now honours `lpOverlapped` offsets and
  `CreateFileA` still **rejects** `FILE_FLAG_OVERLAPPED`.  Accepting the flag
  makes the engine take an async completion path that has no shim and faults
  at `0x8` during BSA open (3 s), so the flag must stay refused until a real
  event/completion implementation lands.

## Continuation 2026-11-30 (night): INI cache swapped the two profile files

Found while making `sStartingCell` work on the host cell path.

* `win32_ini_cache_lookup()` skipped a cache slot when the names **matched**
  (`if(!icmp(cached,name))continue;`).  With both profile files preloaded, a
  request for `Documents\My Games\Skyrim\Skyrim.INI` returned the
  `SkyrimPrefs.ini` buffer (and vice versa).  Measured: the parser found
  `[General]` (`found=1`) but the candidate keys were `fBrightLightColorB`,
  `iStoryManagerLoggingEvent`, … i.e. the Prefs file; `sStartingCell`,
  `sLanguage` and `[Archive]` therefore always read as defaults.
* The same path also allocated the cache copy as `len+1`; the
  `TESV_INI_OVERLAY` merge appends a `[General]` block in place, so setting an
  overlay overflowed the heap and killed the host run with
  `0xC0000374` (ntdll heap corruption).  The copy is now `INI_MAX_BYTES`.
* Fix in `source/win32_shims.c`; regression in
  `tests/win32_ini_overlay_smoke.c` preloads two INIs and asserts each name is
  served its own file (fails before the fix), with `win32_ini_cache_probe()` /
  `win32_test_set_root()` test hooks.  `-Only ini_overlay` passes.
* Effect: the engine now reads the real `Skyrim.INI` (language, `[Archive]`,
  `sStartingCell`).  Device runs are affected too; re-measure the device
  startup after this fix rather than reusing older timings.

## Continuation 2026-11-30 (later): data path moves to the PC - first cell reached, trimmed master, next fault

Direction changed: instead of more AOT, the PC prepares the data and the
console loads it.  Full plan: `docs/NATIVE_LOADER_PLAN.md`.

### What was measured

* AOT plateau (earlier section): 18/100/400/881 functions -> 573/408/326/293 s
  to `StartMenu`; the next AOT batch is on hold.
* `tools/cell_pack.py` (M0): package for `RiverwoodSleepingGiantInn`
  (`0x000133c6`, 484 refs, 181 bases, 159 resources).  Its door `0x00013419`
  (base `0x00029cb0`) leads to ref `0x00013424` in exterior cell `0x00000d74`
  (grid [0,0]); that door leads back.  The exterior cell holds 15,196 refs;
  `--radius 4096` keeps 112 around the destination.
* `sStartingCell` works, but only from
  `Documents\My Games\Skyrim\Skyrim.INI` (the engine reads that file;
  `LocalAppData\Skyrim\Skyrim.ini` only supplies `Plugins.txt`).  With the key,
  `0x6982c0` returns 0, `0x876f60` is never entered, and the engine calls the
  cell load `0x4352d0(1,...)` from `0x74716e`.
* `tools/esm_trim.py`: 249,371,467 -> 2,791,484 bytes (TES4 + GMST/GLOB/RACE/
  CLAS/WRLD + the cell, refs, bases, door destination).  Same test: gate
  470 -> 226 s, cell load 784 -> 378 s (2.07x), same null fault in thread 11.
  The fault therefore is not missing master records.
* Adding `Skyrim - Meshes.bsa` and `Skyrim - Animations.bsa` to `[Archive]`
  removes that null fault and exposes an earlier one at t=191 s:
  `Guest fault at 00a90d10: unknown function/import` (thread 9).  `0xa90d10`
  is a real function (TLS prologue, calls `0xa48d60`, `ret` at `0xa90d95`; a
  `jmp 0xa90d10` thunk sits at `0xa90da0`) that `functions.json` does not list:
  its range for `0xa90c80` ends at `0xa90d01`.  That is the fault-driven slice
  growth case.
* `menu_trace()` now prints `t=<ms>` (weak `host_now_ms`), which produced the
  phase timeline: 37-146 s inside `0x649820`, 146-179 s waiting in
  `0x690f90`, 179-302 s pumping messages in `0x691410` (both wait on
  `[[0x1b2e868]+0x2c]`).

### Harness state at this commit

* `harness_skyrim\DATA\Skyrim.esm` is the **trimmed 2.8 MB** copy; the original
  is `Skyrim.esm.full` (249 MB).  Copy it back to restore.
* `Documents\My Games\Skyrim\Skyrim.INI` has
  `sStartingCell=RiverwoodSleepingGiantInn` and an `[Archive]` list that now
  includes `Meshes.bsa` and `Animations.bsa`.
* Cell packages: `C:\SkyrimN3DS_build\cellpkgs\riverwood_sleeping_giant.json`
  and `Skyrim_trim.esm`.

### Next

1. Lift `0xa90d10` as a root (fault-driven growth), rebuild, rerun `cellmesh`.
2. Repeat until the cell renders; then the door (`0x4352d0`/`0x43a120`) and
   save/load in the neighbouring cell.
3. The native loader proper (native reader + engine form-table bridge) only
   after the cell path is proven with the trimmed master.

### Honest limits

No cell has been rendered yet (the 70k draws seen earlier were the loading
screen).  Every timing above is host wall clock.  No device run of this path
exists.  The trimmed master is a build input, not a shipping artifact.

## Continuation 2026-11-30: the host slice reaches StartMenu; the remaining cost is interpreter work

### Measured (host slice, `gen_aot328_floatwatch`, `run_tesv_slice.ps1`)

A full 18-23 minute host run now reaches the retail main menu path.  The
sequence is the straight-line one from WinMain, confirmed by the `[menu]` probe:

```
L1695  enter 004352d0 from=0069db0a a0=1        ; first load call, sets inload
L2029  enter 00690f90 from=0069dcd5             ; "wait for object at 0x1b2e868"
L2745  enter 006982c0 from=0069dda4             ; sStartingCell gate
L2747  enter 00876f60 from=0069de0f a0=1        ; StartMenu created
L2803  enter 004352d0 from=0069de27 a0=0        ; SECOND call: leave loading
L2818  enter 0069cbd0 from=0069dfec             ; game frame
```

Correction to the 2026-11-29 note that hunted a "finish load" caller: the
`a0=0` call at `0x69de22` happens **after** `0x876f60(1)`, not before it.  It
clears `inload` (measured `inload=0` immediately after), but StartMenu does not
depend on it.

State after the flip (`long3_122448.err.log`):

```
[menupresent] frame=55000 singleton=420ee080 view=42950c10
              flag94=0 mode=0/0 prog=0 inload=0 lstate=0 phase=2 tries=56620
```

`tries` then grows ~2.17 per frame (menu draws, not just the loading movie).
This is a host-only result; the device has not been shown to reach this state,
and the menu's visual correctness is not checked yet.

### Cost (measured)

* ~18 min wall to the flip, 68,000 presented frames, ~3.2-4.0e9 guest blocks.
* 45 s dump: `ir_blocks=102,933,440`; 75 s dump: `219,982,316` -> ~3.9M
  blocks/s.  Dispatch tiers at 75 s: `aot=8.0M slice_ir=19.5M container=7.9M`.
* The AOT table (`tesv_table.c`) has only **18 functions**; the ESM/form parser
  (`0x9axxxx`/`0x9fxxxx`, sampled at 75 s) runs in the interpreted tiers.
* The long run is therefore interpreter throughput, not a hang.  At the
  device's 45-130k blocks/s the same work is roughly **9-20 hours**.

### AOT coverage measured (2026-11-30, host wall clock to the `0x876f60` line)

| generated dir | AOT funcs | projected AOT | time to StartMenu |
|---|---:|---:|---:|
| `gen_aot328_floatwatch` (18-entry table) | 18 | 0.03 MiB | 573 s |
| `gen_top` (top-100 from the histogram) | 100 | 0.14 MiB | 408 s |
| `gen_top2` (top-400) | 400 | 0.96 MiB | 326 s |
| `gen_top3` (top-881, the whole profiled set) | 881 | 4.55 MiB | 293 s |

So the phase is now ~2.0x faster than the 18-function table.  The gain is
already flattening (400 -> 881 gave 1.11x), i.e. the remaining time is the
interpreted tail, not the first hot functions.  The host can reach the menu in
~5 minutes; every number is host wall clock under varying load, not device time.

A 60 s dump on `gen_top2` measured the split:

```
[hang] host calls: total=11537ms slow=0 max=67ms@ff000124(kernel32.dll!GetFileAttributesExA)
[hang] dispatch tiers: aot=22721969 slice_ir=5328939 container=14572276
```

Host calls are ~19% of wall time, so this phase is guest execution.  A 1 Hz
`cur=` sample over 57 s showed the CPU shared by **main (35%), thread 9 (42%)
and thread 11 (19%)**; the loading presenter (thread 10) held only ~4%.  AOT
selection must therefore cover the worker threads, which the process-wide
histogram already does.

Pipeline that produced them (deterministic, byte-identical on re-run):

```
python tools/ir_select.py PROFILE.csv analysis/slice_aot328/slice_functions.json \
    --out SEL --limit N --aot-bytes 32M --force-aot <previous SEL>/aot.txt \
    --exe C:/skyr/TESV.exe --emit-ir-table SEL/ir_table.c --validate
python tools/ir_make_hybrid.py --functions analysis/slice_aot328/slice_functions.json \
    --selection SEL --exe C:/skyr/TESV.exe --out GEN
```

`PROFILE.csv` is produced from the `[hist]` lines (512-byte buckets, top 48 per
minute, `N3DS_PC_HIST=1`) by `tools/hist_map.py`: each bucket is attributed to
the functions that overlap it, proportional to bytes.  Every run reported
`lifted N rejected 0` and `partition: OK`.

Device estimate with the AOT set: the guest block count is down ~2x and the
remaining cost is the interpreted tail.  At the measured device block rate this
is **roughly 2-4 hours, estimated, not measured**; the CIA built from
`gen_top3` is the artifact to test that on hardware.

Artifact built 2026-11-30: `dev30` (gen_top3, mem profile 96x24):
`Skyrim_N3DS_tesv_dev30.cia`, 3,889,088 bytes,
sha256 `ec22d72bf77af345ea1148ea8572cc9a596a002b60d44abb6ca45c0a06f3f5ca`,
title `000400000F0D5900`.  The ELF `.text` grew to 8.62 MB (AOT + IR), still
inside the 178 MB exheader budget.  It is a host-selected AOT set, not yet
measured on the console: no device frame or time claim is made here.



### Instrumentation that made this visible

* `TESV_DUMP_AFTER_MS` starts the host watchdog and dumps every thread once,
  then aborts.  **It only works if the variable is in the parent environment**:
  `powershell -File ... -SetEnv 'A=1','B=2'` arrives as one string, so only
  `A` gets set (to `"1,B=2"`).  Several early "no dump" runs were this.
* `dump_thread()` now falls back to the newest `N3DS_PC_RING=1` ESP when a
  running thread has no CPU snapshot; without it exactly the thread under
  investigation printed `esp=0` and named nothing.
* `menu_trace()` prints the resource name at `0x9d6980`/`0x9d8df0`
  (`[menu]   name=... "Interface/FaderMenu.swf"`), which is how the SWF load
  step was identified.
* `TESV_FILE_TRACE=1` logs every `.bsa`/`.swf` read with offset/size.  The
  engine reads 64 KiB aligned blocks; the menu SWFs come from `Update.bsa`
  (`LoadingMenu.swf`, 6,100 B) and `Skyrim - Interface.bsa` (`FaderMenu.swf`,
  3,665 B).  `src/bsa_reader.c` reads the same records byte-exactly, so the
  archive format is not in question.

## Continuation 2026-11-29 (20:25): the device reaches the HW-T&L gate

### Device run with the progress instrument (CIA dev29g)

The 3DS heartbeat added in `win32_thread.c` (scheduler-driven, because a 3DS has
no watchdog thread) shows the guest executing normally:

```
[beat] t=5s   blocks=834991
[beat] t=35s  blocks=9095644
[beat] t=60s  blocks=17296119
[beat] t=65s  blocks=18550813
[beat] t=342s blocks=18555438
[hang] timed device dump after 342238 ms
```

Then the log ends with the engine's own message box:

```
[d3d9] GetDeviceCaps: device type is not D3DDEVTYPE_HAL
[messagebox] Failed to initialize renderer.
Hardware T&L required but not supported by Adapter.
[guest] ExitProcess(0) from 0069107d
```

So the device does **not** stall in the file layer and does **not** deadlock:
it reaches renderer initialisation, fails the `D3DDEVCAPS_HWTRANSFORMANDLIGHT`
check, shows the message box and exits. That is the documented barrier, and the
host only passes it through `TESV_D3D9_CAPS_PROBE=1` (measurement only).

### Diagnostics added for the device

* `TESV_BEAT_MS` (heartbeat interval) and `TESV_DUMP_AFTER_MS` (one timed thread
  dump) in `win32_thread.c`, allowlisted, plus the console mirror of each
  `[d3d9]` line and of the heartbeat (`printf` on the 3DS, `stderr` to the SD
  log).
* `TESV_DIAG_PROBES=1` (allowlisted): one named bundle that enables the host
  runner's probes (`CAPS`, `SM3_GATE`, `HDR_LDR_FALLBACK`) on the device while
  the individual D3D9 switch names stay outside the cfg allowlist, so
  `tests/device_cfg_smoke.c` and the "no probe via cfg" policy are intact.

### Next decision (HW T&L)

`docs/HWTL_DECISION.md` fixes the options. The next device run with
`TESV_DIAG_PROBES=1` is also the **FFP census**: `SetLight`/`LightEnable`/
`SetMaterial` are unimplemented and log a named refusal, so the log answers
whether the engine ever uses fixed-function lighting. If it does not, the
documented Option B (a byte-verified, logged, reversible adaptation of the caps
check `0x00c6d8c6`) is preferred; if it does, Option A (real FFP PICA VS variants
plus truthful `D3DCAPS9` and `DRAWPRIMITIVES2EX` conformance) is required, with
the existing CPU T&L prototype (`TESV_D3D9_TNL_PROTO=1`) as the starting point.
No caps bit is claimed today.

### File-layer audit (agent)

`docs/DEVICE_FS_AUDIT.md`: the `NullStream` attribute miss goes through
`0xa40220 -> 0x6e3e30 -> 0xa42ed0 -> 0xa47f20 -> GetFileAttributesExA` and the
guest checks only the Boolean result, so the shim's errno does not affect it.
Found and fixed a real host bug on the way: the lazy BSA overlay overwrote
`stat()`'s errno, so a first missing attribute returned
`ERROR_GEN_FAILURE (31)` instead of `ERROR_FILE_NOT_FOUND (2)`
(`source/win32_shims.c`, regression in `tests/win32_bsa_overlay_smoke.c`).
The newer device log refutes the "device stalls in the BSA overlay" hypothesis:
the device passes the file layer and reaches `GetDeviceCaps`.
## Continuation 2026-11-29 (19:55): second menu gate closed, wide fetch landed

### Menu: no draw refusals left on the host slice

Two more barriers fell, both measured on the host slice:

1. **c4/c5 texgen** (`docs/MENU_VS_CONSTANTS.md`): the guest never uploads c4/c5
   on GFx's rect path (`0x00f874c0` -> `0x00f85f30`, `SetVertexShaderConstantF(0,4)`);
   retail runs the draw with D3D9's default zero constants, so the unconditional
   refusal was unsatisfiable. `menu_vs_state()` now records the zero-constant case
   once and continues.
2. **A8 stage-0 texture**: `menu_texture_ldr()` did not accept `D3DFMT_A8` (28),
   although GFx binds a 1024x1024 A8 mask as stage 0 and the publish path already
   handled `fmt=28`. Added A8 to the accepted LDR formats.

Before/after on the same slice (780 s runs, `N3DS_D3D9_QUIET=3`):

| run | frames | draws | draw_refusals | published |
|---|---:|---:|---:|---:|
| without the A8 fix | 57,700 | 63,614 | 11,828 | 1 |
| with the A8 fix | 58,000 | 77,920 | **0** | 1 |

So the bridge now accepts every menu draw the engine submits. **No pixels have
been observed**: the host uses the null backend, which records draws and does not
rasterize. A visible menu still needs the citro3d path plus an Azahar or hardware
proof.

### Wide fetch (P1.3b): TEXCOORD0..4 are sourced

`D9SkinVertex` is now 124 bytes (old offsets unchanged; `u1..v4` at 92/100/108/116),
the packed stride stays per program (68 B for position+colour+TEXCOORD0..4,
permutation `0x06543210`), the 92-byte tangent contract is unchanged, the
38-program fingerprint is still `0xe447929a0f001baa`, and citro3d uses a 124-byte
slot with the same 327,680-byte arena (2,642 vertices per batch). Index > 4 and
non-FLOAT2 wide attributes are named refusals; index 0 is never substituted.
`tests/d3d9_wide_fetch_smoke.c` = 146 checks. Two older tests asserted that
TEXCOORD1 must be refused; they were updated to the new contract
(`pica_vs_texcoord_index` 47 checks, `d3d9_skin_submit` 156 checks).

### rcp lowering: exact subset only, the three wide VS stay blocked

The two PS hashes behind `lit.vs.91edbfd1`/`b376c937`/`d1c92b1a` take the
reciprocal of a *computed* temporary, and PICA TEV has no per-pixel reciprocal, so
they remain `rcp-source-not-representable`. The implemented exact lowering covers
direct `def` literals whose reciprocal is bit-identical to an RGBA8 constant
(4,096 cases, max/mean error 0, `quality: exact`); the 114 existing TEV plans are
byte-identical (fingerprint `5f4bce90d4313b64`).

### Terrain multipass prep

`docs/TERRAIN_MULTIPASS.md` + `source/shader_packs/terrain/multipass_plans.json`:
all 103 `needs_multipass` refusals decomposed into 2,916 proposed passes, every
pass validated against 6 stages / 3 texture units / 8 constants, and all 103
runtime contracts rejected with named missing state (e.g.
`pass_count_exceeds_port_limit` -> `larger_pass_dispatch`,
`port_texture_unit_budget_exceeded` -> `third_texture_binding`). Terrain remains at
0 draw-enabled / 0 runtime paths.

### Suites and artifacts

Full host/Python suite: **233 passed, 0 diagnostic, 0 failed**
(`C:\SkyrimN3DS_build\host_full_1951`), up from 229.

## Continuation 2026-11-29 (19:20): the menu VS gate opens - draws are accepted

### Measured

`docs/MENU_VS_CONSTANTS.md` (new, with the GFx disassembly) determines the
mechanism: the refused draw comes from GFx's renderer vtable slot 0x30
(`0x00f874c0`), whose only vertex-constant upload is the internal
`0x00f85f30` -> `SetVertexShaderConstantF(0, count=4)` (c0..c3). GFx does own a
c4/c5 uploader (`0x00f846e0`) but it is called only from the batch/fill method
`0x00f85a90`, which this path never executes. D3D9 defines unwritten VS float
constants as zero, so retail runs this draw with `texcoord0=(0,0)` and takes the
fill colour from the pixel-shader constant. Our unconditional refusal was
therefore unsatisfiable.

`menu_vs_state()` now records the zero-constant case once and continues instead
of returning `D3D9ERR_NOTAVAILABLE`. Measured on the host slice (120 s and 420 s
runs):

```
[d3d9] menu.generic.vs: texgen c4/c5 were never uploaded; D3D9 default zeros
                       give texcoord0=(0,0) (constants_mask=0xf)
[d3d9] Present: frame=1   draws=1   refused=0 rc=0x0
[d3d9] Present: frame=100 draws=100 refused=0 rc=0x0
...
420 s: frames=34700 draws=34700 draw_refusals=0 faults=0
```

This is the first state where the bridge accepts menu geometry every frame.
`draws` counts accepted COM draws; `refused` counts gate/core refusals.

### Instrumentation that made this measurable

* `Present` prints `frame=/draws=/refused=/rc=` for the first frames and every
  100th (successful `BeginScene`/`Present`/draws are otherwise silent);
* `SetVertexShaderConstantF` logs `cSTART+COUNT` on success **and** on refusal;
* `StateBlock` capture/apply log once each;
* `shader_gate()` and the core draw-failure branches log their named refusal;
* `tools/run_tesv_slice.ps1` now stops on the first `[d3d9] DrawPrimitive:` line
  by default (34-37 s to the first menu draw instead of 10-25 minutes) and
  reports `frames/draws/draw_refusals/published/faults` from those lines.

### Still open at this state

* The second menu family (`menu.gfx.ps.659369dd`) was refused in the 900 s run
  with `pass 0 texture stage 0 is not an LDR 2D texture`; it appears only after
  the first texture publication (~505 s), so the 420 s run does not reach it.
* Nothing is rendered on the host: the null backend records the draw, it does not
  rasterize. A visible menu still needs the citro3d path plus an Azahar or
  hardware pixel proof.

## Continuation 2026-11-29 (19:00): the gate opens, the menu VS plan refuses

### Measured: the engine does call `DrawPrimitive` - 68,635 times per frame

Run: `tesv_slice.exe` (host_draw3 slice, built 17:49), 900 s,
`N3DS_SHADER_DRAW_TRACE=1 N3DS_D3D9_QUIET=2`, log
`frametrace`/`drawtrace_183909.err.log`:

```
begin_scene=1  present=1  draws=68635  published=1  faults=0
[d3d9-shader-trace] draw=DrawPrimitive vs_plan=menu vs_program=cpu:menu
    ps_plan=menu.gfx.ps.8240aa9b ps_program=tev:menu.gfx.ps.8240aa9b passes=1
    refusal=menu.generic.vs: texgen dp4 needs vertex constants c4 and c5
```

So the in-scene vertex-buffer lock fix did open the draw gate: GFx fills its
batch, unlocks it and submits. The next wall is the menu VS plan, which needs
vertex constants `c4`/`c5` (texgen dp4) that the bridge has not seen.

### Correction: earlier "draws=0" counters were an artefact

`shader_gate()` only wrote `g.last_diagnostic` and the opt-in shader-draw trace;
it never logged the refusal to stderr. A plain run therefore reported
`draws=0` even while the engine called `DrawPrimitive` 68k times. Fixed:

* `shader_gate()` and the core-failure branches of `draw_primitive` /
  `draw_indexed` now call `d3d_log()` with the refusal, bounded by
  `N3DS_D3D9_QUIET`;
* the texgen refusal now appends `constants_mask=0x%x`, so one run shows which
  vertex-constant registers the bridge actually observed;
* `tools/run_tesv_slice.ps1` counts `draw_refusals` (`[d3d9] DrawPrimitive:` /
  `DrawIndexedPrimitive:`) and `draw_traces` separately instead of the old
  `draws` line count.

### Frames do not repeat under `N3DS_VCLOCK=1` (being measured)

Every host run with `N3DS_VCLOCK=1` shows exactly one `BeginScene`/`Present`
(and the old texfix3 binary shows zero frames in 620 s under the same env),
while the 2026-11-29 17:18 run that reported 53 frames did **not** set
`N3DS_VCLOCK`. A/B runs are in flight; do not attribute the missing frames to
the rectangle-Clear or in-scene-lock changes before that comparison lands.

### Landed since the plan was written

* **P0.2 scaled-target viewport** (agent): a full 400x240 logical frame is
  accepted on the 512x1024 depth-pair probe target and mapped onto the full
  storage rect; `GetViewport` still returns exactly what the guest set; any true
  sub-rect stays a named `D3DERR_NOTAVAILABLE`. `tests/d3d9_viewport_scale_smoke.c`
  = 53 checks. The per-frame refusal storm should disappear, but that has not
  been re-measured in the engine yet.
* **P1.3 tangent/binormal** (agent): `fetch_skin()` now decodes TANGENT0/
  BINORMAL0 (the struct already had the fields); `skin_fetch_covers()` accepts
  them and refuses every index > 0 by name; citro3d `FRAME_SKIN_STRIDE` is
  80 -> 112 B with an unchanged arena. `tests/d3d9_skin_tangent_smoke.c` = 69
  checks, `d3d9_skin_submit` grew to 157. The citro3d edit is **not yet
  compile-verified** - it is `#ifdef __3DS__` and needs the next ARM build.
* **P2 COLOR1**: explicit `quality: approx` plans for four PS hashes with a
  measured error contract; see `WORLD_SHADER_PLAN.md`.

Full host/Python suite at this state: **229 passed, 0 diagnostic, 0 failed**
(`C:\SkyrimN3DS_build\host_full_1852`).

## Continuation 2026-11-29 (17:00-18:00): draw gate, rectangle Clear, fast runs

### The draw gate (host, measured): GFx cannot fill its dynamic vertex buffer

`docs/DRAW_GATE.md` (new, with the disassembly and the frame trace) establishes
that the retail frame does call `BeginScene`/`EndScene`/`Present`, but GFx's
batch helper `0x00f82760` gets `D3DERR_INVALIDCALL` from its
`IDirect3DVertexBuffer9::Lock` at `0xf827c8`, takes the `jl` epilogue, and the
callers (`0xf86604`, `0xf87e15`) skip `DrawPrimitive` (`0xf867ed`,
`0xf87e47`). `0xf82820` (`Unlock` + `SetStreamSource`) is never reached, which
is why a frame showed 2 locks, 0 unlocks, 0 `SetStreamSource`, 0 draws.
`Clear`, `SetViewport` and `SetTextureStageState` results are ignored by the
engine; only the buffer lock decides whether geometry is submitted.

Fixed in the working tree (host):

- `d3d9_core.c`: `d9_buffer_lock()` no longer refuses inside `BeginScene`.
  Buffers live in host memory, so an in-scene lock needs no backend work and is
  legal on every backend. `d9_release_buffer()` keeps its scene guard.
- `d3d9_com.c`: `lock_buffer()` drops the `g.phase` refusal (keeps the
  offset/size/flag masks, DYNAMIC and CPU-staged storage) and `unlock()` drops
  the phase exception.
- `tests/null_backend_smoke.c`: an in-scene lock/write/unlock/draw sequence is
  now asserted instead of the old refusal.

Not yet measured: no `DrawPrimitive` has been observed after the fix. The host
slice's pre-`BeginScene` stage still dominates a run (see below), and the 900 s
run did not reach `BeginScene`. Do not claim a first draw until a log shows one.

### Rectangle `IDirect3DDevice9::Clear` (host, measured)

Queued and in-scene rectangle lists, surface-edge clipping, empty/inverted
lists as no-ops, `Count=0` with a non-null `pRects` as a full clear, and
scissor-backed colour clears. Citro3d rectangle depth/stencil clears are a
named `D3DERR_NOTAVAILABLE` refusal rather than a whole-surface substitution.
`tests/d3d9_clear_rect_smoke.c` covers nine cases and prints `clear rect PASS`.
Two older expectations encoded the refusal and were updated
(`null_backend_smoke.c`, `graphics_smoke.c`); full host/Python suite:
**224 passed, 0 diagnostic, 0 failed** (`C:\SkyrimN3DS_build\host_final_check3`).

### Fast iteration (measured)

- `tools/run_tesv_slice.ps1`: native stdout/stderr redirection, stop on the
  first `-StopAfter` marker (case-sensitive), `-GraceMs`, `-SetEnv K=V,...` for
  parallel configurations, and a counter summary at the end.
- `N3DS_D3D9_QUIET=K` in `d3d9_com.c`: the first K occurrences of each distinct
  `[d3d9] method: reason` are printed, then one notice, then a summary line per
  100,000 suppressed repeats (`quiet: N repeated diagnostics suppressed, M
  distinct; last=<method>: <reason>`). COM diagnostics and return values are
  unchanged; `0` keeps the full log.
- Measured on identical 180 s runs (same binary, same probes): full log 4,585
  lines / 0.47 MiB, quiet log 888 lines / 0.05 MiB. In the refusals-dominated
  stage the ratio is far larger (100,000-300,000 suppressed lines per 3-7
  minutes).
- `docs/DEBUGGING.md` section 10 documents the runner, the quiet mode, and the
  corrected host description (Intel i5-10300H, 4 cores / 8 logical CPUs,
  16 GiB; earlier 16-thread/31 GiB measurements are from the previous host).
- **Host correction (2026-11-30):** that i5-10300H note describes a different
  machine. The active host is again the **Ryzen 7 7700 (8 cores / 16 logical
  CPUs, 31.1 GiB DDR5-6000, Radeon RX 7900 XTX, MSI B650M, Windows 11 26200)**;
  use `HOST_CLANG_JOBS=8`. `AGENTS.md` and `docs/DEBUGGING.md` carry the updated
  text. The 16-thread numbers above therefore still apply to this box.
  **Superseded 2026-12-03:** the active host is the i5-10300H laptop again;
  see the top section "Continuation 2026-12-03" and use `HOST_CLANG_JOBS=4`.

### Negative results (measured, do not repeat)

- **IR container decode cache size does not matter.** 150 s runs with
  `N3DS_IRC_CACHE_BYTES=2 MiB`/`256` records and `256 MiB`/`65,536` records
  executed 526,534,400 and 526,522,465 IR blocks - a 0.002% difference. Guest
  throughput is ~3.5M blocks/s in both; dispatch tiers over 150 s were
  aot=23,636,178, slice_ir=46,398,258, container=21,006,842.
- Raising `N3DS_VCLOCK_BLOCKS` does not shorten the boot loop (measured
  earlier: ~1.4x at 100 blocks/ms, not 10x).
- The pre-`BeginScene` stage is a real 10-20 minute guest workload, not log
  I/O: quiet logging removes the megabytes but not the wall time.

### Current loop composition before `BeginScene` (host, measured)

One `quiet` summary window (180 s) reports the refusals that dominate:
non-full `SetViewport`, `SetTextureStageState` stage-1 `TEXCOORDINDEX` and
unsupported stage-state types, plus occasional `CheckDeviceFormat`. The engine
ignores every one of those results (DRAW_GATE section 4), so no bridge change
to those methods can end that loop; only the engine's own loader finishes it.
That is why the next useful measurement is a long quiet run with
`-StopAfter 'BeginScene|DrawPrimitive'` rather than more method plumbing.


## Continuation 2026-11-29 (14:00вЂ“15:30)

### "ASCII Load" was a diagnostic artifact, not engine state (fixed, host)

`Guest fault at 64616f4c` was never guest corruption. 0x64616f4c is the four
ASCII bytes `"Load"` of the literal `"LoadingMenu"`. `N3DS_CALL_TRACE`
dereferenced the first argument of every traced call twice as a pointer:
`CreateMovie` `0xa60c80` calls the path builder `0xa60c10` with
`arg0 = 0x010e5ffc` (`"LoadingMenu"` in `.rdata`), the trace read its first
dword (0x64616f4c) and followed *that* as a second pointer (probe size 16), so
`n3ds_guest_ptr()` raised the fatal fault. The dump blamed `0xf8c430` only
because `irc_fn/irc_block` still held the previous container block (the trace
runs before `irc_run()` stores the new ones); the `" Learned"` wide string on
the stack was unrelated.

- New `n3ds_lift_peek()`: reads only an already-mapped range
  (`guest_range_mapped` + `guest_ptr`), never commits a page, returns NULL
  instead of raising the runtime fault. `call_trace_enter`,
  `ir_entry_trace_enter`, `N3DS_INDIRECT_TRACE`, `N3DS_UNKNOWN_TRACE`,
  `dump_reg_objects` and the "block outside guest code" return-address probe
  use it; the two trace lines now end with `readable=argN/baseN`.
- `tests/tesv_fault_regs_smoke.c` reproduces the exact shape (traced call with
  `"LoadingMenu"` as arg0, then an unmapped argument) and asserts the traced
  function still runs, no fault, `readable=arg1/base0` and
  `readable=arg0/base0`. Full host suite after the trace/dispatch/texture
  fixes: **223 passed, 0 diagnostic, 0 failed**
  (`C:\SkyrimN3DS_build\host_final_check2`).
- So the 2026-11-29 12:50 note "the next wall is the loading-screen/tip text
  path" is superseded: there was no wall there.

### New measured frontier: 118 MiB, render loop, decode boundary at 0x646153

A direct deep run (`tesv_slice.exe TESV.exe harness_skyrim 2000000000
167772160`, same probes as the 13:41 run, `N3DS_VCLOCK=1`) passes the old wall
and reaches **`guest_used=118,286,572 B`** (previous wall: 64,473,324 B),
140,585 IR blocks, four BSAs mounted, `Update.esm`, the Russian STRINGS/
DLSTRINGS/ILSTRINGS, and a live render loop (`Clear`, `SetViewport`,
`SetTextureStageState` repeated). The trace now shows the calls that used to
kill the run:

```
[call-trace] target=00a60c10 from=00a60cea ... arg0=010e5ffc ... readable=arg1/base0
[call-trace] target=00a60c10 from=00a60cea ... arg0=010e4d90 ...
[call-trace] target=00a60c10 from=00a60cea ... arg0=010e5f60 ... esp=1d20fd18
```

(the third comes from a second guest stack, so a UI thread also creates a
movie). `fonts_console.swf` (209,505 B) and `fonts_ru.swf` (643,095 B) are both
opened and the run continues, i.e. the 12:50 "font-stage stall" is not seen in
this configuration. It then stops at

```
[ir] decode boundary: block=00646153 end=00646153 pos=00646153 ...
Guest fault at 00646153: IR: block runs past function end at 00646153
```

This is a **dispatch-priority bug introduced by the tail-call gap fallback**,
not a guest fault: `0x646130` is a real function (discovery blocks to
`0x6461b3`, container index row `00646130,006461b3,520,9,53,0,9`), but the
generated slice table only lists a bogus in-function root `0x646153`
(`{0x646153,0x6461b3}`) and no `0x646130`. `n3ds_ir_has(0x646130)` was true
only through the gap guess, whose extent is the next table entry `0x646153`,
so the slice tier ran the function with a truncated body and refused its own
`jmp` target. The container's complete record was never consulted.

- `n3ds_ir_has_exact()` reports exact table membership without the gap guess.
- `n3ds_rt_dispatch()` and `rt_call_ic()` now let a **gap-only** address try
  the container before the slice tier (exact slice entries and the pre-entry
  cold-block rule keep their previous priority). AOT still wins.
- `ir_decode.c` prints `[ir] decode boundary: block/end/pos` plus registers
  before the `IR: block runs past function end` refusal, so the running
  function and its real extent are visible without a rerun guess.
- `tests/ir_gap_dispatch.c` (driven by `tests/ir_container_test.py`) builds a
  container with a complete record for a gap-only entry and asserts the slice
  decoder runs zero blocks (`IR gap dispatch PASS`). `tests/ir_gap_smoke.c`
  covers `n3ds_ir_has_exact()` for exact, gap and unknown addresses.
- Note for re-runs: `run_host_tests.ps1 -Only tesv_slice` passes only
  `200000` steps and stops at `pilot basic-block budget exceeded` after ~17 s.
  Deep runs need `tools/fast_slice.ps1` (default 3e9) or the direct invocation
  above, and the root argument must be `harness_skyrim` (using the run
  directory as root silently skips every BSA: `./Data/Skyrim - Interface.bsa`
  does not exist).

### With the dispatch fix: no fault, the real menu set, then a draw-less loop

The rebuilt slice (same command, same probes) ran **20 minutes with no guest
fault and no decode boundary**. Measured from the log:

- It creates the real menus through `Menu::CreateMovie` `0xa60c80` from
  `0x876bcc`, `0x8599fb`, `0x87a721` (and the earlier three): the literal
  names at the traced `0xa60c10` calls are **LoadingMenu, FaderMenu,
  KinectMenu, StartMenu, CursorMenu, MessageBox** (`.rdata` 0x010e5ffc,
  0x010e4d90, 0x010e5f60, 0x010e67ac, 0x010e4bf8, 0x010e6b18). StartMenu
  creation is new in this configuration (the 13:41 run died at LoadingMenu
  before it). FaderMenu was already known to be created from `0x85b094` but
  not installed as the fader; this run does not prove the `+0x28`
  registration either, it only shows the whole menu set is now constructed.
- It mounts all four BSAs, then loads `Skyrim.esm` and the three DLC masters
  (`Dawnguard.esm`, `Dragonborn.esm`, `HearthFires.esm`) and the Russian
  STRINGS/DLSTRINGS/ILSTRINGS.
- It settles into a steady state loop that never draws: `Clear` 152,017,
  `SetViewport` 173,307, `SetTextureStageState` 346,614 + 173,307,
  `SetTexture` 85,156, and **0** `BeginScene`, `SetVertexShader`,
  `SetVertexDeclaration`, `SetIndices`, `SetStreamSource`,
  `DrawPrimitive`, `DrawIndexedPrimitive` and `Present`.
- Every fourth repeat of the loop prints `[d3d9] SetTexture: texture native is
  missing or not uploaded` (85,156 warnings, two texture binds per iteration
  across the two render-target passes). That is the sharpest next lead: the
  engine binds textures the port has not uploaded natively, so the menu
  shader/quad path may be skipped before any draw is submitted. `0` shader
  rejections were logged in this run (the earlier `nrm`/`lrp` work holds).
- `[sync] release h=509 caller=006a0935` and `set h=52d..534` recur each
  iteration, i.e. the loop is the renderer's own frame pump.

No menu frame, draw or Present is claimed: the run was stopped manually after
20 minutes (no fault, so no exit memory sample; the 118 MiB figure above is
the earlier faulting run's sampled value). The next measurements should be
(a) `TESV_DUMP_AFTER_MS` in this loop to name the spinning function from the
block rings, and (b) why `SetTexture` cannot find a native upload for the
bound textures.

### Texture sampleability fix: fills the 85,156 rejected binds

`d9_bind_texture()` required `native && level[0].uploaded`. A texture created
through `CreateTexture` is *not* uploaded until a `LockRect`/`UnlockRect`
publishes a level, and D3DX creation inside a frame defers the upload to
`EndScene`. D3D9 semantics are the opposite: a texture's content is undefined
until filled, but binding it is always legal, and a MANAGED texture's system
memory is uploaded on demand. Measured in the 20-minute run: 12
`CreateTexture(MANAGED)` + 1 SYSTEMMEM creation and **85,156** rejected
`SetTexture` calls (four per frame for every frame), with zero
`LockRect`/`UnlockRect`/`GetSurfaceLevel` failures. The `N3DS_TEX_BIND_TRACE`
state then named the resource exactly:

```
[tex-bind] h=05f 1024x1024 fmt=28 levels=1 gpu_levels=1 pool=0 usage=0x0
           native=1 up0=0 pending=0 cpu_only=0 gpu_only=0 scene=0
[tex-bind] SetTexture stage=0 tex=50007780 ret=00f821bc hr=8876086c
```

`fmt=28` is `D3DFMT_A8`, `pool=0` is `D3DPOOL_DEFAULT`, and `ret=0x00f821bc`
is inside GFx. So the rejected texture is a **1024x1024 A8 DEFAULT texture the
engine creates and binds without ever filling it** (a font/glyph atlas).

Fix:

- `publish_texture_store()` uploads every level that has no GPU copy yet
  (extracted from `publish_pending_texture`).
- `d9_bind_texture()` publishes the CPU store on first bind, for any texture
  with a native and a CPU store (not only MANAGED/DYNAMIC; the measured case
  is a DEFAULT A8 one). Inside `BeginScene` this happens only when the backend
  advertises `allows_upload_in_frame` (new `D9Backend` field: 1 for the
  host/null measurement backend, 0 for citro3d).
- `publish_created_textures()` runs in `d9_begin_scene_ex()` **before** the
  backend frame opens and publishes every unpublished texture of that class.
- `cache_release_guest()`/`cache_release_gpu()` now clear the owning
  `Texture.pixels`/`Texture.native` when the texcache releases that store.
  Found while chasing this: an evicted texture kept a dangling pointer, and a
  later publish would hand freed memory to the backend.
- SYSTEMMEM stays refused, now with the D3D9 rule in the diagnosis:
  `SYSTEMMEM textures are CPU-only and cannot be sampled`.
- `N3DS_TEX_BIND_TRACE=1` prints the first 32 rejected binds with handle,
  size/format/levels/pool/usage, native/uploaded/pending/cpu_only/gpu_only,
  texcache state, `scene=` and the engine return address.

`tests/d3d9_texture_bind_smoke.c` (registered as `d3d9_texture_bind`) covers
the D3DX bind, the never-filled MANAGED bind, the **A8 1024x1024 DEFAULT** bind
(the measured shape; the test raises `TESV_D3D9_BUDGET_MB` to 64 because the
null backend default is exactly 4 MiB and the texture needs 4 MiB), the
in-frame bind after the BeginScene publish, and the SYSTEMMEM refusal
(including that a rejected bind does not replace the previous sampler slot).

Known remaining gap: on the device the citro3d backend still refuses an upload
while the frame is open (`tex_upload_format` returns -1 when `c->scene`), so a
texture created **and** bound inside one frame keeps a named refusal there;
the host/null backend advertises `allows_upload_in_frame` and proceeds. A full
device fix needs either "upload a native the GPU has never referenced" tracking
in the citro3d backend or a deferred frame start. The same sampleability rule
has not been extended to cube/volume textures yet: `d9_bind_cube_texture()`
still requires all six faces and a committed texcache entry, and
`d9_bind_volume_texture()` has its own readiness check. They were not in the
measured failing set (no cube/volume binds occur in the loading loop); extend
them the same way only with a measured case and a test.

## Continuation 2026-11-29 (08:20вЂ“12:00)

### Build and standalone-menu fixes (measured)

- `Makefile`: `bsa_reader.o` and `menu_bsa_runtime.o` are appended by the
  `LIFT_STAGE` block *and* listed explicitly by `GRAPHICS_COM`/`MENU_FRAME`, so
  both modes hit "multiple definition" at link time. `OFILES` is now deduped
  with `$(sort ...)` after every mode block. `-Mode menu` and `-Mode com`
  both link again (`dist/Skyrim_N3DS_menu_frame_menucheck12`,
  `dist/Skyrim_N3DS_graphics_com_comdedupe`).
- `source/menu_frame_main.c`: the runner never reached `main`'s body. `main`
  inlines the SWF builder and needs ~45 KiB of stack, while libctru's default
  `__stacksize__` is 32 KiB; the first `gfxInitDefault` push landed below the
  heap base in unmapped memory and Azahar reported `Undefined Instruction` at
  PC 0 (`SP=0x07FFD0xx`). Fixed with `__stacksize__ = 512 KiB` plus explicit
  16 MiB/8 MiB heaps.
- The runner's first-frame counters were pinned to the `Update.bsa` revision
  (57,484/86,160), but the harness INI list reads the older
  `Skyrim - Interface.bsa` copy (60,157 B, crc32 `cc1c9285`, 57,572/86,292).
  Both measured revisions are now explicit rows in `g_known_revisions`; any
  other CRC is a named refusal.
- `menu_bsa_runtime.c` now logs every opened archive with its index size.

Measured in Azahar (2126.1.2, New 3DS profile, `dist/...menucheck12`):
the runner starts, opens four INI archives, loads `StartMenu.swf`, tessellates
all 53 shapes (57,568 vertices), submits 57,572 vertices / 86,292 indices as
one indexed draw and presents. `MENU_FRAME_STATUS=SUBMISSION_PASS_FRAME_PRESENTED
cpu=1 submitted=1 present=1 checks=36 errors=0`; the screenshot is
`build_azahar/20261129-090735-menu_frame_final_pass/screen.png`. The frame shows
the StartMenu's dark-blue background and the white Font3 `!` control; imported
font ids 34/41 are unresolved, so it is not the playable menu with text.
Details, hashes and the CIA path are in `docs/MENU_SWF.md` В§21.1.

### Host crash re-measured with `gen_aot328_floatwatch`

Two different classes still appear run to run, so this is data corruption, not
a gate:

- 56.7 s run: `Guest fault at a0aa0005: unmapped guest memory` in
  `free(a0a9fff1)`-style cleanup (`last_call=00a495f0`, `ir_ip=00a49610`),
  i.e. a BSFixedString/container arena header whose high 16 bits are garbage.
- 119.9 s run with `TESV_FORCE_CONTAINER=0x00c3fb50,0x00c678d0,0x00c5daa0`:
  `unmapped addr=645f7014 bytes=4 last_call=ff0000d0 irc_fn=00a3b430
  irc_block=00a3b43d ir_ip=00a4961b`. `last_call=ff0000d0` is the
  `InterlockedIncrement` shim; the engine increments a refcount on an object in
  the 16 MiB slab at `0x64550000` whose page was **decommitted**:
  `page state=0 protect=00 slab=yes page=167/4096 backed=160`.
  The fault dump's `fault_map` says `slab_base=64550000 slab_size=01000000
  page=167 page_ptr=0 backed=160`. So a stale pointer to a decommitted tail of
  the small-block arena survives a shrink; the object is not merely paged out.
  This is the sharpest actionable signature: find the `VirtualFree(MEM_DECOMMIT)`
  caller that trims the slab while an object there is still referenced.
- `N3DS_PC_RING=1` + the fault dump's `bad word` scan were used; the forced
  container tier makes the run ~2x slower but gives the register/stack dump.

### Real engine menu attempt (09:20вЂ“10:10)

The request was the retail engine's Main Menu, not the diagnostic runner. The
following was measured and is **negative**: the engine still does not reach
`00876f60`.

- New opt-in diagnostics (all default-off, `DevCaps` untouched):
  - `TESV_FORCE_MENU=1` verifies and NOPs the WinMain `je 0x69de54` at
    `0x69ddf9`, so the patched image takes `0x69de08 push 1; call 0x876f60`
    (the normal no-startup-save menu branch). The patch is applied
    (`[force-menu] MEASUREMENT ONLY ...`).
  - `TESV_NATIVE_REG_GUARD=1` patches the native-registry binder assignment at
    `0xc5db43` to a host guard that skips an unmapped `BSFixedString*` source.
  - `N3DS_SLICE_MS=N` limits block-boundary preemption to one switch per N ms
    (default 0 keeps the old every-block behaviour) because Windows preempts on
    a ~15 ms slice and TESV updates shared state non-atomically between them.
  - `TESV_FORCE_MENU`, `TESV_NATIVE_REG_GUARD`, `TESV_BINK_NO_DECODER` and
    `N3DS_SLICE_MS` are now accepted by the device cfg allowlist.
- Host measurements (same `gen_aot328_floatwatch`, no cleanup guard):
  - English INI: `Guest fault at 04000005 / a0e400b8 / 0000001c` after ~33 s
    and 35 MiB, inside the native-registry binder `00c5daa0` (calls
    `00c3d321`, `00c3d3ab`, `00c66fc4`). The object is in the small-block arena
    (`0x6457bcb4`) and its `+0x18` array pointer is a small integer (e.g.
    `0x1c`); the binder then reads address `0x1c`.
  - Russian INI (`Data/Strings/*_Russian.*` are present): reaches the old
    frontier, ~64.7 MiB / 149 s, then faults in the loading/streamer family
    (`14000014` in `0085ad60`, `3f999992` in `00c5e5e0`).
  - `TESV_CLEANUP_PTR_GUARD=1` + `TESV_NATIVE_REG_GUARD=1` + `N3DS_SLICE_MS=2`
    do not change the progress endpoints; the corruption is data, not
    preemption. The 2026-11-28 "singleton=41f8eaf0" host configuration was not
    reproduced (its logs are gone; the current tree has no matching config).
  - Regenerating the local IR container with the current decoder gives exactly
    the same 90,102 decoded / 797 invalid (`ir_container_new2`); the container
    is not stale, and the canonical 90,110 one is not available locally.
- Device (Azahar 2126.1.2, `-Mode tesv -MemProfile 96x8 -TesvGen
  gen_aot328_floatwatch`, force-menu + slice 2 in `sdmc:/Skyrim_N3DS.cfg`):
  a 20-minute run advances past the previous frontier to semaphores
  `h=500..505`, thread 8 blocked forever on `h=504` at `0x00a5ac42`, and the
  streamer path resolving `DATA\NullStream`; it is still inside VM init, with
  `000876f60`/`00876fc0`/`00876b90` never entered. The handoff's 12вЂ“13 min
  VM-init estimate was exceeded without reaching the gate, matching the older
  finding that WinMain is in the lazy-singleton init (`0x78a0a0` after
  `0x649820`).
  The screen remains black. The device cfg was restored after the run.

No retail StartMenu frame is claimed. The only archived StartMenu pixels are
from the `-Mode menu` diagnostic runner (`menu_frame_main.c`, section above),
which is not the engine.

### Deterministic host runs and the two real blockers found (10:15вЂ“12:50)

The 35-vs-65 MiB divergence had two causes, both now fixed and measured.

1. **Guest-visible time.** `N3DS_VCLOCK` moved `Sleep`/`GetTickCount` to the
   scheduler's virtual clock but `RDTSC` still read `clock()`. `rt_rdtsc()` now
   uses the same virtual source (`n3ds_rdtsc_hook`), and `vtime_ticks()/vtime_ms()`
   in `win32_shims.c` derive from `win32_thread_now_ms()`. Three consecutive
   runs of the same configuration then produced identical fault addresses,
   guest usage and allocation counts, both before the TLS fix (35,252,460 B /
   947 calls) and after it (24,147,180 B / 26 calls).

2. **Thread TLS was inherited from the live creating thread.** Windows starts
   a thread from the module's initial `.tls` image. `build_thread_memory()`
   copied the *current* main-thread TLS block instead, and TESV keeps a
   per-thread heap object there (`TLS+0x480` pool, `TLS+0x4a0` pointer to it).
   A new thread therefore received the main thread's pool pointer and both
   allocated from one unsynchronised `current`. Measured at the fault:
   `pool limit - base = 0x5448ab48` (1.4 GiB), current block `0x6957dcac`
   outside every VirtualAlloc reservation (last one `0x66550000+16M`), 8
   reservations live. `win32_thread_init()` now snapshots the pristine template
   and `N3DS_TLS_TRACE=1` reports `TLS template 12288 bytes +0x4a0=00000000`.
   `tests/win32_thread_smoke.c` asserts a created thread sees the template
   value and not the creator's live replacement.

3. **Discovery missing tail-call entries.** With the pool fixed, every run
   stopped at `Guest fault at 00a7dce0: unknown function/import`. The address
   is real code (an MSVC static-init guard) reached by `jmp rel32` from
   `0xff85f5` and `0xffab45`; the discovery attributed its block to those
   functions and never made it an entry. `n3ds_ir_end()` now synthesises an
   extent from the next known entry for an in-image miss across a bounded gap
   (`N3DS_IR_GAP_MAX`, default 64 KiB, 0 disables); the block is still decoded
   from the guest bytes and an undecodable gap keeps its named diagnostic.
   `N3DS_IR_GAP_TRACE=1` prints entries, and every run summary reports
   `gap_entries=N`. A 500 s host run of this configuration used the fallback
   heavily (21,809 gap-entry uses were logged before the per-address dedup cap
   was fixed) and reached `[menu] enter 00a4b470 from=0069828d`, i.e. the menu
   manager construction just before the `0x6982c0` gate, with **no guest fault
   for the whole 500 s**. `0x6982c0` itself and `0x876f60` were still not
   entered, and no menu frame is claimed.

   Note on the generator used for those runs: `fast_slice.ps1` without `-Gen`
   picks `live_arm_check2\gen`, whose `tesv_table.c` has **one** AOT entry (the
   image entry point `0xf568a1`). `gen_aot328_floatwatch` has 18 entries and is
   the archived baseline. The 500 s run therefore executed everything through
   the IR tier; the follow-up below names the generator explicitly.

4. **With the AOT generator, the engine reaches a render loop but deadlocks in
   startup.** Using `-Gen gen_aot328_floatwatch` and the same diagnostics:
   - One 600 s run had **no guest fault**. It reached D3D9 device creation
     (`CheckDeviceMultiSampleType`/`CheckDeviceFormat`) and a live render loop
     (`[menustate] frame=21120`, `Clear`/`SetViewport`/`SetTextureStageState`),
     staying inside WinMain's `0x649820` singleton-init call. `0x78a0a0`,
     `0x6982c0` and `0x876f60` were never dispatched, so WinMain never reaches
     the forced menu branch at `0x69de08`.
   - `TESV_DUMP_AFTER_MS=120000` on the same binary produced a thread dump:
     main (id 1) spins in MSVC `_Mtx_lock` (`0x401710`, `Sleep(0)` at
     `0x401755`) on the object at `0x30001518`, called from `0xa4f4a7` (a
     streamer/file-object method locking `this+8`). Thread 8 is blocked forever
     on semaphore `h=504` at `0xa5ac42`; the semaphore is created at `0xa5b071`
     (task-runner constructor) and **no `ReleaseSemaphore` for it is ever
     logged**. Threads 2-7 are create-suspended and never resumed; thread 11 is
     the running renderer. Dispatch tiers at 120 s: aot=4,918,841,
     slice_ir=19,022,420, container=14,752, ir_blocks=160,543,976.
   - A different run of the same binary with a diagnostic env faulted at 49 s
     with `InterlockedCompareExchange(NULL)` (`0xeip=0xff0000dc`, IAT slot
     `0x106b14c`, caller `0xa6e3f0a` in the `0x6e3e30` refcount release), so
     the engine still has timing-dependent paths; identical configurations do
     repeat bit-for-bit (verified three times at 35,252,460 B / 947 calls and
     24,147,180 B / 26 calls).

   The current blocker is the font/SWF import stage before the menu open, plus a
   startup task-runner thread that never starts.

   - Refinement after the watchpoint and the per-thread PC ring:
     `0x30001518` is a spin flag that main itself acquires/releases
     (`InterlockedCompareExchange` 0в†”1, only thread 1), so it is not a
     contested lock. Main's block ring ends in the GFx/stream read path
     (`0xac6410`, `0xac67xx`) and the last files opened are
     `INTERFACE/fontconfig.txt`, `fonts_console.swf`, `fonts_ru.swf`;
     `StartMenu.swf` is never opened. `fonts_ru.swf` is read in one 0.6 MiB
     read and then the game loops while parsing it. Forcing
     `sLanguage=ENGLISH` in the harness INIs did not change the font file
     (still `fonts_ru.swf`) and did not pass the stage; the harness INIs were
     restored to `RUSSIAN` afterwards.
   - `TESV_DUMP_AFTER_MS` now also dumps each guest thread's block ring, which
     is the only PC evidence for AOT threads (their registers live in locals,
     so the dump otherwise shows zeros).

5. **The English language assets are already local; the Russian font SWF is
   the font-stage stall.** Measured:
   - `Skyrim - Interface.bsa` contains `fonts_en.swf`, `startmenu.swf` and
     `skyrim_english.strings` (string scan of the archive). The Russian install
     adds loose `fonts_ru.swf`, `Translate_RUSSIAN.txt`,
     `Strings\*_Russian.*`, and a loose `Interface\fontconfig.txt` that names
     `fonts_ru.swf`.
   - Hiding only the loose `fontconfig.txt` makes the engine read the BSA's
     English fontconfig and **passes the font stage**: the call trace reaches
     `target=00a60c80 from=0086f067`, i.e. the StartMenu open chain
     (`0x876f60 -> 0x876fc0 -> 0x876b90 -> 0xa60c80`). Repeating with
     `sLanguage=ENGLISH` and no loose fontconfig gives the same result.
   - The next wall was `Guest fault at 64616f4c` (ASCII `Load`) inside
     `0xf8c430` reached from `0xa60c80 -> 0xa60c10`, and a third run faulted
     earlier at `00000510` (a handle used as a pointer). **Both were
     diagnostic artifacts, not engine state** (see the 2026-11-29 14:xx entry
     below): `N3DS_CALL_TRACE` read the first argument of every traced call
     twice as a pointer, so the literal `"LoadingMenu"` supplied to the path
     builder `0xa60c10` became the pointer `0x64616f4c` = `"Load"`. The wide
     string `" Learned"` on the stack was a neighbouring value, not a loading
     tip. Diagnostics now use the fault-free `n3ds_lift_peek()`; a bad guess
     prints `readable=arg0/base0` and the guest continues.
   - The harness INIs and `fontconfig.txt` were restored to RUSSIAN after every
     run; no game input is left modified.

## Latest measured frontier (2026-11-29, host only)

## Latest measured frontier (2026-11-29, host only)

### New diagnostics added today (all measurement-only)

- `TESV_FORCE_CONTAINER=a,b,вЂ¦`: serves the listed entry addresses from the IR
  container even when AOT or the slice table has them, so a fault inside them
  prints the full interpreter register/stack dump.
- `N3DS_WATCH_RING=1`: when a watched word changes to a pointer-looking value,
  dump the writing thread's recent block ring (the sampled `pc` alone is the
  *next* dispatch, not the writer).
- `TESV_MENU_TRACE` now prints `[menu] gate` with the three setting strings that
  drive `0x6982c0`.
- The fault dump scans `ebp[0..0x200]`/`esp[0..0x100]` for the exact faulting
  word and prints `bad word вЂ¦ at ebp+NN`, which is what makes a watchpoint on
  the corrupted field possible.
- `N3DS_CALL_TRACE` with **multiple** addresses was broken (the loop returned
  unless every listed address matched); fixed.

### Measured facts

- **The corruption is progress-driven, not tier-driven.** Forcing
  `00a50a30, 00a511b0, 00a511c0, 00a51210, 00a51280, 00a50d50, 00a51c20,
  00a49610` through the container made the run 10x slower but it died at the
  *same* progress (`guest_usedв‰€64.7 MiB`, `alloc_callsв‰€10 092`,
  `tex_guest=6 426 384`, `irdec_blocksв‰€31 122`). So the interpreter and the
  slice/AOT paths are equivalent and the bad state is in the data.
- **The crash signature is a container with `begin=NULL` and a non-zero
  count/end.** `00a51280`/`00a50a30` are the counted-string (`BSFixedString`)
  helpers: the variable holds `payload = block+0xc`, the refcount is at
  `payload-8`, and the destroy path computes `header = payload-0xc`. Faults at
  `0x28`, `0x14`, `0x0`, `0x2c` are `begin + i*4` indices from a NULL base;
  faults at `0x3c956b6c` (`float 0.0182`), `0x3f9110f5` (`float 1.13333`),
  `0x80e40001`, `0xfffffffb` are garbage bases. `00a5e240` copies
  `{begin,cur,end}` with `end` driving the loop, so `end>0 && begin==0` is the
  invariant that breaks first.
- `0x12e32ec` is a static `BSFixedString` built lazily by `0x4660d0`
  (`0xa511c0(&0x12e32ec, "вЂ¦")` then `0xa50d50` to copy it); the pointer stored
  there is its heap payload (`0x5406f8bc`, header `0x5406f8b0`). The UI manager
  singleton is `[0x12e3548] = 0x01b3e360` and its container starts at `+0x94`.
- **`sLanguage=ENGLISH` in the harness `Skyrim.ini` moves the run past the
  Russian string tables** (there are no Russian assets in the mounted BSAs): it
  then reaches `irc_fn=0087c500` (UI/GFx) and dies in the UI manager's container
  clear `00a5cd90` (called from the loading pump `006f404b`), i.e. before
  `0x876f60`. The INI is now `sLanguage=ENGLISH`; restore `RUSSIAN` only with
  the matching assets.
- **The menu gate `0x6982c0` is never entered** (the `[menu] gate` probe never
  fires, nor do `0x78a0a0`, `0x6dc680`, `0x690f90`, `0x8e1950`, `0x69df7e` or
  `0x876f60`). Main is inside WinMain's lazy-singleton init (`0x78a0a0` after
  `0x649820`) and dies from the corruption first. The repeated pump
  (`0x6f44a0 from=0xa4e31e в†’ 0x6f4045 в†’ 0xa5d370`) runs on another thread with
  `prog=0`.
- `BSThreadPool::Start` (`0x00a59840`, sole caller `0x00699212` in
  `0x00699100`) is still never executed: the pool `+5` "started" byte stays 0
  and `0x01b2e9c4` stays 0, so the six workers stay suspended.

- **Two more host-side causes were found and fixed after the timer fix.**
  - `TESV_CLEANUP_PTR_GUARD` is now **harmful**, not just non-shippable: with it
    the run consistently dies in engine list/hash bookkeeping, and without it
    the same binary runs 150 s with **no guest fault at all** (1.38e9 IR blocks,
    main unblocked by `release h=50c` from thread 10). Do not enable the guard
    for frontier runs any more.
  - `ReleaseSemaphore` no longer saturates at the maximum: it fails with
    `ERROR_TOO_MANY_POSTS` (298) and leaves the count unchanged, like Windows.
    Saturating let a duplicate completion report success, so the engine could
    run a request completion twice.
- **Current frontier (guard off, `-NoShaderSkipProbe`, real HRESULTs):** the
  engine runs ~121 s and dies inside the engine hash-map family
  (`00a50d50/00a50d6a`, `00a511b0/00a511c0`, `00a51280`, `00a50a30`) with a bad
  entry (`0x00000000`, `0x0200002c`, `0xfffffffb`, `0x80e40001`, `0x22a6a9e0`
  across runs вЂ” the address varies, so it is corruption, not a gate). Before
  dying it reaches the **GFx menu draw setup**
  (`SetVertexDeclaration`/`SetVertexShader`/`SetIndices` from `0x00f87cxx`) and
  the loading pump (`00a5d370 from 006f4045`, `mode=2/2 inload=1`,
  `[bink] вЂ¦ Bink sound`). `singleton` stays 0 and no Draw/Present is issued.
  Logs: `host_aot328_realhresult`, `host_aot328_noguard`,
  `host_aot328_menu_long`.
- **A second crash class is a NULL string, not a bad page.** `00c3fb50` is a
  name helper that walks `*(char**)arg` with `movb (%esi),%al` (hence
  `bytes=1`) and then tests a trailing `"[]"`; it is reached from the streamer
  (`0xac6d47`) via `0xc679d6 в†’ 0xc6839f в†’ 0xa3ee49`. So the streamer receives a
  request whose name pointer is NULL. The fault dump now also prints
  `page state=/protect=/slab=` so the two classes (page never committed vs NULL
  pointer) are distinguishable at a glance: `state=-1 slab=no` is the NULL
  class.
- **The fault address is often a valid-looking arena pointer.** The marathon
  run died at `6757f4b0` with `ebp=6757f710` (same 64 KiB page, inside the
  256 MiB arena reserved at `64050000`) and the bad word was found on the
  *stack* (`esp+0x14`), i.e. the caller pushed it. Read
  `page state=/protect=/slab=` on the next crash to tell "no slab/reservation"
  from "reserved but never committed" from "backing failed".
- A 200 s run with no fault reached 11 threads and was executing `009241c2`
  (the release path `00a5ce4e в†’ 009241a0` the old guard patched) while main
  kept waiting on `0050c`; the gate was still never entered.
- **Next steps, in order.**
  1. The sharpest crash seen so far is `00c5b9d0` block `00c5ba45`
     (`mov 0xc(%ebp),%eax` with `ebp = 0`), where `ebp` was loaded from
     `[this+0x20]` at `00c5b9d4`: an object whose entry count `[this+4]` and
     element array `[this+0x18]` are valid but whose auxiliary member at `+0x20`
     is NULL. Identify `this` (save it into the fault dump; `00c3e520` is the
     caller) and find which constructor/assignment should fill `+0x20` вЂ” that is
     the concrete invariant to chase next.
  2. Find the writer that leaves a container `{begin,cur,end}` with `end>0` and
     `begin==0`. The fault dump now prints the exact `ebp`/`esp` slot holding the
     bad word (`bad word вЂ¦ at ebp+NN`); arm `N3DS_WATCH_ADDR` on that slot in the
     *same* configuration (heap layout is then reproducible) and read the
     `N3DS_WATCH_RING` block ring for the writer.
  3. Audit the counted-string helpers (`00a50fb0`, `00a50620`, `00a511c0`,
     `00a51210`, `00a51280`, `00a51c20`) against the write paths of the template
     containers (`00a49b40/00a49b60/00a49b80`, `00a5e240`, `00a5cd90`): the
     destroy path assumes `payload = block+0xc` and `[payload-8]` as refcount,
     which a raw `char*` (address of a static buffer) violates.
  4. Only after the corruption is understood: the gate `0x6982c0` and
     `0x876f60` (StartMenu). `BSThreadPool::Start` (`0x00a59840`, sole caller
     `0x00699212` in `0x00699100`) is still never executed вЂ” the pool `+5`
     "started" byte stays 0 (watchpoint on `0x01b8b1d4`) and `0x01b2e9c4` stays
     0, so the six workers stay `suspends=1` and the resumer (`0x00a5ac30`)
     stays blocked on semaphore `0x504`; nothing is ever submitted (`0x505` is
     never released). It is downstream of the same unexecuted WinMain init.
  5. `sIntroSequence=` is empty and `bPreloadIntroSequence=0`, so the intro movie
     is not what blocks the gate.
- `nrm`/`lrp` lowering plus the structural widening produce **zero
  `D3D9 shader rejected` lines** on the host run; the 110-hash PICA VS plan
  catalogue is merged, so an exact catalogued hash is created as a named plan
  object and refused at draw with the pack's own reason (see
  `docs/MENU_SHADER_RUNTIME.md` В§1.8). `has_menu_vs` now yields to the catalogue
  when the visible path is not CPU-safe, which is what makes `SetVertexShader`
  bind instead of failing the declaration check.
- Not claimed: any menu frame, gameplay frame, draw, Azahar run or device run.
  `singleton=0` and no `00876f60/00876fc0/00876b90` in any run today.

## Local continuation setup (2026-11-28)

This workstation has no `E:` drive, so the active inputs/intermediates are on
`C:` instead:

- `C:\skyr\TESV.exe` вЂ” owner-provided unlocked executable, 17,461,656 B,
  SHA-256 `d06e456582cfa1c920a6bc47b3ccc4b38b03cee5f32ec6bd8cac945cb5b13244`.
  Section comparison against the Steam image confirms the same build: only
  `.text` and the removed `.bind` differ.
- `C:\SkyrimN3DS_build\harness_skyrim` вЂ” read-only `Data` junction to the Steam
  installation, the executable/DLLs, Russian-language minimal INIs and
  `ir\tesv.irc`. Azahar's virtual SD `Skyrim` junction points here.
- `C:\SkyrimN3DS_build\analysis\tesv\functions.json` вЂ” fresh discovery:
  90,899 functions, 4,029 gaps, 1,083 jump tables.
- `C:\SkyrimN3DS_build\ir_container\tesv.irc` вЂ” 65,767,256 B,
  90,102 decoded / 797 invalid functions.
- User-scoped toolchain: `C:\msys64\opt\devkitpro` (devkitARM r68/GCC 16.1,
  libctru 2.7.1, Citro3D 1.7.1, picasso, tex3ds), OpenDSP in portlibs,
  `C:\llvm-mingw` with sanitizer runtimes, plus makerom 0.19 and bannertool 1.2.
- Full host suite on LLVM-MinGW after the hybrid/cache/guard changes:
  **218 passed, 0 failed** (including new hybrid-growth, generated-label and
  cleanup-guard tests); focused ASan smoke: **2 passed, 0 failed**.
  Default/graphics/com/boot/pilot/lift ARM builds and CIA packaging pass. The
  generated D3DX table has 12 entries and all nine pilot tests pass `3/3`.
- `run_host_tests.ps1` now passes an explicit `-TesvRoot` to `tesv_slice`; this
  fixed a harness-only `NULL+8` fault caused by running without `Data`/DLLs.
  With the real root, four BSAs mount and `ControlMap.txt` is found.
- Fresh hybrid growth reached renderer initialization. Without probes it stops
  at the honest `HWTRANSFORMANDLIGHT` gate (`0x0069107d`). With the documented
  measurement-only caps/SM3/HDR/depth probes it creates the device, loads
  textures/shaders/fonts and advances through the AOT-corrected frontier.
- An IRC-index audit found that the previous root-only loop did not actually
  lift fault addresses absent from `tesv.irc`: adding an `--extra-root` only
  made the address IR-eligible. `tools/grow_hybrid_slice.py` now recovers roots
  from state/files/logs and force-AOTs every root with no executable container
  record. `gen_aot226_fixed` contains 16 forced AOT functions (`lifted 16
  rejected 0`) and passed the previous `0x00c41af0` frontier.
- The measured `aot226_fixed` host run reached **`0x009e02d0`** after 170.9 s,
  with four BSAs mounted and about 68.4 MiB guest memory in use. `aot3` then
  force-lifted `0x009e02d0`, reached `0x00cafae0`, and force-lifted that root as
  well (18 AOT functions total).
- The current confirmed blocker is no longer a missing function:
  `Guest fault at 3f9110f9: unmapped guest memory`, in IR `0x009241a0` called
  from `0x00a5ce4e`. `ECX=0x3f9110f5` is float `1.13333`, not a pointer; the
  array at `0x64550f00` is already invalid. A store-check watchpoint saw no
  integer/SSE write to that field. A second AOT run with generated `MF32/MF64`
  checks and IR x87 checks repeated the same fault without catching the writer,
  so the value is likely copied from an already-invalid source by an internal
  host path. The differential package that leaves `0x009e02d0` on runtime IR
  also reached the same cleanup and faulted at `0x3f800004` (`float 1.0 + 4`),
  while AOT faulted at `0x3f9110f9` (`float 1.13333 + 4`). This rules out
  `0x009e02d0` AOT as the sole cause and points to an earlier shared-state or
  lifetime problem. Earlier trace misses were caused by a stale
  `ir_container.o`: it includes `ir_exec.c`, but the object cache hashed only
  headers. The cache key now includes both `.c` include dependencies. Even the
  fresh-cache entry trace did not match these addresses. A verbose watchpoint
  on caller stack slot `0x1ce0ff58` identified source descriptor `0x01b3e3f4`
  and source array base `0x54759db0` (the following writes are `+4/+8`). The
  fault-time dump shows both source and destination are **float vertex data**
  (`42180bf0, 421810a0, 41f5c320` and `411d9e1b, 4287c96c, ...`), not pointer
  arrays. Cleanup at `0xa5cd90` therefore treats a vertex buffer as an array of
  pointers, while its caller `0x6f404b` passes global `0x12e3548` as `this`.
  This points to global-object/type corruption or use-after-free rather than
  AOT. The multi-address dump shows global `0x12e3548`, descriptor
  `{base=0x54759db0, capacity=4, count=3}`, and both buffers as vertex floats.
  The same descriptor was previously used as a pointer array, so a freed array
  buffer appears to have been reused. `-NoShaderSkipProbe` produces the same
  fault, so this is not a shader-skip cleanup artifact. A dump of the local
  output object shows the real destination base is **`0x64550f9c`** (not
  `0x64550f00`, which was an earlier offset). The correct dump contains float
  metadata (`3f9110f5, 3f800000, ...`), not pointers. No write occurred in
  `0xa5e000..0xa5f000`; the real temp base `0x64550f9c` contains float
  metadata rather than the copied pointers, and `-NoShaderSkipProbe` gives the
  same fault. `TESV_CLEANUP_PTR_GUARD=1` byte-verifies `0xa5ce4e` and skips only
  unmapped release pointers: the measured run skipped `3f9110f5` and
  `3f800000`, then continued without a guest fault for 300 s. It is
  measurement-only, leaks those references and is not shippable. The remaining
  300 s log contains D3D state calls but **no Draw/Present**, so the current
  frame barrier is the shader/draw path. A guard + `-NoShaderSkipProbe`
  `-StopAfterDraw` run confirms the next frontier: no Draw/Present occurs;
  `menu.generic.vs` is rejected for opcode `sincos` (`0x24`), `lrp` (`0x12`),
  `blendweight0` input, and 104/107-instruction shaders above the current
  96-instruction menu bound. The shader translator, not memory or AOT, is now
  the frame blocker. No menu frame or pixel result is claimed.
- `instrument_generated.py` now leaves synthetic `L_dispatch` labels unguarded,
  rejects any other non-hex label explicitly, and adds diagnostic checks after
  generated AOT `MF32`/`MF64` stores under `N3DS_WATCH_STORE_CHECKS`. IR x87
  stores are checked under the same flag. The previous invalid `0xdispatchu`
  tick was a host build failure, not a guest fault; regression tests cover the
  label cases and a generated float-store compile smoke passes.

## Repository / artifacts

- Imported upstream snapshot: `main` = `1a40f3d` (local baseline `1cbe13e`);
  the current LLVM-MinGW host suite is **215 passed, 0 failed**.
- Device artifact: `E:\cia_menu\Skyrim_N3DS_tesv_96x24_memgate.cia`
  (1 580 992 B, SHA-256 `d4ceddc4вЂ¦683e`), also in
  `artifacts/cia/Skyrim_N3DS_tesv_96x24_memgate.cia`.
- Latest local ARM/CIA after the cleanup/trace work (no Azahar or hardware run):
  `dist\Skyrim_N3DS_tesv_cleanup_guard\Skyrim_N3DS_tesv_cleanup_guard.3dsx`
  (2 098 820 B, SHA-256 `70570d4bвЂ¦896de5`; `.elf` 10 710 584 B,
  `.text` 2 074 440 B) and
  `C:\SkyrimN3DS_build\cia_cleanup_guard\Skyrim_N3DS_tesv_cleanup_guard.cia`
  (1 249 216 B, SHA-256 `832b6b8eвЂ¦26779d`). The guard is opt-in via
  `TESV_CLEANUP_PTR_GUARD=1`; it is not a shipping fix.
- Device cfg: `artifacts/cia/Skyrim_N3DS.cfg` в†’ `sdmc:/Skyrim_N3DS.cfg`.
- Canonical IR container: `E:\census_ir2\ir_container\tesv.irc` (65 688 624 B,
  SHA-256 `4DD060A5вЂ¦0C12`).
- Fast AOT gen: `E:\Skyrim_N3DS_build\live_arm_check2\gen` (32 bodies + the
  63 912-entry IR function map). Full gen: `E:\Skyrim_N3DS_build\gen_full_check`
  (90 620 bodies; links but does **not** fit вЂ” see below).
- Experimental branch: `startup-patch` `bb1da34` (not merged, faults).
- Device-probe branch: `vram-budget` (diag commits `0bdb8c7`, `43ed90a`,
  `7d05b38`; forced-push to origin may be in flight).

## What works

- Host reaches the real StartMenu: `00876f60 в†’ 00876fc0 в†’ 00876b90`,
  `singleton=41f8eaf0`, GFx message switch `008779d0` every frame, movie loaded
  (`[movie+0x10]=1`).
- CIA boots on the console at **96x24** (the libctru heap maximum; 120x24
  aborts inside `__system_allocateHeaps`).
- Startup memory check and Bink are handled:
  `[mem] startup minimum-config check вЂ¦ compat` and
  `[bink] вЂ¦ no Bink decoder вЂ¦ empty clip`.
- No guest fault/OOM in the long Azahar runs; swap reports no failures.

## Blockers (in priority order)

### 1. Device never finishes the startup path

- The gate `0x6982c0` is called from WinMain `0x69dd9f`; its branch at
  `0x69ddf9` selects menu (`0x69de08`) vs load (`0x69de54`). Host takes menu,
  device takes load (`0x8c71e0 в†’ 0x6f4045` loading pump, `mode=2/2 inload=1`,
  `singleton=0`).
- The VM-init handoff (`h=50c`) alone takes **~12вЂ“13 minutes** under IR on
  Azahar; 500 s probes never reach the gate. `release h=504` (GFx worker at
  `0xa5ac42`) never happens.
- Block probes fire for `0xa4b500` (positive control) but not for the gate.
  The gate is not one of the 32 AOT bodies; it should run through the
  **container** executor (`irc_run`). `N3DS_IRC_TRACE` now provides a targeted
  entry/block probe inside `ir_container.c` itself: set
  `N3DS_IRC_TRACE=0x6982c0,0x69ddf9` and `N3DS_IRC_TRACE_LIMIT=64`, then run
  **900вЂ“1000 s**. `enter func=006982c0` proves container dispatch reached the
  gate; `block ... ip=0069ddf9` records `AL` and flags immediately before the
  branch. No container record means the address was served by another tier or
  was never reached. The host regression passes; a fresh Azahar/hardware run is
  still required.
- The experiment in `startup-patch` (NOP the `je` at `0x69ddf9` in
  `pe_image.c`, exclude WinMain `0x69d1d0` and gate from the AOT lookup) applies
  the image patch (`[patch] image patch 0069ddf9: 2 byte(s) applied`) but the
  IR WinMain route faults at `0009007d` (`0xac6580`, `ir_ip=0xc389d3`) after the
  character/menu textures load. Do not merge until that IR path is fixed.

Next actions: (a) probe the container executor at the gate; (b) if AL is 0,
fix the settings/out object or patch WinMain **inside the container/AOT path**
instead of excluding it; (c) get a hardware log from the current CIA вЂ” real
hardware is much faster than Azahar and may already reach the gate.

### 1b. Host menu draw is blocked by the static VS family

- With the memory guard enabled, the host reaches a stable D3D state loop but
  issues no `Draw`/`Present`. `menu.generic.vs` is rejected for:
  - `nrm` (`0x24`) вЂ” no accepted PICA VS equivalent;
  - `lrp` (`0x12`) вЂ” no accepted PICA VS equivalent;
  - skinned input `blendweight0`;
  - 104/107 instructions versus the static menu bound of 96.
- The structural VS family now accepts `blendweight0`/`blendindices0` but always
  marks them `backend_cpu_safe=0`; it accepts up to 16 input semantics and
  members without a texcoord0 output, again with CPU execution refused. The
  fixed instruction bound is 256 (measured members are 104/107).
  `menu_vs_family` passes, including >96-instruction and skinned/input-limit
  tests.
- The usage census records 874 VS create calls / 309 unique hashes: 308 calls
  and 112 unique hashes fail (`0x8876086a`). This is a broad shader set, not a
  single missing function.
- `nrm (0x24)` and `lrp (0x12)` now have exact PICA VS lowerings
  (`nrm: dp3/rsq/mul`, `lrp: add/mad`), with source swizzle/modifier/mask
  coverage and named refusals for unsupported forms. `menu_vs_lower_test.py`
  has 18 passing numeric/refusal tests; `menu_vs_family`, `tev_com` and
  `shader_plan_com` pass after integration.
- The shared `ui`/`skinning` emitters now use the corrected `nrm`/`lrp`
  semantics. Committed generated pins for entries marked `runtime=0` /
  `draw_enabled=0` are stale against those emitters and need regeneration from
  the retail archive; none is loaded by the current runtime table.
- After the structural widening plus `nrm/lrp` lowering, the measured
  guard+`-NoShaderSkipProbe` run reports **zero `D3D9 shader rejected` lines**
  (down from 112 unique failed hashes). It still issues no Draw/Present; a
  `TESV_DRAW_PROBE`/`N3DS_SHADER_DRAW_TRACE` run is locating the next gate.
- Next: wire the actual skinned/3D shader hashes to verified PICA VS plans.
  One isolated agent is auditing the catalog/table connection. Keep named
  refusals for anything outside the certified set; do not silently fake a draw.

### 2. Menu is not drawn: the fader is missing

- `FadeInMenu` is **message type 0 inside `008779d0`**, not a function. It
  arrives with `ptr=0`; the StartMenu movie exists but the global fader
  `[0x1b10dcc]+0x28` is **0**, so the case is skipped.
- Routing the type-1 movie into the type-0 message is **wrong**: the handler
  calls that pointer as a function and the run faults with
  `unknown indirect function` at the movie address. That fallback is dormant in
  `main` (env-gated) and must not be forced.
- Next: find why the FaderMenu (`0xa60c80("FaderMenu")` from `0x85b094`) is not
  registered in the manager at `+0x28`; trace the FaderMenu's message switch and
  writes to `[0x1b10dcc]+0x28`. The loading-screen completion likely installs the
  fader.

### 3. Startup speed / 20-minute wait

- Full AOT is **not shippable**: 90 620 bodies в†’ 135.2 MiB `.text`, ends at
  `0x0866BA48`, crossing `OS_HEAP_AREA` (`0x08000000`) by 6.4 MiB; `.3dsx` is
  142.6 MB vs a 92 MiB region. `makerom` packs it silently вЂ” that does not make
  it bootable.
- Use a **hybrid hot subset**: pick the hottest functions from a profile, keep
  generated code below `0x08000000` (e.g. 10вЂ“20 MiB), the rest from `tesv.irc`.
  Measure `.text/.rodata/.data/.bss` end and A/B `guest_used`, `newlib_free`,
  `linear_live/min_free`, `tex_guest/tex_gpu` at menu and the first cell. **Do
  not ship if any runtime RAM counter grows.** Also consider `-Os` for generated
  units and removing the 821 169 per-block `n3ds_pilot_tick` labels.
- `TESV_ARM_STEPS=0` means unlimited (`n3ds_pilot_set_steps`); pass it via the
  environment (build.ps1 skips falsy `-TesvArmSteps`).

## Pitfalls learned today

- `E:\host_objcache` is not reliable across source edits: stale objects made
  `TESV_FORCE_MEMPROBE` and the fade fallback silently absent. The cache key now
  also hashes `.c` files included by other translation units
  (`source/ir_exec.c`, `source/d3d9_citro3d.c`). For validation after cache/logic
  changes use a fresh `HOST_OBJ_CACHE` directory.
- Host slice runs are starved by Azahar/AOT builds; do not judge a host
  experiment that got < ~100k log lines.
- The device 120x24 CIA is invalid; max newlib heap is 96 MiB
  (`OS_HEAP_AREA 0x08000000..0x0E000000`). `tesv_slice_main.c` now has a
  compile-time `#error` for `__3DS__ && TESV_HEAP_MIB > 96`.
- `TESV_MEMPROBE` is measurement-only; the startup check is answered by the
  targeted compat shim at caller `0x00a48a5d`.
- The fallback in `main` is dormant; the `startup-patch` branch is experimental
  and faults.
- `DevCaps` stays `0x00082000`; never fabricate pixels/sizes; `F:` is the
  user's card and is never touched by tools.

## Commands

```powershell
# host menu loop (fresh cache for source changes)
$env:HOST_OBJ_CACHE='E:\host_objcache_next'
tools\fast_slice.ps1 -OutDir E:\slice_next -Irc E:\census_ir2\ir_container\tesv.irc `
  -HangMs 2000 -NoShaderSkipProbe -TimeoutSec 400

# suite
tools\run_host_tests.ps1 -OutDir E:\suite_host -TestTimeoutSec 600

# CIA (96x24 only)
tools\build.ps1 -Mode tesv -MemProfile 96x24 `
  -TesvGen E:\Skyrim_N3DS_build\live_arm_check2\gen `
  -TesvArmSteps 2000000000 -Opt -O2 -Isolated 96x24 -Jobs 8
tools\build_cia.ps1 -Elf dist\Skyrim_N3DS_tesv_96x24\Skyrim_N3DS_tesv_96x24.elf `
  -Out E:\cia_menu\Skyrim_N3DS_tesv_96x24_<name>.cia -WorkDir E:\cia_menu\work_96x24

# Azahar (device evidence; SD root %APPDATA%\Azahar\sdmc)
$env:N3DS_IRC_TRACE='0x6982c0,0x69ddf9'
$env:N3DS_IRC_TRACE_LIMIT='64'
tools\run_azahar.ps1 -ThreeDsx <file>.3dsx -Name <name> -TimeoutSec 1000 `
  -SkipAppLogCheck -AllowFaultReport
```

## Definition of done for the next session

1. Device reaches `00876f60`/`00876fc0`/`00876b90` and `[menustate]`
   `singleton != 0`, with a log proving it.
2. `FadeInMenu` gets a real fader/movie and a `DrawIndexedPrimitive` menu frame
   is observed (no fabricated pixels).
3. A hybrid AOT build that stays below `0x08000000` and does not increase any
   runtime RAM counter, measured before/after.

## 2026-11-30 device session: renderer gate passed, first D3D9 freeze

### Result in one line

The engine now creates its D3D9 device at **400x240** and loads scripts and
textures on the console; it then freezes inside a D3D9 `UnlockRect`
(`surface_unlock`, thunk `0xfe00027c`) after `blocks=26197461`, `ip=00ce6b71`.

### Fixed and measured on hardware this session

| Problem | Evidence |
|---|---|
| `consoleInit(GFX_TOP)` crashed the process | gated behind `N3DS_CONSOLE` (default off); `[init] console disabled` |
| engine asked `CreateDevice(640x480)` instead of the 400x240 display mode | `[ini] cached "…\SkyrimPrefs.ini" 3240 bytes`, `[ini] GetInt "Display" "iSize W" -> "400"`, `[user] CreateWindowExA … 400x240`, no `back buffer is not the 400x240` line |
| profile INI unreadable late in boot | descriptor I/O + `win32_ini_cache_preload()` reads `Skyrim.INI`/`SkyrimPrefs.ini` once after `n3ds_boot_prepare` |
| log went silent for minutes | `setvbuf(stderr,_IONBF)`; `[beat]` now also driven from the interpreter hook and from a real OS watchdog thread (`[beat] wd …`, every 3 s, writes fd 2) |
| `TESV_INI_TRACE=1` silently dropped | cfg table was 16 entries for a 47-key allowlist; now 48 + `_Static_assert` + explicit "ignored … capacity" message, table moved to `.bss` |
| BSA overlay took 170 s on a missing path | see the table below |
| D3D9 calls invisible to the host-call watchdog | thunks live at `0xfe000000`, below `WIN32_THUNK_BASE`; `RT_HOST_THUNK_MIN` now covers both (build pending measurement) |

### BSA index parse, measured with `[bsa-overlay] parsing … took N ms`

| stage | resolve 'NullStream' | worst archive |
|---|---|---|
| start | 170 770 ms | Cooked meshes 76 954 ms |
| folder records batched (256/folder, raw reads) | 108 620 ms | Cooked meshes 48 645 ms |
| second 32 KiB page window for folder names | **23 041 ms** | Cooked meshes 7 894 ms |

Root cause was cache thrash, not card speed: a single 32 KiB window served both
the folder-name block and the folder/file record tables, and the walk alternated
between them, so every element cost two window fills.

### Known, not yet fixed

1. Two archives are larger than 2 GiB (`Cooked meshes` 2887 MiB, `Cooked
   textures` 2242 MiB). newlib `lseek`/`off_t` here is 32-bit, so reads past
   2 GiB are suspect. Must be closed before texture-heavy loading is trusted.
2. Stack alignment: `[beat] … sp8=4` shows a 4-byte misaligned host stack, which
   garbles 64-bit varargs (`blocks=9.8e16`, `threads=4278255628`) and could
   corrupt `double` arguments across host calls.
3. `shell` reads `[Archive] sResourceArchiveList` as its builtin default; the
   cooked archives are only known to our overlay (`sdmc:/Skyrim/Skyrim.ini`).
   Aligning the profile INI is optional and not yet done.
4. No text console on the top screen (deliberate).

### Device artifacts

| file | bytes | SHA-256 |
|---|---|---|
| `sdmc:/cias/Skyrim_N3DS_tesv_dev29ai.cia` | 1 440 704 | `35c50745…2687` |
| `sdmc:/cias/Skyrim_N3DS_tesv_dev29aj.cia` | 1 440 704 | `da490286…8a32` (built + copied, not yet run: covers the D3D9 window in the host-call watchdog) |

`dev29ai` is the last measured one: overlay resolve 23 s, freeze at
`surface_unlock`.

### How to reproduce

```
tools/build.ps1 -Mode tesv -TesvGen 'C:\SkyrimN3DS_build\live_arm_check2\gen_aot328_floatwatch' `
  -MemProfile 96x24 -TesvArmSteps 2000000000 -Opt -O2 -Isolated <name> -Jobs 4
tools/build_cia.ps1 -Elf 'dist\Skyrim_N3DS_tesv_<name>\Skyrim_N3DS_tesv_<name>.elf' `
  -Out 'C:\SkyrimN3DS_build\cia_<name>\Skyrim_N3DS_tesv_<name>.cia' `
  -WorkDir 'C:\SkyrimN3DS_build\cia_<name>\work'
```

Device cfg (`sdmc:/Skyrim_N3DS.cfg`) as measured: `N3DS_CONSOLE=0`,
`N3DS_AUDIO=off`, `TESV_DIAG_PROBES=1`, `TESV_BEAT_MS=3000`,
`TESV_SLOW_CALL_MS=300`, `TESV_INI_TRACE=1`, `N3DS_IRC_CACHE_BYTES=4194304`,
`N3DS_IRC_CACHE_RECORDS=2048`.

### Next steps, in order

1. Rebuild + run with the D3D9 watchdog window; the `[beat] wd` line will name
   the stuck call (`inside=surface_unlock@fe00027c`) and `[slow]` will report
   how long it blocked. If `UnlockRect` never returns, instrument
   `unlock_surface`/`d9_texture_surface_unlocked` inside `d3d9_com.c`.
2. Get the first real `DrawPrimitive`/`Present` (`frames`,`draws` in the beat).
3. Close the 2 GiB `lseek` risk in `bsa_reader.c` (64-bit offsets).
4. Fix the host stack alignment (`sp8`) once frames are flowing.

### Repo state

Full host suite green at this commit: `234 passed, 0 diagnostic, 0 failed`.

### Update: gfxInitDefault() was missing (found by review, fixed)

`d3d9_citro3d.h` requires `gfxInitDefault()` before `d9_citro_open()`.  The
call was present in the upstream snapshot (line 488) and disappeared while
the `[init]` step markers were added, so the device ran the PICA backend
without gfx: libctru never starts the GSP event thread, and any
`C3D_FrameSync()` on the texture-upload/present path waits for VBlank
counters that are never updated.  That matches the freeze right after
`CreateTexture` (last dispatch `surface_unlock`).  Restored, with an
`[init] gfx ready` marker; `[pica] upload lvl=N WxH sync begin/done` now
brackets the wait for the first six uploads.

Two process notes for the next session:

1. The same commit that carried the device work also carried five files
   written as UTF-16LE by PowerShell redirection during a rebase conflict
   resolution.  GCC cannot compile those; they are repaired in `3f615d2`.
   Never resolve conflicts with `git show ... > file` in PowerShell - use
   python or `git checkout <commit> -- <path>`.
2. `n3ds_lift_runtime.c` keeps `last_call` set after the call returns, so a
   `last_call=fe00027c` in a dump does not prove the thread is still inside
   `surface_unlock`; only the `[slow]` line and the new sync markers do.

Artifact for the next run: `sdmc:/cias/Skyrim_N3DS_tesv_dev29ak.cia`
(1 443 264 B, `289cc9e9...27a5`).

### Update: dev29ak on hardware (gfx fix measured)

First run with `gfxInitDefault()` restored:

```
[init] gfx ready
[init] citro open begin
[init] citro open done gpu=0x8041fd0
[pica] upload lvl=0 8x8 sync begin
[pica] upload lvl=0 sync done
[beat] wd blocks=26198816 stall=24s … ip=00cd3605 last_call=ff000448
       inside=thunk ff000448@ff000448
```

* The VBlank theory is now **measured and rejected for this call**: the first
  `C3D_FrameSync()` returns (`sync begin` + `sync done`), so gfx/GSP is alive.
* The guest moved past the old freeze point: `blocks` 26 197 461 -> 26 198 816
  and `ip` changed from `00ce6b71` to `00cd3605`, so the `gfxInitDefault()`
  regression was real and its removal did block progress.
* The new freeze is inside a different host thunk, `0xff000448`.  That is
  `WIN32_THUNK_BASE + 4*274`, past the named shim table (`K` 182 + `C` 65),
  i.e. the unresolved-import trap window; the next step is to name it
  (`traps[t]` text, or `win32_unresolved_trap_text(274 - NDEFS)`) instead of
  guessing.  A trap call should fault with a diagnostic, so either the index
  arithmetic in the beat label is off or the call never reaches `trap_fn`.

## 2026-11-30 (later): renderer gate passed, engine reaches its present loop

### Where the device actually is now

A 43-minute device run (dev29an) reached the engine main loop and presented
**31 117 frames at ~17 fps with `draws=0`**:

```
[beat] wd t=2579s blocks=177799969 io=26.1MiB frames=31117 draws=0
[d3d9] Present: frame=31100 draws=0 refused=0 rc=0x0
```

No `BeginScene` is ever called, so nothing is rendered: the engine sits in its
window-message loop (`0x00cda6b8`: PeekMessage, vtable tick, `cmp [edi+0x68c],0`)
and presents an empty frame.  It is not a crash and not a deadlock.

### Fixes that moved it there (all committed)

| fix | evidence |
|---|---|
| `gfxInitDefault()` restored before `d9_citro_open()` (lost while the `[init]` markers were added) | `[init] gfx ready`, first `C3D_FrameSync()` now returns (`[pica] upload … sync begin/done`) |
| D3DX9_42 math shims (`d3dx_math_shims.c`: 9 exports) | the trap `unresolved import d3dx9_42.dll!D3DXMatrixMultiply` stopped; guest advanced 26.2M -> 40.9M blocks and started reading assets (`io=17.7MiB`) |
| BSA index parse: folder records batched, second page window for folder names | `resolve 'NullStream'` 170 770 -> 108 620 -> **23 041 ms**; worst archive 76 954 -> 7 894 ms |
| profile INI readable late in boot (descriptor I/O + `win32_ini_cache_preload`) | `[ini] cached "…SkyrimPrefs.ini" 3240 bytes`, `iSize W -> 400`, window 400x240, CreateDevice passes |
| cfg reader: 48-entry table, static assert, explicit capacity message | `TESV_INI_TRACE` stopped being dropped silently |
| log/console: unbuffered stderr, interpreter-driven beat, OS-thread watchdog with its own `sdmc:/Skyrim_N3DS_wd.log` and `t=` | on-screen `[t=…] blocks=… draws=…` on the bottom screen |
| one stdout writer, no `hang_dump()` from the watchdog | a timed dump + watchdog dump running together crashed the device (ARM11 dump 79) |
| intro: `sIntroSequence=`/`bPreloadIntroSequence=0` in `SkyrimPrefs.ini`; on 3DS a failed Bink decode yields an empty clip, not NULL | `[ini] Get "General" "sIntroSequence" -> ""`, no `[bink]` line at all |

### Instrumentation added for the next step

* `TESV_MENU_TRACE` is now allowlisted and enabled: the existing `[menu] enter`
  probes were silent before, so "no menu lines" proved nothing.  They print
  `mode/prog/inload/lstate/phase/singleton/flag94` for `0x00876f60` (StartMenu),
  `0x00876fc0`, `0x00876b90` and the other menu gates.
* `[trap] unresolved #N = DLL!name` right after `n3ds_boot_prepare()`, and
  `[trap] enter index=N name=…` as the first line of `trap_fn()`.
* `[pica] upload lvl=N WxH sync begin/done` around `C3D_FrameSync()`.

### Azahar (desktop) setup, current

`%APPDATA%\Azahar\sdmc` is the virtual card; `sdmc:/Skyrim` is a junction to
`C:\SkyrimN3DS_build\harness_skyrim`.  Kept in sync with the device:

* `cias/Skyrim_N3DS_tesv_dev29ao.cia` copied for a manual install;
* `Skyrim_N3DS.cfg` = the device cfg (`TESV_MENU_TRACE=1`, `N3DS_CONSOLE=bottom`,
  `TESV_INI_TRACE=0`, `N3DS_IR_CACHE_MB=8`);
* harness profile prefs got `[General] sIntroSequence=` / `bPreloadIntroSequence=0`
  and a trimmed `[Archive]` list (Interface, Textures, Misc, Shaders) with an
  empty `sResourceArchiveList2`;
* harness `LocalAppData/Skyrim/Plugins.txt` = Skyrim.esm + Update.esm (no DLC).

Azahar result so far: console on the bottom screen works, no faults, but at
`t=568s`, 111M blocks, `frames=0` there was **no `[d3d9] CreateDevice` at all** -
the run was still mounting every BSA and scanning plugins.  With the movie
skipped the engine takes the long load path and creates the device later.

### Measured speed (why iteration is slow)

| platform | interpreter rate | notes |
|---|---|---|
| New 3DS device | 100-130k blocks/s while loading, 45k in the frame loop | 70% of frame-loop wall time is inside host calls, `Present` dominant (~41 ms/frame average, bursts 0.7-1.5 s) |
| Azahar | ~195k blocks/s | only ~1.6x faster: the bottleneck is our interpreter, not I/O |

So Azahar is useful for behaviour and logs, not for speed claims.

### Next steps, in order

1. Rerun in Azahar with the trimmed archive list and read `[menu] enter`
   lines: they say whether StartMenu is reached and what the load state is.
2. Find why the engine presents without drawing.  Candidates: the UI never
   builds (fonts/config), or the menu state machine waits on a worker thread
   that our cooperative scheduler never runs (the dump already shows six
   suspended workers and one blocked on semaphore 504).
3. Cut the load phase: the engine parses BSA indexes in guest code, which is
   interpreter-bound.  Fewer archives (done), then AOT promotion of the hot
   addresses seen in the beats.
4. Present cost: split `FrameBegin` / blit / `FrameEnd` timing before changing
   `C3D_FRAME_SYNCDRAW` to a non-blocking frame.
5. Still open from before: 2 GiB `lseek` risk (Cooked meshes 2887 MiB, Cooked
   textures 2242 MiB) and the 4-byte host stack misalignment (`sp8=4`) that
   garbles 64-bit varargs.

### Artifacts

| file | bytes | sha256 |
|---|---:|---|
| `sdmc:/cias/Skyrim_N3DS_tesv_dev29ao.cia` | 1 447 360 | `f6022f61...6dbd1c92` |

Host suite at this commit: 235 passed, 0 diagnostic, 0 failed.

### First real device draws (dec02h, measured)

`dec02h` (HEAD `4ba892d`, exact host menu tree) is the first device run with
nonzero successful draws:

```
[d3d9] Present: frame=13400 draws=13399 refused=13399 tries=26798 rc=0x0
```

`draws` is `g.draw_calls` (successful submissions), `refused` is
`g.draw_refusals`, `tries = draws + refused`.  Before the fix every draw was
refused; the UI `ps_3_0` plan (`version=0xffff0300 stages=4 textures=0
flags=0x0`) reads `dcl_color`, which the generic TEV contract rejects
("vertex colour input ... not provided by the generic path").  `4ba892d`
validates such plans under the menu fixed-function contract
(`D9TEV_PLAN_MENU_FIXED`) and routes the compact 16-bit indexed form, so the
text/plan draws submit.

Still open on this path:
* the `00876f60` line is absent and `[cellprobe]` stays `singleton=0 view=0
  inload=1` - the draws are the loading-screen UI, not the main menu;
* the remaining refusals are the fixed-function shape batch:
  `indexed=1 type=4 compact_ready=0 text_menu=0 count=3012 n=10038 prims=3346`
  (no pixel-shader plan and outside the certified single-TEV subset), so the
  >4,096-vertex path is still refused for those shapes;
* `Guest fault at 64070040` still ends the loader thread: the diagnostic shows
  a 59-page / 236 KiB bridge at a ~96 MiB arena with ~1.4 MiB free, i.e.
  fragmentation at the heap cap, not the old 663-page bridge.  The startup
  probe (`dec02f`) reports the granted region/linear free space to decide
  whether a second guest page pool can be backed from the unused region.

No menu/frame claim without `00876f60` or a real menu state; `Present draws>0`
is measured, the main menu is not up.

### Second page pool removes the 64070040 bridge fault (dec02i, measured)

Profile `96x40` (heap 96, linear 40) and a 32 MiB guest page pool carved from the
linear heap.  Startup:

```
[mem] region=178 MiB free=35 MiB n3ds=1 heap=96 MiB linear=40 MiB arena=140 KiB linear_free=34776 KiB
[mem] guest page pool 32 MiB at 0x1460a000 (linear free 2008 KiB)
```

`64070040` is now served instead of fatal:

```
[guest] bridge 59 pages (236 KiB) at 64070040 access=237735 bytes
```

No `Guest fault` in a ~10-minute window; the loader thread survives; draws
continue (`Present: frame=10800 draws=10799 refused=10799 tries=21598`).
Newlib at `map step used=40 MiB` is `arena=80330752 used=79563096
free=767656` - the guest pages now come from both pools.

Still open: the fixed-function indexed shape batch
(`compact_ready=0 text_menu=0 count=3012 n=10038`), and the menu itself
(`00876f60` returns 0, `singleton=0 inload=1`; engine virtual t≈4.8 s at
~12 min wall, while the host menu path reached t≈42.8 s - the load needs a
long wall time at the current emulation rate).

Device dispatch mix at the loading-screen phase (dec02i hang dump):

```
[hang] dispatch tiers: aot=413213 slice_ir=2875295 container=18335
```

The slice IR dominates, not AOT: the device build uses a slice generator
(`TESV_SLICE_GEN`) whose hot functions are compiled into the slice, so the CRT
calls are not the `n3ds_rt_dispatch` entry the host fast-path measured.  Any
device speed-up must target the slice tier (or the generator), not only the
dispatcher.  The load wall time is also I/O/thread-wait bound: the engine's
virtual t sat at ~4.8 s for many wall minutes while `CreateIndexBuffer` and
file loads continued.

### Main menu reached on the device with real draws (dec02i, 2026-12-02 ~02:35)

Measured in Azahar (CIA dec02i, 96x40, 32 MiB page pool, exact host menu tree):

```
[menu] t=6213.591ms enter 00876f60 from=0069de0f mode=2/2 prog=0 inload=1 lstate=0 phase=0 singleton=00000000 ...
[menu] t=6248.396ms enter 008779d0 from=00a5dc8a ... phase=2 singleton=41e9c850 ...
[menupresent] frame=24000 singleton=41e9c850 view=424a0c10 flag94=0 mode=0/0 prog=0 inload=0 lstate=0 phase=2 tries=54635
[cellprobe] frame=24500 holder=541db5e0 cell=00000000 ws=00000000 grid=547b0118 singleton=41e9c850 view=424a0c10 inload=0 latch=0
[d3d9] Present: frame=24500 draws=24498 refused=32637 tries=57135 rc=0x0
```

So the device has the main-menu singleton (`41e9c850`) and GFx view (`424a0c10`),
`inload=0`, and 24,498 successful citro draws.  `00876f60` is the real WinMain
call site (`from=0069de0f`, `a0=1`) and the menu phase follows it.

Remaining on this path: the fixed-function shape batch is still refused
(`indexed draw exceeds the expanded 4,096-vertex limit`, `compact_ready=0
text_menu=0`), so some UI geometry is missing from the frame; the text/plan
draws succeed.  `cell=0` - the menu tree never loads the master, so
`MainMenuCell` needs the normal data path (separate question).

### Shape batch refusal named (dec02j) and fixed (5d06861)

`dec02j` (state fields) gives the exact fixed-function state of the refused
3,012-vertex/10,038-index batch:

```
[d3d9] indexed refusal: ... | c=1/2/1 a=2/2/1 uv=0 decl=1 fmt=0x0 t=0x0 second=1
```

colorop=DISABLE, alpha=SELECTARG1(TEXTURE), and **no texture bound**: solid
GFx shapes.  The old fixed-function plan required `t` and a texture, so the
compact 16-bit indexed path was never selected and the expanded path refused
>4,096 vertices.  `5d06861` builds the plan for an untextured draw
(textures=0, a TEXTURE source behaves like the primary/diffuse because D3D9
samples white) and tags it `D9TEV_PLAN_MENU_FIXED`, so the compact indexed
submit accepts the batch.  dec02k tests whether the refusal disappears and
whether the menu frame becomes visually complete.

### dec02k: shape batch submits; remaining refusals named (measured)

With the untextured fixed-function plan (`5d06861`):

```
[d3d9] Present: frame=28600 draws=57195 refused=20296 tries=77491
[menupresent] frame=22000 singleton=41e9c850 view=424a1810 ... inload=0 phase=2 tries=44491
[cellprobe] frame=28000 ... singleton=41e9c850 view=424a1810 inload=0
```

`indexed refusal` and `menu TEV refusal` are both 0; draws exceed refusals.
Remaining refusals are named:
* 14,762 x `menu indexed draw rejected by the backend`, whose first eight are
  `TEV apply ... flags=0x2 why=TEV stage 0 needs external constant c2 but the
  bank is absent/short`.  Cause: `draw_menu_indexed_text()` called
  `d->ops.draw_menu_indexed(..., state, NULL)` and dropped the TEV constant
  bank.  `27eda64` passes `d->tev_constants` through.
* 7,379 x `pixel plan ui.ps.6fef9f9b: pass 0 texture stage 0 is not bound`
  (the engine draws that plan with no texture in stage 0).
* one shader rejected (`rcp source r5 ... no per-pixel reciprocal`).

`[d3d9-capture] first-draw capture enabled` is logged but no capture file was
written; `pica-lab/captures` still holds only the old fill test.

### dec02l: constant bank fix collapses the refusals to one class

```
[d3d9] Present: frame=24900 draws=55988 refused=3096 tries=59084
[cellprobe] frame=24500 ... singleton=41e9c850 view=424a0c10 inload=0
menu draw refused=0  menu indexed draw rejected=0  indexed refusal=0
texture stage 0 is not bound=3154
```

The user's screenshot at this stage shows the 3DS top screen with two large
triangles in the upper-left, a single "D" glyph near the centre, and the
Azahar console log on the bottom screen repeating the one remaining refusal.
So the device is rendering real menu-phase geometry and text; the remaining
`pixel plan ui.ps.6fef9f9b: pass 0 texture stage 0 is not bound` (3,154) is the
last named refusal class.  The plan samples stage 0 while the engine binds no
texture; the next candidate is a default white sampler (as D3D9 does for an
unbound stage) or the menu scene's render target that the plan expects.

No capture file was written even though `[d3d9-capture] first-draw capture
enabled` is logged.

### Next visual step: unbound stage-0 sampler (5cfe775)

The last refusal class is a plan that samples stage 0 while the engine binds no
texture.  `5cfe775` creates a 1x1 A8 white `NativeTex` in the citro backend and
substitutes it for stage 0 when the plan samples and the device texture is
absent; the COM plan gate lets stage 0 pass (stage 1 still needs a real
binding).  dec02m measures whether the 2,762 refusals disappear and what the
frame looks like.  The remaining `rcp source r5` shader is a separate,
single-draw PICA TEV gap.

### dec02m white sampler: negative, and it names the real texture-pressure wall

dec02m (white stage-0 sampler) removed the `texture stage 0 is not bound`
refusal but every draw was then refused with:

```
[d3d9] SetTexture: 2D texture rehydration inside BeginScene/EndScene is not implemented
[d3d9] DrawIndexedPrimitive: menu indexed draw rejected by the backend
Present: frame=21000 draws=21000 refused=20998 tries=41998
[cellprobe] singleton=0 view=0 inload=1
```

The user's screenshot shows a black screen with those messages.  dec02l
(`draws=54388 refused=2696`, visible triangles + glyph) remains the best
measured menu frame.

Root cause chain: the GPU-side texture cache budget (`N3DS_TEX_GPU_LIMIT=6M`)
and the 32 MiB pool inside the 40 MiB linear heap leave only ~8 MiB for citro
textures; textures are evicted, and rebinding a MANAGED texture inside a scene
needs `rehydrate_texture()`, which refuses because the CPU->GPU upload requires
the frame closed (`d->scene`).  dec02m's pool line `linear free 6617 KiB`
(vs dec02i `2008 KiB`) shows how variable that free space is.

Next profile test (not run): `96x48` (linear 48, pool 32 leaves ~16 MiB) with
`N3DS_TEX_GPU_LIMIT=12M` (and possibly `N3DS_TEX_GUEST_LIMIT=16M`), to stop the
evictions/rehydration.  A code alternative is a deferred rehydration queue that
uploads at EndScene and binds a placeholder for the current draw.

### dec02n (96x48, GPU budget 12M, tex 16M): rehydration gone, menu stays up

```
[mem] guest page pool 32 MiB ... (linear free ~16 MiB expected)
SetTexture rehydration = 0
Present: frame=22100 draws=45328 refused=849 tries=46177
[cellprobe] frame=22000 ... singleton=41e9c850 view=424a1810 inload=0
```

The GPU-budget/linear fix removed the eviction/rehydration refusals entirely.
The menu state persists with 45k real draws.  The remaining refusals are a
vertex-shader variant:

```
[d3d9] menu.generic.vs: texgen c4/c5 were never uploaded; D3D9 default zeros give texcoord0=(0,0) (constants_mask=0xf)
[d3d9] DrawIndexedPrimitive: menu.generic.vs: menu.generic.vs member is not the fixed CPU transform (position dp4 c0..c3 + texcoord/color passthrough)
```

i.e. that VS member generates texcoords from c4/c5, so `menu.backend_cpu_safe`
is false and the shapes drawn with it are refused (382 named lines).  The next
renderer step is either to certify that VS member on the CPU texgen path (and
source c4/c5, which the engine does not upload via SetVertexShaderConstantF)
or to fall back to the vertex TEXCOORD0 for those shapes.

### Where the last menu.generic.vs refusal lives

`vs_cpu_safe()` in `source/d3d9_menu_shader_runtime.c` certifies the menu VS
member.  It expects the four position writes (dp4 with c0..c3, one component
each) and for texcoords exactly one of:

* `mov oT0.xy, vTEXCOORD` (passthrough), or
* two dp4 writes to `oT0` with c4/c5 (GFx texgen, rows 0x3).

The refused member (`menu.generic.vs`, `backend_cpu_safe=0`, 382 named lines)
does not match that shape; `menu_vs_state()` then refuses the draw with
"member is not the fixed CPU transform".  The c4/c5 note ("never uploaded,
D3D9 default zeros give texcoord0=(0,0)") is only a logged observation on the
texgen path (`constants_mask=0xf`) and is not itself the refusal.

Next renderer step: extend `vs_cpu_safe()` to the member's actual texcoord
write shape (likely dp4 into a temp followed by a mov, or c4/c5 rows written
separately), or bind the vertex TEXCOORD0 as the fallback UV.  Until then the
shapes drawn with that VS member are refused and the frame stays black behind
the working text/plan draws.

### Goal update (2026-12-02 ~05:15): real MainMenuCell next

The GFx menu milestone is measured, but the user needs the real MainMenuCell
(the menu's 3D cell).  The menu tree never loads the master (`cell=0`), so the
next run uses the FULL tree `E:\azahar_sd\Skyrim` (249,371,467 B master, 9
BSAs) with the installed dec02n (96x48, 32 MiB page pool, bridge/plan fixes)
and cfg `TEX_GPU=12M`, `TEX_GUEST=16M`, IR8, target 12, swap 32, map=1.
The pool removed the old `64070040` OOM, so the normal data path is feasible.

Watch: `release h=504`, `[cellprobe] cell/ws/grid`, `inload`, any
`MainMenuCell` load line, the first `Guest fault`, io.  Only a real
`cell != 0` (or an explicit MainMenuCell load line) plus the menu/draws counts
as the cell milestone.  Door A/B (trim+MainMenuCell vs full master) only after
the cell path proceeds.

### Riverwood cell run (2026-12-02 ~05:4x, active)

Tree `E:\azahar_sd\Skyrim_riverwood`: the 7,324,358 B trim master + all nine
full BSAs (hard links), loose interface/meshes/shadersfx/Strings/textures,
`Plugins.txt=Skyrim.esm`, `ir`, full-tree exe/DLL/flags.  Documents
`Skyrim.INI` has `sStartingCell=RiverwoodSleepingGiantInn` plus the 7+2
archive list; the root and LocalAppData INIs carry the same archive list.
CIA dec02n (96x48, 32 MiB pool), cfg TEX_GPU=12M/TEX_GUEST=16M, IR8,
target 12, swap 32, map=1, no sync.  4 h run.

After ~76 min host the run is in the slow init (`[menu] t=4988.191ms enter
00649820`, virtual t~5.0 s), `Present: frame=1600 draws=3197 refused=0`,
`[cellprobe] holder=0 cell=0 ws=0 grid=0 inload=1`, io 34.4 MiB, no
`[ini] sStartingCell`/`0x6982c0`/`release h=504` line yet.

Note on the trim master: the literal `RiverwoodSleepingGiantInn` and
`MainMenuCell` ASCII strings are absent (`SleepingGiant` only appears inside
`MerchantRiverwoodSleepingGiantChest`), which is consistent with those records
being stored with the compressed flag (0x40000) - the engine decompresses them
itself, so only the runtime `[ini]`/`0x6982c0` lines decide whether the cell
resolves.

`afa931f` adds the bounded `[menu-vs] unsafe` token dump; dec02o is being built
from it (96x48) for the post-cell full-visual work.

### Riverwood run progress past release h=504 (measured)

```
[menu] t=4988.191ms enter 00649820 ...
[menu] t=7500.831ms enter 0078a0a0 ...
t_delta_649820_to_78a0a0_ms = 2512.64
[sync] release h=504 count=1 thread=9 caller=00a59851
[cellprobe] frame=71500 holder=541d4ce0 cell=00000000 ws=00000000
            grid=551e41a0 singleton=0 view=0 inload=1
[d3d9] Present: frame=71600 draws=143197 refused=0
```

The init delta is 2,512.64 ms on this run (the earlier menu-tree runs measured
~4,230 ms) - the Riverwood tree/BSA/container mix is faster here.  The pool
post fired, the player holder and a nonzero grid exist, 143k draws, but
`cell=0`, `ws=0`, `inload=1`: the engine is still loading and the
`sStartingCell` gate (`0x6982c0`) has not been traced yet.  No cell claim.

### Riverwood gate fired with the full cell name (measured)

```
[menu] t=10890.227ms enter 006982c0 from=0069dda4 ... inload=1
[menu] gate s0=500432cb len=25 "RiverwoodSleepingGiantInn" s1=... len=0 "" s2=... len=0 ""
```

`RiverwoodSleepingGiantInn` is 25 characters (9+8+5+3), so len=25 is the full
value, not a truncation.  After the gate the engine loads world/cell assets
(`DATA\TEXTURES\blood\decalsbloodsplatterblend01.dds`, `effects\fxsteamthinanim.dds`,
gradients) with `Present: frame=88900 draws=177797`, while `[cellprobe]` still
reads `cell=0`, `inload=1`.  That is the cell/world load in progress; the
`menu.generic.vs` refusals in the same window are the loading-screen 3D
members (the full-visual work).

### Door A/B readiness (cell path)

Door A (running): `E:\azahar_sd\Skyrim_riverwood` with the 7,324,358 B trim
master as `Data\Skyrim.esm`, the nine full BSAs and the identical loose assets,
Documents INI `sStartingCell=RiverwoodSleepingGiantInn`.

Door B (ready to switch): the same tree with `Data\Skyrim.esm` replaced by the
full 249,371,467 B master (hard link from `E:\azahar_sd\Skyrim\Data\Skyrim.esm`);
every other asset, the INI, cfg and CIA stay identical, so only the record data
source changes.  Run B only after A's cell path is proven (cell != 0 or the
`004352d0 from=0074716e` load call plus the cell state).

Current A state at ~06:09: `[cellprobe] frame=98000 ... cell=0 ws=0 grid=551e41a0 inload=1`,
`Present draws=201210 refused=14345`, no new `0x4352d0` (only the init one at
t=4974.210ms from 0x69db0a), no fault.  The world textures keep loading.

### First real `cell != 0` (Riverwood, measured) and the OOM that followed

```
[cellprobe] frame=99125 holder=541d4ce0 cell=552078f0 ws=00000000
            grid=551e41a0 singleton=00000000 view=00000000 inload=1
[mem] VirtualAlloc commit: 5468 KiB promise at 4275c000 caller=00a4f876
[guest] backing nomem: swap_block used=39914603 limit=96468992
        ... page=1073741824 swap=10968 slab_valid=1
Guest fault at 4275c080: guest memory backing failed: out of memory
[guest] map ... slab_backed=<garbage> meta=1 ... (per-slab lines sane)
[guest] newlib arena=100528128 used=99354696 free=1173432
```

The cell pointer is nonzero for the first time on the device (single probe at
the fault frame; `ws=0`, `inload=1`, no cell name logged - not yet a claim).
The fault is host-heap exhaustion: newlib used ~99.3 of 100.5 MiB with guest
used only 39.9 MiB (~60 MiB runtime), and `guest_swap_block` could not
calloc 4 KiB.  The aggregate `[guest] map` fields are garbage while the
per-slab lines are sane, so the swap/accounting structs look corrupted; the
swap store (32 MiB compressed budget) lives in the same newlib heap.

Next experiment: same tree/CIA with `N3DS_SWAP=0`, `TEX_GUEST=8M`,
`TEX_GPU=8M` - one variable (swap) - to see whether the cell probe persists
and whether the OOM/garbage disappears.  `dec02p` (96x48, VS fog fix, commit
2793602) is being packaged for the post-cell 3D-menu visual test.

### Runtime memory: the COM object table was 10.94 MiB of the gap (e8954bb)

The ~59 MiB `newlib_used - guest_used` gap is now attributed (ILP32 layout of
the real TUs).  The largest single item was not in any mem-tag field: the COM
object table, 8192 lifetime slots x 1620 B `Obj` = 13,271,040 B.  Every slot
carried shader-only state (`D9TevProgram tev`, `D9MenuShaderMatch menu`,
`menu_backend_why[224]`) and a 16-entry private-data array.

`Obj` is now 220 B (896 B side object only for VS/PS; private data on first
`SetPrivateData`): 8192 slots cost 1,802,240 B, saving **11,468,800 B =
10.94 MiB**, minus ~896 B per shader object.  `_Static_assert(sizeof(Obj)<=256)`
on 32-bit; ARM ELF shows `calloc(8192,220)`.

Also measured (ILP32): `D9Device` 1,440,840 B; IR decode 9,961,472; IRC index
1,477,176 (matches the device `irc_bytes`); slab metadata 3,850,091 at init;
BSA index ~1.4 MiB + 288 KiB page cache; BSA range cache cap 8 MiB; D3DX
surface shadows <=8 MiB; stream off on device.

New `mem tag=` fields: `d3d9_obj_table`, `d3d9_obj_slot`, `d3d9_obj_live`,
`d3d9_device`, `d3d9_surface`.

Prediction (structure sizes, not a device result): init `newlib_used`
30.22 MB -> ~19.3 MB on the next device build.  Texture policy (raise
TEX_GPU_LIMIT / drop MANAGED CPU stores after publish) waits for the
cell-fault `mem tag=` with `tex_guest/tex_gpu/swap_compressed/bsa_range_cache/
d3d9_surface`.

## CURRENT STATE 2026-12-02 10:52 (read this first)

### Goal
Real cell on the device in Azahar (Riverwood via `sStartingCell`, MainMenuCell if
the full path proceeds) and the full menu visual (3D background/logo).  Nothing
is claimed without real device lines.

### Menu milestone (measured, done)
`dec02i/dec02k/dec02l/dec02n`, exact host menu tree, 96x40/48 + 32 MiB page pool:
```
[menu] enter 00876f60 from=0069de0f            (dec02i)
[menupresent] frame=22000 phase=2 singleton=41e9c850 view=424a1810 inload=0
[d3d9] Present: frame=24500 draws=54388 refused=2696
```
`dec02l` best frame: `draws=78388 refused=8696`.  The visible frame shows real
geometry + text; the 3D background was refused (now fixed on the host, below).

### Cell progress (measured)
* First nonzero cell: `[cellprobe] frame=98973/102521 holder=541d4ce0 cell=552078f0`
  (single probes at the fault frame; `ws=0`, `inload=1`; the cell name is not
  logged).
* The engine enters the cell load: `[menu] enter 004352d0 from=0043a3b9 a0=1`
  (dec02t, immediately before the fault).  The gate `006982c0` receives the full
  25-char `RiverwoodSleepingGiantInn`.
* The fault is host-heap exhaustion (newlib), not the guest budget:
  dec02t `newlib_used=95,050,392 / free=1,619,304`, `guest_used=46,795,883`;
  the fault moves with each memory fix (4275c080 -> 42cb0fa0 -> 42f61500).
* `[guest] map` aggregates are now sane - the old garbage was the AAPCS
  stack-alignment bug in `win32_hostctx.c` (HCTX_ARM_FRAME 104 vs 100 restore:
  every worker context SP was 4-mod-8; newlib's 64-bit `va_arg` misread).  Fixed
  with `HCTX_ARM_FRAME=100` + static assert; `[guest] map check sp8=...` added.

### Memory work (measured; the cell wall is the ~48 MB runtime)
| item | before | after | mechanism |
|---|---:|---:|---|
| COM object table | 13,271,040 | 1,802,240 | `Obj` 1620 -> 220 B (lazy shader/private side objects) |
| IR decode | 19,922,944 | 9,961,472 | per-arena pins, in-place arena reuse, per-arena retired free |
| swap table | ~4,194,304 | ~0.26 MB | tombstone rehash; table in linear |
| swap blobs | 28,759,756 newlib | ~20.8 MB newlib + 8 MB linear | blobs >=512 B in linear (`N3DS_SWAP_LINEAR_MB`, default 8) |
| MANAGED CPU stores | up to 16 MB | ~1-9 MB live | `N3DS_TEX_RELEASE_MANAGED_STORE` (device default on) |

Current run `dec02u` interim (frame 28000): `newlib_used=63,045,864`,
`guest_used=31,464,555`, `swap_tab_bytes=524,288`,
`swap_blob_linear_bytes=8,387,931`, `irdec_bytes=18,350,080` (arena+slots+retired
8.39 transient), `linear_fail_n=0`.  The IR `retired` should free per arena; if
it persists at the fault, fallback `N3DS_IR_CACHE_MB=4` (~9.2 MB worst case now).

### Renderer / full visual (host-measured, device test pending)
* 46 PICA VS programs; the 3D fog family (`lit.vs.19a5aa4f` + `bfb524a4`
  Update.bsa wind tier, `cd34e497`/`48dd9028` paired-PS carriers) now emits and
  draws; host `frame=2600 draws=4648`, 2531 verified PICA VS submissions, zero
  `member is not the fixed CPU transform`.
* `rcp` shader is a measured blocker: `shadersfx\lighting\059\p401.fxp` (440
  words: rep/texld/rsq/rcp/pow/cmp/lrp); PICA TEV has no per-pixel reciprocal.
  Needs a fragment program or a lookup texture.
* Device artifacts packaged and uninstalled: `dec02r` (96x48, cd34/48dd).

### Next steps
1. Finish `dec02u` (4 h): does the cell pass the old fault point and repeat
   `cell != 0` with `ws`/`inload=0`?  Fallbacks: `IR_CACHE_MB=4`,
   `SWAP_LINEAR_MB=4/0`.
2. Menu-tree device run with the dec02r/dec02u line (3D fog/background).
3. Door A/B (trim vs full master, identical assets) after the cell path is
   proven.
4. `rcp` fragment path.

### Planned shutdown
The PC is scheduled to shut down at **2026-12-02 22:52** (12 h from 10:52),
which will also stop the Azahar run in progress.

### Artifacts / hashes (latest)
* `dec02u` CIA `f857b3c3...`, app `30ca73d0.app` / `c9e81966...`
* `dec02t` CIA `ef9e2b2d...`; `dec02s` `841f26e9...`; `dec02r` `266a2437...`
* Remote `main` at the commit that carries this section.

## Continuation 2026-12-03 (late morning): host cell harness state + dec03b CIA

### Host cell replay: the 0xa0 wall moved past the load gate (measured)

Invocation notes that cost a restart each when wrong (`tools/run_cell_probe_budget.ps1`):

* `-TesvExe` must point at the **original guest PE** (`harness_skyrim/TESV.exe`).
  Passing the host build `tesv_slice.exe` dies in 0.7 s with
  `load: TESV.exe: invalid PE32 image` (the runner maps arg 1 as the guest PE,
  `tesv_slice_main.c` `n3ds_boot_add_file(&b, "TESV.exe", exe, 0)`).
* `[cellprobe]` needs `-SetEnv TESV_CELL_PROBE=1` (the host d3d9 null backend
  reads the env; the runner does not set it itself).
* The engine reads the INI from `-TesvRoot`'s `Documents/My Games/Skyrim`
  (`[ini] file ... -> C:\SkyrimN3DS_build\harness_skyrim/Documents/...`).
  The run dir's own `Documents/` copy is not what host runs read.

Fixed-harness state (`harness_skyrim`, MESG trim as `Skyrim.esm`, 7+2 archive
list now including `Skyrim - Update.bsa` — the previous list missed it while
`Update.esm` was active):

* hybrid gen (81 AOT + 27,099 IR), Budget 512 MiB, D3d9BudgetMB 512:
  the old ~4,400 wall is **gone**. Two clean runs passed it (frame 14,000 /
  16,500, killed at the time budget, no fault); one full run
  (`cell_hybrid5.err.log`) hit the 0xa0 fault at **frame=15580**,
  `guest_used=141.0 MB` of the 512 MiB budget — so the deref is
  **timing-dependent** (a race around the actor-3D init), not a fixed wall.
  The cell-load gate `004352d0` fires in the faulting run
  (`[menu] t=698.871ms enter 004352d0 from=0043a3b9 a0=1`, twice more from
  `0074716e`/`00641b68`) and the fault lands **after** it — same first-cause
  (`[TESNPC+0xC4]` NULL deref at 0x42f138).
* In the runs that survive the wall: `holder=541d4920`, `grid=54d87e68`
  appear from ~frame 6000, `cell=0`, `inload=1`, `prog=0`, `latch=0` — the
  engine allocated the world grid but the load thread has not advanced
  (`prog=0` through frame 16,500). On the device the first `cell != 0`
  arrived only at frame ~99k (dec02u), so a host verdict needs a multi-hour
  run, not 25 minutes.

Static side: the TESNPC ctor `f_563390` stores 12 MI vtables (0x10A5964
family) but never touches `+0xC4`; the field is filled later (member ctor or
the actor-3D load path). Container-entry writer `f_569C60` region writes
`[x+0xC4]=edi` and tests bits 26/27 of `[edi+0xA0]` — the object stored at
`+0xC4` carries a flags dword at its `+0xA0` (bit 1 = "3D loaded"-style flag).

### Device track: dec03b CIA built and installed (Azahar)

* `tools/build.ps1 -Mode tesv -TesvGen C:\SkyrimN3DS_build\analysis\gen_dec03_hybrid
  -MemProfile 96x48 -Isolated dec03b -Jobs 2` **plus `$env:TESV_ARM_STEPS="0"`
  (unlimited)** — the default 2e6 block budget is fatal for the menu path.
  Verified with the CIA_INSTALL.md trick: pattern 0x001e8480 absent from
  `build_dec03b/tesv_slice_main.o`.
* CIA `C:\SkyrimN3DS_build\cia\dec03b\Skyrim_N3DS_tesv_dec03b.cia`
  (1,499,584 B, title 000400000F0D5900, exheader 178MB/804MHz/L2).
* Installed in-place into the Azahar SD title dir
  (`sdmc/Nintendo 3DS/.../title/00040000/0f0d5900/content/`): replaced
  `00000000.tmd` + wrote `479255b4.app` (dec03b content id from the TMD
  record; NCCH at cia offset 0x3900, 1,469,952 B, sha256 `1f044011...`,
  matching the TMD content-record hash). Backups of the dev30 install kept
  next to it (`*.bak_dev30`). Azahar boots it headlessly:
  `LoadSectionExeFS: Attempting to load logo from the ExeFS`, no system-mode
  error.
* `sdmc:/Skyrim/tesv_cell_probe.flag` + `tesv_d3d9_budget.txt` (512) created;
  `sdmc:/Skyrim_N3DS.cfg` moved to the dec02n/u 96x48 cfg (TEX_GPU=12M,
  TEX_GUEST=16M, RELEASE_MANAGED_STORE=1, SWAP_TABLE_LINEAR=1, SWAP=1/32M,
  SWAP_LINEAR=8, GUEST_TARGET=12, IR8).
* Azahar device run started 2026-12-03 10:53 (`run_azahar_engine.ps1 -Name
  dec03b_cell -TimeoutSec 5400`). Boot: `LoadSectionExeFS: Attempting to load
  logo from the ExeFS`, no system-mode error. `[beat]` heartbeats show the
  boot loop decoding IRC records (hundreds of thousands) with frames=0 —
  same early-boot shape as the dec02 runs.

NOTE: the 2026-12-03 morning session wrote the MESG trim into the junction
target, i.e. the real Steam `Data/Skyrim.esm` is now the 7,324,228 B trim; the
original 249,371,467 B master is kept next to it as `Skyrim.esm.full`. Restore
with `cp Skyrim.esm.full Skyrim.esm` if Steam is to be used for play.

### Azahar dec03b run: boot stall, then fault 0x30 (measured)

The 10:53 Azahar run of `479255b4.app` (hybrid gen on device, first one)
exited early (11:04, ~11 min in, `exited_early=True`, `startmenu=0`,
`present_lines=0`):

```
[beat] wd t=1516s blocks=143576149 ... ip=00c8fc90 last_call=00c8fc90
       tiers=5240051/11834832/1052893 irc=0/0/0 inside=-   (host ms frozen)
[guest] unmapped addr=00000030 bytes=4 last_call=00c8fc90
        irc_fn=00fb5f30 irc_block=00fb5f4c ir_ip=00c8fc90
Guest fault at 00000030: unmapped guest memory
mem tag=fault frame=0 ... guest_used=30.6 MB guest_peak=34.7 MB
        guest_limit=96.5 MB guest_regions=2
```

Two device-only facts: the boot loop froze on one address (`ip=00c8fc90`,
watchdog beats with a frozen `host=` value and a garbage `stall=`), and
`irc=0/0/0` — the device IR cache held **zero records** even though
`sdmc:/Skyrim/ir/tesv.irc` is present and byte-identical to the host
container (md5 `bd12c39a...`). The host beats of the same build show
`irc=300697/12268/10220`, so this is a device-side IRC load or cache miss
shape, not a missing file. Next device experiment: rerun with the 27k-AOT
gen (`speed_dec03` line, no IR dependency) or add `N3DS_IRC_ENABLE=1`
explicitly to the cfg; compare `irc_bytes` in the first `mem tag=`.

### dec03c: device-hot AOT + deterministic 15580 repro (measured)

* The dec03b Azahar `irc=0/0/0` was an artifact of the broken first install
  (bad NCCH extraction); with the corrected install the device IRC loads
  (`irc=330444/12268/10220`, matching the host shape).
* Device wd-profile of dec03b (free `ip=` samples over the whole run):
  `00f5372d` 225, `006ebdfe` 165, `00aff168` 29, `004202b9` 20. `f_F5372D`
  is a byte-wise CRT string loop; owners of the other two hot blocks are
  `0xaff120` and `0x4202a0` (tiny leaf functions, absent from the host
  top-400).
* `dec03c` = sel_dec03b (AOT 86 = previous 81 + forced
  F5372D/F53EBD/C8FC90/6EBC10/A4A070), same slice, `TESV_ARM_STEPS=0`,
  96x48. CIA `C:\SkyrimN3DS_build\cia\dec03c\...` (1,503,680 B, id
  603b2957, TMD hash verified). Boot pace unchanged in Azahar
  (blocks/second ~equal to dec03b) — the emulated ARM boot loop itself is
  the cost, not the byte-loop alone.
* Host side: **two independent full runs faulted at exactly frame=15580**
  (`cell_hybrid5.err.log` twice, 0xa0, after the `004352d0` gate) — the
  repro is now deterministic; the fault dump shows the saved `this` at
  `42a7f0c4` carrying "Male"/".hkx" (skeleton path holder). The earlier
  "timing-dependent" note was wrong: the no-fault 16,500 run was killed
  before the wall.

### Device 0x30 fault: full attribution captured (TESV_FAULT_REGS on device)

Added `TESV_FAULT_REGS=1` + `N3DS_PC_RING=1` to `sdmc:/Skyrim_N3DS.cfg`
(all three keys are in the `n3ds_env_cfg` allowlist; no rebuild needed). The
11:44 dec03c rerun reproduced the same device death at ~11 min and printed:

```
[guest] unmapped addr=00000030 bytes=4 last_call=00c8fc90
        irc_fn=00fb5f30 irc_block=00fb5f4c ir_ip=00c7f0fa
[guest] fault thread=1
[guest] stack code words: +000=00c7f105 +01c=00c7f387 +024=00c74bd8
        +078/+08c/+0c0=00a4ec70 +0ac=00a4edf3 +0f4=00a48e1e ...
```

Return chain (owners via tools/cell_dis.py against the mapped image):
`f_C8FC90(this=NULL)` reads `[this+0x30]` -> fault 0x30; called from
`f_C7EFE0` (ret 0xc7f105) <- `f_C7F2D0` (ret 0xc7f387) <- `f_C6D380`
(ret 0xc74bd8) <- `f_A4EAC0` <- `f_A48D60` — **the heap allocator**
(the same wrapper that allocated the TESNPC in the 0x164 factory).

Context at the fault (`mem tag=exit`): `newlib_used=49,341,376` of
`newlib_arena=49,426,432` (free 83 KiB, keepcost 2.4 KiB, largest 82 KiB),
`guest_used=30.6 MB / 96.5 MB`, `linear_free=0`, `swap out=2821 in=805
incompressible=137 unsafe=372`, `frames=0`.

Reading: the device boot grinds ~135M blocks (~11 min in Azahar) and
exhausts its newlib arena; the crash is inside the allocation path walking
a NULL descriptor. **Anomaly to chase next: `newlib_arena=49.4 MB` while the
build is 96x48** (dec02u measured `arena=100,528,128` at 96x48) — half the
expected heap. Candidates: the 32 MiB guest page pool carving the OS heap
area, the IRC/index mappings, or the 96x48 define not reaching the device
allocator init. Check `[mem] guest page pool`/arena init lines in the next
run's stderr before the boot loop starts.

### Low-cache control run (dec03c_lowmem): the arena ceiling is structural

cfg experiment (no rebuild): IR_CACHE_MB 8->4, SWAP_LINEAR_MB 8->4,
GUEST_TARGET 12->8, TEX_GUEST 16M->8M. Result: same death, same chain
(`0xc7f105/0xc7f387/0xc74bd8`, `f_C8FC90(NULL)`, thread 1), earlier:
`newlib_used=44.36 MB`, **`newlib_arena=44,445,696`** (free 85.6 KiB,
largest 82 KiB), `guest_used=27.1 MB`, swap `incompressible=861 unsafe=2986`
(ratio degraded to 2.51 with less swap-linear room).

Conclusion: reducing caches does NOT extend the newlib arena - the boot
consumes ~44-49 MB and the arena stops growing at ~49 MB regardless, then
an allocation-path walk hits a NULL descriptor. The ceiling is structural,
not a cache-size problem. Next lever (code, not cfg): the arena/sbrk growth
versus the in-region VA reservations - the boot's `VirtualAlloc reserve
262144 KiB at 0x40000000` overlays the 178 MiB region the newlib heap also
lives in, so lazy-backed guest pages sit ahead of the arena break. dec02u's
`arena=100.5 MB` shows 100 MB arenas are possible on this profile; find what
changed since (git log around the va-reserve/page-pool introduction) and
either move the guest VA map out of the app region or bound the reserve
below the arena break path.

### Device 0x30 root shape: an unregistered interface, not OOM (PC ring, measured)

The fault PC ring names the exact path (thread 1):

```
pc=00c91fdd ecx=540fec80 eax=540fecc0   # registry table walk
pc=00c91ff9 ecx=547dc7c8 eax=00000000   # entry slot reads 0
pc=00c923bd ecx=00000021 eax=00000000   # "interface type 0x21" lookup -> NULL
pc=00c7f0fa ecx=00000021 eax=00000000   # f_C7EFE0 passes it on unguarded
pc=00c8fc90 ecx=00000000                # reads [this+0x30] -> fault 0x30
```

`alloc_failures=0` and `os_region_free=29.5 MB` at death: no malloc failed and
the region had room, so the lowmem/arena-ceiling theory above is demoted - the
NULL object is an **unregistered interface (type 0x21)** in the late-boot
registry, and `f_C7EFE0`'s NULL-check (visible in the disasm at 0xc7f0ef,
misaligned view) does not cover this call site. Two candidate fixes:
(a) find what registers the 0x21 handler on PC and why the device path skips
it (likely a shim/import the registration depends on returning the wrong
thing), or (b) guard the call site the way 0xc7f0f2 does elsewhere. Either
way the search is now a 2-function static read (0xc923bd's table + who fills
type 0x21), not a 3-hour emulator grind.

Cost of the next device iteration is bounded: the fault fires at ~11 min in
Azahar deterministically, with full attribution armed (TESV_FAULT_REGS +
N3DS_PC_RING in the cfg). Host replay hits its own 0xa0 wall at frame 15580
in ~14 min with the same attribution.
