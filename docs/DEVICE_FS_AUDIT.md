# Device filesystem frontier audit — `NullStream`

Date: 2026-11-29  
Scope: static guest disassembly, existing host/device log evidence, and the
host file shims. No engine, ARM build, Azahar, or device run was performed.

## 1. Finding in one paragraph

The device log does **not** prove that `GetFileAttributesExA` returned, nor that
the guest stalled in the `NullStream` caller. In
`source/win32_shims.c:2163-2166`, `[attr] stat rc=-1 errno=2` is printed
**before** the lazy BSA overlay is initialized and searched. The first missing
`Data\NullStream` therefore enters `ov_ensure()` and `ov_stat()` after the last
device line. Those routines open/parse the configured BSA indexes from SD; this
is the leading explanation for a device-only stop at exactly that line. It is a
hypothesis, not yet a measured root cause.

Thread 8's wait on `h=504` is not the blocker: the host shows the same wait while
main thread 1 continues through the probe, Steam init, and `Plugins.txt`. The
expected `h=504` signaler is `0xa59840`, not a file-layer producer.

A separate, host-provable errno-lifetime bug was found and fixed: lazy BSA
lookup overwrote the `stat()` errno before a missing attribute was reported, so
the first miss returned `ERROR_GEN_FAILURE (31)` instead of
`ERROR_FILE_NOT_FOUND (2)`. The regression test fails before the fix and passes
after it. This does not explain the device stop because the guest helper at
`0xa47f20` tests only the Boolean result and never reads `GetLastError()`.

## 2. Evidence and provenance

### 2.1 Device evidence available to this audit

The `D:` drive is not mounted in this subagent environment. The following device
lines and the `_mem.log` endpoint are therefore the coordinator-supplied measured
facts; they were not independently re-read here.

`D:\Skyrim_N3DS_stderr.log` (56 lines) ends with:

```text
[attr] guest='sdmc:/Skyrim\DATA\NullStream' host='sdmc:/Skyrim/DATA/NullStream'
[attr] stat rc=-1 errno=2
```

There is no following `[attr]`, `[mem] VirtualAlloc commit: 4104 KiB`,
`[sync] sem create h=506`, `[steam]`, `[file] ...Plugins.txt`, or runtime
`[d3d9]` line. The supplied `_mem.log` ends at `tag=init`, guest used about
3.06 MiB. That is no later memory sample, not evidence of an allocation failure.

### 2.2 Current host log

Measured directly from
`C:\SkyrimN3DS_build\host_draw3\run_tesv_slice_7436\a8_193106.err.log`:

* File size at audit time: 1,024,550 bytes. The first `NullStream` byte is at
  zero-based offset 7157, matching the coordinator's ~7157 measurement.
* Lines 42-46:

```text
[sync] create h=504 kind=2 name="-" obj=00007FF70DED5BD0 thread=1
[sync] sem create h=504 caller=00a5b071 thread=1
[sync] block thread=8 n=1 all=0 ms=4294967295 caller=00a5ac42 h=504(sem)
```

* Lines 49-62 contain two misses, not one:

```text
[attr] guest='C:\Skyrim\DATA\NullStream' host='C:\SkyrimN3DS_build\harness_skyrim/DATA/NullStream'
[attr] stat rc=-1 errno=2
[attr] guest='C:\Skyrim\NullStream' host='C:\SkyrimN3DS_build\harness_skyrim/NullStream'
[attr] stat rc=-1 errno=2
```

* Lines 63-68 then continue:

```text
[mem] VirtualAlloc commit: 4104 KiB promise at 4031e000 (backing lazy)
[sync] create h=506 kind=2 name="-" obj=00007FF70DED5C80 thread=1
[sync] sem create h=506 caller=0075d046 thread=1
[steam] offline: no Steam client (SteamAPI_Init failed)
[file] A LocalAppData\Skyrim\.\Plugins.txt
[file] FAIL C:\SkyrimN3DS_build\harness_skyrim/LocalAppData/Skyrim/Plugins.txt errno=2
```

* Much later, lines 1240-1241 show the expected start-gate release:

```text
[sync] release h=504 count=1 thread=9 caller=00a59851
[wake] h=504 waiters=1 thread=9
```

Thus main continued for roughly 1,180 log lines while thread 8 remained blocked
on `h=504`.

### 2.3 Dynamic guest-entry evidence for the probe chain

`C:\SkyrimN3DS_build\host_gap1\last_run.log:3506-3525` records the same two
`NullStream` misses with guest gap-entry tracing enabled:

```text
[menu] enter 006e3e30 from=00a40233 ...
[ir] gap entry 00a43250..00a43f80 ...
[ir] gap entry 00a42810..00a42a10 ...
[ir] gap entry 00a42400..00a42a10 ...
[ir] gap entry 00a42ed0..00a43f80 ...
[ir] gap entry 00a47f20..00a47fd0 ...
[attr] guest='C:\Skyrim\DATA\NullStream' ...
[attr] stat rc=-1 errno=2
[attr] guest='C:\Skyrim\NullStream' ...
[attr] stat rc=-1 errno=2
```

This is dynamic evidence for the entry sequence. It is not a claim that every
edge is a direct call: `0xa43250` is reached through a vtable, and gap-entry
logging is deduplicated, so the second probe does not repeat the entry lines.
The current `a8_193106` log independently confirms the same host-visible order.

## 3. Guest call chain and the next host boundary

### 3.1 Image/tool convention

The documented `E:` IR image is unavailable here. I used the on-disk PE
`C:\SkyrimN3DS_build\harness_skyrim\TESV.exe`, whose `.text` has the same base
and size documented in `docs/WORLD_ENTRY.md`: `0x401000`, `0xc6931a` bytes. A
temporary IRM1 `.text` image was written to
`C:\Users\vasya\AppData\Local\Temp\opencode\tesv_text_irm1.bin`; `world_dis.py`
was run with `N3DS_IR_IMAGE` pointing to it. `world_xref.py` was imported with
its `IMAGE` overridden to the same temporary image because that script has a
hard-coded `E:` path.

The guest import area is `0x10000000 + PE RVA`; the relevant slots are:

| API | Guest IAT slot |
|---|---:|
| `GetFileAttributesExA` | `0x106b26c` |
| `CreateSemaphoreA` | `0x106b060` |
| `ReleaseSemaphore` | `0x106b160` |
| `WaitForSingleObject` | `0x106b158` |
| `CreateThread` | `0x106b27c` |

### 3.2 Proven chain for the logged size probe

There are only two direct `GetFileAttributesExA` call sites in `.text`:
`0xa47f32` in helper `0xa47f20`, and `0xa47f72` in helper `0xa47f60`. The
host gap-entry sequence identifies `0xa47f20` as the one used here.

```text
0xa40220
  call 0x6e3e30 at 0xa4022e       ; host log return: from=00a40233
  -> menu-init dynamic entry sequence contains 0xa43250
      0xa43250
        -> 0xa42810 at 0xa4326b
             -> 0xa42400 at 0xa42842   ; path decomposition
        -> 0xa42ed0 at 0xa4329a
             -> 0xa47f20 at 0xa42f59
                  -> GetFileAttributesExA [0x106b26c] at 0xa47f32
```

Relevant instructions:

```text
00a47f32: ff 15 6c b2 06 10   call dword ptr [0x106b26c]
00a47f38: 85 c0               test eax,eax
00a47f3a: 74 18               je   0xa47f54
...
00a42f59: e8 c2 4f 00 00      call 0xa47f20
00a42f61: 84 c0               test al,al
00a42f63: 0f 84 fa 00 00 00   je   0xa43063
```

`0xa47f20` returns 1 and copies the 64-bit file size only when the attribute
call succeeds and the object is not a directory; otherwise it returns 0. In
`0xa42ed0`, a zero result jumps to `0xa43063`, which returns the initial zero
`esi`. There is no wait, semaphore operation, or critical section on that miss
path. The success path allocates an object and calls `0xa43bc0`; the miss path
does not.

The second, root-level `NullStream` probe has the same argument/output pointers
in the host log. It is inferred to use the same helper sequence; the existing
logs do not provide a second dynamic entry trace.

### 3.3 What the host does next

After the second miss, the current host log's next line is the 4104 KiB commit
at line 63. The next **named API with a static call address** is:

```text
0075d040: ff 15 60 b0 06 01   call dword ptr [0x106b060]  ; CreateSemaphoreA
```

Its return address is `0x75d046`, exactly the `[sync] sem create h=506` caller.
Then:

```text
00a5bd33: ff 15 4c b4 06 01   call dword ptr [0x106b44c]  ; SteamAPI_Init
```

followed by the logged offline result and the `Plugins.txt` `CreateFileA`.
Runtime D3D9 adapter messages begin later at host line 253.

The supplied device log ends before the 4104 KiB commit, `h=506`, Steam,
`Plugins.txt`, and those D3D9 messages. It therefore never reached the first
post-probe named API boundary, `CreateSemaphoreA` at `0x75d040`.

