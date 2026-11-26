#!/usr/bin/env python3
"""Transcode a Bink 1 video to BKR1, the small on-device frame format.

BKR1 stores RGB565 frames compressed with a tiny run-length codec and an
optional XOR delta against the previous frame.  It is deliberately simple so
the 3DS player/shim does not need a video decoder, zlib or a GPU decompressor.

Layout (little endian):
  0x00 "BKR1"
  0x04 u16 version (1)
  0x06 u16 flags (bit0 = frames may be delta-coded)
  0x08 u16 width
  0x0a u16 height
  0x0c u32 fps_num
  0x10 u32 fps_den
  0x14 u32 frame_count
  0x18 u32 frame_table_offset (32)
  0x1c u32 data_offset
  0x20 frame_count * {u32 offset, u32 size}
Frame payload:
  u8 mode (0 = absolute RGB565, 1 = XOR with previous decoded frame)
  tokens:
    0x00 u16 count, u16 value   run of `count` equal pixels
    0x01 u16 count, u16[count]  literal pixels
    0x02 u16 count              run of zero pixels (delta keyframes too)

This tool never copies FFmpeg code.  It invokes the FFmpeg executable as an
external decoder, exactly like the offline asset pipeline.
"""

import argparse
import json
import os
import struct
import subprocess
import sys

MAGIC = b"BKR1"
VERSION = 1
FLAG_DELTA = 1
TAG_RUN = 0
TAG_LITERAL = 1
TAG_ZERO = 2


class TranscodeError(RuntimeError):
    pass


def ffmpeg_path(explicit=None):
    if explicit:
        return explicit
    env = os.environ.get("FFMPEG")
    if env:
        return env
    default = (r"C:\Users\vasya\AppData\Local\ffmpeg"
               r"\ffmpeg-8.1-essentials_build\bin\ffmpeg.exe")
    if os.path.exists(default):
        return default
    return "ffmpeg"


def exec_path(path):
    """MSYS Python cannot exec 'C:\\...'; the same file is '/c/...'."""
    if os.name != "nt" and len(path) > 2 and path[1] == ":":
        return "/%s%s" % (path[0].lower(), path[2:].replace("\\", "/"))
    return path


def decode_rgb565(source, width, height, fps_num, fps_den, frames,
                  ffmpeg=None):
    """Yield exactly `frames` RGB565LE frames (bytes) from the Bink file."""
    cmd = [
        exec_path(ffmpeg_path(ffmpeg)), "-v", "error", "-nostdin",
        "-i", source,
        "-vf", "scale=%d:%d:flags=lanczos" % (width, height),
        "-fps_mode", "passthrough",
        "-frames:v", str(frames),
        "-pix_fmt", "rgb565le", "-f", "rawvideo", "-",
    ]
    frame_bytes = width * height * 2
    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE,
                            stderr=subprocess.PIPE)
    got = 0
    try:
        while got < frames:
            chunk = proc.stdout.read(frame_bytes)
            if len(chunk) != frame_bytes:
                break
            got += 1
            yield chunk
    finally:
        proc.stdout.close()
        err = proc.stderr.read().decode("utf-8", "replace")
        proc.stderr.close()
        rc = proc.wait()
    if got != frames:
        raise TranscodeError("ffmpeg produced %d/%d frames (rc=%d): %s" %
                             (got, frames, rc, err.strip()[-800:]))


def rle_encode(values, delta_from=None):
    """Encode an iterable of u16 values. Returns (mode, payload bytes)."""
    out = bytearray()
    if delta_from is not None:
        mode = 1
        # XOR delta keeps static areas at zero and is a cheap CPU operation.
        values = [a ^ b for a, b in zip(values, delta_from)]
    else:
        mode = 0
    n = len(values)
    lit = []

    def flush_literal():
        nonlocal lit
        if not lit:
            return
        while lit:
            part = lit[:65535]
            lit = lit[65535:]
            out.append(TAG_LITERAL)
            out.extend(struct.pack("<H", len(part)))
            out.extend(struct.pack("<%dH" % len(part), *part))

    i = 0
    while i < n:
        v = values[i]
        j = i + 1
        while j < n and values[j] == v and j - i < 65535:
            j += 1
        run = j - i
        run_cost = 3 if v == 0 else 5
        literal_cost = 3 + 2 * run
        if run >= 2 and run_cost < literal_cost:
            flush_literal()
            if v == 0:
                out.append(TAG_ZERO)
                out += struct.pack("<H", run)
            else:
                out.append(TAG_RUN)
                out += struct.pack("<HH", run, v)
        else:
            lit.extend(values[i:j])
            if len(lit) > 65535:
                # Keep token counts valid; splitting is harmless.
                flush_literal()
        i = j
    flush_literal()
    return mode, bytes(out)


