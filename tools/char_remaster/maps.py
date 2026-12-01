"""Detail normal, roughness, specular (F0) scale and anisotropy maps of a character atlas from its
albedo, its material labels (materials.classify) and its mesh layout (materials.Layout).

Detail normal: high frequencies only. Each material's procedural micro-relief (procedural.py) plus
a high-pass of the albedo's luminance (island-masked, so the island borders stay flat: no macro
bulge), blended by soft material weights inside each island, turned into normals with gradients
that never cross an island border, then the gutter is filled from the nearest island texel.
"""
import numpy as np

from . import imageops, procedural
from .materials import luma, _smooth
from .packing import MATERIALS, MATERIAL_ID

# per material: procedural relief weight, albedo detail weight, roughness, F0 scale (F0 = 0.08 x),
# hair anisotropy
PARAMS = {
    "none":    (0.0, 0.0, 1.00, 0.00, 0.0),
    "skin":    (0.40, 0.80, 0.52, 0.35, 0.0),
    "hair":    (0.70, 0.80, 0.45, 0.55, 0.8),
    "eyes":    (0.00, 0.10, 0.06, 0.35, 0.0),
    "lips":    (0.30, 0.60, 0.32, 0.40, 0.0),
    "leather": (0.55, 0.90, 0.42, 0.50, 0.0),
    "denim":   (0.50, 0.70, 0.86, 0.35, 0.0),
    "cotton":  (0.40, 0.70, 0.88, 0.30, 0.0),
    "metal":   (0.10, 0.50, 0.30, 1.00, 0.0),
}
FIELDS = {
    "skin": procedural.skin_pores, "leather": procedural.leather_grain, "denim": procedural.denim_twill,
    "cotton": procedural.cotton_weave, "lips": procedural.lip_creases, "metal": procedural.fine_noise,
}


def soft_weights(mat, isl, r=1):
    """{material: H x W float32 weight}, one-hot labels blurred inside each island (summing to 1 on islands)."""
    out = {}
    for name in MATERIALS[1:]:
        hard = (mat == MATERIAL_ID[name]).astype(np.float32)
        if hard.any():
            out[name] = imageops.masked_blur(hard, isl, r) if r > 0 else hard
    tot = sum(out.values())
    for k in out:
        out[k] = np.where(tot > 1e-6, out[k] / np.maximum(tot, 1e-6), 0.0).astype(np.float32)
    return out


def albedo_detail(albedo, isl, size):
    """Island-masked high-pass of the albedo luminance (radius ~3 texels at 2048), normalized to unit spread."""
    r = max(1, int(round(3 * size / 2048.0)))
    hp = imageops.high_pass(luma(albedo), isl, r)
    on = isl >= 0
    s = float(hp[on].std()) if on.any() else 1.0
    return np.clip(hp / max(s, 1e-4), -3, 3) * 0.5


def detail_height(layout, mat, albedo, weights, seed=0):
    """H x W float32 height (texel units) of the detail relief."""
    h, w = mat.shape
    y, x = np.mgrid[0:h, 0:w].astype(np.float32)
    s = layout.scale
    alb = albedo_detail(albedo, layout.isl, max(h, w))
    # the painted outline around each island (and the texels the high-pass sees only from one
    # side) would tilt every border: albedo detail fades in over the first few texels
    fade = max(2, int(round(8 * max(h, w) / 2048.0)))
    alb = alb * _smooth(1.0, float(fade), imageops.border_distance(layout.isl, fade + 1).astype(np.float32))
    height = np.zeros((h, w), dtype=np.float32)
    for name, wt in weights.items():
        pw, aw = PARAMS[name][0], PARAMS[name][1]
        sel = wt > 1e-3
        if not sel.any():
            continue
        f = np.zeros((h, w), dtype=np.float32)
        if name == "hair":
            f[sel] = procedural.hair_strands(x[sel], y[sel], s[sel], layout.strand_angle[sel], seed)
        elif name in FIELDS:
            f[sel] = FIELDS[name](x[sel], y[sel], s[sel], seed)
        height += wt * (pw * f + aw * alb)
    return height


