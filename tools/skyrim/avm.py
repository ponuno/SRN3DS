"""AVM1/AS2 interpreter and timeline model for Skyrim Interface SWFs.

Pure-Python implementation of the ActionScript 1/2 virtual machine, the SWF
tag stream that feeds it, and a MovieClip display list.  It is intentionally
explicit about what it does not know: every unsupported action, property or
native method is recorded as ``unimplemented`` together with the source pc so
the probe can print a final inventory instead of silently dropping behaviour.

The module has no dependency on the retail data.  ``parse_swf`` accepts bytes
of an FWS/CWS movie; ``AVM`` executes it and exposes ``root`` for inspection or
rendering.
"""

from __future__ import annotations

import math
import random
import struct
import time
import zlib
from collections import OrderedDict


# --------------------------------------------------------------------------
# Values
# --------------------------------------------------------------------------
class _Undefined:
    _instance = None

    def __new__(cls):
        if cls._instance is None:
            cls._instance = super().__new__(cls)
        return cls._instance

    def __repr__(self):
        return "undefined"

    def __bool__(self):
        return False


UNDEFINED = _Undefined()


class AVMError(Exception):
    pass


class AVMThrow(Exception):
    def __init__(self, value):
        super().__init__(repr(value))
        self.value = value


class _Return(Exception):
    def __init__(self, value):
        self.value = value


class _Break(Exception):
    pass


def is_number(v):
    return isinstance(v, (int, float)) and not isinstance(v, bool)


def to_number(v):
    if v is UNDEFINED:
        return float("nan")
    if v is None:
        return 0.0
    if isinstance(v, bool):
        return 1.0 if v else 0.0
    if is_number(v):
        return float(v)
    if isinstance(v, str):
        s = v.strip()
        if not s:
            return 0.0
        try:
            if s.lower().startswith("0x"):
                return float(int(s, 16))
            return float(s)
        except ValueError:
            # AS2 accepts a numeric prefix ("12abc" -> 12)
            out = []
            for i, ch in enumerate(s):
                if ch in "+-.0123456789eE" and (i > 0 or ch not in "+-"):
                    out.append(ch)
                else:
                    break
            try:
                return float("".join(out))
            except ValueError:
                return float("nan")
    if isinstance(v, AVMObject):
        pv = v.to_primitive("number")
        if pv is not v:
            return to_number(pv)
    return float("nan")


def to_int32(v):
    n = to_number(v)
    if math.isnan(n) or math.isinf(n):
        return 0
    n = int(n) & 0xFFFFFFFF
    return n - 0x100000000 if n & 0x80000000 else n


def to_string(v):
    if v is UNDEFINED:
        return "undefined"
    if v is None:
        return "null"
    if isinstance(v, bool):
        return "true" if v else "false"
    if is_number(v):
        f = float(v)
        if math.isnan(f):
            return "NaN"
        if math.isinf(f):
            return "Infinity" if f > 0 else "-Infinity"
        if f == int(f) and abs(f) < 1e21:
            return str(int(f))
        return repr(f)
    if isinstance(v, str):
        return v
    if isinstance(v, AVMObject):
        pv = v.to_primitive("string")
        if pv is not v:
            return to_string(pv)
        return "[object Object]"
    return str(v)


def truthy(v):
    if v is UNDEFINED or v is None:
        return False
    if isinstance(v, bool):
        return v
    if is_number(v):
        f = float(v)
        return not (f == 0 or math.isnan(f))
    if isinstance(v, str):
        return v != ""
    return True


def loose_eq(a, b):
    if a is UNDEFINED and b is UNDEFINED:
        return True
    if a is None and b is None:
        return True
    if a is UNDEFINED or a is None or b is UNDEFINED or b is None:
        return False
    if type(a) is type(b) or (is_number(a) and is_number(b)):
        return a == b
    if isinstance(a, bool):
        return loose_eq(to_number(a), b)
    if isinstance(b, bool):
        return loose_eq(a, to_number(b))
    if is_number(a) and isinstance(b, str):
        return a == to_number(b)
    if isinstance(a, str) and is_number(b):
        return to_number(a) == b
    if isinstance(a, AVMObject):
        pa = a.to_primitive()
        if pa is not a:
            return loose_eq(pa, b)
    if isinstance(b, AVMObject):
        pb = b.to_primitive()
        if pb is not b:
            return loose_eq(a, pb)
    return a == b


def strict_eq(a, b):
    if is_number(a) and is_number(b):
        return float(a) == float(b)
    if type(a) is not type(b):
        return False
    if isinstance(a, AVMObject):
        return a is b
    return a == b


# --------------------------------------------------------------------------
# SWF binary parsing
# --------------------------------------------------------------------------
class BitReader:
    def __init__(self, data, pos=0):
        self.data = data
        self.pos = pos
        self.bit = 0
        self._cur = 0

    def align(self):
        self.bit = 0

    def ub(self, n):
        v = 0
        for _ in range(n):
            if self.bit == 0:
                if self.pos >= len(self.data):
                    raise AVMError("truncated bit stream")
                self._cur = self.data[self.pos]
                self.pos += 1
            v = (v << 1) | ((self._cur >> (7 - self.bit)) & 1)
            self.bit = (self.bit + 1) & 7
        return v

    def sb(self, n):
        if n == 0:
            return 0
        v = self.ub(n)
        return v - (1 << n) if v & (1 << (n - 1)) else v

    def u8(self):
        self.align()
        v = self.data[self.pos]
        self.pos += 1
        return v

    def u16(self):
        self.align()
        v = struct.unpack_from("<H", self.data, self.pos)[0]
        self.pos += 2
        return v

    def s16(self):
        self.align()
        v = struct.unpack_from("<h", self.data, self.pos)[0]
        self.pos += 2
        return v

    def u32(self):
        self.align()
        v = struct.unpack_from("<I", self.data, self.pos)[0]
        self.pos += 4
        return v

    def fixed(self, n):
        self.align()
        v = struct.unpack_from("<i", self.data, self.pos)[0] / 65536.0
        self.pos += 4
        return v

    def bytes(self, n):
        self.align()
        v = self.data[self.pos:self.pos + n]
        self.pos += n
        return v

    def rect(self):
        self.align()
        nbits = self.ub(5)
        xmin = self.sb(nbits) / 20.0
        xmax = self.sb(nbits) / 20.0
        ymin = self.sb(nbits) / 20.0
        ymax = self.sb(nbits) / 20.0
        return (xmin, ymin, xmax, ymax)


def _read_string(data, pos):
    end = data.index(0, pos)
    return data[pos:end].decode("latin-1"), end + 1


def _iter_tags(data, pos=0):
    """Yield (code, payload, offset) for a tag stream."""
    n = len(data)
    while pos + 2 <= n:
        start = pos
        v = struct.unpack_from("<H", data, pos)[0]
        pos += 2
        code = v >> 6
        length = v & 0x3F
        if length == 0x3F:
            length = struct.unpack_from("<I", data, pos)[0]
            pos += 4
        if code == 0:
            break
        yield code, data[pos:pos + length], start
        pos += length


# SWF tag codes that carry definitions / timeline commands we understand.
TAG_NAMES = {
    0: "End", 1: "ShowFrame", 2: "DefineShape", 4: "PlaceObject",
    5: "RemoveObject", 6: "DefineBits", 7: "DefineButton", 8: "JPEGTables",
    9: "SetBackgroundColor", 10: "DefineFont", 11: "DefineText",
    12: "DoAction", 13: "DefineFontInfo", 14: "DefineSound", 15: "StartSound",
    17: "DefineButtonSound", 18: "SoundStreamHead", 19: "SoundStreamBlock",
    20: "DefineBitsLossless", 21: "DefineBitsJPEG2", 22: "DefineShape2",
    23: "DefineButtonCxform", 24: "Protect", 26: "PlaceObject2",
    28: "RemoveObject2", 32: "DefineShape3", 33: "DefineText2",
    34: "DefineButton2", 35: "DefineBitsJPEG3", 36: "DefineBitsLossless2",
    37: "DefineEditText", 39: "DefineSprite", 43: "FrameLabel",
    45: "SoundStreamHead2", 46: "DefineMorphShape", 48: "DefineFont2",
    56: "ExportAssets", 57: "ImportAssets", 58: "EnableDebugger",
    59: "DoInitAction", 60: "DefineVideoStream", 61: "VideoFrame",
    62: "DefineFontInfo2", 64: "EnableDebugger2", 65: "ScriptLimits",
    66: "SetTabIndex", 69: "FileAttributes", 70: "PlaceObject3",
    71: "ImportAssets2", 73: "DefineFontAlignZones", 74: "CSMTextSettings",
    75: "DefineFont3", 76: "SymbolClass", 77: "Metadata",
    78: "DefineScalingGrid", 82: "DoABC", 83: "DefineShape4",
    86: "DefineSceneAndFrameLabelData", 87: "DefineBinaryData",
    88: "DefineFontName", 89: "StartSound2",
}


def parse_matrix(br):
    """Returns (a,b,c,d,tx,ty) matching SWF's [a b; c d] convention."""
    br.align()
    has_scale = br.ub(1)
    if has_scale:
        n = br.ub(5)
        sx = br.sb(n) / 65536.0 if n else 1.0
        sy = br.sb(n) / 65536.0 if n else 1.0
    else:
        sx = sy = 1.0
    has_rotate = br.ub(1)
    if has_rotate:
        n = br.ub(5)
        r0 = br.sb(n) / 65536.0 if n else 0.0
        r1 = br.sb(n) / 65536.0 if n else 0.0
    else:
        r0 = r1 = 0.0
    n = br.ub(5)
    tx = br.sb(n) / 20.0 if n else 0.0
    ty = br.sb(n) / 20.0 if n else 0.0
    return (sx, r0, r1, sy, tx, ty)


def parse_cxform(br, has_alpha):
    br.align()
    has_add = br.ub(1)
    has_mult = br.ub(1)
    n = br.ub(4)
    if has_mult and n:
        mul = [br.sb(n) / 256.0 for _ in range(4)]
    else:
        mul = [1.0] * 4
    if has_add and n:
        add = [br.sb(n) / 256.0 for _ in range(4 if has_alpha else 3)]
    else:
        add = [0.0] * (4 if has_alpha else 3)
    if not has_alpha:
        add = add + [0.0]
    return (tuple(mul), tuple(add))


def parse_rgba(br, alpha=True):
    r = br.u8()
    g = br.u8()
    b = br.u8()
    a = br.u8() if alpha else 255
    return (r, g, b, a)


def parse_style(br, shape_version):
    br.align()
    t = br.u8()
    if t == 0x00:  # solid
        return ("solid", parse_rgba(br, shape_version >= 3))
    if t in (0x10, 0x12, 0x13):  # linear / radial / focal
        m = parse_matrix(br)
        header = br.u8()
        n = header & 0x0F
        stops = []
        for _ in range(n):
            pos = br.u8() / 255.0
            stops.append((pos, parse_rgba(br, shape_version >= 3)))
        focal = br.fixed(0) if t == 0x13 else 0.0
        return ("gradient", t, m, stops, focal)
    if t in (0x40, 0x41, 0x42, 0x43):  # bitmap
        bitmap = br.u16()
        m = parse_matrix(br)
        return ("bitmap", t, bitmap, m)
    return ("solid", (255, 0, 255, 255))


def _parse_shape_records(data, shape_version, glyph_mode=False):
    """Decode a SHAPE/SHAPEWITHSTYLE body into subpaths (twips)."""
    br = BitReader(data)
    br.align()
    fills = []
    lines = []
    if not glyph_mode:
        if shape_version >= 2:
            fill_count = br.u8()
            if fill_count == 0xFF:
                fill_count = br.u16()
        else:
            fill_count = br.u8()
        fills = [parse_style(br, shape_version) for _ in range(fill_count)]
        line_count = br.u8()
        if line_count == 0xFF:
            line_count = br.u16()
        for _ in range(line_count):
            br.align()
            lines.append(br.u16())
            if shape_version == 4:
                br.ub(2); br.ub(2)
                has_fill = br.ub(1)
                br.ub(1); br.ub(1); br.ub(1)
                br.ub(5); br.ub(1); br.ub(2)
                if has_fill:
                    parse_style(br, shape_version)
                else:
                    parse_rgba(br, True)
            else:
                parse_style(br, shape_version)
    br.align()
    if glyph_mode:
        fill_bits = line_bits = 1
    else:
        fill_bits = br.ub(4)
        line_bits = br.ub(4)
    subpaths = []
    cur = None
    pen = (0.0, 0.0)
    fill0 = fill1 = line = 0
    for _guard in range(200000):
        if br.ub(1) == 1:  # edge
            straight = br.ub(1)
            nbits = br.ub(4) + 2
            if straight:
                general = br.ub(1)
                if general:
                    dx, dy = br.sb(nbits), br.sb(nbits)
                elif br.ub(1):
                    dx, dy = 0.0, br.sb(nbits)
                else:
                    dx, dy = br.sb(nbits), 0.0
                pen = (pen[0] + dx, pen[1] + dy)
                if cur is not None:
                    cur["points"].append(pen)
            else:
                cx, cy = br.sb(nbits), br.sb(nbits)
                ax, ay = br.sb(nbits), br.sb(nbits)
                p0 = pen
                c = (p0[0] + cx, p0[1] + cy)
                p1 = (c[0] + ax, c[1] + ay)
                if cur is not None:
                    for i in range(1, 9):
                        t = i / 8.0
                        u = 1 - t
                        cur["points"].append((
                            u * u * p0[0] + 2 * u * t * c[0] + t * t * p1[0],
                            u * u * p0[1] + 2 * u * t * c[1] + t * t * p1[1]))
                pen = p1
            continue
        new_styles = br.ub(1)
        has_line = br.ub(1)
        has_fill1 = br.ub(1)
        has_fill0 = br.ub(1)
        move = br.ub(1)
        if not (new_styles or has_line or has_fill1 or has_fill0 or move):
            break
        if move:
            mb = br.ub(5)
            pen = (br.sb(mb), br.sb(mb))
        if has_fill0:
            fill0 = br.ub(fill_bits) if fill_bits else 0
        if has_fill1:
            fill1 = br.ub(fill_bits) if fill_bits else 0
        if has_line:
            line = br.ub(line_bits) if line_bits else 0
        if new_styles and not glyph_mode:
            br.align()
            fc = br.u8()
            if fc == 0xFF:
                fc = br.u16()
            for _ in range(fc):
                parse_style(br, shape_version)
            lc = br.u8()
            if lc == 0xFF:
                lc = br.u16()
            for _ in range(lc):
                br.u16()
                parse_style(br, shape_version)
            fill_bits = br.ub(4)
            line_bits = br.ub(4)
        if move:
            cur = {"fill0": fill0, "fill1": fill1, "line": line,
                   "points": [pen]}
            subpaths.append(cur)
        elif cur is not None and (has_line or has_fill0 or has_fill1):
            cur["fill0"] = fill0
            cur["fill1"] = fill1
            cur["line"] = line
    br.align()
    return {"fills": fills, "lines": lines, "paths": subpaths,
            "bounds": None}


