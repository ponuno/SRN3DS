# Native ARM data path: PC-prepared cells for the console engine

Status: **plan + first measured facts. No loader implemented, no device run.**
Written 2026-11-30, after the host slice reached `StartMenu` (`docs/HANDOFF_NEXT.md`).

## 1. Why this path

The console cannot afford the PC's data pipeline: the current host slice needs
~293 s of guest work to reach `StartMenu` even with 881 AOT functions, and the
same phase on the device is hours.  The plan is not "run the PC pipeline
faster".  The plan is:

* the **PC** reads the plugins once (ESM/ESP in load order), resolves
  overrides and emits a compact, engine-independent **cell package**;
* the **console** opens that package with native ARM code, loads only the
  resources of the requested cell, and materialises game objects on demand;
* the **existing lifted engine** keeps the logic that defines the game (quests,
  scripts, inventory, world state, saves) and looks objects up by FormID as it
  always did.

## 2. Measured facts that shape the design

1. **The ESMs are present and the engine opens them.**  `harness_skyrim\DATA`
   contains `Skyrim.esm` (249,371,467 B), `Update.esm`, `Dawnguard.esm`,
   `Dragonborn.esm` and `HearthFires.esm`.  The log shows the engine opening
   them (it first tries `DATA\DATA\<name>`, fails, then opens `DATA\<name>`).
   They do not show in the `[io] path` table because the engine memory-maps them
   and that table counts `ReadFile` only.  **Correction:** an earlier version of
   this section said "no ESM at all" after a failed recursive search; the files
   are there and the claim was wrong.  Consequence: the 293 s **does** include
   the ESM pass, and its work is spread over the container/string layer
   (0xa3-0xa5, 55% of profiled blocks), not the record handlers alone
   (0x9a-0x9f, 0.9%).  That is consistent with the native-loader goal: the cost
   is in materialising the data, not in a single parser function.
2. The real data is available for the PC side:
   `D:\Skyrim\Data\Skyrim.esm` (249,371,467 B) and `Update.esm` (1,518,686 B).
3. The engine's own cell change is `0x43a120(cell, &pos)`; the "start in this
   cell" gate is `0x6982c0`, which returns 0 when `sStartingCell` resolves and
   then skips the whole `0x876f60` StartMenu block (`docs/WORLD_ENTRY.md`).
   Form lookup by editor ID is `0x451b60`; the player/world holder is
   `[0x1b2e864]`, and the current cell is `[[0x1b2e864]+0x6c]`
   (`docs/CELL_TRACE.md`).
4. The engine's form database is the boundary that decides whether this is a
   port or a viewer: a door must be the *same* FormID for the teleport code, the
   scripts and the save file.

## 3. Cell package (v0)

One JSON (later a packed binary) per cell, produced on the PC:

```json
{
  "cell": { "formid": "0x000162f3", "editor": "RiverwoodTrader",
            "interior": true, "name": "Riverwood Trader" },
  "bases": [ { "formid": "0x0001306c", "type": "DOOR",
               "model": "Clutter\\Doors\\WoodDoor01.nif",
               "name": "Door" } ],
  "refs": [ { "formid": "0x0002b3d4", "base": "0x0001306c",
              "pos": [0.0, 0.0, 0.0], "rot": [0.0, 0.0, 0.0],
              "scale": 1.0,
              "teleport": { "dest_ref": "0x0002b3d5" } } ],
  "resources": ["meshes\\clutter\\doors\\wooddoor01.nif"]
}
```

Rules:

* `formid` is the load-order FormID (Skyrim.esm records stay `0x00xxxxxx`), so
  editor IDs, scripts and saves agree with the PC.
* `teleport.dest_ref` is the destination door's FormID; both cells must ship in
  the same package set for a working transition.
* The packer resolves the last override in load order, but the package records
  which plugin won, for the manifest.
* Resources are listed, not embedded; the loader maps them to BSA members.

## 3b. M0 result (2026-11-30)

`tools/cell_pack.py` produced the package for the chosen test cell:

```
cell A  RiverwoodSleepingGiantInn  0x000133c6  interior  484 refs, 181 bases
        door 0x00013419 (base 0x00029cb0 DOOR) -> dest ref 0x00013424
cell B  0x00000d74  exterior, grid [0,0] (Riverwood worldspace)
        door 0x00013424 -> 0x00013419   (two-way pair)
```

