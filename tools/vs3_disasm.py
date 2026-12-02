#!/usr/bin/env python3
"""Small vs_3_0 (D3D9 SM3 token stream) disassembler for host-side evidence.

Reads DWORD token lines from a log (``[menu-vs]   <hex words...>``) or a raw
``.vs``/``.bin`` file and prints declarations, instructions and the source
registers each write depends on.  No game data is embedded; the input is a
bytecode dump captured from a run.

Usage::

    python tools/vs3_disasm.py E:\\...\\hostvs3.err.log
    python tools/vs3_disasm.py some_shader.bin
"""
from __future__ import annotations

import re
import struct
import sys

COMMENT = 0xFFFE
END = 0xFFFF
PHASE = 0xFFFD

OPS = {
    0x00: "nop", 0x01: "mov", 0x02: "add", 0x03: "sub", 0x04: "mad",
    0x05: "mul", 0x06: "rcp", 0x07: "rsq", 0x08: "dp3", 0x09: "dp4",
    0x0A: "min", 0x0B: "max", 0x0C: "slt", 0x0D: "sge", 0x0E: "exp",
    0x0F: "log", 0x10: "lit", 0x11: "dst", 0x12: "lrp", 0x13: "frc",
    0x14: "m4x4", 0x15: "m4x3", 0x16: "m3x4", 0x17: "m3x3", 0x18: "m3x2",
    0x19: "call", 0x1A: "callnz", 0x1B: "loop", 0x1C: "ret", 0x1D: "endloop",
    0x1E: "label", 0x1F: "dcl", 0x20: "pow", 0x21: "crs", 0x22: "sgn",
    0x23: "abs", 0x24: "nrm", 0x25: "sincos", 0x26: "rep", 0x27: "endrep",
    0x28: "if", 0x29: "ifc", 0x2A: "else", 0x2B: "endif", 0x2C: "break",
    0x2D: "breakc", 0x2E: "mova", 0x2F: "defb", 0x30: "defi",
    0x40: "texcoord", 0x41: "texkill", 0x42: "tex", 0x43: "texbem",
    0x44: "texbeml", 0x45: "texreg2ar", 0x46: "texreg2gb",
    0x47: "texm3x2pad", 0x48: "texm3x2tex", 0x49: "texm3x3pad",
    0x4A: "texm3x3tex", 0x4C: "texm3x3spec", 0x4D: "texm3x3vspec",
    0x4E: "expp", 0x4F: "logp", 0x50: "cnd", 0x51: "def",
    0x52: "texreg2rgb", 0x53: "texdp3tex", 0x54: "texm3x2depth",
    0x55: "texdp3", 0x56: "texm3x3", 0x57: "texdepth", 0x58: "cmp",
    0x59: "bem", 0x5A: "dp2add", 0x5B: "dsx", 0x5C: "dsy",
    0x5D: "texldd", 0x5E: "setp", 0x5F: "texldl", 0x60: "breakp",
}

REGTYPE = {0: "r", 1: "v", 2: "c", 3: "a", 4: "oRast", 5: "oAttr",
           6: "o", 7: "cint", 8: "oC", 9: "oDepth", 10: "s", 11: "c2",
           12: "c3", 13: "c4", 14: "b", 15: "aL"}

USAGE = {0: "position", 1: "blendweight", 2: "blendindices", 3: "normal",
         4: "psize", 5: "texcoord", 6: "tangent", 7: "binormal",
         8: "tessfactor", 9: "positiont", 10: "color", 11: "fog",
         12: "depth", 13: "sample"}


def swizzle_name(s: int) -> str:
    if s == 0xE4:
        return ""
    comp = "xyzw"
    return "." + "".join(comp[(s >> (2 * i)) & 3] for i in range(4))


def src_mod_name(m: int) -> str:
    return {0: "", 1: "-", 2: "", 3: "-", 4: "", 5: "-", 6: "",
            7: "", 8: "abs(", 9: "-abs("}.get(m, "")