## 4. File-layer audit

### 4.1 Path mapping is correct for the observed device path

`source/tesv_slice_main.c:656` launches with root `sdmc:/Skyrim`.
`win32_init()` stores that root at `source/win32_shims.c:319-331`.
`path_for_impl()` at `source/win32_shims.c:1491-1585`:

* recognizes `sdmc:` case-insensitively only when followed by `/` or `\`;
* removes the optional leading `Skyrim` component;
* maps the remainder under the configured sandbox root;
* accepts both separators and normalizes them to `/`;
* treats `.` components as no-ops;
* rejects `..`, embedded colons, root-relative paths, and output overflow.

That produces exactly the logged mapping:

```text
sdmc:/Skyrim\DATA\NullStream
  -> sdmc:/Skyrim/DATA/NullStream
```

The host regression `save_paths` passes, including
`sdmc:/Skyrim\Data\Update.bsa`, drive aliases, `.` components, and traversal
rejection. `DATA` versus deployed `Data` is not a FAT problem: FAT is
case-insensitive, as is the host NTFS volume. BSA keys are also case-insensitive
(`source/win32_shims.c:1835-1854`, `source/bsa_reader.c`).

### 4.2 Length and `\\?\` assumptions

The observed path is short and contains no `\\?\` prefix. Attribute calls read
up to 1024 guest bytes into a 1024-byte host path buffer; `CreateFileA` uses a
512-byte guest read and the same 1024-byte mapped buffer. `FindFirstFileA`
additionally caps its leaf pattern at 260 bytes. None of those limits is close
to the `NullStream` path.

`path_for_impl()` does not implement the Windows `\\?\` namespace and would
reject such a path, but there is no evidence that TESV emits one here. This is a
latent compatibility gap, not the current stop.

### 4.3 Locks and critical sections

There is no host lock or guest critical section held across
`GetFileAttributesExA`, `CreateFileA`, or `FindFirstFileA`. The overlay globals
are not mutex-protected, but guest threads execute cooperatively one at a time
and these shim calls are synchronous; no second guest thread can enter
`ov_ensure()` concurrently. The guest critical-section implementation is in
`source/win32_shims.c:928-983`, separate from this call path.

### 4.4 The last log line is before the expensive fallback

For `GetFileAttributesExA`, the order is:

```text
2163  stat(path, &st)
2164  capture stat error
2165  print [attr] stat rc=... errno=...
2166  ov_ensure()
2168  ov_stat() when ov_first
2177  ov_stat() after a miss otherwise
2187  return failure
```

`ov_ensure()` (`source/win32_shims.c:1757-1801`) reads the INI archive list and
scans `Data`. `ov_stat()` -> `ov_resolve()` -> `ov_archive_open()` opens and
searches every configured archive; a later archive overrides an earlier hit.
`bsa_open_path()` parses the header,
validates every record, and builds the locator table
(`source/bsa_reader.c:1127-1280`, `1436-1480`). For a missing `NullStream`, every
mounted archive is searched.

The host synthetic overlay test shows the same log ordering: a miss line can be
followed by archive diagnostics and then `[attr] bsa hit`. There is no
`[attr] returned` line, so the device's last line cannot distinguish "still in
overlay" from "returned and stalled immediately afterward."

### 4.5 Logging coverage

* `[attr] enter` is capped at 20 and selected `[attr] guest/stat` lines at 32;
  this probe is at the start, so the cap does not explain the device ending.
* `[file] A` is capped at 60, but `[file] FAIL` is unconditional.
* `[steam] offline` is unconditional in `source/win32_steam.c:95-98`.
* Therefore the missing Steam/file lines are evidence of non-arrival, not merely
  log suppression.

## 5. `h=504`: creator, waiter, and signaler

`0xa5b050` constructs the thread object. At `0xa5b06f` it calls
`CreateSemaphoreA` and stores the result at `[this+8]`. The actual arguments are
`lpAttributes=NULL, lInitialCount=0, lMaximumCount=1, lpName=NULL` (pushes at
`0xa5b05c..0xa5b062`). This corrects the initial/maximum values stated in
`docs/LOADING_MAP.md` section 4.

The constructor creates six subthreads with `CREATE_SUSPENDED` (`flags=4` at
`0xa5b0f6`) and a watcher/start-gate thread at `0xa5ac30`. The watcher calls
`WaitForSingleObject([this+8], INFINITE)` at `0xa5ac3c`; the logged return
address is `0xa5ac42`. On waking it resumes the suspended subthread handles and
exits.

The expected start-gate signaler is `0xa59840`:

```text
00a59845: mov eax,[esi+8]       ; h=504
00a59848: push 0                ; previous count = NULL
00a5984a: push 1                ; release count
00a5984b: call [0x106b160]      ; ReleaseSemaphore
```

Its sole direct caller is `0x699212` inside init routine `0x699100`. The host
logs the return address `0xa59851` at line 1240 and wakes thread 8. A separate
worker-completion release site exists at `0xa5afb7`, but it is not the initial
start signal.

Conclusion: thread 8 waiting on `h=504` before `0xa59840` is expected startup
state. It cannot prevent main thread 1 from executing the file probe in this
cooperative scheduler, and the host proves main progresses while that wait is
outstanding.

## 6. Ranked hypotheses and confirming experiments

### H1 — High: still inside the first lazy BSA overlay lookup

**For:** the final device line is emitted at `win32_shims.c:2165`, before
`ov_ensure()`/`ov_stat()`; this is the first attribute probe; a missing key
forces all configured archives to be opened and parsed from SD; the host performs
the same work but continues.

**Against:** there is no device-side stage log or timing sample proving the
overlay was still active. It may have completed silently.

**Confirm:** temporary stage logs around the overlay, plus the device heartbeat:

```c
/* immediately before source/win32_shims.c:2166 */
fprintf(stderr, "[attr] overlay-begin '%s'\n", path); fflush(stderr);
```

```c
/* immediately before bsa_open_path() in ov_archive_open(), line 1805 */
fprintf(stderr, "[bsa-overlay] open-begin '%s'\n", a->path); fflush(stderr);
```

```c
/* immediately after that bsa_open_path() call */
fprintf(stderr, "[bsa-overlay] open-end '%s' rc=%d\n", a->path, (int)st);
fflush(stderr);
```

An `open-begin` with no matching `open-end` localizes the stall to SD
open/read/index parsing. Seeing all archives handled and then the second
`NullStream` probe means it was slow, not deadlocked.

A host-only confirming test is to invoke `GetFileAttributesExA` on
`DATA\NullStream` as the first call with root
`C:\SkyrimN3DS_build\harness_skyrim`, `TESV_BSA_OVERLAY_TRACE=1`, and measure the
call duration and final `GetLastError`. This needs no engine run.

### H2 — Medium: the shim returned and the guest stalled in the miss continuation

**For:** there is no return log; the host's next guest entries begin at
`0xa41400` and proceed through init before the 4104 KiB commit.

**Against:** the static miss path at `0xa42f63 -> 0xa43063` has no blocking call,
and the same guest path continues on the host.

**Confirm:** add a one-line `[attr] return rc=... winerr=...` immediately before
each `GetFileAttributesExA` return, and trace `0xa41400` with `N3DS_CALL_TRACE`.
Return log present plus advancing guest IP/blocks means H2; no return log means
H1.

### H3 — Low: missing-file, FAT case, or path handling changes control flow

**For:** the device uses mixed `sdmc:/` and backslashes, and `NullStream` is
absent on the host too.

**Against:** the exact mapping is logged correctly; `save_paths` passes; FAT is
case-insensitive; the host takes the same two misses and continues.

**Confirm:** only after H1/H2 instrumentation, stage a temporary zero-byte
`Data/NullStream` as a controlled device input. If `stat rc=0` still stops at the
same overlay boundary, missing-file handling is not the trigger. If it passes,
the miss continuation contributed. Remove the diagnostic file afterward.

### H4 — Rejected as the current blocker: thread 8 deadlocked on `h=504`

**For the rejection:** the host has the identical block at line 46 while main
reaches Steam and `Plugins.txt`; the signaler and wake are observed at lines
1240-1241; the waiter is thread 8, not file-probe thread 1.

**Confirm:** the device thread dump should show main runnable/inside the file
shim while thread 8 alone remains on `0x504`. No semaphore forcing is justified.

### H5 — Proven host bug, fixed, but not the device-stop cause: errno clobber

`stat()` sets `errno=ENOENT`, then `ov_ensure()`/`ov_stat()` calls
`bsa_open_path()`, which sets `errno=0` before opening an archive
(`source/bsa_reader.c:1444`). The old attribute shims called `errno_error()`
only after that fallback, producing error 31 on a first miss.

The guest helper `0xa47f20` does not call `GetLastError`; it tests only the
Boolean return. Therefore the fix corrects Win32 semantics but does not explain
why the device stopped.

### H6 — No current evidence: `\\?\`, path overflow, or a file-layer lock

The observed path is short, lacks `\\?\`, maps successfully, and no lock is held.
These remain latent compatibility concerns, not ranked causes of this stop.

## 7. Provable host bug and minimal fix

### 7.1 Failing test first

Added a first-miss regression to the existing
`tests/win32_bsa_overlay_smoke.c` (no new test registration). Before the source
fix:

```text
[attr] guest='Data\Strings\FirstMissing.strings' ...
[attr] stat rc=-1 errno=2
[bsa-overlay] skip archive 'BrokenCooked.bsa': ...
first ExA miss: GetLastError=31 (expected 2)
FAIL line 419: r == 2u
win32_bsa_overlay: 1 failure(s)
HOST FAIL: win32_bsa_overlay (exit 1)
Summary: 0 passed, 0 diagnostic, 1 failed
```

### 7.2 Fix

In `source/win32_shims.c`, both `s_GetFileAttributesA` and
`s_GetFileAttributesExA` now capture the mapped `stat()` error immediately
after `stat()` and use that saved value if the BSA fallback also misses:

```c
int rc=stat(path,&st);
uint32_t stat_error=rc?errno_error():0;
/* overlay work may change errno */
...
FAIL(stat_error, ...);
```

This is limited to the two attribute shims. It does not change path mapping,
overlay precedence, archive parsing, or thread behavior.

### 7.3 Passing tests after the fix

Command:

```powershell
$env:HOST_CLANG_JOBS='2'
powershell -ExecutionPolicy Bypass -File tools/run_host_tests.ps1 `
  -Only save_paths,win32_bsa_overlay -SkipPython `
  -OutDir 'C:\Users\vasya\AppData\Local\Temp\opencode\device_fs_audit_host_after'
