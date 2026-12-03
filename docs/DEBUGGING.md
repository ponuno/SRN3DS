# DEBUGGING вЂ” build, run, and first-cause workflow

## 1. One-command loops

```powershell
# Native tests (clang + MSVC headers), includes the real-DLL pilot when a
# pilot_out*/вЂ¦/pilot_manifest.json is present.
powershell -ExecutionPolicy Bypass -File tools/run_host_tests.ps1

# If the system disk is low on space, keep objects/logs/temp on another drive:
powershell -ExecutionPolicy Bypass -File tools/run_host_tests.ps1 `
  -OutDir E:\Skyrim_N3DS_build\host

# With AddressSanitizer (clang runtime directory is added automatically)
powershell -ExecutionPolicy Bypass -File tools/run_host_tests.ps1 -Sanitize

# One test only
powershell -ExecutionPolicy Bypass -File tools/run_host_tests.ps1 -Only com

# Pick a specific generated pilot explicitly
powershell -ExecutionPolicy Bypass -File tools/run_host_tests.ps1 `
  -Only pilot_real -PilotGen pilot_out_mult\D3DXMatrixMultiply\gen

# ARM builds (clean, archived with hashes under dist/)
powershell -ExecutionPolicy Bypass -File tools/build.ps1 -Mode default
powershell -ExecutionPolicy Bypass -File tools/build.ps1 -Mode graphics
powershell -ExecutionPolicy Bypass -File tools/build.ps1 -Mode com
powershell -ExecutionPolicy Bypass -File tools/build.ps1 -Mode boot
powershell -ExecutionPolicy Bypass -File tools/build.ps1 -Mode lift
powershell -ExecutionPolicy Bypass -File tools/build.ps1 -Mode pilot `
  -PilotGen pilot_out_mult\D3DXMatrixMultiply\gen

# Azahar run with bounded timeout, screenshot and log archive
powershell -ExecutionPolicy Bypass -File tools/run_azahar.ps1 `
  -ThreeDsx dist\Skyrim_N3DS_pilot\Skyrim_N3DS_pilot.3dsx `
  -Name Skyrim_N3DS_pilot_v012 -TimeoutSec 20
```

`run_azahar.ps1` copies the `.3dsx` into the virtual SD
(`%APPDATA%\Azahar\sdmc\3ds\<name>\`), starts a **separate** Azahar instance, captures a window screenshot, copies `sdmc:/Skyrim_N3DS*.log` and the emulator
log to `build_azahar/<stamp>-<name>/`, then closes only the instance it
started. It never touches other Azahar windows.

### libctru main stack (3dsx)

libctru places the main thread stack at `fake_heap_start + __stacksize__` and
the default `__stacksize__` is **32 KiB**. A translation unit whose `main` is
inlined with large local arrays can exceed that: the first `gfxInitDefault`
push lands below the heap base in unmapped memory. Azahar logs a run of
`HW.Memory <Error> unmapped Write32 ... at PC 0x<gfxInit>` lines and then
reports `Exception Type: Undefined Instruction` with `PC 0` and an unmapped
SP around `0x07FFD0xx`. Declaring `u32 __stacksize__ = 512u << 10;` in the app
(the boot smoke does this too) fixes it; the stack lives at the start of the
heap, so keep `__ctru_heap_size` larger than the stack plus real allocations.
This is not a BSS-size problem: a 12 MiB `.bss` alone runs fine.

### Test-harness notes

`run_host_tests.ps1` imports the MSVC environment **once** at start
(`cmd /c call vcvars64.bat && set`) instead of calling `vcvars64.bat` for every
test. Two concurrent runs of the old form deadlocked inside vcvars; that is why
host runs are started one at a time. If Visual Studio is absent, the runner uses
LLVM-MinGW (preferred, with sanitizer runtimes) or an MSYS2 MinGW clang toolchain
and its Windows headers/import libraries; `TEX3DS` is auto-detected from either
devkitPro layout. ARM build scripts likewise accept both `C:\devkitPro` and a
user-scoped `C:\msys64\opt\devkitpro` installation.
TESV/audio ARM links also need OpenDSP (`opendsp.h` + `libopendsp.a`); install it
from `Cellenseres/OpenDSP` with `make -C library install` inside the devkitPro
MSYS2 environment.

TESV host slices compile translation units in parallel (`HOST_CLANG_JOBS`) and
link once. The current host (measured 2026-12-03 via
`Win32_ComputerSystem`/`Win32_Processor`) is a **Lenovo 81Y4 laptop (IdeaPad
Gaming 3 15IMH05): Intel Core i5-10300H, 4 cores / 8 logical CPUs, 2.5 GHz,
15.9 GiB RAM** (2x8 GB DDR4-2933), **GeForce GTX 1650 Ti 4 GB** + Intel UHD,
Windows 11 build 26300.9974, single `C:` volume (446 GB, 165 GB free). The
2026-11-30 Ryzen 7 7700 / 31.1 GiB / RX 7900 XTX measurements were taken on a
different machine; `MEMORY_BUDGET_178.md` and `PARALLEL_LIFT.md` therefore
belong to that box. Use `HOST_CLANG_JOBS=4` here, which leaves threads for a
concurrent engine run and the agents (`8` only for a pure compile), and never
run more than 2-3 engine slices at once.
Pass `-TesvRoot <game-root>` (or keep a `harness_skyrim` directory at one of the
auto-detected locations) so the guest can see `Data`, DLLs and profile INIs;
running with `.` as the root produces harness-only missing-file/NULL faults.
Other tests keep the single-command clang path. Parallel output is deterministic;
measure wall time for throughput changes rather than assuming single-core is the
CPU limit.

`tools/scan_unregistered_tests.py` reports test files that `run_host_tests.ps1`
never registers (`tests/*.c`, `tests/*.py`, `source/shader_packs/*/test_*.py`).
The table shows both whether the runner mentions a file and, for Python, whether
it is invoked from `$pyTests` (including conditional `+=` entries). The scan is
read-only; add `--strict` to exit 1 when anything is unregistered:

```powershell
.venv\Scripts\python.exe tools/scan_unregistered_tests.py --strict
```

## 2. Azahar environment facts

- Installed: `C:\Program Files\Azahar\azahar.exe`, version 2126.2.
- `azahar.exe --help` does not print CLI usage; it opens the GUI and exits 1.
  The verified way to boot a file is a positional path argument.
- Profile in use: `System_IsNew3ds=true`, LLE applets on, GDB stub off,
  virtual SD on. `APT_CheckNew3DS` returns `New 3DS: yes` in the diagnostic app.
- **Emulator memory is not device memory.** The diagnostic build reported
  `App memory region: 96 MiB` and `App region free: 4068 MiB`. The last value is
  emulator host RAM; use only `osGetMemRegionSize` and the 48 MiB self-imposed
  guest cap for planning.
- Typical harmless emulator messages for `.3dsx`: `Failed to find title id for
  ROM`, `Could not read program id вЂ¦ 3dsx`, `ClCertA file missing`.
  `ConfigureNew3DSCPU` is reported as unimplemented by the emulator.

## 3. Where the logs are

| Source | Location |
|---|---|
| Diagnostic app | `sdmc:/Skyrim_N3DS.log` в†’ `%APPDATA%\Azahar\sdmc\Skyrim_N3DS.log` |
| Pilot app | `sdmc:/Skyrim_N3DS_pilot.log` |
| Azahar | `%APPDATA%\Azahar\log\azahar_log.txt` |
| Archived evidence | `build_azahar/<stamp>-<name>/` (screen.png, run.log, logs) |
| Host tests | `build_host/logs/<stamp>_<test>.log` |
| ARM builds | `dist/<target>/build.log`, `build_manifest.json` |

### Quick slice-log summary

`tools/summarize_run.ps1` prints the first `Guest fault`/`unmapped` line with
two lines of context, `DrawPrimitive*`/`DrawIndexed*`/`Present` line counts,
the last unique `[menu] enter` addresses, the last `mem tag=fault|exit`
snapshot, and the effective line/byte count. It automatically picks up a
paired `<log>.err` (guest logs often go to stderr) but skips it when the runner
already teed those lines into the `.log`, so nothing is counted twice. No
dependencies beyond PowerShell.

```powershell
powershell -ExecutionPolicy Bypass -File tools\summarize_run.ps1 `
  -Log E:\menu_capture\last_run.log -Tail 12
```

