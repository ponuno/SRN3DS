# Device test checklist (SD card `sdmc:`)

Checked 2026-11-29. Scope: **file layer only** - what the console run reads,
what was stale, and what has to be rebuilt. No device run is claimed here; the
only measured numbers are file sizes, hashes, BSA index bytes and the host
slice's own logs.

Drive layout corrected 2026-12-03: this host is a laptop with a **single `C:`
volume** (446 GB, 165 GB free); there is no `D:`, `E:` or `F:` drive. The
build tree is `C:\SkyrimN3DS_build`; the 3DS card is reachable only through
Azahar's virtual SD at `%APPDATA%\Azahar\sdmc` (`Skyrim` is a junction to
`C:\SkyrimN3DS_build\harness_skyrim`). The 2026-11-30 `C:`/`D:`/`E:` layout
belongs to the Ryzen desktop, not to this machine.

## 1. Required layout

```
sdmc:/Skyrim_N3DS.cfg           device runtime settings (ONLY copy that is read)
sdmc:/Skyrim/
    TESV.exe                    the exe this card's IR container belongs to
    Skyrim.ini                  [Archive] list used by menu_bsa_sources_from_boot
    Data/                       Skyrim.esm, Update.esm, retail + cooked BSAs
    Data/Plugins.txt            active plugins (must exist on the card)
    Data/Video/*.bkr            cooked Bink clips (BGS_Logo.bkr)
    ir/tesv.irc                 IR container built for THIS TESV.exe
    Documents/My Games/Skyrim/  SkyrimPrefs.ini (400x240), Skyrim.ini
    LocalAppData/Skyrim/        Skyrim.ini the engine reads (language, intro)
sdmc:/cias/                     CIAs to install with FBI (96x24 is the device profile)
sdmc:/3ds/dspfirm.cdc           DSP1 firmware for the audio backend (present)
```

## 2. Measured state

| Item | Measured | Verdict |
|---|---|---|
| `Skyrim/TESV.exe` | 17,462,064 B, SHA-256 `d97eb0cc...f5e605` | present; **different binary** from the host's `C:\skyr\TESV.exe` (17,461,656 B, `d06e4565...b13244`) |
| `Skyrim/ir/tesv.irc` | **refreshed 2026-11-29**: 65,767,256 B, `e3c050dc...dd16`, format v1 (magic `IRCNT001`), 90,899 functions / 90,102 decoded, header+index+data CRCs verified | current. The card's previous container (64,445,696 B, `5f214441...`) was valid but older (90,900 / 90,027); it is backed up as `_backup_20261129/tesv.irc.card-20261127` |
| BSA index budget for the new archive list | 15 archives, 3.99 MiB summed index | within the 32-archive / 96 MiB caps enforced by `menu_bsa_sources_from_boot` |
| `Skyrim/Data` | 19 BSAs, `Skyrim.esm`, `Update.esm`, `Skyrim.ini` (cooked list) | complete for the cooked deploy |
| `Data/Plugins.txt` | listed `Dawnguard.esm`, `Dragonborn.esm`, `HearthFires.esm` | **broken**: those masters are not deployed. Fixed |
| `Skyrim/Skyrim.ini` (root) | listed only 4 retail archives | **stale**: `menu_bsa_sources_from_boot` reads the root INI first and stops, so the cooked tree (converted textures, cooked meshes/interface) was unreachable. Fixed |
| `LocalAppData/Skyrim/Skyrim.ini` | `sIntroSequence=BGS_Logo.bik`, `bPreloadIntroSequence=1` | **mismatched** with the measured host configuration (no intro, Bink has no decoder). Fixed to empty/0 |
| `Documents/My Games/Skyrim/SkyrimPrefs.ini` | `iSize W=400`, `iSize H=240`, `bFull Screen=0` | OK |
| `Skyrim_N3DS.cfg` (root) | 30 lines, `TESV_MEMPROBE=1`, no quiet mode | updated, see §3 |
| `Skyrim/Skyrim_N3DS.cfg` | full duplicate of the root file | **confusing dead copy** (never read). Replaced by a pointer stub |
| `cias/` Skyrim CIAs | **current artifact 2026-11-29 19:56**: `cias/Skyrim_N3DS_tesv_dev29e.cia`, 1,276,352 B, SHA-256 `481b9349...ba56`, title ID `000400000F0D5900`, exheader `96MB / 178MB / 804MHz / L2 on`, built from `dist/Skyrim_N3DS_tesv_dev29e` (96x24; includes the c4/c5 zero-constant release, the A8 stage-0 format fix, the wide fetch and the exact rcp subset) | current; `dev29`, `dev29c` and older are in `cias/_prev_20261129/` and `cias/_prev_20261128/` |
| card root `Skyrim_N3DS*.log/.csv` | four files from an earlier run | archived to `_logs_20261129/` |
| `3ds/dspfirm.cdc` | 49,756 B | OK |
| D3DX pilot bodies in the latest ARM build | `arm-none-eabi-nm dist/Skyrim_N3DS_tesv_menuatk/*.elf` lists `g_fn_table_pilot`, `g_fn_count_pilot`, `d3dx_texture_shims_*` | linked |
| latest ARM build profile | `build_manifest.json`: `mem_profile 96x8`, `mode tesv`, gen `gen_aot328_floatwatch` | **not the CIA profile** (96x24); it is a `.3dsx` build |
| archived device log (`_logs_20261129/Skyrim_N3DS_tesv.log`) | `rc=0`, `guest_used=3,341,896`, `app_region=178 MiB free=53 MiB`, exit from `00f5894a`, 40 imports on the fault trap including `d3dx9_42.dll!D3DXMatrixMultiply`... | older build: the current ARM build does link the pilot table, so this log must not be used to judge the current tree |