```

Result:

```text
HOST PASS: save_paths
HOST PASS: win32_bsa_overlay
Summary: 2 passed, 0 diagnostic, 0 failed
```

No full suite, engine run, ARM build, Azahar, or device run was used.

## 8. Exact next device experiment

Preserve the measured memory profile, generator, and game inputs. Append these
diagnostic keys to the device cfg:

```ini
TESV_BEAT_MS=1000
TESV_DUMP_AFTER_MS=120000
N3DS_CALL_TRACE=0xa43250,0xa42ed0,0xa47f20,0x75d000,0xa5bd30
N3DS_CALL_TRACE_LIMIT=64
N3DS_MEM_EVERY=300
```

The call-trace list uses function entries (`0x75d000` and `0xa5bd30`); the host
call instructions inside them are `0x75d040` and `0xa5bd33` as shown above.
Also add the temporary overlay stage logs from H1. `TESV_BSA_OVERLAY_TRACE` is
not in the device cfg allowlist (`source/n3ds_env_cfg.c`), so it cannot currently
be enabled from the cfg alone.

Interpretation:

1. `[attr] overlay-begin` appears, then no archive progress: the run is in
   `ov_ensure()`/`ov_stat()`/BSA parsing, not in the guest caller and not on
   `h=504`.
2. All archive stage lines appear and the second `NullStream` probe appears:
   the old frontier was slow overlay initialization; let the run continue.
3. `[attr] return` appears but no `0x75d040`/Steam/file boundary: investigate
   the guest miss continuation (`0xa41400` and following init entries).
4. `h=506`, Steam, and `Plugins.txt` appear: the old stop is passed; retain the
   errno fix and remove temporary stage logs after archiving the result.

Important diagnostic limitation: on `__3DS__`, `device_progress_tick()` is called
only from `activity()` (`source/win32_thread.c:248`), and the timed dump is
itself invoked from that tick (`win32_thread.c:427-435`). There is no independent
3DS watchdog thread. A run stuck inside host `fopen`/`fread`/BSA parsing may
produce neither a heartbeat nor the timed dump. Therefore the heartbeat alone
cannot classify this particular host-shim stall; the overlay stage logs are the
decisive addition.

## 9. Changed files

* `source/win32_shims.c` — preserve `stat()` error across lazy BSA fallback in
  `s_GetFileAttributesA` and `s_GetFileAttributesExA`.
* `tests/win32_bsa_overlay_smoke.c` — first-miss `GetLastError == 2` regression,
  plus an attribute-A error check.
* `docs/DEVICE_FS_AUDIT.md` — this audit.

No commit was made and no other agent's files were edited.
