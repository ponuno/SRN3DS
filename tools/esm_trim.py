"""Trim a TES5 master down to one cell plus the records it needs (PC side).

This is the first "PC prepares the data" step of `docs/NATIVE_LOADER_PLAN.md`:
the console should not walk 249 MB of `Skyrim.esm` to enter one interior.  The
tool copies the TES4 header, keeps the requested cell and its references with
stable FormIDs, their base objects, the worldspace of a door destination, and a
small allow-list of global record types (GMST/GLOB/RACE/CLAS), and rebuilds the
GRUP tree with corrected sizes.  Everything else is dropped.

Compressed records are copied verbatim (no decompression).  No record is
invented and no FormID is renumbered, so scripts, doors and saves keep the same
identities as on the PC.

Usage:
  python tools/esm_trim.py D:/Skyrim/Data/Skyrim.esm \
      --cell RiverwoodSleepingGiantInn --out D:/tmp/Skyrim_trim.esm
"""
import argparse
import mmap
import struct
import sys

sys.stdout.reconfigure(encoding="utf-8", errors="replace")
HEADER = 24
DEFAULT_KEEP = ("GMST", "GLOB", "RACE", "CLAS", "WRLD")


class Node:
    __slots__ = ("data", "consumed")

    def __init__(self, data, consumed):
        self.data = data          # filtered bytes, or None when dropped
        self.consumed = consumed  # bytes read from the source


def zstr(b):
    return b.split(b"\0")[0].decode("latin-1", "replace")


def subrecords(buf):
    p, end = 0, len(buf)
    while p + 6 <= end:
        sig = buf[p:p + 4]
        size = struct.unpack_from("<H", buf, p + 4)[0]
        sp = p + 6
        if sp + size > end:
            return
        yield sig, buf[sp:sp + size]
        p = sp + size


def record_body(d, body, rsize, flags):
    """Decompress a record body when the compressed flag (0x40000) is set.

    The on-disk payload then starts with a u32 uncompressed size followed by a
    zlib stream.  Both CELL and placed references use this; parsing raw bytes
    for a compressed REFR silently loses NAME/XTEL.
    """
    raw = bytes(d[body:body + rsize])
    if flags & 0x40000 and len(raw) > 4:
        try:
            import zlib
            return zlib.decompress(raw[4:])
        except Exception:
            return b""
    return raw


def cell_records(d):
    """Return (cell_id, ref_ids) for the requested editor id, plus ref data."""
    pos = HEADER + struct.unpack_from("<I", d, 4)[0]
    cells = {}
    refs = {}
    cur = None
    end = len(d)
    stack = []
    while pos + HEADER <= end:
        while stack and pos >= stack[-1]:
            stack.pop()
        sig = d[pos:pos + 4]
        rsize, flags, fid = struct.unpack_from("<III", d, pos + 4)
        if sig == b"GRUP":
            stack.append(pos + rsize)
            pos += HEADER
            continue
        body = pos + HEADER
        if sig == b"CELL":
            raw = record_body(d, body, rsize, flags)
            edid = None
            interior = 0
            for ssig, s in subrecords(raw):
                if ssig == b"EDID":
                    edid = zstr(s)
                elif ssig == b"DATA" and len(s) >= 2:
                    interior = struct.unpack_from("<H", s, 0)[0] & 1
            if edid:
                cells[fid] = (edid, interior)
            cur = fid
        elif sig in (b"REFR", b"ACHR", b"ACRE") and cur is not None:
            base = tele = None
            for ssig, s in subrecords(record_body(d, body, rsize, flags)):
                if ssig == b"NAME" and len(s) >= 4:
                    base = struct.unpack_from("<I", s, 0)[0]
                elif ssig == b"XTEL" and len(s) >= 4:
                    tele = struct.unpack_from("<I", s, 0)[0]
            refs[fid] = (cur, base, tele)
        pos = body + rsize
    return cells, refs


def owner_cell(refs, rid):
    return refs.get(rid, (None, None, None))[0]


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("plugin")
    ap.add_argument("--cell", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--keep-sig", default=",".join(DEFAULT_KEEP))
    ap.add_argument("--keep-form", action="append", default=[], metavar="FORMID",
                    help="extra FormID to keep (hex, e.g. 0x7); a kept reference also keeps its base")
    args = ap.parse_args()

    fh = open(args.plugin, "rb")
    d = mmap.mmap(fh.fileno(), 0, access=mmap.ACCESS_READ)
    if d[:4] != b"TES4":
        raise SystemExit("not a TES4/TES5 plugin")

    cells, refs = cell_records(d)
    target = None
    for fid, (edid, interior) in cells.items():
        if edid.lower() == args.cell.lower():
            target = fid
            break
    if target is None:
        raise SystemExit("cell not found: %s" % args.cell)

    keep = {target}
    # bases and refs of the target cell
    for rid, (cell, base, tele) in refs.items():
        if cell != target:
            continue
        keep.add(rid)
        if base:
            keep.add(base)
        if tele:
            keep.add(tele)
            dest_cell = owner_cell(refs, tele)
            if dest_cell:
                keep.add(dest_cell)
                for rid2, (cell2, base2, tele2) in refs.items():
                    if cell2 == dest_cell and (rid2 == tele or base2):
                        if rid2 == tele:
                            keep.add(rid2)
                        if base2:
                            keep.add(base2)
    keep_sigs = {s.strip().encode("latin-1") for s in args.keep_sig.split(",") if s.strip()}
    # Extra roots such as the player NPC (0x7) and PlayerRef (0x14): the
    # start-cell gate places the player, and a trimmed master without those
    # forms made the engine dereference NULL right after 0x6982c0 resolved.
    for value in args.keep_form:
        fid = int(value, 16)
        keep.add(fid)
        rec = refs.get(fid)
        if rec and rec[1]:
            keep.add(rec[1])

    def copy_node(pos, end):
        sig = d[pos:pos + 4]
        rsize, flags, fid = struct.unpack_from("<III", d, pos + 4)
        if sig == b"GRUP":
            children = []
            p = pos + HEADER
            gend = pos + rsize
            if gend > end or gend < p:
                return Node(None, end - pos)
            while p < gend:
                child = copy_node(p, gend)
                p += child.consumed
                if child.data is not None:
                    children.append(child.data)
            body = b"".join(children)
            head = b"GRUP" + struct.pack("<I", HEADER + len(body)) + d[pos + 8:pos + HEADER]
            return Node(head + body, rsize)
        consumed = HEADER + rsize
        if fid in keep or sig in keep_sigs:
            return Node(bytes(d[pos:pos + consumed]), consumed)
        return Node(None, consumed)

    out = bytearray()
    tes_size = struct.unpack_from("<I", d, 4)[0]
    out += d[:HEADER + tes_size]
    pos = HEADER + tes_size
    n = 0
    while pos + HEADER <= len(d):
        node = copy_node(pos, len(d))
        if node.data is not None:
            out += node.data
            n += 1
        pos += node.consumed

    open(args.out, "wb").write(out)
    print("wrote %s: %d top-level node(s), %d bytes (from %d)" %
          (args.out, n, len(out), len(d)))
    print("kept cell %08x, %d refs, %d keep ids" %
          (target, sum(1 for r, (c, _, _) in refs.items() if c == target), len(keep)))


if __name__ == "__main__":
    main()