def parse_shape_tag(body, shape_version):
    br = BitReader(body)
    shape_id = br.u16()
    bounds = br.rect()
    if shape_version == 4:
        br.rect()  # edge bounds
        br.align()
        br.ub(5)
        br.ub(1)
        br.ub(1)
        br.ub(1)
    shape = _parse_shape_records(body[br.pos:], shape_version)
    shape["bounds"] = bounds
    shape["id"] = shape_id
    return shape


def parse_font_tag(body, version):
    br = BitReader(body)
    font_id = br.u16()
    if version == 3:
        br.u8()  # flags
        br.u8()  # language
        name_len = br.u8()
        name = br.bytes(name_len).decode("latin-1")
    elif version == 2:
        flags = br.u8()
        lang = br.u8()
        name_len = br.u8()
        name = br.bytes(name_len).decode("latin-1")
    else:
        name = ""
        flags = 0
    n = br.u16()
    offsets = [br.u32() for _ in range(n)]
    code_table_offset = br.u16()
    if version >= 2:
        br.u16()  # font ascent
        br.u16()  # descent
        br.u16()  # leading
    glyph_table = br.pos
    codes = []
    if code_table_offset and code_table_offset + n * 2 <= len(body):
        for i in range(n):
            codes.append(struct.unpack_from("<H", body,
                                            code_table_offset + i * 2)[0])
    else:
        codes = list(range(n))
    glyphs = []
    for i in range(n):
        start = glyph_table + offsets[i] if offsets[i] else glyph_table
        end = (glyph_table + offsets[i + 1]) if i + 1 < n and offsets[i + 1] \
            else (code_table_offset or len(body))
        try:
            g = parse_glyph_shape(body[start:end])
        except Exception:
            g = {"paths": []}
        glyphs.append(g)
    return {"id": font_id, "name": name, "codes": codes,
            "glyphs": glyphs, "version": version}


def parse_glyph_shape(data):
    """DefineFont glyph shape: no fill/line arrays, one contour set."""
    br = BitReader(data)
    br.align()
    br.ub(4)  # NumBits (unused; each edge carries its own)
    paths = []
    pen = (0.0, 0.0)
    cur = None
    for _guard in range(100000):
        if br.ub(1) == 1:
            straight = br.ub(1)
            nbits = br.ub(4) + 2
            if straight:
                if br.ub(1):
                    dx, dy = br.sb(nbits), br.sb(nbits)
                elif br.ub(1):
                    dx, dy = 0.0, br.sb(nbits)
                else:
                    dx, dy = br.sb(nbits), 0.0
                pen = (pen[0] + dx, pen[1] + dy)
                if cur is not None:
                    cur.append(pen)
            else:
                cx, cy = br.sb(nbits), br.sb(nbits)
                ax, ay = br.sb(nbits), br.sb(nbits)
                p0 = pen
                c = (p0[0] + cx, p0[1] + cy)
                p1 = (c[0] + ax, c[1] + ay)
                if cur is not None:
                    for i in range(1, 9):
                        t = i / 8.0
                        u = 1 - t
                        cur.append((u * u * p0[0] + 2 * u * t * c[0] + t * t * p1[0],
                                    u * u * p0[1] + 2 * u * t * c[1] + t * t * p1[1]))
                pen = p1
            continue
        new_styles = br.ub(1)
        has_line = br.ub(1)
        has_fill1 = br.ub(1)
        has_fill0 = br.ub(1)
        move = br.ub(1)
        if not (new_styles or has_line or has_fill1 or has_fill0 or move):
            break
        if move:
            mb = br.ub(5)
            pen = (br.sb(mb), br.sb(mb))
            cur = [pen]
            paths.append(cur)
    br.align()
    return {"paths": paths}


def parse_edit_text(body):
    br = BitReader(body)
    out = {}
    out["id"] = br.u16()
    out["bounds"] = br.rect()
    br.align()
    flags1 = br.u8()
    flags2 = br.u8()
    out["flags1"] = flags1
    out["flags2"] = flags2
    out["font_id"] = None
    out["font_class"] = ""
    out["font_height"] = 12.0
    out["color"] = (0, 0, 0, 255)
    out["max_length"] = 0
    out["align"] = 0
    out["left_margin"] = out["right_margin"] = out["indent"] = 0.0
    out["leading"] = 0.0
    out["variable"] = ""
    out["text"] = ""
    out["html"] = bool(flags2 & 0x02)
    out["wordwrap"] = bool(flags1 & 0x40)
    out["multiline"] = bool(flags1 & 0x20)
    out["password"] = bool(flags1 & 0x10)
    out["readonly"] = bool(flags1 & 0x08)
    out["autosize"] = bool(flags2 & 0x40)
    out["selectable"] = not bool(flags2 & 0x10)
    out["border"] = bool(flags2 & 0x08)
    out["use_outlines"] = bool(flags2 & 0x01)
    if flags1 & 0x01:
        out["font_id"] = br.u16()
        out["font_height"] = br.u16() / 20.0
    if flags2 & 0x80:
        out["font_class"], pos = _read_string(body, br.pos)
        br.pos = pos
    if flags1 & 0x04:
        out["color"] = parse_rgba(br, True)
    if flags1 & 0x02:
        out["max_length"] = br.u16()
    if flags2 & 0x20:
        out["align"] = br.u8()
        out["left_margin"] = br.u16() / 20.0
        out["right_margin"] = br.u16() / 20.0
        out["indent"] = br.u16() / 20.0
        out["leading"] = br.s16() / 20.0
    if flags1 & 0x80:
        out["variable"], pos = _read_string(body, br.pos)
        br.pos = pos
        out["text"], pos = _read_string(body, br.pos)
        br.pos = pos
    if flags2 & 0x08 and br.pos + 4 <= len(body):
        out["border_color"] = parse_rgba(br, True)
    return out


class Movie:
    def __init__(self):
        self.version = 0
        self.size = (0, 0)
        self.frame_rate = 12.0
        self.frame_count = 0
        self.background = (255, 255, 255)
        self.tags = []
        self.shapes = {}
        self.sprites = {}
        self.fonts = {}
        self.texts = {}
        self.exports = {}
        self.export_ids = {}
        self.frame_labels = {}
        self.init_actions = []  # (sprite_id, actions bytes)
        self.root_frames = []
        self.tag_histogram = {}
        self.unknown_tags = {}

    def build_timeline(self, tags, target):
        """Split a tag stream into frames of place/remove/action commands."""
        frames = []
        commands = []
        labels = {}
        total = 0
        for code, body, off in tags:
            self.tag_histogram[code] = self.tag_histogram.get(code, 0) + 1
            if code == 1:  # ShowFrame
                frames.append({"commands": commands, "actions": []})
                commands = []
                total += 1
            elif code == 26:
                commands.append(self._place2(body))
            elif code == 70:
                commands.append(self._place3(body))
            elif code == 28:
                commands.append(("remove", struct.unpack_from("<H", body, 0)[0]))
            elif code == 4:
                commands.append(self._place1(body))
            elif code == 5:
                commands.append(("remove", struct.unpack_from("<H", body, 0)[0]))
            elif code == 12:
                if frames:
                    frames[-1]["actions"].append(body)
                else:
                    target.append(body)
            elif code == 43:
                label, _ = _read_string(body, 0)
                labels[label] = total
            elif code == 59:
                sid = struct.unpack_from("<H", body, 0)[0]
                self.init_actions.append((sid, body[2:]))
        return frames, labels

    def _place2(self, body):
        br = BitReader(body)
        flags = br.u8()
        depth = br.u16()
        char_id = br.u16() if flags & 0x02 else None
        matrix = parse_matrix(br) if flags & 0x04 else None
        cxform = parse_cxform(br, True) if flags & 0x08 else None
        ratio = br.u16() if flags & 0x10 else None
        name = None
        if flags & 0x20:
            name, pos = _read_string(body, br.pos)
            br.pos = pos
        clip_depth = br.u16() if flags & 0x40 else None
        init = None
        if flags & 0x80:
            init = _read_object(body, br.pos)
        return ("place", {"depth": depth, "char": char_id, "matrix": matrix,
                          "cxform": cxform, "ratio": ratio, "name": name,
                          "clip_depth": clip_depth, "init": init,
                          "move": bool(flags & 0x01)})

    def _place3(self, body):
        br = BitReader(body)
        flags1 = br.u8()
        flags2 = br.u8()
        depth = br.u16()
        class_name = None
        if flags2 & 0x08:
            class_name, pos = _read_string(body, br.pos)
        char_id = br.u16() if flags1 & 0x02 else None
        matrix = parse_matrix(br) if flags1 & 0x04 else None
        cxform = parse_cxform(br, True) if flags1 & 0x08 else None
        ratio = br.u16() if flags1 & 0x10 else None
        name = None
        if flags1 & 0x20:
            name, pos = _read_string(body, br.pos)
        clip_depth = br.u16() if flags1 & 0x40 else None
        if flags2 & 0x01:
            br.u8()
        if flags2 & 0x02:
            br.u8()
        if flags2 & 0x04:
            br.u16()
        init = None
        if flags1 & 0x80:
            init = _read_object(body, br.pos)
        return ("place", {"depth": depth, "char": char_id, "matrix": matrix,
                          "cxform": cxform, "ratio": ratio, "name": name,
                          "clip_depth": clip_depth, "init": init,
                          "move": bool(flags1 & 0x01),
                          "class": class_name})

    def _place1(self, body):
        char_id, depth = struct.unpack_from("<HH", body, 0)
        matrix = parse_matrix(BitReader(body, 4))
        return ("place", {"depth": depth, "char": char_id, "matrix": matrix,
                          "cxform": None, "ratio": None, "name": None,
                          "clip_depth": None, "init": None, "move": False})


def _read_object(data, pos):
    """Decode an AS2 initialiser object (property count + name/value pairs)."""
    br = BitReader(data, pos)
    count = br.u16()
    out = {}
    for _ in range(count):
        name, pos = _read_string(data, br.pos)
        br.pos = pos
        br.align()
        v = br.u8()
        if v == 0:
            s, pos = _read_string(data, br.pos)
            br.pos = pos
            out[name] = s
        elif v == 1:
            out[name] = struct.unpack_from("<f", data, br.pos)[0]
            br.pos += 4
        elif v in (2, 3):
            out[name] = None if v == 2 else UNDEFINED
        elif v == 4:
            out[name] = ("register", br.u8())
        elif v == 5:
            out[name] = bool(br.u8())
        elif v == 6:
            out[name] = struct.unpack_from("<d", data, br.pos)[0]
            br.pos += 8
        elif v == 7:
            out[name] = struct.unpack_from("<i", data, br.pos)[0]
            br.pos += 4
    return out


def parse_swf(data):
    movie = Movie()
    if data[:3] == b"CWS":
        movie.version = data[3]
        data = data[:8] + zlib.decompress(data[8:])
    elif data[:3] == b"FWS":
        movie.version = data[3]
    elif data[:4] == b"ZWS":
        raise AVMError("LZMA-compressed SWF is not supported")
    else:
        raise AVMError("not an SWF file")
    br = BitReader(data, 8)
    movie.size = br.rect()
    br.align()
    rate = struct.unpack_from("<H", data, br.pos)[0] / 256.0
    movie.frame_rate = rate or 12.0
    br.pos += 2
    movie.frame_count = struct.unpack_from("<H", data, br.pos)[0]
    br.pos += 2
    tags = list(_iter_tags(data, br.pos))
    movie.tags = tags

    # Definitions from every tag, including nested sprite bodies.
    raw_sprites = {}

    def collect(tag_list):
        for code, body, off in tag_list:
            if code == 2 or code == 22 or code == 32 or code == 83:
                ver = {2: 1, 22: 2, 32: 3, 83: 4}[code]
                try:
                    shape = parse_shape_tag(body, ver)
                    movie.shapes[shape["id"]] = shape
                except Exception as exc:
                    movie.unknown_tags["DefineShape:%s" % exc] = \
                        movie.unknown_tags.get("DefineShape:%s" % exc, 0) + 1
            elif code == 39:
                sid, count = struct.unpack_from("<HH", body, 0)
                raw_sprites[sid] = body[4:]
            elif code == 75 or code == 48 or code == 10:
                try:
                    font = parse_font_tag(body, 3 if code == 75 else
                                          (2 if code == 48 else 1))
                    movie.fonts[font["id"]] = font
                except Exception as exc:
                    movie.unknown_tags["DefineFont:%s" % exc] = \
                        movie.unknown_tags.get("DefineFont:%s" % exc, 0) + 1
            elif code == 37:
                try:
                    text = parse_edit_text(body)
                    movie.texts[text["id"]] = text
                except Exception as exc:
                    movie.unknown_tags["DefineEditText:%s" % exc] = \
                        movie.unknown_tags.get("DefineEditText:%s" % exc, 0) + 1
            elif code == 56:
                n = struct.unpack_from("<H", body, 0)[0]
                p = 2
                for _ in range(n):
                    tid = struct.unpack_from("<H", body, p)[0]
                    p += 2
                    name, p = _read_string(body, p)
                    movie.exports[name] = tid
                    movie.export_ids[tid] = name
            elif code == 9:
                r, g, b = body[0], body[1], body[2]
                movie.background = (r, g, b)
            elif code == 76:
                n = struct.unpack_from("<H", body, 0)[0]
                p = 2
                for _ in range(n):
                    tid = struct.unpack_from("<H", body, p)[0]
                    p += 2
                    name, p = _read_string(body, p)
                    movie.unknown_tags["SymbolClass:%s" % name] = \
                        movie.unknown_tags.get("SymbolClass:%s" % name, 0) + 1
            elif code not in (0, 1, 4, 5, 12, 26, 28, 43, 59, 70):
                name = TAG_NAMES.get(code, "tag_%d" % code)
                if code in (60, 61, 82):
                    movie.unknown_tags[name] = \
                        movie.unknown_tags.get(name, 0) + 1

    collect(tags)
    frame_count = movie.frame_count
    for sid, body in raw_sprites.items():
        frames, labels = movie.build_timeline(list(_iter_tags(body)), [])
        movie.sprites[sid] = {"id": sid, "frames": frames, "labels": labels}
    movie.root_frames, movie.frame_labels = movie.build_timeline(tags, [])
    movie.unknown_tags.setdefault("_declared_frames", frame_count)
    return movie


