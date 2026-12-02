# Fast menu boot: production TESV CIA (2026-12-01)

## What this is / what this is NOT

**This package is the production engine path.** `Skyrim_N3DS_tesv_96x24_memgate.cia`
is built with `tools/build.ps1 -Mode tesv -MemProfile 96x24`: it boots the real
`TESV.exe` under the lifted x86 runtime and runs the engine's own startup,
menu and cell-load code. The SD tree follows `docs/CIA_INSTALL.md` section 4.

**Measured status (2026-12-02 00:15):** `dec02b`'s newlib arena is
68,304,896 B (65.1 MiB) and full at 32 MiB of guest pages. The application
region is **already 178 MiB**: the RSF has had `SystemModeExt : 178MB` since
`c82015a`, `build_cia.ps1` refuses an RSF without it, and the deduplicated
`dec02c` NCCH/exheader is byte-identical to `dec02b` (`4f97f939…` /
`e4dcbd36…`). `dec02c` as-is fails makerom with a duplicate `SystemModeExt`.
So the 65.1 MiB arena is the 96x24 leftover after heap/linear/non-heap
reservations, not a 96 MB exheader. The dedup `dec02c` run confirmed the same
`newlib arena=68304896 used=68243760 free=61136` at `map step used=32 MiB`; it was stopped after the arena line. `dec02d` 136x8 cannot build
(libctru OS_HEAP_AREA is 96 MiB, `TESV_HEAP_MIB > 96` is a compile `#error`);
the trim tree + IR4 cfg are prepared but not applied. `dec02e` (96x8) also gave 68,304,896. The exact
host menu deploy (`Data` junction to `harness_menu_trim`, 7.3 MB master, loose
`interface`) breaks that ceiling: `newlib arena=99864576`, `Present frame=8800
draws=0 refused=17598 tries=17598`, `release h=504` thread 13, but `00876f60` 0
and a `64070040` OOM after the draw attempts. `dec02g` names the refusals:
indexed `compact_ready=0 isz=0 count=3012 n=10038 prims=3346`; TEV
`plan_ver=0xffff0300 stages=4 textures=0 native=0`; the fault is a 59-page /
236 KiB bridge at `64070040`. `dec02h` (menu-fixed) then produced real draws:
first `frame=2 draws=1`, last `frame=21100 draws=21099 refused=21099
tries=42198`; `00876f60` 0 and `singleton=0`, so the menu is not up. `dec02f`
reports `region=178 MiB free=67 MiB n3ds=1 heap=96 MiB linear=8 MiB`, so the
`64070040` bridge failure is fragmentation at the ~96 MiB heap, not total RAM.
`dec02i` (96x40) then allocates `guest page pool 32 MiB at 0x1460a000`; the
`64070040` address becomes only a served 59-page bridge with **no guest fault**,
and draws continue (`frame=6700 draws=6699 tries=13398`), but the indexed
refusal still appears. Later the cellprobe reaches the menu state:
`frame=22500 ... singleton=41e9c850 view=424a0c10 inload=0`,
`Present frame=22600 draws=22598 refused=25037 tries=47635`; `00876f60` is still
0. `dec02j` gives the shape state `c=1/2/1 a=2/2/1 uv=0 t=0x0 second=1`.
`dec02k` (untextured fixed-function plan) then removes the indexed refusal:
`indexed refusal` 0, `frame=28600 draws=57195 refused=20296` (draws now exceed
refused), menu state still `singleton=41e9c850 view=424a1810 inload=0`.
Remaining refusals are TEV stage 0 `c2` absent + unbound texture stage. No
capture file appeared. `dec02l` then passes the TEV constants: `indexed refusal`
0, `menu draw refused` 0, `menu TEV refusal` 0, and the last seen
`frame=24500 draws=54388 refused=2696` with the menu state still
`singleton=41e9c850 view=424a0c10 inload=0`. Only 2,762 unbound-texture pixel
plans and one `rcp` shader rejection remain. `dec02m` (white sampler) removes
the unbound-texture line but replaces it with 29,062
`SetTexture: 2D texture rehydration inside BeginScene/EndScene is not
implemented` and 29,065 backend rejections (`frame=24200 draws=24199
refused=31197`), so it is a negative result. `dec02n` (96x48, TEX 12M/16M,
32 MiB pool) removes the rehydration line entirely (`0`) and keeps the menu
state (`frame=27000 singleton=41e9c850 view=424a1810 inload=0`), with
`frame=27400 draws=77128 refused=16749`; the remaining rejections are 11,328
backend + 5,664 `menu.generic.vs` not the fixed CPU transform. No `00876f60`
claim.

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
| dec01d (HEAD 6f9d936) | 1,800,128 B, SHA-256 `7d727ca5abfcf444bab40e672b3c0773a8b7d779b37dd0ccc0860ea3c871b92c` | `781e49a5.app`, 1,770,496 B, SHA-256 `f841cb59e7c1596eec0330dec8a1544d598ae0ee5ffe518c5e8e4c1d6aa2bbc7` | ELF 14,687,432 B, SHA-256 `e232056193da8f4feef7faf53a5d8051f3b5343bbbf915a363619f6ee8c1c79c`; built 15:42:12; source `246424c0…` |
| dec01e (HEAD 2f683c6) | 1,800,640 B, SHA-256 `e96b4936f5687bb2e7cdb0f8852051f89f361837eb869d01e6b8f4c2cea8b86b` | `62666f3e.app`, 1,771,008 B, SHA-256 `d33f39c64f732582cda2230d189b18dd2dfd4766e8bdaa9968daea1b8b384056` | ELF 14,689,060 B, SHA-256 `7bf468291d6cd4db97f90859be8aaf5d7875f121548786883466fcd15b8bc83a`; built 15:51:32; source `16216544…` |
| dec01f (HEAD d7867d2) | 1,799,616 B, SHA-256 `d44b323a4ac720c168b86091e525ba492b9995690d1ca7e8a2da576d5896cde7` | `56b815f5.app`, 1,769,984 B, SHA-256 `d62c4a5eb3bea471ef5910755fd078ad2ec1e164125d313e8b686f1118ed0434` | ELF 14,654,708 B, SHA-256 `93a0db55508e9be245b073b9971a9d25010165f933d15eb9276f4aa6a46bc642`; built 16:04:41; source `a1797ad6…` |
| dec01g (HEAD 91e0480, includes 95a7ec3) | 1,800,640 B, SHA-256 `543a252db45c2d13902bca529882275c7725334abf3708c80cb906a92f28c966` | `77713063.app`, 1,771,008 B, SHA-256 `39f4a9260a5efece243f70c309f0837eba5de0422d5d693fd53b63af19aef1d3` | ELF 14,660,836 B, SHA-256 `68547f7f16c09de8b95c7d2979df402434d39a234d4b42fb51e9536f02dbe67b`; built 16:26:59; source `7e6cf5f1…` |
| dec01h (HEAD c976aa0, includes 5822ce2) | 1,800,640 B, SHA-256 `e4e9e0bebbd0f1319e42112f1c847a9e1fc4050b699a265b6bd138b5ae21a6bb` | `67883add.app`, 1,771,008 B, SHA-256 `b9b2d027a2eabb02256a1f29f744bd2e6d738be05bce1a280d8a85107294d75a` | ELF 14,660,952 B, SHA-256 `23a49993b837a7a10f00665fd84e31de412bdf5b5c9150f00474eda7c7871308`; built 16:39:45; source `a0e4eefa…` |
| dec01i (HEAD 3890071) | 1,800,640 B, SHA-256 `44eafaf41078db96e498d81267fc54348234258de2fb3bcade27160651cdc9e3` | `570e781e.app`, 1,771,008 B, SHA-256 `03942fd26fe0fe8297a9d284abe536d9caab0b84cff3bd8a3ae3a97fa76495a1` | ELF 14,665,468 B, SHA-256 `1c0e128820d1e07862bbd965ad91de90caf7330859b92c7c51d9a68a1e2cf3b4`; built 17:04:44; source `48f9af4a…` |
| dec01j (HEAD 255231e) | 1,800,640 B, SHA-256 `a9a47d1c2ff4ea527dd01ce95021b69686e217a28aa3f22e5d36ecd5e483baef` | `058c5bb1.app`, 1,771,008 B, SHA-256 `fa4ce180e2273f84e113a7526b2b4830c917123c9c4b85b38c1af706726977a9` | ELF 14,665,620 B, SHA-256 `f7861035801d187b7e5fe9541ce48e241f52e8a676f9d21ec8e337538f0bb77c`; built 17:20:29; source `7b627f9e…` |
| dec01k (HEAD ce7b197; tree f02bb3d) | 1,801,152 B, SHA-256 `35053ba86ba7fc16787ef59f60b949790b8bc6ebef35e7488a5bb3b37f628d99` | `41ca3568.app`, 1,771,520 B, SHA-256 `801e4d6a79ae5d35546dfb787f617649d966964b36717e41adbb988a797d6150` | ELF 14,665,792 B, SHA-256 `4b1919c046e3595ec3b2e97923286a41ec2bca1eedfd6bd0bfa08ac06112b019`; built 17:37:35; source `a6848cbe…` |
| dec01l (HEAD be7da9f) | 1,801,152 B, SHA-256 `49593e4736d622cad4daced8759d6fa8d26e6fc6b84fa5108850126fffa43590` | `108d1bb8.app`, 1,771,520 B, SHA-256 `cb5a1fe4e7a461ec1f3ec5113e1745b993b6b2897e405f998023a67e14c5afef` | ELF 14,666,096 B, SHA-256 `94a26b9f9e1e3dd8498b5ab7fc0b7fb45702e301acca5dc98ca2b35e4740f550`; built 17:52:10; source `857c79a6…` |
| dec01m (HEAD d75c8cf) | 1,801,152 B, SHA-256 `74a8031f36f1033f8aeabe5f282358c190994eb97c118fd25fc35074328e5007` | `7ce85e2b.app`, 1,771,520 B, SHA-256 `3a060b786770717e45425dba5849ff41f55126e8447f6283d1cc6116d8abaf1f` | ELF 14,666,972 B, SHA-256 `d2e8d1dac15e7c4ac85d9ac30b17c1ed303a24a5cb3c540b4dcfc46f658e9dc0`; built 18:15:39; source `3c23c586…` |
| dec01n (HEAD 2a6bc07) | 1,801,152 B, SHA-256 `01e5e2e91323a779e89a8c50f224942cd6d5d19396dc513db580230c9bb51ca1` | `7efd6486.app`, 1,771,520 B, SHA-256 `130f0ba1328199408a962cb94564bab938331168fc3b7b437f13713e3dc0a743` | ELF 14,667,752 B, SHA-256 `47be52feea125e23e61579b8e9e78ce78ee6058a82b456b83727d22880e35b94`; built 18:26:05; source `828b742c…` |
| dec01o (HEAD 28fec8c) | 1,801,152 B, SHA-256 `3efde3ae27df1f4c544ab772fe73cb6295fd6cc01c87bfce5c8782cd6ff536f4` | `75f55ed4.app`, 1,771,520 B, SHA-256 `579d46b74f916bad1aa9792eca2909696c6128d3d5d16723e24ada0b0dcab66b` | ELF 14,668,196 B, SHA-256 `d24a75e04b0a1e452398681f80a9fbfb2ae8a32a1c3c441dde8f8387b52f535e`; built 18:37:12; source `156d36ed…` |
| dec01q (HEAD 36a469f; tree 8a2451d) | 1,801,664 B, SHA-256 `740801df7c2926d2db0a713887e61ecd13a23b6898a070d99aea0d3171ca35e6` | `30110c2b.app`, 1,772,032 B, SHA-256 `749c77ca05f242af9312b818211fec8b5552670078d29c4729030f7843e541d8` | ELF 14,669,516 B, SHA-256 `9f85aa0493097835d3128abd2b48185c9043ff06212bb3344da1066a99fda978`; built 18:59:50; source `ba837e5e…` |
| dec01r (HEAD 72df938; tree 665e7ac) | 1,801,664 B, SHA-256 `a939eedf2b59671d67793acc27a7faf0dedb354c0a9fcb1e263b382f6e001b4f` | `44a8359e.app`, 1,772,032 B, SHA-256 `896ea7463c45efe3957863c7590786b290f7d37092e6bbda2a3352d9783d95a5` | ELF 14,669,208 B, SHA-256 `654b7188cab923c3ec68027ceeda4d96a53b5f9dfc030660278eee3f5f2dee18`; built 19:09:12; source `bd6c0f9d…` |
| dec01s (HEAD bb3b131) | 1,801,664 B, SHA-256 `1ce92834ed607d66b6521b28ea264e13e634455b3d3c0e5997be464bffc79604` | `02766e7a.app`, 1,772,032 B, SHA-256 `1b5a91aa3eaf1a5660ad3c6359b03211bf0a22d3f17be3f7f791ff3a83d81ddb` | ELF 14,669,472 B, SHA-256 `370ed5f30b55e66a31a569496dcd0b1bb47415869f46eff4627e67aad595ea7e`; built 19:35:43; source `378c04ad…` |
| dec01t (HEAD 9eaf85a) | 1,801,664 B, SHA-256 `d595d42a842cfcd135066d663bdaf947f1167884df5e82b9d530ce7ce912c527` | `7fc274e0.app`, 1,772,032 B, SHA-256 `1b5a91aa3eaf1a5660ad3c6359b03211bf0a22d3f17be3f7f791ff3a83d81ddb` | ELF 14,669,476 B, SHA-256 `42d6909be392749f11da5a0ef36d7862ce9abd1d7520be306f9bf617e1bbe7c8`; built 19:53:58; source `e094e20e…`; `.text` byte-identical to dec01s |
| dec01u (HEAD 3726827) | 1,801,664 B, SHA-256 `a11c5941c5cfffda3961811000a32f82cd52e252ff9cb97fc02cd2b7df53cd14` | `6cb55790.app`, 1,772,032 B, SHA-256 `867b18c6f884f96e7278040c17c7a81cdaf331b4a15bc0bee941b9035264639e` | ELF 14,669,504 B, SHA-256 `01bd144e78baaf85eda18dd2b6da54cb21680927eb8aa15037881c714a72e26c`; built 19:56:58; source `8b79f3ff…` |
| dec01v (HEAD 5f448c1) | 1,801,664 B, SHA-256 `abf58def8073be7fc48889cc99ab977ca79946f6b65660e68d7c0b99b3ee5088` | `67ec579a.app`, 1,772,032 B, SHA-256 `becd6525c1444a03aa259235b1c5e3a667869d8b123ab00de4b98f3e7a62761d` | ELF 14,669,432 B, SHA-256 `22de56df7f05c1d45831a73c677b559f2f355a42e2d655ee3e54d1195cd036c1`; built 20:04:44; source `cda4716e…` |
| dec01x (HEAD 4754bf0) | 1,802,176 B, SHA-256 `7287434bbe702285a115524da3d241492d2b51c1a6c4fef467b563cf2bc6a5fd` | `5449038e.app`, 1,772,544 B, SHA-256 `f1ede0f9b9b96ca83978b03d325a0d6c9f76f6ba52867e839a404b31e955537f` | ELF 14,675,016 B, SHA-256 `1b7796942abc2ff241b6e427647b0d401dff647763ab57861a02d5aaf01fbb60`; built 20:24:12; source `0b541edc…` |
| dec01y (HEAD d035c9c) | 1,802,176 B, SHA-256 `e5b572cd8acbc57acdd126a5abf32354154490a4b1fe677f6624e2fc126ab903` | `532c3c1b.app`, 1,772,544 B, SHA-256 `ec2e9c8623ff4fd15a2e5680f7ef2b22f408d61f3eaae3cd9002601183bd0464` | ELF 14,675,012 B, SHA-256 `0477f12384e6888468380776f30f34e2cbcc7a5ef464a96f9ac790e28938f094`; built 20:41:09; source `92cb8994…` |
| dec01z (HEAD 29235db) | 1,802,688 B, SHA-256 `3162c8f6bd45c5b5c835fe8b8852bf2943a515c6520bc792f0056bb98cf72d19` | `0fbc0e7a.app`, 1,773,056 B, SHA-256 `c6439c8bb0017cd5ea38f39ceb581985d089c163297985b906715804e1bf08e5` | ELF 14,676,348 B, SHA-256 `8c1005b514ce1b5104be08a7b241a89f388b33286a03a7a101a57d9fccc33826`; built 22:02:19; source `8f821250…` |
| dec02a (HEAD 825fb05, packaged only) | 1,802,688 B, SHA-256 `65bf73b6d318329da9d150c3f61bc3999b4b32743e0b6cde64d3ac3ec6def90f` | not installed | ELF 14,678,640 B, SHA-256 `a374637ecb7a5f857c24c7e93166018a66fb235f2d7f1acff6888d64f08ca969`; built 22:27:33; source `b2bf067f…` |
| dec02b (HEAD 5be1002; source same as dcd4fde) | 1,803,712 B, SHA-256 `0f4912901396c77f37633acc6fe0c5612e1e360a9a01ef9276b8c1021b3d844a` | `506f1a8e.app`, 1,774,080 B, SHA-256 `4f97f93967818a4290c92b822faff059c0c9fc4420d7e86e97fe54bbfb62fe25` | ELF 14,686,096 B, SHA-256 `45355b114e7b507de87e248d177cbb12dbdca776bb8f4b6d4b01da118f94f536`; built 23:52:24; source `01e8a577…` |
| dec02c (HEAD 49bf4b2, dedup RSF) | 1,803,712 B, SHA-256 `053fed1347ebd108a03adc3a1cd783ae2281b858d27df322d5ec61d6a271c975` | `2dfe2eef.app`, 1,774,080 B, SHA-256 `4f97f93967818a4290c92b822faff059c0c9fc4420d7e86e97fe54bbfb62fe25` | ELF 14,686,096 B, SHA-256 `fbf53d67b294ffdaa126f73fc51eda5f7b3760da593c17ac94ce14fa9522ad4b`; built 00:09:05; source `01e8a577…`; dedup RSF `9a1e0bf2…`; NCCH/exheader identical to dec02b |
| dec02d (HEAD 62eb0cd, 136x8) | not built | not installed | `#error` in `tesv_slice_main.c:68`: libctru `OS_HEAP_AREA` is 96 MiB; `TESV_HEAP_MIB > 96` is rejected. 136x8 is .3dsx-only; CIA profiles are 96x24/96x8. |
| dec02e (HEAD f69033b, 96x8) | 1,803,712 B, SHA-256 `3b7c217050cbe901668489add34e523b508e16d974f156ecb413973094415a69` | `36f13b9c.app`, 1,774,080 B, SHA-256 `4427b49973d9daadf96243d6edce233f58088b0d7b05bad94511e79712d58ed4` | ELF 14,686,096 B, SHA-256 `3d8b9a24d526920c8851b250e7d80dfadc97ed71c2f3a405fe8751e131d5e8ee`; built 00:24:30; source `01e8a577…`; defines `96x8` |
| dec02f (HEAD bbcda66; tree 8d45c48, 96x8 diagnostic) | 1,803,712 B, SHA-256 `6f999f611597ca74b354a15c7720c882ed724945d209c74329df0bf42b6b0f8f` | `2dea35ea.app`, 1,774,080 B, SHA-256 `a45d42ea7ec548f5c96cf80b693aa9e78d6040d775dc9dad925855fd2ccef8b2` | ELF 14,686,800 B, SHA-256 `7be184a8e36f23288a6e98ff2f904c00c5da6b43bddb9e26828d2539c47204df`; built 00:35:37; source `0c70e65f…`; adds `[mem] region=…` |
| dec02h (HEAD 4ba892d, 96x8 menu-fixed) | 1,805,248 B, SHA-256 `ab0e38affb68ad1038a2f162fc3caf84f1fce6a9b34e7ec14b9b4dbe9ceb7f98` | `3e09580f.app`, 1,775,616 B, SHA-256 `64f60c53b6f2f29ce8af13faecd5c0100362e14faa71ea076ad24e6dcc70a731` | ELF 14,702,788 B, SHA-256 `2b32da348e0ec7404bea22d2b23c84737dc0f15d0fb8f837518e644b1918e4ec`; built 01:59:30; source `f3d3e05c…` |
| dec02i (HEAD abd4bec, 96x40 second pool) | 1,806,784 B, SHA-256 `73d3cc507673c943509f20b75893abb073b32770539b9ba929cd8552ecd80fa2` | `2a670403.app`, 1,777,152 B, SHA-256 `8f7b6b53110def6b41915256ec58fa29867a3bfbb48870a6c247300da4beb2da` | ELF 14,714,548 B, SHA-256 `f0a224e3ce70f932a558231cce9a5059d6dc24e27369924ee97f90ef713f63d5`; built 02:18:50; source `8f8da180…`; defines `96x40` |
| dec02j (HEAD bfe92f6, 96x40 diagnostic) | 1,806,784 B, SHA-256 `e0a4e07af859085cccf9f79aaf291fc60539ea785518ce67d7792e77e5948fb6` | `324a6f41.app`, 1,777,152 B, SHA-256 `b82707a9cd930f9f5cefe475d1d7c5d8ccd995734921f962a817739879a1a7cc` | ELF 14,708,464 B, SHA-256 `e59b5573d07637f550719f82797e6672075e6d7b357ff9ccbb626fa7b2c1ea71`; built 02:32:53; ELF contains the state fields |
| dec02k (HEAD 5d06861, 96x40 untextured menu plan) | 1,806,784 B, SHA-256 `bcf35dd8d690e84521eff376eb8b9e5b6d60e9bd2b56442ae9fb43d150aec50c` | `46d0092f.app`, 1,777,152 B, SHA-256 `bbfae68d7ccc422a4501887c5f3cc3c392b4b2a9da314911365f007c92e33124` | ELF 14,708,760 B, SHA-256 `f69c4cfcd7ba3299c7e617499477e2d4e9b2a75b1c77e839f7e28f913247d979`; built 03:05:01; source `8b516f94…` |
| dec02l (HEAD 27eda64, 96x40 TEV constants) | 1,806,784 B, SHA-256 `d94b9ca5a30da61627cb73485feb39e30685fe7d787484108bf57f6c959ba586` | `56133873.app`, 1,777,152 B, SHA-256 `9c12729cea1d3b651148c12d17e9a7361cce238eaf4232db7ff4a7997dff9a03` | ELF 14,708,768 B, SHA-256 `7a2da9b5e4ddf346bde3caaefe443584103c6d817b47089a0306cb6ef0eb0e4a`; built 03:29:14; source `61d8540b…` |
| dec02m (HEAD 5cfe775 + decl fix, 96x40 white stage-0) | 1,807,296 B, SHA-256 `79673d36a6444d4254d6f8229480bb55b5abf5bd9a3c2b6c08b02a4e79886878` | `65527e37.app`, 1,777,664 B, SHA-256 `a712a18e2b9773fbc7f8e796ffc73f68250a0b8f86b4504a43e04196667a2465` | ELF 14,709,768 B, SHA-256 `f9bdebee76141941a0e24d5ef91b03262b2670d17f987e94839fe5ac47be5c00`; built 03:57:24; source `3e27c305…`; local typedef-order build fix; negative (rehydration) |
| dec02n (HEAD 6eeaba5, 96x48 white + TEX 12M/16M) | 1,807,296 B, SHA-256 `6fd900c2616fd3ff309ea49ddab81610fbf45f29a3fbc2ae3b8c546e206fe9fa` | `4e8145dd.app`, 1,777,664 B, SHA-256 `4c12902cc245114cae45cffef042a0a832532ea73fd80a7abd5e4625d0eaad46` | ELF 14,709,768 B, SHA-256 `3247def73fe94bb29cc71e0c6535d6087eb08b935bd8036e7fb9210fe1278754`; built 04:19:22; source `3e27c305…`; defines `96x48`; pool linear_free 14809 KiB; rehydrate 0; frame=27400 draws=77128 refused=16749 |
| dec02o (HEAD afa931f, 96x48 menu-VS dump) | 1,807,296 B, SHA-256 `6f4e75947bc36c8b78fe4a99d97fb1cec9f23d04c5639f91d66f413cfa97ff7f` | not installed | ELF 14,713,876 B, SHA-256 `2bc1d925f42d2f5a9b18fd2af4686115ab2fb4a737a9fddc69a98ae37dabe9f1`; built 05:11:59; source `15dd16ad…`; defines `96x48`; ELF contains `[menu-vs] unsafe`; kept packaged while the Riverwood run is active |
| dec02q (HEAD 5f1bef9, 96x48 mem stats) | 1,811,392 B, SHA-256 `6e204ea64279a5e54dc48a5507b98ee6aaec9f94443230241eab5813fef9c8f5` | `27690de3.app`, 1,764,352 B, SHA-256 `d0a0d228c5e3b60359f7a976fcf5da529262d28ac6829fece83e672d06151602` | ELF 14,730,404 B, SHA-256 `78b8baea9d67de890e0161b66074d13f599abcc6de2e77774ba96bbdd2b5655f`; built 06:46:43; source `68e1f527…`; defines `96x48`; ELF has `N3DS_MEM_EVERY` + `[guest] map slab_backed=` |
| dec02s (HEAD 18a454e, 96x48 220 B COM slots) | 1,813,440 B, SHA-256 `841f26e94c5cbd52bf27ef9e43e21d8127c7262ba4d6ab266b1cbec79422b5e6` | `2e2c482c.app`, 1,783,808 B, SHA-256 `3c33e7ad1a01078ba15d41bda4f45b32b95631c9919339fd69063c44e3e4eeed` | ELF 14,744,064 B, SHA-256 `60900cc4bdbcd060f1abf60c33908e814368444173c2a917d945e02343e7a2d8`; built 07:21:38; source `02b75dbd…`; defines `96x48`; ELF has `d3d9_obj_table=` + split map |
| dec02t (HEAD 16657c6, 96x48 SP fix + tex release) | 1,814,976 B, SHA-256 `ef9e2b2dc37f2585b6a45e1a7845f8e17aaf97d2c6987201b906980cb294016e` | `77ea4374.app`, 1,785,344 B, SHA-256 `469d6c5bded730da975df3c3256c3e4bfab3ef8f1818a30dca5a31fe48c5bd65` | ELF 14,754,892 B, SHA-256 `798c216364707e53faa6ce868e915945fbd92e6851e0e7ebd766a9999fbd22ca`; built 08:56:34; source `ec6a6121…`; defines `96x48`; ELF has `[guest] map check sp8=` + `N3DS_TEX_RELEASE_MANAGED_STORE` |
| dec02u (HEAD 5ccf217, 96x48 IR arena + swap) | 1,816,512 B, SHA-256 `f857b3c37e0f95cd02c43c7a8c548e9ce8130a03f55131fc69dbb91f8ac99ef2` | `30ca73d0.app`, 1,786,880 B, SHA-256 `c9e81966ece91a35f6d38570b7c6eb7585d5633ca882e9ef09ac810858aa45c9` | ELF 14,768,320 B, SHA-256 `d5e3cab6dee68149a3c1bca35b2fb0b8cac1e826b4eab86e759fd0f317c1b3b7`; built 10:12:20; source `1917dcf5…`; defines `96x48`; ELF has `irdec_retired_bytes` + `swap_tab_bytes` + `swap_blob_linear_bytes` |
| dec02v (HEAD 76f3d07, 96x48 pinned-block evac) | 1,817,536 B, SHA-256 `21a7216c3b3efb5fe6ff87145ebed822d1388e8e8e7e16f62bd5113c0afe6006` | `56611bc9.app`, 1,787,904 B, SHA-256 `a24ec5a0a7f29a95d96e51ef8fc2cf0dc2ad66848b76184866a9504826f73f56` | ELF 14,812,256 B, SHA-256 `3566263f06ea157597b50b8aa3335c94f10983267a9405a31a353412325e8302`; built 12:44:04; source `35d7981c…`; defines `96x48`; ELF has `irdec_evac_bytes/total/cap` |
| dec02w (HEAD 38201f0, 96x48 evac control fix) | 1,818,048 B, SHA-256 `916bc2915358e9facccf455af3b5771f38437657062633fffe502f2ab84446d6bd` | `799b0142.app`, 1,788,416 B, SHA-256 `045f50cc7c94babbe23cb8aaa252150a08fe53ec61670bf601325913cf5f2646` | ELF 14,819,824 B, SHA-256 `95208336eb1aa1a2c85d6d0c07e3aa463d70486e96ca6b3730590648359e3fb4`; built 13:48:54; source `bf985ddb…`; defines `96x48`; ELF has `irdec_evac_events` + `skip_untracked/_pool/_cap/_malloc/_mismatch` |
| dec02x (HEAD 06e3774/01531b3, 96x48 fault diag) | 1,819,072 B, SHA-256 `12c2515632cddd6ac3190ff5092e5db6865199e1e5b1fa302cd1f3b17fb3a528` | `4f7d5706.app`, 1,789,440 B, SHA-256 `17333a15596bd6f8db21af3db3b19aed0a72d3289b30cd26a6b0b86c597b70c9` | ELF `3eea0f7c…`; diagnostics `TESV_FAULT_REGS` / `N3DS_PC_RING` / `N3DS_PC_HIST` / `N3DS_IP_WATCH` |
| dec02z (HEAD aa4b093, 96x48 lock-window free list) | 1,820,608 B, SHA-256 `38908a08949dead79731c8387cdf38344beaabd4e5b8d55746b65a3c169f163d` | `56337fdb.app`, 1,790,976 B, SHA-256 `6db813d5f6b45ab44667420a3dbeaf5422d33bfe6eea7fcb5e913eb81c204ca3` | ELF `6dd589c9…`; lock-window free list `0x31000000..0x3EFFFFFF`; Obj 224 B, table 1,835,008 |
| dec02r (HEAD `c1c1dfb`, 96x48 cd34/48dd carriers) | 1,812,928 B, SHA-256 `266a2437004e739e10c68c04beff82270ef17c9407884282643b6653fdf361f5` | not installed | ELF 14,730,896 B, SHA-256 `5bc788984a978f09beea2a6f0ff7ec5be8e94e8f53393bf6d3d9dd9928643e43`; built 07:10:45; source `14372068…`; defines `96x48`; Update.bsa `cd34e497` color1 carrier + `48dd9028` paired-PS row; follow-up 3D-fog visual artifact |
| dec02p (HEAD `2793602`, 96x48 PICA-VS 3D fog) | 1,809,856 B, SHA-256 `617658b8cb149ba29bfe506ba3694f5240020ddcabab4ed2f6cde2dd3880b633` | not installed | ELF 14,727,340 B, SHA-256 `df476c586c5355fc8c6ed0643c6af0675f6a447e509547d8b9241599f6257eee`; built 06:22:07; source `6906110c…`; defines `96x48`; `lit.vs.19a5aa4f`/`9ed41037`/`d6017dc6`/`20d17633` runtime-enabled with a TEV fragment submit; packaged for the post-cell 3D-fog menu visual test |
| dec02g (HEAD 5c001da, 96x8 diagnostics) | 1,805,248 B, SHA-256 `ba64eeef57ff4fab5decb0b0c5806a435af03955f9b665f70f9a9b6683895310` | `7bfd1975.app`, 1,775,616 B, SHA-256 `e1eca9a2aa1396f62aeaae1ceacf7fcfbf68ec670e1d530e3df9926236c4a4a3` | ELF 14,696,396 B, SHA-256 `e3ad162cec67111103c35bf0e04ccf02db93394619519c27cf03eb6d48620547`; built 01:38:59; source `fbc535d4…` |
| dec02e trim, 96x8/TEX8M | running | 0 | 0 | 7.3M master, 3 BSAs, ir/Plugins/Prefs; first 640x480 renderer fail fixed; second run arena 65,396,736 at 32 MiB, no fault yet |
| dec02e exact menu deploy | stopped (fault) | 0 | 0 | arena 99,864,576; Present 8800 draws=0 tries=17598; 00876f60 0; release 504 thread13; fault 64070040 thread13; 16-bit/TEV refusals |
| dec02g exact menu diagnostics | stopped (fault) | 0 | 0 | indexed `compact_ready=0 isz=0 n=10038`; TEV `ps_3_0 textures=0 native=0`; bridge 59p/236K at 64070040; 00876f60 0; Present 5200 draws=0 tries=10397 |
| dec02h exact menu, menu-fixed | stopped (fault) | 1 | 0 | first draw `frame=2 draws=1`; last `frame=21100 draws=21099 tries=42198`; 00876f60 0, singleton 0; fault 64070040 after first draw |
| dec02f region probe | **pass** | 0 | 0 | `region=178 free=67 n3ds=1 heap=96 linear=8`; first arena 36,417,536 |
| dec02i 96x40 second pool | running | 1 | 0 | pool 32 MiB at 0x1460a000; 64070040 served bridge 59p, no fault; draws frame=2..6700 (6699), try 13398; indexed refusal still; 00876f60 0 |
| dec02j 96x40 state line | **pass** | 1 | 0 | `c=1/2/1 a=2/2/1 uv=0 t=0x0 second=1`; menu state frame=26500; draws 26798/refused 41759 |
| dec02k 96x40 untextured plan | running | 1 | 0 | indexed refusal 0; frame=28600 draws=57195 refused=20296; menu frame=28000; remaining TEV c2/texture-stage refusals; no capture file |
| dec02l 96x40 TEV constants | running | 1 | 0 | c2/menu draw refused 0; frame=24500 draws=54388 refused=2696; menu frame=22000; 2762 texture-stage unbound + 1 rcp; no capture |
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

