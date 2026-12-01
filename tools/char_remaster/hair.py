"""Hair data of a character atlas: a precise hair mask (scalp hair, beard / stubble, eyebrows), the
strand flow (root -> tip direction per texel), the hair length (shell height) and a per-strand id,
for the <hash>_h companion (packing.pack_hair) and the hair texels of _n / _s.

Mask. The mesh tells where each kind of hair can grow: every head texel gets its bind-pose position
and normal (barycentric over its triangle), the head's frame (centre, forward, crown, the eye-lid
and the mouth joints' heights) splits the head into an eyebrow band above the eyes, a beard zone
below the nose and the scalp (above the brows, and the sides and back above the jaw). The colour
then says which texels of a zone are hair: not skin (runtime/src/hair.c's skin_like against the
face's median skin, with skin-coloured shading kept as skin), darker than the skin or of another
chroma (blond, grey, white, black), never a vivid colour no hair has (a blue cap, a red bandana).
Connected pieces are kept only where hair is plausible: touching the hairline at an island border or
the back of the head, or large; small loose specks (a cheek patch, nostril rims, eye shadows) go.
Pieces that are vivid or perfectly smooth (no strands painted: a cap, a helmet, a headband) are
headwear, not hair, so a bald head or a hat yields no scalp hair.

Flow. The mesh gives a growth direction per class (scalp: away from the crown and drooping, beard:
down and outwards, brows: outwards from the nose), projected onto the surface and into the texel's
UV frame (the triangle's Jacobian); the albedo's structure tensor (the painted strands) then bends
it where the two roughly agree. Flow vectors here are in IMAGE axes (x right, y down the image);
packing.pack_hair turns them into the tangent space of _n.
"""
import math

import numpy as np

from model_extract import regions, skin

from . import imageops, procedural
from .materials import MOUTH_JOINTS, _avg3, _median_rgb, _smooth, hsv, luma, skin_like
from .packing import MATERIAL_ID

CLASSES = ("none", "scalp", "beard", "brows")
CLASS_ID = {c: i for i, c in enumerate(CLASSES)}
LENGTH = {"scalp": 1.0, "beard": 0.4, "brows": 0.15}     # _h B per class (shell height fraction)
DOWN = np.array([0.0, 0.0, -1.0])                         # game coordinates are Z-up
LIP_JOINTS = MOUTH_JOINTS - {"bip_jaw"}


# ---------------------------------------------------------------------------------------------
# pure helpers

def components(mask):
    """(labels H x W int32, count): 4-connected components of a bool mask, numbered 0.. in the order
    of their first texel (row-major); -1 off the mask. Min-label propagation with pointer jumping."""
    mask = np.asarray(mask, dtype=bool)
    h, w = mask.shape
    idx = np.flatnonzero(mask)
    if idx.size == 0:
        return np.full((h, w), -1, dtype=np.int32), 0
    big = h * w
    lab = np.full(h * w, big, dtype=np.int64)
    lab[idx] = idx
    while True:
        grid = lab.reshape(h, w)
        p = np.pad(grid, 1, constant_values=big)
        nb = np.minimum.reduce([p[1:-1, 1:-1], p[:-2, 1:-1], p[2:, 1:-1], p[1:-1, :-2], p[1:-1, 2:]]).ravel()
        old = lab.copy()
        cur = lab[idx]
        np.minimum.at(lab, cur, nb[idx])        # hook each root onto its smallest neighbour label
        lab[idx] = np.minimum(lab[idx], nb[idx])
        while True:                             # pointer jumping
            nxt = lab[lab[idx]]
            if np.array_equal(nxt, lab[idx]):
                break
            lab[idx] = nxt
        if np.array_equal(lab, old):
            break
    roots = lab[idx]
    _, first, inv = np.unique(roots, return_index=True, return_inverse=True)
    order = np.argsort(np.argsort(first))       # number by first texel
    out = np.full(h * w, -1, dtype=np.int32)
    out[idx] = order[inv]
    return out.reshape(h, w), int(first.size)


def vivid_colour(rgb):
    """H x W bool: colours no natural hair has (saturated blues, greens, purples, pure reds, bright
    yellows): caps, bandanas, helmets."""
    hue, sat, val = hsv(np.asarray(rgb, dtype=np.float32))
    warm = (hue >= 8) & (hue <= 55)
    cool = (hue >= 160) & (hue <= 300)
    return ((sat > 0.45) & (val > 0.2) & ~warm) | (cool & (sat > 0.3) & (val > 0.15))


