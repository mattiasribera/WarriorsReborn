"""Island-aware image operations on texture atlases (numpy).

A character atlas is a set of UV islands on a background the mesh never samples. Filters that
ignore the islands smear that background into the island borders: a high-pass of the albedo then
dips or bulges along every border, and a normal map made from it shows a ridge around each island
(the defect of the DeepBump relief maps). Here every filter is normalized per island (only texels
of the same island contribute), gradients never reach across an island border, and the gutter
around the islands is filled afterwards by copying the nearest island texel (dilate_islands), so
bilinear filtering and mipmaps at the borders see the island's own values.

`isl` is always an H x W int array: the island number of each texel, -1 outside every island.
"""
import numpy as np

import normal_from_albedo as nfa  # (blur: three wrapping box passes per axis, ~ a gaussian of sigma r)


def _bbox(mask):
    ys, xs = np.nonzero(mask)
    return ys.min(), ys.max() + 1, xs.min(), xs.max() + 1


def island_crops(isl, pad):
    """[(island number, (y0, y1, x0, x1))]: each island's bounding box grown by pad, clipped to the image."""
    h, w = isl.shape
    out = []
    for k in np.unique(isl):
        if k < 0:
            continue
        y0, y1, x0, x1 = _bbox(isl == k)
        out.append((int(k), (max(0, y0 - pad), min(h, y1 + pad), max(0, x0 - pad), min(w, x1 + pad))))
    return out


def masked_blur(a, isl, r):
    """Blur of a (H x W float) of radius r where only texels of the same island contribute; 0 outside islands."""
    a = np.asarray(a, dtype=np.float32)
    out = np.zeros_like(a)
    pad = 3 * r + 2
    for k, (y0, y1, x0, x1) in island_crops(isl, 0):
        m = (isl[y0:y1, x0:x1] == k).astype(np.float32)
        # zero padding wider than the filter: the wrapping box passes never fold the crop onto itself
        mp = np.pad(m, pad)
        ap = np.pad(a[y0:y1, x0:x1] * m, pad)
        num, den = nfa.blur(ap, r), nfa.blur(mp, r)
        b = (num / np.maximum(den, 1e-6))[pad:-pad, pad:-pad]
        sub = out[y0:y1, x0:x1]
        sub[m > 0] = b[m > 0]
    return out


def high_pass(a, isl, r):
    """a minus its island-masked blur of radius r (only detail finer than ~r survives); 0 outside islands."""
    a = np.asarray(a, dtype=np.float32)
    return np.where(isl >= 0, a - masked_blur(a, isl, r), 0.0).astype(np.float32)


def _diff(h, isl, axis):
    """d h / d (column or row) per texel from neighbours of the same island only: central where both
    neighbours belong, one-sided where one does, 0 where none does (and outside islands). No wrap."""
    hp = np.pad(np.asarray(h, dtype=np.float32), 1, mode="edge")
    ip = np.pad(isl, 1, constant_values=-1)
    c = (slice(1, -1), slice(1, -1))
    if axis == 1:
        lo, hi = (slice(1, -1), slice(0, -2)), (slice(1, -1), slice(2, None))
    else:
        lo, hi = (slice(0, -2), slice(1, -1)), (slice(2, None), slice(1, -1))
    own = ip[c]
    ok_lo = (ip[lo] == own) & (own >= 0)
    ok_hi = (ip[hi] == own) & (own >= 0)
    d = np.zeros(h.shape, dtype=np.float32)
    both = ok_lo & ok_hi
    d[both] = (hp[hi][both] - hp[lo][both]) * 0.5
    only_hi = ok_hi & ~ok_lo
    d[only_hi] = hp[hi][only_hi] - hp[c][only_hi]
    only_lo = ok_lo & ~ok_hi
    d[only_lo] = hp[c][only_lo] - hp[lo][only_lo]
    return d


def height_to_normal(h, isl, strength):
    """H x W x 3 float32 unit tangent-space normals (OpenGL: +Y up the image) of a height field
    (texel units x strength). Flat (0, 0, 1) outside islands and wherever the height is constant."""
    gx, gy = _diff(h, isl, 1), _diff(h, isl, 0)
    n = np.stack([-gx * strength, gy * strength, np.ones_like(gx)], axis=-1)   # v up = -row
    n[isl < 0] = (0.0, 0.0, 1.0)
    return n / np.linalg.norm(n, axis=-1, keepdims=True)


def border_distance(isl, maxd):
    """H x W int32: 1 on island texels with a 4-neighbour outside their island (the gutter, another
    island or the image edge), 2 on the next ring inwards, ... capped at maxd; 0 outside islands."""
    h, w = isl.shape
    inside = isl >= 0
    d = np.where(inside, maxd, 0).astype(np.int32)
    ip = np.pad(isl, 1, constant_values=-1)
    edge = np.zeros((h, w), dtype=bool)
    for dy, dx in ((-1, 0), (1, 0), (0, -1), (0, 1)):
        edge |= ip[1 + dy:1 + dy + h, 1 + dx:1 + dx + w] != isl
    front = inside & edge
    d[front] = 1
    done = front.copy()
    for k in range(2, maxd):
        fp = np.pad(front, 1)
        grow = np.zeros((h, w), dtype=bool)
        for dy, dx in ((-1, 0), (1, 0), (0, -1), (0, 1)):
            grow |= fp[1 + dy:1 + dy + h, 1 + dx:1 + dx + w]
        front = grow & inside & ~done
        d[front] = k
        done |= front
    return d


_NEIGHBOURS = ((-1, 0),(1, 0), (0, -1), (0, 1), (-1, -1), (-1, 1), (1, -1), (1, 1))


def dilate_islands(img, isl, reach, fill=None):
    """img (H x W or H x W x C) with every gutter texel within `reach` texels (8-neighbour steps) of
    an island set to a copy of its nearest island texel (never a mix of two islands); island texels
    are untouched. Texels beyond the reach get `fill` (None: keep their value)."""
    img = np.asarray(img)
    h, w = isl.shape
    src = np.where(isl >= 0, np.arange(h * w, dtype=np.int64).reshape(h, w), -1)
    for _ in range(reach):
        empty = src < 0
        if not empty.any():
            break
        sp = np.pad(src, 1, constant_values=-1)
        new = src.copy()
        for dy, dx in _NEIGHBOURS:
            cand = sp[1 + dy:1 + dy + h, 1 + dx:1 + dx + w]
            take = empty & (new < 0) & (cand >= 0)
            new[take] = cand[take]
        src = new
    flat = img.reshape((h * w,) + img.shape[2:])
    out = flat[np.maximum(src, 0).ravel()].reshape(img.shape).copy()
    miss = src < 0
    if fill is None:
        out[miss] = img[miss]
    else:
        out[miss] = fill
    return out
