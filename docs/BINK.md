# Bink 1 intro video (BGS_Logo.bik)

Status: **real frames are served through the engine's own binkw32 imports and
verified on the host; the TESV menu-path build is in progress.** No retail asset
is committed and no frame is faked. The device player reads a generated,
git-ignored `.bkr` next to the retail `.bik`; the retail file is never decoded
in the guest.

Evidence levels used below: **host**, **Azahar**, **New 3DS**. Anything not run
on the named target is marked pending, not claimed.

## 1. Container facts (measured)

`F:\Skyrim\Data\Video\BGS_Logo.bik`, 1,809,540 bytes, SHA-256
`C50E733EDC0A86B8ED2B7A3359E7BAD89129ABDBE62D9776B217E1F9CC815ADB`.
`tools/bink_probe.py` parses the header without decoding:

| Field | Value |
|---|---|
| signature | `BIKi` (Bink 1, revision `i`) |
| dimensions | 1280x720 |
| frames | 166 (duplicate count agrees) |
| rate | 24000/1001 = 23.976 fps |
| duration | 6.9236 s |
| largest frame | 14,476 B; actual max 14,476, avg 10,896.5 |
| frame 0 | 6,080 B (audio 5,696 + video 380) |
| keyframes | 1 (frame 0 only) |
| audio | 1 track: Bink Audio DCT, 44,100 Hz, stereo, 16-bit, max decoded 138,240 B, track id 0 |
| video flags | 0 (no alpha, no gray) |
| frame data start | 0x2D4 |

The frame index is a table of `frame_count + 1` absolute offsets; bit 0 of the
entry starting a frame is that frame's keyframe flag. The demuxer and this
parser agree with `ffprobe`: `binkvideo` 1280x720 yuv420p plus
`binkaudio_dct` 44100 stereo, duration 6.923583 s.

FFmpeg 8.1 decodes the whole file to null in ~1.04 s on the host (x6.7 real
time). Five reference PNGs (frames 0/40/80/120/165) at 1280x720 and 400x240 live
in the local `E:\azahar_run\bink_ref` archive; frame 80 is the real Bethesda
Game Studios logo, frame 0 and 165 are legitimately black (fade in/out).

## 2. Porting FFmpeg's Bink 1 decoder: licence and size

The FFmpeg implementation is LGPL-2.1-or-later. Reusing it would require the
usual LGPL obligations (source offer, relinkable objects for the library part)
and it does not fit the current repository policy of a self-contained ARM
runtime. Size of the relevant n8.1 sources:

| file | lines | role |
|---|---:|---|
| `libavcodec/bink.c` | 1,431 | bundle Huffman, block types, motion, DCT |
| `libavcodec/binkdata.h` | 655 | scan/pattern/Huffman/quant tables |
| `libavcodec/binkdsp.c` | 158 | custom Bink IDCT, scale, add |
| `libavcodec/binkaudio.c` | 398 | DCT/RDFT audio, FFT |
| `libavformat/bink.c` | 336 | demuxer |

Plus shared infrastructure that is not counted: `get_bits` (LE reader and VLC
tables), `blockdsp`/`hpeldsp` (fill/copy), frame buffer allocation, YUV420
output, and an ARM-optimised IDCT/motion path on top. A realistic port is
~2,500-3,000 lines of C plus the audio FFT, then profiling and NEON work. That
is clearly larger than the current timebox and would also pull an LGPL module
into every build.

Decision: **offline transcode** on the PC, generated asset only on the SD/ROM.
A future own minimal Bink 1 decoder remains possible (the container and block
syntax are documented by the probe/FFmpeg reference), but it is not on the
critical path.

## 3. BKR1 transcode

`tools/bink_transcode.py` invokes the FFmpeg executable as an external decoder
(no FFmpeg code is linked or copied), scales with lanczos to **400x225** (the
3DS top screen is 400x240; 16:9 is 400x225), converts to RGB565LE and stores:

```
0x00 "BKR1"
0x04 u16 version=1
0x06 u16 flags (bit0: delta frames present)
0x08 u16 width, 0x0a u16 height
0x0c u32 fps_num, 0x10 u32 fps_den
0x14 u32 frame_count, 0x18 u32 table_offset=32, 0x1c u32 data_offset
0x20 frame_count * { u32 offset, u32 size }
payload: u8 mode (0 absolute, 1 XOR previous), then RLE tokens
  0x00 u16 count, u16 value     run
  0x01 u16 count, u16[count]    literal
  0x02 u16 count                zero run (also used by delta frames)
```

Keyframes are absolute every 24 frames (frame 0 included), so seeking restarts
at most 23 frames earlier. Measured output for BGS_Logo:

* 400x225, 166 frames, 24000/1001, **1,218,693 B (1.16 MiB)**, avg 7.2 KiB/frame
  (generated file SHA-256 `2F7568C9631C7912B714D195D79EB3798DA37CEC123AF59F0EE42F0A65050E97`)
