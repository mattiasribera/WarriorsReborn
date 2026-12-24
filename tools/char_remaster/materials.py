"""Per-texel material labels of a character atlas: skin, hair, eyes, lips (and teeth), leather,
denim, cotton, metal.

The mesh decides first: each triangle's dominant joint and body region come from
tools/model_extract/regions.py (the same split the skins browser draws), so the face, the hair
(back of the head), the torso, the arms, the hands and the legs are known exactly, plus the eye
lid's and the mouth's joints. Colour then splits each region, with the rules of the runtime's own
masks (runtime/src/hair.c: skin_like against the face's median colour, the hands' colour below the
head, cloth_mask_build's leather hues) as the fallback where the mesh cannot tell.
"""
import numpy as np

from model_extract import gltf, regions, skin

from . import imageops, raster
from .packing import MATERIAL_ID

MOUTH_JOINTS = {"bip_jaw", "bip_lip_lower", "bip_lip_upper", "bip_mouth_lft", "bip_mouth_lft1", "bip_mouth_rt",
                "bip_mouth_rgt1"}
FOOT_JOINTS = {"bip_sw_l_foot", "bip_sw_r_foot"}
COLORS = {"none": (0, 0, 0), "skin": (255, 150, 120), "hair": (255, 210, 0), "eyes": (0, 230, 255),
          "lips": (255, 0, 120), "leather": (170, 60, 20), "denim": (40, 90, 255), "cotton": (235, 235, 235),
          "metal": (120, 255, 60)}


def load_character(path):
    """skin.Character of a .glb written by tools/model_extract (Y-up back to the game's Z-up; joint k = slot k - 2)."""
    with open(path, "rb") as f:
        gl, binb = gltf.read_glb(f.read())
    node = gltf.skinned_node(gl)
    names = [gl["nodes"][j].get("name", "") for j in gl["skins"][node["skin"]]["joints"]]
    positions, normals, uv0, slots, weights, indices = [], [], [], [], [], []
    for prim in gl["meshes"][node["mesh"]]["primitives"]:
        at = prim["attributes"]
        base = len(positions)
        pos = gltf.accessor(gl, binb, at["POSITION"])
        positions += [(p[0], -p[2], p[1]) for p in pos]
        normals += [(n[0], -n[2], n[1]) for n in gltf.accessor(gl, binb, at["NORMAL"])]
        uv0 += [tuple(t) for t in gltf.accessor(gl, binb, at["TEXCOORD_0"])]
        js, ws = gltf.accessor(gl, binb, at["JOINTS_0"]), gltf.accessor(gl, binb, at["WEIGHTS_0"])
        for jr, wr in zip(js, ws):
            s, w = [], []
            for j, wt in zip(jr, wr):
                name = names[int(j)] if int(j) < len(names) else ""
                if wt > 0 and name in skin.JOINT_NAMES:
                    s.append(skin.JOINT_NAMES.index(name) - skin.SLOT_TO_JOINT)
                    w.append(wt)
            slots.append(s)
            weights.append(w)
        idx = [r[0] for r in gltf.accessor(gl, binb, prim["indices"])] if "indices" in prim else list(range(len(pos)))
        indices += [base + i for i in idx]
    return skin.Character(positions, normals, uv0, None, slots, weights, indices, None, 1, 4)


