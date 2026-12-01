"""Body-region maps of character textures: which texels the face, hair, torso, arms, hands and
legs occupy, derived from the mesh.

Each triangle gets the region of its dominant skinning joint (the joint with the largest summed
weight over its three vertices):
  head:  bip_sw_head, bip_sw_neck and the facial joints (brow, jaw, lips, mouth, eye lid);
  torso: bip_sw_spine, bip_sw_spine1, the clavicles (and bip_sw / ground, which carry nothing);
  arms:  upper arms and forearms;  hands: hands and fingers;
  legs:  bip_sw_pelvis, thighs, calves and feet.
The facial-joint triangles alone give a tighter "features" box (eyes, nose, mouth).
The head is split in two: "face" = triangles of a facial joint, or head/neck triangles whose
bind-pose normal faces forward; "hair" = the other head/neck triangles (top, back and sides of
the head, hair, the back of the neck). Forward is estimated per character from where the facial
joints' vertices sit relative to the head's (characters face +Y in game coordinates).

Then every triangle is rasterized in texture space (texel centres inside the UV triangle, edges
included; UVs wrap like the REPEAT sampler). A texel can be covered by several regions (mirrored
or shared UV islands): every region keeps its own coverage mask, and `overlap` marks texels
covered by more than one.
"""
import math
import struct
from collections import namedtuple

from . import skin, xtex

REGIONS = ("face", "hair", "torso", "arms", "hands", "legs")
COLORS = {"face": (255, 40, 40), "hair": (255, 200, 0), "torso": (40, 120, 255), "arms": (40, 200, 60),
          "hands": (200, 60, 255), "legs": (0, 210, 210)}
LEGEND_TEXT = {"face": "FACE", "hair": "HAIR/BACK OF HEAD", "torso": "TORSO", "arms": "ARMS",
               "hands": "HANDS", "legs": "LEGS"}
DISPLAY_PRIORITY = ("legs", "torso", "arms", "hands", "hair", "face")   # later wins in the overlay
FACIAL = {"bip_brow_left", "bip_jaw", "bip_lip_lower", "bip_mouth_lft", "bip_mouth_lft1", "bip_mouth_rt",
          "bip_mouth_rgt1", "bip_eye_lid", "bip_lip_upper"}
FACE_FACING = 0.25          # normal . forward above this: a head triangle is face
SMALL_SIDE = 32             # a head box narrower or shorter than this (texels) is "small"
SMALL_FRACTION = 0.03       # ... or a head covering less than this share of the texture
SHARED_FRACTION = 0.05      # head texels also covered by a body region above this share: "shared"
LEGEND_MIN_WIDTH = 160

RegionMap = namedtuple("RegionMap", "w h masks overlap")   # masks: region -> bytearray(w * h)


def joint_region(name):
    """Coarse region of a joint name: head, torso, arms, hands or legs."""
    if name in FACIAL or name in ("bip_sw_head", "bip_sw_neck"):
        return "head"
    if "hand" in name or "finger" in name:
        return "hands"
    if "upperarm" in name or "forearm" in name:
        return "arms"
    if "pelvis" in name or "thigh" in name or "calf" in name or "foot" in name:
        return "legs"
    return "torso"


def _dominant_joints(char):
    """Per triangle: (dominant joint index, summed normal) in game coordinates."""
    out = []
    for t in range(0, len(char.indices) - 2, 3):
        acc = {}
        nrm = [0.0, 0.0, 0.0]
        for i in char.indices[t:t + 3]:
            for s, w in zip(char.slots[i], char.weights[i]):
                if 0 <= s < skin.PALETTE and w > 0:
                    acc[s + skin.SLOT_TO_JOINT] = acc.get(s + skin.SLOT_TO_JOINT, 0.0) + w
            if char.normals:
                for k in range(3):
                    nrm[k] += char.normals[i][k]
        j = max(sorted(acc), key=lambda k: acc[k]) if acc else skin.SLOT_TO_JOINT
        out.append((j, nrm))
    return out


def estimate_forward(char):
    """Horizontal unit vector the face points to: facial-joint vertices minus head-joint vertices
    (game coordinates). Falls back to +Y when the mesh has no usable facial vertices."""
    face, head = [0.0, 0.0, 0], [0.0, 0.0, 0]
    for p, slots, ws in zip(char.positions, char.slots, char.weights):
        best = max(((w, s) for s, w in zip(slots, ws) if 0 <= s < skin.PALETTE and w > 0), default=None)
        if not best:
            continue
        name = skin.JOINT_NAMES[best[1] + skin.SLOT_TO_JOINT]
        acc = face if name in FACIAL else head if name == "bip_sw_head" else None
        if acc is not None:
            acc[0] += p[0]
            acc[1] += p[1]
            acc[2] += 1
    if face[2] and head[2]:
        dx, dy = face[0] / face[2] - head[0] / head[2], face[1] / face[2] - head[1] / head[2]
        n = math.hypot(dx, dy)
        if n > 1e-4:
            return (dx / n, dy / n, 0.0)
    return (0.0, 1.0, 0.0)