Following the door without a radius would ship the whole town (15,196 refs);
`--radius 4096` keeps 112 of them around the destination door, 201 bases and
175 resources in total.  The full package is
`C:\SkyrimN3DS_build\cellpkgs\riverwood_sleeping_giant.json`.

### Form table (static, first pass)

`0x451b60(editorID)`:

```
cmp [0x12e59d8],0        ; form database pointer; NULL -> return 0
lock 0x12e59ec           ; critical section (0xa4aee0 / 0xa4b0f0)
0x43ba00                 ; build BSFixedString from the name
0x451ab0(table, ...)     ; lookup; inside it 0x458550(map at table+4, ...)
```

So the editor-ID map lives at `[0x12e59d8]+4` and `0x458550` is the lookup.
The insert sibling and the FormID-keyed map are the next static targets; until
they are proven, no loader code is written.

### Start-cell ini path (measured)

`TESV_INI_TRACE=1` shows the engine reads
`Documents\My Games\Skyrim\Skyrim.INI`, which maps to
`harness_skyrim\Documents\My Games\Skyrim\Skyrim.INI`.
`LocalAppData\Skyrim\Skyrim.ini` only supplies `Plugins.txt`; a `sStartingCell`
placed there is ignored (the first attempt read three empty strings at
`0x6982c0`).  The key now lives in the correct file.

### M0.5: trimmed master (measured 2026-11-30)

`tools/esm_trim.py` reduced `Skyrim.esm` from 249,371,467 to **2,791,484 bytes**
(TES4 header + GMST/GLOB/RACE/CLAS/WRLD + the cell, its refs, bases and the
door destination; FormIDs unchanged).  The same `sStartingCell` test:

| master | gate `0x6982c0` | cell load `0x4352d0` | result |
|---|---:|---:|---|
| full | 470 s | 784 s | null fault, thread 11 |
| trimmed | **226 s** | **378 s** (2.07x) | same null fault, thread 11 |

The fault reproduces without the full master, so it is not a missing record.
Adding `Skyrim - Meshes.bsa` and `Skyrim - Animations.bsa` to `[Archive]`
removes that null fault and exposes the next blocker earlier (t=191 s):
`Guest fault at 00a90d10: unknown function/import`.  `0xa90d10` is a real
function prologue (TLS, `0xa48d60` call) that `functions.json` does not list:
its range for `0xa90c80` ends at `0xa90d01`, so the address falls in a gap.
The next step is the fault-driven slice growth loop
(`tools/grow_hybrid_slice.py`): lift `0xa90d10` as a root and re-run.

## 4. The hard boundary (the actual work)

The native loader cannot "just draw" the refs: the engine's teleport, script and
save code must find a `TESForm` with that FormID.  The bridge has one job:

> for every FormID in the package, create the engine object of the right class
> with the right FormID and register it in the engine's own form table, then let
> the existing code run.

Unknowns that must be proven before any loader code is worth writing:

1. Where the engine's form table lives and how `0x451b60` walks it.
2. Whether a `TESObjectREFR` can be constructed by the engine's own constructor
   with a caller-chosen FormID, and what fields the cell/teleport code reads
   (`+0x6c` cell, `+0x84` worldspace, `XTEL` data).
3. Whether a save written with these objects loads back with the same FormIDs,
   or whether the save system expects a change form for every modified ref.

## 5. First experiment: one interior, one working door

Acceptance (short version):

```
cold start -> player controllable in cell A
           -> open door -> cell B loaded
           -> save in B -> load -> still in B, door state preserved
```

Milestones, smallest first:

| # | deliverable | proof |
|---|---|---|
| M0 | `tools/cell_pack.py` reads `D:\Skyrim\Data\Skyrim.esm`, emits the package for one small interior and its neighbour | JSON with refs, bases and the door pair; counts match the CK/xEdit |
| M1 | native reader + engine bridge inserts the cell and refs; `sStartingCell` resolves | engine loads cell A without StartMenu; `[menu]` shows `0x6982c0` returning 0 |
| M2 | door teleports to cell B | the engine's own `0x43a120` path is used; FormID lookup succeeds |
| M3 | save/load in place | save in B, cold load, same cell and door state |

M0 is pure host work and can start immediately.  M1 is the risky one; nothing
after it should be promised before the form-table probe in §4 is answered.

## 6. What is explicitly not claimed