`-Log` accepts several paths; `-Tail` sets how many recent unique menu
addresses to show. Counts are literal token matches (a header such as
"Present scales to 400x240" counts as one `Present`), not decoded D3D9 calls.

### mem snapshot table

`tools/memlog_summary.py` parses the `mem tag=... key=value ...` snapshots from
`source/mem_stats.c` (counter definitions in `docs/MEMORY_BUDGET_178.md`, В§8).
It prints one row per snapshot вЂ” guest used/peak, IRC, decoded IR, resident
BSA, guest/GPU texture, allocation failures, VA-backed peak вЂ” followed by
`init в†’ fault/exit` deltas and the peak guest, peak texture GPU and failure
total. Byte columns are MiB (2 d.p.), counts stay integers; `--json` retains
exact bytes and adds per-log deltas. Embedded `mem` lines are found even when
the surrounding log adds prefixes, so device `Skyrim_N3DS_mem.log` and host
capture logs both work.

```powershell
python tools/memlog_summary.py -Log E:\mem_ev\mem.log `
  -Log E:\menu_capture\last_run.log
python tools/memlog_summary.py -Log E:\mem_ev\mem.log --json
```

### Luma3DS crash dumps

Hardware crashes are saved as `sdmc:/luma/dumps/arm11/crash_dump_*.dmp`.
Decode with:

```powershell
.venv\Scripts\python.exe tools/parse_luma_dump.py <dump> `
  --elf dist\Skyrim_N3DS_tesv\Skyrim_N3DS_tesv.elf
```

The parser reads Luma's `ExceptionDumpHeader` (0x28 bytes), the register block
(R0вЂ“R12, SP, LR, PC, CPSR, FPEXC and ARM11 extras), code bytes, stack bytes and
the process name/title id. Type 2 with a trailing `svc 0x3c` means a `svcBreak`
panic, not a data abort. `addr2line` maps PC/LR; remember ARM vs Thumb from
CPSR bit 5. Observed incident: PC в†’ libctru `svcBreak`, LR в†’
`__system_allocateHeaps`, caused by the default heap split in 178 MiB mode.

## 4. First-cause rule

Record, in order: last successful stage в†’ first failing guest address в†’
whether the address is a lifted function, an import thunk, or unmapped memory в†’
the ARM fault PC/LR if the runtime trapped. Do not chase follow-on errors.

Current diagnostic classes are surfaced by the runtime as text:
`UNMAPPED guest memory`, `unsupported D3D9 COM method`, `pilot basic-block
budget exceeded`, load/identity errors with module SHA/FNV, and the upstream
lifter's `pilot_rejected.json`/`lift.log`. A structured ring-buffer logger with
levels/build IDs is planned; until then, keep logs per run and never overwrite a
previous failure archive.

For renderer startup, set `TESV_D3D9_TRACE=1`. It logs factory/COM slot calls,
key arguments/results and named unsupported reasons while normal successful runs
stay quiet. Use it to distinguish "renderer not reached yet" from a specific
D3D9 method failure; the null backend trace is diagnostic, not proof of PICA
rendering.

### Native backtrace for a silent guest exit

`ExitProcess`/`ExitCodeThread` failures are easiest to attribute with the host
`lldb`, because every lifted function is a native C function named `f_XXXXXX`.