### BSA tree, dec01c, 8 MiB diagnostic (IR block; `[ir] decode failed:` absent)

Run 15:36:37–15:38:28 on `7f0c5f7b.app`, both caps flags plus cell-probe,
`N3DS_IR_CACHE_MB=8`:

```text
[cfg] N3DS_IR_CACHE_MB=8
[probe] cell probe flag present: presenter reads the cell tuple
Guest fault at 009c9fad: IR: block does not fit the decode cache
run rc=1
guest_used=60128363 steps=2000000000
app_region=178 MiB free=51 MiB
IR cache: blocks=62353 bytes=8380488 hits=89128423 misses=62354 evicted=8380488 gap_entries=37476
```

Watchdog tail: `io=26.1MiB frames=0 draws=0 ip=009c9fad last_call=00f56c95`.
`[menu] enter 00876f60` = 0; `[d3d9] Present` = 0; no `[cellprobe]` line (no
Present). The expected verbatim `[ir] decode failed: arena_flush rc=… used/cap
… idx_full=…` line was **not printed**: a search of every captured log for
`decode failed`, `arena_flush`, `idx_full`, and `[ir]` found none. The fault is
the execution-cache block-fit path (`ir_exec.c:1775`, generic
`IR: block does not fit the decode cache`), not the `ir_decode.c` arena-flush
path the new diagnostic covers. The new line therefore does not explain this
failure; the next instrumentation must be at the `ir_exec` block-fit path. No
other cache sizes were tried.

### BSA tree, dec01d, 8 MiB (new diagnostics: no line printed)

Run 15:43:12–15:45:07 on `781e49a5.app`, both caps flags plus cell-probe,
`N3DS_IR_CACHE_MB=8`:

```text
[cfg] N3DS_IR_CACHE_MB=8
[probe] cell probe flag present: presenter reads the cell tuple
Guest fault at 009c9d3a: IR: block does not fit the decode cache
run rc=1
guest_used=60128363 steps=2000000000
app_region=178 MiB free=51 MiB
IR cache: blocks=62363 bytes=8381032 hits=89058594 misses=62364 evicted=8381032 gap_entries=37326
```

Watchdog tail: `io=26.1MiB frames=0 draws=0 refused=0 tries=0 ip=009c9d3a
last_call=ff0001d0`. `[menu] enter 00876f60` = 0; `[d3d9] Present` = 0; no
`[cellprobe]` line.

**No new `[ir]` line printed.** The captured stderr has no
`[ir] fetch refused:`, no `[ir] decode failed after retries:`, and no
`[ir] decode failed: arena_flush …` line; a search of every captured log for
`[ir]`, `fetch refused`, `after retries`, and `arena_flush` found none. The ELF
does contain the new strings (`fetch refused`, `decode failed after retries`,
`arena_flush rc=`), so the build has the instrumentation; the runtime refusal
path did not reach those log statements. The only engine evidence is the generic
`Guest fault` at `ir_exec.c:1775`, with the 8 MiB cache fully evicted
(`evicted=8381032`, `gap_entries=37326`). The next instrumentation must be the
generic `rt_unimpl` call/fetch-return itself (or the caller's block-fit
condition), not another cache size.

### BSA tree, dec01e, 12 MiB (swap_block backing OOM)

Run 15:52:11–15:53:21 on `62666f3e.app`, both caps flags plus cell-probe,
`N3DS_IR_CACHE_MB=12`:

```text
[cfg] N3DS_IR_CACHE_MB=12
[guest] backing nomem: swap_block used=55774315 limit=96468992 slab_backed=46243840 base=40000000 page=7307 swap=1
Guest fault at 41c8b000: guest memory backing failed: out of memory
[swap] enabled=1 out=0 in=0 live=0/33554432 ratio=0.00 resident=7321 target=8192 dropped=0 fail(nomem=1 budget=0 incompressible=0 unsafe=0 reissued=0)
[mem] pages: first-touch 11308 (anon 7318, file 3990), dirty-written 0, decommitted 48, evicted 0 (clean 0), reloads 3, failures 1
run rc=1
guest_used=55774315 steps=2000000000
app_region=178 MiB free=51 MiB
IR cache: blocks=53850 bytes=7078640 hits=48153187 misses=53850 evicted=0 gap_entries=9823
```

Watchdog tail: `io=23.2MiB frames=0 draws=0 refused=0 tries=0 ip=00f52e8a
last_call=00f52e30`. `[menu] enter 00876f60` = 0; `[d3d9] Present` = 0; no
`[cellprobe]`. The new line names the cause: **`swap_block`**, with swap enabled
(`swap=1`) and `fail(nomem=1)`. No menu/frame is claimed.

### BSA tree, dec01e, 8 MiB (early arena_flush)

Run 15:53:47–15:55:42 on `62666f3e.app`, both caps flags plus cell-probe,
`N3DS_IR_CACHE_MB=8`:

```text
[cfg] N3DS_IR_CACHE_MB=8
[ir] decode failed: early arena_flush rc=-1 used=8380424 cap=8388608 blocks=62373 live=73 evicted=8380424 (009f5a56)
Guest fault at 009f5a56: IR: block does not fit the decode cache
run rc=1
guest_used=60128363 steps=2000000000
app_region=178 MiB free=51 MiB
IR cache: blocks=62373 bytes=8380424 hits=89199110 misses=62374 evicted=8380424 gap_entries=37402
```

Watchdog tail: `io=26.1MiB frames=0 draws=0 refused=0 tries=0 ip=009f5a56
last_call=009f0f70`. `[menu] enter 00876f60` = 0; `[d3d9] Present` = 0; no
`[cellprobe]`.

The named IR8 cause is the **early arena flush**: `rc=-1`, `used=8380424` of
`cap=8388608`, `live=73`, `evicted=8380424`. This is the previously silent early
branch; it fires immediately before the generic `Guest fault`. No menu/frame is
claimed.

### BSA tree, dec01f, IR8 + swap 24/16 (partial)

Run 16:05:27–16:26:39, stopped for dec01g. Both caps flags + cell-probe:

```text
[cfg] N3DS_IR_CACHE_MB=8
[cfg] N3DS_GUEST_TARGET_MB=16
[cfg] N3DS_SWAP_BUDGET_MB=24
[swap] enabled: compressed_budget=24 MiB resident_target=16 MiB
[d3d9] Present: frame=70900 draws=0 refused=0 tries=0 rc=0x0
[menustate] frame=283800 singleton=00000000 flag94=0 view=00000000 view+10=00000000
```

StartMenu 0; 712 `Present` lines, last `frame=70900 draws=0 refused=0 tries=0`;
no fault; io=33.0 MiB. The swap fix works (`24/16`) and the early
flush/OOM stops are gone, but the run still presents with 0 draws. Partial run,
stopped early.

### BSA tree, dec01g, IR8/16/24 + Clear/late-state (partial)

Run 16:27:59–16:34:25, stopped for the sync-key probe. Same caps/cell flags:

```text
[cfg] N3DS_IR_CACHE_MB=8
[cfg] N3DS_GUEST_TARGET_MB=16
[cfg] N3DS_SWAP_BUDGET_MB=24
[swap] enabled: compressed_budget=24 MiB resident_target=16 MiB
Clear: refusal count = 0
[d3d9] Present: frame=17400 draws=0 refused=0 tries=0 rc=0x0
[cellprobe] frame=17000 holder=00000000 cell=00000000 ws=00000000 grid=00000000 singleton=00000000 view=00000000 inload=1 latch=0
```

Last movie `Interface/LoadingMenu.swf`; `[menu] enter 00876f60` = 0; no fault;
io=27.8 MiB. The Clear fallback/cap works (0 `Clear:` refusal lines) and the
late-state default is active, but `draws=0`/`tries=0`; the cell probe is all
zero with `inload=1`. Partial run, stopped early.

### Sync-timeout cfg probe (key ignored)

Probe 16:35:04–16:35:44 with `N3DS_SYNC_TIMEOUT_MS=50` in the cfg:

```text
[cfg] ignored 1 line(s): unknown key, malformed, or over the 48-entry capacity (applied 9)
```

There is no `[cfg] N3DS_SYNC_TIMEOUT_MS=50` line and no `[sync] ... WAIT_TIMEOUT`
lines. The key is read by `source/win32_sync.c:241` via `getenv`, but it is **not
in the `n3ds_env_cfg.c` supported_keys allowlist**; the device cfg cannot set it.
The 1800 s sync run was not started. Testing the host sync-timeout workaround on
device needs an allowlist entry (or another device env path) and a rebuild. No
menu/frame is claimed.

### BSA tree, dec01h, sync50 (applied; fault 00000000; much slower)

The allowlist fix is in this build. Run 16:40:21–16:41:11 (50 s), stopped by the
guest fault:

```text
[cfg] N3DS_IR_CACHE_MB=8
[cfg] N3DS_GUEST_TARGET_MB=16
[cfg] N3DS_SWAP_BUDGET_MB=24
[cfg] N3DS_SYNC_TIMEOUT_MS=50
[swap] enabled: compressed_budget=24 MiB resident_target=16 MiB
[sync] block thread=8 n=1 all=0 ms=4294967295 caller=00a5ac42 h=504(sem)
Guest fault at 00000000: unmapped guest memory
run rc=1
guest_used=30936171 steps=2000000000
app_region=178 MiB free=51 MiB
IR cache: blocks=45772 bytes=5823968 hits=30717066 misses=45772 evicted=0 gap_entries=1235
```

Watchdog tail: `io=0.2MiB frames=0 draws=0 refused=0 tries=0 ip=00a4edf3
last_call=00f996e3 blocks=32255793`. StartMenu 0; `Present` 0; no
`[cellprobe]`; no menu name.

`N3DS_SYNC_TIMEOUT_MS=50` is applied (`[cfg]` line, no ignored line), but there
are **0 `WAIT_TIMEOUT` lines** in 830 `[sync]` lines, and the logged semaphore
wait still says `ms=4294967295`. The timeout cap did not fire before the null
fault. The run is much slower than dec01g: dec01g had io=27.8 MiB and 177
`Present` lines at 5 minutes, while dec01h read only 0.2 MiB and produced 0
Present before faulting at `00000000`. No menu/frame is claimed.

### BSA tree, dec01i, semaphore history (600 s)

Cfg: IR8, `N3DS_GUEST_TARGET_MB=16`, `N3DS_SWAP_BUDGET_MB=24`,
`TESV_DUMP_AFTER_MS=300000`, no sync timeout.

```text
[sync] block thread=8 n=1 all=0 ms=4294967295 caller=00a5ac42 h=504(sem)
[sync] sem history h=504 (6 events, oldest first)
[sync]   C count=0 thread=1 caller=00000000
```

There is **no `A` or `R` event for h=504**, and no `[sync] release h=504` line
anywhere in the run. The dump at 300 s:

```text
[hang] current=9 last_call=00c3ed90 ir_ip=00c3ede3 live_threads=9
[hang] main id=1 state=ready handle=000 ... note=Wait caller=00b9f1ba a0=0000050c a1=00000001 ms=4294967295
[hang] thread id=8 state=blocked handle=606 start=00a5ac30 esp=1cc3ffa4 ... wait_n=1 all=0 timed=0 status=-1 wait=504 note=Wait caller=00a5ac42 a0=00000504 a1=00000001 ms=4294967295
[hang] thread id=9 state=running handle=607 start=00a4b4a0 ... irc_depth=13 ... note=Sleep caller=00401755
[hang] sync 0x504 semaphore name="-" count=0 max=1
```