# --------------------------------------------------------------------------
# Object model
# --------------------------------------------------------------------------
class AVMObject:
    def __init__(self, interp=None, proto=None):
        self.interp = interp
        self.attrs = {}
        self.proto = proto

    def get(self, name):
        if name in self.attrs:
            return self.attrs[name]
        if self.proto is not None:
            return self.proto.get(name)
        return UNDEFINED

    def set(self, name, value):
        if name in self.attrs or self.proto is None:
            self.attrs[name] = value
        else:
            self.attrs[name] = value

    def delete(self, name):
        self.attrs.pop(name, None)

    def own_keys(self):
        return list(self.attrs.keys())

    def to_primitive(self, hint="number"):
        if hint == "string":
            v = self.get("toString")
            if isinstance(v, AVMObject):
                try:
                    return v.call(self, [], self.interp)
                except Exception:
                    return self
        v = self.get("valueOf")
        if isinstance(v, AVMObject):
            try:
                r = v.call(self, [], self.interp)
                if not isinstance(r, AVMObject):
                    return r
            except Exception:
                pass
        v = self.get("toString")
        if isinstance(v, AVMObject):
            try:
                r = v.call(self, [], self.interp)
                if not isinstance(r, AVMObject):
                    return r
            except Exception:
                pass
        return self

    def __repr__(self):
        return "<%s>" % type(self).__name__


class AVMArray(AVMObject):
    def __init__(self, interp, items=None, proto=None):
        super().__init__(interp, proto)
        self.items = list(items or [])

    def get(self, name):
        if name == "length":
            return len(self.items)
        if isinstance(name, str) and name.isdigit():
            i = int(name)
            return self.items[i] if 0 <= i < len(self.items) else UNDEFINED
        return super().get(name)

    def set(self, name, value):
        if isinstance(name, str) and name.isdigit():
            i = int(name)
            while len(self.items) <= i:
                self.items.append(UNDEFINED)
            self.items[i] = value
            return
        if name == "length":
            n = int(to_number(value))
            while len(self.items) > n:
                self.items.pop()
            while len(self.items) < n:
                self.items.append(UNDEFINED)
            return
        super().set(name, value)

    def own_keys(self):
        return [str(i) for i in range(len(self.items))] + \
            [k for k in self.attrs if not k.isdigit()]


class AVM1Function(AVMObject):
    def __init__(self, interp, params, body, scope, name="", registers=0,
                 flags=0, preload=None):
        super().__init__(interp)
        self.params = params
        self.body = body
        self.scope = list(scope)
        self.name = name
        self.registers = registers
        self.flags = flags
        self.preload = preload or {}
        self.attrs["prototype"] = AVMObject(interp)

    def call(self, this, args, interp, super_obj=None):
        act = Activation(self, this, args, super_obj)
        interp.call_depth += 1
        if interp.call_depth > 256:
            interp.call_depth -= 1
            raise AVMThrow("recursion limit")
        try:
            try:
                interp.execute(self.body, act)
            except _Return as ret:
                return ret.value
            return UNDEFINED
        finally:
            interp.call_depth -= 1


class NativeFunction(AVMObject):
    def __init__(self, interp, fn, name="<native>"):
        super().__init__(interp)
        self.fn = fn
        self.name = name

    def call(self, this, args, interp, super_obj=None):
        return self.fn(this, args, interp)


class BoundMethod(AVMObject):
    def __init__(self, interp, obj, fn):
        super().__init__(interp)
        self.obj = obj
        self.fn = fn

    def call(self, this, args, interp, super_obj=None):
        return call_value(self.fn, self.obj, args, interp)


def call_value(fn, this, args, interp, super_obj=None):
    if isinstance(fn, (AVM1Function, NativeFunction, BoundMethod)):
        return fn.call(this, args, interp, super_obj)
    if isinstance(fn, AVMObject):
        # Callable object exposing __call__ is not AVM1; treat as error.
        return UNDEFINED
    return UNDEFINED


def interp_root(interp):
    return getattr(interp, "root", None) if interp is not None else None


class Activation:
    """One function invocation: locals + captured scope chain."""

    def __init__(self, fn, this, args, super_obj=None):
        interp = getattr(this, "interp", None)
        if interp is None:
            for sc in getattr(fn, "scope", []):
                interp = getattr(sc, "interp", interp)
                if interp is not None:
                    break
        self.fn = fn
        self.this = this
        self.locals = {"this": this}
        self.args = list(args)
        self.super_obj = super_obj
        self.registers = [UNDEFINED] * max(1, fn.registers + 1)
        self.constant_pool = []
        preload = getattr(fn, "preload", {}) or {}
        if isinstance(this, MovieClip):
            for key, reg in preload.items():
                if key == "this":
                    val = this
                elif key == "_parent":
                    val = this.parent
                elif key == "_root":
                    val = interp_root(interp)
                elif key == "super":
                    val = super_obj
                elif key == "arguments":
                    val = AVMArray(interp, args, interp.array_proto)
                elif key == "_global":
                    val = interp.globals
                else:
                    val = UNDEFINED
                if reg < len(self.registers):
                    self.registers[reg] = val
        param_regs = getattr(fn, "param_regs", None)
        if param_regs:
            for reg, arg in zip(param_regs, args):
                if reg < len(self.registers):
                    self.registers[reg] = arg
        else:
            for i, pname in enumerate(fn.params):
                self.locals[pname] = args[i] if i < len(args) else UNDEFINED
        self.locals["arguments"] = AVMArray(interp, args, interp.array_proto) if interp is not None else AVMArray(None, args, None)

    def get_var(self, name, interp):
        if name in self.locals:
            return self.locals[name]
        for scope in self.fn.scope:
            if isinstance(scope, WithScope):
                v = scope.get(name)
                if v is not UNDEFINED:
                    return v
            elif isinstance(scope, AVMObject):
                v = scope.get(name)
                if v is not UNDEFINED:
                    return v
                if isinstance(scope, MovieClip):
                    child = scope.child_named(name)
                    if child is not None:
                        return child
        return UNDEFINED

    def set_var(self, name, value, interp):
        if name in self.locals:
            self.locals[name] = value
            return
        for scope in self.fn.scope:
            if isinstance(scope, AVMObject):
                if name in scope.attrs or (isinstance(scope, MovieClip) and
                                           name in scope.vars):
                    scope.set(name, value)
                    return
        self.locals[name] = value


# --------------------------------------------------------------------------
# Display list
# --------------------------------------------------------------------------
class MovieClip(AVMObject):
    def __init__(self, interp, definition=None, name=None, parent=None,
                 depth=0, char_id=None):
        super().__init__(interp)
        self.definition = definition      # movie.sprites entry or None
        self.name = name or ""
        self.parent = parent
        self.depth = depth
        self.char_id = char_id
        self.children = OrderedDict()      # depth -> clip
        self.vars = {}
        self.frame_idx = 0
        self.playing = True
        self.stopped = False
        self.labels = {}
        self.matrix = (1.0, 0.0, 0.0, 1.0, 0.0, 0.0)
        self.cxform = ([1.0] * 4, [0.0] * 4)
        self._alpha = 1.0
        self._visible = True
        self._rotation = 0.0
        self._x = 0.0
        self._y = 0.0
        self._xscale = 100.0
        self._yscale = 100.0
        self._width = None
        self._height = None
        self.text = None
        self.mask = None
        self.initialized = False
        self.on_handlers = {}
        self.vars["this"] = self

    # -- variable access ---------------------------------------------------
    def get(self, name):
        v = get_property(self, name, self.interp)
        if v is not UNDEFINED:
            return v
        if name in self.vars:
            return self.vars[name]
        if name in self.attrs:
            return self.attrs[name]
        child = self.child_named(name)
        if child is not None:
            return child
        if self.proto is not None:
            return self.proto.get(name)
        return UNDEFINED

    def set(self, name, value):
        if set_property(self, name, value, self.interp):
            return
        self.vars[name] = value

    def delete(self, name):
        self.vars.pop(name, None)
        self.attrs.pop(name, None)

    def own_keys(self):
        return list(self.vars.keys()) + [c.name for c in self.children.values()
                                          if c.name]

    def next_depth(self):
        return (max(self.children) + 1) if self.children else 1

    def child_named(self, name):
        for c in self.children.values():
            if c.name == name:
                return c
        return None

    def path(self):
        if self.parent is None:
            return "_level0"
        p = self.parent.path()
        return (p + "." + self.name) if self.name else p

    # -- timeline ----------------------------------------------------------
    def ensure_initialized(self):
        if self.initialized:
            return
        self.initialized = True
        self.apply_frame(0)

    def frame_list(self):
        if self.parent is None:
            return self.interp.movie.root_frames
        if self.definition is None:
            return []
        return self.definition["frames"]

    def apply_frame(self, index):
        frames = self.frame_list()
        if not frames:
            return
        index = max(0, min(index, len(frames) - 1))
        self.frame_idx = index
        for cmd in frames[index]["commands"]:
            try:
                self._apply_command(cmd)
            except Exception as exc:
                self.interp.log("display %s failed: %r" % (cmd[0], exc))
        for body in frames[index]["actions"]:
            try:
                self.interp.execute(body, FrameScope(self))
            except AVMThrow as exc:
                self.interp.log("frame %d action threw %r" % (index, exc.value))
        for child in list(self.children.values()):
            child.ensure_initialized()

    def _apply_command(self, cmd):
        if cmd[0] == "remove":
            old = self.children.pop(cmd[1], None)
            return
        if cmd[0] != "place":
            return
        p = cmd[1]
        depth = p["depth"]
        existing = self.children.get(depth)
        if p.get("move") and existing is not None and p["char"] is None:
            if p["matrix"] is not None:
                existing.matrix = p["matrix"]
            if p["cxform"] is not None:
                existing.cxform = p["cxform"]
            if p["name"]:
                existing.name = p["name"]
            return
        if p["char"] is None:
            if existing is not None:
                if p["matrix"] is not None:
                    existing.matrix = p["matrix"]
                if p["cxform"] is not None:
                    existing.cxform = p["cxform"]
            return
        if p.get("move") and existing is not None:
            self.children.pop(depth, None)
        clip = self.interp.create_clip(p["char"], p.get("name"), self, depth,
                                       p.get("matrix"), p.get("cxform"),
                                       p.get("init"), p.get("class"))
        if clip is None:
            return
        self.children[depth] = clip
        clip.ensure_initialized()

    def goto_frame(self, frame, stop=None):
        if isinstance(frame, str):
            frame = self.labels.get(frame, 0)
        frame = int(frame)
        self.apply_frame(frame)
        if stop is not None:
            self.playing = not stop
        self.notify("onEnterFrame")

    def play(self):
        self.playing = True

    def stop(self):
        self.playing = False

    def next_frame(self):
        self.apply_frame(self.frame_idx + 1)

    def prev_frame(self):
        self.apply_frame(max(0, self.frame_idx - 1))

    def advance(self):
        if self.playing:
            frames = self.frame_list()
            if frames and self.frame_idx + 1 < len(frames):
                self.apply_frame(self.frame_idx + 1)
            elif frames:
                self.apply_frame(len(frames) - 1)
        for child in list(self.children.values()):
            child.advance()
        self.notify("onEnterFrame")

    def notify(self, event):
        h = self.vars.get(event)
        if isinstance(h, AVMObject):
            try:
                call_value(h, self, [], self.interp)
            except AVMThrow:
                pass


class FrameScope:
    """Scope used by frame actions: variables live on the clip itself."""

    def __init__(self, clip):
        self.clip = clip
        self.fn = _FakeFn(clip)

    def get_var(self, name, interp):
        clip = self.clip
        if name == "this":
            return clip
        for part in name.split("."):
            pass
        child = clip.child_named(name)
        if child is not None:
            return child
        if name.startswith("_global"):
            return interp.globals
        return clip.get(name)

    def set_var(self, name, value, interp):
        clip = self.clip
        if name.startswith("_global."):
            return
        clip.set(name, value)

    def get(self, name):
        return self.get_var(name, self.clip.interp)

    def set(self, name, value):
        self.clip.set(name, value)

    def next_depth(self):
        return (max(self.children) + 1) if self.children else 1

    def child_named(self, name):
        return self.clip.child_named(name)


class _FakeFn:
    def __init__(self, clip):
        self.scope = [clip]


# Alias used by Activation-like callers.
Activation.lookup = Activation.get_var


# --------------------------------------------------------------------------
# Properties
# --------------------------------------------------------------------------
PROP_INDEX = {
    0: "_x", 1: "_y", 2: "_xscale", 3: "_yscale", 4: "_currentframe",
    5: "_totalframes", 6: "_alpha", 7: "_visible", 8: "_width", 9: "_height",
    10: "_rotation", 11: "_target", 12: "_framesloaded", 13: "_name",
    14: "_droptarget", 15: "_url", 16: "_highquality", 17: "_focusrect",
    18: "_soundbuftime", 19: "_quality", 20: "_xmouse", 21: "_ymouse",
    22: "_level",
}

CLIP_PROPS = set(PROP_INDEX.values()) | {
    "_parent", "_root", "_lockroot", "_accProps", "enabled", "tabEnabled",
    "tabIndex", "focusEnabled", "hitArea", "menu", "useHandCursor",
}