```powershell
$d = (Get-ChildItem E:\Skyrim_N3DS_build\host -Directory -Filter 'run_tesv_slice_*' |
      Sort-Object LastWriteTime -Descending | Select-Object -First 1).FullName
& 'C:\Program Files\LLVM\bin\lldb.exe' --batch `
  -o "settings set target.run-args E:\skyr\TESV.exe . 200000" `
  -o "breakpoint set -n s_ExitProcess" -o "run" -o "bt 12" -o "quit" `
  (Join-Path $d 'tesv_slice.exe')
```

Guest addresses print as `f_F5894A`; the guest caller is `M32(c->r[4])`, which
the shims now log directly as `[guest] ExitProcess(code) from XXXXXXXX stack: вЂ¦`.
Use `breakpoint set -f tesv_NN.c -l <line>` to stop at a specific lifted block
when the caller is not obvious.

## 5. TESV discovery and slicing

### Table roots: do not walk a pointer table one function per run

When a fault lands on an entry of a function-pointer table (observed with the
7-entry `.rdata` table at `0x1076aa0` and the 98-entry table at `0x106b468`), the
growth loop would otherwise spend one full slice/lift/run cycle per entry.
Expand the table once instead:

```powershell
.venv\Scripts\python.exe tools/table_roots.py "E:\skyr\TESV.exe" `
  E:\Skyrim_N3DS_build\analysis\tesv\functions.json `
  --seed 0x103b5a2 --seed 0xf68a51 --out E:\Skyrim_N3DS_build\analysis\growth_roots.txt
```

then pass the file:

```powershell
powershell -File tools/grow_tesv_slice.ps1 -WorkRoot E:\Skyrim_N3DS_build\analysis\growth9 `
  -StartFunctions 30000 -ExtraRootFile E:\Skyrim_N3DS_build\analysis\growth_roots.txt
```

A budget at or above the closed closure (~24.5k functions) removes the
budget-cut class of faults entirely; what remains is a genuine missing function,
an unresolved import, or an indirect target outside the static closure.

### Executed-set profile

The runner counts every lifted function entry (`RT_PROF`) and writes
`tesv_profile.csv` in the run directory. Then:

```powershell
.venv\Scripts\python.exe tools\profile_executed.py tesv_profile.csv `
  E:\Skyrim_N3DS_build\analysis\tesv\functions.json --out E:\Skyrim_N3DS_build\analysis\prof --hot 512
.venv\Scripts\python.exe tools\slice_pe.py "E:\skyr\TESV.exe" `
  E:\Skyrim_N3DS_build\analysis\tesv\functions.json --root 0x0 `
  --extra-root-file E:\Skyrim_N3DS_build\analysis\prof\executed.txt `
  --no-entry-root --allow-open --out E:\Skyrim_N3DS_build\analysis\slice_dynamic --emit
```

`--no-entry-root` measures the closure of what actually executed, not the whole
static startup closure.

```powershell
# Full discovery (hours; already done)
python C:\Users\vasya\Documents\Skyrim_Android\tools\discover.py `
  "E:\skyr\TESV.exe" E:\Skyrim_N3DS_build\analysis\tesv\functions.json

# Direct-call closure from entry + report/subset for lift.py
.venv\Scripts\python.exe tools/slice_pe.py "E:\skyr\TESV.exe" `
  E:\Skyrim_N3DS_build\analysis\tesv\functions.json --root entry `
  --max-functions 40000 --max-insns 4000000 `
  --out E:\Skyrim_N3DS_build\analysis\slice_entry --emit

# Real PE map + IAT order with the current shims (no guest code executed)
.venv\Scripts\python.exe tools/run_host_tests.ps1 -Only tesv_probe `
  -OutDir E:\Skyrim_N3DS_build\host
```

### Static import / IAT coverage report

`tools/iat_report.py` decodes the PE import directory with the standard library
only (no `pefile`, no guest execution) and lists every function with its IAT
RVA and VA (`image_base + RVA`). It compares each name against
`source/win32_*.c` binding tables (`X("dll","name",...)`, `Import(...)`,
`C(...)`/`K(...)` bodies, `{"dll","name",fn}` tables and stringified
`DEF(Name)` tables) and against `source/d3dx_*`. Classes: **bound** (explicit
binding/export table), **stub** (name only mentioned), **missing** (no mention).
Ordinals are shown as `#N` and are checked against DLL-specific ordinal
comments/cases. The nine D3DX math exports are bound by the pilot hotpatch
table instead, so this narrower source scan reports them as missing.

```powershell
python tools/iat_report.py "E:\skyr\TESV.exe"
python tools/iat_report.py --missing --strict   # exit 1 if any missing
python tools/iat_report.py --json               # full machine-readable report
```

At `84b93da` the TESV.exe snapshot has 266 imports: 200 bound, 26 stub,
40 missing (mostly WSOCK32 ordinals). `--strict` is a coverage tripwire, not
a claim that an unbound import faults at runtime.

`slice_functions.json` can be lifted with `staged/lift.py`; the report contains
projected ARM size, import call sites and dynamic indirect sites. Treat the
projection as an estimate until a 20вЂ“50 function sample is lifted and measured.

Keep all intermediate outputs (`functions.json`, `gen/`, host build dirs) on a
host disk (`C:`/`E:`). `F:` is the console SD card, may be removed at any time,
and must only hold final `.3dsx`/CIA files and game inputs.

`slice_pe.py` now locally decodes direct targets missing from the discovery
manifest (recursive descent, padding stop, jump-table heuristic) and supports
`--extra-root-file` (one hex address per line). The automated fault-driven loop:

```powershell
powershell -File tools/grow_tesv_slice.ps1 -StartFunctions 500 -StepFunctions 400 `
  -StartInsns 150000 -StepInsns 100000 -MaxIterations 10 `
  -WorkRoot E:\Skyrim_N3DS_build\analysis\growth
```