Backups: `_backup_20261129/` on the card (root `Skyrim.ini`,
`Data/Skyrim.ini`, `Data/Plugins.txt`, `LocalAppData/Skyrim/Skyrim.ini`,
`Skyrim_N3DS.cfg`).

## 3. What changed

1. `Skyrim/Skyrim.ini` now lists the retail base archives **then** the cooked
   archives. `menu_bsa_resolve_sources()` keeps the *last* archive that contains
   a path (`winner = (int)i` is overwritten forward), so the cooked copies win
   exactly like the deploy resolver's "later wins" rule. Measured: 15 archives,
   3.99 MiB index, 0 missing files.
2. `Data/Plugins.txt` lists only `Skyrim.esm` and `Update.esm` (the only
   masters on the card).
3. `LocalAppData/Skyrim/Skyrim.ini` no longer queues the Bink intro.
4. Root `Skyrim_N3DS.cfg`: added `N3DS_D3D9_QUIET=4` (the device writes stderr
   to the SD card; a boot loop costs ~10^5 lines per run), made
   `N3DS_IRC_PATH=sdmc:/Skyrim/ir/tesv.irc` explicit, and marked
   `TESV_MEMPROBE=1` as measurement-only.
5. `N3DS_D3D9_QUIET` was **not** in the device cfg allowlist
   (`source/n3ds_env_cfg.c`), so it is added there; without a rebuild the key
   would be logged as ignored. `tests/device_cfg_smoke.c` does not enumerate
   this key and still passes.

## 4. Still required before a console test