def _clip_bounds(clip):
    interp = clip.interp
    return interp.clip_bounds(clip)


def get_property(obj, name, interp):
    if isinstance(obj, MovieClip):
        if name == "_x":
            return obj._x
        if name == "_y":
            return obj._y
        if name == "_xscale":
            return obj._xscale
        if name == "_yscale":
            return obj._yscale
        if name == "_alpha":
            return obj._alpha * 100.0
        if name == "_visible":
            return obj._visible
        if name == "_rotation":
            return obj._rotation
        if name == "_currentframe":
            return obj.frame_idx + 1
        if name == "_totalframes":
            return len(obj.frame_list())
        if name == "_framesloaded":
            return len(obj.frame_list())
        if name == "_name":
            return obj.name
        if name == "_target":
            return obj.path()
        if name == "_parent":
            return obj.parent if obj.parent is not None else UNDEFINED
        if name == "_root":
            return interp.root
        if name == "_level":
            return int(obj.path().split("_level")[-1]) if obj.parent is None else 0
        if name == "_width":
            if obj._width is not None:
                return obj._width
            b = _clip_bounds(obj)
            return (b[2] - b[0]) if b else 0.0
        if name == "_height":
            if obj._height is not None:
                return obj._height
            b = _clip_bounds(obj)
            return (b[3] - b[1]) if b else 0.0
        if name == "_url":
            return "file:///startmenu.swf"
        if name == "_quality":
            return "HIGH"
        if name == "_highquality":
            return 2
        if name == "_focusrect":
            return True
        if name == "_soundbuftime":
            return 5
        if name in ("_xmouse", "_ymouse"):
            return interp.stage.mouse_x if name == "_xmouse" else interp.stage.mouse_y
        if name == "_lockroot":
            return False
        if name == "_droptarget":
            return ""
        if name == "enabled":
            return obj.vars.get("enabled", True)
        if name in obj.vars:
            return obj.vars[name]
        if name in obj.attrs:
            return obj.attrs[name]
        if obj.proto is not None:
            v = obj.proto.get(name)
            if v is not UNDEFINED:
                return v
        child = obj.child_named(name)
        if child is not None:
            return child
        return UNDEFINED
    if isinstance(obj, AVMObject):
        return obj.get(name)
    if isinstance(obj, str):
        if name == "length":
            return len(obj)
        return interp.string_proto.get(name)
    if is_number(obj):
        return interp.number_proto.get(name)
    if isinstance(obj, bool):
        return interp.boolean_proto.get(name)
    return UNDEFINED


def set_property(obj, name, value, interp):
    if not isinstance(obj, MovieClip):
        if isinstance(obj, AVMObject):
            obj.set(name, value)
            return True
        return False
    if name == "_x":
        obj._x = to_number(value)
        return True
    if name == "_y":
        obj._y = to_number(value)
        return True
    if name == "_xscale":
        obj._xscale = to_number(value)
        return True
    if name == "_yscale":
        obj._yscale = to_number(value)
        return True
    if name == "_alpha":
        obj._alpha = max(0.0, min(100.0, to_number(value))) / 100.0
        return True
    if name == "_visible":
        obj._visible = truthy(value)
        return True
    if name == "_rotation":
        obj._rotation = to_number(value)
        return True
    if name == "_width":
        b = _clip_bounds(obj)
        w = to_number(value)
        if b and b[2] > b[0]:
            obj._xscale *= w / (b[2] - b[0])
        obj._width = w
        return True
    if name == "_height":
        b = _clip_bounds(obj)
        h = to_number(value)
        if b and b[3] > b[1]:
            obj._yscale *= h / (b[3] - b[1])
        obj._height = h
        return True
    if name == "_name":
        obj.name = to_string(value)
        return True
    if name == "_lockroot":
        return True
    if name == "_quality":
        return True
    if name == "_highquality":
        return True
    if name == "_focusrect":
        return True
    if name in ("enabled", "tabEnabled", "tabIndex", "focusEnabled",
                "useHandCursor"):
        obj.vars[name] = value
        return True
    return False


