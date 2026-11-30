#!/usr/bin/env python3
"""Extract selected files (or whole folders) from TES5 BSA archives.

PC side of `docs/NATIVE_LOADER_PLAN.md`: the console should read a small,
engine-independent package, not walk a 1.5 GB archive.  This tool also gives a
clean A/B for the port: serve the cell's resources as loose files and the
engine's own BSA reader drops out of the path.

Read-only for the archives; the destination is created below --out.  The
parser is the same one used by tools/bsa_index_mem.py.

Usage:
  python tools/bsa_extract.py --data E:/harness_skyrim/Data --out OUT \
      --prefix "interface\\" --prefix "shaders\\" --prefix "meshes\\clutter\\doors\\"
  python tools/bsa_extract.py ... --list-file resources.txt
"""
from __future__ import annotations

import argparse
import os
import struct
import sys
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bsa_index_mem import Archive  # noqa: E402

COMPRESSED_BIT = 0x40000000
OFFSET_MASK = 0x3FFFFFFF


def normalize(path: str) -> str:
    return path.strip("/\\").replace("/", "\\").lower()


def u32(b: bytes, o: int) -> int:
    return struct.unpack_from("<I", b, o)[0]


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--data", default=os.environ.get("TESV_DATA", ""),
                    help="Data directory that contains the .bsa files")
    ap.add_argument("--out", required=True, help="destination Data directory")
    ap.add_argument("--list-file", action="append", default=[],
                    help="text file with one archive-relative path per line")
    ap.add_argument("--prefix", action="append", default=[],
                    help="extract every path under this prefix (case-insensitive)")
    ap.add_argument("--all", action="store_true", help="extract every file")
    args = ap.parse_args()

    data = args.data
    if not data or not os.path.isdir(data):
        ap.error("--data must be an existing Data directory")
    bsas = sorted(
        (os.path.join(data, n) for n in os.listdir(data)
         if n.lower().endswith(".bsa")),
        key=lambda p: os.path.getsize(p))
    if not bsas:
        ap.error(f"no .bsa under {data}")

    wanted = set()
    for lf in args.list_file:
        with open(lf, encoding="utf-8-sig", errors="replace") as f:
            for line in f:
                line = line.strip()
                if line and not line.startswith("#"):
                    wanted.add(normalize(line))
    prefixes = tuple(normalize(p) for p in args.prefix)

    index = {}
    archives = []
    for path in bsas:
        arch = Archive(path)
        archives.append(arch)
        for entry, name in zip(arch.records, arch.paths):
            key = normalize(name)
            index.setdefault(key, (arch, entry))

    def selected(key: str) -> bool:
        return args.all or key in wanted or any(key.startswith(p) for p in prefixes)

    keys = sorted(k for k in index if selected(k))
    if not keys:
        print("nothing selected", file=sys.stderr)
        return 2

    out_root = args.out
    total = 0
    failed = 0
    hands = {}
    for key in keys:
        arch, (h, size, off_field, _fi, _fname) = index[key]
        # Retail v104 archives mark compression at the *archive* level (0x4).
        # The 0x40000000 bit is NOT a per-file flag here: Textures.bsa is
        # 1.39 GB, so that bit is real offset data (0x4CD31EA9 is a valid
        # record offset whose payload starts with the embedded name).
        off = off_field
        compressed = bool(arch.flags & 0x4)
        f = hands.get(arch.path)
        if f is None:
            f = open(arch.path, "rb")
            hands[arch.path] = f
        try:
            f.seek(off)
            data_off = off
            data_size = size
            if arch.embedded:
                # v104 embedded-name archives store the length-prefixed name
                # at the record offset; the file data starts after it and the
                # record size includes the name.  Reading from `off` wrote the
                # name prefix into every extracted NIF/DDS.
                nb = f.read(1)
                if len(nb) != 1 or nb[0] == 0 or 1 + nb[0] > size:
                    raise ValueError("bad embedded name")
                data_off = off + 1 + nb[0]
                data_size = size - (1 + nb[0])
            f.seek(data_off)
            stored = f.read(data_size)
            if len(stored) != data_size:
                raise ValueError(f"short read {len(stored)}/{data_size}")
            if compressed:
                if data_size < 4:
                    raise ValueError("compressed entry has no original size")
                original = u32(stored, 0)
                raw = zlib.decompress(stored[4:])
                if len(raw) != original:
                    raise ValueError(f"inflate {len(raw)} != {original}")
            else:
                raw = stored
        except Exception as exc:  # noqa: BLE001 - report the file and continue
            print(f"MISS {key} ({arch.name}): {exc}", file=sys.stderr)
            failed += 1
            continue
        dest = os.path.join(out_root, *key.split("\\"))
        os.makedirs(os.path.dirname(dest), exist_ok=True)
        with open(dest, "wb") as w:
            w.write(raw)
        total += len(raw)

    for f in hands.values():
        f.close()
    print(f"extracted {len(keys) - failed}/{len(keys)} files, {total} bytes "
          f"from {len(archives)} archives to {out_root}")
    missing = sorted(wanted - set(index)) if wanted else []
    if missing:
        print(f"not in any archive: {len(missing)}", file=sys.stderr)
        for key in missing[:20]:
            print(f"  {key}", file=sys.stderr)
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