It writes `growth_journal.json` (fault address/reason per iteration, roots,
EXE/functions SHA256) and exits 2 when it needs an import or hits a rejected/
repeated fault, 1 on infrastructure failure.

### Hybrid AOT + IR-container growth

`tools/grow_hybrid_slice.py` is the fault-driven loop for the current hybrid
build. It checks each root against the actual `tesv.irc` index. A root with no
executable container record is passed to `ir_select.py --force-aot`; merely
adding it as an `--extra-root` only makes the address IR-eligible and does not
create the missing container record. Roots with valid records stay on the IR
tier. The runner uses `fast_slice.ps1` so auxiliary guest threads cannot turn a
first fault into a 15-minute batch timeout. `-Reslice` now calls the host runner
with `-BuildOnly`, so there is no second, unprobed guest smoke before the actual
watchdog run.

```powershell
.venv\Scripts\python.exe tools\grow_hybrid_slice.py --name aot3 `
  --start-iteration 27 --iterations 6 `
  --state C:\SkyrimN3DS_build\hybrid_growth\growth_state.json
```

The loop enables the documented measurement-only renderer probes, writes
`<log-root>\aot\iterNN\` logs and updates the state/journal after every
iteration. It stops explicitly on a repeated root, a non-growth fault, a guest
exit, or a lift/selection failure. It does not claim a frame or shippable
capability support.

Bounded TESV execution (diagnostic):

```powershell
python staged/lift.py "E:\skyr\TESV.exe" <slice>/slice_functions.json <gen> tesv 400000
python tools/instrument_generated.py <gen>
powershell -File tools/build.ps1 -Mode tesv -TesvGen <gen>
powershell -File tools/run_host_tests.ps1 -Only tesv_slice -TesvSliceGen <gen>
powershell -File tools/run_azahar.ps1 -ThreeDsx dist\Skyrim_N3DS_tesv\Skyrim_N3DS_tesv.3dsx `
  -Name tesv_slice -AllowFaultReport
```

The app prints/records `first fault: Guest fault at <addr>: <reason>`. Unlifted
addresses are grown via `--extra-root`; unknown imports must be implemented (or
left to trap). This is a diagnostic, never a PASS.

CIA packaging (178 MiB / 804 MHz / L2, local build only):

```powershell
powershell -File tools/build_cia.ps1 `
  -Elf dist\Skyrim_N3DS_tesv\Skyrim_N3DS_tesv.elf
# -> build_cia\Skyrim_N3DS_tesv.cia + cia_manifest.json
```

Install via Azahar GUI (File в†’ Install CIA). `azahar -i <cia>` exists but did
not complete unattended in this environment. After launch, verify
`osGetMemRegionSize(MEMREGION_APPLICATION)` before trusting a 178 MiB budget.

## 6. Reproduce the 2026-11-24 deep-slice result

```powershell
# 1. Current startup slice with every verified table root found so far
.venv\Scripts\python.exe tools/slice_pe.py "E:\skyr\TESV.exe" `
  E:\Skyrim_N3DS_build\analysis\tesv\functions.json --root entry `
  --max-functions 32000 --max-insns 5000000 `
  --extra-root-file E:\Skyrim_N3DS_build\analysis\growth_roots14_all.txt `
  --allow-open --emit --out E:\Skyrim_N3DS_build\analysis\repro_slice

# 2. Lift + instrument (global-register codegen is the default)
.venv\Scripts\python.exe staged/lift.py "E:\skyr\TESV.exe" `
  E:\Skyrim_N3DS_build\analysis\repro_slice\slice_functions.json `
  E:\Skyrim_N3DS_build\analysis\repro_gen tesv 400000
.venv\Scripts\python.exe tools/instrument_generated.py E:\Skyrim_N3DS_build\analysis\repro_gen --profile

# 3. Host run with the memory probe (measurement only)
powershell -File tools/run_tesv_probe.ps1 `
  -TesvGen E:\Skyrim_N3DS_build\analysis\repro_gen -BudgetMB 160

# For an isolated ARM/Azahar run that does not require holding X:
powershell -File tools/build.ps1 -Mode tesv `
  -TesvGen E:\Skyrim_N3DS_build\irfull\gen -Isolated irprobe -ForceMemProbe

# 4. ARM build + CIA (isolated so it cannot clobber another agent's artifact)
powershell -File tools/build.ps1 -Mode tesv -TesvGen E:\Skyrim_N3DS_build\analysis\repro_gen -Isolated repro
# If a long generated-code compile times out, resume the same isolated objects:
powershell -File tools/build.ps1 -Mode tesv -TesvGen E:\Skyrim_N3DS_build\analysis\repro_gen -Isolated repro -NoClean
powershell -File tools/build_cia.ps1 -Elf Skyrim_N3DS_tesv_repro.elf
```

Expected at this checkpoint: the guest passes the allocator's legal re-commit
path. Lazy VA reports about 590 MiB reserved, 95 MiB commit promise and only
68вЂ“3,608 KiB physically backed across host startup stages. The stable hardware
slice growth13/gen01 is at `0x00403780`; supervised growth26 is running from
`0x00a94b10` with 11,827 verified roots, 42k+ functions, 8 parallel lift workers, 6-way clang
and a 25M-step diagnostic budget. This is a diagnostic
checkpoint, not a successful game launch.

### Hardware CIA recipe (local, not distributable)

```powershell
# build a deep-slice CIA (178 MB extheader, 804 MHz, L2)
powershell -File tools/build.ps1 -Mode tesv -TesvGen <gen> -Isolated deep
powershell -File tools/build_cia.ps1 -Elf Skyrim_N3DS_tesv_deep.elf
```

If a large CIA crashes in system `loader` before main (process `loader`, PC in
`0x1400xxxx`, undefined instruction), build a no-compression control by copying
`tools/cia/template.rsf`, changing `EnableCompress` to `false`, and passing that
RSF to `build_cia.ps1 -Rsf`. This tests the compressed-ExeFS hypothesis without
changing the ELF. A small hybrid CIA is the preferred fallback.

For the next slice, build/package the physical hybrid in one reproducible step:

```powershell
powershell -File tools/build_hw_hybrid.ps1 `
  -Functions <slice_functions.json> `
  -OutRoot E:\Skyrim_N3DS_build\hw_next `
  -Isolated hwnext -RunAzahar -AzaharTimeoutSec 300 `
  -CiaOut F:\cias\Skyrim_N3DS_tesv_hwnext.cia -CopyToCard
