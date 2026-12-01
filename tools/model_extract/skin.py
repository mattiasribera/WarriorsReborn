"""Skinned characters: 0x47 chunks with head {1, 0x76}, and the shared 34-joint rig.

Payload layout (offsets into the payload; D3D Data offsets are relative to payload+0x80):
  +0x00  {1, 0x76, 3, tail}  then {0x30, 0x820}; the rest of the 0x80 header is a stale
         runtime copy of the end of the payload.
  +0x80  stream 0, 0x20 bytes per vertex: float3 position, NORMPACKED3 normal, float2 uv0,
         float2 uv1. Runs to stream 1 (0xEE padding up to 16 bytes).
         stream 1, 18 bytes per vertex: SHORT3 palette offsets (slot * 3; -3 = unused) and
         float3 weights summing to 1. Runs to the index buffer (0xEE padding).
         u16 triangle-list indices up to `tail`.
  +0x80+tail  three D3D resources {Common, Data, Lock}: VB stream 0, VB stream 1, IB; 0xEE
         padding; the tag "cter"; 32 inverse bind matrices (16 floats each, D3D row-vector
         order); then {u16 primitive count | mode << 16, 0, 12, 24}.

Skinning (vertex program vsCharacter, Main.wad0/xbox_shaders.lua): a0.x = the SHORT3 value
indexes three consecutive vec4 constants (the rows of a 3x4 matrix), so the stored value is
slot * 3. Three weighted matrices are blended and applied to the model-space position.

The rig (default.xbe, the same for every character):
  - JOINT_NAMES: the 34 "bip_*" strings at VA 0x40fd9c, pointed to in joint order by the
    array at VA 0x44c2f0.
  - JOINT_PARENTS: written by FUN_00011e30 into the 0x88-byte "AnimationSystem" object that
    src_Animation_Animation_000159c0 allocates (Animation.cpp line 0xa6c) and keeps in
    DAT_00464420. FUN_00012e50 (pose to matrices) reads parent = table[j] for j = 2..33 and
    composes the joint's local quaternion/translation onto its parent.
  - Palette slot k (0..31) is joint k + 2: FUN_00012e50 writes its 32 skinning matrices from
    joint 2 on; joints 0 (bip_sw_ground) and 1 (bip_sw) carry no vertices.
The 0x28 chunk next to each character is a 34 x float4 local translation table (a reference
pose); the bind pose itself comes from the inverse bind matrices.
"""
import math
import struct
from collections import namedtuple

from . import gltf, mesh, xtex

HEAD_CHAR = (1, 0x76)
VB_COMMON = 0x00800001
IB_COMMON = 0x00010001
STRIDE0 = 0x20
STRIDE1 = 18
PALETTE = 32
SLOT_TO_JOINT = 2
TAG = b"cter"

JOINT_NAMES = (
    "bip_sw_ground", "bip_sw", "bip_sw_pelvis", "bip_sw_spine", "bip_sw_spine1", "bip_sw_neck",
    "bip_sw_head", "bip_brow_left", "bip_jaw", "bip_lip_lower", "bip_mouth_lft", "bip_mouth_lft1",
    "bip_mouth_rt", "bip_mouth_rgt1", "bip_eye_lid", "bip_lip_upper",
    "bip_sw_l_clavicle", "bip_sw_l_upperarm", "bip_sw_l_forearm", "bip_sw_l_hand",
    "bip_sw_l_finger1", "bip_sw_l_finger2",
    "bip_sw_r_clavicle", "bip_sw_r_upperarm", "bip_sw_r_forearm", "bip_sw_r_hand",
    "bip_sw_r_finger1", "bip_sw_r_finger2",
    "bip_sw_l_thigh", "bip_sw_l_calf", "bip_sw_l_foot", "bip_sw_r_thigh", "bip_sw_r_calf", "bip_sw_r_foot",
)
JOINT_PARENTS = (-1, 0, 1, 1, 3, 4, 5, 6, 6, 8, 6, 10, 6, 12, 6, 6,
                 5, 16, 17, 18, 19, 19,
                 5, 22, 23, 24, 25, 25,
                 2, 28, 29, 2, 31, 32)

Character = namedtuple("Character", "positions normals uv0 uv1 slots weights indices inverse_bind prim_count mode")


# --- 4x4 matrices: lists of 4 rows, column-vector convention (p' = M p) --------------------

def identity():
    return [[1.0 if r == c else 0.0 for c in range(4)] for r in range(4)]


def mat_mul(a, b):
    return [[sum(a[r][k] * b[k][c] for k in range(4)) for c in range(4)] for r in range(4)]


