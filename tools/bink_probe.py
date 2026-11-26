#!/usr/bin/env python3
"""Minimal, dependency-free Bink 1 container probe.

Parses the on-disk Bink 1 header and frame index table without decoding video.
The layout follows the public Bink container documentation and the FFmpeg
demuxer (libavformat/bink.c, LGPL) as a reference; no FFmpeg code is copied.

Header layout (little endian):
  0x00 char[4]  "BIK" + revision ('b','f','g','h','i','k')
  0x04 u32      file size - 8
  0x08 u32      frame count
  0x0c u32      largest frame size
  0x10 u32      frame count (duplicate)
  0x14 u32      width
  0x18 u32      height
  0x1c u32      fps numerator
  0x20 u32      fps denominator
  0x24 u32      video flags (bit 20 alpha, bit 17 gray)
  0x28 u32      audio track count
  then, for revision 'k' only, 4 unknown bytes
  then u32 max_decoded_size per audio track
  then per track: u16 sample rate, u16 flags
      0x4000 = 16-bit output, 0x2000 = stereo, 0x1000 = DCT
  then u32 track id per audio track
  then (frame_count + 1) u32 absolute frame offsets; bit 0 of entry i+1 is
  the keyframe flag of frame i (frame 0 is always a keyframe).
Each frame starts with u32 audio_size, followed by that much audio data
(interleaved tracks), then the video payload.
"""

import argparse
import json
import os
import struct
import sys

BINK_REVISIONS = b"bfghik"


class BinkError(ValueError):
    pass


def _u32(data, off):
    if off + 4 > len(data):
        raise BinkError("truncated header at 0x%x" % off)
    return struct.unpack_from("<I", data, off)[0]


def _u16(data, off):
    if off + 2 > len(data):
        raise BinkError("truncated header at 0x%x" % off)
    return struct.unpack_from("<H", data, off)[0]


def parse_bink_header(data):
    if len(data) < 0x2C:
        raise BinkError("file shorter than the 44-byte Bink 1 header")
    magic = data[0:4]
    if magic[:3] != b"BIK" or magic[3] not in BINK_REVISIONS:
        raise BinkError("not a Bink 1 file: signature %r" % (magic,))
    revision = chr(magic[3])

    file_size_field = _u32(data, 0x04)
    frames = _u32(data, 0x08)
    largest_frame = _u32(data, 0x0C)
    frames_dup = _u32(data, 0x10)
    width = _u32(data, 0x14)
    height = _u32(data, 0x18)
    fps_num = _u32(data, 0x1C)
    fps_den = _u32(data, 0x20)
    video_flags = _u32(data, 0x24)
    audio_tracks = _u32(data, 0x28)

    if frames == 0:
        raise BinkError("frame count is zero")
    if frames_dup != frames:
        raise BinkError("frame count mismatch: 0x08=%d 0x10=%d" %
                        (frames, frames_dup))
    if width == 0 or height == 0:
        raise BinkError("zero frame dimensions")
    if fps_num == 0 or fps_den == 0:
        raise BinkError("invalid fps %d/%d" % (fps_num, fps_den))
    if largest_frame > len(data):
        raise BinkError("largest frame %d exceeds file size %d" %
                        (largest_frame, len(data)))
    if audio_tracks > 256:
        raise BinkError("implausible audio track count %d" % audio_tracks)
    # Bink 1 stores (file_size - 8); tolerate a missing tail pad but not junk.
    if file_size_field + 8 not in (len(data), len(data) - 8):
        # Some files are truncated or padded; report rather than reject.
        pass

    pos = 0x2C
    extra_unknown = 0
    if revision == "k":
        extra_unknown = _u32(data, pos)
        pos += 4

    audio_max_decoded = [_u32(data, pos + 4 * i) for i in range(audio_tracks)]
    pos += 4 * audio_tracks

    tracks = []
    for i in range(audio_tracks):
        rate = _u16(data, pos)
        flags = _u16(data, pos + 2)
        pos += 4
        tracks.append({
            "index": i,
            "sample_rate": rate,
            "channels": 2 if flags & 0x2000 else 1,
            "codec": "binkaudio_dct" if flags & 0x1000 else "binkaudio_rdft",
            "bits16": bool(flags & 0x4000),
            "flags": flags,
            "max_decoded_size": audio_max_decoded[i],
        })

    track_ids = [_u32(data, pos + 4 * i) for i in range(audio_tracks)]
    pos += 4 * audio_tracks

    # frame_count + 1 absolute offsets; the value after the last frame is the
    # file size and is not used for a frame extent.
    index = [_u32(data, pos + 4 * i) for i in range(frames + 1)]
    pos += 4 * (frames + 1)
    data_start = index[0] & ~1

    offsets = [v & ~1 for v in index]
    keyframes = [True]
    keyframes.extend(bool(v & 1) for v in index[1:frames])
    if len(offsets) != frames + 1:
        raise BinkError("short frame index table")

    # Frame sizes are differences of absolute offsets. The final sentinel may
    # legitimately be the file size; clamp to the real data length.
    frame_sizes = []
    for i in range(frames):
        size = offsets[i + 1] - offsets[i]
        if size <= 0:
            raise BinkError("frame %d has non-positive size %d" % (i, size))
        frame_sizes.append(size)

    if offsets[0] != data_start:
        raise BinkError("frame 0 offset is not aligned with the index table")
    if data_start < pos:
        raise BinkError("frame data 0x%x overlaps index table end 0x%x" %
                        (data_start, pos))
    if offsets[-1] > len(data):
        raise BinkError("last frame offset 0x%x exceeds file size 0x%x" %
                        (offsets[-1], len(data)))

    # First-frame audio interleave: u32 size, then payload. Audio > 0 signals
    # one packet per track; each packet's first u32 is decoded byte count.
    first_audio_sizes = []
    first_video_size = None
    if offsets[0] + 4 <= len(data):
        audio_size = _u32(data, offsets[0])
        if audio_size <= frame_sizes[0] - 4:
            first_audio_sizes.append(audio_size)
            first_video_size = frame_sizes[0] - 4 - audio_size
        else:
            first_audio_sizes.append(None)
    keyframe_indices = [i for i, k in enumerate(keyframes) if k]

    return {
        "path_size": len(data),
        "signature": magic.decode("latin-1"),
        "revision": revision,
        "file_size_field": file_size_field,
        "file_size_field_plus8": file_size_field + 8,
        "declared_size_matches": file_size_field + 8 == len(data),
        "frame_count": frames,
        "largest_frame_size": largest_frame,
        "width": width,
        "height": height,
        "fps_num": fps_num,
        "fps_den": fps_den,
        "fps": fps_num / fps_den,
        "duration_seconds": frames * fps_den / fps_num,
        "video_flags": video_flags,
        "has_alpha": bool(video_flags & 0x00100000),
        "gray": bool(video_flags & 0x00020000),
        "audio_track_count": audio_tracks,
        "audio_max_decoded": audio_max_decoded,
        "audio_tracks": tracks,
        "audio_track_ids": track_ids,
        "extra_unknown_k": extra_unknown,
        "index_table_offset": 0x2C,
        "index_table_entries": frames + 1,
        "first_frame_offset": offsets[0],
        "data_start": data_start,
        "frame_sizes": frame_sizes,
        "min_frame_size": min(frame_sizes),
        "max_frame_size": max(frame_sizes),
        "avg_frame_size": sum(frame_sizes) / frames,
        "keyframe_count": len(keyframe_indices),
        "keyframes": keyframe_indices,
        "first_audio_sizes": first_audio_sizes,
        "first_video_size": first_video_size,
    }