def rle_decode(payload, mode, prev=None, count=None):
    if mode not in (0, 1):
        raise TranscodeError("bad frame mode %d" % mode)
    out = []
    p = 0
    need = count
    while p < len(payload) and (need is None or len(out) < need):
        tag = payload[p]
        p += 1
        if tag == TAG_RUN:
            n, v = struct.unpack_from("<HH", payload, p)
            p += 4
            out.extend([v] * n)
        elif tag == TAG_ZERO:
            n = struct.unpack_from("<H", payload, p)[0]
            p += 2
            out.extend([0] * n)
        elif tag == TAG_LITERAL:
            n = struct.unpack_from("<H", payload, p)[0]
            p += 2
            out.extend(struct.unpack_from("<%dH" % n, payload, p))
            p += 2 * n
        else:
            raise TranscodeError("bad RLE tag %d at %d" % (tag, p - 1))
    if need is not None and len(out) != need:
        raise TranscodeError("decoded %d pixels, expected %d" %
                             (len(out), need))
    if mode == 1:
        if prev is None:
            raise TranscodeError("delta frame without a previous frame")
        out = [a ^ b for a, b in zip(out, prev)]
    return out


def write_bkr(path, width, height, fps_num, fps_den, frames, delta,
              key_interval, meta_path=None):
    """frames: iterable of RGB565LE byte strings (width*height*2)."""
    pixels = width * height
    pixels_prev = None
    payloads = []
    modes = []
    frame_no = 0
    for raw in frames:
        if len(raw) != pixels * 2:
            raise TranscodeError("frame %d has %d bytes, expected %d" %
                                 (frame_no, len(raw), pixels * 2))
        values = list(struct.unpack("<%dH" % pixels, raw))
        use_delta = bool(delta and pixels_prev is not None and
                         key_interval and frame_no % key_interval != 0)
        mode, payload = rle_encode(values,
                                   pixels_prev if use_delta else None)
        pixels_prev = values
        payloads.append(bytes([mode]) + payload)
        modes.append(mode)
        frame_no += 1
    frames = frame_no

    table_off = 32
    data_off = table_off + frames * 8
    offsets = []
    cur = data_off
    for payload in payloads:
        offsets.append(cur)
        cur += len(payload)
    total = cur
    header = bytearray(32)
    struct.pack_into("<4sHHHHIIIII", header, 0, MAGIC, VERSION,
                     FLAG_DELTA if delta else 0, width, height,
                     fps_num, fps_den, frames, table_off, data_off)
    with open(path, "wb") as f:
        f.write(header)
        for off, payload in zip(offsets, payloads):
            f.write(struct.pack("<II", off, len(payload)))
        for payload in payloads:
            f.write(payload)
    if meta_path:
        meta = {
            "format": "BKR1",
            "source_frames": frames,
            "width": width,
            "height": height,
            "fps_num": fps_num,
            "fps_den": fps_den,
            "duration_seconds": frames * fps_den / fps_num,
            "delta": bool(delta),
            "key_interval": key_interval,
            "compressed_bytes": total,
            "raw_rgb565_bytes": frames * pixels * 2,
            "keyframes": [i for i, m in enumerate(modes) if m == 0],
            "bytes_per_frame_min": min(len(p) for p in payloads),
            "bytes_per_frame_max": max(len(p) for p in payloads),
            "bytes_per_frame_avg": total / max(frames, 1),
        }
        with open(meta_path, "w", encoding="utf-8") as f:
            json.dump(meta, f, indent=2)
            f.write("\n")
    return {
        "bytes": total,
        "frames": frames,
        "offsets": offsets,
        "payloads": payloads,
        "modes": modes,
    }