```

The script performs ranked AOT selection, emits/validates the exact IR table,
lifts only AOT functions, builds with `-ForceMemProbe`, optionally runs Azahar,
packages the CIA, verifies hashes and writes `hw_manifest.json`. Regenerate the
forced-AOT list with `tools/ir_measure.py --fail-list` for each new slice and
exclude proven false roots before passing `-ForceAot`.

Install the CIA with FBI/GodMode9, put `TESV.exe`, `d3dx9_42.dll`, `binkw32.dll`,
`X3DAudio1_7.dll`, `steam_api.dll`, `Skyrim_default.ini`, the two profile INIs
(400Г—240), and the base `Data\` ESM/BSA resources under `sdmc:/Skyrim/`. The card
copy includes hash manifests (`INPUT_SHA256.txt`, `DATA_SHA256.txt`) and
`README_N3DS_TEST.txt`. On start, **hold X** to run with the memory
probe (measurement only); the SD log `sdmc:/Skyrim_N3DS_tesv.log` then contains
the fault, the trap list, the executed-function count and the `[mem]` report.

Expect at this checkpoint: without X the game refuses at the 512 MiB
minimum-config check; with X it creates four lazy VA arenas (about 590 MiB
reserved / 95 MiB commit promise) and physically backs only the pages touched so
far. The 3DS implementation uses non-contiguous page backing because
`MEMOP_RESERVE` is unavailable. The next failure should be the same diagnosed
guest frontier as the host, not an allocator-capacity failure.

Hardware acceptance evidence for this checkpoint (record, do not assume):

1. CIA/RSF reports `SystemModeExt: 178MB`, 804 MHz and L2 enabled.
2. Runtime reports `App memory region: 178 MiB` (not the 96 MiB `.3dsx` value).
3. With X held, startup prints the same `[mem] va reserved/committed/backed`
   classes as the host and reaches the same guest fault address/reason.
4. Without X, the minimum-configuration refusal remains explicit; the 512 MiB
   probe is never used as a shippable capability claim.
5. No `svcBreak` before `main`, no corrupt-texture/VA fault, and no SD-card build
   intermediates. Only the final local CIA and owner-provided game inputs belong
   on the card.

Azahar CIA execution is useful evidence for packaging and the 178 MiB mode, but
it is **not** a physical New 3DS measurement. A hardware run must include the
console model/system version and the archived SD log.

Validate the copied log on the host:

```powershell
.venv\Scripts\python.exe tools\check_hw_log.py <log> --expected-fault 00b2a970 --require-ir
# hwhybridprobe: --expected-fault 00403780 --require-ir
# hwtest: --expected-fault 00403780 (without --require-ir)
```

Physical `hwhybridprobe` passed this check on New 3DS: 178 MiB region, guest
35,653,056 B, fault `0x00403780`, IR cache 956 blocks / 23,193 hits, no
`svcBreak`. The SD log is `sdmc:/Skyrim_N3DS_tesv.log`; the profile is
`sdmc:/Skyrim_N3DS_tesv_prof.csv`.

### Rendering-cleanup pointer guard (measurement only)

`TESV_CLEANUP_PTR_GUARD=1` byte-verifies the release call at `0xa5ce4e` and
redirects it to a host guard. A mapped pointer executes the original
`0x9241a0`; an unmapped pointer is skipped with a logged diagnostic. This leaks
the skipped references and is **not shippable**; it exists to expose the next
startup frontier after renderer-state corruption.

### Force the WinMain menu branch (measurement only)

`TESV_FORCE_MENU=1` verifies the bytes at `0x0069ddf9` (`74 59`, the `je` to
the load path) and replaces them with `90 90`, so the patched WinMain falls
through to `0x69de08 push 1; call 0x876f60` вЂ” the same call a normal
"no startup save" launch makes. The host and device log
`[force-menu] MEASUREMENT ONLY: NOP je ...`. This is not shippable; it exists
to measure the menu branch while the startup data corruption is unfixed.

`TESV_NATIVE_REG_GUARD=1` redirects the `0xc5db43` assignment inside the native
registry binder `0xc5daa0` to a guard that skips a source array pointer that is
not mapped (`[native-reg] ... skip unmapped element`). It hides one corrupt
registry entry; the binder's destructor path is still unguarded.

### Timeslice preemption on top of block-boundary yields

Windows preempts a guest thread on a ~15 ms slice; yielding at every IR block
is much finer and breaks guest code that updates shared state non-atomically
between preemption points. `N3DS_SLICE_MS=N` (0 = old every-block behaviour)
limits the block-boundary switch to one per N milliseconds; blocking calls and
`Sleep` deadlines still switch immediately. Measured effect on the current TESV
frontier: none (the corruption is data, not preemption), but use it when a
timing hypothesis is being tested.

### Fault-time arbitrary memory dump

With `TESV_FAULT_REGS=1`, set `N3DS_DUMP_ADDR=0xADDRESS` to print 16 dwords
from that guest address in the fault diagnostic. The read is safe and reports
`unreadable` instead of introducing a second fault.

### Timed waits are timers, not idle-only events

`Sleep`/`WaitForSingleObject(ms)` deadlines must expire even while another guest
thread is runnable; Windows timers do not care about the run queue. The
scheduler previously serviced deadlines only when `pick_ready()` returned
nothing, so a spinning render thread starved a `Sleep(1)` streamer poller and the
hang dump showed `timed=1 deadline=вЂ¦ left=-15994` for a thread that should have
woken 16 s earlier. `win32_thread_yield()` now calls `wake_expired_timers()`
(counter-guarded, so idle runs pay nothing) before it picks the next thread. If
a hang dump ever reports a negative `left=`, that invariant is broken again.

### Runtime-IR entry trace

`N3DS_IR_TRACE` accepts comma/space-separated exact function addresses for the
runtime slice-IR executor (`N3DS_IR_TRACE_LIMIT`, default 64, maximum 4096).
Each matching function entry prints registers, the return address/first stack
argument, and two safe pointer levels (`arg1` and `base0`). This complements
`N3DS_IRC_TRACE`, which only sees functions executed by the IR container.
`N3DS_CALL_TRACE` hooks the common `n3ds_rt_dispatch` path and therefore sees
AOT, runtime-IR, container and indirect-call dispatch. It uses the same
address-list/limit format and prints the caller plus two safe pointer levels.

Both print `readable=argN/baseN` for the two speculative pointer levels.

### Diagnostics observe; they never fault

A trace must not turn a wrong guess about guest data into a runtime fault. The
first argument of a traced call is frequently *not* an object pointer (a
`char*` name, a Win32 handle, a packed string), so `call_trace_enter()` and
`ir_entry_trace_enter()` read the two optional levels through
`n3ds_lift_peek()`: it requires the range to be already mapped
(`guest_range_mapped()`), never commits a page just to look at it, and returns
NULL instead of entering the fault path. The same rule now covers
`N3DS_INDIRECT_TRACE` (the target bytes/thunk slot) and
`N3DS_UNKNOWN_TRACE` (the target bytes).

Measured failure this replaced (2026-11-29): the engine reached
`CreateMovie` `0xa60c80 -> 0xa60c10` with the literal `"LoadingMenu"` and the
trace printed `[call-trace] target=00a60c80` fine, then ended the run with

```
[guest] unmapped addr=64616f4c bytes=16 last_call=00a60c80 irc_fn=00f8c430 irc_block=00f8c46d ir_ip=00a60c80
Guest fault at 64616f4c: unmapped guest memory
```

`0x64616f4c` is just the four ASCII bytes `"Load"`: the trace treated the
`char*` argument as an object pointer, read its first dword and then followed
that dword as a second pointer. The dump looked like a fault inside the
`BSFixedString`/vector helper `0xf8c430` because `irc_fn`/`irc_block` still held
the previous container block (the trace runs before `irc_run()` stores the new
ones), and `esp` pointed at the return address of the caller. The earlier
`00000510` fault was the same class with a handle.

Recognising the class from a dump: access size `bytes=16` (the trace's probe
size, not the guest instruction), a fault address that reads as four printable
characters, the faulting block not containing any 16-byte SSE store, and
`esp`/`[esp]` still at the callee entry (`ret` into the caller's `call`).
`tests/tesv_fault_regs_smoke.c` now reproduces the exact shape (a traced call
with `"LoadingMenu"` as `arg0`, and a second call with an unmapped argument) and
asserts the traced function still runs with no fault and `readable=arg1/base0`
resp. `readable=arg0/base0`.

### Optional guest-memory watchpoint

Set `N3DS_WATCH_ADDR` to a guest address and optionally `N3DS_WATCH_VALUE` to a
specific 32-bit value. `N3DS_WATCH_VERBOSE=1` prints every observed change
instead of only the first 16/target hit; `N3DS_WATCH_PC_MIN/MAX` bound that
verbose output to a guest PC range. The watch is disabled unless the address is
set. It keeps
a bounded 128-record ring with guest block PC, cooperative thread id, old/new
value, source path and the containing guest region/slab boundaries.

Diagnostic generated slices should be instrumented with
`tools/instrument_generated.py` (PC-aware block ticks) and built with
`N3DS_WATCH_STORE_CHECKS=1`. Synthetic `L_dispatch` labels have no guest PC and
are left unguarded; any other non-hex label fails explicitly. That enables
checks after AOT `TS8/TS16/TS32` stores, overlapping `rep movsd`, atomic
read-modify-write, IR integer/SSE stores and IR x87 `fst*`/`fist*` stores. Win32
`memcpy`/`memset`/Interlocked shims and CRT heap realloc are checked in all
builds; generated AOT `MF32`/`MF64` stores are checked when the diagnostic
instrumenter sees them. Internal host-side copies that bypass these helpers
remain outside this watchpoint; an inactive watch returns immediately.

```powershell
$env:N3DS_WATCH_ADDR = '0x30000d18'
$env:N3DS_WATCH_VALUE = '0x30000c90'
$env:N3DS_WATCH_STORE_CHECKS = '1'
```

The first matching record is printed immediately; the ring is printed when it
fills or the guest memory is destroyed. Addresses are placement-specific: if the
heap layout changes, re-arm with the newly measured object/field addresses.
PC-instrumented slices also print the last 64 visited block addresses for the
thread that exhausts the step budget.

### Thread TLS is initialised from the pristine template

Windows starts every new thread with the module's **initial** `.tls` image, not
with the creating thread's live TLS values. `win32_thread_init()` snapshots the
TLS block right after `guest_process_init()` wrote the raw image, and
`build_thread_memory()` copies that template. Copying the live block (the old
behaviour) leaked TESV's per-thread heap object: `TLS+0x480` is a small-block
pool and `TLS+0x4a0` points at it, so a new thread inherited a pointer to the
main thread's pool and both allocated from one unsynchronised `current` word.
Measured result: a pool whose `limit-base` was 0x5448ab48 (1.4 GiB) and a first
fault at 0x6957dcac, outside every VirtualAlloc reservation, with the fault
point moving between 35 MiB and 65 MiB across identical runs.

`N3DS_TLS_TRACE=1` prints the template size/address and the `+0x4a0` value at
init; it must be 0. `tests/win32_thread_smoke.c` asserts that a created thread
sees the template value (0x11111111) and not the main thread's live replacement
(0x22222222).

### Discovery gap entries (tail-call targets)

MSVC emits tail calls as `jmp rel32`. The function discovery attributes the
target block to the jumping function and does not always add it as a separate
entry, so a `jmp 0xa7dce0` from `0xff85f5`/`0xffab45` produced
`Guest fault at 00a7dce0: unknown function/import` even though the bytes decode
fine. `n3ds_ir_end()` now falls back to "the next known entry is the extent"
for an exact-entry miss inside the image when the gap is at most
`N3DS_IR_GAP_MAX` bytes (default 64 KiB, 0 disables). The block is still decoded
from the guest's real bytes by the normal decoder; an undecodable gap keeps its
named diagnostic. `N3DS_IR_GAP_TRACE=1` prints each newly used gap entry, and
the run summary reports `gap_entries=N` so a run never silently relies on the
fallback.

### A gap extent must not outrank a complete container record

The tail-call gap fallback makes an address that is *not* in the slice table
look like code, with the next table entry as its extent. That is a guess, and it
must not win over a predecoded container record. Measured 2026-11-29 15:00:

```
[ir] decode boundary: block=00646153 end=00646153 pos=00646153 ...
Guest fault at 00646153: IR: block runs past function end at 00646153
```

`0x646130` is a real function (discovery blocks to `0x6461b3`; container index
`00646130,006461b3,520,9,53,0,9`), but the generated slice table contains only a
bogus in-function root `{0x646153,0x6461b3}`. The gap guess gave the function
the extent `0x646153`, so its own `jmp` target was "past the end". Dispatch now
asks `n3ds_ir_has_exact()`: an exact slice entry (and a container pre-entry
record) keeps its previous priority, a gap-only address tries the container
first, and only if the container has no record does the slice tier run the
guess. `tests/ir_gap_dispatch.c` pins the case: the decoy table entry is inside
the body, the container record covers it, and the slice decoder must run zero
blocks.

The decode refusal now prints `block=` (block start), `end=` (the extent the
executor used) and `pos=` (the refused address) plus the live registers, so a
truncated extent is visible in one line instead of needing a rerun guess.

### Texture binds: name the resource, then publish on demand

`N3DS_TEX_BIND_TRACE=1` prints the first 32 rejected `SetTexture` calls with
the resource state (handle, size, format, levels, pool, usage, native,
level-0 uploaded, pending, cpu_only, gpu_only, texcache guest/gpu, `scene=`)
and the engine return address.  This is what turned "texture native is missing
or not uploaded" (85,156 lines, four per frame) into an actionable statement:
the engine created MANAGED textures and bound them without ever filling them.

The bind rule now matches D3D9: a MANAGED/DYNAMIC texture is sampleable at any
time, so an unpublished CPU store is uploaded on first bind (outside a frame)
and at `BeginScene` (before the backend frame, where citro3d accepts uploads).
SYSTEMMEM is refused with its own diagnosis because D3D9 forbids sampling it.
If a bind still fails, the trace line says which of those rules applied.

### Dispatch misses name the bound table, not just the address

`N3DS_UNKNOWN_TRACE=1` prints a `[dispatch-miss]` block when no tier accepts a
target: the `memory`/`modules` pointers, `module_count`, the AOT lookup result,
`n3ds_ir_has()`, and every bound module's first/last address. This is how a
build that silently picked `live_arm_check2\gen` (a one-entry `tesv_table.c`
with only the image entry `0xf568a1`) was told apart from the 18-entry
`gen_aot328_floatwatch` table: the miss showed `tesv: count=1` even though the
generated AOT file contained `f_9A4AF0`. Always pass `-Gen` explicitly when
comparing against an archived frontier.

Semaphore over-posts are still refused with `ERROR_TOO_MANY_POSTS`, and now
also log `[sync] release h=... REFUSED count=... max=... caller=...` so a
release the engine expected to succeed is visible instead of silent (the
count/behaviour is unchanged).

## 7. Guest vs ARM address spaces

- ARM PC/LR/SP: the real `.3dsx` execution in Azahar/3DS, symbolized by
  `Skyrim_N3DS*.elf` and the linker map.
- Guest EIP/ESP/EAX: x86 state inside the recompiled runtime. Symbols are
  `f_XXXXXXXX` (guest virtual address, e.g. `f_802FA80` for the multiply body).
- The `.3dsx` may relocate sections; verify load addresses before trusting
  cross-references between an ELF symbol and a runtime PC.

Azahar GDB stub is available in settings (`Debugging_UseGdbstub`,
port 24689 default) but was **not enabled or validated** in this session.
Do not expose it beyond loopback. If stepping misbehaves, retry with CPU JIT
disabled. Without a stub, use `arm-none-eabi-addr2line`/`nm` with the archived
ELF and the runtime's own fault reports.

## 8. Pilot generation diagnostics

```powershell
.venv\Scripts\python.exe tools/prepare_pilot.py `
  "C:\Windows\SysWOW64\D3DX9_42.dll" staged pilot_out_new
```

