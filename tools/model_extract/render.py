"""Small software rasterizer for previews: an orthographic front view of a character in bind
pose (z-buffered, nearest texel, simple lighting) and texture thumbnails.

front_view() rasterizes the geometry once into per-pixel texture coordinates and a shade; shade()
then textures it with any skin of the same mesh, so every alternative skin costs one lookup per
pixel.
"""
import math
from collections import namedtuple

from . import regions, xtex

View = namedtuple("View", "w h pixels")   # pixels: (u, v, light) or None, row-major, top row first


def front_view(char, w, h, forward=None, margin=0.04):
    """Rasterize a skin.Character (game coordinates, Z up) seen from the front."""
    fx, fy, _ = forward or regions.estimate_forward(char)
    right = (-fy, fx)
    pts = [(p[0] * right[0] + p[1] * right[1], p[2], p[0] * fx + p[1] * fy) for p in char.positions]
    xs, zs = [p[0] for p in pts], [p[1] for p in pts]
    sx, sz = max(xs) - min(xs) or 1.0, max(zs) - min(zs) or 1.0
    k = min(w * (1 - 2 * margin) / sx, h * (1 - 2 * margin) / sz)
    cx, cz = (max(xs) + min(xs)) / 2, (max(zs) + min(zs)) / 2
    scr = [(w / 2 + (p[0] - cx) * k, h / 2 - (p[1] - cz) * k, p[2]) for p in pts]
    depth = [-math.inf] * (w * h)
    pix = [None] * (w * h)
    light = (0.35 * fx, 0.35 * fy, 0.6)
    ln = math.sqrt(sum(v * v for v in light)) or 1.0
    light = tuple(v / ln for v in light)
    for t in range(0, len(char.indices) - 2, 3):
        ia, ib, ic = char.indices[t:t + 3]
        (x0, y0, d0), (x1, y1, d1), (x2, y2, d2) = scr[ia], scr[ib], scr[ic]
        area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0)
        if abs(area) < 1e-9:
            continue
        n = [sum(char.normals[i][a] for i in (ia, ib, ic)) for a in range(3)] if char.normals else [fx, fy, 0]
        nl = math.sqrt(sum(v * v for v in n)) or 1.0
        lit = 0.35 + 0.65 * max(0.0, sum(a * b for a, b in zip(n, light)) / nl)
        (u0, v0), (u1, v1), (u2, v2) = char.uv0[ia], char.uv0[ib], char.uv0[ic]
        for py in range(max(0, int(min(y0, y1, y2))), min(h, int(max(y0, y1, y2)) + 1)):
            cy = py + 0.5
            for px in range(max(0, int(min(x0, x1, x2))), min(w, int(max(x0, x1, x2)) + 1)):
                cx_ = px + 0.5
                b0 = ((x1 - cx_) * (y2 - cy) - (x2 - cx_) * (y1 - cy)) / area
                b1 = ((x2 - cx_) * (y0 - cy) - (x0 - cx_) * (y2 - cy)) / area
                b2 = 1.0 - b0 - b1
                if b0 < 0 or b1 < 0 or b2 < 0:
                    continue
                d = b0 * d0 + b1 * d1 + b2 * d2
                i = py * w + px
                if d > depth[i]:
                    depth[i] = d
                    pix[i] = (b0 * u0 + b1 * u1 + b2 * u2, b0 * v0 + b1 * v1 + b2 * v2, lit)
    return View(w, h, pix)


def shade(view, rgba, tw, th, background=(40, 40, 46)):
    """PNG of a View textured with an RGBA texture (REPEAT addressing, nearest texel)."""
    out = bytearray(view.w * view.h * 4)
    for i, p in enumerate(view.pixels):
        if p is None:
            out[4 * i:4 * i + 4] = bytes(background + (255,))
            continue
        u, v, lit = p
        x, y = int((u % 1.0) * tw) % tw, int((v % 1.0) * th) % th
        o = 4 * (y * tw + x)
        out[4 * i:4 * i + 4] = bytes((min(255, int(rgba[o] * lit)), min(255, int(rgba[o + 1] * lit)),
                                      min(255, int(rgba[o + 2] * lit)), 255))
    return xtex.png_bytes(view.w, view.h, out)


def thumbnail(rgba, w, h, size):
    """PNG thumbnail whose longer side is `size` (nearest texel; box filtered when shrinking)."""
    s = size / max(w, h)
    ow, oh = max(1, round(w * s)), max(1, round(h * s))
    out = bytearray(ow * oh * 4)
    fx, fy = w / ow, h / oh
    for y in range(oh):
        for x in range(ow):
            x0, y0 = int(x * fx), int(y * fy)
            x1, y1 = max(x0 + 1, int((x + 1) * fx)), max(y0 + 1, int((y + 1) * fy))
            acc, n = [0, 0, 0, 0], 0
            for yy in range(y0, y1, max(1, (y1 - y0) // 2)):
                for xx in range(x0, x1, max(1, (x1 - x0) // 2)):
                    o = 4 * (yy * w + xx)
                    for k in range(4):
                        acc[k] += rgba[o + k]
                    n += 1
            out[4 * (y * ow + x):4 * (y * ow + x) + 4] = bytes(v // n for v in acc)
    return xtex.png_bytes(ow, oh, out)