* No cell has been loaded on the host or the device; the harness has no ESM.
* The 293 s figure is host wall clock to `StartMenu`, not device time.
* The plan does not yet remove any part of the existing start; the measured
  split (menu/GFx/BSA vs data) must be re-taken with the ESM present before
  claiming a saving.

## 7. A/B for one door (agreed 2026-12-01)

Goal: prove that **only the source of `REFR 0x00013419` changes** while the
engine still registers the same reference and resolves the same destination.
Known pair (measured from `Skyrim.esm`): `REFR 0x00013419`, flags `0x400`
(uncompressed), base `DOOR 0x00029CB0`, `XTEL -> 0x00013424`; the reverse door
`0x00013424` points back.  Record body file offset in the 249 MB master:
`0x11DA5DB` (18,720,219), 92 bytes.

Both runs use the **full `Skyrim.esm` and the same loose asset set**.  The only
difference is where the reference body comes from.

| Check | A - reference | B - prepared record |
|---|---|---|
| Where the stock loader got `0x00013419` | `Skyrim.esm` | package; reads of this record's body from the ESM must be **0** |
| What the engine saw after registration | `REFR 00013419`, base `DOOR 00029CB0`, `XTEL -> 00013424` | the same values, sampled at the same engine point |
| What the next stock FormID lookup returned | the registered door | the same logical door; pointer identity between runs is not required |

Instrumentation: `TESV_READ_WATCH="Skyrim.esm:<offset>:<length>"` in
`source/win32_shims.c` logs every `ReadFile`/mapped-stream read that overlaps
the record body and whether it covers it (`covers=1`), plus the guest caller.
It is measurement-only and silent unless the env is set.

Negative control (the cheapest decisive check): remove `0x00013419` from the
package in B and require an explicit "record missing from package" error.  If
the door is still found, a hidden ESM path remains and the test is invalid.

Result boundary, named before the run:

* package returns the **raw REFR bytes** to the old ESM parser -> this proves
  **data-source substitution**, not a new loader;
* package returns **already parsed fields** and the engine then finds the
  registered door and its destination by itself -> this proves the **first
  working section of the new loader**.

For one door the time saving may be invisible; the value is knowing which work
can be moved to the PC without changing game behaviour.

### Menu draws measured on the host (2026-12-01 12:49): the probe was masking them

The host menu runs used `TESV_D3D9_SHADER_SKIP_PROBE=1` (the cell probe runner),
which refuses every draw.  Re-running the same trim+`MainMenuCell` menu path
with the probe **off** (`run_cell_probe_draw.ps1`):

* `[d3d9] Present: frame=10400 draws=79233 refused=10399 tries=89632` - the
  engine **does draw** the menu once the measurement probe stops refusing it
  (~7.6 draws/frame);
* the cell probe still shows `[[0x1b2e864]+0x6c] = 0`, `ws=0`,
  `singleton != 0`, `view != 0`, `inload=0`;
* the full-master control with the probe on: `draws=0 refused=439253`.

So "0 draws" in earlier host/device runs was the measurement probe, not the
renderer.  The player-holder cell stays 0 at the menu even with draws on: the
menu's 3D background/scene cell is not tracked through that holder in this
build.  `TESV_READ_WATCH` on the `MainMenuCell` record body (offset 51,080,763,
106 bytes) showed no reads while the full master was still `inload=1`.

Consequence for the Azahar test: the caps-only CIA (shader-skip OFF) is the
correct comparison; a `draws=0` result there would be a real renderer result,
not the probe.

### The menu path does not load the master (2026-12-01 13:1x)

Instrumented `TESV_READ_WATCH` and a new `[mapping] create master` probe:

* trim menu path (no `sStartingCell`, menu up, `singleton/view != 0`,
  `draws` large with the probe off): **0** `ReadFile` reads of the master and
  **0** mappings for any `.esm`; page-fill watch for the `MainMenuCell` record
  also 0;
* the engine's ESM open attempts it does log are the absolute host paths
  (`...\DATA\DATA\Skyrim.esm` and `...\DATA\Skyrim.esm`) and both are
  **rejected** by `path_for()`; no other path is visible in the first 60 opens.

So in this build the main menu runs **without loading `Skyrim.esm`** (GFx only,
no forms), which explains `cell=0` at the menu.  The cell path
(`sStartingCell`) does load asset data, so the master must load through a route
that is still being identified; a targeted `[file] ESM name=... rc=...` log was
added in `create_file()` and is being run on the cell path.  If the master open
fails there too, the loading-screen MessageBox is likely the engine's own
"master missing" dialog.