class Layout:
    """The mesh's texture-space layout at w x h: per texel its triangle, island, region and joint."""

    def __init__(self, char, w, h):
        self.char, self.w, self.h = char, w, h
        self.tri = raster.triangle_map(char.uv0, char.indices, w, h)
        self.tri_islands = raster.uv_islands(char.uv0, char.indices)
        self.isl = raster.island_map(self.tri, self.tri_islands)
        fwd = regions.estimate_forward(char)
        tri_regions = regions.triangle_regions(char, fwd)
        joints = [skin.JOINT_NAMES[j] for j, _ in regions._dominant_joints(char)]
        names = list(regions.REGIONS)
        self.region_names = names
        reg_lut = np.asarray([names.index(r) for r in tri_regions] + [-1], dtype=np.int32)
        self.region = reg_lut[self.tri]
        self.joint_names = list(skin.JOINT_NAMES)
        j_lut = np.asarray([self.joint_names.index(j) for j in joints] + [-1], dtype=np.int32)
        self.joint = j_lut[self.tri]
        facial = np.zeros(len(tri_regions) + 1, dtype=bool)
        facial[regions.facial_triangles(char)] = True
        self.facial = facial[self.tri] & (self.tri >= 0)
        self.strand_angle = self._strand_angles()[self.tri]
        self.scale = self._island_scale()

    def region_mask(self, name):
        return self.region == self.region_names.index(name)

    def joint_mask(self, names):
        ids = [self.joint_names.index(n) for n in names]
        return np.isin(self.joint, ids)

    def _tri_geometry(self):
        c = self.char
        idx = np.asarray(c.indices, dtype=np.int64).reshape(-1, 3)
        p = np.asarray(c.positions, dtype=np.float64)[idx]           # T x 3 x 3
        t = np.asarray(c.uv0, dtype=np.float64)[idx] * (self.w, self.h)   # T x 3 x 2 texels
        return p, t

    def _strand_angles(self):
        """Per triangle (+ a trailing 0): the image-space angle of the world's down direction (game -Z),
        the way hair hangs; 0 for degenerate triangles."""
        p, t = self._tri_geometry()
        du1, du2 = t[:, 1] - t[:, 0], t[:, 2] - t[:, 0]
        dz1, dz2 = p[:, 1, 2] - p[:, 0, 2], p[:, 2, 2] - p[:, 0, 2]
        det = du1[:, 0] * du2[:, 1] - du2[:, 0] * du1[:, 1]
        ok = np.abs(det) > 1e-9
        det = np.where(ok, det, 1.0)
        gx = (dz1 * du2[:, 1] - dz2 * du1[:, 1]) / det   # dz / dx (texels)
        gy = (du1[:, 0] * dz2 - du2[:, 0] * dz1) / det   # dz / dy
        ang = np.where(ok, np.arctan2(-gy, -gx), 0.0)
        return np.append(ang, 0.0).astype(np.float32)

    def _island_scale(self):
        """H x W float32: texel density of the texel's island (sqrt(texel area / world area)) over the
        area-weighted median of all islands, times the atlas size over 2048 (1 outside islands)."""
        p, t = self._tri_geometry()
        wa = 0.5 * np.linalg.norm(np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0]), axis=1)
        e1, e2 = t[:, 1] - t[:, 0], t[:, 2] - t[:, 0]
        ta = 0.5 * np.abs(e1[:, 0] * e2[:, 1] - e2[:, 0] * e1[:, 1])
        isl = np.asarray(self.tri_islands)
        n = isl.max() + 1
        w_sum, t_sum = np.bincount(isl, wa, n), np.bincount(isl, ta, n)
        dens = np.sqrt(t_sum / np.maximum(w_sum, 1e-12))
        valid = (w_sum > 0) & (t_sum > 0)
        order = np.argsort(dens[valid])
        cum = np.cumsum(t_sum[valid][order])
        med = dens[valid][order][np.searchsorted(cum, cum[-1] / 2)] if cum.size else 1.0
        rel = np.where(valid, dens / med, 1.0)
        rel = np.clip(rel, 0.5, 3.0) * (max(self.w, self.h) / 2048.0)
        lut = np.append(rel, max(self.w, self.h) / 2048.0).astype(np.float32)
        return lut[self.isl]

    def head_geometry(self):
        """(frame, ys, xs, positions, normals) of the head texels (face and hair regions): the bind-pose
        position and normal at each texel centre and the head's landmarks (hair.HeadFrame); cached."""
        if getattr(self, "_head", None) is None:
            from . import hair
            head = self.region_mask("face") | self.region_mask("hair")
            tri_h = np.where(head, self.tri, -1)
            ys, xs = np.nonzero(tri_h >= 0)
            p = hair.texel_attribute(self.char.positions, self.char.uv0, self.char.indices, tri_h)[ys, xs]
            n = hair.texel_attribute(self.char.normals, self.char.uv0, self.char.indices, tri_h)[ys, xs]
            frame = hair.HeadFrame(self.char, regions.estimate_forward(self.char))
            self._head = (frame, ys, xs, p.astype(np.float64), n.astype(np.float64))
        return self._head

    def near_mouth(self):
        """H x W bool: head texels within the lips' box in 3D (inside the mouth: teeth, gums)."""
        frame, ys, xs, p, _ = self.head_geometry()
        lx, _, z = frame.local(p)
        m = max(frame.eye_z - frame.mouth_z, 1e-6)
        sel = (np.abs(lx) < 0.6 * frame.radius) & (np.abs(z - frame.mouth_z) < 0.4 * m)
        out = np.zeros((self.h, self.w), dtype=bool)
        out[ys[sel], xs[sel]] = True
        return out

    def features_box(self):
        """(x0, y0, x1, y1) of the facial-joint texels (eyes, nose, mouth), or None."""
        ys, xs = np.nonzero(self.facial)
        if ys.size == 0:
            return None
        return int(xs.min()), int(ys.min()), int(xs.max()) + 1, int(ys.max()) + 1