* raw RGB565 would be 31.9 MiB; the whole intro fits in one small file
* decode cost on the host: 166 frames in ~0.042 s (one core, no SIMD)
* on-device working set: two RGB565 frames (2 x 180,000 B), one compressed
  payload (max ~15 KiB), the index (1.3 KiB) and the guest BGRA texture
  allocated by the engine (400x225x4 = 360,000 B)

The decoder (`source/bink_bkr.c`) is plain C, no zlib, no GPU decompressor. It
was cross-checked frame by frame against FFmpeg's RGB565 output: every FNV-1a
hash matches and PSNR is exact (0 MSE) for the sampled frames. Quality against
the original 8-bit decode is limited only by RGB565 quantization.

Reproduce (outputs are ignored, outside git):

```text
python tools/bink_transcode.py F:\Skyrim\Data\Video\BGS_Logo.bik ^
  E:\azahar_run\bink_data\BGS_Logo.bkr --meta E:\azahar_run\bink_data\BGS_Logo.bkr.json --verify
```

## 4. binkw32 compatible shim

TESV.exe imports exactly nine entries from `binkw32.dll` (PE import table,
IAT VAs in the retail image):

| import | VA | shim behaviour |
|---|---|---|
| `_BinkOpen@8` | 0xf4fc0d call site | maps `Data\Video\NAME.bik` to `NAME.bkr`, opens it, allocates a guest `BINK` struct |
| `_BinkOpenDirectSound@4` | 0xf4f227 | returns NULL; only used as a callback pointer |
| `_BinkSetSoundSystem@8` | 0xf4f22f | returns 0 (no audio backend yet) |
| `_BinkClose@4` | 0xf4fd8d | closes the file, frees the guest struct |
| `_BinkDoFrame@4` | 0xf4ecaf | decodes `BINK.FrameNum` into the RGB565 frame buffer |
| `_BinkNextFrame@4` | 0xf4fe2f | increments `FrameNum`, schedules the next due time |
| `_BinkWait@4` | 0xf4fe07 | 1 until 1001/24000 s elapsed (or while paused), then 0 |
| `_BinkPause@8` | 8 call sites | real pause flag, returns the previous state |
| `_BinkCopyToBufferRect@44` | 0xf4ed18 | converts the frame to BGRA and copies the requested rect into the engine surface |

