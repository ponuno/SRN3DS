# Fast menu boot: production TESV CIA (2026-12-01)

## What this is / what this is NOT

**This package is the production engine path.** `Skyrim_N3DS_tesv_96x24_memgate.cia`
is built with `tools/build.ps1 -Mode tesv -MemProfile 96x24`: it boots the real
`TESV.exe` under the lifted x86 runtime and runs the engine's own startup,
menu and cell-load code. The SD tree follows `docs/CIA_INSTALL.md` section 4.

**Measured status (2026-12-01 15:27):** the `dec01c` CIA on the BSA tree with
`N3DS_IR_CACHE_MB=12` (and `dec01b` at 16 MiB) removes the IR block fault
(`evicted=0`), but the engine then stops at a guest memory backing failure:
`41c8a000` at 12 MiB / `41c92000` at 16 MiB, `guest_used≈55.8 MB`,
`app_region=178 MiB free=51 MiB`, watchdog `io=23.2/23.3 MiB`. StartMenu and
Present remain 0; the cell-probe flag is active but no Present occurs. The
loose tree was aborted for `FindNextFileA`/`io=0.0MiB`. No menu/frame is
claimed. See "December 2026" below.

**This is NOT the `menu_frame`/PICA diagnostic harness.** The artifact formerly
called "fast menu" (`Skyrim_N3DS_menu_frame_fastmenu*.3dsx`/CIA) is
`source/menu_frame_main.c`: it parses `Interface/StartMenu.swf`, tessellates it,
submits one PICA draw and presents one frame. It never boots `TESV.exe` and is
not the game's StartMenu. Its package is deliberately kept separate and
labelled as a diagnostic:
`dist\Skyrim_N3DS_pica_harness_sd` (see the last section).

The harness result (`MENU_FRAME_STATUS=SUBMISSION_PASS_FRAME_PRESENTED`) proves
the retail-SWF -> PICA submission path. It is **not** evidence that the engine
creates or draws its menu.

## Production artifact (memgate baseline, 2026-11-28)

| item | value |
|---|---|
| CIA | `E:\Skyrim_N3DS_tesv_sd\cias\Skyrim_N3DS_tesv_96x24_memgate.cia` |
| CIA bytes / SHA-256 | 1,580,992 B / `d4ceddc4fc6e538a11f75f823855677ef2fa94e277940d0ec6de1ae09e1f683e` |
| installed NCCH content | `54880f78.app`, 1,551,360 B, SHA-256 `d42efb5569e62429c773191e9f8e508ee2b8f6cba234d80c6ae5be52b88e3772` |
| title ID | `000400000F0D5900` |
| exheader | 96 MB Application, 178 MB region, 804 MHz, L2 on, 256 KiB stack |
| ELF | `C:\Users\vasya\Documents\Skyrim_N3DS_wt\cia-final\dist\Skyrim_N3DS_tesv_96x24\Skyrim_N3DS_tesv_96x24.elf` (12,999,172 B, SHA-256 `016198f16907d63ae57872daa7433baa7ef88d468db5ae6a6a91109d4408d984`) |
| build manifest | `mode=tesv`, `mem_profile=96x24`, `built_at=2026-11-28T18:14:29`, `source_sha256=48b5fb169c75cb628b42b90915d44c0a1ad4a55d5fcd6909ba6f12372161c1b4` |