def texture_energy(lum, isl, r):
    """H x W float32: local strength of fine detail (mean |high-pass| over the local brightness),
    island-masked: painted strands score high, flat paint (caps, helmets) near 0."""
    hp = np.abs(imageops.high_pass(lum, isl, r))
    e = imageops.masked_blur(hp, isl, 2 * r)
    base = imageops.masked_blur(lum, isl, 2 * r)
    return np.where(isl >= 0, e / np.maximum(base, 0.05), 0.0).astype(np.float32)


def prune_components(mask, anchor, min_area, rgb=None, texture=None, vivid_max=0.5, smooth_min=0.012,
                     min_touching=0, cloth_sat=0.1, cloth_energy=0.045):
    """The mask without the pieces that are not hair: a piece stays when it touches `anchor` (the
    hairline at an island border, the back of the head) with at least min_touching texels, or has
    at least min_area texels, and (with
    rgb / texture) is neither mostly vivid (vivid_colour) nor smooth (median texture energy below
    smooth_min)."""
    lab, n = components(mask)
    if n == 0:
        return np.zeros_like(mask, dtype=bool)
    on = lab >= 0
    area = np.bincount(lab[on], minlength=n)
    touch = np.bincount(lab[on & anchor], minlength=n) > 0
    keep = (touch & (area >= min_touching)) | (area >= min_area)
    if rgb is not None:
        viv = np.bincount(lab[on], weights=vivid_colour(rgb)[on].astype(np.float64), minlength=n) / np.maximum(area, 1)
        keep &= viv <= vivid_max
    if texture is not None:
        t = texture[on]
        order = np.lexsort((t, lab[on]))
        ls, ts = lab[on][order], t[order]
        start = np.searchsorted(ls, np.arange(n))
        med = ts[np.minimum(start + area // 2, ts.size - 1)]
        keep &= med >= smooth_min
        if rgb is not None:   # neutral grey with only faint detail: cloth (a cap, a helmet cover), not hair
            sat = hsv(np.asarray(rgb, dtype=np.float32)[on])[1]
            o2 = np.lexsort((sat, lab[on]))
            sat_med = sat[o2][np.minimum(start + area // 2, sat.size - 1)]
            keep &= ~((sat_med < cloth_sat) & (med < cloth_energy))
    return keep[np.maximum(lab, 0)] & on


def fill_holes(mask, isl, max_area):
    """The mask with its enclosed gaps of at most max_area texels filled (highlights inside the hair);
    gaps touching the image edge, another island or the gutter stay."""
    h, w = mask.shape
    gaps = ~mask & (isl >= 0)
    lab, n = components(gaps)
    if n == 0:
        return mask.copy()
    on = lab >= 0
    area = np.bincount(lab[on], minlength=n)
    # a gap is open when one of its texels has a 4-neighbour that is neither the mask nor the gap
    # (outside the island, another island) or lies on the image edge
    lp = np.pad(lab, 1, constant_values=-2)
    mp = np.pad(mask, 1, constant_values=False)
    open_ = np.zeros(n, dtype=bool)
    for dy, dx in ((-1, 0), (1, 0), (0, -1), (0, 1)):
        nl = lp[1 + dy:1 + dy + h, 1 + dx:1 + dx + w]
        nm = mp[1 + dy:1 + dy + h, 1 + dx:1 + dx + w]
        bad = on & (nl != lab) & ~nm
        open_[np.unique(lab[bad])] = True
    fill = ~open_ & (area <= max_area)
    return mask | (on & fill[np.maximum(lab, 0)])


def triangle_jacobians(positions, uv, indices, w, h):
    """T x 3 x 2: per triangle the change of the 3D position per texel step right (dP/dx, column 0)
    and per texel step down the image (dP/dy, column 1); zeros for degenerate UV triangles."""
    idx = np.asarray(indices, dtype=np.int64).reshape(-1, 3)
    p = np.asarray(positions, dtype=np.float64)[idx]
    t = np.asarray(uv, dtype=np.float64)[idx] * (w, h)
    e = np.stack([p[:, 1] - p[:, 0], p[:, 2] - p[:, 0]], axis=-1)            # T x 3 x 2
    a = np.stack([t[:, 1] - t[:, 0], t[:, 2] - t[:, 0]], axis=-1)            # T x 2 x 2 (texel edges as columns)
    det = a[:, 0, 0] * a[:, 1, 1] - a[:, 0, 1] * a[:, 1, 0]
    ok = np.abs(det) > 1e-12
    inv = np.zeros_like(a)
    d = np.where(ok, det, 1.0)
    inv[:, 0, 0], inv[:, 0, 1] = a[:, 1, 1] / d, -a[:, 0, 1] / d
    inv[:, 1, 0], inv[:, 1, 1] = -a[:, 1, 0] / d, a[:, 0, 0] / d
    jac = np.einsum("tij,tjk->tik", e, inv)
    jac[~ok] = 0.0
    return jac


def texel_attribute(attr, uv, indices, tri):
    """H x W x C float32: a per-vertex attribute interpolated at each texel centre over the triangle
    raster.triangle_map gave it (the same wrap rule); NaN where tri < 0."""
    h, w = tri.shape
    attr = np.asarray(attr, dtype=np.float64)
    out = np.full((h, w, attr.shape[1]), np.nan, dtype=np.float32)
    ys, xs = np.nonzero(tri >= 0)
    if ys.size == 0:
        return out
    t = tri[ys, xs]
    idx = np.asarray(indices, dtype=np.int64).reshape(-1, 3)
    tuv = np.asarray(uv, dtype=np.float64)[idx[t]]                            # N x 3 x 2
    off = np.floor(tuv.min(axis=1))
    pt = (tuv - off[:, None, :]) * (w, h)
    cx, cy = xs + 0.5, ys + 0.5
    cx = np.where(cx < pt[:, :, 0].min(axis=1) - 1.0, cx + w, cx)            # texels wrapped past the edge
    cy = np.where(cy < pt[:, :, 1].min(axis=1) - 1.0, cy + h, cy)
    v0, v1 = pt[:, 1] - pt[:, 0], pt[:, 2] - pt[:, 0]
    v2 = np.stack([cx, cy], axis=-1) - pt[:, 0]
    d00, d01, d11 = (v0 * v0).sum(-1), (v0 * v1).sum(-1), (v1 * v1).sum(-1)
    d20, d21 = (v2 * v0).sum(-1), (v2 * v1).sum(-1)
    den = d00 * d11 - d01 * d01
    den = np.where(np.abs(den) > 1e-12, den, 1.0)
    b1 = (d11 * d20 - d01 * d21) / den
    b2 = (d00 * d21 - d01 * d20) / den
    bary = np.clip(np.stack([1.0 - b1 - b2, b1, b2], axis=-1), 0.0, None)
    bary /= np.maximum(bary.sum(-1, keepdims=True), 1e-12)
    out[ys, xs] = np.einsum("nk,nkc->nc", bary, attr[idx[t]])
    return out


def texel_positions(positions, uv, indices, tri):
    return texel_attribute(positions, uv, indices, tri)


def uv_direction(jac, d):
    """N x 2 unit image-space vectors (x right, y down) of 3D directions d (N x 3) through the
    texels' Jacobians (N x 3 x 2, triangle_jacobians); 0 where degenerate."""
    jac = np.asarray(jac, dtype=np.float64)
    d = np.asarray(d, dtype=np.float64)
    jtj = np.einsum("nci,ncj->nij", jac, jac)
    jtd = np.einsum("nci,nc->ni", jac, d)
    det = jtj[:, 0, 0] * jtj[:, 1, 1] - jtj[:, 0, 1] * jtj[:, 1, 0]
    ok = np.abs(det) > 1e-18
    det = np.where(ok, det, 1.0)
    vx = (jtj[:, 1, 1] * jtd[:, 0] - jtj[:, 0, 1] * jtd[:, 1]) / det
    vy = (-jtj[:, 1, 0] * jtd[:, 0] + jtj[:, 0, 0] * jtd[:, 1]) / det
    v = np.stack([vx, vy], axis=-1)
    n = np.linalg.norm(v, axis=-1, keepdims=True)
    good = ok[:, None] & (n > 1e-12)
    return np.where(good, v / np.where(good, n, 1.0), 0.0)


def tangent_project(d, n):
    """Unit 3D directions: d minus its part along the unit-ised normal n (N x 3 each); 0 if none left."""
    d = np.asarray(d, dtype=np.float64)
    n = np.asarray(n, dtype=np.float64)
    n = n / np.maximum(np.linalg.norm(n, axis=-1, keepdims=True), 1e-12)
    t = d - (d * n).sum(-1, keepdims=True) * n
    ln = np.linalg.norm(t, axis=-1, keepdims=True)
    return np.where(ln > 1e-9, t / np.maximum(ln, 1e-9), 0.0)


def scalp_direction(p, n, crown, droop=0.5):
    """Scalp strands: away from the crown, pulled down by `droop` (0 none .. 1 a lot), on the surface."""
    r = np.asarray(p, dtype=np.float64) - np.asarray(crown, dtype=np.float64)
    r = r / np.maximum(np.linalg.norm(r, axis=-1, keepdims=True), 1e-9)
    return tangent_project(r + droop * DOWN, n)


def structure_orientation(lum, isl, r):
    """(angle, coherence) H x W float32: the direction of the painted strands (along the iso-lines,
    image axes, radians in (-pi/2, pi/2]) from the island-masked structure tensor smoothed over
    radius r, and how clear it is (0 isotropic .. 1 parallel lines)."""
    gx = imageops._diff(lum, isl, 1)
    gy = imageops._diff(lum, isl, 0)
    jxx = imageops.masked_blur(gx * gx, isl, r)
    jxy = imageops.masked_blur(gx * gy, isl, r)
    jyy = imageops.masked_blur(gy * gy, isl, r)
    grad = 0.5 * np.arctan2(2 * jxy, jxx - jyy)
    ang = grad + np.pi / 2
    ang = np.where(ang > np.pi / 2, ang - np.pi, ang)
    coh = np.sqrt((jxx - jyy) ** 2 + 4 * jxy * jxy) / np.maximum(jxx + jyy, 1e-9)
    return ang.astype(np.float32), np.clip(coh, 0, 1).astype(np.float32)


def refine_flow(mesh, angle, coherence, max_weight=0.7):
    """H x W x 2 unit flow: the mesh's direction bent towards the painted strands' (an axis, signed
    like the mesh) where they are clear and within ~60 degrees of it; 0 where the mesh gives none."""
    mesh = np.asarray(mesh, dtype=np.float32)
    s = np.stack([np.cos(angle), np.sin(angle)], axis=-1).astype(np.float32)
    dot = (s * mesh).sum(-1)
    s = np.where((dot < 0)[..., None], -s, s)
    agree = np.abs(dot)
    w = (max_weight * np.asarray(coherence, dtype=np.float32) * _smooth(0.5, 0.87, agree))[..., None]
    f = (1 - w) * mesh + w * s
    n = np.linalg.norm(f, axis=-1, keepdims=True)
    has = np.linalg.norm(mesh, axis=-1, keepdims=True) > 1e-6
    return np.where(has & (n > 1e-6), f / np.maximum(n, 1e-6), 0.0).astype(np.float32)


def taper_length(mask, isl, reach):
    """H x W float32 0..1 on the mask: 0 at the hairline (next to non-hair texels of the same
    island), rising smoothly to 1 at `reach` texels inside; island borders are not hairlines."""
    h, w = mask.shape
    src = (isl >= 0) & ~mask
    dist = np.full((h, w), reach + 1, dtype=np.float32)
    front = src.copy()
    seen = src.copy()
    for k in range(1, reach + 1):
        fp = np.pad(front, 1)
        grow = fp[:-2, 1:-1] | fp[2:, 1:-1] | fp[1:-1, :-2] | fp[1:-1, 2:]
        front = grow & mask & ~seen
        dist[front] = k
        seen |= front
    out = _smooth(0.0, float(reach), dist - 0.5)
    return np.where(mask, out, 0.0).astype(np.float32)


def strand_noise(x, y, flow, s, mask, seed=0):
    """H x W float32, uniform 0..1 on the mask (rank-equalized), 0 elsewhere: noise stretched along the
    flow (a strand keeps its id along its length, neighbours across it differ). s = texel scale."""
    ang = np.arctan2(flow[..., 1], flow[..., 0])
    ca, sa = np.cos(ang), np.sin(ang)
    along = x * ca + y * sa
    across = -x * sa + y * ca
    n = 0.7 * procedural.value_noise(across / (0.9 * s), along / (25.0 * s), seed + 61) \
        + 0.3 * procedural.value_noise(across / (0.45 * s), along / (12.0 * s), seed + 67)
    out = np.zeros(mask.shape, dtype=np.float32)
    v = n[mask]
    if v.size:
        rank = np.empty(v.size, dtype=np.float64)
        rank[np.argsort(v, kind="stable")] = np.arange(v.size)
        out[mask] = ((rank + 0.5) / v.size).astype(np.float32)
    return out


# ---------------------------------------------------------------------------------------------
# the character's head

class HeadFrame:
    """Bind-pose landmarks of the head (game coordinates): centre, forward, right, up, horizontal
    radius, top, crown (top, a little behind the centre), the eye lids' and the lips' heights."""

    def __init__(self, char, forward):
        names = []
        for slots, ws in zip(char.slots, char.weights):
            best = max(((w, s) for s, w in zip(slots, ws) if 0 <= s < skin.PALETTE and w > 0), default=None)
            names.append(skin.JOINT_NAMES[best[1] + skin.SLOT_TO_JOINT] if best else "")
        names = np.asarray(names)
        pos = np.asarray(char.positions, dtype=np.float64)
        head = np.isin(names, list(regions.FACIAL | {"bip_sw_head", "bip_eye_lid"}))
        self.ok = int(head.sum()) >= 8
        hp = pos[head] if self.ok else pos
        self.center = hp.mean(axis=0)
        self.up = np.array([0.0, 0.0, 1.0])
        self.fwd = np.asarray(forward, dtype=np.float64)
        self.right = np.cross(self.fwd, self.up)
        rel = hp - self.center
        self.radius = float(np.median(np.hypot(rel @ self.right, rel @ self.fwd))) or 1.0
        self.top = float(hp[:, 2].max())
        eyes = pos[names == "bip_eye_lid"]
        lips = pos[np.isin(names, list(LIP_JOINTS))]
        self.eye_z = float(np.median(eyes[:, 2])) if len(eyes) else float(self.center[2])
        mouth = float(np.median(lips[:, 2])) if len(lips) else self.eye_z - 0.9 * self.radius
        self.mouth_z = min(mouth, self.eye_z - 0.3 * self.radius)
        self.crown = self.center.copy()
        self.crown[2] = self.top
        self.crown -= 0.25 * self.radius * self.fwd

    def local(self, p):
        """(lx, ly, lz) arrays: right, forward and height of points relative to the centre."""
        rel = p - self.center
        return rel @ self.right, rel @ self.fwd, p[..., 2]


def zones(frame, p, n):
    """{class: bool} where scalp hair, beard and eyebrows can grow (positions / normals N x 3)."""
    lx, ly, z = frame.local(p)
    nn = n / np.maximum(np.linalg.norm(n, axis=-1, keepdims=True), 1e-9)
    facing = nn @ frame.fwd
    e = max(frame.top - frame.eye_z, 1e-6)                 # eyes -> top of the head
    m = max(frame.eye_z - frame.mouth_z, 1e-6)             # eyes -> lips
    r = frame.radius
    brows = (z > frame.eye_z - 0.03 * e) & (z < frame.eye_z + 0.22 * e) & (facing > 0.35) \
        & (np.abs(lx) > 0.06 * r) & (np.abs(lx) < 0.85 * r)
    beard = (z < frame.eye_z - 0.45 * m) & (facing > 0.1) & (ly > -0.05 * r)   # in front of the ears
    scalp = (z > frame.eye_z + 0.24 * e) | ((facing < 0.3) & (z > frame.mouth_z - 0.1 * m))
    low_side = beard & (z < frame.mouth_z + 0.5 * m)
    scalp &= ~brows & ~low_side
    beard &= ~brows & ~scalp
    return {"scalp": scalp, "beard": beard, "brows": brows}


def _flow_3d(frame, cls, p, n):
    """N x 3 unit growth directions on the surface per hair class id."""
    lx, _, _ = frame.local(p)
    side = np.sign(lx)[:, None]
    d = np.zeros_like(p)
    sc = cls == CLASS_ID["scalp"]
    d[sc] = scalp_direction(p[sc], n[sc], frame.crown, droop=0.6)
    bd = cls == CLASS_ID["beard"]
    d[bd] = tangent_project(DOWN + 0.3 * side[bd] * frame.right, n[bd])
    br = cls == CLASS_ID["brows"]
    d[br] = tangent_project(side[br] * frame.right + 0.2 * frame.up, n[br])
    return d


def _open(mask, r):
    from .materials import _dilate, _erode
    return _dilate(_erode(mask, r), r) & mask


def build(layout, albedo, mat, seed=0):
    """Hair data of one skin: {"class": H x W uint8 (CLASSES), "coverage", "length", "strand",
    "anisotropy": H x W float32, "flow": H x W x 2 (image axes), "angle": strand angle on hair texels,
    "material": mat with the hair texels relabelled, "stats": {...}, "warnings": [...]}."""
    lay = layout
    hgt, wid = mat.shape
    unit = max(hgt, wid) / 2048.0
    head = lay.region_mask("face") | lay.region_mask("hair")
    stats, warnings = {}, []
    cls = np.zeros((hgt, wid), dtype=np.uint8)
    flow = np.zeros((hgt, wid, 2), dtype=np.float32)
    out_mat = mat.copy()
    empty = {"class": cls, "coverage": np.zeros((hgt, wid), np.float32), "length": np.zeros((hgt, wid), np.float32),
             "strand": np.zeros((hgt, wid), np.float32), "anisotropy": np.zeros((hgt, wid), np.float32),
             "flow": flow, "angle": np.zeros((hgt, wid), np.float32), "material": out_mat,
             "stats": stats, "warnings": warnings}
    if head.sum() < 64:
        warnings.append("no head texels")
        stats.update(head_texels=int(head.sum()), scalp=0.0, beard=0.0, brows=0.0, has_hair=False)
        return empty
    char = lay.char
    frame, ys, xs, p, n = lay.head_geometry()
    if not frame.ok:
        warnings.append("no head joints: landmarks guessed")
    zn = zones(frame, p, n)

    # colour: what on the head is not skin
    rgb = _avg3(albedo.astype(np.float32))
    hue, sat, val = hsv(rgb)
    lum = luma(rgb)
    face = lay.region_mask("face")
    ref = _median_rgb(rgb, face & (mat == MATERIAL_ID["skin"]) & ~lay.facial & (val > 0.15))
    if ref is None:
        ref = _median_rgb(rgb, face & (val > 0.15))
    if ref is None:
        ref = np.array([0.75, 0.55, 0.45], dtype=np.float32)
    ref_l = float(luma(np.asarray(ref)))
    sk = skin_like(rgb, ref, 0.03, 0.06)
    chroma = rgb / np.maximum(rgb.sum(-1, keepdims=True), 1e-6)
    cdist = np.sqrt(((chroma - ref / max(float(ref.sum()), 1e-6)) ** 2).sum(-1))
    shade = (cdist < 0.03) & (lum > 0.45 * ref_l)          # skin in shadow keeps the skin's chroma
    dark = lum < 0.72 * ref_l
    far = cdist > 0.05
    cand = head & (sk < 0.5) & (dark | far) & ~shade & ~vivid_colour(rgb)
    cand &= (mat != MATERIAL_ID["eyes"]) & (mat != MATERIAL_ID["lips"]) & ~lay.joint_mask(LIP_JOINTS)
    cand &= ~lay.joint_mask(["bip_eye_lid"])
    # stubble: a little darker and greyer than the skin, in the beard zone only
    ref_sat = float(hsv(np.asarray(ref)[None])[1][0])
    stubble = head & (sk < 0.8) & (lum < 0.9 * ref_l) & (sat < ref_sat - 0.08) & ~shade
    stubble &= (mat != MATERIAL_ID["lips"]) & ~lay.joint_mask(LIP_JOINTS)

    zone_img = {}
    for k, zm in zn.items():
        img = np.zeros((hgt, wid), dtype=bool)
        img[ys[zm], xs[zm]] = True
        zone_img[k] = img
    r_open = max(1, int(round(1.5 * unit)))
    head_area = float(head.sum())
    border = (imageops.border_distance(np.where(head, lay.isl, -1), 2) == 1)
    isl_c = np.where(cand, lay.isl, -1)
    energy = texture_energy(lum, isl_c, max(1, int(round(2 * unit))))

    nn = n / np.maximum(np.linalg.norm(n, axis=-1, keepdims=True), 1e-9)
    back = np.zeros((hgt, wid), dtype=bool)
    bsel = (nn @ frame.fwd) < -0.3
    back[ys[bsel], xs[bsel]] = True
    # scalp: pieces reaching the hairline at an island border or the back of the head, or large
    sc = _open(cand & zone_img["scalp"], r_open)
    sc = fill_holes(sc, np.where(head, lay.isl, -1), 0.003 * head_area)
    sc = prune_components(sc, border | back, 0.01 * head_area, rgb=rgb, texture=energy,
                          min_touching=0.0008 * head_area)
    # beard: anchored on the jaw, chin and cheeks (away from the nose and the lips' core)
    lx, _, z = frame.local(p)
    m_len = max(frame.eye_z - frame.mouth_z, 1e-6)
    jaw = (np.abs(lx) > 0.4 * frame.radius) | (z < frame.mouth_z - 0.15 * m_len)
    jaw_img = np.zeros((hgt, wid), dtype=bool)
    jaw_img[ys[jaw], xs[jaw]] = True
    # lip shading (redder than the skin) at the mouth is never beard
    redder = chroma[..., 0] > ref[0] / max(float(ref.sum()), 1e-6) + 0.01
    lips_zone = (np.abs(lx) < 0.45 * frame.radius) & (np.abs(z - frame.mouth_z) < 0.12 * m_len)
    lips_img = np.zeros((hgt, wid), dtype=bool)
    lips_img[ys[lips_zone], xs[lips_zone]] = True
    bd_full = _open(cand & zone_img["beard"] & ~(lay.near_mouth() & redder) & ~lips_img, r_open)
    bd_full = fill_holes(bd_full, np.where(head, lay.isl, -1), 0.001 * head_area)
    bd = prune_components(bd_full, jaw_img & zone_img["beard"], 0.012 * head_area, rgb=rgb, texture=energy,
                          min_touching=0.002 * head_area)
    # a moustache: a dark piece between the nose and the upper lip, alone
    # (brown moustaches share the skin's tint: darkness alone decides there)
    nn_f = (n / np.maximum(np.linalg.norm(n, axis=-1, keepdims=True), 1e-9)) @ frame.fwd
    lip_up = (np.abs(lx) < 0.5 * frame.radius) & (z > frame.mouth_z + 0.08 * m_len) \
        & (z < frame.mouth_z + 0.4 * m_len) & (nn_f > 0.3)
    lip_img = np.zeros((hgt, wid), dtype=bool)
    lip_img[ys[lip_up], xs[lip_up]] = True
    mo = _open(lip_img & (lum < 0.6 * ref_l) & ~vivid_colour(rgb) & (mat != MATERIAL_ID["lips"]), r_open)
    bd |= prune_components(mo, np.zeros_like(bd), 0.002 * head_area, rgb=rgb,
                           texture=texture_energy(lum, np.where(mo, lay.isl, -1), max(1, int(round(2 * unit)))))
    st = _open(stubble & zone_img["beard"] & ~bd, r_open)
    st = prune_components(st, np.zeros_like(st), 0.02 * head_area)
    # brows: compact pieces in the band above the eyes, the two largest
    brow_c = head & (sk < 0.6) & ((lum < 0.8 * ref_l) | far) & ~vivid_colour(rgb) & ~lay.joint_mask(["bip_eye_lid"])
    br = _open(brow_c & zone_img["brows"], max(1, r_open - 1))
    lab, nb = components(br)
    br = np.zeros_like(br)
    if nb:
        area = np.bincount(lab[lab >= 0], minlength=nb)
        for k in np.argsort(-area)[:2]:
            if area[k] >= 0.0015 * head_area:
                br |= lab == k

    cls[sc] = CLASS_ID["scalp"]
    cls[bd | st] = CLASS_ID["beard"]
    cls[br] = CLASS_ID["brows"]
    hairy = cls > 0
    coverage = np.where(st & ~bd, 0.45, 1.0) * hairy
    coverage = np.where(hairy, imageops.masked_blur(coverage.astype(np.float32), np.where(hairy, lay.isl, -1), 1), 0.0)

    # flow: the mesh's growth direction in UV, bent towards the painted strands
    jac_t = triangle_jacobians(char.positions, char.uv0, char.indices, wid, hgt)
    sel = hairy[ys, xs]
    hy, hx = ys[sel], xs[sel]
    d3 = _flow_3d(frame, cls[hy, hx], p[sel], n[sel])
    mesh = np.zeros((hgt, wid, 2), dtype=np.float32)
    mesh[hy, hx] = uv_direction(jac_t[lay.tri[hy, hx]], d3)
    isl_h = np.where(imageops.dilate_islands(hairy.astype(np.uint8), np.where(hairy, 0, -1), 2, fill=0) > 0, lay.isl, -1)
    ang, coh = structure_orientation(lum, isl_h, max(2, int(round(6 * unit))))
    flow = refine_flow(mesh, ang, coh, 0.7)
    isl_hair = np.where(hairy, lay.isl, -1)
    fx = imageops.masked_blur(flow[..., 0], isl_hair, max(1, int(round(3 * unit))))
    fy = imageops.masked_blur(flow[..., 1], isl_hair, max(1, int(round(3 * unit))))
    flow = np.stack([fx, fy], axis=-1)
    fl = np.linalg.norm(flow, axis=-1, keepdims=True)
    flow = np.where(hairy[..., None] & (fl > 1e-4), flow / np.maximum(fl, 1e-4), 0.0).astype(np.float32)
    angle = np.where(hairy, np.arctan2(flow[..., 1], flow[..., 0]), 0.0).astype(np.float32)

    # length and strand ids
    reach = max(3, int(round(10 * unit)))
    length = np.zeros((hgt, wid), dtype=np.float32)
    for name in ("scalp", "beard", "brows"):
        m = cls == CLASS_ID[name]
        if m.any():
            r = reach if name != "brows" else max(2, reach // 3)
            length += LENGTH[name] * taper_length(m, lay.isl, r) * m
    length *= coverage
    yy, xx = np.mgrid[0:hgt, 0:wid].astype(np.float32)
    strand = strand_noise(xx, yy, flow, lay.scale, hairy, seed)
    aniso = np.where(hairy, coverage * (0.5 + 0.45 * coh), 0.0).astype(np.float32)

    # materials: the head's hair texels are exactly the mask's (stubble stays skin)
    old_hair = head & (mat == MATERIAL_ID["hair"])
    out_mat[old_hair & ~hairy] = MATERIAL_ID["skin"]
    out_mat[hairy & (coverage >= 0.5)] = MATERIAL_ID["hair"]

    for name in ("scalp", "beard", "brows"):
        stats[name] = round(100.0 * float((cls == CLASS_ID[name]).sum()) / head_area, 2)
    stats["head_texels"] = int(head_area)
    stats["hair_percent"] = round(100.0 * float(hairy.sum()) / head_area, 2)
    stats["has_hair"] = bool(stats["scalp"] >= 2.0)
    stats["stubble"] = round(100.0 * float((st & ~bd).sum()) / head_area, 2)
    stats["mean_coherence"] = round(float(coh[hairy].mean()), 3) if hairy.any() else 0.0
    if not stats["has_hair"] and (cand & zone_img["scalp"]).sum() > 0.05 * head_area:
        warnings.append("scalp colour like hair but rejected (headwear?)")
    return {"class": cls, "coverage": coverage.astype(np.float32), "length": length, "strand": strand,
            "anisotropy": aniso, "flow": flow, "angle": angle, "material": out_mat, "stats": stats,
            "warnings": warnings}


def flow_preview(flow, albedo_u8, mask):
    """H x W x 3 uint8: flow direction as hue (right red, down green-cyan, ...) over the dimmed albedo."""
    ang = np.arctan2(flow[..., 1], flow[..., 0])
    hue = (ang % (2 * math.pi)) / (2 * math.pi) * 6.0
    i = np.floor(hue).astype(np.int32) % 6
    f = hue - np.floor(hue)
    q, t = 1 - f, f
    lut = [(1, t, 0), (q, 1, 0), (0, 1, t), (0, q, 1), (t, 0, 1), (1, 0, q)]
    rgb = np.zeros(flow.shape[:2] + (3,), dtype=np.float32)
    for k, (r, g, b) in enumerate(lut):
        sel = i == k
        for c, v in enumerate((r, g, b)):
            rgb[..., c][sel] = (v[sel] if isinstance(v, np.ndarray) else v)
    base = albedo_u8[..., :3].astype(np.float32) * 0.35
    out = np.where(mask[..., None], 0.35 * albedo_u8[..., :3] + 0.65 * 255 * rgb, base)
    return np.clip(out, 0, 255).astype(np.uint8)
