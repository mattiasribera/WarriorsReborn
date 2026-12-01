"""Procedural micro-relief (height fields in texel units) for the material detail of a character
atlas: skin pores, leather grain, denim twill, cotton weave, hair strands, lip creases.

Every field is evaluated at texel coordinates (x, y) with a per-texel `scale` (texels per
reference millimetre-ish unit, see maps.island_scale) so the pattern keeps one physical size on
islands of different texel density, and is deterministic for a given seed. Values are roughly in
-1 .. 1; maps.py weighs them per material.
"""
import numpy as np


def _hash2(ix, iy, seed):
    """Deterministic pseudo-random float32 in [0, 1) per integer lattice point."""
    h = (ix.astype(np.uint32) * np.uint32(0x8DA6B343)) ^ (iy.astype(np.uint32) * np.uint32(0xD8163841)) \
        ^ np.uint32((seed * 0x9E3779B1) & 0xFFFFFFFF)
    h ^= h >> np.uint32(13)
    h *= np.uint32(0x5BD1E995)
    h ^= h >> np.uint32(15)
    return (h & np.uint32(0xFFFFFF)).astype(np.float32) / float(1 << 24)


def value_noise(x, y, seed=0):
    """Smooth value noise on the integer lattice of (x, y) (float arrays), in -1 .. 1."""
    with np.errstate(over="ignore"):
        x0, y0 = np.floor(x), np.floor(y)
        fx, fy = x - x0, y - y0
        ix, iy = x0.astype(np.int64), y0.astype(np.int64)
        ux, uy = fx * fx * (3 - 2 * fx), fy * fy * (3 - 2 * fy)
        a, b = _hash2(ix, iy, seed), _hash2(ix + 1, iy, seed)
        c, d = _hash2(ix, iy + 1, seed), _hash2(ix + 1, iy + 1, seed)
    return ((a + (b - a) * ux) * (1 - uy) + (c + (d - c) * ux) * uy) * 2.0 - 1.0


def worley(x, y, seed=0):
    """(F1, F2): distances to the nearest and second-nearest jittered lattice point (cell size 1)."""
    with np.errstate(over="ignore"):
        cx, cy = np.floor(x), np.floor(y)
        f1 = np.full(x.shape, 9.0, dtype=np.float32)
        f2 = np.full(x.shape, 9.0, dtype=np.float32)
        for oy in (-1, 0, 1):
            for ox in (-1, 0, 1):
                gx, gy = (cx + ox).astype(np.int64), (cy + oy).astype(np.int64)
                px = gx + _hash2(gx, gy, seed)
                py = gy + _hash2(gx, gy, seed + 101)
                d = np.sqrt((px - x) ** 2 + (py - y) ** 2).astype(np.float32)
                f2 = np.where(d < f1, f1, np.minimum(f2, d))
                f1 = np.minimum(f1, d)
    return f1, f2


def skin_pores(x, y, s, seed=0):
    """Pores (small pits on a jittered grid) over a fine crinkle."""
    f1, _ = worley(x / (3.2 * s), y / (3.2 * s), seed)
    pits = -np.exp(-(f1 / 0.28) ** 2)
    crinkle = value_noise(x / (1.6 * s), y / (1.6 * s), seed + 7)
    return 0.8 * pits + 0.35 * crinkle


def leather_grain(x, y, s, seed=0):
    """Pebbled grain: creases along the Voronoi cell borders (F2 - F1 small) plus a soft pebble."""
    f1, f2 = worley(x / (6.0 * s), y / (6.0 * s), seed + 11)
    crease = -np.exp(-((f2 - f1) / 0.12) ** 2)
    pebble = 0.4 * value_noise(x / (3.0 * s), y / (3.0 * s), seed + 13)
    return 0.9 * crease + pebble


def denim_twill(x, y, s, seed=0):
    """Diagonal twill ridges (warp yarns over the weft) with slubs along the yarns."""
    p = 3.6 * s
    t = (x + y) / p
    ridge = np.sin(2 * np.pi * t)
    slub = value_noise((x - y) / (14.0 * s), t, seed + 17)
    weft = 0.25 * np.sin(2 * np.pi * (x - y) / (1.8 * p))
    return ridge * (0.75 + 0.25 * slub) + weft


def cotton_weave(x, y, s, seed=0):
    """Plain weave: a fine square checker of yarn crossings, a little uneven."""
    p = 3.0 * s
    weave = np.sin(2 * np.pi * x / p) * np.sin(2 * np.pi * y / p)
    return 0.7 * weave + 0.3 * value_noise(x / (2.0 * s), y / (2.0 * s), seed + 19)


def hair_strands(x, y, s, angle, seed=0):
    """Strands: noise stretched along the strand direction (angle in radians, image axes)."""
    ca, sa = np.cos(angle), np.sin(angle)
    along = x * ca + y * sa
    across = -x * sa + y * ca
    return 0.8 * value_noise(across / (1.1 * s), along / (18.0 * s), seed + 23) \
        + 0.3 * value_noise(across / (0.6 * s), along / (9.0 * s), seed + 29)


def lip_creases(x, y, s, seed=0):
    """Fine vertical creases of the lips, broken up."""
    return np.sin(2 * np.pi * x / (2.6 * s) + 1.5 * value_noise(x / (8 * s), y / (5 * s), seed + 31)) \
        * (0.6 + 0.4 * value_noise(x / (3 * s), y / (6 * s), seed + 37))


def fine_noise(x, y, s, seed=0):
    """Generic fine surface noise (metal scuffs, eyes' nothing-much)."""
    return value_noise(x / (2.0 * s), y / (2.0 * s), seed + 41)