The CIA is the documented current device artifact from `docs/CIA_INSTALL.md`,
not a fresh rebuild. Its work manifest (`E:\cia_menu\work_96x24_memgate\`)
names the `-Mode tesv` ELF above, and the installed content does **not** contain
the harness markers `StartMenu PICA frame runner` or `MENU_FRAME_STATUS`.

### Exheader check

The package tool parses the NCCH exheader bytes and refuses a mismatch:

```
title_id=000400000F0D5900
exheader+0x1C  = 0x00040000   (256 KiB stack)
exheader+0x20C = 0x03         (bit0 804 MHz, bit1 L2)
exheader+0x20D = 0x02         (SystemModeExt 178 MB)
exheader+0x20E = 0x24         (SystemMode 96 MB Application)
```

The field mapping was measured by rebuilding the same ELF with single-field
RSF changes and diffing the exheader (see the harness section). `makerom`
copies the RSF values into these bytes; the check is against the built CIA,
not the RSF text.

## SD package

Package root: `E:\Skyrim_N3DS_tesv_sd` (also reachable as the junction
`dist\Skyrim_N3DS_tesv_sd`). It is a real-file tree: 2,315 files,
2,344,824,603 B, with 2,307 hard links to the source roots on `E:`. Copying it
to a FAT32 card copies real bytes; no junction survives the copy.

```
Skyrim_N3DS.cfg                         device cfg (96x24 profile, no probes)
README.txt
MANIFEST.json                           per-file sizes + SHA-256
cias\
  Skyrim_N3DS_tesv_96x24_memgate.cia    1,580,992 B
Skyrim\
  TESV.exe                              17,462,064 B
  binkw32.dll / d3dx9_42.dll / steam_api.dll / X3DAudio1_7.dll
  Skyrim.ini                            [Archive] 4 archives, intro skipped
  tesv_d3d9_budget.txt                  "32" (menu texture budget)
  tesv_trace.flag                       device [menu]/[drawprobe] trace
  ir\tesv.irc                           65,688,624 B
  Documents\My Games\Skyrim\SkyrimPrefs.ini   iSize 400x240
  Documents\My Games\Skyrim\Skyrim.INI        no sStartingCell
  LocalAppData\Skyrim\Skyrim.ini              [Archive] 4 archives
  Data\
    Skyrim.esm                          249,371,467 B
    Update.esm                          1,518,686 B
    Update.bsa                          17,428,297 B
    Skyrim - Misc.bsa                   177,490,631 B
    Skyrim - Shaders.bsa                25,690,987 B
    Skyrim - Interface.bsa              34,708,888 B
    Skyrim - Textures.bsa               1,388,866,502 B
    Strings\ (6 files)                   6,066,807 B
    Interface\ (1 loose file), textures\ (2,286 files, 356,647,960 B)
```

`Skyrim.ini` uses the documented StartMenu list:

```ini
[General]
sLanguage=ENGLISH
sIntroSequence=
bPreloadIntroSequence=0

[Archive]
sResourceArchiveList=Skyrim - Misc.bsa, Skyrim - Shaders.bsa, Skyrim - Interface.bsa, Skyrim - Textures.bsa
```

`Data\Video`, the Sounds/Voices/Animations/Meshes archives and the DLC are not
in the package. The `tesv_caps_probe.flag` is deliberately **not** included:
the run below is an honest `DevCaps = 0x00082000` run, not a capability-probe
run. `tesv_trace.flag` only adds the device `[menu]`/`[drawprobe]` lines.

## Reproduce

```powershell
# 1. Package the documented 96x24 engine CIA + StartMenu SD tree.
powershell -NoProfile -ExecutionPolicy Bypass -File tools\prepare_console_tesv.ps1

# Optional full Data root instead of the documented StartMenu set:
#   ... tools\prepare_console_tesv.ps1 -FullData

# 2. Install the CIA (Azahar installs then keeps the GUI open; close it).
& "C:\Program Files\Azahar\azahar.exe" -i `
  "E:\Skyrim_N3DS_tesv_sd\cias\Skyrim_N3DS_tesv_96x24_memgate.cia"

# 3. Point Azahar's virtual SD at the package and boot the installed NCCH.
#    (Azahar has no launch-by-title CLI; the installed content file is booted
#    directly.  The installed NCCH hash matches the CIA content hash.)
```

The fresh-build recipe for the CIA (if a rebuild is required) is the one in
`docs/CIA_INSTALL.md` section 2:

```powershell
tools\build.ps1 -Mode tesv -TesvGen E:\Skyrim_N3DS_build\live_arm_check2\gen `
  -MemProfile 96x24 -TesvArmSteps 2000000000 -Opt -O2 -Isolated 96x24 -Jobs 8
tools\build_cia.ps1 -Elf dist\Skyrim_N3DS_tesv_96x24\Skyrim_N3DS_tesv_96x24.elf `
  -Out E:\cia_menu\Skyrim_N3DS_tesv_96x24_<name>.cia -WorkDir E:\cia_menu\work_96x24
```

## Measured Azahar run

Run: 2026-12-01 09:31:39, Azahar 2126.2, `System_IsNew3ds=true`, virtual SD at
the package tree, title `000400000F0D5900`, 1200 s budget. Command:

```powershell
tools\run_azahar.ps1 -ThreeDsx "<installed>\content\54880f78.app" `
  -SdRoot "$env:APPDATA\Azahar\sdmc" -Name tesv_prod_96x24 `
  -TimeoutSec 1200 -AllowFaultReport
```

Evidence from `Skyrim_N3DS_mem.log` / `Skyrim_N3DS_stderr.log`:

```
mem tag=start ... heap_mib=96 linear_mib=24 guest_budget=96468992
  os_region_size=186646528 have_os_region=1 ...
mem tag=init ... guest_used=5171499 ... irc_bytes=1477176 irdec_bytes=4980736 ...
[menu] enter 006e3e30 from=00a40233 mode=0/0 prog=0 inload=0 lstate=0 phase=0 singleton=00000000
[steam] offline: no Steam client (SteamAPI_Init failed)
```

**Result: the real menu is not reached.** The engine boots with the 178 MiB
CIA profile, runs the IR container and the early menu chain, then exits at the
D3D9 renderer gate:

```text
run rc=0
guest_used=36322411 steps=2000000000
app_region=178 MiB free=53 MiB
[d3d9] GetDeviceCaps: device type is not D3DDEVTYPE_HAL
[messagebox] Failed to initialize renderer.
Hardware T&L required but not supported by Adapter.
[guest] ExitProcess(0) from 0069107d
exit code=0 from=0069107d
```

| check | measured |
|---|---|
| 178 MiB app region | `app_region=178 MiB free=53 MiB`; `os_region_size=186646528` |
| startup memory compat | `[mem] startup minimum-config check: 512 MiB commit reported (compat; the real guest budget is still enforced)` |
| IR container | `IR container: 90903 functions (90110 decoded) from sdmc:/Skyrim/ir/tesv.irc` |
| menu-chain entries | `[menu] enter 006e3e30` (early chain), no `00876f60` |
| StartMenu creation | **not reached** (0 `[menu] enter 00876f60` lines) |
| Present / draw | **0** `[d3d9] Present` lines |
| exit | `exit code=0 from=0069107d`, logs written 09:42:37 |
| guest memory | `guest_used=36,322,411` of `96,468,992`; `newlib_free=268,056`; no OOM |
| wall clock | started 09:31:39; engine exited 09:42:37 (≈11 m); the script kept Azahar open for the 1200 s window, screenshotted at 09:51:39 and closed at 09:52:15 |

The run script's `AZAHAR RESULT: FAIL` is its "no PASS marker" heuristic. The
engine itself exited cleanly at the renderer gate (`run rc=0`); it did not
crash. The engine logs were written at 09:42:37; the 09:51:39 screenshot (after
the engine had exited) is the engine's exit console (`START: exit` +
unresolved-import list), not a menu frame. The harness result is not used here.

