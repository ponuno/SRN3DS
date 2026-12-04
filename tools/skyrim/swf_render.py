"""Small software renderer for the AVM1 display list in :mod:`skyrim.avm`.

This is a diagnostic rasteriser, not a GPU-accurate SWF renderer.  It draws
solid fills, approximates gradients by their average colour, flattens curves
and lays out DefineEditText strings with the embedded DefineFont3 outlines.
Strokes, bitmap fills and masks are counted and named as approximations rather
than silently dropped.
"""

from __future__ import annotations

import math
import re

from . import avm


def _mul(m1, m2):
    a1, b1, c1, d1, tx1, ty1 = m1
    a2, b2, c2, d2, tx2, ty2 = m2
    return (a1 * a2 + c1 * b2, b1 * a2 + d1 * b2,
            a1 * c2 + c1 * d2, b1 * c2 + d1 * d2,
            a1 * tx2 + c1 * ty2 + tx1, b1 * tx2 + d1 * ty2 + ty1)


def _apply(m, x, y):
    a, b, c, d, tx, ty = m
    return (a * x + c * y + tx, b * x + d * y + ty)


class Canvas:
    def __init__(self, width, height, background):
        self.w = width
        self.h = height
        self.px = bytearray(width * height * 4)
        r, g, b = background[:3]
        for i in range(0, len(self.px), 4):
            self.px[i] = r
            self.px[i + 1] = g
            self.px[i + 2] = b
            self.px[i + 3] = 255
        self.triangles = 0
        self.opaque = 0

    def blend_span(self, y, x0, x1, rgb, alpha):
        if y < 0 or y >= self.h:
            return
        x0 = max(0, int(math.floor(x0)))
        x1 = min(self.w, int(math.ceil(x1)))
        if x1 <= x0:
            return
        r, g, b = rgb
        a = max(0.0, min(1.0, alpha))
        inv = 1.0 - a
        row = y * self.w * 4
        px = self.px
        for x in range(x0, x1):
            o = row + x * 4
            px[o] = int(px[o] * inv + r * a)
            px[o + 1] = int(px[o + 1] * inv + g * a)
            px[o + 2] = int(px[o + 2] * inv + b * a)
            px[o + 3] = 255


def fill_contours(canvas, contours, rgb, alpha, xform):
    """Even-odd scanline fill of transformed closed contours."""
    edges = []
    ymin = 1e30
    ymax = -1e30
    for pts in contours:
        if len(pts) < 2:
            continue
        t = [_apply(xform, x, y) for x, y in pts]
        for i in range(len(t)):
            x0, y0 = t[i]
            x1, y1 = t[(i + 1) % len(t)]
            if y0 == y1:
                continue
            if y0 > y1:
                x0, y0, x1, y1 = x1, y1, x0, y0
            edges.append((y0, y1, x0, x1))
            ymin = min(ymin, y0)
            ymax = max(ymax, y1)
    if not edges:
        return
    y0 = max(0, int(math.floor(ymin)))
    y1 = min(canvas.h - 1, int(math.ceil(ymax)))
    canvas.triangles += len(edges)
    for y in range(y0, y1 + 1):
        sy = y + 0.5
        xs = []
        for ey0, ey1, ex0, ex1 in edges:
            if ey0 <= sy < ey1:
                xs.append(ex0 + (sy - ey0) * (ex1 - ex0) / (ey1 - ey0))
        if len(xs) < 2:
            continue
        xs.sort()
        for i in range(0, len(xs) - 1, 2):
            canvas.blend_span(y, xs[i], xs[i + 1], rgb, alpha)


def _solid_color(fill, interp):
    if fill[0] == "solid":
        r, g, b, a = fill[1]
        return (r, g, b), a / 255.0
    if fill[0] == "gradient":
        stops = fill[3] or [(0.0, (255, 255, 255, 255))]
        r = int(sum(s[1][0] for s in stops) / len(stops))
        g = int(sum(s[1][1] for s in stops) / len(stops))
        b = int(sum(s[1][2] for s in stops) / len(stops))
        a = int(sum(s[1][3] for s in stops) / len(stops))
        interp.approximate("gradient fill -> average colour")
        return (r, g, b), a / 255.0
    interp.approximate("bitmap fill -> magenta placeholder")
    return (255, 0, 255), 1.0


def draw_shape(canvas, interp, shape, xform, alpha):
    if not shape or not shape.get("paths"):
        return
    fills = shape.get("fills") or []
    # group subpaths by fill style (fill0 wins; fill1 for the reverse side)
    by_fill = {}
    for path in shape["paths"]:
        idx = path.get("fill0") or 0
        if not idx:
            continue
        by_fill.setdefault(idx, []).append(path["points"])
    for idx, contours in by_fill.items():
        if idx - 1 >= len(fills):
            interp.approximate("fill index out of range")
            continue
        rgb, a = _solid_color(fills[idx - 1], interp)
        fill_contours(canvas, contours, rgb, alpha * a, xform)
    if any(p.get("line") for p in shape["paths"]):
        interp.approximate("stroke geometry skipped")


# ------------------------------------------------------------------ text -----
HTML_RE = re.compile(r"<[^>]*>")


