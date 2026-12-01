"""Texture-space rasterization of a character mesh: which triangle covers each texel and which UV
island each triangle belongs to.

The coverage rule is tools/model_extract/regions.py's (texel centres inside the UV triangle, edges
included, each triangle shifted by whole texture repeats so it starts in [0, 1), wrapping past the
right or bottom edge), vectorized with numpy so a 2048 x 2048 atlas takes a second instead of minutes.
"""
import math

import numpy as np


def triangle_map(uv, indices, w, h):
    """H x W int32: the index of the (last) triangle covering each texel, -1 where none does."""
    out = np.full((h, w), -1, dtype=np.int32)
    for t in range(len(indices) // 3):
        a, b, c = (uv[i] for i in indices[3 * t:3 * t + 3])
        ou, ov = math.floor(min(a[0], b[0], c[0])), math.floor(min(a[1], b[1], c[1]))
        (x0, y0), (x1, y1), (x2, y2) = [((p[0] - ou) * w, (p[1] - ov) * h) for p in (a, b, c)]
        area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0)
        if abs(area) < 1e-12:
            continue
        if area < 0:   # positive winding
            x1, y1, x2, y2 = x2, y2, x1, y1
            area = -area
        eps = -1e-9 * area
        ymin, ymax = max(0, math.floor(min(y0, y1, y2) - 0.5)), math.ceil(max(y0, y1, y2) - 0.5)
        xmin, xmax = max(0, math.floor(min(x0, x1, x2) - 0.5)), math.ceil(max(x0, x1, x2) - 0.5)
        if ymax < ymin or xmax < xmin:
            continue
        py = np.arange(ymin, ymax + 1)[:, None]
        px = np.arange(xmin, xmax + 1)[None, :]
        cy, cx = py + 0.5, px + 0.5
        inside = (((x1 - x0) * (cy - y0) - (y1 - y0) * (cx - x0) >= eps)
                  & ((x2 - x1) * (cy - y1) - (y2 - y1) * (cx - x1) >= eps)
                  & ((x0 - x2) * (cy - y2) - (y0 - y2) * (cx - x2) >= eps))
        ry, rx = np.nonzero(inside)
        out[(ry + ymin) % h, (rx + xmin) % w] = t
    return out


def uv_islands(uv, indices, quant=1 << 16):
    """Island number per triangle: triangles sharing a UV position (quantized) are one island.
    Islands are numbered in the order of their first triangle."""
    n = len(indices) // 3
    parent = list(range(n))

    def find(i):
        while parent[i] != i:
            parent[i] = parent[parent[i]]
            i = parent[i]
        return i

    owner = {}
    for t in range(n):
        for i in indices[3 * t:3 * t + 3]:
            key = (round(uv[i][0] * quant), round(uv[i][1] * quant))
            o = owner.setdefault(key, t)
            ra, rb = find(o), find(t)
            if ra != rb:
                parent[max(ra, rb)] = min(ra, rb)
    numbers, out = {}, []
    for t in range(n):
        out.append(numbers.setdefault(find(t), len(numbers)))
    return out


def island_map(tri_map, tri_islands):
    """H x W int32 island number per texel (-1 where no triangle covers it)."""
    lut = np.asarray(list(tri_islands) + [-1], dtype=np.int32)
    return lut[tri_map]   # -1 indexes the trailing -1
