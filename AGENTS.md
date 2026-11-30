# Agent working rules

## Parallelism and throughput

- This workstation (measured 2026-11-30 via `Win32_ComputerSystem`/`Win32_Processor`)
  is an **AMD Ryzen 7 7700: 8 cores / 16 logical CPUs, 31.1 GiB RAM** (2x16 GB
  DDR5-6000), **AMD Radeon RX 7900 XTX** + iGPU, MSI B650M GAMING PLUS WIFI
  (MS-7E24), Windows 11 build 26200. Every new subagent task must explicitly
  optimise independent work for up to 16 threads and report wall time, not just
  CPU time. (The 2026-11-29 notes describing an Intel i5-10300H / 8 threads were
  taken on a different host; this Ryzen box is the current one.)
- Prefer process-level parallelism for independent files/functions:
  - host C compilation: `HOST_CLANG_JOBS=8` (leaves threads for a concurrent host run and the agents; `4` if several engine slices run at once);
  - future lift/instrument/slice shards: parallel processes with deterministic
    file partitioning and byte-identical output;
  - independent benchmarks/tests may run concurrently when they use distinct
    work dirs and bounded memory.
- Do not spawn more workers than logical CPUs. Large generated C files can use
  ~1вЂ“2 GiB each; keep total compile concurrency bounded and monitor memory.
- Measure before/after wall time for any throughput change. A single-core
  process on a 16-thread host is a bug in the harness, not a CPU shortage.
- Host disks (2026-11-30): `C:` 893 GB (18 GB free), `D:` 447 GB (348 GB free),
  `E:` 953 GB (47 GB free). Prefer `D:`/`E:` for generated output; `C:` is the
  system/install disk and has repeatedly run out of space.

## Execution safety

- Do not stop or modify a live growth/build/supervisor run to apply an
  optimisation. Prepare changes in new files or isolated dirs, test them, then
  land at a safe stage boundary.
- All ARM builds use `tools/build.ps1 -Isolated <name>`; never overwrite shared
  artifacts.
- Intermediates stay on `C:`/`D:`/`E:`. The console SD card gets only final
  diagnostic `.3dsx`/CIA files and owner-provided game inputs. This host has no
  `F:` drive (disks are `C:`, `D:`, `E:`); Azahar's virtual SD is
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
