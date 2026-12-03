# Agent working rules

## Parallelism and throughput

- This workstation (measured 2026-12-03 via `Win32_ComputerSystem`/
  `Win32_Processor`/`Win32_VideoController`/`Win32_LogicalDisk`) is a
  **Lenovo 81Y4 laptop (IdeaPad Gaming 3 15IMH05): Intel Core i5-10300H,
  4 cores / 8 logical CPUs, 2.5 GHz base, 15.9 GiB RAM** (2x8 GB DDR4-2933),
  **NVIDIA GeForce GTX 1650 Ti 4 GB** + Intel UHD iGPU, Windows 11 build
  26300.9974. The 2026-11-30 AMD Ryzen 7 7700 / 31.1 GiB / RX 7900 XTX notes
  describe a different machine; measurements taken there keep that attribution.
  Every new subagent task must explicitly optimise independent work for up to
  8 threads and report wall time, not just CPU time.
- Prefer process-level parallelism for independent files/functions:
  - host C compilation: `HOST_CLANG_JOBS=4` (8 logical CPUs; leaves threads for a concurrent host run and the agents); `8` only for a pure compile, `2` if several engine slices run at once;
  - future lift/instrument/slice shards: parallel processes with deterministic
    file partitioning and byte-identical output;
  - independent benchmarks/tests may run concurrently when they use distinct
    work dirs and bounded memory.
- Do not spawn more workers than logical CPUs. Large generated C files can use
  ~1вЂ“2 GiB each; keep total compile concurrency bounded and monitor memory.
- Measure before/after wall time for any throughput change. A single-core
  process on an 8-thread host is a bug in the harness, not a CPU shortage.
- Host disks (2026-12-03): this laptop has a **single `C:` volume**, 446 GB
  total (165 GB free). There is no `D:`, `E:` or `F:` drive. The build tree is
  `C:\SkyrimN3DS_build` (`harness_skyrim`, `live_arm_check2\gen`,
  `ir_container\tesv.irc`), the decrypted exe is `C:\skyr\TESV.exe`. Keep
  generated output on `C:` but prune it; the volume has run low before.

## Execution safety

- Do not stop or modify a live growth/build/supervisor run to apply an
  optimisation. Prepare changes in new files or isolated dirs, test them, then
  land at a safe stage boundary.
- All ARM builds use `tools/build.ps1 -Isolated <name>`; never overwrite shared
  artifacts.
- Intermediates stay on `C:`. The console SD card gets only final diagnostic
  `.3dsx`/CIA files and owner-provided game inputs. This host has no card drive
  and no `F:` drive (`C:` is the only volume); Azahar's virtual SD is
  `%APPDATA%\Azahar\sdmc`. Never read or write a physical card through the host
  filesystem.
- Subagents run on `opencode-go/deepseek-v4.1-flash` unless the user explicitly
  requests another model.

## Honesty rules

- Unknown functions/imports, unsupported IR opcodes, shader features and memory
  states must fail explicitly with a named diagnostic.
- Never claim a frame, hardware run, parity result, compression ratio or speedup
  that was not measured and archived.
- Distinguish host, Azahar and physical New 3DS evidence.