The engine reads `BINK.Width` at +0 and `BINK.Height` at +4 (confirmed at
`0x00f4fccd`; Height is also passed as the destination height at `0xf4ed03`).
The shim writes Width, Height, Frames, FrameNum, FrameRate=24000 and
FrameRateDiv=1001 into the guest struct. Returning 400x225 makes the engine
create a 400x225 texture and scale it, instead of needing a 1280x720 texture
(PICA's maximum texture edge is 1024).

`BinkCopyToBufferRect` is called with `flags = 0x80000003` (BINKSURFACE32,
BGRA). The shim accepts exactly that surface type, clips source/destination
rectangles, fills alpha 255, and returns non-zero on success (the caller treats
non-zero as success). Unsupported flags are a named refusal, not a fake copy.

The call site at `0xf4ecaf` passes the handle in EDI and the copy site pushes
`handle, dest, pitch, height, 0, 0, srcx, srcy, srcw, srch, flags`; the shim
follows the stdcall stack layout (`esp+4`, pops 4+slots*4), so the engine stack
is balanced exactly like the real DLL.

`BinkOpen` never falls back to decoding the `.bik`. If the `.bkr` is absent it
returns NULL and logs one `[bink]` diagnostic; the intro is skipped, it does not
silently show black or a substitute movie.

## 5. Tests and evidence

* `tests/bink_format_test.py` (registered in `tools/run_host_tests.ps1`):
  synthetic Bink 1 header/index/keyframe parsing, RLE round-trip, BKR1
  encode/decode without retail bytes. **PASS**.
* `tests/bink_bkr_smoke.c`: decodes all 166 frames, verifies non-black content
  in the body of the clip, backward seek to frame 80, writes PPM snapshots.
  **PASS**, host decode 0.042 s.
* `tests/bink_shim_smoke.c`: calls the real import thunks with a guest CPU and
  stack, checks `BinkOpen` -> 400x225/166/24000:1001, `BinkWait` pacing,
  `BinkDoFrame`, frame 80 BGRA copy pixel-for-pixel against `bink_bkr`, pause,
  close and handle leak. **PASS** on the host.
* ARM compile-only (`arm-none-eabi-gcc -march=armv6k`): `bink_bkr.c` and
  `win32_bink.c` compile cleanly (only pre-existing `staged/x86.h` warnings).
* `tools/build.ps1 -Mode com` builds a `.3dsx` containing the new objects.
  This is the D3D9 demo binary, not the engine menu path; it is not evidence of
  an intro frame.
* The real engine path is built with `-Mode tesv -TesvGen <generated dir>`.
  The worktree must also contain `pilot_out_mult\D3DXMatrixMultiply\gen`
  (generated in the main tree, git-ignored) so `D3DX_PILOT_GEN` links the
  lifted `D3DXMatrixMultiply` body. Without it the engine reaches
  `0x0802FA80: unknown indirect function` after BSA load; with it,
  `arm-none-eabi-nm` shows `f_802FA80` and the device log prints
  `d3dx: 12 (lifted function(s)) registered`. This fault is gone.
* A first attempt with `E:\Skyrim_N3DS_build\analysis\growth29\gen01` produced
  an 84,595,460 B `.3dsx` (`.text` 84,161,336 B). Azahar stopped **before
  `main`**: exception Break, PC `0x05011C90`, LR `0x0501179C`,
  SP `0x0FFFFFC0`, `addr2line` -> `svcBreak` in
  `__system_allocateHeaps` (`libctru/system/allocateHeaps.c:66`). The generated
  slice was simply too large for the 96 MiB application heap plus linear
  memory; this is a build-input problem, not a Bink result.
* The viable build uses the known-small
  `E:\Skyrim_N3DS_build\live_arm_check2\gen` (26 `tesv_*.c`) plus the D3DX
  pilot: **`.text` 2,349,868 B, `.3dsx` 2,370,408 B**, SHA-256
  `70c03b74a9d8a66c1edce55d56d77a2b2e5ce2c42aa1921357c45653324cf05e`.
  Azahar boots past `main`, reports the memory probe, registers PICA200/D3D9
  and the 12 lifted D3DX functions, loads the 114,534-function IR container,
  and proceeds into data/renderer startup. The Bink shim symbols are present
  (`arm-none-eabi-nm`: `win32_bink_open`, `bink_bkr_open`,
  `win32_bink_copy_to_buffer_rect`).
* Observed Azahar startup cost: with the full archive list the engine is still
  reading BSA data after 10 minutes; with `sResourceArchiveList` emptied for
  the diagnostic run it reaches D3DX texture creation and 550M IR-cache block
  hits within 600 s, but a 300-shot monitor (every 2 s) still shows only the
  startup console. No `[bink]` line and no video pixels have been observed, so
  no intro frame is claimed. The next blocker is engine startup time, not the
  Bink shim.
* A host TESV slice built with the same small gen and
  `N3DS_IRC_PATH=E:\census_ir2\ir_container\tesv.irc`, watchdog code merged
  from main and `TESV_HANG_WATCHDOG_MS=25000` does **not** reach the watchdog
  arm point (it arms only after the first `Present`). The run stops earlier at
  `Guest fault at 00000030: unmapped guest memory`; the `0xa3cdd0..0xa3d01a`
  spin question is therefore still unanswered. A device run with the full
  archive list never reaches `Present` either.
* Opt-in boot splash (`N3DS_BOOT_SPLASH=1` or
  `sdmc:/Skyrim/tesv_boot_splash.flag`) decodes BGS_Logo.bkr in `main()` before
  the engine, at 24000/1001. Device log: 166 frames, wall **6891 ms**,
  `frame=0 fnv=8c1ab045`, `frame=80 fnv=5264ec3a`; those two values match the
  host decoder exactly, so the ARM decoder and timing are verified. The splash
  is not the engine intro.
* Presentation of that splash is **not proven**: 14 Azahar screenshots during
  the 6.9 s window all show the startup console, and a diagnostic solid-red
  fill through the same `gfxGetFramebuffer`/`gfxSwapBuffers` path was also not
  visible. The raw gfx framebuffer path is not reaching the captured top
  screen in this build; the next step is to present through Citro2D/Citro3D
  (C3D texture + full-screen quad) instead of raw buffer writes. No splash
  pixel is claimed.
* Final build: `.text` 2,364,900 B, `.3dsx` 2,385,544 B, SHA-256
  `4b16d3524fd8c0971d9d67d12e3f35c3eeaf2f87bcf8eb82400cc58319ae6952`.





## 6. Known limits / next blockers

1. **Audio is silent.** The track is Bink Audio DCT 44.1 kHz stereo. The shim
   accepts `BinkSetSoundSystem` but does not decode audio. Next: offline
   transcode to a PCM/ADPCM stream in BKR1 (or a sibling `.bka`), then feed the
   existing `win32_audio` mixer / ndsp. `BinkSetSoundTrack` and volume imports
   are not used by this TESV.exe, so only playback synchronisation is needed.
2. **The engine path may stop before video.** The intro is called from WinMain
   (`0x69dadf` reads `sIntroSequence`, `0x69db6a..0x69db7c` calls the player),
   but the renderer/shader layers can fail earlier. This is a separate blocker;
   the Bink layer reports its own state and never fakes a frame.
3. **One surface format.** Only BINKSURFACE32 is implemented because that is
   the only format this executable requests. A different caller must add its
   format or get a named refusal.
4. **No threaded IO / no scaling by Bink.** `BinkOpen` flags are accepted but
   the BKR1 file is read synchronously; `BinkCopyToBufferRect` does not scale
   (the engine requests a 1:1 rect).
5. **Generated files are not shipped in git.** The `.bkr`, PNG references and
   Azahar SD copies live in ignored directories (`E:\azahar_run`, the Azahar
   `sdmc` tree). Rebuild them with the commands above.