For comparison, `h=50c` has `C count=0 thread=1`, then a
`[sync] release h=50c count=1 thread=10 caller=00b9da1c` and close; `h=535`/`537`
have releases from thread 1 (`caller=006f3ee5`). Those waits are satisfied; only
**0x504 is never released**.

Run result: 321 `Present` lines, last `frame=31800 draws=0 refused=0 tries=0`;
StartMenu 0; no fault; io=29.2 MiB; no `tries` progress. The h=504 semaphore was
created at count 0 by thread 1, has no acquire event and no release from anyone;
thread 1 is still live (`main id=1`), thread 8 is blocked on it, thread 9 runs and
blocks/io keep advancing. The missing release is therefore on **0x504**, not on
0x50c/535/537. No menu/frame is claimed.

### BSA tree, dec01j, semaphore creator (400 s)

Cfg unchanged: IR8, `N3DS_GUEST_TARGET_MB=16`, `N3DS_SWAP_BUDGET_MB=24`,
`TESV_DUMP_AFTER_MS=300000`, no sync timeout. HEAD `255231e` added the creator
caller and initial/max counts.

Every create line from the run:

```text
[sync] sem create h=500 caller=010196a2 thread=1 initial=0 max=1
[sync] sem create h=501 caller=00caee07 thread=1 initial=0 max=20
[sync] sem create h=502 caller=00caee07 thread=1 initial=0 max=20
[sync] sem create h=503 caller=00caee07 thread=1 initial=0 max=20
[sync] sem create h=504 caller=00a5b071 thread=1 initial=0 max=1
[sync] sem create h=505 caller=00a5b0b3 thread=1 initial=0 max=2147483647
[sync] sem create h=506 caller=0075d046 thread=1 initial=0 max=40
[sync] sem create h=507 caller=00a5b26b thread=9 initial=0 max=1
[sync] sem create h=508 caller=0069c01d thread=1 initial=0 max=100
[sync] sem create h=509 caller=0069c05f thread=1 initial=0 max=100
[sync] sem create h=50a caller=00b9f125 thread=1 initial=0 max=1
[sync] sem create h=50b caller=00b9f133 thread=1 initial=0 max=1
[sync] sem create h=50c caller=00b9f18b thread=1 initial=0 max=1
[sync] sem create h=50c caller=00a5b26b thread=1 initial=0 max=1
[sync] sem create h=535 caller=006f3cff thread=1 initial=0 max=1
[sync] sem create h=536 caller=006f3d0c thread=1 initial=0 max=1
[sync] sem create h=537 caller=006f3cff thread=1 initial=0 max=1
[sync] sem create h=538 caller=006f3d0c thread=1 initial=0 max=1
[sync] sem create h=539 caller=00f5059a thread=1 initial=0 max=1
```

The `h=504` history has still only the create record:

```text
[sync] sem history h=504 (6 events, oldest first)
[sync]   C count=0 thread=1 caller=00a5b071
```

The 300 s dump is unchanged (`live_threads=9`):

```text
[hang] current=9 last_call=ff0000dc ir_ip=00a51d1a live_threads=9
[hang] main id=1 state=ready ... note=Wait caller=00b9f1ba a0=0000050c a1=00000001 ms=4294967295
[hang] thread id=8 state=blocked handle=606 start=00a5ac30 ... wait_n=1 all=0 timed=0 status=-1 wait=504 note=Wait caller=00a5ac42 a0=00000504 a1=00000001 ms=4294967295
[hang] sync 0x504 semaphore name="-" count=0 max=1
```

Run result: 179 `Present` lines, last `frame=17600 draws=0 refused=0 tries=0`;
StartMenu 0; no fault in the run window; io=27.7 MiB. No menu/frame is claimed.

#### Creator `0xa5b071`

The create site is inside the constructor at `0xa5b050`, called once by the
singleton factory at `0xa59930`:

```text
a59943: pushl $0x6
a59945: movl  $0x1b8b1d0, %ecx
a5994a: calll 0xa5b050                 ; global pool, 6 threads
a5994f: pushl $0x1063990               ; exit handler -> 0xa5abb0
a59954: calll 0xf520bc                ; atexit
```

Constructor (verbatim, raw bytes omitted):

```text
a5b05c: pushl $0x0
a5b05d: pushl $0x1
a5b05f: movl  %ecx, %esi
a5b061: pushl $0x0
a5b062: pushl $0x0
a5b063: movl  $0x110dc44, (%esi)
a5b069: movb  %bl, 0x4(%esi)
a5b06c: movb  %bl, 0x5(%esi)
a5b06f: calll *%edi                     ; CreateSemaphoreA(0, 0, 1, 0)
a5b071: movl  %eax, 0x8(%esi)           ; h=504 start gate
a5b074: movl  0x14(%esp), %eax
a5b078: movl  %ebx, 0xc(%esi)
a5b07b: movl  $0x1, 0x10(%esi)
a5b082: movl  $0x110dd1c, (%esi)
a5b088: movl  %ebx, 0x14(%esi)
a5b08b: cmpl  $0x6, %eax
a5b08e: jbe   0xa5b095
a5b090: movl  $0x6, %eax
a5b095: movl  %eax, 0x18(%esi)
a5b098: pushl %ebp
a5b099: leal  0x54(%esi), %eax
a5b09c: pushl %eax
a5b09d: movl  %ebx, 0x1c(%esi)
a5b0a0: movb  %bl, 0x50(%esi)
a5b0a3: calll *0x106b068                ; InitializeCriticalSection(this+0x54)
a5b0a9: pushl $0x0
a5b0aa: pushl $0x7fffffff
a5b0af: pushl $0x0
a5b0b0: pushl $0x0
a5b0b1: calll *%edi                     ; CreateSemaphoreA(0, 0, INT_MAX, 0)
a5b0b3: movl  %eax, 0x26c(%esi)         ; h=505 work semaphore
a5b0b9: xorl  %eax, %eax
a5b0bb: leal  0x6c(%esi), %edi
a5b0be: movl  $0x40, %ecx
a5b0c3: rep stosl %eax, %es:(%edi)      ; 64-slot queue at +0x6c
...
a5b0f2: leal  0x18(%edi), %ecx
a5b0f5: pushl %ecx
a5b0f6: pushl $0x4                     ; CREATE_SUSPENDED
a5b0f8: pushl %esi
a5b0f9: pushl $0xa5b000                ; worker entry
a5b0fe: pushl $0x0
a5b0ff: pushl $0x0
a5b100: calll *0x106b27c               ; CreateThread x6 (suspended)
...
a5b126: leal  0xc(%esp), %edx
a5b12a: pushl %edx
a5b12b: pushl $0x0
a5b12c: pushl %esi
a5b12d: pushl $0xa5ac30                ; starter entry
a5b132: pushl $0x0
a5b133: pushl $0x0
a5b134: calll *0x106b27c               ; CreateThread (running)
```

Starter thread `0xa5ac30` — its only job is to gate and release the workers:

```text
a5ac31: movl  0x8(%esp), %ebx
a5ac35: movl  0x8(%ebx), %eax           ; h=504
a5ac39: pushl $-0x1
a5ac3b: pushl %eax
a5ac3c: calll *0x106b158                ; WaitForSingleObject(h504, INFINITE)
a5ac42: testl %eax, %eax
a5ac44: jne   0xa5ac50                  ; timeout: skip the decrement
a5ac46: leal  0xc(%ebx), %ecx
a5ac4a: calll *0x106b154                ; InterlockedDecrement(this+0xc)
a5ac50: ...
a5ac65: calll *%ebp                     ; ResumeThread, one per worker
a5ac72: pushl $0x0
a5ac74: calll *0x106b278                ; ExitThread(0)
```

Worker entry `0xa5b000` loops on the pool, and the pool's process path waits on
`h=505`:

```text
a5b020: pushl $0x1
a5b022: pushl $0x0
a5b024: movl  %esi, %ecx
a5b026: calll 0xa5ae90                  ; pool->process(0, 1)
a5b02b: pushl $0x1
a5b02d: calll *%edi                     ; Sleep(1)
...
a5ae9d: movl  0x26c(%ebp), %eax         ; h=505
a5aea3: pushl $-0x1
a5aea5: pushl %eax
a5aea6: calll *0x106b158                ; WaitForSingleObject(h505, INFINITE)
```

#### What the function does / where the release should be

- The constructor does **not** release `h=504`. It creates the start gate and
  the work semaphore, initializes the critical section and the 64-slot queue,
  creates **six suspended workers** (`0xa5b000`, `pushl $0x4`), and creates the
  starter thread (`0xa5ac30`).
- The matching release is expected *later*, from the pool's start/enqueue path,
  not from the constructor. But in this module the only `ReleaseSemaphore`
  call sites are:
  - `0xa5adca` (`AddTask`): releases `this+0x26c` (`h=505`);
  - `0xa5acab` (shutdown): releases `this+0x26c` (`h=505`);
  - `0xa5984d` and `0xa5afb9`: release `+0x8` of a **different** object
    (a per-thread/start semaphore), not the pool's `+0x8`.
- No site releases the pool's `+0x8`. That is why `h=504` stays at count 0, the
  starter thread never resumes the six workers, and the run keeps the workers
  suspended (`suspends=1` in dec01i/dec01j dumps) and `draws=0`.

#### Which subsystem

The `0xa5b050` class has no RTTI (`vtable 0x110dd1c`, `vtable-4` is the literal
`*.*`, not a COL). It is a **global background worker-pool/task-queue singleton**
created once at `0x1b8b1d0` with 6 threads and used by background-task producers.
Examples: `0x581e50` (CellMopp/Havok path) and `0x603546`
(NavMeshObstacleManager) call `0xa59930` and then submit an object via
`0xa59700`/`0xa59650`/`0xa59680`. The pool dispatches queued objects under
`+0x54` and runs them on the six workers.

This is **not** the RTTI `BSTaskManager`: `.?AVBSTaskManager@@` has vtable
`0x111d814` and constructor `0xaf9010`, and that constructor creates
`BSTaskManagerThread` objects (`.?AVBSTaskManagerThread@@`, vtable `0x111d7ac`)
with `CreateEventA` plus a semaphore created with **initial=1, max=1** at
`+0x34`. The `0xa5b050` pool is a distinct, RTTI-less lower layer. No menu or
draw is claimed.

### BSA tree, dec01k, sync cap re-check (50 ms)

Cfg: IR8, `N3DS_GUEST_TARGET_MB=16`, `N3DS_SWAP_BUDGET_MB=24`,
`N3DS_SYNC_TIMEOUT_MS=50`, `TESV_DUMP_AFTER_MS=300000`, no other sync key.
The cap line is now printed, exactly once:

```text
[cfg] N3DS_SYNC_TIMEOUT_MS=50
[sync] INFINITE waits capped at 50 ms
```

There is no explicit `WAIT_TIMEOUT` log line in the shim. The capped waits are
visible instead in the block/repeat pattern (400-line block log cap):

```text
[sync] block thread=8 n=1 all=0 ms=4294967295 caller=00a5ac42 h=504(sem)   (1x)
[sync] block thread=2 n=1 all=0 ms=4294967295 caller=00a5aeac h=505(sem)   (68x)
[sync] block thread=3 ... h=505(sem)                                       (67x)
[sync] block thread=4/5/6/7 ... h=505(sem)                                 (66x each)
```

Note: the block lines still print the original `ms=4294967295`; the cap is
applied at the blocker call, not in the log line. The repeated lines are the
guest re-issuing the wait after each returned timeout.

`thread 8` is **gone** from the 300162 ms dump — it returned from the capped
`h=504` wait, ran `ResumeThread` on all six workers, and called `ExitThread(0)`:

```text
[hang] current=1 last_call=00a50620 ir_ip=00a5063b live_threads=6
[hang] main id=1 state=running handle=000 ... irc_depth=0
[hang] thread id=2 state=blocked handle=600 start=00a5b000 ... wait_n=0 timed=1 ... note=Sleep caller=00a5b02f a0=00000001 ms=1
... (same for threads 3..7)
[hang] thread id=8 state=exited handle=606 start=00a5ac30 ... seq=3610 note=Wait caller=00a5ac42 a0=00000504 a1=00000001 ms=4294967295
[hang] sync 0x504 semaphore name="-" count=0 max=1
[hang] sync 0x505 semaphore name="-" count=0 max=2147483647
```

There is no thread 10 in this run (`live_threads=6`: main + six workers; the
starter exited). There are **0** `[sync] release h=504` and **0**
`[sync] release h=505` lines, so the 399 worker waits on `h=505` can only have
returned by timeout. The dump's `count=0` for both semaphores confirms it.

Result: **0 `Present` lines**, `frames=0 draws=0 refused=0 tries=0`;
`[cellprobe]` 0 lines; io=0.2 MiB; StartMenu `00876f60` count 0. The run ended
with `Guest fault at 00000000: unmapped guest memory` **after** the 300 s dump;
the engine log records `run rc=1`, `guest_used=30936171`, `steps=2000000000`
(the ARM-step budget), and the last watchdog beat is `t=493s host=408388ms
frames=0 draws=0 tries=0 io=0.2MiB`. No menu/frame is claimed.

Interpretation: the read-once bug is fixed — the cfg is applied before the wait
and the line is printed. But the 50 ms cap is still unusable: it converts the
`h=504` deadlock into a **premature pool start**. The starter times out, resumes
all six suspended workers, and exits; the six workers then spin on the empty
`h=505` queue (50 ms timeout + `Sleep(1)`), the main thread never reaches
`Present`, io collapses from ~28 MiB to 0.2 MiB, and the guest ends in a null
fault at the step budget. Retrying the deadlock is not the fix; the pool's
missing start release is.

### BSA tree, dec01l, handle refcount (600 s)

Cfg: IR8, `N3DS_GUEST_TARGET_MB=16`, `N3DS_SWAP_BUDGET_MB=24`,
`TESV_DUMP_AFTER_MS=300000`, **no** `N3DS_SYNC_TIMEOUT_MS`.

```text
[cfg] N3DS_IR_CACHE_MB=8
[cfg] N3DS_GUEST_TARGET_MB=16
[cfg] N3DS_SWAP_BUDGET_MB=24
[cfg] TESV_DUMP_AFTER_MS=300000
```

`SyncObject.handles` is now refcounted, so a close of one handle must not free a
named object while another handle exists. In this run the new line never
printed:

```text
[sync] close h=... (handles left ...)    -> 0 lines
[sync] open h=...                        -> 0 lines
```

The h=50c repetition is **create, full close, create**, not two live handles:

```text
[sync] sem create h=50c caller=00b9f18b thread=1 initial=0 max=1
[sync] close h=50c kind=2 name="-" obj=0x6fda18 thread=1
[sync] sem create h=50c caller=00a5b26b thread=1 initial=0 max=1
```

Both are unnamed (`name="-"`) and the first is fully closed before the second
create reuses the slot. There are 11 close lines in the run and all are full
frees; no object ever had `handles > 1`. The refcount semantics are correct but
this run does not exercise them.

Releases are still zero:

```text
[sync] release h=504   -> 0
[sync] release h=505   -> 0
[sync] block thread=8 n=1 all=0 ms=4294967295 caller=00a5ac42 h=504(sem)   (1x)
[sync] block thread=1 ... h=50c ...                                       (1x)
[sync] block thread=11/12 ... h=535/537 ...                               (3x)
```

The 300005 ms dump is the unchanged start-gate picture:

```text
[hang] current=1 last_call=00f52317 ir_ip=00f52317 live_threads=9
[hang] main id=1 state=running ... note=Wait caller=00b9f1ba a0=0000050c a1=00000001 ms=4294967295
[hang] thread id=2 state=ready ... suspends=1 ...        (3..7 same: ready, suspends=1)
[hang] thread id=8 state=blocked ... wait_n=1 all=0 timed=0 status=-1 wait=504 note=Wait caller=00a5ac42 a0=00000504 a1=00000001 ms=4294967295
[hang] thread id=9 state=ready ... note=Sleep caller=00401755
[hang] thread id=10 state=ready ... note=Sleep caller=00b9ef30 a0=00000001 ms=1
[hang] sync 0x504 semaphore name="-" count=0 max=1
[hang] sync 0x505 semaphore name="-" count=0 max=2147483647
```

Result: 312 `Present` lines, last `frame=30900 draws=0 refused=0 tries=0`;
`[cellprobe]` 62 lines, last
`frame=30500 holder=00000000 cell=00000000 ws=00000000 grid=00000000 singleton=00000000 view=00000000 inload=1 latch=0`;
StartMenu `00876f60` count 0; io=29.0 MiB; no fault. Last watchdog beat
`frames=30912 draws=0 tries=0`.

The refcount fix changes nothing for this stall: `h=504` is still never posted,
so the starter thread still waits forever, the six workers stay suspended
(`suspends=1`), `h=505` is never posted (no task reaches the pool), and
`draws`/`tries` stay 0. No menu/frame is claimed.

### BSA tree, dec01m, intro/loader trace (300 s)

Cfg unchanged: IR8, `N3DS_GUEST_TARGET_MB=16`, `N3DS_SWAP_BUDGET_MB=24`,
`TESV_DUMP_AFTER_MS=300000`, no sync timeout.

Device trace, every target line:

```text
[menu] t=304585ms enter 00b9a9d0 from=00b9f1ad mode=0/0 prog=0 inload=0 lstate=0 phase=0 singleton=00000000 flag94=0 a0=00000001 a1=00000000 ecx=5427fe40
[menu] t=304585ms enter 00b9f760 from=00b9aa7a mode=0/0 prog=0 inload=0 lstate=0 phase=0 singleton=00000000 flag94=0 a0=00000001 a1=00000000 ecx=540b1dd8
[menu] t=466659ms enter 00f500f0 from=0069db81 mode=2/2 prog=0 inload=1 lstate=0 phase=0 singleton=00000000 flag94=0 a0=010cd560 a1=00000000 ecx=543eabd8
[menu]   str1272b38=010cd560 "BGS_LOGO.BIK"
```

Counts: `00b9a9d0` 1, `00b9f760` 1, `00f500f0` 1, `00f4f240` **0**,
`0069db7c` **0**, `str1272b38=` 1.

Host vs device:

| point | host | device |
|---|---|---|
| `00b9a9d0` (first) | 19.084 s | 304.585 s |
| `00b9f760` | 19.084 s | 304.585 s |
| `00f500f0` | 22.865 s | 466.659 s |
| `00f4f240` (thread start) | 22.865 s | **not traced** (created in dec01n) |
| `00b9a9d0` (second, `from=00b9b680`) | 23.165 s | **never** |

So the device **does get past the first loader handshake and reaches
`0xf500f0`** (162 s after `b9f760`, vs 3.8 s on the host). The decision string is
**not empty**: `010cd560 "BGS_LOGO.BIK"`, the same pointer/text as the host, so
the conditional call was taken. The device does **not** trace an entry at
`0xf4f240` (dec01n's `[thread] CreateThread h=60b start=00f4f240` shows the
thread object is created), and never reaches the second `b9a9d0`.

The 300 s dump still shows the same pool state:

```text
[hang] timed device dump after 300000 ms
[hang] current=9 last_call=00a51c20 ir_ip=00a51c6e live_threads=8
[hang] main id=1 state=ready ...
[hang] thread id=2 state=ready ... suspends=1      (3..7 same: ready, suspends=1)
[hang] thread id=8 state=blocked ... wait_n=1 all=0 timed=0 status=-1 wait=504 note=Wait caller=00a5ac42 a0=00000504 a1=00000001 ms=4294967295
[hang] thread id=9 state=running ... irc_depth=18 ... note=Sleep caller=00401755
[hang] sync 0x504 semaphore name="-" count=0 max=1
```

Result: 86 `Present` lines, last `frame=8300 draws=0 refused=0 tries=0`;
`[cellprobe]` 17 lines, last
`frame=8000 holder=00000000 cell=00000000 ws=00000000 grid=00000000 singleton=00000000 view=00000000 inload=1 latch=0`;
StartMenu `00876f60` count 0; io=26.9 MiB; no fault. Last watchdog beat
`frames=8351 draws=0 tries=0`.

Interpretation: the intro logo is not the renderer, and this trace does not
implicate it as the missing renderer. But the device is **not skipping** the
logo either: the string is `"BGS_LOGO.BIK"`, `0xf500f0` is entered, and no
`0xf4f240` entry is traced (dec01n shows the thread is created, so this is a
trace-entry gap, not a create failure), so the second handshake never returns.
Because the logo is skippable, the next clean experiment is to force
`0x1272b38` empty and check whether the second `b9a9d0` appears; the permanent
`0x504` start-gate block at 300 s is unchanged. No menu/frame is claimed.

### BSA tree, dec01n, CreateThread logging (600 s)

Cfg unchanged. Every `[thread] CreateThread` line from the run (success log
capped at 24; there are 12):

```text
[thread] CreateThread h=600 start=00a5b000 flags=4 suspends=1 caller=00a5b106
[thread] CreateThread h=601 start=00a5b000 flags=4 suspends=1 caller=00a5b106
[thread] CreateThread h=602 start=00a5b000 flags=4 suspends=1 caller=00a5b106
[thread] CreateThread h=603 start=00a5b000 flags=4 suspends=1 caller=00a5b106
[thread] CreateThread h=604 start=00a5b000 flags=4 suspends=1 caller=00a5b106
[thread] CreateThread h=605 start=00a5b000 flags=4 suspends=1 caller=00a5b106
[thread] CreateThread h=606 start=00a5ac30 flags=0 suspends=0 caller=00a5b13a
[thread] CreateThread h=607 start=00a4b4a0 flags=0 suspends=0 caller=00a4b53b
[thread] CreateThread h=608 start=00a4b4a0 flags=0 suspends=0 caller=00a4b53b
[thread] CreateThread h=609 start=00a4b4a0 flags=0 suspends=0 caller=00a4b53b
[thread] CreateThread h=60a start=00a4b4a0 flags=0 suspends=0 caller=00a4b53b
[thread] CreateThread h=60b start=00f4f240 flags=4 suspends=1 caller=00f5010e
```

No `FAILED` line. The logo thread **is** created (`h=60b`, `start=00f4f240`,
`caller=00f5010e` = inside `0xf500f0`), and the video stub completes:

```text
[sync] release h=539 count=1 thread=13 caller=00f4fc61
```

The trace points remain:

```text
[menu] t=308363ms enter 00b9a9d0 from=00b9f1ad ...
[menu] t=308363ms enter 00b9f760 from=00b9aa7a ...
[menu] t=470752ms enter 00f500f0 from=0069db81 ... a0=010cd560 ...
```