# --------------------------------------------------------------------------
# Interpreter
# --------------------------------------------------------------------------
class Interpreter:
    def __init__(self, movie):
        self.movie = movie
        self.unknown = {}
        self.unknown_count = 0
        self.approx = {}
        self.trace_log = []
        self.call_depth = 0
        self.rng = random.Random(1234)
        self.start_time = time.time()
        self.registered_classes = {}
        self.lib = {}
        self.stage = AVMObject(self)
        self.stage.mouse_x = 640.0
        self.stage.mouse_y = 360.0
        self.mouse = AVMObject(self)
        self.key = AVMObject(self)
        self.selection = AVMObject(self)
        self.setup_globals()
        self.root = MovieClip(self, None, "_level0")
        self.root.interp = self
        self.root.vars["this"] = self.root
        self.stage.attrs["width"] = int(movie.size[2] - movie.size[0])
        self.stage.attrs["height"] = int(movie.size[3] - movie.size[1])
        self.stage.attrs["scaleMode"] = "showAll"
        self.stage.attrs["align"] = ""
        self._install_prototypes()
        self._install_class_stubs()
        self.movie_clips = [self.root]

    def _install_class_stubs(self):
        """Scaleform pre-creates a constructor stub for every exported class.

        InitAction class definitions guard themselves with
        ``if (!!_global.Name)`` so the stub must exist before the first
        DoInitAction; the definition then replaces it in place.
        """
        for export in self.movie.exports:
            path = export[11:] if export.startswith("__Packages.") else export
            parts = path.split(".")
            base = self.globals
            for part in parts[:-1]:
                nxt = base.attrs.get(part)
                if not isinstance(nxt, AVMObject):
                    nxt = AVMObject(self, self.object_proto)
                    base.attrs[part] = nxt
                base = nxt
            leaf = parts[-1]
            if not isinstance(base.attrs.get(leaf), AVMObject):
                stub = NativeFunction(self, lambda this, args, i2: this, leaf)
                stub.attrs["prototype"] = AVMObject(self, self.object_proto)
                base.attrs[leaf] = stub

    # -- diagnostics ------------------------------------------------------
    def log(self, msg):
        if len(self.trace_log) < 4000:
            self.trace_log.append(msg)

    def not_implemented(self, name, pc=None):
        key = name if pc is None else "%s@%s" % (name, pc)
        self.unknown[key] = self.unknown.get(key, 0) + 1
        self.unknown_count += 1
        self.log("[avm] unimplemented %s at pc=%s" % (name, pc))

    def approximate(self, name):
        self.approx[name] = self.approx.get(name, 0) + 1

    # -- builtins ---------------------------------------------------------
    def native(self, fn, name="<native>"):
        return NativeFunction(self, fn, name)

    def setup_globals(self):
        self.globals = AVMObject(self)
        g = self.globals
        g.attrs["_global"] = g
        self._native_methods = {}

        def n(name, fn):
            f = self.native(fn, name)
            g.attrs[name] = f
            return f

        n("trace", lambda this, args, i: self._trace(args))
        n("parseInt", lambda this, args, i: self._parse_int(args))
        n("parseFloat", lambda this, args, i: self._parse_float(args))
        n("isNaN", lambda this, args, i:
          isinstance(args[0] if args else UNDEFINED, float) and
          math.isnan(args[0]) if args else True)
        n("isFinite", lambda this, args, i:
          math.isfinite(to_number(args[0] if args else UNDEFINED)))
        n("escape", lambda this, args, i:
          __import__("urllib.parse").parse.quote(to_string(args[0] if args else UNDEFINED), safe=""))
        n("unescape", lambda this, args, i:
          __import__("urllib.parse").parse.unquote(to_string(args[0] if args else UNDEFINED)))
        n("random", lambda this, args, i: float(self.rng.randrange(
            max(1, int(to_number(args[0] if args else 1))))))
        n("getTimer", lambda this, args, i:
          (time.time() - self.start_time) * 1000.0)
        n("getVersion", lambda this, args, i:
          "WIN 10,0,0,0")
        n("fscommand", lambda this, args, i: self._fscommand(args))
        n("eval", lambda this, args, i: self._eval(args))
        n("updateAfterEvent", lambda this, args, i: UNDEFINED)
        n("setInterval", lambda this, args, i: 0)
        n("clearInterval", lambda this, args, i: UNDEFINED)
        n("setTimeout", lambda this, args, i: 0)
        n("clearTimeout", lambda this, args, i: UNDEFINED)
        n("ASSetPropFlags", lambda this, args, i: UNDEFINED)

    def _trace(self, args):
        text = " ".join(to_string(a) for a in args)
        self.log("[trace] " + text)
        return UNDEFINED

    def _parse_int(self, args):
        s = to_string(args[0] if args else "").strip()
        radix = int(to_number(args[1])) if len(args) > 1 else 10
        try:
            if radix == 0:
                radix = 10
            sign = -1 if s.startswith("-") else 1
            if s[:1] in "+-":
                s = s[1:]
            out = ""
            for ch in s:
                if ch.lower() in "0123456789abcdefghijklmnopqrstuvwxyz"[:radix]:
                    out += ch
                else:
                    break
            return float(sign * int(out or "0", radix))
        except ValueError:
            return float("nan")

    def _parse_float(self, args):
        return to_number(to_string(args[0] if args else ""))

    def _fscommand(self, args):
        self.log("[fscommand] %s" % " ".join(to_string(a) for a in args))
        return UNDEFINED

    def _eval(self, args):
        self.log("[avm] eval(%s) not executed" %
                 to_string(args[0] if args else ""))
        return UNDEFINED

    def _install_prototypes(self):
        i = self
        object_proto = AVMObject(i)
        function_proto = AVMObject(i, object_proto)
        self.object_proto = object_proto
        self.function_proto = function_proto
        self.array_proto = AVMObject(i, object_proto)
        self.string_proto = AVMObject(i, object_proto)
        self.number_proto = AVMObject(i, object_proto)
        self.boolean_proto = AVMObject(i, object_proto)
        self.movieclip_proto = AVMObject(i, object_proto)
        self.textfield_proto = AVMObject(i, object_proto)

        def method(proto, name, fn):
            proto.attrs[name] = self.native(fn, name)

        def unsupported(proto, name):
            proto.attrs[name] = self.native(
                lambda this, args, interp, _n=name: (
                    interp.not_implemented("method " + _n),
                    UNDEFINED)[1], name)

        # Object
        method(object_proto, "toString",
               lambda this, args, i2: "[object Object]")
        method(object_proto, "valueOf", lambda this, args, i2: this)
        method(object_proto, "hasOwnProperty",
               lambda this, args, i2:
               to_string(args[0] if args else "") in this.attrs)
        method(object_proto, "isPropertyEnumerable",
               lambda this, args, i2: True)
        method(object_proto, "isPrototypeOf",
               lambda this, args, i2: False)
        method(object_proto, "addProperty",
               lambda this, args, i2: True)
        method(object_proto, "watch", lambda this, args, i2: True)
        method(object_proto, "unwatch", lambda this, args, i2: True)

        # Array
        def arr_push(this, args, i2):
            for a in args:
                this.items.append(a)
            return len(this.items)
        method(self.array_proto, "push", arr_push)
        method(self.array_proto, "pop",
               lambda this, args, i2: this.items.pop() if this.items else UNDEFINED)
        method(self.array_proto, "shift",
               lambda this, args, i2: this.items.pop(0) if this.items else UNDEFINED)
        method(self.array_proto, "unshift",
               lambda this, args, i2: ([this.items.insert(0, a) for a in
                                        reversed(args)], len(this.items))[1])
        method(self.array_proto, "reverse",
               lambda this, args, i2: (this.items.reverse(), this)[1])
        method(self.array_proto, "sort",
               lambda this, args, i2: (this.items.sort(
                   key=lambda v: to_string(v)), this)[1])
        method(self.array_proto, "join",
               lambda this, args, i2: to_string(args[0] if args else ",").join(
                   to_string(v) for v in this.items))
        method(self.array_proto, "slice",
               lambda this, args, i2: AVMArray(i2, this.items[
                   int(to_number(args[0])) if args else 0:
                   int(to_number(args[1])) if len(args) > 1 else None],
                   i2.array_proto))
        method(self.array_proto, "splice", self._array_splice)
        method(self.array_proto, "concat",
               lambda this, args, i2: AVMArray(
                   i2, this.items + [x for a in args for x in (
                       a.items if isinstance(a, AVMArray) else [a])],
                   i2.array_proto))
        method(self.array_proto, "toString",
               lambda this, args, i2: ",".join(to_string(v) for v in this.items))
        method(self.array_proto, "indexOf",
               lambda this, args, i2: float(self._index_of(this.items, args)))

        # String
        def s_method(name, fn):
            self.string_proto.attrs[name] = self.native(fn, name)
        s_method("toString", lambda this, args, i2: to_string(this))
        s_method("valueOf", lambda this, args, i2: to_string(this))
        s_method("charAt", lambda this, args, i2: (
            to_string(this)[int(to_number(args[0]))]
            if 0 <= int(to_number(args[0])) < len(to_string(this)) else ""))
        s_method("charCodeAt", lambda this, args, i2: (
            float(ord(to_string(this)[int(to_number(args[0]))]))
            if 0 <= int(to_number(args[0])) < len(to_string(this))
            else float("nan")))
        s_method("indexOf", lambda this, args, i2: float(to_string(this).find(
            to_string(args[0]), int(to_number(args[1])) if len(args) > 1 else 0)))
        s_method("lastIndexOf", lambda this, args, i2: float(
            to_string(this).rfind(to_string(args[0]))))
        s_method("substr", self._string_substr)
        s_method("substring", self._string_substring)
        s_method("slice", self._string_slice)
        s_method("toUpperCase", lambda this, args, i2: to_string(this).upper())
        s_method("toLowerCase", lambda this, args, i2: to_string(this).lower())
        s_method("split", lambda this, args, i2: AVMArray(
            i2, to_string(this).split(to_string(args[0])) if args else
            [to_string(this)], i2.array_proto))
        s_method("concat", lambda this, args, i2: to_string(this) + "".join(
            to_string(a) for a in args))
        s_method("replace", lambda this, args, i2: to_string(this).replace(
            to_string(args[0]), to_string(args[1]) if len(args) > 1 else ""))
        s_method("localeCompare", lambda this, args, i2: float(
            (to_string(this) > to_string(args[0])) -
            (to_string(this) < to_string(args[0]))))
        s_method("toString", lambda this, args, i2: to_string(this))
        s_method("valueOf", lambda this, args, i2: to_string(this))

        # Number
        method(self.number_proto, "toString",
               lambda this, args, i2: self._num_to_string(this, args))
        method(self.number_proto, "valueOf", lambda this, args, i2: this)
        method(self.number_proto, "toFixed", lambda this, args, i2:
               ("%." + str(int(to_number(args[0])) if args else 0) + "f") %
               to_number(this))
        method(self.number_proto, "toPrecision", lambda this, args, i2:
               to_string(this))
        # Boolean
        method(self.boolean_proto, "toString",
               lambda this, args, i2: "true" if truthy(this) else "false")
        method(self.boolean_proto, "valueOf", lambda this, args, i2: truthy(this))

        # MovieClip
        mp = self.movieclip_proto
        method(mp, "play", lambda this, args, i2: (this.play(), UNDEFINED)[1])
        method(mp, "stop", lambda this, args, i2: (this.stop(), UNDEFINED)[1])
        method(mp, "nextFrame", lambda this, args, i2:
               (this.next_frame(), UNDEFINED)[1])
        method(mp, "prevFrame", lambda this, args, i2:
               (this.prev_frame(), UNDEFINED)[1])
        method(mp, "gotoAndPlay", lambda this, args, i2:
               (this.goto_frame(args[0] if args else 1, stop=False), UNDEFINED)[1])
        method(mp, "gotoAndStop", lambda this, args, i2:
               (this.goto_frame(args[0] if args else 1, stop=True), UNDEFINED)[1])
        method(mp, "attachMovie", self._attach_movie)
        method(mp, "attachBitmap", lambda this, args, i2: (
            i2.not_implemented("MovieClip.attachBitmap"), UNDEFINED)[1])
        method(mp, "duplicateMovieClip", self._duplicate_movie)
        method(mp, "removeMovieClip", self._remove_movie)
        method(mp, "createEmptyMovieClip", self._create_empty)
        method(mp, "createTextField", self._create_textfield)
        method(mp, "getDepth", lambda this, args, i2: this.depth)
        method(mp, "swapDepths", self._swap_depths)
        method(mp, "getBounds", self._get_bounds)
        method(mp, "localToGlobal", self._local_to_global)
        method(mp, "globalToLocal", self._global_to_local)
        method(mp, "hitTest", self._hit_test)
        method(mp, "setMask", lambda this, args, i2:
               (setattr(this, "mask", args[0] if args else None), UNDEFINED)[1])
        method(mp, "startDrag", lambda this, args, i2: (
            i2.not_implemented("MovieClip.startDrag"), UNDEFINED)[1])
        method(mp, "stopDrag", lambda this, args, i2: UNDEFINED)
        method(mp, "loadMovie", lambda this, args, i2: (
            i2.log("[avm] loadMovie(%s) ignored" %
                   to_string(args[0] if args else "")), UNDEFINED)[1])
        method(mp, "loadVariables", lambda this, args, i2: UNDEFINED)
        method(mp, "unloadMovie", lambda this, args, i2: (
            this.parent.children.pop(this.depth, None) if this.parent else None,
            UNDEFINED)[1])
        method(mp, "getBytesLoaded", lambda this, args, i2: 1.0)
        method(mp, "getBytesTotal", lambda this, args, i2: 1.0)
        method(mp, "toString", lambda this, args, i2: this.path())
        method(mp, "valueOf", lambda this, args, i2: this)
        method(mp, "hasOwnProperty", lambda this, args, i2:
               to_string(args[0] if args else "") in this.vars)
        method(mp, "getInstanceAtDepth", self._instance_at_depth)
        for name in ("getURL", "loadMovieNum", "unloadMovieNum",
                     "getSWFVersion", "getTextSnapshot", "beginFill",
                     "beginGradientFill", "clear", "lineStyle", "lineTo",
                     "moveTo", "curveTo", "endFill"):
            unsupported(mp, name)

        # TextField
        tp = self.textfield_proto
        method(tp, "setTextFormat", lambda this, args, i2: UNDEFINED)
        method(tp, "getTextFormat", lambda this, args, i2: AVMObject(i2))
        method(tp, "removeTextField", lambda this, args, i2: (
            this.parent.children.pop(this.depth, None) if this.parent else None,
            UNDEFINED)[1])
        method(tp, "replaceSel", lambda this, args, i2: UNDEFINED)
        method(tp, "setSelection", lambda this, args, i2: UNDEFINED)
        method(tp, "getNewTextFormat", lambda this, args, i2: AVMObject(i2))
        method(tp, "toString", lambda this, args, i2: to_string(this.text or ""))

        # Constructors
        self.constructors = {}
        self._make_constructor("Object", lambda this, args, i2: this, object_proto)
        self._make_constructor("Array", self._ctor_array, self.array_proto)
        self._make_constructor("String", lambda this, args, i2: to_string(
            args[0]) if args else "", self.string_proto)
        self._make_constructor("Number", lambda this, args, i2: to_number(
            args[0]) if args else 0.0, self.number_proto)
        self._make_constructor("Boolean", lambda this, args, i2: truthy(
            args[0]) if args else False, self.boolean_proto)
        self._make_constructor("MovieClip", lambda this, args, i2: this,
                               self.movieclip_proto)
        self._make_constructor("TextField", lambda this, args, i2: this,
                               self.textfield_proto)
        self._make_constructor("Function", lambda this, args, i2: this,
                               self.function_proto)
        self._setup_object_static()
        self._setup_math()
        self._setup_date()
        self._setup_system_objects()

    def _ctor_array(self, this, args, i2):
        if len(args) == 1 and is_number(args[0]):
            return AVMArray(i2, [UNDEFINED] * int(args[0]), i2.array_proto)
        return AVMArray(i2, args, i2.array_proto)

    def _make_constructor(self, name, fn, proto):
        ctor = NativeFunction(self, fn, name)
        ctor.attrs["prototype"] = proto
        proto.attrs.setdefault("constructor", ctor)
        self.globals.attrs[name] = ctor
        self.constructors[name] = ctor

    def _setup_object_static(self):
        obj = self.constructors["Object"]
        obj.attrs["registerClass"] = self.native(self._register_class,
                                                "Object.registerClass")
        obj.attrs["getClass"] = self.native(
            lambda this, args, i2: i2.registered_classes.get(
                to_string(args[0] if args else ""), None),
            "Object.getClass")
        obj.attrs["registerClass"] = self.native(self._register_class,
                                                "Object.registerClass")
        obj.attrs["addProperty"] = self.native(
            lambda this, args, i2: True, "Object.addProperty")

    def _register_class(self, this, args, i2):
        if len(args) >= 2:
            # SWF emits registerClass(className, constructor).
            self.registered_classes[to_string(args[1])] = args[0]
            self.log("[avm] registerClass(%s) -> %s" %
                     (to_string(args[1]), type_of(args[0])))
        return UNDEFINED

    def _setup_math(self):
        m = AVMObject(self)
        self.globals.attrs["Math"] = m
        consts = {"PI": math.pi, "E": math.e, "LN2": math.log(2),
                  "LN10": math.log(10), "LOG2E": 1 / math.log(2),
                  "LOG10E": 1 / math.log(10), "SQRT2": math.sqrt(2),
                  "SQRT1_2": math.sqrt(0.5)}
        for k, v in consts.items():
            m.attrs[k] = v
        unary = {"abs": abs, "acos": math.acos, "asin": math.asin,
                 "atan": math.atan, "ceil": math.ceil, "cos": math.cos,
                 "exp": math.exp, "floor": math.floor, "log": math.log,
                 "sin": math.sin, "sqrt": math.sqrt, "tan": math.tan}
        for name, fn in unary.items():
            def wrap(this, args, i2, _fn=fn):
                try:
                    return float(_fn(to_number(args[0] if args else 0)))
                except (ValueError, OverflowError):
                    return float("nan")
            m.attrs[name] = self.native(wrap, name)
        m.attrs["round"] = self.native(
            lambda this, args, i2: float(math.floor(to_number(
                args[0] if args else 0) + 0.5)), "round")
        m.attrs["pow"] = self.native(
            lambda this, args, i2: float(to_number(args[0]) **
                                         to_number(args[1])), "pow")
        m.attrs["atan2"] = self.native(
            lambda this, args, i2: math.atan2(to_number(args[0]),
                                              to_number(args[1])), "atan2")
        m.attrs["max"] = self.native(
            lambda this, args, i2: max(to_number(a) for a in args), "max")
        m.attrs["min"] = self.native(
            lambda this, args, i2: min(to_number(a) for a in args), "min")
        m.attrs["random"] = self.native(
            lambda this, args, i2: self.rng.random(), "random")

    def _setup_date(self):
        d = NativeFunction(self, lambda this, args, i2: AVMObject(i2), "Date")
        d.attrs["prototype"] = AVMObject(self, self.object_proto)
        self.globals.attrs["Date"] = d
        for name in ("getTime", "getFullYear", "getMonth", "getDate",
                     "getDay", "getHours", "getMinutes", "getSeconds"):
            setattr(d, name, self.native(
                lambda this, args, i2, _n=name: 0.0, name))

    def _setup_system_objects(self):
        i = self
        # Mouse
        m = self.mouse
        m.attrs["show"] = self.native(lambda this, args, i2: UNDEFINED, "Mouse.show")
        m.attrs["hide"] = self.native(lambda this, args, i2: UNDEFINED, "Mouse.hide")
        m.attrs["addListener"] = self.native(
            lambda this, args, i2: (i.log("[avm] Mouse listener added"),
                                    UNDEFINED)[1], "Mouse.addListener")
        m.attrs["removeListener"] = self.native(
            lambda this, args, i2: UNDEFINED, "Mouse.removeListener")
        self.globals.attrs["Mouse"] = m
        # Key
        k = self.key
        for name, code in (("SPACE", 32), ("LEFT", 37), ("UP", 38),
                           ("RIGHT", 39), ("DOWN", 40), ("ENTER", 13),
                           ("TAB", 9), ("ESCAPE", 27), ("BACKSPACE", 8)):
            k.attrs[name] = code
        for name in ("isDown", "isToggled", "getCode", "getAscii"):
            k.attrs[name] = self.native(
                lambda this, args, i2, _n=name: (
                    i.not_implemented("Key." + _n), False)[1], name)
        k.attrs["addListener"] = self.native(
            lambda this, args, i2: (i.log("[avm] Key listener added"),
                                    UNDEFINED)[1], "Key.addListener")
        k.attrs["removeListener"] = self.native(
            lambda this, args, i2: UNDEFINED, "Key.removeListener")
        self.globals.attrs["Key"] = k
        # Selection
        s = self.selection
        s.attrs["getFocus"] = self.native(lambda this, args, i2: None,
                                          "Selection.getFocus")
        s.attrs["setFocus"] = self.native(
            lambda this, args, i2: (i.not_implemented("Selection.setFocus"),
                                    UNDEFINED)[1], "Selection.setFocus")
        s.attrs["addListener"] = self.native(lambda this, args, i2: UNDEFINED,
                                             "Selection.addListener")
        s.attrs["removeListener"] = self.native(lambda this, args, i2: UNDEFINED,
                                                "Selection.removeListener")
        self.globals.attrs["Selection"] = s
        # Stage
        st = self.stage
        st.attrs["addListener"] = self.native(lambda this, args, i2: UNDEFINED,
                                              "Stage.addListener")
        st.attrs["removeListener"] = self.native(
            lambda this, args, i2: UNDEFINED, "Stage.removeListener")
        st.attrs["scaleMode"] = "showAll"
        st.attrs["align"] = ""
        self.globals.attrs["Stage"] = st
        # System
        sysm = AVMObject(self)
        sysm.attrs["capabilities"] = AVMObject(self)
        sysm.attrs["security"] = AVMObject(self)
        sysm.attrs["useCodepage"] = False
        self.globals.attrs["System"] = sysm
        # Color
        color = NativeFunction(self, lambda this, args, i2: this, "Color")
        cp = AVMObject(self, self.object_proto)
        cp.attrs["setRGB"] = self.native(
            lambda this, args, i2: (i.not_implemented("Color.setRGB"),
                                    UNDEFINED)[1], "Color.setRGB")
        cp.attrs["setTransform"] = self.native(
            lambda this, args, i2: (i.not_implemented("Color.setTransform"),
                                    UNDEFINED)[1], "Color.setTransform")
        color.attrs["prototype"] = cp
        self.globals.attrs["Color"] = color
        # Sound, XML, LoadVars, LocalConnection: honest stubs.
        for cname in ("Sound", "XML", "XMLNode", "LoadVars", "LocalConnection",
                      "SharedObject", "NetConnection", "NetStream", "Video"):
            ctor = NativeFunction(self, lambda this, args, i2: AVMObject(i2),
                                  cname)
            ctor.attrs["prototype"] = AVMObject(self, self.object_proto)
            self.globals.attrs[cname] = ctor

    # -- helpers ----------------------------------------------------------
    def _index_of(self, items, args):
        needle = args[0] if args else UNDEFINED
        for idx, v in enumerate(items):
            if loose_eq(v, needle):
                return idx
        return -1

    def _array_splice(self, this, args, i2):
        start = int(to_number(args[0])) if args else 0
        count = int(to_number(args[1])) if len(args) > 1 else \
            len(this.items) - start
        removed = this.items[start:start + count]
        this.items[start:start + count] = args[2:]
        return AVMArray(i2, removed, i2.array_proto)

    def _string_substr(self, this, args, i2):
        s = to_string(this)
        start = int(to_number(args[0])) if args else 0
        if start < 0:
            start = max(0, len(s) + start)
        length = int(to_number(args[1])) if len(args) > 1 else len(s) - start
        return s[start:start + max(0, length)]

    def _string_substring(self, this, args, i2):
        s = to_string(this)
        a = int(to_number(args[0])) if args else 0
        b = int(to_number(args[1])) if len(args) > 1 else len(s)
        a, b = max(0, min(a, len(s))), max(0, min(b, len(s)))
        if a > b:
            a, b = b, a
        return s[a:b]

    def _string_slice(self, this, args, i2):
        s = to_string(this)
        a = int(to_number(args[0])) if args else 0
        b = int(to_number(args[1])) if len(args) > 1 else len(s)
        return s[a:b]

    def _num_to_string(self, this, args):
        radix = int(to_number(args[0])) if args else 10
        n = to_number(this)
        if radix == 10 or math.isnan(n) or math.isinf(n):
            return to_string(n)
        sign = "-" if n < 0 else ""
        n = abs(int(n))
        digits = "0123456789abcdefghijklmnopqrstuvwxyz"
        if n == 0:
            return "0"
        out = ""
        while n:
            out = digits[n % radix] + out
            n //= radix
        return sign + out

    # -- clip creation ----------------------------------------------------
    def create_clip(self, char_id, name, parent, depth, matrix=None,
                    cxform=None, init=None, class_name=None, definition=None):
        if definition is None:
            if char_id in self.movie.sprites:
                definition = self.movie.sprites[char_id]
            elif char_id in self.movie.shapes or char_id in self.movie.texts:
                definition = None
            else:
                self.not_implemented("character %d" % char_id)
                return None
        clip = MovieClip(self, definition, name or "", parent, depth, char_id)
        clip.matrix = matrix or (1.0, 0.0, 0.0, 1.0, 0.0, 0.0)
        if cxform is not None:
            clip.cxform = ([cxform[0][i] for i in range(4)],
                           [cxform[1][i] for i in range(4)])
        if char_id in self.movie.texts:
            tdef = self.movie.texts[char_id]
            clip.text = tdef.get("text", "")
            clip.text_def = tdef
            clip.vars.update({})
        symbol = class_name or self.movie.export_ids.get(char_id)
        ctor = self.registered_classes.get(symbol) if symbol else None
        if ctor is None and char_id in self.movie.sprites:
            ctor = self.registered_classes.get("__Packages." +
                                               (self.movie.export_ids.get(char_id) or ""))
        if init:
            for k, v in init.items():
                if isinstance(v, tuple) and v and v[0] == "register":
                    clip.vars[k] = UNDEFINED
                else:
                    clip.vars[k] = v
                    clip.set(k, v)
        if isinstance(ctor, AVMObject):
            proto = ctor.get("prototype")
            if isinstance(proto, AVMObject):
                clip.proto = proto
            for c in clip.children.values():
                c.proto = proto
            try:
                call_value(ctor, clip, [], self)
            except AVMThrow as exc:
                self.log("constructor %s threw %r" % (symbol, exc.value))
        elif clip.proto is None:
            clip.proto = self.movieclip_proto
        return clip

    def create_textfield(self, parent, name, depth, x, y, w, h):
        clip = MovieClip(self, None, name, parent, depth, None)
        clip.proto = self.textfield_proto
        clip.text = ""
        clip.vars["text"] = ""
        clip.frame_idx = 0
        clip._x, clip._y = x, y
        clip.text_bounds = (x, y, x + w, y + h)
        return clip

    def clip_bounds(self, clip):
        # Bounds of the clip in its parent coordinates.
        pts = [(0.0, 0.0)]
        if hasattr(clip, "text_def") and clip.text_def:
            b = clip.text_def["bounds"]
            pts = [(b[0], b[1]), (b[2], b[3])]
        elif clip.char_id in self.movie.shapes:
            b = self.movie.shapes[clip.char_id]["bounds"]
            pts = [(b[0], b[1]), (b[2], b[3])]
        elif clip.definition is not None:
            # union of child bounds
            xs = []
            ys = []
            for c in clip.children.values():
                cb = self.clip_bounds(c)
                if cb:
                    xs += [cb[0], cb[2]]
                    ys += [cb[1], cb[3]]
            if xs:
                pts = [(min(xs), min(ys)), (max(xs), max(ys))]
            else:
                return None
        a, b, c, d, tx, ty = clip.matrix
        sx = clip._xscale / 100.0
        sy = clip._yscale / 100.0
        out = []
        for x, y in pts:
            x2 = a * x + c * y + tx
            y2 = b * x + d * y + ty
            out.append((clip._x + x2 * sx, clip._y + y2 * sy))
        return [min(p[0] for p in out), min(p[1] for p in out),
                max(p[0] for p in out), max(p[1] for p in out)]

    def _attach_movie(self, this, args, i2):
        if not isinstance(this, MovieClip):
            return UNDEFINED
        name = to_string(args[0]) if args else ""
        newname = to_string(args[1]) if len(args) > 1 else name
        depth = int(to_number(args[2])) if len(args) > 2 else this.next_depth()
        init = args[3] if len(args) > 3 and isinstance(args[3], AVMObject) else None
        char_id = self.movie.exports.get(name)
        if char_id is None:
            self.not_implemented("attachMovie(%s)" % name)
            return UNDEFINED
        initd = {}
        if init is not None:
            for k in init.own_keys():
                initd[k] = init.get(k)
        clip = self.create_clip(char_id, newname, this, depth, None, None,
                                initd, None)
        if clip is not None:
            this.children[depth] = clip
            clip.ensure_initialized()
            clip.notify("onLoad")
        return clip if clip is not None else UNDEFINED

    def _duplicate_movie(self, this, args, i2):
        if not isinstance(this, MovieClip) or this.parent is None:
            return UNDEFINED
        name = to_string(args[0]) if args else this.name + "_copy"
        depth = int(to_number(args[1])) if len(args) > 1 else this.parent.next_depth()
        dup = self.create_clip(this.char_id, name, this.parent, depth,
                               this.matrix, None, dict(this.vars), None,
                               this.definition)
        if dup is not None:
            dup.proto = this.proto
            for k, v in this.vars.items():
                dup.vars[k] = v
            dup._x, dup._y = this._x, this._y
            dup._xscale, dup._yscale = this._xscale, this._yscale
            dup._alpha, dup._visible = this._alpha, this._visible
            dup._rotation = this._rotation
            this.parent.children[depth] = dup
            dup.ensure_initialized()
        return dup if dup is not None else UNDEFINED

    def _remove_movie(self, this, args, i2):
        if isinstance(this, MovieClip) and this.parent is not None:
            this.parent.children.pop(this.depth, None)
        return UNDEFINED

    def _create_empty(self, this, args, i2):
        if not isinstance(this, MovieClip):
            return UNDEFINED
        name = to_string(args[0]) if args else ""
        depth = int(to_number(args[1])) if len(args) > 1 else this.next_depth()
        clip = MovieClip(self, None, name, this, depth)
        clip.proto = self.movieclip_proto
        this.children[depth] = clip
        return clip

    def _create_textfield(self, this, args, i2):
        if not isinstance(this, MovieClip):
            return UNDEFINED
        name = to_string(args[0]) if args else ""
        depth = int(to_number(args[1])) if len(args) > 1 else this.next_depth()
        x = to_number(args[2]) if len(args) > 2 else 0
        y = to_number(args[3]) if len(args) > 3 else 0
        w = to_number(args[4]) if len(args) > 4 else 100
        h = to_number(args[5]) if len(args) > 5 else 20
        clip = self.create_textfield(this, name, depth, x, y, w, h)
        this.children[depth] = clip
        return clip

    def _swap_depths(self, this, args, i2):
        if not isinstance(this, MovieClip) or this.parent is None or not args:
            return UNDEFINED
        other = args[0]
        if isinstance(other, MovieClip):
            od = other.depth
            other.depth = this.depth
        else:
            od = int(to_number(other))
        p = this.parent
        p.children.pop(this.depth, None)
        p.children[od] = this
        this.depth = od
        return UNDEFINED

    def _instance_at_depth(self, this, args, i2):
        if not isinstance(this, MovieClip) or not args:
            return None
        return this.children.get(int(to_number(args[0])), None)

    def _get_bounds(self, this, args, i2):
        b = self.clip_bounds(this)
        if b is None:
            b = [0.0, 0.0, 0.0, 0.0]
        return _obj_from_dict(i2, {"xMin": b[0], "yMin": b[1],
                                   "xMax": b[2], "yMax": b[3]})

    def _local_to_global(self, this, args, i2):
        if not args:
            return UNDEFINED
        p = args[0]
        x, y = to_number(p.get("x")), to_number(p.get("y"))
        return _obj_from_dict(i2, {"x": this._x + x, "y": this._y + y})

    def _global_to_local(self, this, args, i2):
        if not args:
            return UNDEFINED
        p = args[0]
        x, y = to_number(p.get("x")), to_number(p.get("y"))
        return _obj_from_dict(i2, {"x": x - this._x, "y": y - this._y})

    def _hit_test(self, this, args, i2):
        b = self.clip_bounds(this)
        if b is None:
            return False
        if len(args) == 2:
            x, y = to_number(args[0]), to_number(args[1])
            return b[0] <= x <= b[2] and b[1] <= y <= b[3]
        return False

    # -- bytecode ---------------------------------------------------------
    def run_frame_scripts(self):
        pass

    def execute(self, code, scope, pc_base=0):
        stack = []
        self._exec_block(code, scope, stack, pc_base)
        return stack[-1] if stack else UNDEFINED

    def _exec_block(self, code, scope, stack, pc_base=0):
        pc = 0
        pool = []
        target = None  # SetTarget override
        n = len(code)
        # A with-block sets a scope prefix; handled by recursion.
        while pc < n:
            start = pc
            op = code[pc]
            pc += 1
            if op == 0x00:
                return
            body = b""
            if op >= 0x80:
                if pc + 2 > n:
                    self.not_implemented("truncated action at %d" % start)
                    return
                ln = struct.unpack_from("<H", code, pc)[0]
                pc += 2
                body = code[pc:pc + ln]
                pc += ln
            slam = (start + (3 + len(body) if op >= 0x80 else 1))
            try:
                self._action(op, body, stack, scope, target, pc_base + start,
                             slam, pool, code, start)
            except _Return:
                raise
            except AVMThrow:
                raise
            except Exception as exc:
                self.not_implemented("%s (%r)" % (ACTION_NAMES.get(op, "0x%02x" % op), exc),
                                     pc_base + start)
            if op == 0x88:
                pool = getattr(self, "_last_pool", pool)
            if op == 0x8B:  # SetTarget
                target = getattr(self, "_last_target", target)
            if op == 0x20:  # SetTarget2
                target = getattr(self, "_last_target", target)

    def _action(self, op, b, stack, scope, target, pc, slam, pool, code, start):
        def pop():
            return stack.pop() if stack else UNDEFINED

        def num(v):
            return to_number(v)

        # ---- stack / variables ---------------------------------------
        if op == 0x96:  # Push
            for v in decode_push(b):
                if isinstance(v, tuple) and v and v[0] == "constant":
                    idx = v[1]
                    if idx < len(pool):
                        stack.append(pool[idx])
                    else:
                        self.not_implemented("constant %d" % idx, pc)
                        stack.append(UNDEFINED)
                elif isinstance(v, tuple) and v and v[0] == "register":
                    reg = v[1]
                    if isinstance(scope, Activation) and reg < len(scope.registers):
                        stack.append(scope.registers[reg])
                    else:
                        stack.append(UNDEFINED)
                else:
                    stack.append(v)
            return
        if op == 0x17:
            pop()
            return
        if op == 0x1C:  # GetVariable
            name = to_string(pop())
            stack.append(self._get_var(scope, name, target))
            return
        if op == 0x1D:  # SetVariable
            value = pop()
            name = to_string(pop())
            self._set_var(scope, name, value, target)
            return
        if op == 0x1A and False:
            return
        if op == 0x3C:  # DefineLocal
            value = pop()
            name = to_string(pop())
            if isinstance(scope, Activation):
                scope.locals[name] = value
            else:
                scope.set_var(name, value, self)
            return
        if op == 0x41:  # DefineLocal2
            name = to_string(pop())
            if isinstance(scope, Activation):
                scope.locals.setdefault(name, UNDEFINED)
            else:
                scope.set_var(name, UNDEFINED, self)
            return
        if op == 0x3A:  # Delete
            name = to_string(pop())
            obj = pop()
            if isinstance(obj, MovieClip):
                obj.delete(name)
            elif isinstance(obj, AVMObject):
                obj.delete(name)
            return
        if op == 0x3B:  # Delete2
            name = to_string(pop())
            if isinstance(scope, Activation):
                scope.locals.pop(name, None)
            else:
                scope.set_var(name, UNDEFINED, self)
            return
        if op == 0x4E:  # GetMember
            name = to_string(pop())
            obj = pop()
            stack.append(self._get_member(obj, name))
            return
        if op == 0x4F:  # SetMember
            value = pop()
            name = to_string(pop())
            obj = pop()
            self._set_member(obj, name, value)
            return
        if op == 0x20:  # SetTarget2
            t = to_string(pop())
            self._last_target = self._resolve_path(t)
            return
        if op == 0x8B:  # SetTarget
            t = _read_string(b, 0)[0] if b else ""
            self._last_target = self._resolve_path(t) if t else None
            return
        if op == 0x8C:  # GotoLabel
            label = _read_string(b, 0)[0]
            clip = self._current_clip(scope, target)
            if clip is not None:
                clip.goto_frame(label)
            return
        if op == 0x94:  # With
            obj = pop()
            if not isinstance(obj, AVMObject):
                obj = AVMObject(self)
            inner = WithScope(obj, scope)
            self._exec_block(b, inner, stack, pc)
            return
        if op == 0x52:  # CallMethod
            name = to_string(pop())
            obj = pop()
            nargs = int(to_number(pop()))
            args = [pop() for _ in range(nargs)][::-1]
            fn = self._get_member(obj, name)
            if not isinstance(fn, AVMObject):
                if isinstance(obj, MovieClip) and name == "onLoad":
                    return
                self.not_implemented("call %s on %r" % (name, obj), pc)
                stack.append(UNDEFINED)
                return
            try:
                stack.append(call_value(fn, obj, args, self))
            except AVMThrow as exc:
                self._uncaught(exc, pc)
                stack.append(UNDEFINED)
            return
        if op == 0x3D:  # CallFunction
            fname = to_string(pop())
            nargs = int(to_number(pop()))
            args = [pop() for _ in range(nargs)][::-1]
            fn = self._get_var(scope, fname, target)
            if not isinstance(fn, AVMObject):
                self.not_implemented("callFunction %s" % fname, pc)
                stack.append(UNDEFINED)
                return
            this = self._current_clip(scope, target)
            try:
                stack.append(call_value(fn, this, args, self))
            except AVMThrow as exc:
                self._uncaught(exc, pc)
                stack.append(UNDEFINED)
            return
        if op == 0x40:  # NewObject
            nargs = int(to_number(pop()))
            args = [pop() for _ in range(nargs)][::-1]
            ctor = pop()
            stack.append(self._construct(ctor, args))
            return
        if op == 0x53:  # NewMethod
            name = to_string(pop())
            obj = pop()
            nargs = int(to_number(pop()))
            args = [pop() for _ in range(nargs)][::-1]
            ctor = self._get_member(obj, name)
            stack.append(self._construct(ctor, args))
            return
        if op == 0x45:  # TargetPath
            obj = pop()
            stack.append(obj.path() if isinstance(obj, MovieClip) else "")
            return
        if op == 0x44:  # TypeOf
            stack.append(type_of(pop()))
            return
        if op == 0x54:  # InstanceOf
            ctor = pop()
            obj = pop()
            stack.append(self._instance_of(obj, ctor))
            return
        if op == 0x69:  # Extends
            super_ctor = pop()
            ctor = pop()
            if isinstance(ctor, AVMObject) and isinstance(super_ctor, AVMObject):
                proto = ctor.get("prototype")
                sproto = super_ctor.get("prototype")
                if isinstance(proto, AVMObject):
                    proto.proto = sproto
            return
        if op == 0x2B:  # CastOp
            ctor = pop()
            obj = pop()
            stack.append(obj if self._instance_of(obj, ctor) else None)
            return
        if op == 0x2C:
            pop()
            pop()
            return
        if op == 0x3E:  # Return
            raise _Return(pop())
        if op == 0x2A:  # Throw
            raise AVMThrow(pop())
        if op == 0x8F:  # Try
            self._action_try(b, stack, scope, target, pc, slam, pool, code)
            return

        # ---- arithmetic / logic -------------------------------------
        if op == 0x0A:  # Add (old)
            v2, v1 = pop(), pop()
            if isinstance(v1, str) or isinstance(v2, str):
                stack.append(to_string(v1) + to_string(v2))
            else:
                stack.append(num(v1) + num(v2))
            return
        if op == 0x47:  # Add2
            v2, v1 = pop(), pop()
            stack.append(add2(v1, v2))
            return
        if op == 0x0B: v2, v1 = pop(), pop(); stack.append(num(v1) - num(v2)); return
        if op == 0x0C: v2, v1 = pop(), pop(); stack.append(num(v1) * num(v2)); return
        if op == 0x0D: v2, v1 = pop(), pop(); stack.append(num(v1) / num(v2)); return
        if op == 0x3F: v2, v1 = pop(), pop(); stack.append(math.fmod(num(v1), num(v2))); return
        if op == 0x0E: v2, v1 = pop(), pop(); stack.append(loose_eq(v1, v2)); return
        if op == 0x49: v2, v1 = pop(), pop(); stack.append(loose_eq(v1, v2)); return
        if op == 0x66: v2, v1 = pop(), pop(); stack.append(strict_eq(v1, v2)); return
        if op == 0x0F: v2, v1 = pop(), pop(); stack.append(num(v1) < num(v2)); return
        if op == 0x48: v2, v1 = pop(), pop(); stack.append(num(v1) < num(v2)); return
        if op == 0x67: v2, v1 = pop(), pop(); stack.append(num(v1) > num(v2)); return
        if op == 0x13: v2, v1 = pop(), pop(); stack.append(to_string(v1) == to_string(v2)); return
        if op == 0x29: v2, v1 = pop(), pop(); stack.append(to_string(v1) < to_string(v2)); return
        if op == 0x68: v2, v1 = pop(), pop(); stack.append(to_string(v1) > to_string(v2)); return
        if op == 0x10: v2, v1 = pop(), pop(); stack.append(truthy(v1) and truthy(v2)); return
        if op == 0x11: v2, v1 = pop(), pop(); stack.append(truthy(v1) or truthy(v2)); return
        if op == 0x12: stack.append(not truthy(pop())); return
        if op == 0x21: v2, v1 = pop(), pop(); stack.append(to_string(v1) + to_string(v2)); return
        if op == 0x14: stack.append(float(len(to_string(pop())))); return
        if op == 0x15:
            count = int(to_number(pop()))
            index = int(to_number(pop()))
            s = to_string(pop())
            stack.append(s[index:index + count])
            return
        if op == 0x18: stack.append(float(int(num(pop())))); return
        if op == 0x4A: stack.append(num(pop())); return
        if op == 0x4B: stack.append(to_string(pop())); return
        if op == 0x50:
            stack.append(num(pop()) + 1); return
        if op == 0x51:
            stack.append(num(pop()) - 1); return
        if op == 0x4C: stack.append(stack[-1] if stack else UNDEFINED); return
        if op == 0x4D:
            if len(stack) >= 2:
                stack[-1], stack[-2] = stack[-2], stack[-1]
            return
        if op == 0x60: v2, v1 = pop(), pop(); stack.append(float(to_int32(v1) & to_int32(v2))); return
        if op == 0x61: v2, v1 = pop(), pop(); stack.append(float(to_int32(v1) | to_int32(v2))); return
        if op == 0x62: v2, v1 = pop(), pop(); stack.append(float(to_int32(v1) ^ to_int32(v2))); return
        if op == 0x63: v2, v1 = pop(), pop(); stack.append(float(to_int32(v1) << (to_int32(v2) & 31))); return
        if op == 0x64: v2, v1 = pop(), pop(); stack.append(float(to_int32(v1) >> (to_int32(v2) & 31))); return
        if op == 0x65: v2, v1 = pop(), pop(); stack.append(float((to_int32(v1) & 0xFFFFFFFF) >> (to_int32(v2) & 31))); return
        if op == 0x2D:  # FsCommand2
            self.log("[fscommand2] " + " ".join(to_string(x) for x in
                                                [pop() for _ in range(min(2, len(stack)))]))
            return

        # ---- display / timeline -------------------------------------
        if op == 0x06:  # Play
            clip = self._current_clip(scope, target)
            if clip: clip.play()
            return
        if op == 0x07:  # Stop
            clip = self._current_clip(scope, target)
            if clip: clip.stop()
            return
        if op == 0x04:  # NextFrame
            clip = self._current_clip(scope, target)
            if clip: clip.next_frame()
            return
        if op == 0x05:  # PreviousFrame
            clip = self._current_clip(scope, target)
            if clip: clip.prev_frame()
            return
        if op == 0x08:  # ToggleQuality
            return
        if op == 0x09:  # StopSounds
            return
        if op == 0x22:  # GetProperty
            idx = int(to_number(pop()))
            obj = pop()
            stack.append(self._get_prop(obj, idx))
            return
        if op == 0x23:  # SetProperty
            value = pop()
            idx = int(to_number(pop()))
            obj = pop()
            self._set_prop(obj, idx, value)
            return
        if op == 0x81:  # GotoFrame
            frame = struct.unpack_from("<H", b, 0)[0]
            clip = self._current_clip(scope, target)
            if clip: clip.goto_frame(frame - 1)
            return
        if op == 0x9F:  # GotoFrame2
            flags = b[0] if b else 0
            frame = None
            if flags & 0x02:
                frame = to_number(pop())
            clip = self._current_clip(scope, target)
            if clip is not None:
                if frame is None:
                    clip.goto_frame(clip.frame_idx, stop=bool(flags & 0x01))
                else:
                    clip.goto_frame(int(frame) - 1, stop=bool(flags & 0x01))
            return
        if op == 0x8A:  # WaitForFrame
            return
        if op == 0x8D:  # WaitForFrame2
            pop()
            return
        if op == 0x99:  # Jump
            self._jump(code, start, b)
            return
        if op == 0x9D:  # If
            cond = pop()
            offset = struct.unpack_from("<h", b, 0)[0]
            if not truthy(cond):
                self._set_pc(self, slam + offset)
            return
        if op == 0x9E:  # Call
            frame = int(to_number(pop()))
            clip = self._current_clip(scope, target)
            if clip is not None:
                frames = clip.frame_list()
                if 0 <= frame < len(frames):
                    for body in frames[frame]["actions"]:
                        self.execute(body, FrameScope(clip))
            return
        if op == 0x9A:  # GetURL2
            self.not_implemented("GetURL2", pc)
            return
        if op == 0x83:  # GetURL (SWF3)
            self.not_implemented("GetURL", pc)
            return
        if op == 0x26:  # Trace
            self.log("[trace] " + to_string(pop()))
            return
        if op == 0x30:  # RandomNumber
            mx = int(to_number(pop()))
            stack.append(float(self.rng.randrange(max(1, mx))))
            return
        if op == 0x34:  # GetTime
            stack.append((time.time() - self.start_time) * 1000.0)
            return
        if op == 0x31: stack.append(float(len(to_string(pop())))); return
        if op == 0x32:
            s = to_string(pop())
            stack.append(float(ord(s[0])) if s else 0.0)
            return
        if op == 0x33:
            n = int(to_number(pop()))
            stack.append(chr(n & 0xFFFF) if n else "")
            return
        if op == 0x35:
            count = int(to_number(pop())); index = int(to_number(pop()))
            stack.append(to_string(pop())[index:index + count]); return
        if op == 0x36:
            s = to_string(pop()); stack.append(float(ord(s[0])) if s else 0.0); return
        if op == 0x37:
            n = int(to_number(pop())); stack.append(chr(n)); return
        if op == 0x46:  # Enumerate
            obj = pop()
            stack.append(None)
            for k in self._enumerate(obj):
                stack.append(k)
            return
        if op == 0x55:  # Enumerate2
            obj = pop()
            stack.append(None)
            for k in self._enumerate(obj):
                stack.append(k)
            return
        if op == 0x42:  # InitArray
            count = int(to_number(pop()))
            items = [pop() for _ in range(count)][::-1]
            stack.append(AVMArray(self, items, self.array_proto))
            return
        if op == 0x43:  # InitObject
            count = int(to_number(pop()))
            obj = AVMObject(self, self.object_proto)
            for _ in range(count):
                value = pop()
                name = to_string(pop())
                obj.set(name, value)
            stack.append(obj)
            return
        if op == 0x87:  # StoreRegister (GFx keeps the value on the stack)
            reg = b[0] if b else 0
            if isinstance(scope, Activation):
                if reg >= len(scope.registers):
                    scope.registers.extend([UNDEFINED] *
                                           (reg + 1 - len(scope.registers)))
                scope.registers[reg] = stack[-1] if stack else UNDEFINED
            return
        if op == 0x88:  # ConstantPool
            count = struct.unpack_from("<H", b, 0)[0]
            pos = 2
            vals = []
            for _ in range(count):
                s, pos = _read_string(b, pos)
                vals.append(s)
            self._last_pool = vals
            if isinstance(scope, Activation):
                scope.pool = vals
            return
        if op == 0x27:  # StartDrag
            self.not_implemented("StartDrag", pc)
            return
        if op == 0x28:
            return
        if op in (0x8E, 0x9B):
            fn = self._define_function(b, scope, op == 0x8E)
            if not fn.name:
                stack.append(fn)
            return
        if op in (0x01, 0x02, 0x03):
            # GFx marker bytes inside/after function bodies; no effect.
            self.approximate("gfx-marker-0x%02x" % op)
            return
        # Unknown action
        self.not_implemented(ACTION_NAMES.get(op, "action_0x%02x" % op), pc)

    # -- action helpers ---------------------------------------------------
    def _jump(self, code, start, body):
        pass

    def _set_pc(self, interp, value):
        pass

    def _action_try(self, b, stack, scope, target, pc, slam, pool, code):
        flags = b[0]
        try_size, catch_size, finally_size = struct.unpack_from("<HHH", b, 1)
        p = 7
        catch_name = ""
        if flags & 0x02:
            catch_name, p = _read_string(b, p)
        catch_reg = b[p] if flags & 0x04 and p < len(b) else None
        body = b[p:]
        try_block = body[:try_size]
        rest = body[try_size:]
        catch_block = rest[:catch_size]
        finally_block = rest[catch_size:catch_size + finally_size]
        try:
            try:
                self._exec_block(try_block, scope, stack, pc)
            except AVMThrow as exc:
                if catch_block:
                    if catch_name:
                        self._scope_set(scope, catch_name, exc.value)
                    if catch_reg is not None and isinstance(scope, Activation):
                        scope.registers[catch_reg] = exc.value
                    self._exec_block(catch_block, scope, stack, pc)
                else:
                    raise
        finally:
            if finally_block:
                self._exec_block(finally_block, scope, stack, pc)

    def _define_function_stream(self, op, b, code, body_start, scope):
        is2 = (op == 0x8E)
        p = 0
        name, p = _read_string(b, p)
        nparams = struct.unpack_from("<H", b, p)[0]
        p += 2
        regs = 0
        preload = {}
        params = []
        param_regs = []
        suppress_this = False
        if is2:
            regs = b[p]
            p += 1
            flags = struct.unpack_from("<H", b, p)[0]
            p += 2
            reg_idx = 1
            for bit, key in ((0x0001, "this"), (0x0002, "_parent"),
                             (0x0004, "_root"), (0x0020, "super"),
                             (0x0080, "arguments"), (0x0200, "_global")):
                if flags & bit:
                    preload[key] = reg_idx
                    reg_idx += 1
            suppress_this = bool(flags & 0x0100)
            for _ in range(nparams):
                if p < len(b):
                    param_regs.append(b[p])
                    p += 1
        else:
            for _ in range(nparams):
                pname, p = _read_string(b, p)
                params.append(pname)
        code_size = struct.unpack_from("<H", b, p)[0]
        p += 2
        body = code[body_start:body_start + code_size]
        fn = AVM1Function(self, params, body, [], name, regs, 0, preload)
        fn.param_regs = param_regs
        fn.suppress_this = suppress_this
        if isinstance(scope, Activation):
            fn.scope = [scope] + scope.fn.scope
        else:
            fn.scope = [scope]
        return fn, code_size

    def _define_function(self, b, scope, is2):
        fn, _ = self._define_function_stream(
            0x8E if is2 else 0x9B, b, b, len(b), scope)
        return fn

    def _scope_list(self, scope):
        if isinstance(scope, Activation):
            return [scope] + scope.fn.scope
        return [scope]

    def _scope_set(self, scope, name, value):
        if isinstance(scope, Activation):
            scope.locals[name] = value
        else:
            scope.set_var(name, value, self)

    def _get_var(self, scope, name, target=None):
        if name == "this":
            return self._current_clip(scope, target)
        if name.startswith("_global"):
            rest = name[7:].lstrip(".")
            return self._resolve_path(rest) if rest else self.globals
        base = self._resolve_path(name, scope, target)
        return base

    def _set_var(self, scope, name, value, target=None):
        if "." in name:
            parts = name.split(".")
            obj = self._resolve_path(".".join(parts[:-1]), scope, target)
            self._set_member(obj, parts[-1], value)
            return
        if isinstance(scope, Activation):
            scope.set_var(name, value, self)
        else:
            scope.set_var(name, value, self)

    def _resolve_path(self, name, scope=None, target=None):
        if name == "" or name is None:
            return self._current_clip(scope, target)
        if name in ("this",):
            return self._current_clip(scope, target)
        if name.startswith("_global"):
            rest = name[7:].lstrip(".")
            if not rest:
                return self.globals
            name = rest
            base = self.globals
            parts = name.split(".")
            for p in parts:
                base = self._get_member(base, p)
            return base
        parts = name.split(".")
        base = None
        first = parts[0]
        if scope is not None:
            base = self._lookup_scope(scope, first)
        if base is UNDEFINED or base is None:
            base = self._lookup_scope(FrameScope(self.root), first)
        if base is UNDEFINED or base is None:
            base = self.globals.attrs.get(first, UNDEFINED)
        for p in parts[1:]:
            if base is UNDEFINED:
                return UNDEFINED
            base = self._get_member(base, p)
        return base

    def _lookup_scope(self, scope, name):
        if isinstance(scope, WithScope):
            v = scope.get(name)
            if v is not UNDEFINED:
                return v
            return scope.parent_lookup(name)
        if isinstance(scope, Activation):
            v = scope.locals.get(name, UNDEFINED)
            if v is not UNDEFINED:
                return v
            for s in scope.fn.scope:
                if isinstance(s, WithScope):
                    v = s.get(name)
                elif isinstance(s, AVMObject):
                    v = s.get(name)
                else:
                    v = UNDEFINED
                if v is not UNDEFINED:
                    return v
            return UNDEFINED
        if isinstance(scope, FrameScope):
            return scope.get(name)
        if isinstance(scope, AVMObject):
            v = scope.get(name)
            return v
        return UNDEFINED

    def _current_clip(self, scope, target=None):
        if target is not None:
            return target
        if isinstance(scope, Activation):
            this = scope.locals.get("this")
            if isinstance(this, MovieClip):
                return this
        if isinstance(scope, WithScope):
            return self._current_clip(scope.parent, target)
        if isinstance(scope, FrameScope):
            return scope.clip
        if isinstance(scope, MovieClip):
            return scope
        return self.root

    def _get_member(self, obj, name):
        if obj is UNDEFINED:
            return UNDEFINED
        if name == "_global":
            return self.globals
        if isinstance(obj, MovieClip):
            v = get_property(obj, name, self)
            if v is not UNDEFINED:
                return v
            return UNDEFINED
        v = get_property(obj, name, self)
        if v is not UNDEFINED:
            return v
        if isinstance(obj, AVMObject):
            return obj.get(name)
        return UNDEFINED

    def _set_member(self, obj, name, value):
        if isinstance(obj, MovieClip):
            if set_property(obj, name, value, self):
                return
            obj.vars[name] = value
            return
        if isinstance(obj, AVMObject):
            obj.set(name, value)
        return

    def _get_prop(self, obj, idx):
        name = PROP_INDEX.get(idx)
        if name is None:
            self.not_implemented("property index %d" % idx)
            return UNDEFINED
        return get_property(obj, name, self)

    def _set_prop(self, obj, idx, value):
        name = PROP_INDEX.get(idx)
        if name is None:
            self.not_implemented("property index %d" % idx)
            return
        if isinstance(obj, MovieClip) or name == "_alpha":
            set_property(obj, name, value, self)

    def _enumerate(self, obj):
        if isinstance(obj, AVMObject):
            return obj.own_keys()
        return []

    def _construct(self, ctor, args):
        if not isinstance(ctor, AVMObject):
            return AVMObject(self, self.object_proto)
        proto = ctor.get("prototype")
        obj = AVMObject(self, proto if isinstance(proto, AVMObject)
                        else self.object_proto)
        fn = ctor
        result = call_value(fn, obj, args, self)
        if isinstance(result, AVMObject):
            return result
        return obj

    def _instance_of(self, obj, ctor):
        if not isinstance(ctor, AVMObject) or not isinstance(obj, AVMObject):
            return False
        proto = ctor.get("prototype")
        p = obj.proto
        while p is not None:
            if p is proto:
                return True
            p = p.proto
        return False

    def _uncaught(self, exc, pc):
        self.log("[avm] uncaught throw %r at pc=%s" % (exc.value, pc))

    def report(self):
        return {
            "unknown": dict(sorted(self.unknown.items(),
                                   key=lambda kv: -kv[1])),
            "unknown_count": self.unknown_count,
            "approximations": dict(self.approx),
            "traces": self.trace_log,
        }


