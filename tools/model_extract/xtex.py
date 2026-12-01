"""Xbox texture decoding, a Python port of runtime/src/xtex.c (keep the two in step).

Decodes level 0 of a 2D texture to RGBA8 (row-major, top row first): swizzled or linear
uncompressed formats, and DXT1/DXT3/DXT5. Plus a stdlib PNG writer.
"""
import struct
import zlib

CUBEMAP = 0x4


def fmt_code(f): return (f >> 8) & 0xFF
def fmt_dim(f): return (f >> 4) & 0xF
def fmt_levels(f): return (f >> 16) & 0xF
def fmt_ulog(f): return (f >> 20) & 0xF
def fmt_vlog(f): return (f >> 24) & 0xF


def is_dxt(c): return c in (0x0C, 0x0E, 0x0F)


def is_linear(c):
    return (0x10 <= c <= 0x18 or 0x1B <= c <= 0x20 or c in (0x24, 0x25) or 0x2E <= c <= 0x31
            or 0x35 <= c <= 0x37 or c >= 0x3F)


def texel_bytes(c):
    if c in (0x00, 0x01, 0x13, 0x19, 0x1B, 0x1F):
        return 1
    if c in (0x02, 0x03, 0x04, 0x05, 0x10, 0x11, 0x1A, 0x1C, 0x1D, 0x20):
        return 2
    if c in (0x06, 0x07, 0x12, 0x1E, 0x3A, 0x3B, 0x3C, 0x3F, 0x40, 0x41):
        return 4
    return 0


def format_name(c):
    return {0x0C: "DXT1", 0x0E: "DXT3", 0x0F: "DXT5", 0x06: "A8R8G8B8", 0x07: "X8R8G8B8",
            0x05: "R5G6B5", 0x02: "A1R5G5B5", 0x04: "A4R4G4B4"}.get(c, "fmt_%#04x" % c)


def info(fmt, size=0):
    """(code, w, h, pitch, linear) for level 0, or None when unsupported (cubemap, 3D, format)."""
    c = fmt_code(fmt)
    if (fmt & CUBEMAP) or fmt_dim(fmt) != 2 or (not is_dxt(c) and not texel_bytes(c)):
        return None
    if size:
        w, h = (size & 0xFFF) + 1, ((size >> 12) & 0xFFF) + 1
        return c, w, h, ((size >> 24) + 1) * 64, True
    w, h = 1 << fmt_ulog(fmt), 1 << fmt_vlog(fmt)
    return c, w, h, 0, False