def _parse_html(text, interp):
    """Return list of lines, each a list of (string, size, color, align)."""
    size = None
    color = None
    align = "left"
    for m in re.finditer(r'<font[^>]*>|<p[^>]*>|</p>|<br\s*/?>', text,
                         re.I):
        tag = m.group(0).lower()
        sm = re.search(r'size="([\d.]+)"', tag)
        if sm:
            size = float(sm.group(1))
        cm = re.search(r'color="#([0-9a-fA-F]{6})"', tag)
        if cm:
            h = cm.group(1)
            color = (int(h[0:2], 16), int(h[2:4], 16), int(h[4:6], 16))
        am = re.search(r'align="(left|center|right)"', tag)
        if am:
            align = am.group(1)
    plain = HTML_RE.sub("\n" if False else "", text)
    plain = re.sub(r"<br\s*/?>", "\n", text, flags=re.I)
    plain = HTML_RE.sub("", plain)
    plain = (plain.replace("&lt;", "<").replace("&gt;", ">")
             .replace("&amp;", "&").replace("&quot;", '"'))
    return plain.split("\n"), size, color, align


def _glyph_paths(font, code):
    try:
        idx = font["codes"].index(code)
    except ValueError:
        return None
    if idx >= len(font["glyphs"]):
        return None
    return font["glyphs"][idx]["paths"]


def draw_text(canvas, interp, clip, xform, alpha):
    tdef = getattr(clip, "text_def", None)
    if not tdef:
        return
    text = clip.text if clip.text is not None else tdef.get("text", "")
    if tdef.get("html") or "<" in text:
        lines, size, color, align = _parse_html(text, interp)
    else:
        lines, size, color, align = [text], None, None, "left"
    font = interp.movie.fonts.get(tdef.get("font_id"))
    if font is None:
        # fonts_en.swf import: fall back to the first embedded font
        font = next(iter(interp.movie.fonts.values()), None)
    if font is None:
        interp.approximate("text without embedded font")
        return
    if size is None:
        size = tdef.get("font_height") or 12.0
    if color is None:
        color = tuple(tdef.get("color", (255, 255, 255, 255))[:3])
    b = tdef.get("bounds")
    if not b:
        return
    x0, y0 = b[0], b[1]
    line_h = size * 1.05
    # scale from DefineFont3 1024-unit em to pixels
    scale = size / 1024.0
    for li, line in enumerate(lines):
        # measure
        widths = []
        for ch in line:
            paths = _glyph_paths(font, ord(ch))
            adv = 0
            if paths:
                xs = [p[0] for path in paths for p in path]
                if xs:
                    adv = max(xs) - min(xs)
            widths.append(adv)
        total = sum(widths) * scale
        if align == "center":
            penx = x0 + (b[2] - b[0] - total) / 2.0
        elif align == "right":
            penx = b[2] - total
        else:
            penx = x0
        peny = y0 + li * line_h
        for ch, adv in zip(line, widths):
            paths = _glyph_paths(font, ord(ch))
            if paths:
                gx = penx
                gy = peny + size
                contours = []
                for path in paths:
                    contours.append([(gx + px * scale, gy - py * scale)
                                     for px, py in path])
                fill_contours(canvas, contours, color, alpha, xform)
            penx += adv * scale


# --------------------------------------------------------------- flatten -----
def clip_transform(clip, parent_xform):
    a, b, c, d, tx, ty = clip.matrix
    local = (a, b, c, d, tx, ty)
    rad = math.radians(clip._rotation)
    cs, sn = math.cos(rad), math.sin(rad)
    sx = clip._xscale / 100.0
    sy = clip._yscale / 100.0
    props = (cs * sx, sn * sx, -sn * sy, cs * sy, clip._x, clip._y)
    return _mul(parent_xform, _mul(local, props))


def draw_clip(canvas, interp, clip, parent_xform, parent_alpha, depth=0):
    if depth > 64 or not clip._visible:
        return
    xform = clip_transform(clip, parent_xform)
    mul, add = clip.cxform
    alpha = parent_alpha * clip._alpha * mul[3] + add[3]
    if clip.char_id is not None:
        shape = interp.movie.shapes.get(clip.char_id)
        if shape is not None:
            draw_shape(canvas, interp, shape, xform, alpha)
        if getattr(clip, "text_def", None):
            draw_text(canvas, interp, clip, xform, alpha)
    for ch in clip.children.values():
        draw_clip(canvas, interp, ch, xform, alpha, depth + 1)


def render(movie, interp=None, frames=0, mouse=None, width=0, height=0):
    if interp is None:
        interp = avm.run_movie(movie, frames, mouse)
    elif frames:
        for _ in range(frames):
            interp.root.advance()
    if not width or not height:
        width = int(movie.size[2] - movie.size[0]) or 1280
        height = int(movie.size[3] - movie.size[1]) or 720
    canvas = Canvas(width, height, movie.background)
    draw_clip(canvas, interp, interp.root, (1, 0, 0, 1, 0, 0), 1.0)
    for y in range(height):
        row = y * width * 4
        for x in range(width):
            if canvas.px[row + x * 4 + 3] == 255:
                pass
    return bytes(canvas.px), width, height, interp