def _avg3(rgb):
    """3 x 3 average (as the runtime's masks look at colours), wrapping."""
    acc = np.zeros_like(rgb)
    for dy in (-1, 0, 1):
        for dx in (-1, 0, 1):
            acc += np.roll(rgb, (dy, dx), axis=(0, 1))
    return acc / 9.0


def luma(rgb):
    return rgb[..., 0] * 0.299 + rgb[..., 1] * 0.587 + rgb[..., 2] * 0.114


def _smooth(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0.0, 1.0)
    return t * t * (3 - 2 * t)


def skin_like(p, ref, d0, d1):
    """runtime/src/hair.c skin_like, vectorized: chromaticity within d0 .. d1 of ref's and about its
    brightness (0.5 .. 1.8 x)."""
    sp = p.sum(axis=-1)
    sr, lr = float(np.sum(ref)), float(luma(np.asarray(ref)))
    if sr < 0.03 or lr < 0.02:
        return np.zeros(p.shape[:-1], dtype=np.float32)
    chroma = p / np.maximum(sp, 1e-6)[..., None]
    d = np.sqrt(((chroma - np.asarray(ref) / sr) ** 2).sum(axis=-1))
    b = luma(p) / lr
    w = (1 - _smooth(d0, d1, d)) * _smooth(0.4, 0.6, b) * (1 - _smooth(1.6, 2.2, b))
    return np.where(sp < 0.03, 0.0, w).astype(np.float32)


def hsv(p):
    mx, mn = p.max(axis=-1), p.min(axis=-1)
    d = mx - mn
    sat = np.where(mx > 1e-4, d / np.maximum(mx, 1e-4), 0.0)
    r, g, b = p[..., 0], p[..., 1], p[..., 2]
    dd = np.maximum(d, 1e-5)
    hue = np.where(mx == r, 60 * np.mod((g - b) / dd + 6, 6), np.where(mx == g, 60 * ((b - r) / dd + 2), 60 * ((r - g) / dd + 4)))
    return np.where(d < 1e-5, 0.0, hue), sat, mx


def _median_rgb(rgb, mask):
    if mask.sum() < 16:
        return None
    return np.median(rgb[mask], axis=0)


def _erode(mask, r):
    out = mask.copy()
    for axis in (0, 1):
        acc = out.copy()
        for k in range(1, r + 1):
            acc &= np.roll(out, k, axis) & np.roll(out, -k, axis)
        out = acc
    return out


def _dilate(mask, r):
    out = mask.copy()
    for axis in (0, 1):
        acc = out.copy()
        for k in range(1, r + 1):
            acc |= np.roll(out, k, axis) | np.roll(out, -k, axis)
        out = acc
    return out