1. **Done (2026-11-29 18:38):** the current tree is built and packed.

   ```powershell
   powershell -NoProfile -ExecutionPolicy Bypass -File tools/build.ps1 `
       -Mode tesv -TesvGen C:\SkyrimN3DS_build\live_arm_check2\gen_aot328_floatwatch `
       -MemProfile 96x24 -TesvArmSteps 2000000000 -Opt -O2 -Isolated dev29 -Jobs 4
   powershell -NoProfile -ExecutionPolicy Bypass -File tools/build_cia.ps1 `
       -Elf dist\Skyrim_N3DS_tesv_dev29\Skyrim_N3DS_tesv_dev29.elf `
       -Out C:\SkyrimN3DS_build\cia_dev29\Skyrim_N3DS_tesv_dev29.cia `
       -WorkDir C:\SkyrimN3DS_build\cia_dev29\work
   ```

   Toolchain: `C:\devkitPro` is absent; `C:\msys64\opt\devkitpro` exists, which
   `tools/build.ps1` accepts. Build evidence: `dist/Skyrim_N3DS_tesv_dev29`
   (`build_manifest.json`: `mem_profile 96x24`, `source_sha256 44670300...`,
   `generated_dir gen_aot328_floatwatch`; `arm-none-eabi-nm` lists
   `g_fn_table_pilot`/`g_fn_count_pilot`). CIA verification output is in
   `C:\SkyrimN3DS_build\cia_dev29\work\cia_info.txt`. Host suite at the same
   tree state: **227 passed, 0 diagnostic, 0 failed**.

2. **Install the CIA with FBI** from `sdmc:/cias/Skyrim_N3DS_tesv_dev29e.cia`,
   then run it. Do not copy it over `cias/_prev_20261128/` (that keeps the last
   known-good device build).

3. **Collect the log** after the run: the runtime writes `sdmc:/Skyrim_N3DS*.log`
   plus `Skyrim_N3DS_mem.log` / `_prof.csv`; archive them before the next run
   (the previous set is in `_logs_20261129/`).

### 4.3 What the first console run should show

Install `sdmc:/cias/Skyrim_N3DS_tesv_dev29e.cia` with FBI and run it. The device
log (`sdmc:/Skyrim_N3DS*.log`) should contain, in this order:

| line | meaning |
|---|---|
| `IR container: 90899 functions (90102 decoded) ...` | the card's container and exe agree |
| `[cfg] ...` for any ignored key | the root `Skyrim_N3DS.cfg` was parsed |
| `[d3d9] menu.generic.vs: texgen c4/c5 were never uploaded; D3D9 default zeros give texcoord0=(0,0)` | expected once: the measured retail zero-constant case, not an error |
| `[d3d9] Present: frame=N draws=D refused=R rc=0x0` | frames are running; `refused=0` means the bridge accepted every draw of that frame |
| any other `[d3d9] ...` line | the next named gate, in the same format the host uses |
| `Guest fault at ...` | a real fault; attach the log |

Measured on the host slice, the same build state gives `draws` rising by 1 to 2
per frame with **zero** draw refusals after the first texture publication. The
device differs in two ways only: the backend is citro3d instead of null (so
pixels become possible) and the CPU is slower (expect the first frame after
1-3 minutes rather than 34 seconds). **No pixel has been observed yet**: the
first real proof will be the device screen, and it must be recorded before any
"menu renders" claim is made.

### 4.4 Azahar does not run this slice as a `.3dsx`

Measured 2026-11-29 (Azahar 2126.1.2, `tools/run_azahar.ps1`, 150 s):

```
Service.FS  <Warning> Could not read program id ... this might be a 3dsx file
Core        <Error>   Failed to find title id for ROM (Error 0)
HW.Memory   <Error>   unmapped Read32 @ 0x10000000 at PC 0x00207E38
```

The app dies at entry, the emulator stays on its loading screen and no
application log is written. `.3dsx` gets no exheader, so the 96x24/178 MB memory
shape the slice expects is absent. Boot the **CIA** on the console (or install it
into Azahar's NAND) instead; the `.3dsx` artefact remains useful only for
`-Mode menu`-style builds.

## 5. Risks that a file check cannot settle

* The card's `TESV.exe` differs from the host's in 2 header bytes and a run of
  string bytes (`fc /b` first difference at `0x1CC`, then `0xCFD8FA` where
  `41 42 43` became `61 62 63`). **Measured: `.text` is byte-identical**
  (SHA-256 `f41a47ea...` on both, 13,014,016 B) and `.data` matches too; only
  `.rdata` differs (`b9dfa020...` vs `e3742d68...`). The IR container's records
  are decoded instructions from `.text`, so the host container is valid for the
  card's exe - that is why it was copied. Re-check `.text` before copying any
  future container to a different exe.
* `TESV_MEMPROBE=1` is a measurement-only switch. It stays enabled only because
  the engine's minimum-configuration check still needs the fictional 512 MiB
  commit limit; a shippable build must not rely on it.
* The archive-list change adds the cooked BSA set to the port's own loader. The
  index budget is measured and fine, but the effect on the menu path has not
  been observed on a console; revert from `_backup_20261129/Skyrim.ini.root.bak`
  if a device run regresses.