def read_bkr(path):
    with open(path, "rb") as f:
        data = f.read()
    if data[:4] != MAGIC:
        raise TranscodeError("not BKR1: %r" % data[:4])
    (_, version, flags, width, height, fps_num, fps_den, frames,
     table_off, data_off) = struct.unpack_from("<4sHHHHIIIII", data, 0)
    if version != VERSION:
        raise TranscodeError("unsupported BKR1 version %d" % version)
    table = []
    for i in range(frames):
        off, size = struct.unpack_from("<II", data, table_off + 8 * i)
        if off + size > len(data):
            raise TranscodeError("frame %d outside file" % i)
        table.append((off, size))
    return {
        "width": width, "height": height,
        "fps_num": fps_num, "fps_den": fps_den,
        "frames": frames, "flags": flags, "table": table,
        "data": data, "data_off": data_off,
    }


def decode_bkr_frame(info, index, prev=None):
    off, size = info["table"][index]
    mode = info["data"][off]
    payload = info["data"][off + 1:off + size]
    return rle_decode(payload, mode, prev,
                      info["width"] * info["height"])


def psnr_rgb565(a, b):
    """PSNR over 8-bit expanded channels; used for the host check."""
    n = len(a)
    se = 0
    for x, y in zip(a, b):
        r1 = (x >> 11) & 31
        g1 = (x >> 5) & 63
        b1 = x & 31
        r2 = (y >> 11) & 31
        g2 = (y >> 5) & 63
        b2 = y & 31
        se += (r1 - r2) ** 2 + (g1 - g2) ** 2 + (b1 - b2) ** 2
    mse = se / (n * 3)
    if mse == 0:
        return float("inf")
    import math
    return 10.0 * math.log10((31 * 31) / mse)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("source")
    ap.add_argument("output")
    ap.add_argument("--width", type=int, default=400)
    ap.add_argument("--height", type=int, default=225)
    ap.add_argument("--frames", type=int, default=None)
    ap.add_argument("--fps-num", type=int, default=24000)
    ap.add_argument("--fps-den", type=int, default=1001)
    ap.add_argument("--no-delta", action="store_true")
    ap.add_argument("--key-interval", type=int, default=24)
    ap.add_argument("--meta", default=None)
    ap.add_argument("--verify", action="store_true",
                    help="decode every frame back and compare with FFmpeg")
    ap.add_argument("--ffmpeg", default=None)
    args = ap.parse_args(argv)

    if args.frames is None:
        # Probe via the local parser so the count is not guessed.
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        from bink_probe import probe_file
        args.frames = probe_file(args.source)["frame_count"]

    raw_frames = list(decode_rgb565(args.source, args.width, args.height,
                                    args.fps_num, args.fps_den,
                                    args.frames, args.ffmpeg))
    written = write_bkr(args.output, args.width, args.height,
                        args.fps_num, args.fps_den, raw_frames,
                        not args.no_delta, args.key_interval, args.meta)

    if args.verify:
        info = read_bkr(args.output)
        prev = None
        worst = float("inf")
        worst_frame = -1
        for i in range(info["frames"]):
            vals = decode_bkr_frame(info, i, prev)
            prev = vals
            ref = list(struct.unpack("<%dH" % (args.width * args.height),
                                     raw_frames[i]))
            p = psnr_rgb565(vals, ref)
            if p < worst:
                worst, worst_frame = p, i
        print("verify: %d frames, worst PSNR %.2f dB at frame %d" %
              (info["frames"], worst, worst_frame))
        if worst < 30.0:
            raise TranscodeError("decoded frames differ from FFmpeg")

    print("%s: %dx%d, %d frames, %.3f s, %d bytes (%.2f MiB), %.1f KiB/frame, "
          "delta=%s" %
          (args.output, args.width, args.height, written["frames"],
           written["frames"] * args.fps_den / args.fps_num,
           written["bytes"], written["bytes"] / (1024 * 1024),
           written["bytes"] / max(written["frames"], 1) / 1024,
           not args.no_delta))
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, TranscodeError) as exc:
        print("bink_transcode: %s" % exc, file=sys.stderr)
        sys.exit(2)