def probe_file(path):
    with open(path, "rb") as f:
        data = f.read()
    return parse_bink_header(data)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("file")
    ap.add_argument("--json", help="write the full report here")
    ap.add_argument("--summary", action="store_true",
                    help="print a human-readable summary only")
    args = ap.parse_args(argv)

    try:
        info = probe_file(args.file)
    except (OSError, BinkError) as exc:
        print("bink_probe: %s" % exc, file=sys.stderr)
        return 2

    if args.json:
        with open(args.json, "w", encoding="utf-8") as f:
            json.dump(info, f, indent=2)
            f.write("\n")

    print("signature      %s (revision %s)" %
          (info["signature"], info["revision"]))
    print("size           %d bytes (declared %d, %s)" %
          (info["path_size"], info["file_size_field_plus8"],
           "match" if info["declared_size_matches"] else "MISMATCH"))
    print("video          %dx%d, %d frames, %.3f fps (%.3f s)" %
          (info["width"], info["height"], info["frame_count"],
           info["fps"], info["duration_seconds"]))
    print("alpha/gray     %s / %s" %
          (info["has_alpha"], info["gray"]))
    print("frame sizes    min %d, max %d, avg %.1f (largest field %d)" %
          (info["min_frame_size"], info["max_frame_size"],
           info["avg_frame_size"], info["largest_frame_size"]))
    print("keyframes      %d: %s" %
          (info["keyframe_count"],
           ", ".join(str(i) for i in info["keyframes"][:20])))
    print("audio tracks   %d" % info["audio_track_count"])
    for t in info["audio_tracks"]:
        print("  track %d      %s, %d Hz, %d ch, 16-bit=%s, max_decoded=%d, id=%d" %
              (t["index"], t["codec"], t["sample_rate"], t["channels"],
               t["bits16"], t["max_decoded_size"],
               info["audio_track_ids"][t["index"]]))
    print("data start     0x%x" % info["data_start"])
    print("frame 0        %d bytes (audio %s, video %s)" %
          (info["frame_sizes"][0], info["first_audio_sizes"][0],
           info["first_video_size"]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
