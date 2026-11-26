#!/usr/bin/env python3
"""Synthetic tests for the Bink 1 probe and the BKR1 frame codec.

No retail bytes are required.  The Bink fixture is a hand-built header plus a
small frame index, so the test also documents the offsets the parser expects.
"""
import os
import struct
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))
from bink_probe import parse_bink_header, BinkError
from bink_transcode import (rle_encode, rle_decode, write_bkr, read_bkr,
                            decode_bkr_frame)


def make_bink(width=64, height=32, frames=4, tracks=1):
    largest = 500
    header = bytearray(0x2C)
    struct.pack_into("<4sIIIIIIIII", header, 0, b"BIKi", 0, frames, largest,
                     frames, width, height, 24000, 1001, 0)
    struct.pack_into("<I", header, 0x28, tracks)
    header += struct.pack("<I", 4096)          # max decoded audio size
    header += struct.pack("<HH", 44100, 0x7000)  # rate, stereo+DCT+16-bit
    header += struct.pack("<I", 0)              # track id
    data_off = len(header) + 4 * (frames + 1)
    offsets = [data_off + i * 512 for i in range(frames)]
    table = offsets + [data_off + frames * 512]
    for i, off in enumerate(table):
        value = off
        if 0 < i < frames and i % 2 == 1:
            value |= 1  # keyframe flag in the entry that starts frame i
        header += struct.pack("<I", value)
    header += b"\0" * (data_off - len(header))
    for i in range(frames):
        header += struct.pack("<I", 0)  # no audio in this synthetic frame
        header += b"\0" * 508
    return bytes(header)


def test_bink_probe():
    data = make_bink()
    info = parse_bink_header(data)
    assert info["signature"] == "BIKi"
    assert info["width"] == 64 and info["height"] == 32
    assert info["frame_count"] == 4
    assert info["fps"] == 24000 / 1001
    assert info["audio_tracks"][0]["codec"] == "binkaudio_dct"
    assert info["audio_tracks"][0]["channels"] == 2
    assert info["keyframes"] == [0, 1, 3]
    assert info["frame_sizes"] == [512] * 4
    bad = bytearray(data)
    bad[0:3] = b"BIN"
    try:
        parse_bink_header(bytes(bad))
    except BinkError:
        pass
    else:
        raise AssertionError("accepted a modified signature")


def test_rle_roundtrip():
    values = [0] * 100 + [7] * 40 + [1, 2, 3] + [0xABCD] * 2
    mode, payload = rle_encode(values)
    assert mode == 0
    assert rle_decode(payload, mode, None, len(values)) == values
    prev = values
    mode, payload = rle_encode(values, prev)
    assert mode == 1
    assert rle_decode(payload, mode, prev, len(values)) == values


def test_bkr_roundtrip():
    w, h, frames = 16, 8, 5
    raw = []
    for f in range(frames):
        px = []
        for i in range(w * h):
            px.append(((i + f * 3) & 0x1F) | (((i * 2) & 0x3F) << 5) |
                      ((f * 7 & 0x1F) << 11))
        raw.append(struct.pack("<%dH" % len(px), *px))
    with tempfile.TemporaryDirectory() as d:
        path = os.path.join(d, "synthetic.bkr")
        write_bkr(path, w, h, 24000, 1001, raw, True, 2)
        info = read_bkr(path)
        assert info["frames"] == frames
        prev = None
        for i in range(frames):
            got = decode_bkr_frame(info, i, prev)
            prev = got
            assert struct.pack("<%dH" % (w * h), *got) == raw[i]
        assert decode_bkr_frame(info, 3, decode_bkr_frame(info, 2, None))


if __name__ == "__main__":
    test_bink_probe()
    test_rle_roundtrip()
    test_bkr_roundtrip()
    print("bink_format_test: PASS")