def triangle_regions(char, forward=None):
    """Region name (one of REGIONS) per triangle of a skin.Character."""
    fwd = forward or estimate_forward(char)
    out = []
    for j, nrm in _dominant_joints(char):
        name = skin.JOINT_NAMES[j]
        r = joint_region(name)
        if r == "head":
            n = math.sqrt(sum(v * v for v in nrm)) or 1.0
            facing = sum(a * b for a, b in zip(nrm, fwd)) / n
            r = "face" if name in FACIAL or facing > FACE_FACING else "hair"
        out.append(r)
    return out


def facial_triangles(char):
    """Indices of the triangles whose dominant joint is a facial joint (brow, jaw, lips, mouth,
    eye lid): the eyes-nose-mouth core of the face."""
    return [t for t, (j, _) in enumerate(_dominant_joints(char)) if skin.JOINT_NAMES[j] in FACIAL]


def rasterize(uv, indices, tri_regions, w, h):
    """RegionMap of a w x h texture: texel (x, y) is covered by a triangle when its centre
    ((x + 0.5) / w, (y + 0.5) / h) lies inside the UV triangle (edges included). Each triangle
    is shifted by whole texture repeats so it starts in [0, 1); texels past the right or bottom
    edge wrap around."""
    masks = {r: bytearray(w * h) for r in REGIONS}
    for t, region in enumerate(tri_regions):
        a, b, c = (uv[i] for i in indices[3 * t:3 * t + 3])
        ou, ov = math.floor(min(a[0], b[0], c[0])), math.floor(min(a[1], b[1], c[1]))
        pts = [((p[0] - ou) * w, (p[1] - ov) * h) for p in (a, b, c)]
        _fill(masks[region], w, h, pts)
    overlap = bytearray(w * h)
    for i in range(w * h):
        if sum(masks[r][i] for r in REGIONS) > 1:
            overlap[i] = 1
    return RegionMap(w, h, masks, overlap)


def _fill(mask, w, h, pts):
    (x0, y0), (x1, y1), (x2, y2) = pts
    area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0)
    if abs(area) < 1e-12:
        return
    if area < 0:   # make the winding positive
        x1, y1, x2, y2 = x2, y2, x1, y1
        area = -area
    eps = -1e-9 * area
    ymin, ymax = max(0, math.floor(min(y0, y1, y2) - 0.5)), math.ceil(max(y0, y1, y2) - 0.5)
    xmin, xmax = max(0, math.floor(min(x0, x1, x2) - 0.5)), math.ceil(max(x0, x1, x2) - 0.5)
    for py in range(ymin, ymax + 1):
        cy = py + 0.5
        row = (py % h) * w
        for px in range(xmin, xmax + 1):
            cx = px + 0.5
            if ((x1 - x0) * (cy - y0) - (y1 - y0) * (cx - x0) >= eps
                    and (x2 - x1) * (cy - y1) - (y2 - y1) * (cx - x1) >= eps
                    and (x0 - x2) * (cy - y2) - (y0 - y2) * (cx - x2) >= eps):
                mask[row + px % w] = 1


def _bbox(mask, w, h):
    """[x0, y0, x1, y1] (x1, y1 exclusive) of the set texels, or None."""
    xs, ys = [], []
    for y in range(h):
        row = mask[y * w:(y + 1) * w]
        if any(row):
            ys.append(y)
            xs.append(row.index(1))
            xs.append(w - 1 - row[::-1].index(1))
    if not ys:
        return None
    return [min(xs), min(ys), max(xs) + 1, max(ys) + 1]


def islands(mask, w, h):
    """Connected components (4-neighbour) of a mask: list of (texel count, bbox), largest first."""
    seen = bytearray(w * h)
    out = []
    for start in range(w * h):
        if not mask[start] or seen[start]:
            continue
        seen[start] = 1
        stack, n = [start], 0
        x0, y0, x1, y1 = w, h, 0, 0
        while stack:
            i = stack.pop()
            n += 1
            x, y = i % w, i // w
            x0, y0, x1, y1 = min(x0, x), min(y0, y), max(x1, x + 1), max(y1, y + 1)
            for j in ((i - 1) if x else -1, (i + 1) if x + 1 < w else -1, i - w, i + w):
                if 0 <= j < w * h and mask[j] and not seen[j]:
                    seen[j] = 1
                    stack.append(j)
        out.append((n, [x0, y0, x1, y1]))
    return sorted(out, key=lambda t: -t[0])


