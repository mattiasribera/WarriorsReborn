"""Static prop meshes: 0x47 chunks with head {2, 0x6d}.

Payload layout (offsets into the payload; D3D Data offsets are relative to payload+0x80):
  +0x00  {2, 0x6d, 2, tail}      tail: offset of a trailing copy of the draw record (rel +0x80)
  +0x50  f32 bounding radius
  +0x54  VB resource {0x00800001, data, 0}
  +0x60  IB resource {0x00010001, data, 0}
  +0x6c  stale runtime pointer
  +0x70  FVF (0x152 pos+normal+diffuse+uv0, 0x252 + uv1, 0x52 no uv)
  +0x74  byte0 primitive type (5 = triangle list), byte1 vertex stride, byte2 flag (unknown)
  +0x78  u16 primitive count
Vertices run from VB data to IB data (0xEE padding up to 16 bytes); u16 indices run from IB
data to tail. The vertex layout follows runtime/src/geom.c (geom_layout_from_fvf); when the
stride is 8 bytes short of the FVF's float3 normal, the normal is NORMPACKED3 (11:11:10).
"""
import struct
from collections import namedtuple

HEAD_PROP = (2, 0x6D)
VB_COMMON = 0x00800001
IB_COMMON = 0x00010001
PRIM_TRIANGLELIST = 5
PRIM_TRIANGLESTRIP = 6

StaticProp = namedtuple("StaticProp", "positions normals uv0 uv1 colors indices fvf stride flag radius")


def _sext(v, bits):
    v &= (1 << bits) - 1
    return v - (1 << bits) if v & (1 << (bits - 1)) else v


def normpacked3(u):
    """NORMPACKED3 (x:11, y:11, z:10 signed normalized), as geom.c geom_fetch."""
    return (_sext(u, 11) / 1023.0, _sext(u >> 11, 11) / 1023.0, _sext(u >> 22, 10) / 511.0)


def fvf_layout(fvf, stride=None):
    """Element offsets for an FVF: dict(name -> (offset, kind)) and the vertex size.

    kind: 'f3', 'f2', 'f1', 'f4', 'color' or 'np3'. Positions with blend weights or RHW are
    not used by static props and raise ValueError."""
    pos = fvf & 0x00E
    if pos != 0x002:
        raise ValueError("unsupported FVF position type %#x" % fvf)
    lay, off = {"position": (0, "f3")}, 12
    if fvf & 0x010:
        lay["normal"] = (off, "f3")
        off += 12
    if fvf & 0x040:
        lay["color"] = (off, "color")
        off += 4
    if fvf & 0x080:
        lay["specular"] = (off, "color")
        off += 4
    for i in range((fvf >> 8) & 0xF):
        kind = ("f2", "f3", "f4", "f1")[(fvf >> (16 + 2 * i)) & 3]
        if i < 2:
            lay["uv%d" % i] = (off, kind)
        off += {"f1": 4, "f2": 8, "f3": 12, "f4": 16}[kind]
    if stride is not None and stride != off:
        if "normal" in lay and stride == off - 8:   # packed normal: shift what follows it
            n_off = lay["normal"][0]
            lay = {k: ((o - 8 if o > n_off else o), kd) for k, (o, kd) in lay.items()}
            lay["normal"] = (n_off, "np3")
            off -= 8
        else:
            raise ValueError("stride %d doesn't match FVF %#x (%d)" % (stride, fvf, off))
    return lay, off


def _color(u):
    """D3DCOLOR (ARGB) to RGBA floats."""
    return ((u >> 16 & 0xFF) / 255.0, (u >> 8 & 0xFF) / 255.0, (u & 0xFF) / 255.0, (u >> 24) / 255.0)


def is_static_prop(payload):
    return len(payload) >= 0x80 and struct.unpack_from("<II", payload, 0) == HEAD_PROP


def parse_static_prop(payload):
    """Decode a static prop payload to StaticProp (game coordinates, triangle-list indices)."""
    if not is_static_prop(payload):
        raise ValueError("not a static prop (head %r)" % (struct.unpack_from("<II", payload, 0),))
    tail = struct.unpack_from("<I", payload, 12)[0]
    radius = struct.unpack_from("<f", payload, 0x50)[0]
    vbc, vbd, vbl, ibc, ibd, ibl = struct.unpack_from("<6I", payload, 0x54)
    if vbc != VB_COMMON or ibc != IB_COMMON or vbl or ibl:
        raise ValueError("unexpected VB/IB resource headers")
    fvf, mode, count = struct.unpack_from("<3I", payload, 0x70)
    prim, stride, flag = mode & 0xFF, (mode >> 8) & 0xFF, (mode >> 16) & 0xFF
    lay, _ = fvf_layout(fvf, stride)
    if not (vbd <= ibd <= tail and 0x80 + tail <= len(payload)):
        raise ValueError("resource offsets out of range")
    nv = (ibd - vbd) // stride
    pad = payload[0x80 + vbd + nv * stride:0x80 + ibd]
    if set(pad) - {0xEE}:
        raise ValueError("vertex/index gap isn't 0xEE padding")
    nidx = (tail - ibd) // 2
    raw_idx = struct.unpack_from("<%dH" % nidx, payload, 0x80 + ibd)
    pc = count & 0xFFFF
    if prim == PRIM_TRIANGLELIST:
        if nidx != pc * 3:
            raise ValueError("index count %d != 3 * primitive count %d" % (nidx, pc))
        indices = list(raw_idx)
    elif prim == PRIM_TRIANGLESTRIP:
        indices = []
        for i in range(len(raw_idx) - 2):
            a, b, c = raw_idx[i:i + 3]
            if a == b or b == c or a == c:
                continue
            indices += (a, b, c) if i % 2 == 0 else (b, a, c)
    else:
        raise ValueError("unsupported primitive type %d" % prim)
    if indices and max(indices) >= nv:
        raise ValueError("index out of range (%d >= %d)" % (max(indices), nv))

    base = 0x80 + vbd
    pos, nrm, uv0, uv1, col = [], [], [], [], []
    for i in range(nv):
        o = base + i * stride
        pos.append(struct.unpack_from("<3f", payload, o))
        if "normal" in lay:
            no, kind = lay["normal"]
            nrm.append(normpacked3(struct.unpack_from("<I", payload, o + no)[0]) if kind == "np3"
                       else struct.unpack_from("<3f", payload, o + no))
        if "color" in lay:
            col.append(_color(struct.unpack_from("<I", payload, o + lay["color"][0])[0]))
        for name, dst in (("uv0", uv0), ("uv1", uv1)):
            if name in lay:
                dst.append(struct.unpack_from("<2f", payload, o + lay[name][0]))
    return StaticProp(pos, nrm or None, uv0 or None, uv1 or None, col or None, indices,
                      fvf, stride, flag, radius)


def zup_to_yup(v):
    """Game (Z-up) to glTF (Y-up): a proper rotation about X, so winding and handedness hold."""
    return (v[0], v[2], -v[1])
