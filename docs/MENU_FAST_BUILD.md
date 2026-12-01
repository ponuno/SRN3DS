# Fast menu boot: production TESV CIA (2026-12-01)

## What this is / what this is NOT

**This package is the production engine path.** `Skyrim_N3DS_tesv_96x24_memgate.cia`
is built with `tools/build.ps1 -Mode tesv -MemProfile 96x24`: it boots the real
`TESV.exe` under the lifted x86 runtime and runs the engine's own startup,
menu and cell-load code. The SD tree follows `docs/CIA_INSTALL.md` section 4.

**Measured status (2026-12-01):** the production CIA boots with the 178 MiB /
804 MHz / L2 profile, loads the IR container and enters the early menu chain,
then stops at the D3D9 renderer gate because the honest `DevCaps` lacks HW T&L.
It does **not** reach StartMenu and produces no `Present`/draw yet. See
"Measured Azahar run" below.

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

## Production artifact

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

## Known limitation

**The renderer gate is the blocker.** The honest default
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
from this package and its result is not a device menu claim. The next real work
is the HW T&L/fixed-function lighting implementation (or an honest
engine-compatible renderer path), not another packaging change. No menu frame is
claimed unless the engine log shows `[menu] enter 00876f60` and/or
`[d3d9] Present: frame=N draws=M` with `M>0`.

## Revert the host SD state

The run repointed the Azahar virtual SD `Skyrim` junction to the package and
replaced `sdmc:/Skyrim_N3DS.cfg` with the repo cfg. The previous cfg is at
`%APPDATA%\Azahar\sdmc\Skyrim_N3DS.cfg.bak-20261201-093133`. The host was
restored after the run (junction back to `E:\azahar_sd\Skyrim`, previous cfg
back); the commands below reproduce that restoration. The evidence folder is
`build_azahar/20261201-093139-tesv_prod_96x24/`.

```powershell
$link = Join-Path $env:APPDATA 'Azahar\sdmc\Skyrim'
if (Test-Path $link) { [IO.Directory]::Delete($link, $false) }
New-Item -ItemType Junction -Path $link -Target 'E:\azahar_sd\Skyrim'
Copy-Item (Join-Path $env:APPDATA 'Azahar\sdmc\Skyrim_N3DS.cfg.bak-20261201-093133') `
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