### Correction (2026-12-01 14:3x): the rejection was ours, not the engine's
`path_for()` accepted only the `C:\Skyrim`/`F:\Skyrim` virtual roots, so the
normal start-up path's `<sandbox root>\DATA\Skyrim.esm` was rejected for its
drive letter.  Absolute paths that resolve inside the configured root are now
accepted (outside-root and `..` stay rejected; `win32_save_paths` covers both
cases).  Measured after the change, menu path on `E:\harness_menu_full` (full
master) with a 500 s window:

* the four ESM open attempts resolve (`rc=0`), including the virtual-root
  alias and the double-`DATA` probe;
* still **0** `.esm` mappings and **0** page-fill hits for the `MainMenuCell`
  body (offset 51,080,763) in that window;
* the run no longer settles into a pure GFx menu: it sits in loader activity
  (`inload=1`, `mode=2/2`) at host `t~57 s` when the window ends.

So path resolution is fixed, but whether the full master really loads (and
whether `MainMenuCell` is read) needs a window measured in hours on this host,
or the device.  The next cheap test is the trim master with `MainMenuCell`
(`E:\harness_menu_trim\DATA\Skyrim.esm`, 7,324,358 B, record body at 1,623,845)
with the same read watch.

Measured (17:0x, 1200 s, device-like profile + late-state, trim master **with**
`MainMenuCell`): the four ESM opens resolve, but `.esm` mappings = 0, page-fill
reads = 0 and `MainMenuCell` hits = 0; the menu renders UI (`Present
frame=1000 draws=1928 refused=1999`) with `singleton/view` nonzero and
`cell=0 ws=0 inload=0`.  `[menu] enter 00876f60` fires once during loading with
`singleton=0` (object creation, not the menu frame).

Conclusion for the plan: **this menu path cannot carry a cell** - it never
loads the master, so `MainMenuCell` is unreachable there regardless of path
resolution or renderer fixes.  A "main menu with the real cell" needs the
normal start-up/data path to complete and then present the menu; that is the
same path that currently stalls in the loading screen (host `prog=86`; device
blocked on semaphore 0x504).

### Device finding (2026-12-01 15:0x): the loose tree is not viable on Azahar

The device run on the fast **loose** tree (73,489 files) spent over two hours
with `io=0.0MiB frames=0 draws=0` inside
`kernel32.dll!FindNextFileA`/`FindFirstFileA`; `[slow] host call ...
FindNextFileA blocked 615..1267 ms` means about one second per directory
entry, and the tree's largest directories hold 6,120 files
(`textures/terrain/tamriel`, `dlc2solstheimworld`).  The device enumerator is
`opendir/readdir + stat` per entry, so the loose tree costs hours before the
first read.

Consequence for the loader plan: on Azahar the archive/BSA tree is the only
practical data layout.  The loose tree stays a host-only convenience.  The
device run was switched to the full BSA tree (249,371,467 B master + archives)
with the same `dec01b` CIA, both caps flags and `N3DS_IR_CACHE_MB=8`; it reads
data (`io` grows) instead of enumerating.

## 8. First test: `MainMenuCell` (measured 2026-12-01)

The engine uses a dedicated cell while the main menu is shown.  Measured with
`cell_pack`/`esm_trim` over the retail master:

* full `Skyrim.esm`: CELL editor id **`MainMenuCell`**, FormID **`0x0006F3EB`**;
* the trimmed fast master (`E:\harness_fast2\Data\Skyrim.esm`, the 7.3 MB
  Riverwood trim) contains **no** `MainMenuCell` record - a concrete lost
  dependency of the menu path.

New probe (`TESV_CELL_PROBE=1`, `source/d3d9_com.c`): every `Present` reads
`holder = [0x1b2e864]`, `cell = [holder+0x6c]`, plus the menu singleton and
`inload`, and logs only when the cell or the singleton state changes.  A full
master run **without** `sStartingCell` is measuring the cell that is current
when the GFx menu exists (`singleton != 0`, `inload=0`).  `sStartingCell` is
deliberately not set to `MainMenuCell`: a non-empty starting cell changes the
WinMain branch and can bypass the StartMenu itself.

If the menu's current cell is `0x0006F3EB` and the trim lacks it, the first A/B
is minimal: add exactly that CELL record (same FormID, no other inputs changed)
to the prepared set and check whether the original engine resolves it.  The
Riverwood door pair stays as the second test.