def _clipped_bbox(mask, w, h, box):
    """bbox of the mask's texels inside box (the main head island), or None."""
    if not box:
        return None
    x0, y0, x1, y1 = box
    clip = bytearray(w * h)
    for y in range(y0, y1):
        clip[y * w + x0:y * w + x1] = mask[y * w + x0:y * w + x1]
    return _bbox(clip, w, h)


def region_stats(rm):
    """Per region: texels, fraction of the texture and bbox (texel coordinates)."""
    n = rm.w * rm.h
    out = {}
    for r in REGIONS:
        c = sum(rm.masks[r])
        out[r] = {"texels": c, "fraction": c / n, "bbox": _bbox(rm.masks[r], rm.w, rm.h)}
    out["covered_fraction"] = sum(1 for i in range(n) if any(rm.masks[r][i] for r in REGIONS)) / n
    out["overlap_fraction"] = sum(rm.overlap) / n
    return out


def head_box(stats, rm):
    """The head (face + hair) region in texel coordinates, with the small / shared flags.
    bbox is the largest connected head island (the unwrapped head); bbox_all also spans the
    small separate pieces (mouth interior, teeth, ears) that are often packed elsewhere."""
    n = rm.w * rm.h
    head = bytearray(a | b for a, b in zip(rm.masks["face"], rm.masks["hair"]))
    count = sum(head)
    body = [rm.masks[r] for r in REGIONS if r not in ("face", "hair")]
    shared = sum(1 for i in range(n) if head[i] and any(m[i] for m in body))
    isl = islands(head, rm.w, rm.h)
    bbox = isl[0][1] if isl else None
    side = min(bbox[2] - bbox[0], bbox[3] - bbox[1]) if bbox else 0
    return {"bbox": bbox, "main_island_texels": isl[0][0] if isl else 0, "islands": len(isl),
            "bbox_all": _bbox(head, rm.w, rm.h), "texels": count, "fraction": count / n,
            "face_bbox": stats["face"]["bbox"], "hair_bbox": stats["hair"]["bbox"],
            "face_texels": stats["face"]["texels"], "body_overlap_fraction": shared / count if count else 0.0,
            "small": bool(count) and (side < SMALL_SIDE or count / n < SMALL_FRACTION),
            "shared_with_body": bool(count) and shared / count > SHARED_FRACTION}


def texture_record(tex_hash, w, h, rm, models, runtime_hash=None, stats=None, features=None):
    """JSON-able region record of one texture: size, regions, head box, runtime pack name.
    features: a RegionMap of the facial-joint triangles only (see facial_triangles), whose
    "face" texels inside the main head island's box give head.features_bbox (None when the mesh
    has no facial-joint triangles there)."""
    st = stats or region_stats(rm)
    rec = {"texture": "%08x" % tex_hash, "size": [w, h],
           "runtime_hash": "%016x" % runtime_hash if runtime_hash is not None else None,
           "pack_name": "%016x.png" % runtime_hash if runtime_hash is not None else None,
           "models": list(models), "coordinates": "texels; bbox = [x0, y0, x1, y1], x1/y1 exclusive, y down",
           "regions": {r: st[r] for r in REGIONS},
           "covered_fraction": st["covered_fraction"], "overlap_fraction": st["overlap_fraction"],
           "head": head_box(st, rm)}
    rec["head"]["features_bbox"] = _clipped_bbox(features.masks["face"], w, h, rec["head"]["bbox"]) if features else None
    return rec


# --- overlay picture ----------------------------------------------------------------------

FONT = {  # 3x5 glyphs, rows top to bottom
    "A": "010101111101101", "B": "110101110101110", "C": "011100100100011", "D": "110101101101110",
    "E": "111100110100111", "F": "111100110100100", "G": "011100101101011", "H": "101101111101101",
    "I": "111010010010111", "J": "001001001101010", "K": "101101110101101", "L": "100100100100111",
    "M": "101111111101101", "N": "110101101101101", "O": "010101101101010", "P": "110101110100100",
    "Q": "010101101110011", "R": "110101110101101", "S": "011100010001110", "T": "111010010010010",
    "U": "101101101101111", "V": "101101101101010", "W": "101101111111101", "X": "101101010101101",
    "Y": "101101010010010", "Z": "111001010100111", "0": "111101101101111", "1": "010110010010111",
    "2": "110001010100111", "3": "110001010001110", "4": "101101111001001", "5": "111100110001110",
    "6": "011100111101111", "7": "111001010010010", "8": "111101111101111", "9": "111101111001110",
    "/": "001001010100100", "-": "000000111000000", "=": "000111000111000", " ": "000000000000000", ".": "000000000000010",
}


