"""Read-only scan of the retail TESV.exe for D3D9 device-vtable call sites.

Purpose: answer "does the guest ever call SetVertexShaderConstantF, and where?"
without running the engine.  It parses the PE32 headers with the standard
library, maps VA<->file offset through the section table, and scans .text for
`call dword ptr [reg+disp32]` (`FF /2`, ModRM mod=10, rm != 4).  A disp32 that
equals 4*N is reported by the D3D9 IDirect3DDevice9 slot name N.

Slot numbers are the real d3d9.h vtable order, which is also the order of
`slot_names[DEVICE]` in source/d3d9_com.c: CreateVertexShader=91,
SetVertexShader=92, SetVertexShaderConstantF=94, SetPixelShaderConstantF=112,
DrawPrimitive=81, CreateStateBlock=59, SetTransform=44,
SetTextureStageState=67, SetFVF=89, SetVertexDeclaration=87.

Note the scan is a *byte pattern* scan: `call [reg+0x178]` is also legal on an
unrelated object whose field happens to sit at that offset.  Every hit is
therefore printed with a short backwards disassembly context so the caller can
be checked by hand (look for `mov reg,[dev]` / `mov reg,[reg]` before the
`call`).

Usage:
  python tools/analysis/menu_vs_constants_scan.py --slots 94,81,59,44
  python tools/analysis/menu_vs_constants_scan.py --slots 94 --at 0x00e00000 0x00e10000
  python tools/analysis/menu_vs_constants_scan.py --window 0x00f80000 0x00f8d000
  python tools/analysis/menu_vs_constants_scan.py --dis 0x00f88350 0x00f88420

Read-only: it never writes to the image or to any source file.
"""
import argparse
import os
import struct
import sys
from pathlib import Path

DEFAULT_PE = os.environ.get("TESV_PE", r"C:\skyr\TESV.exe")

DEVICE = [
    "QueryInterface", "AddRef", "Release", "TestCooperativeLevel",
    "GetAvailableTextureMem", "EvictManagedResources", "GetDirect3D",
    "GetDeviceCaps", "GetDisplayMode", "GetCreationParameters",
    "SetCursorProperties", "SetCursorPosition", "ShowCursor",
    "CreateAdditionalSwapChain", "GetSwapChain", "GetNumberOfSwapChains",
    "Reset", "Present", "GetBackBuffer", "GetRasterStatus", "SetDialogBoxMode",
    "SetGammaRamp", "GetGammaRamp", "CreateTexture", "CreateVolumeTexture",
    "CreateCubeTexture", "CreateVertexBuffer", "CreateIndexBuffer",
    "CreateRenderTarget", "CreateDepthStencilSurface", "UpdateSurface",
    "UpdateTexture", "GetRenderTargetData", "GetFrontBufferData", "StretchRect",
    "ColorFill", "CreateOffscreenPlainSurface", "SetRenderTarget",
    "GetRenderTarget", "SetDepthStencilSurface", "GetDepthStencilSurface",
    "BeginScene", "EndScene", "Clear", "SetTransform", "GetTransform",
    "MultiplyTransform", "SetViewport", "GetViewport", "SetMaterial",
    "GetMaterial", "SetLight", "GetLight", "LightEnable", "GetLightEnable",
    "SetClipPlane", "GetClipPlane", "SetRenderState", "GetRenderState",
    "CreateStateBlock", "BeginStateBlock", "EndStateBlock", "SetClipStatus",
    "GetClipStatus", "GetTexture", "SetTexture", "GetTextureStageState",
    "SetTextureStageState", "GetSamplerState", "SetSamplerState",
    "ValidateDevice", "SetPaletteEntries", "GetPaletteEntries",
    "SetCurrentTexturePalette", "GetCurrentTexturePalette", "SetScissorRect",
    "GetScissorRect", "SetSoftwareVertexProcessing",
    "GetSoftwareVertexProcessing", "SetNPatchMode", "GetNPatchMode",
    "DrawPrimitive", "DrawIndexedPrimitive", "DrawPrimitiveUP",
    "DrawIndexedPrimitiveUP", "ProcessVertices", "CreateVertexDeclaration",
    "SetVertexDeclaration", "GetVertexDeclaration", "SetFVF", "GetFVF",
    "CreateVertexShader", "SetVertexShader", "GetVertexShader",
    "SetVertexShaderConstantF", "GetVertexShaderConstantF",
    "SetVertexShaderConstantI", "GetVertexShaderConstantI",
    "SetVertexShaderConstantB", "GetVertexShaderConstantB",
    "SetStreamSource", "GetStreamSource", "SetStreamSourceFreq",
    "GetStreamSourceFreq", "SetIndices", "GetIndices", "CreatePixelShader",
    "SetPixelShader", "GetPixelShader", "SetPixelShaderConstantF",
    "GetPixelShaderConstantF", "SetPixelShaderConstantI",
    "GetPixelShaderConstantI", "SetPixelShaderConstantB",
    "GetPixelShaderConstantB", "DrawRectPatch", "DrawTriPatch", "DeletePatch",
    "CreateQuery",
]