## December 2026: dec01 / caps-only / fast loose+trim

### Artifacts and installs

| build | CIA | installed NCCH | notes |
|---|---|---|---|
| dec01 (caps probe) | 1,795,008 B, SHA-256 `9b9ba3ec163caaca24cb39f6c0699725e9f471c49074bd4b161e5f4a4495e84a` | `1a0d62fe.app`, 1,765,376 B, SHA-256 `ac33416f13727660dfc2ef3c6c3928ade41ea148c3d4f685ddbb54f08e553441` | ELF 14,657,656 B, SHA-256 `49f35b6466b8ebf4fc88c887fe7a93ce182976760ea81e364e88055f71ef5e84`; built 12:34:48; source `ccbb0224…` |
| caps-only | 1,795,520 B, SHA-256 `48fb23651448bdc89a2c011e0d95b4dcbb1c46b2caec493d92d7701d439ff665` | `26b94e31.app`, 1,765,888 B, SHA-256 `f0fa976a87734cff04b3523b8bf03b3b203825e70e188361b9e19fc4a988ac54` | ELF 14,662,456 B, SHA-256 `6ca95f829d79df4c3f9c2075a46d7357c524478e3935c106307f77d339d1c97d`; built 12:40:21; source `431e3fd4…` |
| dec01b (current source) | 1,797,568 B, SHA-256 `47a1a0f24ddf8c096b42bb2270c3824de3dc5f25f29430248ad2a5a31127eb68` | `24bd3eed.app`, 1,767,936 B, SHA-256 `1b7d1b1d541a828e22764b5ff7b3bd00dd42671073425aa916122fc05e525b44` | ELF 14,672,008 B, SHA-256 `42071aa97c99b38044521ac1f37ad1b113310c0a7ff250dfc0025426d74fb32b`; built 14:43:16; source `e2c0f7d4…` |
| dec01c (current HEAD 742d7dc) | 1,799,616 B, SHA-256 `18bc32584204b3b0bfc40d4d62313d9be8b579ce1f225cab97641c7574c572bb` | `7f0c5f7b.app`, 1,769,984 B, SHA-256 `a2307dc0b25da390f68e0d0dd47a91fb5ca1067b2df593dc5bea73c84326ac51` | ELF 14,683,752 B, SHA-256 `7b2ade79b00868a9e462f6707519611d1013b030ab5e0d5a13410886639c11da`; built 15:24:44; source `2903e337…` |
| fast tree | — | same `26b94e31.app` (no reinstall) | Data: 73,489 files, 7,543,692,767 B; `Skyrim.esm` 7,324,358 B, SHA-256 `f7b6025a720475013bce4f2e521948035ceb3b05516037e58e936afe707d0084` |