def mat_inverse(m):
    """Inverse of an affine 4x4 (last row 0 0 0 1)."""
    a = [row[:3] for row in m[:3]]
    det = (a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1])
           - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0])
           + a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]))
    if abs(det) < 1e-12:
        raise ValueError("singular matrix")
    inv = [[(a[(c + 1) % 3][(r + 1) % 3] * a[(c + 2) % 3][(r + 2) % 3]
             - a[(c + 1) % 3][(r + 2) % 3] * a[(c + 2) % 3][(r + 1) % 3]) / det for c in range(3)]
           for r in range(3)]
    t = [m[r][3] for r in range(3)]
    out = [inv[r] + [-sum(inv[r][k] * t[k] for k in range(3))] for r in range(3)]
    return out + [[0.0, 0.0, 0.0, 1.0]]


def from_column_major(v):
    """glTF / D3D-row-vector flat 16 floats to rows."""
    return [[v[c * 4 + r] for c in range(4)] for r in range(4)]


def to_column_major(m):
    return [m[r][c] for c in range(4) for r in range(4)]


# Z-up (game) to Y-up (glTF): (x, y, z) -> (x, z, -y), as mesh.zup_to_yup.
ZUP_TO_YUP = [[1.0, 0.0, 0.0, 0.0], [0.0, 0.0, 1.0, 0.0], [0.0, -1.0, 0.0, 0.0], [0.0, 0.0, 0.0, 1.0]]
YUP_TO_ZUP = [[1.0, 0.0, 0.0, 0.0], [0.0, 0.0, -1.0, 0.0], [0.0, 1.0, 0.0, 0.0], [0.0, 0.0, 0.0, 1.0]]


def quat_from_matrix(m):
    """Unit quaternion (x, y, z, w) of an orthonormal 3x3 (rows of m)."""
    tr = m[0][0] + m[1][1] + m[2][2]
    if tr > 0:
        s = math.sqrt(tr + 1.0) * 2
        q = ((m[2][1] - m[1][2]) / s, (m[0][2] - m[2][0]) / s, (m[1][0] - m[0][1]) / s, 0.25 * s)
    elif m[0][0] > m[1][1] and m[0][0] > m[2][2]:
        s = math.sqrt(1.0 + m[0][0] - m[1][1] - m[2][2]) * 2
        q = (0.25 * s, (m[0][1] + m[1][0]) / s, (m[0][2] + m[2][0]) / s, (m[2][1] - m[1][2]) / s)
    elif m[1][1] > m[2][2]:
        s = math.sqrt(1.0 + m[1][1] - m[0][0] - m[2][2]) * 2
        q = ((m[0][1] + m[1][0]) / s, 0.25 * s, (m[1][2] + m[2][1]) / s, (m[0][2] - m[2][0]) / s)
    else:
        s = math.sqrt(1.0 + m[2][2] - m[0][0] - m[1][1]) * 2
        q = ((m[0][2] + m[2][0]) / s, (m[1][2] + m[2][1]) / s, 0.25 * s, (m[1][0] - m[0][1]) / s)
    n = math.sqrt(sum(x * x for x in q))
    q = tuple(x / n for x in q)
    return q if q[3] >= 0 else tuple(-x for x in q)