Immediately after the video, the two anomalies appear:

```text
[menu] t=68946251009228800ms enter ffffffff from=00000002 mode=2/0 prog=1 inload=0 ...
[menu] t=31319176400338944ms enter 00a4e31e from=00000002 ...
[menu] t=46675849147056128ms enter 006f4045 from=00000002 ...
```

So the earlier CreateThread-failure hypothesis is disproved: the logo thread is
created and the Bink stub releases `h=539`. `Present` then restarts at
`frame=1` and climbs (last `frame=22100`), but still
`draws=0 refused=0 tries=0`; `[cellprobe]` stays all zero with `inload=1`;
io=28.2 MiB; StartMenu 0. No menu/frame is claimed.

The `t=` underflow and the `enter ffffffff from=00000002` dispatch are real and
reproducible, and happen right after the logo completes.

### BSA tree, dec01o, pool-post trace (700 s)

Cfg unchanged (IR8 / 16 / 24, dump 300000, no sync). Target ordering:

```text
[menu] t=24301ms enter 0069d1d0 from=00f56836 mode=0/0 prog=0 inload=0 ...
[menu] t=308930ms enter 00b9a9d0 from=00b9f1ad ...
[menu] t=308931ms enter 00b9f760 from=00b9aa7a ...
[menu] t=469931ms enter 00f500f0 from=0069db81 ... a0=010cd560 ...
[menu] t=68946251009228800ms enter ffffffff from=00000002 ...
[menu] t=31319176400338944ms enter 00a4e31e from=00000002 ...
[menu] t=46675849147056128ms enter 006f4045 from=00000002 ...
```

Counts: `00699100` **0**, `0069d1d0` 1, `00b9a9d0` 1, `00b9f760` 1,
`00f500f0` 1, `00f4f240` 0 (the thread is created per `dec01n`; the entry trace
does not fire).

**`0x699100` is never entered on the device.** It is the function that calls
the pool post at `0x699212`, so the post is never reached:

```text
[sync] release h=504   -> 0
[sync] release h=505   -> 0
```

The `dec01o` dump still shows thread 8 blocked on `0x504` and the six workers
suspended; the main thread is running at `0x00f55c72` at 300 s (inside the
intro/loader region). The logo thread is created and the video stub completes
(`h=60b`, `release h=539 thread=13 caller=00f4fc61`), `Present` restarts at
`frame=1`, but the run then hits the same underflow/`ffffffff` dispatch instead
of reaching `0x699100`.

Result: 293 `Present` lines, last `frame=29000 draws=0 refused=0 tries=0`;
`[cellprobe]` 59 lines, last
`frame=29000 holder=00000000 cell=00000000 ws=00000000 grid=00000000 singleton=00000000 view=00000000 inload=1 latch=0`;
StartMenu `00876f60` 0; io=28.9 MiB; no fault. No menu/frame is claimed.

Next: the failed dispatch (`enter ffffffff from=00000002`) after the video is
the only event between the completed intro and the never-entered `0x699100`;
trace/fix that dispatch, or find the caller path that should reach `0x699100`.

### dec01q build check (36a469f)

The `dec01q` artifact chain was verified before re-running:

```text
ELF    9f85aa0493097835d3128abd2b48185c9043ff06212bb3344da1066a99fda978
source ba837e5e6c44ef4fb68e246d47843446182fdc3f78807358cbea8646513e5756
CIA    740801df7c2926d2db0a713887e61ecd13a23b6898a070d99aea0d3171ca35e6
NCCH   749c77ca05f242af9312b818211fec8b5552670078d29c4729030f7843e541d8 (30110c2b.app)
```

The source tree was `8a2451d` (docs-only over `36a469f`), i.e. **not** before
`36a469f`. `build_dec01q/n3ds_lift_runtime.o` (18:59:23) contains both new
strings, and `n3ds_rt_dispatch` has the `bl n3ds_lift_exit` path. So a
pre-`36a469f` artifact does not explain the old log line.

The `dec01q` device log (fresh evidence, one boot marker) still had:

```text
[menu] t=68946251009228800ms enter ffffffff from=00000002 ...
[sync] release h=504   -> 0
[sync] release h=505   -> 0
```

with **0** `[menu] BAD-DISPATCH` and **0** `[thread] guest thread body returned
to -1` lines; `00699100` was never entered. Present 166, last `frame=16300`,
`draws=0`/`tries=0`; `[cellprobe]` all zeros with `inload=1`; io=27.6 MiB.

### BSA tree, dec01r, 72df938, fresh install (700 s)

To rule out a stale title/log, the old `0f0d5900` title dir was renamed, the
`Skyrim_N3DS*.log` files were deleted (remaining 0), and `dec01r` was installed
fresh:

```text
ELF    654b7188cab923c3ec68027ceeda4d96a53b5f9dfc030660278eee3f5f2dee18
source bd6c0f9dcf7ebb6a32f28307dbff04dda7ccb77118bd2492414b0f4665a9b6bd
CIA    a939eedf2b59671d67793acc27a7faf0dedb354c0a9fcb1e263b382f6e001b4f
NCCH   896ea7463c45efe3957863c7590786b290f7d37092e6bbda2a3352d9783d95a5 (44a8359e.app)
```

Counts from the fresh run:

```text
[thread] guest thread body returned to -1   -> 0
[menu] BAD-DISPATCH                          -> 0
[menu] ... enter ffffffff                    -> 1
[menu] ... enter 00699530                    -> 0
[menu] ... enter 00699100                    -> 0
[sync] release h=504                         -> 0
[sync] release h=505                         -> 0
```

Ordering:

```text
[menu] t=323272ms enter 00b9a9d0 from=00b9f1ad ...
[menu] t=323272ms enter 00b9f760 from=00b9aa7a ...
[menu] t=485577ms enter 00f500f0 from=0069db81 ... a0=010cd560 ...
[menu] t=68946251009228800ms enter ffffffff from=00000002 ...
[menu] t=31319176400338944ms enter 00a4e31e from=00000002 ...
[menu] t=46675849147056128ms enter 006f4045 from=00000002 ...   (repeats)
```

The context around the logo is unchanged:

```text
[thread] CreateThread h=60b start=00f4f240 flags=4 suspends=1 caller=00f5010e
[guest] SetThreadName ... tid=0000000d: continue execution
[thread] resume h=60b prev=1 now=0 state=1
[menu] t=68946251009228800ms enter ffffffff from=00000002 ...
[bink] _BinkOpen@8 'Data\Video\BGS_LOGO.BIK' ... empty clip
[sync] release h=539 count=1 thread=13 caller=00f4fc61
[d3d9] Present: frame=1 ...
```

So the exit log never prints, even though the artifact contains it and the
install is fresh. The `-1` dispatch still occurs, and `00699530`/`00699100` are
still never entered: the new exit path is **not on this dispatch route** (or the
compiler-split trace path prints the entry without reaching the exit check).

Result: 286 `Present` lines, last `frame=28300 draws=0 refused=0 tries=0`;
`[cellprobe]` 57 lines, last
`frame=28000 holder=00000000 cell=00000000 ws=00000000 grid=00000000 singleton=00000000 view=00000000 inload=1 latch=0`;
StartMenu `00876f60` 0; io=28.9 MiB; no fault. The 300 s dump has
`live_threads=7`, main running at `0x00a50620`, starter thread 8 blocked on
`0x504`, workers 2–7 ready with `suspends=1`; there is **no thread stuck at
`0xffffffff`**. No menu/frame is claimed.

### BSA tree, dec01s, BAD-DISPATCH at the top (700 s)

`bb3b131` moves the `addr == 0xffffffff` check to the top of `menu_trace()`,
before the address filter. Build check:

- ELF `dist\Skyrim_N3DS_tesv_dec01s\...elf` contains both strings
  (`BAD-DISPATCH`, `guest thread body returned to -1`).
- `menu_trace.part.0` starts with `cmn r1, #1` and branches to the
  BAD-DISPATCH block at `0x19f628`.
- The installed NCCH's `.code` is **encrypted** (ExHeader compressed flag clear,
  raw string scan finds neither the new strings nor old control strings), so a
  plaintext NCCH byte check is not possible. The CIA manifest records
  `elf_sha256=370ed5f3…`; the `.code` size changed to `0x193880` (from
  `0x1938a8` in dec01r), so the code section was rebuilt. NCCH installed into a
  fresh title dir, logs deleted first.

Device counts:

```text
[menu] BAD-DISPATCH              -> 0
[thread] ... returned to -1      -> 0
[menu] ... enter ffffffff        -> 1   (line 2339)
[menu] ... enter 00699960        -> 0
[menu] ... enter 00699100        -> 0
[sync] release h=504             -> 0
[sync] release h=505             -> 0
```

Ordering:

```text
[menu] t=486447ms enter 00b9a9d0 from=00b9f1ad ...
[menu] t=486447ms enter 00b9f760 from=00b9aa7a ...
[menu] t=649065ms enter 00f500f0 from=0069db81 ... a0=010cd560 ...
[menu] t=68946251009228800ms enter ffffffff from=00000002 ...
```

No eight-dword stack dump is produced because BAD-DISPATCH still does not
print. The `enter ffffffff` row carries the same corrupted fields as before
(underflowed `t=`, `from=00000002`, nonsense `flag94`). With the check now at
the top of `menu_trace`, a real `addr == 0xffffffff` would print BAD-DISPATCH
before anything else. It does not, so the `ffffffff` text is most likely a
**corrupted trace field** rather than a genuine `-1` dispatch target; the real
corruption remains the guest stack/trace state (`from=2`) after the intro.

Result: 271 `Present` lines, last `frame=26800 draws=0 refused=0 tries=0`;
`[cellprobe]` 54 lines, last
`frame=26500 holder=00000000 cell=00000000 ws=00000000 grid=00000000 singleton=00000000 view=00000000 inload=1 latch=0`;
StartMenu `00876f60` 0; io=28.7 MiB; no fault. No menu/frame is claimed.

The pool post is still missing: `00699960` and `00699100` are never entered, and
`h=504`/`h=505` are never released.

### dec01t: force_align_arg_pointer is x86-only

`dec01t` was built from `9eaf85a` (docs-only over the attribute change), but the
linked `.text` is **byte-identical** to `dec01s`
(`CE5DBEFB…`, 1,773,396 B; installed NCCH also identical
`1b5a91aa…`). `force_align_arg_pointer` does not change the ARM code, and the
`printf` varargs are in the compiler-split `menu_trace.part.0`, which has no
alignment prologue. The run was stopped early; it tells us nothing new.

### BSA tree, dec01u, all-32-bit menu row (700 s)

`3726827` removes the 64-bit vararg: `t=` is printed as
`%lu.%03lums` from two 32-bit values. Artifact: CIA `a11c5941…`, ELF
`01bd144e…`, NCCH `867b18c6…` (`6cb55790.app`). The post-intro rows are now
coherent:

```text
[menu] t=474.573ms enter 00f500f0 from=0069db81 ... a0=010cd560 ...
[menu] t=474.574ms enter 00f4f240 from=ffffffff ...
[menu] t=478.087ms enter 006f44a0 from=00a4e31e ...
[menu] t=478.090ms enter 00a5d370 from=006f4045 ...
```

No `enter ffffffff` row, no underflow, and the `from=` values are real return
addresses. After the intro:

```text
[thread] CreateThread h=60b start=00f4f240 flags=4 suspends=1 caller=00f5010e
[thread] resume h=60b prev=1 now=0 state=1
[bink] _BinkOpen@8 'Data\Video\BGS_LOGO.BIK' ... empty clip
[sync] release h=539 count=1 thread=13 caller=00f4fc61
[d3d9] Present: frame=1 ...
[sync] release h=538 count=1 thread=12 caller=00a4e2ee
```

Still zero: `00699960` 0, `00699100` 0, `release h=504` 0, `release h=505` 0.
Result: 148 `Present` lines, last `frame=14500 draws=0 refused=0 tries=0`;
`[cellprobe]` all zero with `inload=1`; io=27.5 MiB; no fault. No menu/frame is
claimed.

### BSA tree, dec01v, loader thread body (700 s)

`5f448c1` adds the loader thread body `0xa4bad0` to `menu_trace`. Artifact:
CIA `abf58def…`, ELF `22de56df…`, NCCH `becd6525…` (`67ec579a.app`).

`00a4bad0` **is** entered, four times, always from the thread trampoline
`00a4b4a9`:

```text
[menu] t=306.326ms enter 00a4bad0 from=00a4b4a9 ... a0=ffffffff a1=540cabf0
[menu] t=316.515ms enter 00a4bad0 from=00a4b4a9 ... a0=ffffffff a1=541101c0
[menu] t=473.350ms enter 00a4bad0 from=00a4b4a9 ... a0=ffffffff a1=540fd600
[menu] t=473.360ms enter 00a4bad0 from=00a4b4a9 ... a0=ffffffff a1=540fd580
```

The init callback is **still never called**: `00699960` 0, `00699100` 0,
`release h=504` 0, `release h=505` 0. The last loader-body entry is at 473.360 s,
then the intro path runs.

After `00f500f0` (478.937 s) the sequence is:

```text
[thread] CreateThread h=60b start=00f4f240 flags=4 suspends=1 caller=00f5010e
[menu] t=478.938ms enter 00f4f240 from=ffffffff ...
[bink] _BinkOpen@8 'Data\Video\BGS_LOGO.BIK' ... empty clip
[sync] release h=539 count=1 thread=13 caller=00f4fc61
[d3d9] Present: frame=1 ...
[menu] t=482.496ms enter 006f44a0 from=00a4e31e ...
[menu] t=482.499ms enter 00a5d370 from=006f4045 ...
[sync] release h=538 count=1 thread=12 caller=00a4e2ee
[menu] t=482.607ms enter 00649820 from=0069db92 ...
[d3d9] Present: frame=2 ...
```

So the engine **does return to `0x69db92`** after the completed intro and
continues in `0x69d1d0` (`00649820 from=0069db92`). It still does not reach the
virtual init callback `0x699960`; the loader threads enter `0xa4bad0` but the
`0xa4bb02` call site is not reached (or its condition is false).

The 300112 ms dump is before those loader threads exist (`live_threads=7`):

```text
[hang] current=1 last_call=00f52317 ir_ip=00f52350 live_threads=7
[hang] main id=1 state=running ...
[hang] thread id=2..7 state=ready ... suspends=1        (six pool workers)
[hang] thread id=8 state=blocked ... wait=504 note=Wait caller=00a5ac42 ... ms=4294967295
[hang] sync 0x504 count=0 max=1
[hang] sync 0x505 count=0 max=2147483647
```

There is no `start=00a4b4a0` thread in the 300 s dump; those CreateThread calls
arrive later (`h=607`–`h=60a`).

Result: 286 `Present` lines, last `frame=28300 draws=0 refused=0 tries=0`;
`[cellprobe]` 57 lines, last
`frame=28000 holder=00000000 cell=00000000 ws=00000000 grid=00000000 singleton=00000000 view=00000000 inload=1 latch=0`;
StartMenu `00876f60` 0; io=28.8 MiB; no fault. No menu/frame is claimed.

### BSA tree, dec01x, init-helper `this` (700 s)

`4754bf0` reads the init object from `ecx` (the helper starts with
`movl %ecx,%esi`) and prints `this`/`vtable`/`slot1`/`esi`. Artifact:
CIA `7287434b…`, ELF `1b779694…`, NCCH `f1ede0f9…` (`5449038e.app`).

All four device rows:

```text
[menu] t=307.614ms enter 00a4bad0 from=00a4b4a9 ... ecx=540cabf0
[menu]   init-helper this=010cdd60 vtable=00691000 slot1=003ba5b8 esi=00000000
[menu] t=317.701ms enter 00a4bad0 from=00a4b4a9 ... ecx=541101c0
[menu]   init-helper this=01124a4c vtable=00b9f650 slot1=8b573446 esi=00000000
[menu] t=474.232ms enter 00a4bad0 from=00a4b4a9 ... ecx=540fd600
[menu]   init-helper this=010d0cdc vtable=006f3d30 slot1=e8404e8d esi=00000000
[menu] t=474.242ms enter 00a4bad0 from=00a4b4a9 ... ecx=540fd580
[menu]   init-helper this=010d0cdc vtable=006f3d30 slot1=e8404e8d esi=00000000
```

Counts: `00699960` 0, `00699100` 0, `release h=504` 0, `release h=505` 0.

The host cell-gen run (`cell_fcd3`, 97 s, IR container) produced the **same**
four rows — same `this`, `vtable` and `slot1` values:

```text
[menu]   init-helper this=010cdd60 vtable=00691000 slot1=003ba5b8 esi=00000000
[menu]   init-helper this=01124a4c vtable=00b9f650 slot1=8b573446 esi=00000000
[menu]   init-helper this=010d0cdc vtable=006f3d30 slot1=e8404e8d esi=00000000
[menu]   init-helper this=010d0cdc vtable=006f3d30 slot1=e8404e8d esi=00000000
```

and the host also logs **0** `enter 00699960` in that window (its menu path
renders, last `Present: frame=2100 draws=6357`). So the entry probe does not
distinguish host from device: it reads the **pre-init** objects, whose first
dword is a function pointer (`0x691000`, `0xb9f650`, `0x6f3d30`), not the
initialized vtable. The `0x6ebc10` call between the entry and the
`movl (%esi),%edx` at `0xa4baf9` (or a later iteration of the loader body) is
the likely place where the real vtable/callback is installed. The device's
missing `0x699960` is downstream of that, not an entry-vtable difference.

Result: 142 `Present` lines, last `frame=13900 draws=0 refused=0 tries=0`;
`[cellprobe]` last `frame=13500 holder=00000000 cell=00000000 ws=00000000
grid=00000000 singleton=00000000 view=00000000 inload=1 latch=0`; StartMenu
`00876f60` 0; io=27.5 MiB; no fault. No menu/frame is claimed.

### BSA tree, dec01y, post-intro callees (3600 s + continuation)

`d035c9c` traces the callees of `0x649820`. The 700 s windows were simply too
short: `0x649820` costs minutes. The 3600 s run's process continued past the
runner budget and reached the full host order:

```text
[menu] t=506.859ms enter 00649820 from=0069db92 ...
[menu] t=506.863ms enter 00644e50 from=00649854 ...
[menu] t=3676.320ms enter 006470d0 from=0064986c ...
[menu] t=4688.694ms enter 0064b720 from=00649884 ...
[menu] t=4688.697ms enter 0064b640 from=00649893 ...
[menu] t=4688.703ms enter 0064f0c0 from=006498a6 ...
[menu] t=4688.706ms enter 00bbaa90 from=006498c3 ...
[menu] t=4738.920ms enter 0064e9d0 from=006498e0 ...
[menu] t=4738.924ms enter 00ba7b40 from=006498ea ...
[menu] t=4738.932ms enter 00bbedc0 from=006498ef ...
[menu] t=4738.932ms enter 00bbb1d0 from=006498fe ...
[menu] t=4738.932ms enter 00649520 from=00649906 ...
[menu] t=4738.936ms enter 00648f20 from=0064990b ...
[menu] t=4738.939ms enter 00648f70 from=00649910 ...
[menu] t=4738.945ms enter 0078a0a0 from=0069db97 ...
[menu] t=4746.219ms enter 00690f90 from=0069dcd5 ...
[menu] t=5641.559ms enter 008e1950 from=0069dcda ...
[menu] t=5641.584ms enter 00691410 from=0069dd79 ...
[menu] t=5641.657ms enter 00699960 from=00a4bb02 ...
[menu] t=5641.658ms enter 00699100 from=00699974 ...
[sync] release h=504 count=1 thread=9 caller=00a59851
```

The device **does** pass `0x649820`. Time inside it:

```text
00649820 t=506.859 s  ->  0078a0a0 t=4738.945 s   = 4232.086 s (~70.5 min)
```

The host no-cap run measured `18.520 s -> 185.286 s` (166.766 s), so the device
is ~25.4x slower here (the capped host run was 113.19 s, ~37x). This is the
device's real startup cost for the init; it is not a deadlock.

The pool post now matches the host: `release h=504 count=1 thread=9
caller=00a59851`; `h=505` is still not posted in this window.

The run then ended on a new fault, after the pool start:

```text
Guest fault at 004b6560: guest memory backing failed: out of memory
[thread] id=9 start=00a4b4a0 terminated without returning (Guest fault at 004b6560 ...)
```

Final `Present`: 3047 lines, last `frame=304400 draws=0 refused=0 tries=0`;
`[cellprobe]` last `frame=304000 holder=541d4a10 cell=00000000 ws=00000000
grid=5484c4b8 singleton=00000000 view=00000000 inload=1 latch=0`; StartMenu 0;
io=35.6 MiB.

Note: the init at `t=5641 s` is beyond the 3600 s wall budget; the process was
allowed to continue, so the 3600 s budget alone is not enough to reach it.

### BSA tree, dec01z, slab guard + OOM (7200 s)

Cfg: IR8, `N3DS_GUEST_TARGET_MB=12`, `N3DS_SWAP_BUDGET_MB=32`,
`TESV_DUMP_AFTER_MS=300000`, no sync key.

The 2-hour run reached the init and pool post, then the `0x64070040` bridge OOM:

```text
[swap] enabled: compressed_budget=32 MiB resident_target=12 MiB
[sync] release h=504 count=1 thread=9 caller=00a59851
Guest fault at 64070040: guest memory backing failed: out of memory
[thread] id=9 start=00a4b4a0 terminated without returning (Guest fault at 64070040 ...)
```

`slab_valid=` **0 occurrences**: the new slab-pointer guard did not fire, and
there was no `[guest] backing nomem: calloc ...` line. The fault is the
contiguous host bridge allocation at `0x64070040`, not a slab pointer.

Final counters:

```text
[d3d9] Present: frame=817800 draws=0 refused=0 tries=0 rc=0x0
[cellprobe] frame=817500 holder=541d4a10 cell=00000000 ws=00000000
            grid=5483c350 singleton=00000000 view=00000000 inload=1 latch=0
[menu] enter 00876f60 -> 0
[menu] name=1d20fd84 len=24 "Interface/KinectMenu.swf"   (last name line)
io=36.6 MiB; frames=817882 draws=0 tries=0
```

StartMenu 0; no menu/frame is claimed. The next fix targets the bridge
allocation with page-chunked zeroing/native memset/memcpy.

### dec02b: newlib arena is the 96x24 leftover, not a 96 MB exheader

`dec02b` (page-chunked heap/native memset, `N3DS_GUEST_MAP=1`) was stopped after
~2 min once the decisive lines appeared:

```text
[guest] map step used=8 MiB
[guest] newlib arena=36417536 used=36341520 free=76016
[guest] map step used=16 MiB
[guest] newlib arena=43909120 used=43896936 free=12184
[guest] map step used=24 MiB
[guest] newlib arena=52314112 used=52301960 free=12152
[guest] map step used=32 MiB
[guest] newlib arena=68304896 used=68243776 free=61120
```

The arena is 68,304,896 B (65.1 MiB) and full at 32 MiB of guest pages.

`49bf4b2` cannot be built as-is: `tools/cia/template.rsf` already has
`SystemModeExt : 178MB` (line 93, added in `c82015a`; `build_cia.ps1` refuses an
RSF without it), and the new line is a duplicate:

```text
[RSF ERROR] Item 'SystemModeExt' is already set
makerom failed (exit -4)
```

The deduplicated `dec02c` build produces an NCCH **byte-identical** to
`dec02b` (`4f97f939…`), and the exheader SHA-256 is also identical
(`e4dcbd36…`, flags `00 03 00 00 00 00 10 00`). The run confirms it: the first
arena line is the same 65.1 MiB, not ~96 MiB:

```text
[guest] map step used=32 MiB
[guest] newlib arena=68304896 used=68243760 free=61136
```

So the 178 MiB region was already requested in `dec02b`; the 65.1 MiB arena is
what remains after the 96 MiB heap / 24 MiB linear / non-heap reservations.
Changing the exheader cannot raise it; the lever is the 96x24 memory profile
(heap/linear) or the newlib arena placement. The `dec02c` run was stopped after
the arena line; its bridge-fix portion is subsumed by the next test.

### dec02d: 136x8 CIA is impossible (libctru 96 MiB heap area)

`build.ps1 -MemProfile 136x8` fails at compile time:

```text
source/tesv_slice_main.c:68:2: error: #error "libctru OS_HEAP_AREA is
0x08000000..0x0E000000 = 96 MiB; a larger __ctru_heap_size fails
svcControlMemory in __system_allocateHeaps before main (svcBreak at prefetch
abort). Use 96x24 for the CIA and 96x8 for a .3dsx."
```

The `136x8` entry in `build.ps1` is not CIA-buildable; the 3DS/CIA heap is
capped at 96 MiB. No ELF/CIA was produced, so nothing was installed or run.

Prepared fallback (not run, live state untouched):

- `E:\azahar_sd\Skyrim_trim` — hardlinks to `TESV.exe`, the DLLs/flags,
  `Data\Skyrim.esm`, `Data\Skyrim - Shaders.bsa`, `Skyrim - Interface.bsa`,
  `Skyrim - Misc.bsa`, `Data\Video\BGS_LOGO.BIK`.
- `Skyrim.ini` in the trim root, `Documents\My Games\Skyrim\Skyrim.INI` and
  `LocalAppData\Skyrim\Skyrim.ini` all set to
  `sResourceArchiveList=Skyrim - Shaders.bsa, Skyrim - Interface.bsa, Skyrim - Misc.bsa`
  and empty `sResourceArchiveList2=`.
- `%APPDATA%\Azahar\sdmc\Skyrim_N3DS.cfg.ir4-trim` — copy of the live cfg with
  `N3DS_IR_CACHE_MB=4` (target 12, swap 32, `N3DS_GUEST_MAP=1`, no sync).
- The live `Skyrim` junction still points at the full BSA tree and the live cfg
  remains IR8.

### dec02e: linear 24 -> 8 does not move the arena

`dec02e` (HEAD `f69033b`, `-MemProfile 96x8`: heap 96, linear 8) installed and
ran. The first newlib lines are **identical** to 96x24:

```text
[guest] map step used=8 MiB
[guest] newlib arena=36417536 used=36341520 free=76016
[guest] map step used=16 MiB
[guest] newlib arena=43909120 used=43896936 free=12184
[guest] map step used=24 MiB
[guest] newlib arena=52314112 used=52301960 free=12152
[guest] map step used=32 MiB
[guest] newlib arena=68304896 used=68243744 free=61152
```

Still 68,304,896 B (65.1 MiB), not ~84 MiB. No `[d3d9-citro]` allocation
failure and no guest fault appeared; `Present: frame=5200 draws=0` before the
run was stopped per the condition. The `N3DS_TEX_GUEST_LIMIT=8M` variant was
**not** started because the arena precondition (~84 MiB) failed.

So the linear heap is not carved from the newlib arena's region: 24 -> 8 MiB
does not move it. The arena is fixed at ~65 MiB by the current 96 MiB
OS-application-heap layout; the texture CPU-copy cap is the remaining host-heap
lever to test.

### Trim-tree menu run (dec02e, 96x8 + TEX 8M)

Setup: `E:\azahar_sd\Skyrim_trim` now contains the **7,324,358 B** menu master
(SHA-256 `f7b6025a…`, from `E:\harness_menu_trim\Data\Skyrim.esm`), the three
BSAs (`Shaders`, `Interface`, `Misc`), a junction `ir` -> the 65,688,624 B
`tesv.irc`, `Data\Plugins.txt`, and `SkyrimPrefs.ini` with `iSize W=400 H=240`.
The Documents INI mirrors the host trim tree (no `sStartingCell`); both root and
Documents archive lists are Shaders/Interface/Misc with empty list2.
`sdmc:/Skyrim` now points at the trim tree. Cfg: IR8, `N3DS_TEX_GUEST_LIMIT=8M`,
target 12, swap 32, `N3DS_GUEST_MAP=1`, no sync.

The first trim attempt failed before Present:

```text
[d3d9] CreateDevice: back buffer is not the 400x240 display mode
       (requested 640x480 fmt=22 count=1 ms=0 swap=1 windowed=1)
[messagebox] Failed to initialize renderer.
[guest] ExitProcess(0) from 0069107d
```

Cause: the trim tree lacked `SkyrimPrefs.ini` (`iSize W=400 H=240`). After
copying it, the renderer no longer refuses.

Second run at `map step used=32 MiB`:

```text
[guest] newlib arena=65396736 used=65369960 free=26776
```

No `Guest fault`, no `Present`, no `00876f60`, and no `release h=504` yet; the
slow init is still running. No menu/frame is claimed.

### Exact host menu tree deploy (dec02e, 96x8/TEX8M)

The first trim variant stalled at thread 9/`h=607` with no `00649820`. The device
deploy was rebuilt from the **exact host-proven tree** instead:

- `E:\azahar_sd\Skyrim_menu`: root `TESV.exe`, the `tesv_*` flags/budget and the
  four DLLs from the full tree; `Data` is a **junction to
  `E:\harness_menu_trim\Data`** (7,324,358 B master, loose `interface` with
  `loadingmenu.swf`, `meshes`, `shadersfx`, `Strings`, `textures`,
  `Plugins.txt`); `ir` junction to `tesv.irc`; `Documents` has the host
  `Skyrim.INI` and `SkyrimPrefs.ini` with `iSize W=400 H=240`; `LocalAppData`
  matches the host tree. `sdmc:/Skyrim` points at this deploy.

Run result (stopped on the fault):

```text
newlib arena: 36,417,536 at 8 MiB -> 62,672,896 at 32 MiB -> 99,864,576 (~95.2 MiB)
[sync] release h=504 count=1 thread=13 caller=00a59851
[d3d9] Present: frame=8800 draws=0 refused=17598 tries=17598 rc=0x0
[cellprobe] frame=8000 holder=541db5e0 cell=00000000 ws=00000000
            grid=547b0118 singleton=00000000 view=00000000 inload=1 latch=0
[menu] enter 00876f60 -> 0
Guest fault at 64070040: guest memory backing failed: out of memory
[thread] id=13 start=00a4b4a0 terminated without returning (Guest fault at 64070040 ...)
io=28.1 MiB
```

This is **not** the thread 9/`h=607` stall: the exact tree grows the arena past
68 MiB and reaches Present with `tries` > 0. The draw attempts are refused by
the backend:

```text
[d3d9] DrawIndexedPrimitive: indexed draw exceeds the expanded 4,096-vertex
       limit; a 16-bit menu-indexed backend is required
[d3d9] DrawPrimitive: menu TEV draw rejected by the backend
```

`00876f60` is still 0, so no menu/frame is claimed. The residual `64070040`
guest-backing OOM remains after the menu draw attempts.

### dec02g: named draw refusals (exact menu tree, 96x8)

`5c001da` adds bounded refusal diagnostics. The run (stopped on the
`64070040` fault) captured 8 of each kind:

```text
[d3d9] indexed refusal: indexed=1 type=4 cube=0 lit=0 compact_ready=0 text_menu=0 ops=1 up=0x0 isz=0 count=3012 n=10038 prims=3346
[d3d9] menu TEV refusal: n=30 has_color=1 plan_ver=0xffff0300 stages=4 textures=0 flags=0x0 tex=0x0 native=0x0 second=0x0
[d3d9-citro] menu draw refused: TEV apply plan_ver=0xffff0300 stages=4 textures=0 flags=0x0 tex0=0x0 tex1=0x0
```

(The eight indexed lines are identical; the eight TEV and eight citro lines are
also identical.)

Guest bridge lines:

```text
[guest] bridge 103 pages (412 KiB) at 41ea61e8 access=417809 bytes
[guest] bridge 59 pages (236 KiB) at 64070040 access=237735 bytes
[guest] bridge 86 pages (344 KiB) at 640aa120 access=349672 bytes
[guest] bridge 87 pages (348 KiB) at 4200adf0 access=349672 bytes
[guest] bridge 171 pages (684 KiB) at 640aa120 access=699216 bytes
[guest] bridge 172 pages (688 KiB) at 4200adf0 access=699216 bytes
[guest] bridge 87 pages (348 KiB) at 64070fd0 access=349680 bytes
[guest] bridge 86 pages (344 KiB) at 420f0240 access=349680 bytes
```

The old 663-page bridge is gone. The fault is now on a **59-page / 236 KiB**
bridge at `64070040`; larger bridges 86–172 pages also appear.

Counters:

```text
first newlib arena=36417536 used=36341520 free=76016
[sync] release h=504 count=1 thread=13 caller=00a59851
[d3d9] Present: frame=5200 draws=0 refused=10397 tries=10397
[cellprobe] frame=5000 holder=541db5e0 cell=00000000 ws=00000000
            grid=547b0118 singleton=00000000 view=00000000 inload=1
[menu] enter 00876f60 -> 0
Guest fault at 64070040: guest memory backing failed: out of memory
```

Interpretation: the indexed draw is `count=3012 n=10038 prims=3346` with
`compact_ready=0`/`isz=0` — the 16-bit compact index backend is not ready, so
the >4096-vertex draw is refused. The TEV plan is `ps_3_0`
(`plan_ver=0xffff0300`) with `stages=4` but `textures=0`, `native=0`,
`second=0`; TEV apply refuses the menu draw. No menu/frame is claimed.

### dec02h: first nonzero draws (exact menu tree)

`4ba892d` validates the UI `ps_3_0` plan under the menu fixed-function contract
and enables the compact indexed path. The run produced **real citro draws**:

```text
[d3d9] Present: frame=2 draws=1 refused=1 tries=2 rc=0x0
...
[d3d9] Present: frame=21100 draws=21099 refused=21099 tries=42198 rc=0x0
```

The first nonzero draw is stderr line 2475 (`frame=2 draws=1`); the first
`Guest fault at 64070040` is line 2582, i.e. **after** the first draw. The last
Present is line 25724 at `frame=21100 draws=21099 refused=21099 tries=42198`.
The thread-13 fault terminated the loader, but the process kept presenting
after it.

```text
[sync] release h=504 count=1 thread=13 caller=00a59851
[menu] enter 00876f60 -> 0
[cellprobe] frame=21000 holder=541db5e0 cell=00000000 ws=00000000
            grid=547b0118 singleton=00000000 view=00000000 inload=1 latch=0
```

`draws>0` is real but the main menu is not up (`singleton=0`, `00876f60` 0). The
remaining gates are the fixed-function shape batch (`indexed refusal
compact_ready=0 text_menu=0`) and the `64070040` bridge OOM.

### dec02f: region query

The startup probe reports:

```text
[mem] region=178 MiB free=67 MiB n3ds=1 heap=96 MiB linear=8 MiB arena=140 KiB linear_free=2008 KiB
[guest] newlib arena=36417536 used=36341520 free=76016
```

So the app region is 178 MiB with **67 MiB free**, n3ds=1, heap 96 MiB, linear
8 MiB. The `64070040` bridge failure is therefore fragmentation/placement at
the ~96 MiB heap, not a lack of total RAM; the unused 67 MiB can back a second
guest page pool. No menu/frame is claimed.

### dec02i: second 32 MiB page pool (96x40)

`abd4bec` adds a second guest page pool backed by 32 MiB of the linear heap.
Startup:

```text
[mem] region=178 MiB free=35 MiB n3ds=1 heap=96 MiB linear=40 MiB arena=140 KiB linear_free=34776 KiB
[mem] guest page pool 32 MiB at 0x1460a000 (linear free 2008 KiB)
```

Map steps now reach 40 MiB; newlib balance changed (e.g. `arena=80330752` at
`map step used=40 MiB`). The `64070040` address is now only a **served bridge**:

```text
[guest] bridge 59 pages (236 KiB) at 64070040 access=237735 bytes
```

No `Guest fault` at all in the ~10-minute window (the fault list is empty). The
run continued:

```text
[d3d9] Present: frame=2 draws=1 refused=1 tries=2
[d3d9] Present: frame=6700 draws=6699 refused=6699 tries=13398
[sync] release h=504 count=1 thread=13 caller=00a59851
[cellprobe] frame=5500 holder=541db5e0 cell=00000000 ws=00000000
            grid=547b0118 singleton=00000000 view=00000000 inload=1
[menu] enter 00876f60 -> 0
io=32.8 MiB
```

The `indexed refusal compact_ready=0 text_menu=0` still appears (8 lines,
`count=3012 n=10038 prims=3346`). `00876f60` is still 0 and `singleton=0`, so
the menu is not up. No menu/frame is claimed.

Later in the same run the cellprobe changed to the **menu state**:

```text
[cellprobe] frame=22500 holder=541db5e0 cell=00000000 ws=00000000
            grid=547b0118 singleton=41e9c850 view=424a0c10 inload=0 latch=0
[d3d9] Present: frame=22500 draws=22498 refused=24637 tries=47135
[d3d9] Present: frame=22600 draws=22598 refused=25037 tries=47635
[menu] t=6248.396ms enter 008779d0 from=00a5dc8a
       mode=0/0 prog=0 inload=0 lstate=0 phase=2 singleton=41e9c850 ...
```

`00876f60` still has **0** occurrences. No fault; io=38.8 MiB. So the engine
reports the menu singleton/view and `inload=0`, with real nonzero draws, but the
`00876f60` entry is absent and refusals continue. The run is still active.

### dec02j: shape state line

The state fields identify the refused solid GFx shape batch:

```text
[d3d9] indexed refusal: indexed=1 type=4 cube=0 lit=0 compact_ready=0
text_menu=0 ops=1 up=0x0 isz=0 count=3012 n=10038 prims=3346
| c=1/2/1 a=2/2/1 uv=0 decl=1 fmt=0x0 t=0x0 second=1
```

`c=1/2/1` is colorop DISABLE; `a=2/2/1` is alpha SELECTARG1(TEXTURE); `t=0x0`
means no texture bound. The run still reached the menu state
(`frame=26500 singleton=41e9c850 view=424a1410 inload=0`), with
`Present frame=26800 draws=26798 refused=41759`; `00876f60` 0.

### dec02k: indexed refusal gone

`5d06861` accepts the untextured fixed-function plan. In the run:

- `indexed refusal:` **0** occurrences; `menu TEV refusal:` **0**.
- First Present `frame=1 draws=0`; at 10 min `frame=2300 draws=4597 refused=0
  tries=4597`; later `frame=28600 draws=57195 refused=20296 tries=77491`.
  Disposals now **draws > refused** (previously draws 26,698 vs refused 41,759).
- Menu state still appears: `[menupresent] frame=22000 ... phase=2
  singleton=41e9c850 view=424a1810 inload=0`; `[cellprobe] frame=28000`
  matches. `00876f60` count still 0 in this stderr.
- No `Guest fault`.

The remaining refusals are now named:

```text
[d3d9-citro] menu draw refused: TEV apply plan_ver=0xffff0300 stages=4
textures=0 flags=0x2 tex0=0x0 tex1=0x0
why=TEV stage 0 needs external constant c2 but the bank is absent/short
```

plus 14,762 `menu indexed draw rejected by the backend` and 7,379
`pixel plan ui.ps.6fef9f9b: pass 0 texture stage 0 is not bound`, and one
`D3D9 shader rejected: PICA200 backend: rcp source r5 ... no per-pixel
reciprocal`.

`[d3d9-capture] first-draw capture enabled (max 1 records, max 1 presents)` is
logged, but no new capture file appeared; `pica-lab\captures` still contains
only the old `fill_test.bmp`/`raw.txt`. No menu/frame claim beyond the measured
menu state and draws.

### dec02l: TEV constants passed -> refusals collapse

`27eda64` passes `d->tev_constants` through `draw_menu_indexed_text`. In the
run:

- `indexed refusal:` **0**; `menu TEV refusal:` **0**;
  `menu draw refused:` **0**.
- `DrawIndexedPrimitive` backend rejections are gone; only the unbound-texture
  pixel plan remains.
- Last seen: `[d3d9] Present: frame=24500 draws=54388 refused=2696 tries=57084`.
  (Compare dec02k: `frame=28600 draws=57195 refused=20296`.)
- Menu state persists: `[menupresent] frame=22000 singleton=41e9c850
  view=424a0c10 inload=0`; `[cellprobe] frame=24500` matches.
  `00876f60` count is still 0 in this stderr.

Remaining refusals:

```text
2762x [d3d9] DrawIndexedPrimitive: pixel plan ui.ps.6fef9f9b: pass 0 texture stage 0 is not bound
1x    D3D9 shader rejected: PICA200 backend: rcp source r5 is a temporary/computed
      or aliased value; PICA TEV has no per-pixel reciprocal
```

No `Guest fault`; no new capture file. No menu/frame claim beyond the measured
menu state and draws.

### dec02m: white sampler -> texture-rehydration refusal (negative)

`5cfe775` adds a 1x1 A8 white sampler for an unbound stage 0. The build failed
first on a declaration-order bug (`NativeTex` used in `d9_citro_open` before its
typedef at line 549); the local uncommitted fix moves that typedef above
`struct D9Citro`. With that fix the run installed `65527e37.app`
(1,777,664 B, SHA-256 `a712a18e2b9773fbc7f8e796ffc73f68250a0b8f86b4504a43e04196667a2465`).

Measured (1200 s run, 96x40, baseline TEX_GPU=6M / TEX_GUEST=8M):

```text
[d3d9] Present: frame=24100 draws=24099 refused=30797 tries=54896 rc=0x0
[d3d9] Present: frame=24200 draws=24199 refused=31197 tries=55396 rc=0x0
[menupresent] frame=22000 singleton=41e9c850 view=424a1810 ... inload=0 lstate=0 phase=2
[cellprobe]   frame=24000 ... singleton=41e9c850 view=424a1810 inload=0 latch=0
```

- `texture stage 0 is not bound` = **0** (the white sampler removed it).
- `SetTexture: 2D texture rehydration inside BeginScene/EndScene is not implemented`
  = **29,062**; `menu indexed draw rejected by the backend` = **29,065**.
  Every menu indexed draw is refused by the backend because the managed texture
  was evicted and cannot be rehydrated inside the scene.
- `indexed refusal` = 0; `menu draw refused` = 0. `00876f60` count 0; no
  `Guest fault`; no capture file. The screen stayed black with the console
  repeating the rehydration/rejection pair.
- Pool line this run: `guest page pool 32 MiB at 0x1418a000 (linear free 6617 KiB)`
  (dec02i: `0x1460a000`, `linear free 2008 KiB`). The 32 MiB pool inside the
  40 MiB linear heap leaves only ~8 MiB for citro textures; the eviction state
  therefore varies with allocation order.

Conclusion: the white-sampler experiment is a negative result. It exposes the
next wall (managed-texture eviction/rehydration), and `dec02l` remains the best
measured menu frame: last `[d3d9] Present: frame=30500 draws=78388 refused=8696
tries=87084`, `[menustate] frame=279120 singleton=41e9c850 view=424a1810`.

### dec02n: 96x48 + TEX 12M/16M -> rehydration gone, generic-VS wall

`6eeaba5` adds the 96x48 profile (heap 96, linear 48; the 32 MiB pool leaves
~14.5 MiB). Cfg for this run only: `N3DS_TEX_GPU_LIMIT=12M`,
`N3DS_TEX_GUEST_LIMIT=16M`; IR8 / target 12 / swap 32 / map=1 / no sync
unchanged. The build also needs the uncommitted `NativeTex` typedef-order fix.

Boot and pool:

```text
[mem] region=178 MiB free=27 MiB n3ds=1 heap=96 MiB linear=48 MiB
      arena=140 KiB linear_free=47577 KiB
[mem] guest page pool 32 MiB at 0x1418a000 (linear free 14809 KiB)
[init] citro open done gpu=0x0
```

Measured (1200 s):

- `SetTexture: ... rehydration ...` = **0** (dec02m: 29,062).
- `texture stage 0 is not bound` = **0**; `indexed refusal` = 0;
  `menu draw refused` = 0.
- `Present frame=27400 draws=77128 refused=16749 tries=93877`; first
  `frame=1 draws=0`.
- Menu state: `[menupresent] frame=22000 singleton=41e9c850 view=424a1810
  inload=0`; `[cellprobe] frame=27000` matches. `00876f60` count 0.
- No `Guest fault`; no capture file (only the old `fill_test.bmp`/`raw.txt`).

The remaining rejections are no longer texture-related:

```text
11,328x menu indexed draw rejected by the backend
 5,664x menu.generic.vs: menu.generic.vs member is not the fixed CPU transform
        (position dp4 c0..c3 + texcoord/color passthrough)
```

So 96x48 + 12M/16M removes the eviction/rehydration wall; the next gate is the
`menu.generic.vs` vertex-transform path. `dec02l` still has the best end
draw/refusal ratio (`frame=30500 draws=78388 refused=8696`), while `dec02n`
submits more menu draws but also collects the generic-VS refusals. The screen
content is not claimed; it needs a visual check. No menu/frame claim beyond the
measured lines.