def read_reg(word: int, dst: bool) -> str:
    num = word & 0x7FF
    rel = (word >> 13) & 1
    rtype = (word >> 28) & 7
    name = REGTYPE.get(rtype, "r?%d" % rtype)
    text = "%s%d" % (name, num)
    if rel:
        text += "[aL]"
    if dst:
        mask = (word >> 16) & 0xF
        if mask not in (0, 0xF):
            text += "." + "".join(c for i, c in enumerate("xyzw") if mask & (1 << i))
        mod = (word >> 20) & 0xF
        shift = (word >> 24) & 0xF
        if mod == 1:
            text = "_sat " + text
        elif mod:
            text = "_mod%d " % mod + text
        if shift:
            text = text + "*2^" + str(shift)
    else:
        text = src_mod_name((word >> 24) & 0xF) + text
        text += swizzle_name((word >> 16) & 0xFF)
    return text


def parse_words(line_text: str) -> list[int]:
    return [int(tok, 16) for tok in line_text.split()]


def disassemble(words: list[int]) -> None:
    if not words:
        return
    print("version=0x%08x words=%d" % (words[0], len(words)))
    i = 1
    while i < len(words):
        token = words[i]
        op = token & 0xFFFF
        if op == END:
            print("  end")
            i += 1
            break
        if op == COMMENT:
            skip = (token >> 16) & 0x7FFF
            body = words[i + 1:i + 1 + skip]
            if body and body[0] == 0x42415443:  # CTAB
                # CTAB: fourcc, size, creator offset? The fourcc and the
                # creator string are enough to identify the compiler.
                blob = b"".join(struct.pack("<I", w) for w in body)
                text = blob[4:].decode("latin-1", "replace")
                printable = "".join(ch if 32 <= ord(ch) < 127 else " " for ch in text)
                print("  comment CTAB %s" % " ".join(printable.split())[:120])
            else:
                print("  comment %d words" % skip)
            i += skip + 1
            continue
        if op == PHASE:
            print("  phase")
            i += 1
            continue
        total = 1 + ((token >> 24) & 0xF)
        if i + total > len(words):
            print("  <truncated at word %d: needs %d, have %d>"
                  % (i, total, len(words) - i))
            break
        name = OPS.get(op)
        if name is None:
            print("  ??? 0x%02x (len %d)" % (op, total))
            i += total
            continue
        if op == 0x1F and total == 3:  # dcl
            decl = words[i + 1]
            usage = decl & 0x1F
            index = (decl >> 16) & 0xF
            print("  dcl %s%d %s" % (USAGE.get(usage, "usage%d" % usage),
                                     index, read_reg(words[i + 2], True)))
        elif op == 0x51:  # def
            const = read_reg(words[i + 1], True)
            if i + 6 > len(words):
                print("  def %s = <truncated>" % const)
            else:
                vals = struct.unpack("<4f", struct.pack("<4I", *words[i + 2:i + 6]))
                print("  def %s = (%.6g, %.6g, %.6g, %.6g)" % ((const,) + vals))
        else:
            ops = [read_reg(w, False) for w in words[i + 2:i + total]]
            if total >= 2:
                print("  %-8s %s, %s" % (name, read_reg(words[i + 1], True),
                                        ", ".join(ops)))
            else:
                print("  %s" % name)
        i += total


def main() -> int:
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    path = sys.argv[1]
    with open(path, "rb") as handle:
        head = handle.read(4)
    if head[:2] in (b"ff", b"0x") or path.lower().endswith((".log", ".txt")):
        current = None
        with open(path, "r", encoding="utf-8", errors="replace") as handle:
            for line in handle:
                match = re.search(r"\[menu-vs\]\s+((?:[0-9a-fA-F]{8}\s*)+)$", line)
                if match and not line.lstrip().startswith("[menu-vs] unsafe"):
                    words = parse_words(match.group(1))
                    if current is not None:
                        print("\n--- member ---")
                    current = disassemble(words)
        return 0
    data = open(path, "rb").read()
    if head == b"DXBC":
        print("DXBC container; not a raw token stream")
        return 1
    words = list(struct.unpack("<%dI" % (len(data) // 4), data[:len(data) // 4 * 4]))
    disassemble(words)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