def trs_matrix(t, q, s):
    x, y, z, w = q
    r = [[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
         [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
         [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]]
    return [[r[i][0] * s[0], r[i][1] * s[1], r[i][2] * s[2], t[i]] for i in range(3)] + [[0.0, 0.0, 0.0, 1.0]]


def decompose(m):
    """(translation, rotation quaternion, scale) of an affine 4x4 without shear."""
    cols = [[m[r][c] for r in range(3)] for c in range(3)]
    s = [math.sqrt(sum(v * v for v in col)) for col in cols]
    if min(s) < 1e-9:
        raise ValueError("degenerate joint scale")
    rot = [[cols[c][r] / s[c] for c in range(3)] for r in range(3)]
    return (m[0][3], m[1][3], m[2][3]), quat_from_matrix(rot), tuple(s)


# --- decoding ---------------------------------------------------------------------------

def is_character(payload):
    return len(payload) >= 0x80 and struct.unpack_from("<II", payload, 0) == HEAD_CHAR


def decode_stream1(buf, offset, count):
    """Stream 1 records: ((slot, slot, slot), (w0, w1, w2)); a slot of -1 is unused.

    The stored SHORT3 is slot * 3 (the vec4-row offset vsCharacter puts in a0.x)."""
    out = []
    for i in range(count):
        raw = struct.unpack_from("<3h3f", buf, offset + i * STRIDE1)
        if any(v % 3 for v in raw[:3]):
            raise ValueError("bone offset %r isn't a multiple of 3" % (raw[:3],))
        out.append((tuple(v // 3 for v in raw[:3]), raw[3:]))
    return out


def four_influences(slots, weights, palette=PALETTE):
    """glTF JOINTS_0 / WEIGHTS_0 (4 each) from 3 palette slots: joint = slot + 2, the fourth
    influence (and unused or out-of-palette ones) padded with joint 0 / weight 0, weights
    normalized to sum 1. A vertex with no usable weight binds to the pelvis."""
    pairs = [(s + SLOT_TO_JOINT, w) for s, w in zip(slots, weights) if 0 <= s < palette and w > 0]
    total = sum(w for _, w in pairs)
    if total <= 0:
        return (SLOT_TO_JOINT, 0, 0, 0), (1.0, 0.0, 0.0, 0.0)
    pairs += [(0, 0.0)] * (4 - len(pairs))
    return tuple(j for j, _ in pairs), tuple(w / total for _, w in pairs)


def parse_character(payload):
    """Decode a character payload to Character (game coordinates, triangle-list indices)."""
    if not is_character(payload):
        raise ValueError("not a skinned character (head %r)" % (struct.unpack_from("<II", payload, 0),))
    tail = struct.unpack_from("<I", payload, 12)[0]
    rec = 0x80 + tail
    if rec + 36 > len(payload):
        raise ValueError("resource record out of range")
    c0, d0, l0, c1, d1, l1, c2, d2, l2 = struct.unpack_from("<9I", payload, rec)
    if (c0, c1, c2) != (VB_COMMON, VB_COMMON, IB_COMMON) or d0 or l0 or l1 or l2:
        raise ValueError("unexpected VB/VB/IB resource headers")
    if not d1 <= d2 <= tail:
        raise ValueError("resource offsets out of order")
    nv = d1 // STRIDE0
    s1_end = d1 + nv * STRIDE1
    if s1_end > d2 or set(payload[0x80 + nv * STRIDE0:0x80 + d1]) - {0xEE} \
            or set(payload[0x80 + s1_end:0x80 + d2]) - {0xEE}:
        raise ValueError("stream sizes don't match the vertex count")
    tag = payload.find(TAG, rec + 36)
    if tag < 0 or set(payload[rec + 36:tag]) - {0xEE}:
        raise ValueError("no '%s' matrix block after the resources" % TAG.decode())
    mats = tag + 4
    if mats + PALETTE * 64 + 16 > len(payload):
        raise ValueError("matrix block truncated")
    inverse_bind = [struct.unpack_from("<16f", payload, mats + 64 * k) for k in range(PALETTE)]
    mode = struct.unpack_from("<I", payload, mats + PALETTE * 64)[0]
    prim_count = mode & 0xFFFF
    nidx = (tail - d2) // 2
    if nidx != prim_count * 3:
        raise ValueError("index count %d != 3 * primitive count %d" % (nidx, prim_count))
    indices = list(struct.unpack_from("<%dH" % nidx, payload, 0x80 + d2))
    if indices and max(indices) >= nv:
        raise ValueError("index out of range (%d >= %d)" % (max(indices), nv))

    pos, nrm, uv0, uv1 = [], [], [], []
    for i in range(nv):
        o = 0x80 + i * STRIDE0
        x, y, z, n, u0, v0, u1, v1 = struct.unpack_from("<3fI4f", payload, o)
        pos.append((x, y, z))
        nrm.append(mesh.normpacked3(n))
        uv0.append((u0, v0))
        uv1.append((u1, v1))
    s1 = decode_stream1(payload, 0x80 + d1, nv)
    return Character(pos, nrm, uv0, uv1, [s for s, _ in s1], [w for _, w in s1], indices,
                     inverse_bind, prim_count, mode >> 16)


def mesh_hash(payload):
    """The runtime's --mesh-pack content hash of a character payload's draw (runtime/src/meshpack.c
    meshpack_hash, tools/mesh_pack/wmesh.py content_hash): FNV-1a 64 over {index count, 0x20, 18, 0}
    as u32, the u16 indices, then the stream 0 and stream 1 bytes of the vertices from the lowest to
    the highest index. A replacement mesh for this character is `<hash as 16 hex digits>.wmesh`."""
    if not is_character(payload):
        raise ValueError("not a skinned character")
    tail = struct.unpack_from("<I", payload, 12)[0]
    rec = 0x80 + tail
    if rec + 36 > len(payload):
        raise ValueError("resource record out of range")
    d1, d2 = struct.unpack_from("<I", payload, rec + 16)[0], struct.unpack_from("<I", payload, rec + 28)[0]
    ib = payload[0x80 + d2:0x80 + tail]
    n = len(ib) // 2
    if not n or not d1 <= d2 <= tail:
        raise ValueError("no index buffer")
    idx = struct.unpack("<%dH" % n, ib)
    lo, hi = min(idx), max(idx)
    h = xtex.FNV_OFFSET
    for blob in (struct.pack("<4I", n, STRIDE0, STRIDE1, 0), ib,
                 payload[0x80 + lo * STRIDE0:0x80 + (hi + 1) * STRIDE0],
                 payload[0x80 + d1 + lo * STRIDE1:0x80 + d1 + (hi + 1) * STRIDE1]):
        h = xtex._fnv(h, blob)
    return h


# --- skeleton ---------------------------------------------------------------------------

def chain_world(locals_trs, j):
    """World matrix of joint j from per-joint (t, q, s) locals and JOINT_PARENTS."""
    m = identity()
    while j >= 0:
        m = mat_mul(trs_matrix(*locals_trs[j]), m)
        j = JOINT_PARENTS[j]
    return m


def bind_skeleton(inverse_bind, yup=True):
    """Bind-pose rig from the 32 file inverse bind matrices.

    Joint k + 2 has world = inverse(file matrix k); bip_sw_ground is the origin and bip_sw
    takes the pelvis frame (the pelvis' local offset from it is zero in every 0x28 pose).
    Returns local (t, q, s) per joint, glTF inverse bind matrices (the exact inverse of the
    rebuilt world chain, so world x IBM is identity at bind) and the largest difference
    between the rebuilt chain and the file's worlds."""
    worlds = [identity(), None] + [mat_inverse(from_column_major(m)) for m in inverse_bind]
    worlds[1] = worlds[2]
    if yup:
        worlds = [mat_mul(mat_mul(ZUP_TO_YUP, w), YUP_TO_ZUP) for w in worlds]
    local = []
    for j, w in enumerate(worlds):
        p = JOINT_PARENTS[j]
        local.append(decompose(w if p < 0 else mat_mul(mat_inverse(worlds[p]), w)))
    rebuilt = [chain_world(local, j) for j in range(len(worlds))]
    err = max(abs(rebuilt[j][r][c] - worlds[j][r][c]) for j in range(len(worlds)) for r in range(3) for c in range(4))
    return {"local": local, "world": rebuilt, "inverse_bind": [mat_inverse(w) for w in rebuilt],
            "max_world_error": err}


def rest_pose_residual(local, pose):
    """Largest |bone length (bind) - |0x28 translation|| over joints 3..33 (bone lengths are
    independent of axis conventions). pose: 34 (x, y, z[, w]) tuples or None."""
    if not pose or len(pose) < len(JOINT_NAMES):
        return None
    return max(abs(math.sqrt(sum(v * v for v in local[j][0])) - math.sqrt(sum(v * v for v in pose[j][:3])))
               for j in range(3, len(JOINT_NAMES)))


def parse_pose(payload):
    """The 0x28 chunk: 34 float4 local translations, or None when it has another size."""
    if len(payload) != 16 * len(JOINT_NAMES):
        return None
    return [struct.unpack_from("<4f", payload, 16 * j) for j in range(len(JOINT_NAMES))]


def build_character_glb(name, char, texture_png=None, alpha_mode="OPAQUE", texture_name=None, extras=None,
                        variants=None):
    """A skinned .glb in Y-up bind pose; returns bytes. variants: see gltf.build_glb."""
    rig = bind_skeleton(char.inverse_bind, yup=True)
    joints4, weights4 = [], []
    for s, w in zip(char.slots, char.weights):
        j, ww = four_influences(s, w)
        joints4.append(j)
        weights4.append(ww)
    joints = [{"name": JOINT_NAMES[j], "parent": JOINT_PARENTS[j], "translation": t, "rotation": q, "scale": sc}
              for j, (t, q, sc) in enumerate(rig["local"])]
    sk = {"joints": joints, "inverse_bind": [to_column_major(m) for m in rig["inverse_bind"]],
          "joints0": joints4, "weights0": weights4}
    return gltf.build_glb(name, [mesh.zup_to_yup(v) for v in char.positions], char.indices,
                          normals=[mesh.zup_to_yup(n) for n in char.normals], uv0=char.uv0, uv1=char.uv1,
                          texture_png=texture_png, alpha_mode=alpha_mode, texture_name=texture_name,
                          extras=extras, skin=sk, variants=variants)