def t_zone(layout, mat):
    """H x W float32 0..1: forehead, nose and chin (oilier skin), soft ellipses placed on the facial
    joints' box (eyes, nose, mouth)."""
    box = layout.features_box()
    out = np.zeros(mat.shape, dtype=np.float32)
    if box is None:
        return out
    x0, y0, x1, y1 = box
    fw, fh = x1 - x0, y1 - y0
    cx = 0.5 * (x0 + x1)
    yy, xx = np.mgrid[0:mat.shape[0], 0:mat.shape[1]].astype(np.float32)
    for ey, rx, ry in ((y0 - 0.1 * fh, 0.55 * fw, 0.3 * fh),      # forehead
                       (y0 + 0.55 * fh, 0.13 * fw, 0.42 * fh),    # nose
                       (y1 + 0.05 * fh, 0.2 * fw, 0.12 * fh)):    # chin
        d = np.sqrt(((xx - cx) / rx) ** 2 + ((yy - ey) / ry) ** 2)
        out = np.maximum(out, 1.0 - _smooth(0.5, 1.0, d))
    return out * ((mat == MATERIAL_ID["skin"]) & layout.region_mask("face"))


def surface(layout, mat, albedo, weights, seed=0):
    """(roughness, F0 scale, anisotropy): H x W float32 maps."""
    h, w = mat.shape
    rough = np.zeros((h, w), dtype=np.float32)
    f0 = np.zeros((h, w), dtype=np.float32)
    aniso = np.zeros((h, w), dtype=np.float32)
    y, x = np.mgrid[0:h, 0:w].astype(np.float32)
    jitter = 0.6 * procedural.value_noise(x / (40 * layout.scale), y / (40 * layout.scale), seed + 53) \
        + 0.4 * procedural.value_noise(x / (13 * layout.scale), y / (13 * layout.scale), seed + 59)
    wide = imageops.high_pass(luma(albedo), layout.isl, max(2, int(round(24 * max(h, w) / 2048.0))))
    wear = _smooth(-0.08, 0.10, wide)   # brighter than the area around: worn, scuffed
    tz = t_zone(layout, mat)
    for name, wt in weights.items():
        _, _, r0, s0, a0 = PARAMS[name]
        r = np.full((h, w), r0, dtype=np.float32)
        if name == "skin":
            r += -0.10 * tz + 0.03 * jitter
        elif name == "leather":
            r = 0.35 + 0.15 * wear + 0.02 * jitter
        elif name in ("denim", "cotton"):
            r += 0.04 * jitter
        elif name == "metal":
            r += 0.15 * _smooth(0.0, -0.1, wide)   # dirt in the recesses
        rough += wt * r
        f0 += wt * s0
        aniso += wt * a0
    return np.clip(rough, 0, 1), np.clip(f0, 0, 1), np.clip(aniso, 0, 1)


def _gutter_normal(normal, isl, reach):
    """Normals with the gutter filled from the nearest island texel of a smoothed copy (the copied
    border texels' fine detail would streak outwards); island texels unchanged."""
    soft = np.stack([imageops.masked_blur(normal[..., c], isl, 2) for c in range(3)], axis=-1)
    soft[isl < 0] = (0.0, 0.0, 1.0)
    filled = imageops.dilate_islands(soft, isl, reach, fill=(0.0, 0.0, 1.0))
    out = np.where((isl >= 0)[..., None], normal, filled)
    return out / np.maximum(np.linalg.norm(out, axis=-1, keepdims=True), 1e-6)


def build(layout, mat, albedo, strength=0.6, seed=0, hair_anisotropy=None):
    """{"normal": H x W x 3, "roughness", "f0", "anisotropy": H x W}, gutters filled. hair_anisotropy
    (H x W, hair.build's) replaces the per-material anisotropy on hair texels."""
    weights = soft_weights(mat, layout.isl, 1)
    height = detail_height(layout, mat, albedo, weights, seed)
    normal = imageops.height_to_normal(height, layout.isl, strength)
    rough, f0, aniso = surface(layout, mat, albedo, weights, seed)
    if hair_anisotropy is not None and "hair" in weights:
        aniso = np.where(weights["hair"] > 0, weights["hair"] * hair_anisotropy, aniso).astype(np.float32)
    reach = max(4, int(round(16 * max(mat.shape) / 2048.0)))
    return {
        "height": height,
        "normal": _gutter_normal(normal, layout.isl, reach),
        "roughness": imageops.dilate_islands(rough, layout.isl, reach, fill=1.0),
        "f0": imageops.dilate_islands(f0, layout.isl, reach, fill=0.0),
        "anisotropy": imageops.dilate_islands(aniso, layout.isl, reach, fill=0.0),
        "material": imageops.dilate_islands(mat, layout.isl, reach, fill=0),
    }