The fast tree uses the loose `E:\harness_loose_ok2\Data` copy, the trimmed
`Skyrim_trim_mainmenu.esm`, empty archive lists, and no `sStartingCell`.

### Flag matrix (installed caps-only title, fast tree, 300 s each)

| flags | gate | StartMenu | Present | result |
|---|---|---|---|---|
| `tesv_caps_only.flag` only | **fail** | 0 | 0 | engine exit 13:06:02 (~52 s) |
| `tesv_caps_probe.flag` + `tesv_caps_only.flag` | **pass** | 0 | 0 | engine alive through 300 s |

Caps-only alone:

```text
[probe] caps-only flag: HW T&L advertised, shader-skip probe OFF (measurement only)
[d3d9] MEASUREMENT ONLY: GetDeviceCaps reports D3DDEVCAPS_HWTRANSFORMANDLIGHT (0x10000) ...
[d3d9] GetDeviceCaps: device type is not D3DDEVTYPE_HAL
[messagebox] Failed to initialize renderer.
[guest] ExitProcess(0) from 0069107d
```

Both flags (caps-probe block runs first, then caps-only overrides shader skip to 0):

```text
[probe] probe flags present: HW T&L + SM3 gate + shader skip (measurement only, not shippable)
[probe] caps-only flag: HW T&L advertised, shader-skip probe OFF (measurement only)
[sm3-probe] MEASUREMENT ONLY: 0x00c6e23b 7D 0A -> EB 0A; caps unchanged; not shippable
```

There are **0** `shader-skip probe active` lines with both flags, so the
effective `TESV_D3D9_SHADER_SKIP_PROBE` is 0. The caps-only CIA itself is not
the cause of the regression; the caps-probe flag’s SM3 gate patch
(`0x00c6e23b`) is what passes the renderer gate.

Runner for the 1200 s run (screenshot-free, stops when the engine writes
`Skyrim_N3DS_tesv.log`):

```powershell
tools\run_azahar_engine.ps1 -App "<installed>\content\26b94e31.app" `
  -SdRoot "$env:APPDATA\Azahar\sdmc" -TimeoutSec 1200