### Riverwood cell path (door A: trim master + full BSAs)

The no-`sStartingCell` full-tree run is known to stop at the GFx menu
(`cell=0`), so it was stopped in its first minute (no Present lines). The cell
path uses a new tree `E:\azahar_sd\Skyrim_riverwood`:

- Root from the full tree: `TESV.exe`, DLLs, all `tesv_*` flags
  (`tesv_cell_probe.flag` enabled), `Skyrim.ini`, `ir` junction,
  `LocalAppData`; `Documents` from the host trim.
- `Data\Skyrim.esm` = the 7,324,358 B trim, hard-linked. The nine full BSAs
  (`Misc`, `Shaders`, `Textures`, `Interface`, `Animations`, `Meshes`,
  `Sounds`, `Voices`, `VoicesExtra`) are hard-linked from the full tree; the
  trim's loose `interface`/`meshes`/`shadersfx`/`Strings`/`textures` are
  junctions; `Plugins.txt` = `Skyrim.esm`.
- `Documents\My Games\Skyrim\Skyrim.INI` = host trim INI +
  `sStartingCell=RiverwoodSleepingGiantInn` + the 7+2 archive list; the root
  `Skyrim.ini` and `LocalAppData\Skyrim\Skyrim.ini` also carry the 7+2 list.
- Installed CIA `dec02n` (96x48, pool 32); cfg IR8, `N3DS_TEX_GPU_LIMIT=12M`,
  `N3DS_TEX_GUEST_LIMIT=16M`, target 12, swap 32, map=1, no sync.

Run active: 14,400 s, `bsa_dec02n_riverwood_cell_14400`, with the cell probe.
The trim master contains `Riverwood`/`SleepingGiant`/`MainMenu` substrings but
not the literal `RiverwoodSleepingGiantInn` EDID in plain ASCII; the `[ini]`
line and the `0x6982c0` gate are the runtime checks. Measured so far:

```text
[sync] release h=504 count=1 thread=9 caller=00a59851
0x649820 t=4988.191ms; 0x78a0a0 t=7500.831ms; delta = 2512.64 ms
[cellprobe] frame=71500 holder=541d4ce0 cell=00000000 ws=00000000
            grid=551e41a0 singleton=00000000 view=00000000 inload=1 latch=0
[d3d9] Present: frame=71600 draws=143197 refused=0 tries=143197
[guest] map used=33556331 limit=96468992 slab_backed=24498176
        meta=3999595 swap=1 out=0 in=0 live=0 resident=2707 target=3072
```

`CreateTexture=31`, render-target exhausted 0, rehydration 0, unbound 0;
io=43.1 MiB. The grid became nonzero (`551e41a0`) and the holder is
`541d4ce0`, but `cell=0`, `ws=0`, `singleton=0`, `view=0`, `inload=1`. No
`[ini] ... sStartingCell` line, no fault. No cell claim.

The `0x6982c0` gate was entered at t=10890.227ms:

```text
[menu] t=10890.227ms enter 006982c0 from=0069dda4 ... a0=1007fd54 a1=1007ffb8 ecx=4222c020
[menu] gate s0=500432cb len=25 "RiverwoodSleepingGiantIn" s1=010d1068 len=0 "" s2=010d1068 len=0 ""
```

`0x1272fb4` is `sStartingCell`; `0x1272fd8`/`0x1272fe4` are
`sStartingCellX`/`Y`. Both are empty, which is normal for an interior cell, so
this is **not** a gate failure. The 25-char string is
`RiverwoodSleepingGiantInn` (the diagnostic's 24-char print buffer drops the
last `n`).

The cell pointer became nonzero for the first time at frame 99125:

```text
[cellprobe] frame=99125 holder=541d4ce0 cell=552078f0 ws=00000000
            grid=551e41a0 singleton=00000000 view=00000000 inload=1 latch=0
```

Immediately after, the run faulted:

```text
[mem] VirtualAlloc commit: 5468 KiB promise at 4275c000 caller=00a4f876 (backing lazy)
[guest] backing nomem: swap_block used=39914603 limit=96468992
        slab_backed=129214606731111928 base=00000000 page=1073741824
        swap=10968 slab_valid=1
Guest fault at 4275c080: guest memory backing failed: out of memory
[thread] id=13 start=00a4b4a0 terminated without returning
        (Guest fault at 4275c080: guest memory backing failed: out of memory)
```

`used=39914603` is only ~38 MiB of the ~92 MiB `limit`, so the swap limit is
not the cause: `slab_backed` is garbage (129,214,606,731,111,928) and
`page=1073741824` (1 GiB), i.e. the backing/swap accounting is corrupted. No
`[mem] newlib arena` line was emitted. Last Present: `frame=99100
draws=202977 refused=15378 tries=218355`; io=56.4 MiB; `CreateTexture=82`,
render-target exhausted 0, rehydration 0, unbound 0. The run is stopped; the
log is archived at
`build_azahar\20261202-045758-bsa_dec02n_riverwood_cell_14400\riverwood_cell_fault_stderr.log`.

The single `cell=552078f0` probe is the first measured `cell != 0`, but it
coincides with the fault; `ws=0`, `singleton=0`, `view=0`, `inload=1`, and the
cell name is not logged. No menu/render claim beyond this measured pointer.

`dec02o` (HEAD `afa931f`, 96x48) is built and packaged only: CIA
`6f4e7594…`, ELF `2bc1d925…`; the ELF contains `[menu-vs] unsafe`. It remains
packaged (not installed); the cell OOM is the next blocker, not the menu
visual. The bounded dump (4 shaders x 96 tokens) is for the post-cell
`menu.generic.vs` work.

`dec02p` (HEAD `2793602`, 96x48) is built from the same pipeline and
directories as `dec02n`/`dec02o` and packaged, **not installed**:

```text
CIA  E:\cia_menu\Skyrim_N3DS_tesv_96x48_dec02p.cia
     1,809,856 B  SHA-256 617658b8cb149ba29bfe506ba3694f5240020ddcabab4ed2f6cde2dd3880b633
ELF  dist\Skyrim_N3DS_tesv_dec02p\Skyrim_N3DS_tesv_dec02p.elf
     14,727,340 B SHA-256 df476c586c5355fc8c6ed0643c6af0675f6a447e509547d8b9241599f6257eee
3DSX 4,255,444 B  SHA-256 a4e9994a384db0727f7278d4236c49e852c11ea6d627655cebffe565291d847a
profile 96x48 (TESV_HEAP_MIB=96, TESV_LINEAR_MIB=48); source 6906110c…
generated E:\Skyrim_N3DS_build\live_arm_check2\gen (596f7abd…)
manifest E:\cia_menu\work_dec02p_fresh\cia_manifest.json
built 06:22:07, title 000400000F0D5900
```

It is the post-cell **3D-fog menu visual** artifact: `2793602` makes
`lit.vs.{19a5aa4f,20d17633,9ed41037,d6017dc6}` executable through the PICA VS
catalog and adds the TEV fragment submit; the host measurement is in
`docs/HANDOFF_NEXT.md` (`hostvs10`: 2291 verified submissions, zero
fixed-transform refusals). Keep it packaged; do not install it while the
Riverwood cell run owns the device. The host numbers are not device results.

### No-swap Riverwood run (one variable: remove the compressed swap)

The fault above is host-heap exhaustion: the swap lives in the same newlib
heap (32 MiB compressed budget), and its `swap_block` calloc/aggregate fields
were the garbage in `[guest] map`. The next run keeps the same tree/CIA
(dec02n, 96x48, pool 32) and INI (`sStartingCell=RiverwoodSleepingGiantInn`),
and changes only the cfg:

- `N3DS_SWAP=0` (off); `N3DS_SWAP_BUDGET_MB=32` remains but is inert.
- `N3DS_TEX_GPU_LIMIT=8M`, `N3DS_TEX_GUEST_LIMIT=8M`.
- IR8, target 12, map=1, no sync.

Run: `bsa_dec02n_riverwood_noswap_14400`, 14,400 s. `[cfg] N3DS_SWAP=0` was
confirmed. The aggregate garbage **recurred with swap off**, before the cell:

```text
[guest] map used=41945928 limit=96468992 slab_backed=16496282189168640
        meta=0 swap=0 out=0 in=0 live=0 resident=0 target=750985734764101632
[guest] map used=75500360 limit=96468992 slab_backed=18185132049432576
        meta=0 swap=0 out=0 in=0 live=0 resident=0 target=17179869184
[guest] newlib arena=93687808 used=93463344 free=224464
```

The 48/56/64 MiB steps were sane (`slab_backed=40968192/49356800/57745408`,
`meta=4135752`, `target=0`), so the corruption is intermittent at map-step
boundaries. `swap=0` and the swap stats are clean; the garbage is in
`slab_backed`/`meta`/`target`, not the swap. Newlib is already at
`used=93463344` of `arena=93687808` (`free=224464`) at the 72 MiB map step, so
the host-heap exhaustion is still ahead even without swap. No `backing
nomem`/`Guest fault` occurred before the stop; `cell=0`, `inload=1`, last
`Present frame=19600 draws=39197`, io=36.7 MiB. Stopped per the instruction to
stop on recurring garbage. Log:
`build_azahar\20261202-062110-bsa_dec02n_riverwood_noswap_14400\riverwood_noswap_mapgarbage_stderr.log`.

Conclusion: the swap is **not** the source of the garbage map aggregates. The
next variable must be the newlib/map accounting or the heap split, not the
swap.

### dec02q mem-stats run (swap back on; 12M/16M)

`5f1bef9` makes the device main configure `mem_stats` and honour
`N3DS_MEM_EVERY`, and splits `guest_dump_slab_map` into one value per line
(`[guest] map used=`, `limit=`, `slab_backed=`, `meta=`, `swap=`, ...). The
separate lines distinguish real corruption from the long 32-bit-ARM vararg
line. `dec02q` is built (96x48): ELF `78b8baea…`, CIA `c6a61352…`
(1,811,392 B), installed app `51300106.app` (1,781,760 B, SHA-256
`394c5790639558c45f57b33ba148131ff3e627f255541224dadad936dc903f67`).
Cfg: `N3DS_SWAP=1`, budget 32, target 12, `N3DS_TEX_GPU_LIMIT=12M`,
`N3DS_TEX_GUEST_LIMIT=16M`, IR8, map=1, no sync, `N3DS_MEM_EVERY=2000`.
Same Riverwood tree/INI (`sStartingCell=RiverwoodSleepingGiantInn`). Run
active: `bsa_dec02q_riverwood_memstats_v2_14400`, 14,400 s.

App-identity correction: the first install (06:47) used the earlier CIA
`6e204ea6…` and installed `27690de3.app` (1,764,352 B, `d0a0d228…`); that
runtime still logged the old single-line map and **0** `mem tag=` lines. The
repacked CIA `c6a61352…` produces a **different** app `51300106.app`; a clean
reinstall of it logs the new diagnostics:

```text
mem tag=init frame=0 ... guest_used=5261611 guest_limit=96468992
  newlib_used=30222504 newlib_arena=31698944 newlib_free=1476440
  irc_bytes=1477176 irdec_bytes=9961472 irdec_arena_bytes=8388608
  swap=1 ... tex_guest_limit=16777216 tex_gpu_limit=12582912 ...
[guest] map used=25169771
[guest] map limit=96468992
[guest] map slab_backed=18239488
[guest] map meta=3850091
[guest] map swap=1
[guest] map swap_out=0
[guest] map swap_in=0
[guest] map swap_live=0
[guest] map resident=1151
[guest] map target=3072
```

So makerom is not byte-deterministic **and** the repack changes the NCCH app
(the stale `27690de3.app` was not the verified ELF). The `frame=2000` periodic
`mem tag=` is captured by the active run.

`dec02q` is built from `5f1bef9`, whose parent is `53a45ba` (the Update.bsa
`lit.vs.bfb524a4` menu-3D tier plus the `5abb071a`/`5e26c2ae` UI wide rows),
so the installed cell-run artifact already contains the menu follow-up.  No
duplicate CIA was packaged; `dec02p` remains the separate 3D-fog-only artifact.

### dec02s: 220 B COM object slots (measured init)

`18a454e` includes `e8954bb` (lazy shader/private COM state; `Obj` 1620 -> 220 B,
`calloc(8192,220)`, saving 11,468,800 B), `cd79c11`, `32b1342`. `dec02s` is
built (96x48): CIA `841f26e9…` (1,813,440 B), ELF `60900cc4…` (14,744,064 B),
installed app `2e2c482c.app` (1,783,808 B, SHA
`3c33e7ad1a01078ba15d41bda4f45b32b95631c9919339fd69063c44e3e4eeed`). Same
Riverwood tree/INI and cfg (swap 1/32/12, TEX 12M/16M, IR8, map=1,
`N3DS_MEM_EVERY=2000`). Run active: `bsa_dec02s_riverwood_objfix_14400`,
14,400 s.

Measured `mem tag=init frame=0`:

```text
newlib_used=18753704 newlib_peak=18753704 newlib_free=1476440
newlib_arena=20230144 ... guest_used=5261611 guest_limit=96468992
irc_bytes=1477176 irdec_bytes=9961472 irdec_arena_bytes=8388608
tex_guest_limit=16777216 tex_gpu_limit=12582912 swap=1 swap_compressed=0
d3d9_obj_table=1802240 d3d9_obj_slot=220 d3d9_obj_live=0
d3d9_device=1440840 d3d9_surface=0
```

`newlib_used` is **18,753,704** (down from 30,222,504 in dec02q), a saving of
**11,468,800 B**, exactly the object-table prediction. `d3d9_obj_table=1802240`
(1.72 MiB), `obj_slot=220`.

The cell pointer `552078f0` appeared again at frame 98973 and the run faulted
immediately at `42cb0fa0` (previous dec02q fault: `4275c080`). The `mem tag=fault`
was emitted but its aggregate fields are corrupted; the sane newlib line is
`[guest] newlib arena=93880320 used=89838024 free=4042296`.

```text
[cellprobe] frame=98973 holder=541d4ce0 cell=552078f0 ws=00000000
            grid=551e41c8 singleton=00000000 view=00000000 inload=1 latch=0
Guest fault at 42cb0fa0: guest memory backing failed: out of memory
[thread] id=13 start=00a4b4a0 terminated without returning
        (Guest fault at 42cb0fa0: guest memory backing failed: out of memory)
[guest] map used=41946219
[guest] map limit=96468992
[guest] map slab_backed=17179869184
[guest] map meta=4709483
[guest] map swap=1
[guest] map swap_out=17179869184
[guest] map swap_in=17179869184
[guest] map swap_live=17179869184
[guest] map resident=17179869184
[guest] map target=17179869184
[guest] newlib arena=93880320 used=89838024 free=4042296
```

The 32 MiB step was sane (`used=33556331`, `slab_backed=24498176`,
`meta=3999595`, `target=3072`); the 40 MiB step already has
`slab_backed=17179869184` (16 GiB), and the 45.57 MB step
`slab_backed=48525378028830720`. The full `mem tag=fault` is corrupted the same
way (`newlib_used=385851375107101128`, `have_newlib=0`,
`tex_guest=18620126341506792`, `d3d9_obj_table=7740561865559304`), so the
texture/object counts in that tag are not usable. `CreateTexture=77`,
render-target exhausted 0, rehydration 0, unbound 0; last `Present
frame=98900 draws=212306 refused=5364 tries=217670`; io=60.7 MiB. No cell claim
beyond the measured pointer. Full log:
`build_azahar\20261202-072227-bsa_dec02s_riverwood_objfix_14400\dec02s_objfix_fault_stderr.log`.

### dec02s texture-cap variant (TEX_GUEST 8M / TEX_GPU 16M)

One-variable, cfg-only run on the installed `dec02s` (same Riverwood
tree/INI). Caps: `N3DS_TEX_GUEST_LIMIT=8M` (was 16M) and
`N3DS_TEX_GPU_LIMIT=16M` (was 12M); swap 1/32/12, IR8, map=1,
`N3DS_MEM_EVERY=2000` unchanged. Rationale: cap the MANAGED CPU stores at
8 MiB and give the GPU side 16 MiB; the 96x48 linear heap has ~16 MiB free
after the 32 MiB pool, so this should remove GPU evictions without the
dec02m rehydration storm. Run active: `bsa_dec02s_riverwood_tex8g16_14400`,
14,400 s. Init tag measured: `tex_guest_limit=8388608`,
`tex_gpu_limit=16777216`, `newlib_used=18753704`, `guest_used=5261611`,
`d3d9_obj_table=1802240`, `d3d9_obj_slot=220`; split map at 16 MiB:
`used=16781163`, `slab_backed=9850880`, `meta=3850091`, `swap=1`,
`resident=897`, `target=3072`. The cell/fault result is pending.

### dec02t: AAPCS SP fix + managed-store release

`16657c6` includes `3ef25f8` (`HCTX_ARM_FRAME` 104 -> 100 plus the static
assert; the 4-mod-8 context SP misread newlib 64-bit `va_arg`) and the managed
CPU-store release (`N3DS_TEX_RELEASE_MANAGED_STORE`, device default on: the
MANAGED store is released after the GPU publish and one store is reallocated
on `LockRect`). `dec02t` is built (96x48): CIA `ef9e2b2d…` (1,814,976 B), ELF
`798c2163…` (14,754,892 B), installed app `77ea4374.app` (1,785,344 B, SHA
`469d6c5b…`). Cfg: `N3DS_TEX_GPU_LIMIT=16M`, `N3DS_TEX_GUEST_LIMIT=16M`,
`N3DS_TEX_RELEASE_MANAGED_STORE=1`, IR8, swap 1/32/12, map=1,
`N3DS_MEM_EVERY=2000`. Same Riverwood tree/INI. Run active:
`bsa_dec02t_riverwood_sp8_texrelease_14400`, 14,400 s.

Init `mem tag=`: `newlib_used=18753768`, `newlib_free=1476376`,
`tex_guest_limit=16777216`, `tex_gpu_limit=16777216`, `tex_store_released=0`,
`tex_store_reallocs=0`, `tex_store_realloc_nondiscard=0`,
`d3d9_obj_table=1802240`.

The new check at the 8/16 MiB steps:

```text
[guest] map check sp8=4 count_ok=1 used_le_limit=1 meta_le_used=1
              slab_backed_le_used=1 swap_live_le_budget=1
```

`sp8=4` is the diagnostic's **frame pointer** mod 8, not the guest-context SP;
all invariant flags are 1 and the aggregates are sane (`slab_backed=2375680`
at 8 MiB, `9850880` at 16 MiB; `meta=3784491/3850091`).

`release h=504 count=1 thread=9 caller=00a59851` at t=9755ms. The first
periodic `mem tag=frame frame=70000` is **sane** (no garbage aggregates):

```text
guest_used=38018155 guest_peak=39648363 newlib_used=79399280
newlib_free=3040912 newlib_arena=82440192 irc_bytes=1706888
irdec_bytes=19922944 bsa_resident=1769236 bsa_archives=9
tex_guest=1576840 tex_gpu=7452928 tex_store_released=1485628
tex_store_reallocs=7 tex_store_realloc_nondiscard=7
d3d9_obj_live=1385 linear_fail_n=0 swap=1 swap_compressed=20017704
swap_ratio_pct=219
```

`cellprobe frame=70500` is still `cell=0 ws=0 inload=1`; `Present
frame=70500 draws=140997 refused=0`; io=43.1 MiB. The 40 MiB map step is
**sane** (`used=41946219`, `slab_backed=32018432`, `meta=4807787`,
`swap_live=28780003`, `resident=5955`, `target=3072`).

The cell pointer `552078f0` appeared at frame 102521 and the cell-load call
was recorded (`004352d0 from=0043a3b9`, a0=1); the run faulted immediately at
`42f61500`. `mem tag=fault frame=102525` is **sane** and is the texture-policy
input:

```text
guest_used=46795883 guest_peak=46980203 guest_limit=96468992
newlib_used=95050392 newlib_free=1619304 newlib_arena=96669696
tex_guest=8343672 tex_gpu=16744704 tex_guest_peak=10856032
tex_gpu_peak=16769280 tex_trims=229 tex_trim_evictions=0
tex_evictions_gpu=67 tex_non_evictable=46 tex_pinned_refusals=2
tex_store_released=9356236 tex_store_reallocs=31
tex_store_realloc_nondiscard=31 d3d9_obj_live=1576
linear_fail_n=0 swap=1 swap_out=351573 swap_in=336173
swap_resident=7139 swap_target=3072 swap_compressed=28759756
swap_ratio_pct=222 swap_fail_incompressible=5346660
guest_backing_failures=1
```

`CreateTexture=406`, `rehydrate=38`, render-target exhausted 0, unbound 0;
`Present frame=102500 draws=218462 refused=0`; io=158.8 MiB. The managed-store
release freed 9.36 MB over 31 reallocs; `tex_gpu` sits at the 16 MiB cap with
67 evictions. `linear_fail_n=0`, so the 12M fallback was not needed. Full log:
`build_azahar\20261202-085751-bsa_dec02t_riverwood_sp8_texrelease_14400\dec02t_fault_stderr.log`.

### dec02u: per-arena IR retirement + swap table/blob linear placement

`5ccf217` includes `fb875a2` (per-arena pins, in-place reuse when the current
arena is unpinned, per-arena retired free) and `5a40235`/`5ccf217` (tombstone
rehash, table in linear via `N3DS_SWAP_TABLE_LINEAR`, blobs >=512 B in linear
via `N3DS_SWAP_LINEAR_MB`, default 8 MiB with 2 MiB reserve). Expected: irdec
19.9 -> ~9.96 MB (retired 0; worst 18.35 transient) and newlib swap 28.76 ->
~20.8 MB plus ~4 MB table saved. `dec02u` is built (96x48): CIA `f857b3c3…`
(1,816,512 B), ELF `d5e3cab6…` (14,768,320 B), installed app `30ca73d0.app`
(1,786,880 B, SHA `c9e81966…`). Cfg unchanged: TEX 16M/16M, release on, swap
1/32/12, IR8, map=1, `N3DS_MEM_EVERY=2000`; new keys default on. Same
Riverwood tree/INI. Run active: `bsa_dec02u_riverwood_irarena_swap_14400`,
14,400 s.