Door A-side measurement (first attempt): `TESV_READ_WATCH` on the record body
(`Skyrim.esm:18720219:92`) with the full master produced **0 hits**; the run
faulted at `0x3cd0b1c6` (`last_call=0xff0000d0`, `irc_fn=0x00a4fc70`,
`ir_ip=0x00a896d1`) at guest `t~197 s` while still `inload=1`.  Two open
questions follow from the log: the engine rejected absolute
`E:\harness_fulltest\DATA\...\Skyrim.esm` spellings (`[path] reject`) and its
successful ESM reads may come through a mapping instead of `ReadFile`, so the
read probe may not see them.  The A-side needs a stable full-master run plus an
I/O-trace that covers mapped reads before the number is meaningful.

### MainMenuCell measurement (2026-12-01 12:42) - premise not supported yet

`TESV_CELL_PROBE` at the main menu (`singleton != 0`, `view != 0`,
`inload=0`) reads `[[0x1b2e864]+0x6c] = 0` and `[holder+0xbc] = 0` in **both**:

* full master, `frame=15500`, guest `t~260 s`;
* the Riverwood trim **with** `MainMenuCell 0x0006F3EB` added via
  `--keep-form` (7,324,358 B), `frame=12000`, guest `t~44.3 s`.

The menu is reached and has a GFx view in both; adding the CELL record changes
nothing measurable, and the trim reaches the menu about 6x faster.  So in this
build the main menu does **not** attach a cell to the player holder - our menu
path is GFx-only until the world renderer/scene path runs.  `MainMenuCell` is
compressed in the master (flags `0x40000`, EDID + DATA=interior); the engine has
no string/FormID constant for it in the image, so it must be reached through a
scene/menu object that we have not identified.  The next cell-side target is
that scene object, not the player holder.
* The next AOT batch is on hold until M1/M2 answer the boundary question.

### Device memory wall (2026-12-01 late night) - contiguous bridge, not the guest budget

Measured on the device (dec01z, HEAD `29235db`, cfg target 12 / swap 32):

* `Guest fault at 64070040` is page 4 of the 5 MiB commit at `0x64070000`.
* The log has **no** `[guest] backing nomem` line, so the failure was not
  `page_back()` (limit/no-evict/calloc) - all of those log.  It was the
  contiguous host `calloc` that `slab_prepare()` makes for a multi-page range
  (the "bridge").
* The same slab on the host (`N3DS_GUEST_MAP=1`, 92 MiB budget) is backed as
  one 663-page (2.7 MiB) allocation; that is the shape being refused on device.
* The host with the same 92 MiB budget but without the device texture/VRAM
  envelope reaches the pool with no fault, so the 92 MiB guest budget alone is
  not the wall; host heap pressure/fragmentation is.
* Anonymous resident was 7.2 MiB, below the 12 MiB swap target, so swap never
  ran (`[swap] ... out=0`) - not a swap failure.

Fix under test (HEAD `5be1002`): HEAP_ZERO_MEMORY paths (`HeapAlloc`,
`HeapReAlloc`, `LocalAlloc`) and the native `memset`/`memcpy` fast path zero or
copy one page at a time, so no multi-MiB contiguous bridge is requested.  The
guest-visible result is unchanged.  `N3DS_GUEST_MAP=1` dumps the per-slab map
every 8 MiB plus newlib `arena/used/free` at the first fault, which separates
"guest budget full" from "host heap full" in the dec02b run.

### Menu milestone (2026-12-02 night) - device reaches the main menu with draws

Measured in Azahar on the exact host menu tree (7,324,358 B master, loose
`Data/interface`, no archive list), CIA `dec02i/dec02k/dec02l/dec02n`,
profile 96x40/96x48 + 32 MiB second page pool:

```
[menu] enter 00876f60 from=0069de0f                  (dec02i)
[menupresent] frame=22000 phase=2 singleton=41e9c850 view=424a1810 inload=0
[cellprobe]  frame=24500 singleton=41e9c850 view=424a1810 inload=0
[d3d9] Present: frame=24500 draws=54388 refused=2696
```

The second pool (32 MiB from the linear heap) removed the `64070040` bridge
OOM; the 96x48/GPU-12M cfg removed the texture eviction/rehydration refusals.
The main menu singleton and GFx view are up with real citro draws.  `cell=0`:
this tree never loads the master, so `MainMenuCell` remains the separate
normal-path question; the door A/B run is now feasible memory-wise.