STATEBLOCK = ["QueryInterface", "AddRef", "Release", "GetDevice", "Capture",
              "Apply"]


class PE:
    def __init__(self, path):
        self.path = str(path)
        self.data = Path(path).read_bytes()
        d = self.data
        if d[:2] != b"MZ":
            raise SystemExit("not a PE: %s" % path)
        e_lfanew = struct.unpack_from("<I", d, 0x3C)[0]
        if d[e_lfanew:e_lfanew + 4] != b"PE\0\0":
            raise SystemExit("not a PE32 image")
        self.coff = e_lfanew + 4
        nsec, = struct.unpack_from("<H", d, self.coff + 2)
        opt_size, = struct.unpack_from("<H", d, self.coff + 16)
        opt = self.coff + 20
        magic, = struct.unpack_from("<H", d, opt)
        self.base, = struct.unpack_from("<I", d, opt + 28)
        if magic != 0x10B:
            raise SystemExit("expected PE32 (magic 0x10b), got 0x%x" % magic)
        self.sections = []
        s = opt + opt_size
        for i in range(nsec):
            name = d[s:s + 8].rstrip(b"\0").decode("ascii", "replace")
            vsize, vaddr, rsize, rptr = struct.unpack_from("<IIII", d, s + 8)
            self.sections.append((name, vsize, vaddr, rsize, rptr))
            s += 40

    def off(self, va):
        rva = va - self.base
        for name, vsize, vaddr, rsize, rptr in self.sections:
            if vaddr <= rva < vaddr + max(vsize, rsize):
                return rptr + (rva - vaddr)
        raise SystemExit("VA %08x is outside every section" % va)

    def text(self):
        for name, vsize, vaddr, rsize, rptr in self.sections:
            if name == ".text":
                return self.base + vaddr, rsize, rptr
        raise SystemExit("no .text section")

    def disasm(self, lo, hi):
        from capstone import Cs, CS_ARCH_X86, CS_MODE_32
        md = Cs(CS_ARCH_X86, CS_MODE_32)
        md.detail = True
        o = self.off(lo)
        code = self.data[o:o + (hi - lo)]
        for ins in md.disasm(code, lo):
            print("%08x: %-20s %-6s %s" % (ins.address, ins.bytes.hex(),
                                           ins.mnemonic, ins.op_str))


def slot_name(disp, kind):
    if disp % 4:
        return None
    n = disp // 4
    table = DEVICE if kind == "device" else STATEBLOCK
    if 0 <= n < len(table):
        return "%s#%d" % (table[n], n)
    return None


def scan(pe, slots, lo=None, hi=None, ctx=14):
    text_lo, text_size, rptr = pe.text()
    if lo is None:
        lo, hi = text_lo, text_lo + text_size
    data = pe.data
    by_disp = {4 * s: s for s in slots}
    hits = []
    off_lo, off_hi = pe.off(lo), pe.off(hi - 1) + 1
    for o in range(off_lo, off_hi - 6):
        if data[o] != 0xFF:
            continue
        modrm = data[o + 1]
        if (modrm & 0xF8) != 0x90:      # mod=10, /2 (near call), no SIB
            continue
        disp, = struct.unpack_from("<i", data, o + 2)
        n = by_disp.get(disp)
        if n is None:
            continue
        hits.append((text_lo + (o - rptr), n))
    print("scanned %08x..%08x: %d candidate call site(s)" %
          (lo, hi, len(hits)))
    for va, n in hits:
        print("\n%08x  [reg+0x%x] -> device slot %d %s" %
              (va, 4 * (n or 0), n, DEVICE[n]))
        if ctx:
            start = max(lo, va - ctx * 6)
            pe.disasm(start, va + 6)