- Candidates: Transpose, Scaling, Translation, Multiply, MultiplyTranspose,
  Vec3TransformCoord, Vec3TransformNormal, Vec3Normalize, MatrixInverse,
  PlaneNormalize, PlaneTransform (see `--help`).
- Rejections per export in `pilot_out_new/rejections.json`, detailed lifter
  output in `<export>/lift.log`, manifest in `<export>/gen/pilot_manifest.json`.
- D3DX9_42 exports are MSVC lazy-ILT thunks. The tool verifies the exact layout
  (`FF 25 slot` + `CC*5`, guard wrapper, one-time initializer call) and resolves
  the real body from the initializer's copied table. It falls back to
  `export+0xB` only when that address is a real body, not another wrapper. If a
  DLL does not match, generation fails with a specific message instead of
  guessing. The current generated table is in `docs/D3DX_PILOT_TABLE.md`.
- A bypassed initializer is always printed and stored in the log/manifest.
  Never remove that note to make a run look cleaner.

## 9. Preparing a separate worktree for builds

Large generated inputs are not committed: a fresh worktree is missing
`staged`, `pilot_out_mult` and `.venv`. A build there can then fail with a
**false** guest fault at `0x802fa80` (missing staging/pilot code), not a real
CPU/lifter bug. Link them from the main tree before building:

```powershell
# From the worktree (defaults: -Worktree = current dir,
# -Main = C:\Users\vasya\Documents\Skyrim_N3DS)
powershell -ExecutionPolicy Bypass -File tools\prepare_worktree.ps1

# Explicit paths
powershell -File tools\prepare_worktree.ps1 `
  -Worktree C:\Users\vasya\Documents\Skyrim_N3DS_wt\wt-prep `
  -Main C:\Users\vasya\Documents\Skyrim_N3DS
```

The script creates junctions (falls back to a copy if a junction fails) only
when the target is absent, then checks and reports `staged\fpu.c`,
`pilot_out_mult\D3DXMatrixMultiply\gen` and `.venv\Scripts\python.exe`.
Exit code is `0` when all three are present, `1` when an input is missing
(warning), `2` for a bad path. Re-running is safe: existing directories and
junctions pointing elsewhere are left untouched. It never edits source,
tests, `.git`, DevCaps or `F:`.

```powershell
# Remove only the junctions this tool created; real directories are kept.
powershell -File tools\prepare_worktree.ps1 -Worktree <wt> -Clean
```

`-Clean` verifies the reparse point and its recorded target, then deletes the
junction itself non-recursively (it does not follow the link into the main
tree). Copies are never removed automatically. The creation record lives in
`%TEMP%\prepare_worktree_state\`, not in the repo. Git lists junctions as
untracked symlinks because the ignore rules for these directories have a
trailing slash; run `-Clean` before committing, and do not stage them.

## 10. Fast iteration on long engine runs

A deep slice run needs 10-20 minutes to reach the interesting events (first
`BeginScene`, first texture publication, first draw, guest fault), and most of
the wall clock goes to a repeating boot loop. Two knobs shorten the loop
without changing what the engine sees.

### 10.1 `tools/run_tesv_slice.ps1` - stop on the first marker

```powershell
# defaults: stop on a draw/fault/decode boundary or the hang dump
powershell -File tools\run_tesv_slice.ps1 `
  -RunDir C:\SkyrimN3DS_build\host_vblock\run_tesv_slice_6560 -Name draw

# one short diagnostic window instead of a 20-minute run
$env:TESV_DUMP_AFTER_MS='90000'
powershell -File tools\run_tesv_slice.ps1 -RunDir $r -Name dump -MaxSec 150 `
  -StopAfter '\[hang\]|Guest fault'