```

The 300 s matrix used the same runner with `-TimeoutSec 300`.

### 1200 s loose+trim run (both flags)

Start 13:34:45, fault logs written 13:54:35 (≈19 m 50 s). The runner stopped at
13:54:37 when `Skyrim_N3DS_tesv.log` appeared.

```text
[probe] probe flags present: HW T&L + SM3 gate + shader skip (measurement only, not shippable)
[probe] caps-only flag: HW T&L advertised, shader-skip probe OFF (measurement only)
[sm3-probe] MEASUREMENT ONLY: 0x00c6e23b 7D 0A -> EB 0A; caps unchanged; not shippable
[d3d9] MEASUREMENT ONLY: GetDeviceCaps reports D3DDEVCAPS_HWTRANSFORMANDLIGHT (0x10000) ...
[d3d9] GetDeviceCaps: device type is not D3DDEVTYPE_HAL
[cvb] MEASUREMENT ONLY len=786432 usage=520 fvf=00000000 pool=0 rc=0 dev=50002020
[menu]   name=1007fb0c len=25 "Interface/LoadingMenu.swf"
Guest fault at 0094a9ce: IR: block does not fit the decode cache
run rc=1
guest_used=60144747 steps=2000000000
app_region=178 MiB free=51 MiB
```

`[menu] enter 00876f60` count = **0**; `[d3d9] Present` lines = **0**.
The engine reached the real loading menu (`LoadingMenu.swf`, after
`fonts_console.swf`/`fonts_en.swf`) and then the IR decoder rejected a block
before StartMenu or any draw.

### IR8 retry (manually closed, inconclusive)

The `N3DS_IR_CACHE_MB=8` run started 13:59:33 and was **closed manually by the
user at 14:16:20**. It is not a completed-budget measurement; anything below is
only what was captured before the close.

```text
[cfg] N3DS_IR_CACHE_MB=8
[menu] t=31786ms enter 006ebc10 from=00a403c8 mode=0/0 prog=0 inload=0 lstate=0 phase=0 singleton=00000000 flag94=0 a0=1007f0e0 a1=1007f8eb ecx=01b417a8
```

- `IR cache: 8 MiB arena (N3DS_IR_CACHE_MB)` was **not captured**: it is a
  guest-stdout line and no `Skyrim_N3DS.log`/`Skyrim_N3DS_tesv.log` was flushed
  before the manual close. The `[cfg] N3DS_IR_CACHE_MB=8` line is the captured
  proof that the value was applied.
- `[menu] enter 00876f60` count captured: **0**.
- `[d3d9] Present` lines captured: **0**.
- No `IR: block` or `Guest fault` line appears in the captured stderr. This is
  **inconclusive**: the run was killed manually, so “no fault” is not a result.
- The last `[menu]` line is the `006ebc10` entry above; no `[menu] name=` line
  was captured. The watchdog tail shows the engine was inside
  `kernel32.dll!FindNextFileA`/`GetFileAttributesExA` with `frames=0 draws=0`
  (loose-tree file scanning) when the emulator was closed. The watchdog log is
  append-only; older `ExitProcess` beats in it are from earlier runs, not IR8.
- The 16 MiB retry was **not started**, per instruction.

### Loose-tree device run: directory enumeration pathology (aborted)

The `dec01b` 1800 s loose-tree run (`24bd3eed.app`) was stopped by us at
**16 m 56 s** because it was still enumerating the loose tree, not rendering.
Captured:

```text
[slow] host call kernel32.dll!FindNextFileA (ff00012c) blocked 782 ms
[slow] host call kernel32.dll!FindNextFileA (ff00012c) blocked 950 ms
[slow] host call kernel32.dll!FindNextFileA (ff00012c) blocked 798 ms
[beat] ... io=0.0MiB ... frames=0 draws=0 refused=0 tries=0 ... inside=kernel32.dll!FindNextFileA@ff00012c
```

No `[file] ESM`, `[mapping]`, `[menu] name=`, `[menu] enter 00876f60`,
`[d3d9] Present`, or `Guest fault`/`IR: block` line appeared. This is directory
enumeration at roughly one second per entry, not a renderer or IR result. The
watchdog's 64-bit `host`/`stall` fields are known-garbled; the wall time above is
from the runner. The loose tree is a host-side convenience and is not used for
further device runs.

### BSA tree, dec01b, 8 MiB (engine fault)

The BSA tree was verified before use: `Data\Skyrim.esm` 249,371,467 B, all
`Skyrim - *.bsa`/`Update.bsa`/DLC BSAs present, `ir\tesv.irc` 65,688,624 B.
Run 15:03:09–15:05:04 on `24bd3eed.app`, both caps flags, `N3DS_IR_CACHE_MB=8`:

```text
[cfg] N3DS_IR_CACHE_MB=8
[menu]   name=1007fb0c len=25 "Interface/LoadingMenu.swf"
Guest fault at 009ca6e0: IR: block does not fit the decode cache
run rc=1
guest_used=60128363 steps=2000000000
app_region=178 MiB free=51 MiB
IR cache: blocks=62366 bytes=8380480 hits=89033172 misses=62367 evicted=8380480 gap_entries=37353
```

`[menu] enter 00876f60` = 0; `[d3d9] Present` = 0. The watchdog tail is
`io=26.1MiB frames=0 draws=0 refused=0 tries=0` with
`inside=CloseHandle`/`CreateFileA`/`GetFileAttributesExA`: the BSA tree was
loading files normally, not enumerating the loose tree. The `IR cache:` line
above is the cache statistics line; the separate
`IR cache: 8 MiB arena (N3DS_IR_CACHE_MB)` stdout line was not captured before
the fault. No menu/frame is claimed.

### BSA tree, dec01b, 16 MiB (guest OOM)

Run 15:14:21–15:15:31 on `24bd3eed.app`, both caps flags,
`N3DS_IR_CACHE_MB=16`:

```text
[cfg] N3DS_IR_CACHE_MB=16
Guest fault at 41c92000: guest memory backing failed: out of memory
run rc=1
guest_used=55802987 steps=2000000000
app_region=178 MiB free=51 MiB
IR cache: blocks=53852 bytes=7078800 hits=48195171 misses=53852 evicted=0 gap_entries=9844
```

`[menu] enter 00876f60` = 0; `[d3d9] Present` = 0. The watchdog tail is
`io=23.3MiB frames=0 draws=0 refused=0 tries=0 ip=00f52e8a last_call=00f52e30`.
The IR block fault did **not** recur; `evicted=0` and the cache stats show the
16 MiB arena was effective. No `[menu] name=`, `[file] ESM`, or
`[mapping] create master` line was captured in this run. The separate
`IR cache: 16 MiB arena (N3DS_IR_CACHE_MB)` stdout line was not captured; the
`[cfg]` line and the cache stats are the captured evidence. 32 MiB was not run
because the failure changed from the IR block to guest memory backing; a larger
IR cache would not address a guest OOM. No new CIA was built.

### BSA tree, dec01c, 12 MiB (guest OOM; no IR fault)

Run 15:26:24–15:27:34 on `7f0c5f7b.app`, both caps flags plus the cell-probe
flag, `N3DS_IR_CACHE_MB=12`:

```text
[cfg] N3DS_IR_CACHE_MB=12
[probe] cell probe flag present: presenter reads the cell tuple
Guest fault at 41c8a000: guest memory backing failed: out of memory
run rc=1
guest_used=55770219 steps=2000000000
app_region=178 MiB free=51 MiB
IR cache: blocks=53852 bytes=7078800 hits=48121610 misses=53852 evicted=0 gap_entries=9816
[mem] va: 8969 calls, 844412 KiB requested, 103040 KiB promise live, 45156 KiB backed
[mem] va reserved: 660736 KiB live (9 reservations, 660736 KiB total requested)
[mem] pages: first-touch 11307 (anon 7317, file 3990), ... failures 1
```

`[menu] enter 00876f60` = 0; `[d3d9] Present` = 0; no `[cellprobe]` line
(the flag is active, but no Present occurs). No `[ir] decode failed:` line: the
IR block fault did **not** recur at 12 MiB (`evicted=0`). No `[menu] name=`,
`[file] ESM`, `[mapping]`, `render-target table exhausted`, or `budget trim`
line was captured. Watchdog tail: `io=23.2MiB frames=0 draws=0 ip=00f52e8a
last_call=00f52e30`. 32 MiB was not run, per instruction; the stop is guest
memory backing, not the IR cache.

### What changed against earlier runs

| run | renderer gate | StartMenu | Present/draw | first fault/exit |
|---|---|---|---|---|
| memgate, no caps | fail (`Hardware T&L`) | 0 | 0 | `0069107d` at ~11 m |
| dec01, `tesv_caps_probe.flag` | **pass** | 0 | 550 lines, last frame 54,700, draws=0 | none within 1200 s |
| caps-only alone | **fail** | 0 | 0 | `0069107d` at ~52 s |
| both flags + fast loose/trim | **pass** | 0 | 0 | `Guest fault at 0094a9ce: IR: block does not fit the decode cache` at ~19 m 50 s |
| dec01b + BSA tree, IR8 | **pass** | 0 | 0 | `Guest fault at 009ca6e0: IR: block does not fit the decode cache` at ~2 m; io=26.1 MiB |
| dec01b + BSA tree, IR16 | **pass** | 0 | 0 | `Guest fault at 41c92000: guest memory backing failed: out of memory` at ~1 m 10 s; io=23.3 MiB |
| dec01c + BSA tree, IR12 | **pass** | 0 | 0 | `Guest fault at 41c8a000: guest memory backing failed: out of memory` at ~1 m 10 s; io=23.2 MiB |

dec01’s 0 draws were not a plain startup miss: the caps-probe flag also enabled
the shader-skip probe, which created a non-executable
`menu.generic.vs: missing declaration color0` and refused draws. The both-flags
run turns shader skip off; the remaining stop is the IR decode cache, not a
shader rejection.

### Remaining blocker

The IR block fault is fixed at 12/16 MiB (`evicted=0`). The current blocker is
a guest memory backing failure:

- `dec01b`, IR16: `Guest fault at 41c92000: guest memory backing failed: out of
  memory`, `guest_used=55,802,987`, io=23.3 MiB.
- `dec01c`, IR12: `Guest fault at 41c8a000: guest memory backing failed: out of
  memory`, `guest_used=55,770,219`, io=23.2 MiB; `[mem] va backed 45,156 KiB`,
  `va reserved 660,736 KiB (9 reservations)`, `pages ... failures 1`.

The loose tree is unusable on device (`FindNextFileA`, ~1 s/entry,
`io=0.0MiB`); that run was aborted. 32 MiB was not run, per instruction; a larger
IR cache does not address guest backing. No new CIA was built. The next lever is
guest memory/backing (allocation size/limit), not the IR cache. The cell-probe
flag is active (`[probe] cell probe flag present`) but no Present occurs, and no
StartMenu or draw is claimed.

## Earlier limitation: renderer gate without caps (memgate run)

For the old no-caps memgate run, the renderer gate was the blocker. This is
superseded by the December 2026 section above; the gate is passable with the
both-flags measurement configuration. The honest default
`DevCaps = 0x00082000` does not provide `HWTRANSFORMANDLIGHT`; the engine
refuses the renderer and exits at `0x0069107d`:

```
[d3d9] GetDeviceCaps: device type is not D3DDEVTYPE_HAL
[messagebox] Failed to initialize renderer.
Hardware T&L required but not supported by Adapter.
```

The host reaches the real StartMenu (`00876f60 → 00876fc0 → 00876b90`) only
with the measurement-only `TESV_D3D9_CAPS_PROBE`/`tesv_caps_probe.flag`, which
reports HW T&L without implementing lighting. That flag is deliberately absent
from this package and its result is not a device menu claim. The December 2026
section shows that a both-flags measurement configuration passes the gate; the
immediate blocker there is the IR decode cache, not the renderer. The shippable
fix is still a real HW T&L/fixed-function lighting implementation (or an honest
engine-compatible renderer path). No menu frame is claimed unless the engine log
shows `[menu] enter 00876f60` and/or `[d3d9] Present: frame=N draws=M` with
`M>0`.

## Revert the host SD state

Current resumable state (deliberately not restored): the Azahar `Skyrim`
junction points at `E:\azahar_sd\Skyrim` (BSA tree, full
`Data\Skyrim.esm` 249,371,467 B); `sdmc:/Skyrim_N3DS.cfg` is the repo 96x24 cfg
plus `N3DS_IR_CACHE_MB=12`; the installed title is `7f0c5f7b.app` (dec01c,
SHA-256 `a2307dc0b25da390f68e0d0dd47a91fb5ca1067b2df593dc5bea73c84326ac51`); the
tree has `tesv_caps_probe.flag`, `tesv_caps_only.flag` and
`tesv_cell_probe.flag`. No reinstall is needed to resume. The pre-IR8 cfg backup
is `%APPDATA%\Azahar\sdmc\Skyrim_N3DS.cfg.bak-ir8-20261201-135928`. The 12 MiB
runner has completed; no Azahar process was left running. 32 MiB was not
launched, per instruction; the stop is guest memory backing, not the IR cache.

To restore the previous host state, point the junction back and restore the
backup:

Evidence folders:

- `build_azahar/20261201-123736-tesv_dec01_caps` (dec01, 1200 s)
- `build_azahar/20261201-130509-tesv_capsonly_full` (caps-only alone, gate fail)
- `build_azahar/20261201-132907-matrix_both_flags` (both flags, 300 s)
- `build_azahar/20261201-133445-fast_both_flags` (loose+trim, 1200 s, IR fault)
- `build_azahar/20261201-135933-fast_ir8` (manually closed 14:16:20; inconclusive)
- `build_azahar/20261201-144403-fast_dec01b_ir8` (loose tree; aborted in FindNextFileA)
- `build_azahar/20261201-150309-bsa_dec01b_ir8` (BSA tree; IR block at 009ca6e0)
- `build_azahar/20261201-151421-bsa_dec01b_ir16` (BSA tree; IR block gone, guest OOM 41c92000)
- `build_azahar/20261201-152624-bsa_dec01c_ir12` (dec01c BSA tree; IR block gone, guest OOM 41c8a000)

```powershell
$link = Join-Path $env:APPDATA 'Azahar\sdmc\Skyrim'
if (Test-Path $link) { [IO.Directory]::Delete($link, $false) }
New-Item -ItemType Junction -Path $link -Target 'E:\azahar_sd\Skyrim'
Copy-Item (Join-Path $env:APPDATA 'Azahar\sdmc\Skyrim_N3DS.cfg.bak-ir8-20261201-135928') `
  (Join-Path $env:APPDATA 'Azahar\sdmc\Skyrim_N3DS.cfg') -Force
```

`E:\azahar_sd\Skyrim\Data` remains a junction to
`E:\harness_skyrim\Data`; `E:\Skyrim_N3DS_build\restore_azahar_sd.ps1` is the
existing restore helper.

## Diagnostic harness (NOT the game menu)

The old "fast menu" package was a harness and is kept only as a labelled
diagnostic:

- package: `dist\Skyrim_N3DS_pica_harness_sd` (README says **NOT the game menu**)
- CIA: 1,163,200 B, SHA-256 `0752c6381dcb6a1c55679da761382888d42c92dd438c36ba6bd6c01e32e91a20`
- source: `source/menu_frame_main.c`; build `-Mode menu -MemProfile 96x24`
- evidence: `MENU_FRAME_STATUS=SUBMISSION_PASS_FRAME_PRESENTED cpu=1 submitted=1 present=1 checks=36 errors=0`,
  `[d3d9] Present: frame=1 draws=1`, `PICA_DRAW ... index_hash=8b1eaf89 expected_hash=8b1eaf89`
- it proves the retail-SWF -> PICA draw/present path only
- package tool: `tools\prepare_pica_harness_sd.ps1`

Do not present this harness as the game menu, and do not use its frame as
evidence for the engine path.