def scan_movcall(pe, slots, lo=None, hi=None, ctx=16, span=32):
    """Find `mov reg,[vtbl+4*slot] ... call reg` (the MSVC COM-call shape).

    source/d3d9_com.c's device vtable order is the real d3d9.h order, so a
    disp32 equal to 4*slot with a `call <same reg>` a few instructions later is
    a device call.  Field loads on unrelated structs at the same offset are
    possible; the printed context makes the object pointer visible.
    """
    text_lo, text_size, rptr = pe.text()
    if lo is None:
        lo, hi = text_lo, text_lo + text_size
    data = pe.data
    wants = {4 * s: s for s in slots}
    off_lo, off_hi = pe.off(lo), pe.off(hi - 1) + 1
    hits = []
    for o in range(off_lo, off_hi - 6):
        if data[o] != 0x8B:                     # mov r32, r/m32
            continue
        modrm = data[o + 1]
        if (modrm & 0xC0) != 0x80 or (modrm & 0x07) == 4:
            continue
        disp, = struct.unpack_from("<i", data, o + 2)
        n = wants.get(disp)
        if n is None:
            continue
        reg = (modrm >> 3) & 7
        if call_reg_within(pe, o + 6, reg, span):
            hits.append((text_lo + (o - rptr), n, reg))
    print("scanned %08x..%08x: %d mov/call candidate(s)" % (lo, hi, len(hits)))
    for va, n, reg in hits:
        print("\n%08x  mov r%d,[reg+0x%x] -> device slot %d %s" %
              (va, reg, 4 * n, n, DEVICE[n]))
        if ctx:
            pe.disasm(max(lo, va - ctx * 4), va + span)


def call_reg_within(pe, off, reg, span):
    try:
        from capstone import Cs, CS_ARCH_X86, CS_MODE_32
        from capstone.x86 import X86_OP_REG
    except ImportError:
        return False
    md = Cs(CS_ARCH_X86, CS_MODE_32)
    md.detail = True
    code = pe.data[off:off + span]
    for ins in md.disasm(code, 0):
        if ins.mnemonic == "call" and ins.operands and \
                ins.operands[0].type == X86_OP_REG and \
                ins.reg_name(ins.operands[0].reg) == REG32[reg]:
            return True
        if ins.mnemonic in ("ret", "jmp"):
            return False
    return False


REG32 = ("eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi")


def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument("--pe", default=DEFAULT_PE)
    ap.add_argument("--slots", default="")
    ap.add_argument("--at", nargs=2, type=lambda s: int(s, 0))
    ap.add_argument("--window", nargs=2, type=lambda s: int(s, 0))
    ap.add_argument("--dis", nargs=2, type=lambda s: int(s, 0))
    ap.add_argument("--ctx", type=int, default=14)
    ap.add_argument("--movcall", action="store_true",
                    help="scan the MSVC 'mov reg,[vtbl+disp]; call reg' shape")
    a = ap.parse_args(argv[1:])
    if not Path(a.pe).exists():
        sys.exit("missing PE: %s (set TESV_PE or --pe)" % a.pe)
    pe = PE(a.pe)
    if a.dis:
        pe.disasm(a.dis[0], a.dis[1])
        return 0
    slots = [int(x, 0) for x in a.slots.split(",") if x.strip()] or [94]
    lo, hi = None, None
    if a.at:
        lo, hi = a.at
    elif a.window:
        lo, hi = a.window
    if a.movcall:
        scan_movcall(pe, slots, lo, hi, a.ctx)
        return 0
    scan(pe, slots, lo, hi, a.ctx)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