# several configurations in parallel (one process each, separate logs)
powershell -File tools\run_tesv_slice.ps1 -RunDir $r -Name a -SetEnv TESV_D3D9_SM3_GATE_PROBE=0
powershell -File tools\run_tesv_slice.ps1 -RunDir $r -Name b -SetEnv TESV_D3D9_SM3_GATE_PROBE=1
```

It redirects stdout/stderr natively (`Start-Process -RedirectStandardOutput`),
so PowerShell never parses the log through a pipeline, and it kills the guest
as soon as `-StopAfter` appears (plus `-GraceMs`). Stop markers are
case-sensitive: a case-insensitive `hang` matches `caps unchanged` in the
`sm3-probe` line and stops the run after two seconds.

Parallel configurations are the main lever on the 8-thread host: each slice is
one thread, so 3-4 concurrent runs plus one agent and one build still fit.
Give every run its own `-Name` (the logs are `Name_HHMMSS.{out,err}.log` in the
run directory) and never point two processes at the same working directory
state files.

### 10.2 `N3DS_D3D9_QUIET=K` - collapse repeated refusals

The boot loop calls the same refused methods ~10^5 times each
(`Clear` rectangle, non-full `SetViewport`, unimplemented
`SetTextureStageState` types), which produced multi-hundred-megabyte logs and
made an idle spinning engine look like a running one.

`N3DS_D3D9_QUIET=K` makes `d3d_log()` (source/d3d9_com.c) print the first `K`
occurrences of each distinct `method/reason` pair verbatim, then a single
`(further identical messages suppressed)` notice, then one summary line per
100,000 suppressed repeats (`quiet: N repeated diagnostics suppressed, M
distinct; last=<method>: <reason>`). Unset or `0` keeps the historical full log;
the COM-visible diagnostic string (`d9_com_last_diagnostic`) and every return
value are unchanged, so tests are unaffected.

Refusal text carries the refused values (`SetViewport` prints the requested
viewport, `SetTextureStageState` prints stage/type/value), so a quiet log still
says what the engine asked for; each distinct value is its own dedup key. A
core diagnosis that already begins with the method name is not prefixed twice.

Use it to measure *progress* (what the engine is doing now), not *load*
(how many times it was refused). For counts, run once with `-QuietLog 0` or
read the summary lines.

### 10.3 What does not help

`N3DS_VCLOCK_BLOCKS` only changes the guest clock per IR block: the loop is
blocked on guest-side waits, not on the clock, and raising it 10x gave ~1.4x.
Long runs are also not shortened by raising the step budget; the budget is not
the limiter - the marker/timeout is.