def draw_text(px, w, x, y, text, color, scale=2):
    """Draw text into an RGBA bytearray of width w (clipped to the buffer)."""
    h = len(px) // (4 * w)
    for ch in text.upper():
        g = FONT.get(ch, FONT[" "])
        for r in range(5):
            for c in range(3):
                if g[r * 3 + c] == "1":
                    for dy in range(scale):
                        for dx in range(scale):
                            xx, yy = x + c * scale + dx, y + r * scale + dy
                            if 0 <= xx < w and 0 <= yy < h:
                                px[(yy * w + xx) * 4:(yy * w + xx) * 4 + 4] = bytes(color + (255,))
        x += 4 * scale


def _rect(px, w, x0, y0, x1, y1, color):
    h = len(px) // (4 * w)
    for x in range(x0, x1):
        for y in (y0, y1 - 1):
            if 0 <= x < w and 0 <= y < h:
                px[(y * w + x) * 4:(y * w + x) * 4 + 4] = bytes(color + (255,))
    for y in range(y0, y1):
        for x in (x0, x1 - 1):
            if 0 <= x < w and 0 <= y < h:
                px[(y * w + x) * 4:(y * w + x) * 4 + 4] = bytes(color + (255,))


def overlay_png(rgba, rm, head, tint=0.45):
    """PNG: the texture with each texel tinted by its region (face drawn last), the head box
    outlined in white, the facial-features box in black, overlapping texels checkered, and a legend strip below."""
    w, h = rm.w, rm.h
    ow = max(w, LEGEND_MIN_WIDTH)
    line = 14
    lh = line * (len(REGIONS) + 2) + 4
    px = bytearray(ow * (h + lh) * 4)
    for y in range(h):
        for x in range(w):
            i = y * w + x
            r, g, b = rgba[4 * i], rgba[4 * i + 1], rgba[4 * i + 2]
            col = None
            for reg in DISPLAY_PRIORITY:
                if rm.masks[reg][i]:
                    col = COLORS[reg]
            if col:
                k = tint if not (rm.overlap[i] and (x + y) & 2) else 0.8
                r, g, b = (int(v * (1 - k) + c * k) for v, c in zip((r, g, b), col))
            o = (y * ow + x) * 4
            px[o:o + 4] = bytes((r, g, b, 255))
    if head.get("bbox"):
        x0, y0, x1, y1 = head["bbox"]
        _rect(px, ow, x0, y0, x1, y1, (255, 255, 255))
    if head.get("features_bbox"):
        x0, y0, x1, y1 = head["features_bbox"]
        _rect(px, ow, x0, y0, x1, y1, (0, 0, 0))
    for y in range(h, h + lh):
        for x in range(ow):
            px[(y * ow + x) * 4:(y * ow + x) * 4 + 4] = b"\x18\x18\x18\xff"
    y = h + 4
    for reg in REGIONS:
        for yy in range(y, y + 10):
            for xx in range(4, 14):
                px[(yy * ow + xx) * 4:(yy * ow + xx) * 4 + 4] = bytes(COLORS[reg] + (255,))
        draw_text(px, ow, 20, y, LEGEND_TEXT[reg], (230, 230, 230))
        y += line
    _rect(px, ow, 4, y, 14, y + 10, (255, 255, 255))
    draw_text(px, ow, 20, y, "HEAD BOX", (230, 230, 230))
    _rect(px, ow, 4 + ow // 2, y, 14 + ow // 2, y + 10, (0, 0, 0))
    _rect(px, ow, 5 + ow // 2, y + 1, 13 + ow // 2, y + 9, (230, 230, 230))
    draw_text(px, ow, 20 + ow // 2, y, "FEATURES", (230, 230, 230))
    y += line
    draw_text(px, ow, 4, y, "CHECKER = OVERLAP", (230, 230, 230))
    return xtex.png_bytes(ow, h + lh, px)


def png_rgba(data):
    """(w, h, RGBA bytes) of an 8-bit RGBA PNG written by xtex.png_bytes (filter 0 only)."""
    import zlib
    w, h = struct.unpack(">II", data[16:24])
    p, idat = 8, b""
    while p < len(data):
        n, t = struct.unpack(">I4s", data[p:p + 8])
        if t == b"IDAT":
            idat += data[p + 8:p + 8 + n]
        p += 12 + n
    raw = zlib.decompress(idat)
    s = w * 4
    return w, h, bytearray(b"".join(raw[y * (s + 1) + 1:(y + 1) * (s + 1)] for y in range(h)))
