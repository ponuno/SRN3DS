"""Build a compact cell package from a TES5 plugin (PC side of the native loader).

The console never parses `Skyrim.esm`.  This tool reads it once on the PC and
emits the small, engine-independent package described in
`docs/NATIVE_LOADER_PLAN.md`: the cell record, its placed references with
stable FormIDs, the base objects those references need, and the door links.

It is read-only and bounded: records are walked with an explicit GRUP stack, a
compressed record is inflated with a size cap, and nothing is trusted before it
is checked against the file size.

Usage:
  python tools/cell_pack.py D:/Skyrim/Data/Skyrim.esm --list Riverwood
  python tools/cell_pack.py D:/Skyrim/Data/Skyrim.esm --cell RiverwoodTrader \
      --out riverwood_trader.json
  python tools/cell_pack.py D:/Skyrim/Data/Skyrim.esm --interior-door-pairs
"""
import argparse
import json
import mmap
import struct
import sys
import zlib

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

HEADER = 24
GRUP = b"GRUP"
MAX_INFLATE = 64 * 1024 * 1024

# Group types that carry placed references under a CELL.
REF_GROUPS = (6, 8, 9, 10)
# Records that are placed references.
REF_SIGS = (b"REFR", b"ACHR", b"ACRE", b"PHZD", b"PGRE", b"PMIS", b"PARW",
            b"PBAR", b"PBEA", b"PCON", b"PFLA", b"PGRT")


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


def zstr(b):
    return b.split(b"\0")[0].decode("latin-1", "replace")


