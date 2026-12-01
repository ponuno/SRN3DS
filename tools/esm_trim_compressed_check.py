#!/usr/bin/env python3
"""Check that both plugin body parsers decompress a compressed reference.

`tools/cell_pack.py::Plugin.body()` decompresses a record body when the 0x40000
flag is set.  `tools/esm_trim.py::record_body()` must do the same for
REFR/ACHR/ACRE, otherwise NAME/XTEL silently disappear from a compressed
reference and the trim can drop a base object or a door destination.

The test builds a synthetic compressed REFR (the vanilla Skyrim.esm only
compresses CELL records), then cross-checks every compressed reference found in
any extra plugins passed on the command line.

Usage: python tools/esm_trim_compressed_check.py [plugin.esm ...]
"""
from __future__ import annotations

import mmap
import os
import struct
import sys
import tempfile
import zlib

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import cell_pack
import esm_trim

HEADER = 24
NAME = 0x00029CB0
XTEL = 0x00013424
REFID = 0x00013419


def sub_name_tele(body):
    base = tele = None
    for sig, s in esm_trim.subrecords(body):
        if sig == b"NAME" and len(s) >= 4:
            base = struct.unpack_from("<I", s, 0)[0]
        elif sig == b"XTEL" and len(s) >= 4:
            tele = struct.unpack_from("<I", s, 0)[0]
    return base, tele


def synthetic_plugin(path):
    sub = (b"NAME" + struct.pack("<H", 4) + struct.pack("<I", NAME) +
           b"XTEL" + struct.pack("<H", 4) + struct.pack("<I", XTEL))
    packed = struct.pack("<I", len(sub)) + zlib.compress(sub)
    tes4 = struct.pack("<4sIIII", b"TES4", 0, 0, 0, 0) + b"\0" * 4
    rec = struct.pack("<4sIIII", b"REFR", len(packed), 0x40000, REFID, 0) + b"\0" * 4 + packed
    with open(path, "wb") as f:
        f.write(tes4 + rec)
    return len(tes4), len(packed), sub


def check_one(plugin, pos, rsize, flags, fid):
    body = pos + HEADER
    cp = plugin.body(pos, rsize, flags)
    et = esm_trim.record_body(plugin.data, body, rsize, flags)
    if cp != et:
        print("FAIL body mismatch FormID %08X (%d vs %d bytes)"
              % (fid, len(cp), len(et)))
        return 0, 0
    cps, ets = sub_name_tele(cp), sub_name_tele(et)
    if cps != ets:
        print("FAIL subrecord mismatch FormID %08X cell_pack=%r esm_trim=%r"
              % (fid, cps, ets))
        return 0, 0
    return 1, (1 if cps[0] is not None else 0)


def main():
    plugins = sys.argv[1:] or []
    tmpdir = tempfile.mkdtemp(prefix="esmtrim_")
    synth = os.path.join(tmpdir, "synthetic.esp")
    pos, rsize, sub = synthetic_plugin(synth)
    plugin = cell_pack.Plugin(synth)
    ok, named = check_one(plugin, pos, rsize, 0x40000, REFID)
    raw = sub_name_tele(bytes(plugin.data[pos + HEADER:pos + HEADER + rsize]))
    plugin.fh.close()
    if not ok or named != 1 or raw != (None, None):
        print("FAIL synthetic compressed REFR (raw parse %r)" % (raw,))
        return 1
    print("PASS synthetic compressed REFR: NAME=%08X XTEL=%08X, raw parse empty"
          % (NAME, XTEL))

    total = cross = 0
    for path in plugins:
        if not os.path.isfile(path):
            print("skip missing %s" % path)
            continue
        p = cell_pack.Plugin(path)
        d = p.data
        size = p.size
        at = HEADER + struct.unpack_from("<I", d, 4)[0]
        stack = []
        while at + HEADER <= size:
            while stack and at >= stack[-1]:
                stack.pop()
            sig = d[at:at + 4]
            rsize, flags, fid = struct.unpack_from("<III", d, at + 4)
            if sig == b"GRUP":
                stack.append(at + rsize)
                at += HEADER
                continue
            if rsize > size - at - HEADER:
                break
            if sig in (b"REFR", b"ACHR", b"ACRE") and (flags & 0x40000):
                ok, named = check_one(p, at, rsize, flags, fid)
                total += 1
                if not ok:
                    p.fh.close()
                    return 1
                cross += named
            at += HEADER + rsize
        p.fh.close()
    print("cross-checked %d compressed references in %d plugin(s) (%d named)"
          % (total, len(plugins), cross))
    print("PASS: compressed reference bodies parse identically")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