Init `mem tag=init frame=0`: `newlib_used=18753800`, `irdec_bytes=9961472`
(9.96 MB, down from 19.9 MB), `irdec_retired_bytes=0`,
`irdec_arena_bytes=8388608`, `swap_tab_bytes=0`, `swap_tab_linear=0`,
`swap_blob_linear_bytes=0`, `swap_blob_linear_cap=8388608` (8 MiB default),
`tex_store_released=0`, `guest_used=5261611`. The fault is at frame 99073:
`Guest fault at 009ffdb0: IR container: cache error
(sdmc:/Skyrim/ir/tesv.irc)` (thread 11), **not** the previous backing OOM.
`mem tag=fault frame=99073` is sane:

```text
newlib_used=98975048  newlib_free=1557176  newlib_arena=100532224
guest_used=57048171  guest_peak=57048171
irdec_bytes=18350080  irdec_retired_bytes=8388608  irdec_blocks=108341
swap=1  swap_out=354361  swap_in=337703  swap_resident=9641  swap_target=3072
swap_compressed=33552914  swap_ratio_pct=220
swap_tab_bytes=524288  swap_tab_linear=0
swap_blob_linear_bytes=8387696  swap_blob_linear_cap=8388608
tex_guest=6891728  tex_gpu=16512256  tex_store_released=7171996
tex_store_reallocs=72  tex_evictions_gpu=59  tex_non_evictable=3
d3d9_obj_live=1535  linear_fail_n=0  guest_backing_failures=0
```

`irdec_retired_bytes=8,388,608` persisted from frame 6000 through the fault
(`irdec_bytes=18,350,080`, the worst transient). The cell pointer `552078f0`
appeared at frame 99073; the cell-load call is `004352d0 from=0043a3b9`
(`a0=1`) at t=16091.965ms. No `ws`/`inload=0`. The run passed the previous
guest point (57.05 MB vs 46.8 MB) and newlib 98.98 MB (vs 95.05 MB), but the
failure is the IR cache. `CreateTexture=146`, `rehydrate=0`, render-target
exhausted 0, unbound 0; io=85.7 MiB. Fallback indicated by the persistent
retired IR arena: `N3DS_IR_CACHE_MB=4` (~9.2 MB worst case). Full log:
`build_azahar\20261202-101320-bsa_dec02u_riverwood_irarena_swap_14400\dec02u_irfault_stderr.log`.

IR4 run (one variable): `N3DS_IR_CACHE_MB=4` (from 8) on the installed
`dec02u`; TEX 16M/16M, release on, swap 1/32/12, map=1,
`N3DS_MEM_EVERY=2000` unchanged. The retired IR arena persisted at
`8,388,608` through the dec02u fault, so `irdec_bytes` was 18.35 MB instead of
the 9.96 MB steady state. Run active: `bsa_dec02u_riverwood_ir4_14400`,
14,400 s. Criterion: `irdec_bytes` ~8-9 MB and the cell passes the previous
fault point (guest 57 MB / newlib 98.98 MB) without
`IR: block does not fit the decode cache`.

Init `mem tag=init frame=0`: `newlib_used=13773064`, `newlib_free=685816`,
`newlib_arena=14458880`, `irdec_bytes=4980736` (arena 4194304 + slot 786432),
`irdec_retired_bytes=0`, `irdec_budget=4194304`; TEX 16M/16M, swap 1; the
8/16 MiB split map is sane.

At `release h=504` (frame 70000): `newlib_used=64650256`,
`newlib_free=2810864`, `irdec_bytes=13369344` (arena 4194304 + slot 786432 +
retired 8388608), `irdec_retired_bytes=8388608`, `swap_compressed=20065230`,
`swap_tab_bytes=524288`, `swap_blob_linear_bytes=8388215`,
`tex_store_released=1485628`. The retired 8 MiB persists with IR4, so
`irdec_bytes` is 13.37 MB, not the 8-9 MB target.

At frame 98864 the cell pointer `552078f0` appeared and the cell-load call
`004352d0 from=0043a3b9` fired (t=16190.948ms), then the run faulted:

```text
[cellprobe] frame=98864 holder=541d4ce0 cell=552078f0 ws=00000000
            grid=551f4308 singleton=00000000 view=00000000 inload=1 latch=0
[menu] t=16190.948ms enter 004352d0 from=0043a3b9 ... a0=00000001
Guest fault at 00000000: unmapped guest memory
[thread] id=11 ... terminated without returning
[guest] backing nomem: swap_block used=57961579 limit=96468992
        slab_backed=48119808 base=40000000 page=17398 swap=1 slab_valid=1
Guest fault at 443f6000: guest memory backing failed: out of memory
[thread] id=13 ... terminated without returning
```

The last `mem tag=fault frame=98864` (sane):

```text
newlib_used=98897944  newlib_free=1630184  newlib_arena=100528128
guest_used=57961579  irdec_bytes=17563648
irdec_retired_bytes=12582912  irdec_arena_bytes=4194304  irdec_slot_bytes=786432
swap_compressed=33547234  swap_tab_bytes=524288
swap_blob_linear_bytes=8387288  linear_fail_n=0
tex_guest=7853216  tex_gpu=16320000  tex_store_released=7238964
tex_store_reallocs=73  tex_evictions_gpu=78  tex_pinned=7
CreateTexture=207  rehydrate=0  io=97.6 MiB
```

IR4 did **not** keep `irdec_bytes` at 8-9 MB: the retired arena grew from 8 to
**12 MiB** (`irdec_bytes=16.75 MiB`), and newlib still hit 98.90 MB used /
1.63 MB free — essentially the same wall as IR8 (98.98 MB). The guest reached
57.96 MB (vs 57.05 MB), so it did not pass the previous fault point. The first
fault is `unmapped guest memory` at 0 (thread 11), followed by the backing
OOM (thread 13); the `backing nomem` line is sane. The IR container line is
`cache 2097152 B / 256 records`. Next levers: swap budget 32 -> 24 or the
container-record malloc placement. Full log:
`build_azahar\20261202-112933-bsa_dec02u_riverwood_ir4_14400\dec02u_ir4_fault_stderr.log`.

### dec02v: pinned-block evacuation (IR4, no retired arena)

`76f3d07` evacuates each executing block's remaining word range into a
per-block malloc buffer at flush, repoints the control, and reuses the arena
in place (cap 1 MiB/flush, old retire fallback, arena generations). Expected
with IR4: `irdec_bytes=4,980,736`, `retired=0`, evac a few bytes, ~12.5 MB
recovered versus the dec02u IR4 fault tag. `dec02v` is built (96x48): CIA
`21a7216c…` (1,817,536 B), ELF `3566263f…` (14,812,256 B), installed app
`56611bc9.app` (1,787,904 B, SHA `a24ec5a0…`). Cfg identical to the IR4
run: IR4, TEX 16M/16M, release on, swap 1/32/12, map=1,
`N3DS_MEM_EVERY=2000`. Same Riverwood tree/INI. Run active:
`bsa_dec02v_riverwood_evac_14400`, 14,400 s.

Init `mem tag=init frame=0`: `newlib_used=13773064`, `newlib_free=685816`,
`irdec_bytes=4980736` (arena 4194304 + slot 786432),
`irdec_retired_bytes=0`, `irdec_evac_bytes=0`, `irdec_evac_total=0`,
`irdec_evac_cap=1048576`, `swap_tab_bytes=0`, `swap_blob_linear_bytes=0`,
`swap_blob_linear_cap=8388608`; TEX 16M/16M. The 8/16 MiB split map is sane.

At `release h=504`/frame 70000: `newlib_used=60530912` (vs 64650256 in the
IR4 dec02u run), `newlib_free=2813728`, `guest_used=38263915`,
`irdec_bytes=9175040` (arena 4194304 + slot 786432 + retired 4194304),
`irdec_retired_bytes=4194304`, `irdec_evac_bytes=0`, `irdec_evac_total=0`,
`swap_compressed=19972424`, `swap_tab_bytes=524288`,
`swap_blob_linear_bytes=8387388`, `tex_store_released=1485628`,
`linear_fail_n=0`. The retired 4 MiB was still present at this frame, and
frames 76k/82k/98k stayed at newlib 65.75/63.00 MB with `irdec_bytes=9175040`
(retired 4 MiB), evac 0. The run faulted at frame 99168:
`Guest fault at 00000000: unmapped guest memory` (thread 11). The cell pointer
`552078f0` appeared at frame 99004 and the cell-load call
`004352d0 from=0043a3b9` fired at t=16411.154ms. `mem tag=fault frame=99168`:
`newlib_used=82130976`, `newlib_free=5707744`, `guest_used=47090795`,
`irdec_bytes=13369344`, `irdec_retired_bytes=8388608`, `evac=0`,
`swap_compressed=29142831`, `tex_guest=8540424`, `tex_gpu=16755456`,
`linear_fail_n=0`, `CreateTexture=410`. This is the last pre-fix baseline:
evac never fired.

### dec02w: evac control-pool fix (packaged, not installed)

`38201f0` includes `26e0971`..`38201f0`: an empty control free list reclaims
a stale control (generation mismatch) or allocates a dynamic control from the
linear heap; flush uses the active control list (no `g_cur_pins`); evac copies
use linearAlloc/linearFree. New tag fields `irdec_evac_events`,
`irdec_evac_skip_untracked/_pool/_cap/_malloc/_mismatch`. Host smoke:
`evac_total=100 events=1 retired=0`. `dec02w` is built (96x48): CIA
`916bc291…` (1,818,048 B), ELF `95208336…` (14,819,824 B), installed app
`799b0142.app` (1,788,416 B, SHA `045f50cc…`). Cfg unchanged: IR4, TEX
16M/16M, release on, swap 1/32/12, map=1, `N3DS_MEM_EVERY=2000`. Run active:
`bsa_dec02w_riverwood_evacfix_14400`, 14,400 s. Init `mem tag=init`:
`newlib_used=13773064`, `irdec_bytes=4980736` (arena 4194304 + slot 786432),
`irdec_retired_bytes=0`, `irdec_evac_events=0`,
`irdec_evac_skip_untracked/pool/cap/malloc/mismatch=0`,
`irdec_evac_cap=1048576`; TEX 16M/16M. Expected at the cell:
`retired=0`, `evac_events>0`, newlib 4-8 MB lower than dec02v.

At `release h=504`/frame 70000: `newlib_used=56185944` (vs 60530912 in
dec02v; **-4.35 MB**), `newlib_free=2616232`, `guest_used=37776491`,
`irdec_bytes=4980736` (arena 4194304 + slot 786432),
`irdec_retired_bytes=0`, `irdec_evac_events=26`, `irdec_evac_bytes=0`,
`irdec_evac_total=0`, `irdec_evac_cap=1048576`,
`irdec_evac_skip_untracked/pool/cap/malloc/mismatch=0`;
`swap_compressed=20170025`, `swap_tab_bytes=524288`,
`swap_blob_linear_bytes=8388579`, `tex_store_released=1485628`,
`linear_fail_n=0`. The evac fix is working at this checkpoint.

At frames 70k/76k/92k/98k: `newlib_used` 56185944 / 55244416 / 58210000 /
58458576; `irdec_bytes=4980736` at all four; `irdec_retired_bytes=0`;
`irdec_evac_events` 26 / 35 / 35 / 35; all `irdec_evac_skip_*` 0;
`swap_compressed` 20170025 / 25822495 / 27640026 / 27751230;
`guest_used` 37776491 / 32812139 / 34532459 / 34716779.

Fault at frame 99257: `Guest fault at 00000000: unmapped guest memory`
(thread 11), after the cell pointer `552078f0` at frame 99104 and the
cell-load call `004352d0 from=0043a3b9` at t=15569.126ms. `mem tag=fault`:
`newlib_used=73263200`, `newlib_free=6080416`, `guest_used=47074411`,
`irdec_bytes=4980736`, `irdec_retired_bytes=0`, `irdec_evac_events=59`,
all `irdec_evac_skip_*` 0, `swap_compressed=29106253`,
`swap_tab_bytes=524288`, `swap_blob_linear_bytes=8383543`,
`tex_guest=8540368`, `tex_gpu=16614656`, `tex_store_released=9463948`,
`rehydrate=305`, `CreateTexture=410`, `linear_fail_n=0`.

The evac fix met its targets: `irdec_bytes=4,980,736`, `retired=0`,
`evac_events=59`, skip counters 0, and newlib is **8.87 MB lower** at the
fault than dec02v (73.26 vs 82.13 MB). The wall moved: there is no host OOM
(6.08 MB free) and no `IR: block does not fit the decode cache`; the fault is
`unmapped guest memory` at 0 (thread 11). No IR8 rerun is indicated. Full
log:
`build_azahar\20261202-140313-bsa_dec02w_riverwood_evacfix_14400\dec02w_evacfix_fault_stderr.log`.

### dec02x: fault-state diagnostics (same runtime as dec02w)

`06e3774`/`01531b3` make `TESV_FAULT_REGS`, `N3DS_PC_RING`, `N3DS_PC_HIST`
and `N3DS_IP_WATCH` cfg-reachable; the fault prints `[guest] regs`, the 24
return addresses, the 96-entry block ring, and `[hist] fault`. CIA
`12c25156…` (1,819,072 B), ELF `3eea0f7c…`, installed app `4f7d5706.app`
(1,789,440 B, SHA `17333a15…`). Cfg: same as dec02w (IR4, TEX 16M/16M,
release, swap 1/32/12, map=1, `N3DS_MEM_EVERY=2000`) plus
`TESV_FAULT_REGS=1`, `N3DS_PC_RING=1`, `N3DS_PC_HIST=1`,
`N3DS_IP_WATCH=0x00ce0110`. Same Riverwood tree/INI. Run active:
`bsa_dec02x_riverwood_faultdiag_14400`, 14,400 s. Init `mem tag=init`:
`newlib_used=13773168`, `irdec_bytes=4980736` (arena 4194304 + slot 786432),
`irdec_retired_bytes=0`, evac fields present (`events=0`, skips 0,
`cap=1048576`); split map sane.

Budget-128 run (one variable): `tesv_d3d9_budget.txt` 32 -> 128 on the same
installed dec02x/cfg/tree. The 32 MiB run was stopped pre-Present (0 Present
lines, 207 KB log); its device log had shown `budget trim: used
33397052/33554432 ... still short ... no rehydratable candidates` 226 times.
Host evidence: with a 512 MiB D3D9 budget the device-tree replay completed 3e9
steps with no guest fault, frame 4700, `004352d0` fired, D3D9 peak
45,477,764 / 536,870,912, 0 trims, 0 `[buf]` overruns. Run active:
`bsa_dec02x_riverwood_budget128_14400`, 14,400 s. Report: whether the
`budget trim ... still short` lines disappear; tex/newlib at 70k/99k; the
gate/load call; cellprobe/ws/inload; first fault with regs/rings. If the boot
is still pre-Present after ~10 min, rerun with only `TESV_FAULT_REGS=1`.

Boot with budget 128: `[d3d9] Present: frame=1` appears (the 32 MiB run had
0 Present), and `budget trim ... still short` is **0** (vs 226 at 32 MiB).
At host ~79 min the run was at frame 1400; the full-diag run later reached
frame 3800 (41 Present lines), about 7x slower than dec02w, so it was stopped.
The cfg now keeps only `TESV_FAULT_REGS=1` (PC_RING/PC_HIST/IP_WATCH
removed); run `bsa_dec02x_riverwood_budget128_regs_14400`, budget 128, 4 h.
The first-5-min rate check found **0 Present lines**. The 300 s dump is
`TESV_DUMP_AFTER_MS=300000`, **not** a hang: the main thread was still in the
boot file enumeration (`FindNextFileA` 0.5-0.9 s each, one 10.9 s
`GetFileAttributesExA`, `[io] 6.1 MiB / 53 reads over 295.4 s`), and the tree
has ~1,023 loose `meshes\*.nif` entries, so the scan alone can take 10-15 min.
The full-diag run needed ~10-12 min to pass it; the 5-min check stopped too
early. Rerun with a 25-min boot window, no host replay, budget 128,
`TESV_FAULT_REGS` only: `bsa_dec02x_riverwood_budget128_regs_boot25_14400`.
Wait for the first Present, then measure 5 min; if there is still no Present
at 25 min with the same file-enumeration state, change the tree (drop the
loose `meshes` directory) as a separate one-variable experiment.

Boot25 result: `[d3d9] Present: frame=1`; over the next 5 min frame 1 -> 9000,
93 Present lines, **1799.7 frames/min**, `budget trim ... still short` = 0,
last `Present frame=9000 draws=17997`, `cellprobe frame=9000 cell=0 inload=1`,
io=35.6 MiB. The earlier 5-min 0 Present was the boot scan, not a hang; with
the 25-min window the rate is normal.

The run reached the cell at frame 99177 (`cell=552078f0`, cell-load call
`004352d0 from=0043a3b9` at t=15124.934ms). First fault:
`Guest fault at 4438d780: guest memory backing failed: out of memory`
(thread 13), then `Guest fault at 00000004: unmapped guest memory`
(thread 11). The fault site is **not** `0x00ce0110`/`0xce18af`:

```text
[guest] regs eax=00000000 ebx=0000001c ecx=4438d530 edx=0000001c
        esi=40750864 edi=00000000 ebp=0000001c esp=1d20f264 eip=00f537f0
[guest] unmapped addr=00000004 bytes=4 last_call=00f537f0
        irc_fn=00f79e22 irc_block=00f79e22 ir_ip=00a313ba
[guest] page state=-1 protect=00 slab=no
[guest] last_block_pc=00a313ba
[guest] ret[1d20f284]=00a31510  [1d20f28c]=00a1cc6e  [1d20f2d0]=009e2c8d
        [1d20f318]=00a4fc81  [1d20f328]=00a48e62  [1d20f358]=00a614a6
        [1d20f454]=009de651  [1d20f478]=009e2e3a  [1d20f4ac]=009e369a
        [1d20f4f8]=00a1a4bc  [1d20f5b8]=00f7fb8e  [1d20f5f8]=00f7fdc7
        [1d20f614]=00f7bc61  [1d20f620]=00a2995b  [1d20f62c]=009e4c83
        [1d20f644]=009df2a6  [1d20f6e4]=009e0491  [1d20f7a0]=0092ed02
        [1d20f7ac]=009348b5  [1d20f7dc]=0095d099  [1d20f7e4]=0095cf63
        [1d20f7f4]=0095d05e  [1d20f8e0]=009348b5  [1d20f908]=00957f0f
[guest] pc ring (96, oldest first): 00a48e47 00a48e4b 00a48e53
        00a4fdc0 00a4fdfe ... (repeats 00a4fdc0/00a4fdfe) ... 00a48f0f 00a48f11
[guest] bad word 00000004 not in ebp[0..0x200] (ebp=0000001c)
[guest] bad word 00000004 at esp+68=1d20f2cc (1 hit(s) in esp[0..0x100])
```

No `[hist] fault` was emitted because `N3DS_PC_HIST` is off in the regs-only
run. `mem tag=fault frame=99177`: `newlib_used=98512952`,
`newlib_free=2019272`, `guest_used=58322027`, `irdec_bytes=4980736`,
`irdec_retired_bytes=0`, `irdec_evac_events=61`, all skip counters 0,
`tex_guest=16144696`, `tex_gpu=15724800`, `tex_evictions_gpu=128`,
`tex_store_released=11771628`, `swap_compressed=33553124`,
`swap_fail_budget=15530`, `budget_trim_short=0`, `linear_fail_n=0`,
`CreateTexture=236`, io=99.2 MiB. The first fault is the backing OOM; the
registers/ret/ring belong to the following thread-11 unmapped fault. No cell
claim beyond the measured pointer and load call.

### dec02z: lock-window free list (address-collision fix)

`aa4b093` fixes the `0xceb2c0` garbage-vtable fault: the old lock windows
`0x31000000 + index*4MiB` collided with the `0x40000000` guest heap slab
(object 76 -> `0x44000000..0x443fffff`, containing the earlier OOM page
`0x4438d780`). The fix is a 60-slot free list `0x31000000..0x3EFFFFFF`
shared by buffer/texture/cube/volume/surface locks, released by unlock and
`destroy_obj`; exhaustion returns `D3DERR_OUTOFMEMORY`. `dec02z` (HEAD
`aa4b093`, includes `eefb93e` + swap-pool + lock fix) is installed: CIA
`38908a08…` (1,820,608 B), app `56337fdb.app` (1,790,976 B, SHA
`6db813d5…`). `Obj` 224 B, `d3d9_obj_table=1,835,008`.

dec02z 12M (v2) reached frame 99,523 and faulted at `Guest fault at
00000000: unmapped guest memory`: regs `eax=42747ffe ebx=4481a400 ecx=48
edx=937 esi=0 edi=1d20fe04 ebp=0xc eip=00ce0110`; tag
`newlib_used=98345064 free=2174872 guest_used=64756843
tex_guest=10694152 swap_compressed=33552166`. The lock fix worked (no
`0xceb2c0`/garbage vtable), but 12M still leaves only 2.17 MB free and the
cell hits the `0xce0110` null.

8M run (one variable, `bsa_dec02z_riverwood_texg8_14400`, same app/tree/INI,
budget 128, TEX_GPU=16M, release on, swap 1/32/12, IR4, map=1,
`N3DS_MEM_EVERY=2000`, `TESV_FAULT_REGS=1`) is measured: **8M does not clear
the shortfall and does not buy the cell any usable guest headroom.**

Boot/first Present normal; 5-min rate 9,100 frames = 1,819.7 f/min.

| frame | newlib used / free | tex_guest | tex_evictions_gpu | swap_compressed | refused | cell / ws / inload |
|---|---|---|---|---|---|---|
| 92,000 | 56,706,648 / 1,030,568 | 2,057,504 | 0 | 27,560,420 | 0 | 0 / 0 / 1 |
| 94,000 | 56,571,032 / 1,166,184 | 2,057,504 | 0 | 27,443,739 | 0 | 0 / 0 / 1 |
| 98,000 | 56,531,584 / 1,213,824 | 2,057,504 | 0 | 27,377,970 | 0 | 0 / 0 / 1 |
| 99,044 | — | — | — | — | 0 | `552078f0` / 0 / 1 |
| 99,761 fault | 98,155,616 / 2,356,128 | 7,690,016 (peak 8,384,352) | 317 | 33,554,051 | 3,064 | `552078f0` / 0 / 1 |

`budget_trim_short=0` throughout. `tex_gpu_peak=16,769,024`, `tex_guest_peak=
8,384,352` (both limits saturated). The cell load wave still allocates ~41.6 MB
(`56.5 MB -> 98.2 MB` newlib between 98k and fault) and faults at frame
99,761:

```text
Guest fault at 00cdd3c0: IR container: cache error (sdmc:/Skyrim/ir/tesv.irc)
[thread] id=11 start=00a4b4a0 terminated without returning
```

No `[guest] regs`/`ret[]` pair: this is an emulator-side IR-container failure,
not a guest-memory fault. The same run shows a GPU-side churn storm first:
`tex_evictions_gpu=317`, `tex_store_reallocs=91`
(`realloc_nondiscard=91`), 2,872 `rehydration requires a MANAGED CPU store`
lines, and one `[d3d9] D3D9: COM object table exhausted (8192 objects)` with
`d3d9_obj_live=8192` at fault. `irc_records=255` (steady state 256) at the
fault. The run also stalls ~6 min right at the load boundary (frame 99,000 at
22:29:31 -> 99,100 at 22:35:31), then `refused` climbs 0 -> 3,064.

Interpretation: shrinking `TEX_GUEST` 12M -> 8M moves ~4 MB of texture state
into GPU eviction + managed-store reallocation churn instead of newlib
headroom (free is still 1.2 MB before the load, 2.36 MB at the fault). The
2.17 MB shortfall is not a texture-budget problem; it is the cell's ~42 MB
allocation wave. 8M is retired as a lever.

Evidence: `build_azahar/20261202-212201-bsa_dec02z_riverwood_texg8_14400/`
(`dec02z_texg8_ir_cache_fault_stderr.log`, 4,445,761 B; `present_trace.txt`).

`dec02r` (HEAD `c1c1dfb`, 96x48) is the follow-up artifact for the next
post-cell visual check, packaged and **not installed**:

```text
CIA  E:\cia_menu\Skyrim_N3DS_tesv_96x48_dec02r.cia
     1,812,928 B  SHA-256 266a2437004e739e10c68c04beff82270ef17c9407884282643b6653fdf361f5
ELF  dist\Skyrim_N3DS_tesv_dec02r\Skyrim_N3DS_tesv_dec02r.elf
     14,730,896 B SHA-256 5bc788984a978f09beea2a6f0ff7ec5be8e94e8f53393bf6d3d9dd9928643e43
3DSX 4,262,376 B  SHA-256 07059c3f970c9e9091194f6518d06e437e2c3957be45596c5c414023ccfe044a
profile 96x48; source 14372068…; generated 596f7abd…
manifest E:\cia_menu\work_dec02r_fresh\cia_manifest.json
```

It adds the Update.bsa `cd34e497` color1 carrier (color1->outclr, color0
dropped; paired PS `b8f4e53c` reads color1+texcoord3) and the `48dd9028`
color1->color row (paired PS `b81f407f`).  Host measurement only; no device
result is claimed.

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
| dec01c + BSA tree, IR8 diag | **pass** | 0 | 0 | `Guest fault at 009c9fad: IR: block does not fit the decode cache`; no `[ir] decode failed:` line; io=26.1 MiB |
| dec01d + BSA tree, IR8 diag | **pass** | 0 | 0 | `Guest fault at 009c9d3a: IR: block does not fit the decode cache`; no new `[ir]` line; io=26.1 MiB |
| dec01e + BSA tree, IR12 | **pass** | 0 | 0 | `Guest fault at 41c8b000: guest memory backing failed`; `[guest] backing nomem: swap_block`; io=23.2 MiB |
| dec01e + BSA tree, IR8 | **pass** | 0 | 0 | `Guest fault at 009f5a56: IR: block does not fit the decode cache`; `[ir] ... early arena_flush rc=-1`; io=26.1 MiB |
| dec01f + BSA tree, swap24/16 | **pass** | 0 | 0 | no fault; 712 Present lines, last frame 70900 draws=0; io=33.0 MiB |
| dec01g + BSA tree, Clear/late | **pass** | 0 | 0 | Clear refusals 0; 177 Present lines, last frame 17400 draws=0 tries=0; cellprobe inload=1; io=27.8 MiB |
| sync key probe | n/a | 0 | 0 | `[cfg] ignored 1 line(s): unknown key ...`; key not allowlisted; no run |
| dec01h + BSA tree, sync50 | **pass** | 0 | 0 | fault `00000000`; sync applied, `WAIT_TIMEOUT`=0; io=0.2 MiB; much slower |
| dec01i + BSA tree, sem history | **pass** | 0 | 0 | h=504 only `C count=0 thread=1`, no release; thread 8 blocked; 321 Present, draws=0/tries=0; io=29.2 MiB |
| dec01j + BSA tree, creator | **pass** | 0 | 0 | h=504 `caller=00a5b071 initial=0 max=1`; ctor `0xa5b050` makes 6 suspended workers + starter on 504; no pool `+0x8` release; 179 Present, draws=0; io=27.7 MiB |
| dec01k + BSA tree, sync recheck 50 | **pass** | 0 | 0 | cap line printed; thread 8 exited, workers 2–7 hit 505 (399 waits); 0 Present; io=0.2 MiB; fault `00000000` after the 300 s dump |
| dec01l + BSA tree, handle refcount | **pass** | 0 | 0 | 0 `handles left`/open lines; h=50c is create→close→create; r504=0, r505=0; workers suspends=1; 312 Present, draws=0/tries=0; io=29.0 MiB |
| dec01m + BSA tree, intro trace | **pass** | 0 | 0 | b9a9d0/b9f760 @304.6 s, f500f0 @466.7 s, `str1272b38="BGS_LOGO.BIK"`, f4f240 entry not traced (created in dec01n), no 2nd b9a9d0; 86 Present, draws=0/tries=0; io=26.9 MiB |
| dec01n + BSA tree, CreateThread log | **pass** | 0 | 0 | 0 FAILED; logo thread `h=60b start=00f4f240 flags=4`; `release h=539`; Present restarts at 1, up to 22100; draws=0/tries=0; io=28.2 MiB |
| dec01o + BSA tree, pool-post trace | **pass** | 0 | 0 | `00699100` never entered; r504=0, r505=0; intro completes, then `enter ffffffff from=00000002`; 293 Present, last 29000, draws=0/tries=0; io=28.9 MiB |
| dec01q + BSA tree, 36a469f | **pass** | 0 | 0 | artifact verified 36a469f; exit log 0, BAD-DISPATCH 0, `enter ffffffff` 1; 00699100 0; 166 Present, last 16300, draws=0; io=27.6 MiB |
| dec01r + BSA tree, 72df938 fresh | **pass** | 0 | 0 | fresh title/logs; exit log 0, BAD-DISPATCH 0, `enter ffffffff` 1; 00699530 0, 00699100 0, r504=0; 286 Present, last 28300, draws=0; io=28.9 MiB |
| dec01s + BSA tree, BAD-DISPATCH top | **pass** | 0 | 0 | BAD-DISPATCH 0, exit log 0, `enter ffffffff` 1 with corrupted fields; 00699960 0, 00699100 0, r504=0; 271 Present, last 26800, draws=0; io=28.7 MiB |
| dec01u + BSA tree, all-32-bit row | **pass** | 0 | 0 | coherent `t=474.573ms`/`478.087ms`, real `from=00a4e31e`; no ffffffff; 00699960 0, 00699100 0, r504=0; 148 Present, last 14500, draws=0; io=27.5 MiB |
| dec01v + BSA tree, loader body | **pass** | 0 | 0 | `00a4bad0` 4x from `00a4b4a9`; 00699960/00699100/r504 0; returns `00649820 from=0069db92`; 286 Present, last 28300, draws=0; io=28.8 MiB |
| dec01x + BSA tree, init-helper this | **pass** | 0 | 0 | 4 rows `this/vtable/slot1`; host cell-gen rows identical; both 00699960 0; 142 Present, last 13900, draws=0; io=27.5 MiB |
| dec01y + BSA tree, post-intro callees | **pass** | 0 | 0 | `0x649820`→`0078a0a0` takes 4232 s; reaches 00699960/00699100; `release h=504` thread 9; later fault `004b6560` OOM; 3047 Present, last 304400, draws=0; io=35.6 MiB |
| dec01z + BSA tree, 12/32, 7200 s | **pass** | 0 | 0 | init+`release h=504`; slab_valid 0; fault `64070040` bridge OOM; 8181 Present, last 817800, draws=0; io=36.6 MiB |
| dec02b + BSA tree, guest map | **pass** | 0 | 0 | newlib arena 68,304,896 at 32 MiB map; stopped ~2 min; 119 Present, last 11600, draws=0 |
| dec02c + BSA tree, dedup RSF | **pass** | 0 | 0 | 49bf4b2 fails duplicate SystemModeExt; dedup NCCH/exheader identical to dec02b; first arena 68,304,896 at 32 MiB; run continues for bridge fix |
| dec02d 136x8 | **fail (build)** | 0 | 0 | `#error` libctru OS_HEAP_AREA 96 MiB; 136x8 CIA impossible; trim tree + IR4 cfg prepared |
| dec02e 96x8 | **pass** | 0 | 0 | arena still 68,304,896 at 32 MiB (not ~84); no citro alloc failure/fault; Present 5200; stopped; tex8 not run |

dec01’s 0 draws were not a plain startup miss: the caps-probe flag also enabled
the shader-skip probe, which created a non-executable
`menu.generic.vs: missing declaration color0` and refused draws. The both-flags
run turns shader skip off; the remaining stop is the IR decode cache, not a
shader rejection.

### Remaining blocker

The creator of `h=504` is `0xa5b071` in the constructor at `0xa5b050` (singleton
factory `0xa59930`, global `0x1b8b1d0`, 6 threads). The constructor creates
`h=504` (start gate, initial 0 max 1), `h=505` (work semaphore, initial 0 max
INT_MAX), a critical section and a 64-slot queue, **six suspended workers**
(`0xa5b000`, `CREATE_SUSPENDED`) and a starter thread (`0xa5ac30`) that waits on
`h=504`, then resumes all six and exits. No `ReleaseSemaphore` site in the
module releases the pool's `+0x8`; the only releases are `h=505` (`0xa5adca`
enqueue, `0xa5acab` shutdown) and two per-object `+0x8` semaphores (`0xa5984d`,
`0xa5afb9`). So the start gate is never released on this path. The 50 ms cap
(`dec01k`) only makes the starter time out, resume the workers and exit; the
workers then spin on the empty `h=505` queue and the run loses `Present`
entirely (0 lines, io=0.2 MiB) before the null fault. Next work is the pool's
intended start/release caller (or a targeted patch), not the wait timeout. No
menu or draw is claimed.

`dec01l` confirms the handle-refcount fix is orthogonal to this stall: no named
object in the run had more than one handle (0 `handles left` lines), the two
`h=50c` creates are create → full close → create of an unnamed semaphore, and
`h=504`/`h=505` are still never posted.

`dec01m` adds the intro/loader ordering: the device reaches `b9a9d0`/`b9f760`
at 304.6 s and `0xf500f0` at 466.7 s with the **non-empty**
`str1272b38="BGS_LOGO.BIK"`, but never starts `0xf4f240` and never reaches the
second `b9a9d0`. The logo is not the renderer and does not explain the missing
draws, but the device is not currently skipping it. The 300 s dump still has
`0x504` blocked and all six workers suspended.

`dec01n` disproved the CreateThread-failure hypothesis: no `FAILED` line, the
logo thread is created (`h=60b start=00f4f240 flags=4 caller=00f5010e`), and
the video stub releases `h=539`; `Present` restarts at `frame=1`. `dec01o`
then shows the next missing link: **`0x699100`, the function that calls the
pool post at `0x699212`, is never entered**, so `h=504`/`h=505` are still never
posted. The only traced event between the completed intro and the missing
`0x699100` is the `enter ffffffff from=00000002` dispatch with underflowed
`t=` values.

`dec01r` (`72df938`, fresh title dir and fresh logs) shows the thread-exit fix
is **not firing on that path**: 0 `[thread] guest thread body returned to -1`,
0 `BAD-DISPATCH`, and the `enter ffffffff` row remains; `00699530` and
`00699100` are still never entered. The `-1` dispatch does not go through the
`n3ds_rt_dispatch` exit check that was added, so the next fix must cover the
dispatch route that actually handles it.

`dec01s` then moves the BAD-DISPATCH check to the top of `menu_trace()`; the
device still logs 0 BAD-DISPATCH and the same `enter ffffffff` row, but that
row's other fields are corrupted (`t=` underflow, `from=00000002`, nonsense
`flag94`). With the check ahead of the filter, a real `-1` target would print
BAD-DISPATCH first, so the `ffffffff` is most likely a corrupted trace field,
not a genuine `-1` dispatch. The remaining defect is the guest/trace state that
produces `from=2` after the intro; the pool post is still never reached.

`dec01u` confirms that diagnosis: with the all-32-bit `t=` row, `dec01u` and
`dec01v` have coherent post-intro traces (`t=474.573ms`, real
`from=00a4e31e`/`006f4045`) and no `ffffffff` row. `dec01v` adds the loader body:
`0xa4bad0` is entered four times from `0xa4b4a9`, and the engine returns to
`0x69db92` (`00649820 from=0069db92`) after the intro. It still never reaches
`0x699960`; the `0xa4bb02` call site inside the loader body is not taken (or
its condition is false), so the pool post is still missing.

`dec01x` reads the helper's `this` from `ecx` and shows that the **entry**
object is pre-init: its first dword is a function pointer (`0x691000`,
`0xb9f650`, `0x6f3d30`), and `slot1` is not a code address. The host cell-gen
run produces the **same** four `this/vtable/slot1` values and also no
`00699960` in its window, so this probe does not distinguish host from device.
The real vtable/callback must be installed by the `0x6ebc10` call (or a later
loader iteration); the next probe belongs at `0xa4baf9`/`0xa4bb00`, not at the
function entry.

`dec01y` then showed the `0x649820` stop was only the 700 s window: with a
3600 s run the device reaches `0078a0a0`, `00690f90`, `008e1950`, `00691410`,
`00699960`, `00699100`, and posts `release h=504` from thread 9. The init costs
**4232 s (~70.5 min)**, so it is slow, not deadlocked. After the pool start the
run faults at `004b6560` with `guest memory backing failed: out of memory`;
that OOM (and the still-zero `draws`) is the next blocker.

`dec01z` (12/32, 7200 s) confirms the same pool post and moves the fault to
`64070040`: `Guest fault at 64070040: guest memory backing failed: out of
memory`. `slab_valid=` never prints, so this is not the slab-pointer path; it
is the contiguous host bridge allocation. `dec02b` (page-chunked heap zeroing
and native memset/memcpy, plus `N3DS_GUEST_MAP=1`) is the targeted retry.

`dec02b` measured the newlib arena at 68,304,896 B (65.1 MiB), full at 32 MiB
of guest pages. `49bf4b2`'s RSF fix cannot change that: the template already
requests `SystemModeExt : 178MB` (line 93, from `c82015a`), the commit adds a
duplicate that makerom rejects, and the deduplicated NCCH/exheader is
byte-identical to `dec02b`. The 65.1 MiB is the leftover of the 96x24 profile,
so the next lever is the heap/linear reservation or the newlib arena layout,
not the exheader.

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
junction points at `E:\azahar_sd\Skyrim_riverwood` (trim `Skyrim.esm`
7,324,358 B, nine full BSAs, loose trim assets,
`sStartingCell=RiverwoodSleepingGiantInn`, 7+2 archive list, `ir` junction,
flags); `sdmc:/Skyrim_N3DS.cfg` is the repo 96x24 cfg
plus `N3DS_IR_CACHE_MB=8`, `N3DS_SWAP=0`,
`N3DS_TEX_GPU_LIMIT=8M`,
`N3DS_TEX_GUEST_LIMIT=8M`,
`N3DS_GUEST_TARGET_MB=12`,
`N3DS_SWAP_BUDGET_MB=32`, `TESV_DUMP_AFTER_MS=300000`, and
`N3DS_GUEST_MAP=1` (no sync timeout); the installed title is `4e8145dd.app`
(dec02n 96x48; SHA-256
`4c12902cc245114cae45cffef042a0a832532ea73fd80a7abd5e4625d0eaad46`). The tree has
`tesv_caps_probe.flag`, `tesv_caps_only.flag` and
`tesv_cell_probe.flag`. No reinstall is needed to resume. The pre-IR8 cfg backup
is `%APPDATA%\Azahar\sdmc\Skyrim_N3DS.cfg.bak-ir8-20261201-135928`. The old
title dirs were renamed to `0f0d5900.bak-191230` and later `bak-dec01s-*`
through `bak-dec02c-*`. `dec01z` (12/32, 7200 s) reached the pool post but
faulted at `64070040` with `slab_valid=` never printing; 8181 `Present`,
`draws=0`, io=36.6 MiB. `dec02b` measured newlib `arena=68304896 used=68243776
free=61120` at 32 MiB; `49bf4b2` as-is fails makerom (duplicate
`SystemModeExt`), and the dedup `dec02c` NCCH/exheader is byte-identical to
`dec02b`. `dec02d` 136x8 cannot build (libctru `OS_HEAP_AREA` is 96 MiB,
`TESV_HEAP_MIB > 96` `#error`). The host menu deploy is `E:\azahar_sd\Skyrim_menu` (root
`TESV.exe`/flags/DLLs, `Data` junction to `E:\harness_menu_trim\Data`, `ir`
junction, `Documents` `SkyrimPrefs.ini` with `iSize W=400 H=240`). For the
Riverwood path, `sdmc:/Skyrim` now points at
`E:\azahar_sd\Skyrim_riverwood` (trim `Skyrim.esm` 7,324,358 B, nine full
BSAs, loose trim assets, `sStartingCell=RiverwoodSleepingGiantInn`, 7+2
archive list). Cfg is IR8, `N3DS_SWAP=0`, `N3DS_TEX_GPU_LIMIT=8M`,
`N3DS_TEX_GUEST_LIMIT=8M`, target 12, swap 32 (inert), `N3DS_GUEST_MAP=1`,
no sync. The `dec02e` exact-tree run reached
`newlib arena=99864576`, `Present frame=8800 draws=0 refused=17598
tries=17598`, `release h=504` thread 13, `00876f60` 0, then faulted at
`64070040`. `dec02g` names the draw refusals: indexed
`compact_ready=0 isz=0 count=3012 n=10038 prims=3346`; TEV
`plan_ver=0xffff0300 stages=4 textures=0 native=0`; the fault is a 59-page /
236 KiB bridge at `64070040`. `dec02h` then produced real draws:
first `frame=2 draws=1`, last `frame=21100 draws=21099 refused=21099
tries=42198`; `00876f60` 0 and `singleton=0`, so the menu is not up. `dec02f`
reports `region=178 MiB free=67 MiB n3ds=1 heap=96 MiB linear=8 MiB
arena=140 KiB linear_free=2008 KiB`. `dec02i` (96x40) allocated
`guest page pool 32 MiB at 0x1460a000 (linear free 2008 KiB)`; the `64070040`
address is now only a served 59-page bridge with **no guest fault**, and draws
continue (`frame=6700 draws=6699 refused=6699 tries=13398`). Later the cellprobe
reaches `frame=22500 singleton=41e9c850 view=424a0c10 inload=0`, with
`Present frame=22600 draws=22598 refused=25037 tries=47635`. `dec02j` measured
the shape state `c=1/2/1 a=2/2/1 uv=0 t=0x0 second=1`; `dec02k` (untextured
fixed-function plan) removes the indexed refusal (`indexed refusal` 0) and at
`frame=28600` has `draws=57195 refused=20296` (draws exceed refused), with the
menu state `singleton=41e9c850 view=424a1810 inload=0`. Remaining refusals are
TEV stage 0 `c2` absent + unbound texture stage; no capture file. `dec02l`
passes the TEV constants: `menu draw refused` 0, `indexed refusal` 0, and at
`frame=24500` `draws=54388 refused=2696`, with the menu state
`singleton=41e9c850 view=424a0c10 inload=0`. Only 2,762 unbound-texture pixel
plans and one `rcp` shader rejection remain; no capture file. `dec02m` (white
sampler) then removed the unbound line but introduced 29,062
`SetTexture: 2D texture rehydration inside BeginScene/EndScene is not
implemented` lines and 29,065 backend rejections (`frame=24200 draws=24199
refused=31197`), a negative result. `dec02n` (96x48, TEX 12M/16M) leaves 14,809
KiB linear after the 32 MiB pool, drives rehydration and unbound counts to 0,
and keeps the menu state (`frame=27000 singleton=41e9c850 view=424a1810
inload=0`); last `frame=27400 draws=77128 refused=16749`, with the remaining
rejections being 11,328 backend + 5,664 `menu.generic.vs` not the fixed CPU
transform. No capture file. The Riverwood cell run then reached the first
measured `cell != 0` (`frame=99125 cell=552078f0`, ws=0, inload=1) and faulted
at `4275c080` with `[guest] backing nomem ... used=39914603 limit=96468992
slab_backed=129214606731111928 page=1073741824`. The no-swap rerun still showed
garbage `[guest] map` aggregates (40/72 MiB steps) and newlib
`used=93463344 free=224464`, so it was stopped before the cell; no run is
active.
`%APPDATA%\Azahar\sdmc\Skyrim_N3DS.cfg.ir4-trim` remains prepared for a later
IR4 test. No menu/frame claim.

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
- `build_azahar/20261201-153637-bsa_dec01c_ir8_diag` (dec01c BSA tree; IR block 009c9fad, no `[ir] decode failed:` line)
- `build_azahar/20261201-154312-bsa_dec01d_ir8_diag` (dec01d BSA tree; IR block 009c9d3a, no new `[ir]` line)
- `build_azahar/20261201-155211-bsa_dec01e_ir12` (dec01e BSA tree; `[guest] backing nomem: swap_block`; fault 41c8b000)
- `build_azahar/20261201-155346-bsa_dec01e_ir8` (dec01e BSA tree; `[ir] ... early arena_flush rc=-1`; fault 009f5a56)
- `build_azahar/20261201-160527-bsa_dec01f_ir8_target16_budget24` (dec01f; swap 24/16, no fault, 712 Present, draws=0)
- `build_azahar/20261201-162759-bsa_dec01g_ir8_target16_budget24` (dec01g; Clear=0, 177 Present, draws=0/tries=0, cellprobe inload=1)
- `build_azahar/20261201-163504-sync_key_probe` (cfg key ignored; no 1800 sync run)
- `build_azahar/20261201-164021-bsa_dec01h_ir8_target16_budget24_sync50` (sync50 applied; fault 00000000; io=0.2 MiB; 0 Present)
- `build_azahar/20261201-170526-bsa_dec01i_hist600` (sem history h=504 only C, no release; thread 8 blocked; 600 s)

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