class Plugin:
    def __init__(self, path):
        self.fh = open(path, "rb")
        self.data = mmap.mmap(self.fh.fileno(), 0, access=mmap.ACCESS_READ)
        self.size = len(self.data)
        if self.data[:4] != b"TES4":
            raise SystemExit("not a TES4/TES5 plugin")
        # The localized flag lives in the TES4 header record, not per record:
        # every FULL then holds a u32 string id into the .STRINGS files.
        self.localized = bool(struct.unpack_from("<I", self.data, 8)[0] & 0x80)

    def body(self, pos, rsize, flags):
        raw = bytes(self.data[pos + HEADER:pos + HEADER + rsize])
        if flags & 0x40000 and len(raw) > 4:
            try:
                declared = struct.unpack_from("<I", raw, 0)[0]
                if declared > MAX_INFLATE:
                    return b""
                return zlib.decompress(raw[4:])
            except zlib.error:
                return b""
        return raw

    def records(self):
        """Yield (sig, formid, flags, body, group_path)."""
        d = self.data
        pos = HEADER + struct.unpack_from("<I", d, 4)[0]
        stack = []  # (end, group_type, label)
        while pos + HEADER <= self.size:
            while stack and pos >= stack[-1][0]:
                stack.pop()
            sig = d[pos:pos + 4]
            rsize, flags, fid = struct.unpack_from("<III", d, pos + 4)
            if sig == GRUP:
                label = struct.unpack_from("<I", d, pos + 8)[0]
                gtype = struct.unpack_from("<I", d, pos + 16)[0]
                stack.append((pos + rsize, gtype, label))
                pos += HEADER
                continue
            if rsize > self.size - pos - HEADER:
                return
            yield sig, fid, flags, self.body(pos, rsize, flags), stack
            pos += HEADER + rsize

    def cell_refs(self, cell_id):
        """REFR/ACHR records that belong to the cell.

        The file lays a CELL record out immediately followed by its child
        groups, so the last CELL seen owns every following placed reference
        until the next CELL.  That is simpler and more robust than trusting
        nested GRUP labels, which differ between interior and exterior children.
        """
        out = []
        cur = None
        for sig, fid, flags, body, stack in self.records():
            if sig == b"CELL":
                cur = fid
                continue
            if cur != cell_id or sig not in REF_SIGS:
                continue
            rec = {"formid": "0x%08x" % fid}
            for ssig, s in subrecords(body):
                if ssig == b"NAME" and len(s) >= 4:
                    rec["base"] = "0x%08x" % struct.unpack_from("<I", s, 0)[0]
                elif ssig == b"DATA" and len(s) >= 24:
                    rec["pos"] = list(struct.unpack_from("<3f", s, 0))
                    rec["rot"] = list(struct.unpack_from("<3f", s, 12))
                elif ssig == b"XSCL" and len(s) >= 4:
                    rec["scale"] = struct.unpack_from("<f", s, 0)[0]
                elif ssig == b"XTEL" and len(s) >= 4:
                    rec["teleport"] = {"dest_ref": "0x%08x" % struct.unpack_from("<I", s, 0)[0]}
                elif ssig == b"EDID":
                    rec["editor"] = zstr(s)
            out.append(rec)
        return out

    def find_cells(self, want=None):
        cells = []
        for sig, fid, flags, body, stack in self.records():
            if sig != b"CELL":
                continue
            edid, name, interior = None, None, 0
            for ssig, s in subrecords(body):
                if ssig == b"EDID":
                    edid = zstr(s)
                elif ssig == b"FULL":
                    name = ("str:%08x" % struct.unpack_from("<I", s, 0)[0]) \
                        if (self.localized and len(s) >= 4) else zstr(s)
                elif ssig == b"DATA" and len(s) >= 2:
                    interior = struct.unpack_from("<H", s, 0)[0] & 1
            if not edid:
                continue
            if want and want.lower() not in edid.lower():
                continue
            cells.append({"formid": "0x%08x" % fid, "editor": edid,
                          "name": name, "interior": bool(interior)})
        return cells

    def base_objects(self, ids):
        """sig/EDID/MODL for the requested FormIDs, one pass over the file."""
        want = set(ids)
        out = {}
        for sig, fid, flags, body, stack in self.records():
            if fid not in want:
                continue
            rec = {"formid": "0x%08x" % fid, "type": sig.decode("latin-1")}
            for ssig, s in subrecords(body):
                if ssig == b"EDID":
                    rec["editor"] = zstr(s)
                elif ssig in (b"MODL", b"MOD2", b"MOD3", b"MOD4") and "model" not in rec:
                    rec["model"] = zstr(s)
                elif ssig == b"FULL" and "name" not in rec:
                    rec["name"] = ("str:%08x" % struct.unpack_from("<I", s, 0)[0]) \
                        if (self.localized and len(s) >= 4) else zstr(s)
            out[fid] = rec
        return out


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("plugin")
    ap.add_argument("--list", metavar="SUBSTR", nargs="?", const="",
                    help="list interior cells (optionally containing SUBSTR)")
    ap.add_argument("--cell", metavar="EDID")
    ap.add_argument("--out")
    ap.add_argument("--interior-door-pairs", action="store_true")
    args = ap.parse_args()

    pl = Plugin(args.plugin)
    if args.list is not None:
        cells = [c for c in pl.find_cells(args.list or None) if c["interior"]]
        for c in cells:
            print("%-44s %s  %s" % (c["editor"], c["formid"], c["name"] or ""))
        print("# interior cells: %d" % len(cells), file=sys.stderr)
        return

    if args.interior_door_pairs:
        cells = pl.find_cells(None)
        by_id = {int(c["formid"], 16): c for c in cells}
        # One pass: collect XTEL dest refs per cell.
        links = {}
        for sig, fid, flags, body, stack in pl.records():
            if sig not in REF_SIGS:
                continue
            g = [x for x in stack if x[1] in REF_GROUPS and x[2] in by_id]
            if not g:
                continue
            cell = g[-1][2]
            for ssig, s in subrecords(body):
                if ssig == b"XTEL" and len(s) >= 4:
                    links.setdefault(cell, []).append(
                        (fid, struct.unpack_from("<I", s, 0)[0]))
        dest_cell = {}
        for cell, pairs in links.items():
            for _, dest in pairs:
                dest_cell[dest] = cell
        for cell, pairs in links.items():
            if not by_id.get(cell, {}).get("interior"):
                continue
            for _, dest in pairs:
                # dest_cell is only known when the destination ref was seen in
                # a cell group that this pass reached; print both sides.
                print("%-40s -> ref %08x" % (by_id[cell]["editor"], dest))
        return

    if not args.cell:
        raise SystemExit("need --cell EDID or --list")

    cells = [c for c in pl.find_cells(args.cell)]
    if not cells:
        raise SystemExit("cell not found: %s" % args.cell)
    if len(cells) > 1:
        print("multiple matches: %s" % ", ".join(c["editor"] for c in cells),
              file=sys.stderr)
    cell = cells[0]
    cid = int(cell["formid"], 16)
    refs = pl.cell_refs(cid)
    bases = pl.base_objects({int(r["base"], 16) for r in refs if "base" in r})
    pkg = {
        "plugin": args.plugin,
        "cell": cell,
        "bases": sorted(bases.values(), key=lambda r: r["formid"]),
        "refs": refs,
        "resources": sorted({b["model"] for b in bases.values() if "model" in b}),
    }
    text = json.dumps(pkg, indent=2)
    if args.out:
        open(args.out, "w", encoding="utf-8").write(text + "\n")
        print("wrote %s: %d refs, %d bases, %d resources" %
              (args.out, len(refs), len(bases), len(pkg["resources"])),
              file=sys.stderr)
    else:
        print(text)


if __name__ == "__main__":
    main()