def level0_bytes(c, w, h, pitch, linear):
    if is_dxt(c):
        return ((w + 3) // 4) * ((h + 3) // 4) * (8 if c == 0x0C else 16)
    if linear:
        return pitch * h
    return w * h * texel_bytes(c)


def swizzle_offset(x, y, w, h):
    """Texel index of (x, y) in an Xbox swizzled (Morton, x bit first) w*h surface."""
    off = bit = 0
    m = 1
    while m < w or m < h:
        if m < w:
            off |= (1 if x & m else 0) << bit
            bit += 1
        if m < h:
            off |= (1 if y & m else 0) << bit
            bit += 1
        m <<= 1
    return off


def _x5(v): return (v << 3) | (v >> 2)
def _x6(v): return (v << 2) | (v >> 4)
def _x4(v): return v * 0x11


def texel_rgba(c, p, o):
    """One uncompressed texel at p[o:] as (r, g, b, a)."""
    n = texel_bytes(c)
    v = p[o]
    if n >= 2:
        v |= p[o + 1] << 8
    if n == 4:
        v |= p[o + 2] << 16 | p[o + 3] << 24
    if c in (0x00, 0x13):
        return v, v, v, 255
    if c in (0x01, 0x1B):
        return v, v, v, v
    if c in (0x19, 0x1F):
        return 255, 255, 255, v
    if c in (0x1A, 0x20):
        lo = v & 0xFF
        return lo, lo, lo, v >> 8
    if c in (0x02, 0x10):
        return _x5(v >> 10 & 31), _x5(v >> 5 & 31), _x5(v & 31), 255 if v & 0x8000 else 0
    if c in (0x03, 0x1C):
        return _x5(v >> 10 & 31), _x5(v >> 5 & 31), _x5(v & 31), 255
    if c in (0x04, 0x1D):
        return _x4(v >> 8 & 15), _x4(v >> 4 & 15), _x4(v & 15), _x4(v >> 12)
    if c in (0x05, 0x11):
        return _x5(v >> 11), _x6(v >> 5 & 63), _x5(v & 31), 255
    if c in (0x06, 0x12):
        return v >> 16 & 0xFF, v >> 8 & 0xFF, v & 0xFF, v >> 24
    if c in (0x07, 0x1E):
        return v >> 16 & 0xFF, v >> 8 & 0xFF, v & 0xFF, 255
    if c in (0x3A, 0x3F):   # A8B8G8R8
        return v & 0xFF, v >> 8 & 0xFF, v >> 16 & 0xFF, v >> 24
    if c in (0x3B, 0x40):   # B8G8R8A8
        return v >> 8 & 0xFF, v >> 16 & 0xFF, v >> 24, v & 0xFF
    if c in (0x3C, 0x41):   # R8G8B8A8
        return v >> 24, v >> 16 & 0xFF, v >> 8 & 0xFF, v & 0xFF
    raise ValueError("unsupported texel format %#x" % c)


def _color_block(b, o, four_color):
    c0 = b[o] | b[o + 1] << 8
    c1 = b[o + 2] | b[o + 3] << 8
    idx = b[o + 4] | b[o + 5] << 8 | b[o + 6] << 16 | b[o + 7] << 24
    r0, g0, b0 = _x5(c0 >> 11), _x6(c0 >> 5 & 63), _x5(c0 & 31)
    r1, g1, b1 = _x5(c1 >> 11), _x6(c1 >> 5 & 63), _x5(c1 & 31)
    if four_color or c0 > c1:
        pal = [(r0, g0, b0, 255), (r1, g1, b1, 255),
               ((2 * r0 + r1) // 3, (2 * g0 + g1) // 3, (2 * b0 + b1) // 3, 255),
               ((r0 + 2 * r1) // 3, (g0 + 2 * g1) // 3, (b0 + 2 * b1) // 3, 255)]
    else:
        pal = [(r0, g0, b0, 255), (r1, g1, b1, 255),
               ((r0 + r1) // 2, (g0 + g1) // 2, (b0 + b1) // 2, 255), (0, 0, 0, 0)]
    return [pal[idx >> (2 * i) & 3] for i in range(16)]


def dxt_block(c, b, o):
    """16 (r, g, b, a) texels of one DXT block at b[o:], row-major within the 4x4 block."""
    if c == 0x0C:
        return _color_block(b, o, False)
    col = _color_block(b, o + 8, True)
    if c == 0x0E:
        a = [_x4(b[o + i // 2] >> (4 * (i & 1)) & 15) for i in range(16)]
    else:
        a0, a1 = b[o], b[o + 1]
        pal = [a0, a1] + [0] * 6
        if a0 > a1:
            for i in range(1, 7):
                pal[i + 1] = ((7 - i) * a0 + i * a1) // 7
        else:
            for i in range(1, 5):
                pal[i + 1] = ((5 - i) * a0 + i * a1) // 5
            pal[6], pal[7] = 0, 255
        idx = int.from_bytes(bytes(b[o + 2:o + 8]), "little")
        a = [pal[idx >> (3 * i) & 7] for i in range(16)]
    return [(t[0], t[1], t[2], a[i]) for i, t in enumerate(col)]


def decode(fmt, size, data, offset=0):
    """Decode level 0 to (w, h, rgba bytearray). Raises ValueError when unsupported/short."""
    inf = info(fmt, size)
    if inf is None:
        raise ValueError("unsupported texture format %#010x" % fmt)
    c, w, h, pitch, linear = inf
    need = level0_bytes(c, w, h, pitch, linear)
    if offset + need > len(data):
        raise ValueError("texture data truncated (%d of %d bytes)" % (len(data) - offset, need))
    out = bytearray(w * h * 4)
    if is_dxt(c):
        bw, bh, bs = (w + 3) // 4, (h + 3) // 4, 8 if c == 0x0C else 16
        for by in range(bh):
            for bx in range(bw):
                blk = dxt_block(c, data, offset + (by * bw + bx) * bs)
                for y in range(4):
                    py = by * 4 + y
                    if py >= h:
                        break
                    for x in range(4):
                        px = bx * 4 + x
                        if px >= w:
                            break
                        o = (py * w + px) * 4
                        out[o:o + 4] = bytes(blk[y * 4 + x])
        return w, h, out
    bpt = texel_bytes(c)
    for y in range(h):
        for x in range(w):
            src = offset + (y * pitch + x * bpt if linear else swizzle_offset(x, y, w, h) * bpt)
            o = (y * w + x) * 4
            out[o:o + 4] = bytes(texel_rgba(c, data, src))
    return w, h, out


def alpha_mode(rgba):
    """glTF alphaMode for RGBA8 pixels: OPAQUE, MASK (only 0/255) or BLEND."""
    alphas = set(rgba[3::4])
    if alphas <= {255}:
        return "OPAQUE"
    if alphas <= {0, 255}:
        return "MASK"
    return "BLEND"


def png_bytes(w, h, rgba, level=6):
    """RGBA8 PNG (stdlib zlib)."""
    stride = w * 4
    raw = b"".join(b"\x00" + bytes(rgba[y * stride:(y + 1) * stride]) for y in range(h))

    def chunk(tag, body):
        return struct.pack(">I", len(body)) + tag + body + struct.pack(">I", zlib.crc32(tag + body))

    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw, level)) + chunk(b"IEND", b""))


# --- 0x2a texture chunk -------------------------------------------------------------------

D3D_TEXTURE_COMMON = 0x00040001


def parse_texture_chunk(payload):
    """Fields of a 0x2a texture payload: header word 3 is the D3D resource offset relative to
    payload+0x80; the resource {Common, Data, Lock, Format, Size} has Data relative to
    payload+0x80 too. Returns dict(fmt, size, data_offset) with data_offset into payload."""
    if len(payload) < 0x80 + 20:
        raise ValueError("texture chunk too small")
    ro = struct.unpack_from("<I", payload, 12)[0] + 0x80
    if ro + 20 > len(payload):
        raise ValueError("texture resource offset out of range")
    common, data, lock, fmt, size = struct.unpack_from("<5I", payload, ro)
    if common & 0x00070000 != 0x00040000:
        raise ValueError("not a D3D texture resource (common=%#x)" % common)
    return {"fmt": fmt, "size": size, "data_offset": 0x80 + data}


def decode_texture_chunk(payload):
    """(w, h, rgba, fmt) for a 0x2a payload."""
    t = parse_texture_chunk(payload)
    w, h, rgba = decode(t["fmt"], t["size"], payload, t["data_offset"])
    return w, h, rgba, t["fmt"]


# --- runtime texture-pack hash (runtime/src/texpack.c texpack_hash) ------------------------

FNV_OFFSET, FNV_PRIME, MASK64 = 0xCBF29CE484222325, 0x100000001B3, (1 << 64) - 1


def _fnv(h, data):
    for b in data:
        h = ((h ^ b) * FNV_PRIME) & MASK64
    return h


def runtime_hash(payload):
    """The 64-bit hash the runtime gives this 0x2a texture at draw time (FNV-1a over
    {code, w, h, 0} as u32 and the level-0 bytes as stored: swizzled/DXT data whole, linear
    textures row by row without the pitch padding). A replacement pack entry for this texture
    is `<hash as 16 hex digits>.png` (`--texture-pack DIR`)."""
    t = parse_texture_chunk(payload)
    inf = info(t["fmt"], t["size"])
    if inf is None:
        raise ValueError("unsupported texture format %#010x" % t["fmt"])
    c, w, h, pitch, linear = inf
    o = t["data_offset"]
    need = level0_bytes(c, w, h, pitch, linear)
    if o + need > len(payload):
        raise ValueError("texture data truncated")
    hh = _fnv(FNV_OFFSET, struct.pack("<4I", c, w, h, 0))
    if not linear:
        return _fnv(hh, payload[o:o + need])
    row = w * texel_bytes(c)
    for y in range(h):
        hh = _fnv(hh, payload[o + y * pitch:o + y * pitch + row])
    return hh