class WithScope:
    def __init__(self, obj, parent):
        self.obj = obj
        self.parent = parent

    def get(self, name):
        return self.obj.get(name)

    def set(self, name, value):
        self.obj.set(name, value)

    def get_var(self, name, interp):
        v = self.obj.get(name)
        if v is not UNDEFINED:
            return v
        return _scope_get(self.parent, name, interp) if hasattr(self.parent, "get_var") else UNDEFINED

    def set_var(self, name, value, interp):
        self.obj.set(name, value)

    def parent_lookup(self, name):
        if isinstance(self.parent, WithScope):
            v = self.parent.get(name)
            if v is not UNDEFINED:
                return v
            return self.parent.parent_lookup(name)
        if isinstance(self.parent, AVMObject):
            return self.parent.get(name)
        if hasattr(self.parent, "get_var"):
            return self.parent.get_var(name, None)
        return UNDEFINED


def _scope_get(scope, name, interp):
    if isinstance(scope, AVMObject):
        return scope.get(name)
    return scope.get_var(name, interp)


def add2(a, b):
    pa = a.to_primitive("number") if isinstance(a, AVMObject) else a
    pb = b.to_primitive("number") if isinstance(b, AVMObject) else b
    if isinstance(pa, str) or isinstance(pb, str):
        return to_string(pa) + to_string(pb)
    return to_number(pa) + to_number(pb)