def mouth_island(mouthy, near_mouth, dark, bright_grey):
    """Is a small head island the mouth's inside (teeth and gums strips)? Mostly the mouth's joints,
    or a dark island holding teeth (bright grey texels) that lies mostly at the mouth (near_mouth:
    its share of texels within the lips' box in 3D). A dark island with grey or white streaks
    elsewhere on the head is hair, not teeth."""
    if mouthy > 0.5:
        return True
    return bool(dark and bright_grey > 0.03 and near_mouth > 0.5)


def classify(layout, albedo, legs="denim"):
    """H x W uint8 material ids (packing.MATERIALS) of an albedo (H x W x 3 float 0..1, the layout's size).
    legs: the trousers' material (denim, cotton or leather); bare legs (skirts, shorts) are skin whatever it is."""
    lay = layout
    p = _avg3(albedo.astype(np.float32))
    hue, sat, val = hsv(p)
    lum = luma(p)
    covered = lay.isl >= 0
    face, hair = lay.region_mask("face"), lay.region_mask("hair")
    torso, legs_m = lay.region_mask("torso"), lay.region_mask("legs")
    limbs = lay.region_mask("arms") | lay.region_mask("hands")
    cheek = face & ~lay.facial & (val > 0.15)
    ref_face = _median_rgb(p, cheek)
    if ref_face is None:
        ref_face = _median_rgb(p, face & (val > 0.15))
    if ref_face is None:
        ref_face = np.array([0.75, 0.55, 0.45], dtype=np.float32)
    ref_body = ref_face
    hand = _median_rgb(p, lay.region_mask("hands"))
    if hand is not None and skin_like(hand[None], ref_face, 0.04, 0.08)[0] > 0.5:
        ref_body = hand
    skin_head = skin_like(p, ref_face, 0.03, 0.06)
    skin_body = skin_like(p, ref_body, 0.02, 0.04)
    ref_l = float(luma(np.asarray(ref_face)))
    ref_red = float(ref_face[0] / max(float(np.sum(ref_face)), 1e-6))
    red = p[..., 0] / np.maximum(p.sum(axis=-1), 1e-6)

    m = np.zeros(lay.isl.shape, dtype=np.uint8)
    ID = MATERIAL_ID
    yy = np.arange(lay.h, dtype=np.float32)[:, None]
    xx = np.arange(lay.w, dtype=np.float32)[None, :]
    box = lay.features_box()
    if box is not None:   # the eyes-nose-mouth core, below the brows: shadows there are skin, not hair
        x0, y0, x1, y1 = box
        core = (xx >= x0) & (xx < x1) & (yy >= y0 + 0.3 * (y1 - y0)) & (yy < y1)
    else:
        core = np.zeros(lay.isl.shape, dtype=bool)

    # head: skin, with the hair painted on it (dark, not skin-like), the eyes and the mouth
    head = face | hair
    m[head] = ID["skin"]
    m[head & ~core & (skin_head < 0.5) & (lum < 0.7 * ref_l)] = ID["hair"]
    m[hair & ~core & (skin_head < 0.35)] = ID["hair"]
    eye = face & lay.joint_mask(["bip_eye_lid"]) & (skin_head < 0.5)
    m[eye & (lum > 0.25 * ref_l)] = ID["eyes"]
    mouth = face & lay.joint_mask(MOUTH_JOINTS)
    m[mouth & (red - ref_red > 0.035) & (sat > 0.2) & (lum > 0.55 * ref_l)] = ID["lips"]
    # the mouth's own islands (teeth and gums strips, the mouth's inside): small head islands that
    # are mostly the mouth's joints, or dark ones holding teeth (bright, grey texels)
    bright_grey = (sat < 0.25) & (lum > 0.85 * ref_l)
    mouth_joints = lay.joint_mask(MOUTH_JOINTS)
    near = lay.near_mouth()
    for k in np.unique(lay.isl[head]):
        sel = lay.isl == k
        n = int(sel.sum())
        if n > 0.02 * lay.isl.size:
            continue
        if mouth_island(float(mouth_joints[sel].mean()), float(near[sel].mean()),
                        float(np.median(lum[sel])) < 0.6 * ref_l, float(bright_grey[sel].mean())):
            m[sel & head] = ID["lips"]

    # arms and hands: bare unless the colour is clearly not skin (a sleeve, a glove)
    loose = np.maximum(skin_body, skin_like(p, ref_body, 0.03, 0.07))
    m[limbs] = np.where(loose[limbs] >= 0.3, ID["skin"], ID["cotton"])

    # torso: skin, else leather (red to brown and saturated, or dark trim), else cotton (patches, tank tops)
    red_hue = np.where(hue < 180, 1 - _smooth(25, 45, hue), _smooth(320, 340, hue))
    leather = (red_hue * _smooth(0.18, 0.30, sat) * (1 - _smooth(0.60, 0.80, val)) > 0.4) | (val < 0.22)
    m[torso] = np.where(skin_body[torso] >= 0.5, ID["skin"], np.where(leather[torso], ID["leather"], ID["cotton"]))
    # specks inside bare skin (highlights, shading, creases between fingers) are skin too; near-skin
    # colours only where bare skin is all around (a leather highlight has a skin-like hue too)
    body = torso | limbs
    r_skin = max(3, int(round(8 * max(lay.w, lay.h) / 2048.0)))
    around = imageops.masked_blur((m == ID["skin"]).astype(np.float32), lay.isl, r_skin)
    m[body & (m != ID["skin"]) & ((around > 0.75) | ((around > 0.5) & (loose >= 0.35)))] = ID["skin"]

    # legs: trousers (denim by default), boots and a near-black belt are leather
    m[legs_m] = ID[legs]
    # bare legs (skirts, shorts) are skin: a mostly skin-like leg region, not a few tan texels
    bare = legs_m & (skin_body >= 0.5)
    bare &= imageops.masked_blur(bare.astype(np.float32), lay.isl, r_skin) > 0.6
    m[bare] = ID["skin"]
    if bare.sum() > 0.3 * legs_m.sum():   # what is not bare on those legs is mostly boots and shoes
        m[legs_m & ~bare & (val < 0.22)] = ID["leather"]
    m[legs_m & lay.joint_mask(FOOT_JOINTS)] = ID["leather"]
    m[legs_m & lay.joint_mask(["bip_sw_pelvis"]) & (val < 0.12)] = ID["leather"]

    # metal: small bright parts on clothes (brass buckles, studs, rivets); large bright areas are cloth
    cloth = (m == ID["leather"]) | (m == ID["denim"]) | (m == ID["cotton"])
    brass = (hue > 30) & (hue < 65) & (sat > 0.35) & (val > 0.4)
    steel = (val > 0.5) & (sat < 0.35)
    r_loc = max(3, int(round(10 * max(lay.w, lay.h) / 2048.0)))
    pops = lum - imageops.masked_blur(lum, lay.isl, r_loc) > 0.12   # brighter than the cloth around it
    cand = cloth & (brass | steel) & pops
    r = max(2, int(round(3 * max(lay.w, lay.h) / 2048.0)))
    big = _dilate(_erode(cand, r), r + 1)
    m[cand & ~big] = ID["metal"]

    m[~covered] = ID["none"]
    return m


def overlay(albedo_u8, mat, tint=0.55):
    """H x W x 3 uint8 preview: the albedo tinted by each texel's material colour."""
    from .packing import MATERIALS
    lut = np.asarray([COLORS[n] for n in MATERIALS], dtype=np.float32)
    col = lut[mat]
    a = albedo_u8[..., :3].astype(np.float32)
    out = np.where((mat > 0)[..., None], a * (1 - tint) + col * tint, a * 0.35)
    return np.clip(out, 0, 255).astype(np.uint8)