def type_of(v):
    if v is UNDEFINED:
        return "undefined"
    if v is None:
        return "null"
    if isinstance(v, bool):
        return "boolean"
    if is_number(v):
        return "number"
    if isinstance(v, str):
        return "string"
    if isinstance(v, (AVM1Function, NativeFunction, BoundMethod)):
        return "function"
    return "movieclip" if isinstance(v, MovieClip) else "object"


def _obj_from_dict(interp, d):
    o = AVMObject(interp, interp.object_proto)
    for k, v in d.items():
        o.set(k, v)
    return o


def decode_push(b):
    vals = []
    p = 0
    n = len(b)
    while p < n:
        t = b[p]
        p += 1
        if t == 0:  # GFx null-terminated string (Skyrim Scaleform form)
            e = b.index(0, p) if 0 in b[p:] else n
            vals.append(b[p:e].decode("latin-1"))
            p = e + 1
        elif t == 1:
            vals.append(struct.unpack_from("<f", b, p)[0]); p += 4
        elif t == 2:
            vals.append(None)
        elif t == 3:
            vals.append(UNDEFINED)
        elif t == 4:
            vals.append(("register", b[p])); p += 1
        elif t == 5:
            vals.append(bool(b[p])); p += 1
        elif t == 6:
            vals.append(struct.unpack_from("<d", b, p)[0]); p += 8
        elif t == 7:
            vals.append(float(struct.unpack_from("<i", b, p)[0])); p += 4
        elif t == 8:
            vals.append(("constant", b[p])); p += 1
        elif t == 9:
            vals.append(("constant", struct.unpack_from("<H", b, p)[0])); p += 2
        else:
            raise AVMError("Push value type %d" % t)
    return vals


ACTION_NAMES = {
    0x00: "End", 0x04: "NextFrame", 0x05: "PreviousFrame", 0x06: "Play",
    0x07: "Stop", 0x08: "ToggleQuality", 0x09: "StopSounds", 0x0A: "Add",
    0x0B: "Subtract", 0x0C: "Multiply", 0x0D: "Divide", 0x0E: "Equals",
    0x0F: "Less", 0x10: "And", 0x11: "Or", 0x12: "Not",
    0x13: "StringEquals", 0x14: "StringLength", 0x15: "StringExtract",
    0x17: "Pop", 0x18: "ToInteger", 0x1C: "GetVariable",
    0x1D: "SetVariable", 0x20: "SetTarget2", 0x21: "StringAdd",
    0x22: "GetProperty", 0x23: "SetProperty", 0x24: "CloneSprite",
    0x25: "RemoveSprite", 0x26: "Trace", 0x27: "StartDrag",
    0x28: "EndDrag", 0x29: "StringLess", 0x2A: "Throw", 0x2B: "CastOp",
    0x2C: "ImplementsOp", 0x2D: "FsCommand2", 0x30: "RandomNumber",
    0x31: "MBStringLength", 0x32: "CharToAscii", 0x33: "AsciiToChar",
    0x34: "GetTime", 0x35: "MBStringExtract", 0x36: "MBCharToAscii",
    0x37: "MBAsciiToChar", 0x3A: "Delete", 0x3B: "Delete2",
    0x3C: "DefineLocal", 0x3D: "CallFunction", 0x3E: "Return",
    0x3F: "Modulo", 0x40: "NewObject", 0x41: "DefineLocal2",
    0x42: "InitArray", 0x43: "InitObject", 0x44: "TypeOf",
    0x45: "TargetPath", 0x46: "Enumerate", 0x47: "Add2", 0x48: "Less2",
    0x49: "Equals2", 0x4A: "ToNumber", 0x4B: "ToString",
    0x4C: "PushDuplicate", 0x4D: "StackSwap", 0x4E: "GetMember",
    0x4F: "SetMember", 0x50: "Increment", 0x51: "Decrement",
    0x52: "CallMethod", 0x53: "NewMethod", 0x54: "InstanceOf",
    0x55: "Enumerate2", 0x60: "BitAnd", 0x61: "BitOr", 0x62: "BitXor",
    0x63: "BitLShift", 0x64: "BitRShift", 0x65: "BitURShift",
    0x66: "StrictEquals", 0x67: "Greater", 0x68: "StringGreater",
    0x69: "Extends", 0x81: "GotoFrame", 0x83: "GetURL",
    0x87: "StoreRegister", 0x88: "ConstantPool", 0x89: "StrictMode",
    0x8A: "WaitForFrame", 0x8B: "SetTarget", 0x8C: "GotoLabel",
    0x8D: "WaitForFrame2", 0x8E: "DefineFunction2", 0x8F: "Try",
    0x94: "With", 0x96: "Push", 0x99: "Jump", 0x9A: "GetURL2",
    0x9B: "DefineFunction", 0x9D: "If", 0x9E: "Call", 0x9F: "GotoFrame2",
}


# Fixups: jumps need to mutate the interpreter loop pc.  The execute methods
# above call helpers that are replaced here with an exception carrying the
# target so the loop can continue without recursion or global state.
class _Jump(Exception):
    def __init__(self, target):
        self.target = target


def _exec_block(self, code, scope, stack, pc_base=0):
    pc = 0
    pool = []
    target = None
    n = len(code)
    while pc < n:
        start = pc
        op = code[pc]
        pc += 1
        if op == 0x00:
            return
        body = b""
        if op >= 0x80:
            if pc + 2 > n:
                self.not_implemented("truncated action at %d" % (pc_base + start))
                return
            ln = struct.unpack_from("<H", code, pc)[0]
            pc += 2
            body = code[pc:pc + ln]
            pc += ln
        next_pc = pc
        try:
            if op == 0x99:
                off = struct.unpack_from("<h", body, 0)[0]
                pc = next_pc + off
                continue
            if op == 0x9D:
                cond = stack.pop() if stack else UNDEFINED
                if not truthy(cond):
                    off = struct.unpack_from("<h", body, 0)[0]
                    pc = next_pc + off
                continue
            if op in (0x8E, 0x9B):
                fn, consumed = self._define_function_stream(
                    op, body, code, next_pc, scope)
                pc = next_pc + consumed
                if fn is not None:
                    if fn.name:
                        self._scope_set(scope, fn.name, fn)
                    else:
                        stack.append(fn)
                continue
            self._action(op, body, stack, scope, target, pc_base + start,
                         next_pc, pool, code, start)
        except _Return:
            raise
        except AVMThrow:
            raise
        except Exception as exc:
            self.not_implemented("%s (%r)" % (
                ACTION_NAMES.get(op, "0x%02x" % op), exc), pc_base + start)
        if op == 0x88:
            pool = getattr(self, "_last_pool", pool)
            if isinstance(scope, Activation):
                scope.pool = pool
        if op in (0x8B, 0x20):
            target = getattr(self, "_last_target", target)


Interpreter._exec_block = _exec_block


def run_movie(movie, frames=0, mouse=None):
    """Execute DoInitActions, frame 1 and up to ``frames`` timeline steps."""
    interp = Interpreter(movie)
    if mouse is not None:
        interp.stage.mouse_x, interp.stage.mouse_y = mouse
    for sid, code in movie.init_actions:
        clip = interp.root
        try:
            interp.execute(code, FrameScope(clip))
        except AVMThrow as exc:
            interp.log("DoInitAction %d threw %r" % (sid, exc.value))
        except Exception as exc:
            interp.not_implemented("DoInitAction %d (%r)" % (sid, exc))
    interp.root.ensure_initialized()
    for _ in range(frames):
        interp.root.advance()
    return interp

