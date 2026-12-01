"""tools/model_extract with synthetic, hand-built byte blobs (no game data)."""
import json
import os
import struct
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))

from model_extract import bindings, cli, container, gltf, mesh, regions, render, skin, skins, xtex  # noqa: E402

MAGIC = container.PACK_MAGIC


def item(h, chunks):
    """Item bytes: {nchunks, S, 0, hash} + {class, size, 0, hash} + payload per chunk."""
    body = b"".join(struct.pack("<IIII", c, len(p), 0, h) + p for c, p in chunks)
    return struct.pack("<IIII", len(chunks), sum(len(p) for _, p in chunks), 0, h) + body


def pack(items):
    body = b"".join(items)
    return struct.pack("<IIII", len(items), len(body), 0, MAGIC) + body


def prop_payload(verts, tris, fvf=0x152, flag=0, radius=1.5):
    """A static prop 0x47 payload. verts: (pos3, normal3, color, uv2) tuples."""
    stride = mesh.fvf_layout(fvf)[1]
    vb = b""
    for pos, nrm, col, uv in verts:
        vb += struct.pack("<3f3fI", *pos, *nrm, col)
        ntex = (fvf >> 8) & 0xF
        if ntex >= 1:
            vb += struct.pack("<2f", *uv)
        if ntex >= 2:
            vb += struct.pack("<2f", uv[1], uv[0])
    vb += b"\xee" * (-len(vb) % 16)
    ib_off = len(vb)
    idx = [i for t in tris for i in t]
    ib = struct.pack("<%dH" % len(idx), *idx)
    tail = ib_off + len(ib)
    head = bytearray(0x80)
    struct.pack_into("<4I", head, 0, 2, 0x6D, 2, tail)
    struct.pack_into("<f", head, 0x50, radius)
    struct.pack_into("<6I", head, 0x54, 0x00800001, 0, 0, 0x00010001, ib_off, 0)
    struct.pack_into("<3I", head, 0x70, fvf, 5 | stride << 8 | flag << 16, len(tris) | 0x47 << 16)
    trailer = struct.pack("<6I", 0x00800001, 0, 0, 0x00010001, ib_off, 0) + b"\xee" * 8
    return bytes(head) + vb + ib + trailer


def tex_payload(fmt, texels):
    """A 0x2a payload: 0x80 header, texels, then the D3D resource {Common, Data, Lock, Format, Size}."""
    body = texels + b"\xee" * (-len(texels) % 16)
    head = bytearray(0x80)
    struct.pack_into("<4I", head, 0, 0, 0x6F, 1, len(body))
    return bytes(head) + body + struct.pack("<5I", 0x00040001, 0, 0, fmt, 0) + b"\xee" * 12


def tex_fmt(code, ulog, vlog, levels=1):
    return 2 << 4 | code << 8 | levels << 16 | ulog << 20 | vlog << 24


TRI = [((0, 0, 0), (0, 0, 1), 0xFF000000, (0, 0)),
       ((1, 0, 0), (0, 0, 1), 0xFF000000, (1, 0)),
       ((0, 1, 2), (0, 0, 1), 0xFF000000, (0, 1))]


class ContainerTest(unittest.TestCase):
    def test_pack_walk(self):
        buf = pack([item(0x11, [(0x47, b"\x01" * 8), (0x28, b"\x02" * 4)]), item(0x22, [(0x2A, b"\x03" * 12)])])
        items = container.parse_pack(buf)
        self.assertEqual([i.hash for i in items], [0x11, 0x22])
        self.assertEqual([c.cls for c in items[0].chunks], [0x47, 0x28])
        c = items[1].chunks[0]
        self.assertEqual(buf[c.offset:c.offset + c.size], b"\x03" * 12)

    def test_bad_magic_or_overrun_is_not_a_pack(self):
        buf = bytearray(pack([item(0x11, [(0x2A, b"\x00" * 8)])]))
        bad = bytearray(buf)
        struct.pack_into("<I", bad, 12, 0x12345678)
        self.assertIsNone(container.parse_pack(bytes(bad)))
        self.assertIsNone(container.parse_pack(bytes(buf[:-1])))

    def test_bare_item_and_classification(self):
        prop = prop_payload(TRI, [(0, 1, 2)])
        buf = item(0x33, [(0x47, prop)])
        self.assertIsNone(container.parse_pack(buf))
        it = container.parse_items(buf)[0]
        self.assertEqual(container.classify(buf, it.chunks[0]), "prop")
        char = item(0x34, [(0x47, struct.pack("<II", 1, 0x76) + b"\x00" * 8)])
        self.assertEqual(container.classify(char, container.parse_bare(char).chunks[0]), "char")

    def test_walk_dedups_by_hash(self):
        with tempfile.TemporaryDirectory() as d:
            prop = prop_payload(TRI, [(0, 1, 2)])
            with open(os.path.join(d, "a.pak"), "wb") as f:
                f.write(pack([item(0x33, [(0x47, prop)]), item(0x44, [(0x2A, b"\x00" * 0x100)])]))
            os.mkdir(os.path.join(d, "sub"))
            with open(os.path.join(d, "sub", "b.bin"), "wb") as f:
                f.write(item(0x33, [(0x47, prop)]))
            with open(os.path.join(d, "junk"), "wb") as f:
                f.write(b"not an asset at all, really")
            assets, stats = container.walk(d)
            self.assertEqual(stats, {"files": 3, "packs": 1, "bare": 1, "other": 1})
            a = assets[("prop", 0x33)]
            self.assertEqual((a.copies, a.variants, a.source), (2, 1, "a.pak"))
            self.assertIn(("texture", 0x44), assets)


class MeshTest(unittest.TestCase):
    def test_normpacked3(self):
        def pack3(x, y, z):
            return (x & 0x7FF) | (y & 0x7FF) << 11 | (z & 0x3FF) << 22
        self.assertEqual(mesh.normpacked3(pack3(1023, 0, 0)), (1.0, 0.0, 0.0))
        self.assertEqual(mesh.normpacked3(pack3(0, -1023, 0)), (0.0, -1.0, 0.0))
        self.assertEqual(mesh.normpacked3(pack3(0, 0, -511)), (0.0, 0.0, -1.0))
        x, y, z = mesh.normpacked3(pack3(-1024, 0, 256))
        self.assertAlmostEqual(x, -1024 / 1023.0)
        self.assertAlmostEqual(z, 256 / 511.0)

    def test_fvf_layouts(self):
        self.assertEqual(mesh.fvf_layout(0x152)[1], 36)
        self.assertEqual(mesh.fvf_layout(0x252)[1], 44)
        self.assertEqual(mesh.fvf_layout(0x52)[1], 28)
        lay, size = mesh.fvf_layout(0x152, stride=28)   # 8 bytes short: packed normal
        self.assertEqual(size, 28)
        self.assertEqual(lay["normal"], (12, "np3"))
        self.assertEqual(lay["color"], (16, "color"))
        self.assertEqual(lay["uv0"], (20, "f2"))
        with self.assertRaises(ValueError):
            mesh.fvf_layout(0x152, stride=30)

    def test_parse_static_prop(self):
        p = mesh.parse_static_prop(prop_payload(TRI, [(0, 1, 2)], fvf=0x252, flag=1))
        self.assertEqual(len(p.positions), 3)
        self.assertEqual(p.indices, [0, 1, 2])
        self.assertEqual(p.positions[2], (0.0, 1.0, 2.0))
        self.assertEqual(p.uv0[1], (1.0, 0.0))
        self.assertEqual(p.uv1[1], (0.0, 1.0))
        self.assertEqual(p.colors[0], (0.0, 0.0, 0.0, 1.0))
        self.assertEqual((p.flag, p.stride, p.radius), (1, 44, 1.5))

    def test_packed_normal_prop(self):
        """Stride 8 bytes short of the FVF: the normal is read as NORMPACKED3."""
        vb = b""
        for pos, uv in (((0, 0, 0), (0, 0)), ((1, 0, 0), (1, 0)), ((0, 1, 0), (0, 1))):
            vb += struct.pack("<3fII2f", *pos, 511 << 22, 0xFFFFFFFF, *uv)
        vb += b"\xee" * (-len(vb) % 16)
        ib = struct.pack("<3H", 0, 1, 2)
        head = bytearray(0x80)
        struct.pack_into("<4I", head, 0, 2, 0x6D, 2, len(vb) + len(ib))
        struct.pack_into("<6I", head, 0x54, 0x00800001, 0, 0, 0x00010001, len(vb), 0)
        struct.pack_into("<3I", head, 0x70, 0x152, 5 | 28 << 8, 1)
        p = mesh.parse_static_prop(bytes(head) + vb + ib)
        self.assertEqual(p.normals[0], (0.0, 0.0, 1.0))
        self.assertEqual(p.uv0[2], (0.0, 1.0))

    def test_rejects_bad_index(self):
        with self.assertRaises(ValueError):
            mesh.parse_static_prop(prop_payload(TRI, [(0, 1, 3)]))

    def test_zup_to_yup_keeps_handedness(self):
        x, y, z = mesh.zup_to_yup((1, 0, 0)), mesh.zup_to_yup((0, 1, 0)), mesh.zup_to_yup((0, 0, 1))
        self.assertEqual(z, (0, 1, 0))   # game up is glTF up
        cross = (x[1] * y[2] - x[2] * y[1], x[2] * y[0] - x[0] * y[2], x[0] * y[1] - x[1] * y[0])
        self.assertEqual(cross, z)       # x * y = z still: a rotation, not a mirror


class TextureTest(unittest.TestCase):
    def test_swizzle_offsets(self):
        self.assertEqual([xtex.swizzle_offset(x, y, 4, 4) for y in range(2) for x in range(4)],
                         [0, 1, 4, 5, 2, 3, 6, 7])
        self.assertEqual([xtex.swizzle_offset(x, y, 4, 2) for y in range(2) for x in range(4)],
                         [0, 1, 4, 5, 2, 3, 6, 7])
        self.assertEqual([xtex.swizzle_offset(x, 0, 8, 1) for x in range(8)], list(range(8)))

    def test_decode_swizzled_argb(self):
        # 2x2 A8R8G8B8, stored in swizzle order (0,0) (1,0) (0,1) (1,1)
        texels = struct.pack("<4I", 0xFFFF0000, 0xFF00FF00, 0x800000FF, 0x00FFFFFF)
        w, h, rgba = xtex.decode(tex_fmt(0x06, 1, 1), 0, texels)
        self.assertEqual((w, h), (2, 2))
        self.assertEqual(bytes(rgba), bytes([255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 128, 255, 255, 255, 0]))
        # 4x2 swizzle: texel (2,0) is stored at index 4
        texels = b"".join(struct.pack("<I", 0xFF000000 | i) for i in range(8))
        w, h, rgba = xtex.decode(tex_fmt(0x07, 2, 1), 0, texels)
        self.assertEqual(rgba[(0 * 4 + 2) * 4 + 2], 4)
        self.assertEqual(rgba[(1 * 4 + 0) * 4 + 2], 2)

    def test_decode_linear_r5g6b5(self):
        size = (2 - 1) | (1 - 1) << 12 | 0 << 24    # 2x1, pitch 64
        texels = struct.pack("<2H", 0xF800, 0x07E0) + b"\x00" * 60
        w, h, rgba = xtex.decode(tex_fmt(0x11, 0, 0), size, texels)
        self.assertEqual((w, h), (2, 1))
        self.assertEqual(bytes(rgba), bytes([255, 0, 0, 255, 0, 255, 0, 255]))

    def test_dxt1(self):
        # 4-colour block red/blue: row 0 indices 0,1,2,3
        blk = struct.pack("<HHI", 0xF800, 0x001F, 0b11100100)
        w, h, rgba = xtex.decode(tex_fmt(0x0C, 2, 2), 0, blk)
        px = [tuple(rgba[i * 4:i * 4 + 4]) for i in range(4)]
        self.assertEqual(px, [(255, 0, 0, 255), (0, 0, 255, 255), (170, 0, 85, 255), (85, 0, 170, 255)])
        self.assertEqual(xtex.alpha_mode(rgba), "OPAQUE")
        # 3-colour block (c0 <= c1): index 3 is transparent black
        blk = struct.pack("<HHI", 0x001F, 0xF800, 0b11)
        w, h, rgba = xtex.decode(tex_fmt(0x0C, 2, 2), 0, blk)
        self.assertEqual(tuple(rgba[0:4]), (0, 0, 0, 0))
        self.assertEqual(tuple(rgba[4:8]), (0, 0, 255, 255))
        self.assertEqual(xtex.alpha_mode(rgba), "MASK")

    def test_dxt3_and_dxt5_alpha(self):
        color = struct.pack("<HHI", 0xFFFF, 0x0000, 0)    # all white
        dxt3 = bytes([0x0F, 0x80] + [0xFF] * 6) + color   # texels 0..3: 15, 0, 0, 8 -> 255, 0, 0, 136
        _, _, rgba = xtex.decode(tex_fmt(0x0E, 2, 2), 0, dxt3)
        self.assertEqual([rgba[i * 4 + 3] for i in range(4)], [255, 0, 0, 136])
        self.assertEqual(tuple(rgba[0:3]), (255, 255, 255))
        self.assertEqual(xtex.alpha_mode(rgba), "BLEND")
        # DXT5 a0=255 a1=0 (8-step): codes 0,1,2,7 for the first 4 texels
        bits = 0 | 1 << 3 | 2 << 6 | 7 << 9
        dxt5 = bytes([255, 0]) + bits.to_bytes(6, "little") + color
        _, _, rgba = xtex.decode(tex_fmt(0x0F, 2, 2), 0, dxt5)
        self.assertEqual([rgba[i * 4 + 3] for i in range(4)], [255, 0, (6 * 255) // 7, (1 * 255) // 7])

    def test_texture_chunk_and_png(self):
        blk = struct.pack("<HHI", 0x07E0, 0x07E0, 0)      # green 4x4
        w, h, rgba, fmt = xtex.decode_texture_chunk(tex_payload(tex_fmt(0x0C, 2, 2), blk))
        self.assertEqual((w, h, xtex.fmt_code(fmt)), (4, 4, 0x0C))
        self.assertEqual(tuple(rgba[0:4]), (0, 255, 0, 255))
        png = xtex.png_bytes(w, h, rgba)
        self.assertTrue(png.startswith(b"\x89PNG\r\n\x1a\n"))
        self.assertEqual(struct.unpack(">II", png[16:24]), (4, 4))

    def test_unsupported_and_truncated(self):
        with self.assertRaises(ValueError):
            xtex.decode(tex_fmt(0x0C, 2, 2) | xtex.CUBEMAP, 0, b"\x00" * 8)
        with self.assertRaises(ValueError):
            xtex.decode(tex_fmt(0x0C, 3, 3), 0, b"\x00" * 8)


class GltfTest(unittest.TestCase):
    def test_glb_structure(self):
        p = mesh.parse_static_prop(prop_payload(TRI, [(0, 1, 2)]))
        pos = [mesh.zup_to_yup(v) for v in p.positions]
        png = xtex.png_bytes(1, 1, bytearray([255, 0, 0, 128]))
        glb = gltf.build_glb("t", pos, p.indices, normals=p.normals, uv0=p.uv0, texture_png=png,
                             alpha_mode="BLEND", texture_name="tex")
        self.assertEqual(len(glb) % 4, 0)
        info = gltf.check_glb(glb)
        self.assertEqual((info["vertices"], info["triangles"], info["images"], info["alphaMode"]), (3, 1, 1, "BLEND"))
        self.assertEqual(info["attributes"], ["NORMAL", "POSITION", "TEXCOORD_0"])
        gl, binb = gltf.read_glb(glb)
        acc = gl["accessors"][gl["meshes"][0]["primitives"][0]["attributes"]["POSITION"]]
        self.assertEqual(acc["count"], 3)
        self.assertEqual(acc["min"], [0.0, 0.0, -1.0])   # game (0,1,2) -> glTF (0,2,-1)
        self.assertEqual(acc["max"], [1.0, 2.0, 0.0])
        idx = gl["accessors"][gl["meshes"][0]["primitives"][0]["indices"]]
        self.assertEqual((idx["count"], idx["componentType"], idx["max"]), (3, gltf.USHORT, [2]))
        img = gl["bufferViews"][gl["images"][0]["bufferView"]]
        self.assertEqual(binb[img["byteOffset"]:img["byteOffset"] + img["byteLength"]], png)

    def test_untextured_and_check_rejects_corruption(self):
        glb = bytearray(gltf.build_glb("u", [(0, 0, 0), (1, 0, 0), (0, 1, 0)], [0, 1, 2]))
        self.assertEqual(gltf.check_glb(bytes(glb))["images"], 0)
        gl, _ = gltf.read_glb(bytes(glb))
        view = gl["bufferViews"][gl["accessors"][gl["meshes"][0]["primitives"][0]["indices"]]["bufferView"]]
        bin_start = len(glb) - gl["buffers"][0]["byteLength"]
        struct.pack_into("<H", glb, bin_start + view["byteOffset"] + 4, 9)   # last index out of range
        with self.assertRaises(ValueError):
            gltf.check_glb(bytes(glb))


def rot_z(deg, t=(0.0, 0.0, 0.0)):
    """Column-vector 4x4 (row lists) rotating about Z, then translating by t."""
    import math
    c, s = math.cos(math.radians(deg)), math.sin(math.radians(deg))
    return [[c, -s, 0.0, t[0]], [s, c, 0.0, t[1]], [0.0, 0.0, 1.0, t[2]], [0.0, 0.0, 0.0, 1.0]]


def char_payload(verts, tris, worlds, prim_mode=0x8C):
    """A skinned character 0x47 payload ({1, 0x76}).

    verts: (pos3, uv0, uv1, (i0, i1, i2) palette slots or -1, (w0, w1, w2)) tuples.
    worlds: bone-to-model 4x4 (row lists) per palette slot; up to 32 (the rest are identity).
    The file stores each slot's inverse bind matrix as a D3D row-vector matrix, i.e. the
    transpose of the column-vector inverse, which is the glTF column-major order."""
    vb0 = b"".join(struct.pack("<3fI2f2f", *pos, 0x1FF, *uv0, *uv1) for pos, uv0, uv1, _, _ in verts)
    vb0 += b"\xee" * (-len(vb0) % 16)
    vb1_off = len(vb0)
    vb1 = b"".join(struct.pack("<3h3f", *(i * 3 for i in idx), *w) for _, _, _, idx, w in verts)
    vb1 += b"\xee" * (-len(vb1) % 16)
    ib_off = vb1_off + len(vb1)
    idx = [i for t in tris for i in t]
    ib = struct.pack("<%dH" % len(idx), *idx)
    tail = ib_off + len(ib)
    head = bytearray(0x80)
    struct.pack_into("<6I", head, 0, 1, 0x76, 3, tail, 0x30, 0x820)
    rec = struct.pack("<9I", 0x00800001, 0, 0, 0x00800001, vb1_off, 0, 0x00010001, ib_off, 0) + b"\xee" * 12
    mats = b""
    for k in range(32):
        w = worlds[k] if k < len(worlds) else rot_z(0)
        inv = skin.mat_inverse(w)
        mats += struct.pack("<16f", *(inv[r][c] for c in range(4) for r in range(4)))
    trailer = struct.pack("<4I", len(tris) | prim_mode << 16, 0, 12, 24) + b"\xee" * 16
    return bytes(head) + vb0 + vb1 + ib + rec + b"cter" + mats + trailer


class SkinTest(unittest.TestCase):
    ARM = [rot_z(0, (0, 0, 1)), rot_z(90, (0, 0, 1.5))]   # pelvis and spine palette slots

    def verts(self):
        return [((0, 0, 1), (0, 0), (0, 0), (0, -1, -1), (1, 0, 0)),
                ((1, 0, 1), (1, 0), (0, 0), (0, 1, -1), (0.5, 0.25, 0)),
                ((0, 0, 2), (0, 1), (0, 0), (1, 0, -1), (0.75, 0.25, 0))]

    def test_stream1_decoding(self):
        blob = struct.pack("<3h3f", 0, 3, -3, 0.5, 0.5, 0.0) + struct.pack("<3h3f", 93, 6, 9, 0.2, 0.3, 0.5)
        self.assertEqual(skin.decode_stream1(blob, 0, 2),
                         [((0, 1, -1), (0.5, 0.5, 0.0)), ((31, 2, 3), (0.20000000298023224, 0.30000001192092896, 0.5))])
        with self.assertRaises(ValueError):   # not a multiple of 3 (not a vec4-row offset)
            skin.decode_stream1(struct.pack("<3h3f", 4, 0, 0, 1, 0, 0), 0, 1)

    def test_four_influences_padded_and_normalized(self):
        j, w = skin.four_influences((0, 1, -1), (0.5, 0.25, 0.0))
        self.assertEqual(j, (2, 3, 0, 0))   # palette slot k is joint k + 2; padding -> joint 0
        self.assertAlmostEqual(sum(w), 1.0, places=6)
        self.assertAlmostEqual(w[0], 2 / 3, places=6)
        self.assertEqual(w[2:], (0.0, 0.0))
        j, w = skin.four_influences((40, 1, -1), (0.5, 0.5, 0.0))   # slot without a matrix: dropped
        self.assertEqual((j, w), ((3, 0, 0, 0), (1.0, 0.0, 0.0, 0.0)))
        j, w = skin.four_influences((-1, -1, -1), (0.0, 0.0, 0.0))  # no weight at all: pelvis
        self.assertEqual((j, w), ((2, 0, 0, 0), (1.0, 0.0, 0.0, 0.0)))

    def test_parse_character(self):
        c = skin.parse_character(char_payload(self.verts(), [(0, 1, 2)], self.ARM))
        self.assertEqual((len(c.positions), c.indices, c.prim_count), (3, [0, 1, 2], 1))
        self.assertEqual(c.slots[1], (0, 1, -1))
        self.assertEqual(len(c.inverse_bind), 32)
        self.assertEqual(c.uv0[2], (0.0, 1.0))
        with self.assertRaises(ValueError):
            skin.parse_character(char_payload(self.verts(), [(0, 1, 2)], self.ARM)[:-0x830])

    def test_skeleton_tables(self):
        self.assertEqual(len(skin.JOINT_NAMES), 34)
        self.assertEqual(skin.JOINT_PARENTS[0], -1)
        self.assertTrue(all(p < j for j, p in enumerate(skin.JOINT_PARENTS)))   # parents first
        self.assertEqual(skin.JOINT_NAMES[skin.JOINT_PARENTS[skin.JOINT_NAMES.index("bip_sw_l_forearm")]],
                         "bip_sw_l_upperarm")

    def test_inverse_bind_is_identity_at_bind_pose(self):
        c = skin.parse_character(char_payload(self.verts(), [(0, 1, 2)], self.ARM))
        rig = skin.bind_skeleton(c.inverse_bind, yup=True)
        for j in range(34):
            world = skin.chain_world(rig["local"], j)
            prod = skin.mat_mul(world, rig["inverse_bind"][j])
            for r in range(4):
                for k in range(4):
                    self.assertAlmostEqual(prod[r][k], 1.0 if r == k else 0.0, places=5)
        # spine (joint 3, slot 1) sits 0.5 above the pelvis: game Z-up -> glTF Y-up
        spine = skin.chain_world(rig["local"], 3)
        self.assertAlmostEqual(spine[1][3], 1.5, places=5)
        self.assertAlmostEqual(rig["local"][3][0][1], 0.5, places=5)   # local translation y
        self.assertLess(rig["max_world_error"], 1e-5)

    def test_skinned_glb_structure(self):
        c = skin.parse_character(char_payload(self.verts(), [(0, 1, 2)], self.ARM))
        glb = skin.build_character_glb("c", c, texture_png=xtex.png_bytes(1, 1, bytearray(4 * [255])))
        info = gltf.check_glb(glb)
        self.assertEqual((info["vertices"], info["triangles"], info["joints"]), (3, 1, 34))
        self.assertEqual(info["attributes"], ["JOINTS_0", "NORMAL", "POSITION", "TEXCOORD_0", "TEXCOORD_1",
                                              "WEIGHTS_0"])
        self.assertLess(info["bind_error"], 1e-5)
        gl, _ = gltf.read_glb(glb)
        sk = gl["skins"][0]
        self.assertEqual(len(sk["joints"]), 34)
        self.assertEqual(gl["accessors"][sk["inverseBindMatrices"]]["type"], "MAT4")
        self.assertEqual(gl["nodes"][sk["joints"][3]]["name"], "bip_sw_spine")
        self.assertIn(sk["joints"][3], gl["nodes"][sk["joints"][1]]["children"])   # spine under bip_sw
        mesh_node = [n for n in gl["nodes"] if "mesh" in n][0]
        self.assertEqual(mesh_node["skin"], 0)
        # a corrupted joint index is caught
        glb2 = bytearray(glb)
        gl2, binb = gltf.read_glb(glb)
        acc = gl2["accessors"][gl2["meshes"][0]["primitives"][0]["attributes"]["JOINTS_0"]]
        off = len(glb2) - gl2["buffers"][0]["byteLength"] + gl2["bufferViews"][acc["bufferView"]]["byteOffset"]
        glb2[off] = 200
        with self.assertRaises(ValueError):
            gltf.check_glb(bytes(glb2))

    def test_skin_binding_table(self):
        body = struct.pack("<4I", 2, 0, 0, 0) + struct.pack("<8I", 0xC1, 7, 0xA1, 0xB1, 0x207370, 0x40, 0x40, 0x20)
        body += struct.pack("<8I", 0xC2, 7, 0xA1, 0xB2, 0x207370, 0x40, 0x40, 0x20)
        recs = bindings.parse_skin_chunk(body)
        self.assertEqual([(r.id, r.model, r.tex) for r in recs], [(0xC1, 0xA1, 0xB1), (0xC2, 0xA1, 0xB2)])
        self.assertEqual(bindings.skins_for(recs, 0xC2, 0xA1)[0].tex, 0xB2)   # exact id first
        self.assertEqual([r.tex for r in bindings.skins_for(recs, 0xFF, 0xA1)], [0xB1, 0xB2])
        self.assertIsNone(bindings.parse_skin_chunk(struct.pack("<4I", 3, 0, 0, 0)))



def png_size(data):
    """(w, h) from a PNG's IHDR."""
    assert data[:8] == b"\x89PNG\r\n\x1a\n"
    return struct.unpack(">II", data[16:24])


def fnv64(data, h=0xCBF29CE484222325):
    for b in data:
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h


class VariantTest(unittest.TestCase):
    def test_material_variants(self):
        red, blue = (xtex.png_bytes(1, 1, bytearray(c)) for c in ([255, 0, 0, 255], [0, 0, 255, 128]))
        variants = [{"name": "skin00_a", "png": red, "alpha_mode": "OPAQUE", "texture_name": "tex_a"},
                    {"name": "skin01_b", "png": blue, "alpha_mode": "BLEND", "texture_name": "tex_b"}]
        glb = gltf.build_glb("v", [(0, 0, 0), (1, 0, 0), (0, 1, 0)], [0, 1, 2], uv0=[(0, 0), (1, 0), (0, 1)],
                             texture_png=red, texture_name="tex_a", variants=variants)
        info = gltf.check_glb(glb)
        self.assertEqual((info["variants"], info["images"]), (2, 2))   # the default skin isn't stored twice
        gl, _ = gltf.read_glb(glb)
        self.assertIn("KHR_materials_variants", gl["extensionsUsed"])
        self.assertNotIn("KHR_materials_variants", gl.get("extensionsRequired", []))
        names = [v["name"] for v in gl["extensions"]["KHR_materials_variants"]["variants"]]
        self.assertEqual(names, ["skin00_a", "skin01_b"])
        prim = gl["meshes"][0]["primitives"][0]
        maps = prim["extensions"]["KHR_materials_variants"]["mappings"]
        by_variant = {v: m["material"] for m in maps for v in m["variants"]}
        self.assertEqual(by_variant[0], prim["material"])               # variant 0 = default material
        self.assertNotEqual(by_variant[1], by_variant[0])
        self.assertEqual(gl["materials"][by_variant[1]]["alphaMode"], "BLEND")
        self.assertEqual(gl["materials"][by_variant[1]]["name"], "tex_b")
        # a mapping to a missing material is caught
        gl["meshes"][0]["primitives"][0]["extensions"]["KHR_materials_variants"]["mappings"][0]["material"] = 9
        with self.assertRaises(ValueError):
            gltf.check_variants(gl)

    def test_character_glb_with_variants(self):
        sk = SkinTest()
        c = skin.parse_character(char_payload(sk.verts(), [(0, 1, 2)], sk.ARM))
        pngs = [xtex.png_bytes(1, 1, bytearray([v, v, v, 255])) for v in (10, 20, 30)]
        variants = [{"name": "skin%02d" % i, "png": p, "alpha_mode": "OPAQUE", "texture_name": "t%d" % i}
                    for i, p in enumerate(pngs)]
        info = gltf.check_glb(skin.build_character_glb("c", c, texture_png=pngs[0], texture_name="t0",
                                                       variants=variants))
        self.assertEqual((info["variants"], info["images"], info["joints"]), (3, 3, 34))


class RegionTest(unittest.TestCase):
    J = skin.JOINT_NAMES.index

    def test_joint_regions(self):
        r = regions.joint_region
        self.assertEqual([r(n) for n in ("bip_sw_head", "bip_sw_neck", "bip_jaw", "bip_eye_lid")], ["head"] * 4)
        self.assertEqual([r(n) for n in ("bip_sw_spine1", "bip_sw_l_clavicle")], ["torso"] * 2)
        self.assertEqual([r(n) for n in ("bip_sw_r_upperarm", "bip_sw_l_forearm")], ["arms"] * 2)
        self.assertEqual([r(n) for n in ("bip_sw_l_hand", "bip_sw_r_finger2")], ["hands"] * 2)
        self.assertEqual([r(n) for n in ("bip_sw_pelvis", "bip_sw_l_calf", "bip_sw_r_foot")], ["legs"] * 3)

    def tiny(self):
        """Eight triangles, one per case; game coordinates, the character faces +Y."""
        P, N, S, W, I = [], [], [], [], []

        def tri(joint, normal, z, weights=(1.0, 0.0, 0.0), other=None, y=0.0):
            base = len(P)
            for k in range(3):
                P.append((0.1 * k, y, z + 0.1 * (k == 2)))
                N.append(normal)
                slot = joint - skin.SLOT_TO_JOINT
                S.append((slot, (other - skin.SLOT_TO_JOINT) if other is not None else -1, -1))
                W.append(weights)
            I.extend((base, base + 1, base + 2))

        J = self.J
        tri(J("bip_sw_head"), (0, 1, 0), 1.7)          # front of the head -> face
        tri(J("bip_sw_head"), (0, -1, 0), 1.7)         # back of the head -> hair
        tri(J("bip_jaw"), (0, -1, 0), 1.6, y=0.1)      # a facial joint is face whatever its normal
        tri(J("bip_sw_spine1"), (0, 1, 0), 1.2)
        tri(J("bip_sw_l_forearm"), (0, 1, 0), 1.1)
        tri(J("bip_sw_r_hand"), (0, 1, 0), 0.9)
        tri(J("bip_sw_l_calf"), (0, 1, 0), 0.4)
        # dominant joint wins: 0.4 head vs 0.6 neck -> still head (neck counts as head), facing up -> hair
        tri(J("bip_sw_neck"), (0, 0, 1), 1.55, weights=(0.6, 0.4, 0.0), other=J("bip_sw_spine1"))
        return skin.Character(P, N, [(0, 0)] * len(P), [(0, 0)] * len(P), S, W, I, [], len(I) // 3, 0)

    def test_triangle_regions(self):
        got = regions.triangle_regions(self.tiny(), forward=(0.0, 1.0, 0.0))
        self.assertEqual(got, ["face", "hair", "face", "torso", "arms", "hands", "legs", "hair"])

    def test_facial_triangles(self):
        self.assertEqual(regions.facial_triangles(self.tiny()), [2])

    def test_forward_is_estimated_from_the_face(self):
        c = self.tiny()
        fwd = regions.estimate_forward(c)
        self.assertGreater(fwd[1], 0.9)

    def test_rasterize_uv_regions(self):
        # 8x8 texture: a lower-left triangle (face) and the whole square again as legs (overlap)
        uv = [(0, 0), (1, 0), (0, 1), (1, 1)]
        rm = regions.rasterize(uv, [0, 2, 1], ["face"], 8, 8)
        self.assertEqual(sum(rm.masks["face"]), 36)     # 8+7+...+1 texel centres with u + v <= 1
        self.assertEqual(sum(rm.overlap), 0)
        self.assertEqual(rm.masks["face"][0], 1)         # (0, 0) is the top-left texel
        self.assertEqual(rm.masks["face"][7 * 8 + 7], 0)  # bottom-right is empty

        def covered(m):
            return sum(1 for i in range(m.w * m.h) if any(m.masks[r][i] for r in regions.REGIONS))

        rm = regions.rasterize(uv, [0, 2, 1, 1, 2, 3, 0, 2, 3, 0, 3, 1], ["face", "face", "legs", "legs"], 8, 8)
        self.assertEqual(covered(rm), 64)
        self.assertEqual(sum(rm.overlap), 64)            # face and legs both cover the whole square
        # wrapped UVs (1..2) land on the same texels as 0..1
        rm2 = regions.rasterize([(u + 1, v + 1) for u, v in uv], [0, 2, 1], ["hair"], 8, 8)
        self.assertEqual(rm2.masks["hair"], regions.rasterize(uv, [0, 2, 1], ["hair"], 8, 8).masks["hair"])

    def test_head_box_json(self):
        uv = [(0.5, 0.0), (1.0, 0.0), (0.5, 0.25), (1.0, 0.25), (0.0, 0.5), (1.0, 0.5), (0.0, 1.0), (1.0, 1.0)]
        idx = [0, 2, 1, 1, 2, 3, 4, 6, 5, 5, 6, 7]
        rm = regions.rasterize(uv, idx, ["face", "hair", "torso", "torso"], 16, 16)
        st = regions.region_stats(rm)
        head = regions.head_box(st, rm)
        self.assertEqual(head["bbox"], [8, 0, 16, 4])          # x0, y0 inclusive; x1, y1 exclusive
        self.assertEqual(head["texels"], 32)
        self.assertAlmostEqual(head["fraction"], 32 / 256)
        self.assertEqual(st["torso"]["bbox"], [0, 8, 16, 16])
        self.assertFalse(head["shared_with_body"])
        self.assertIn("face_bbox", head)
        feat = regions.rasterize(uv, idx[:3], ["face"], 16, 16)
        self.assertEqual(regions.texture_record(1, 16, 16, rm, [], features=feat)["head"]["features_bbox"],
                         [8, 0, 15, 4])   # the face triangle alone: its hypotenuse cuts column 15
        rec = regions.texture_record(0xAB, 16, 16, rm, ["m1"], runtime_hash=0x1234)
        js = json.loads(json.dumps(rec))
        self.assertEqual((js["texture"], js["size"], js["runtime_hash"]), ("000000ab", [16, 16], "0000000000001234"))
        self.assertEqual(js["head"]["bbox"], [8, 0, 16, 4])
        self.assertTrue(js["head"]["small"])                   # 4 texels tall
        self.assertEqual(js["pack_name"], "0000000000001234.png")
        far = regions.rasterize(uv + [(0.0, 0.5), (0.2, 0.5), (0.0, 0.7)], idx[:3] + [8, 10, 9], ["face", "face"], 16, 16)
        self.assertEqual(regions.texture_record(1, 16, 16, rm, [], features=far)["head"]["features_bbox"],
                         [8, 0, 15, 4])   # a facial piece outside the head island is ignored
        # a separate one-texel head piece doesn't stretch the main box, only bbox_all
        uv2 = uv + [(0.0, 0.0), (0.1, 0.0), (0.0, 0.1)]
        rm2 = regions.rasterize(uv2, idx + [8, 10, 9], ["face", "hair", "torso", "torso", "face"], 16, 16)
        h2 = regions.head_box(regions.region_stats(rm2), rm2)
        self.assertEqual((h2["bbox"], h2["bbox_all"], h2["islands"]), ([8, 0, 16, 4], [0, 0, 16, 4], 2))
        # the same head texels also painted by the torso -> shared
        rm = regions.rasterize(uv, idx + [0, 2, 1], ["face", "hair", "torso", "torso", "torso"], 16, 16)
        self.assertTrue(regions.head_box(regions.region_stats(rm), rm)["shared_with_body"])

    def test_overlay_and_render_pngs(self):
        rm = regions.rasterize([(0, 0), (1, 0), (0, 1)], [0, 2, 1], ["face"], 8, 8)
        rgba = bytearray([200, 100, 50, 255] * 64)
        png = regions.overlay_png(rgba, rm, regions.head_box(regions.region_stats(rm), rm))
        w, h = png_size(png)
        self.assertEqual(w, max(8, regions.LEGEND_MIN_WIDTH))
        self.assertGreater(h, 8)                                # legend strip below the texture
        sk = SkinTest()
        c = skin.parse_character(char_payload(sk.verts(), [(0, 1, 2)], sk.ARM))
        view = render.front_view(c, 24, 32)
        self.assertGreater(sum(1 for p in view.pixels if p), 0)
        self.assertEqual(png_size(render.shade(view, rgba, 8, 8)), (24, 32))
        self.assertEqual(png_size(render.thumbnail(rgba, 8, 8, 4)), (4, 4))


class RuntimeHashTest(unittest.TestCase):
    def test_swizzled_and_dxt_hash(self):
        blk = struct.pack("<HHI", 0xF800, 0x001F, 0x12345678)
        fmt = tex_fmt(0x0C, 2, 2, levels=3)
        payload = tex_payload(fmt, blk + b"\x55" * 16)       # level 0 + other levels: only level 0 counts
        want = fnv64(blk, fnv64(struct.pack("<4I", 0x0C, 4, 4, 0)))
        self.assertEqual(xtex.runtime_hash(payload), want)
        self.assertEqual(xtex.runtime_hash(tex_payload(fmt, blk + b"\x66" * 16)), want)

    def test_linear_hash_skips_pitch_padding(self):
        rows = [bytes([1, 2, 3, 4]) + b"\xaa" * 60, bytes([5, 6, 7, 8]) + b"\xbb" * 60]   # 2x2 R5G6B5, pitch 64
        body = b"".join(rows)
        head = bytearray(0x80)
        struct.pack_into("<4I", head, 0, 0, 0x6F, 1, len(body))
        size = (2 - 1) | (2 - 1) << 12 | (64 // 64 - 1) << 24
        payload = bytes(head) + body + struct.pack("<5I", 0x00040001, 0, 0, tex_fmt(0x11, 0, 0), size) + b"\xee" * 12
        want = fnv64(bytes([5, 6, 7, 8]), fnv64(bytes([1, 2, 3, 4]), fnv64(struct.pack("<4I", 0x11, 2, 2, 0))))
        self.assertEqual(xtex.runtime_hash(payload), want)


class SkinGroupTest(unittest.TestCase):
    def test_group_label_from_animation_names(self):
        names = ["hurr_de_combat_walk", "hurr_tandem_victim_end", "gen_hit_react_low", "combo1a_x", "var_tired"]
        lab = skins.group_label(names)
        self.assertEqual(lab["prefixes"][0], "hurr")
        self.assertNotIn("gen", lab["prefixes"])
        self.assertEqual(lab["gang_hint"], "Hurricanes")
        self.assertIsNone(skins.group_label(["gen_a", "combo2a_b"])["gang_hint"])
        lab = skins.group_label(["player_run", "player_walk", "cop_arrest"])   # the player can be arrested
        self.assertEqual((lab["gang_hint"], lab["role_hint"]), (None, "uses player moves"))

    def test_level_packs(self):
        self.assertEqual(skins.level_packs(["Paks.wad0/paks/l11_c7.pak", "Main.wad0/_unnamed/x.bin",
                                            "Paks.wad1/paks/l11_c7.pak", "Paks.wad0/paks/l20_c4.pak"]),
                         ["l11_c7", "l20_c4"])


class BindingsAndExportTest(unittest.TestCase):
    def table(self, recs):
        body = struct.pack("<4I", len(recs), 0, 0, 0)
        for r in recs:
            body += struct.pack("<9I", *r)
        return body + b"\x00" * (-len(body) % 16)

    def test_binding_table(self):
        recs = bindings.parse_binding_chunk(self.table([(1, 0, 0xA, 0xB, 0, 0x20, 0x20, 0x40, 0),
                                                        (2, 1, 0xA, 0xC, 0xD, 0x20, 0x20, 0x40, 0x40)]))
        self.assertEqual(bindings.textures_by_model(recs), {0xA: [(0xB, 0), (0xC, 0xD)]})
        self.assertIsNone(bindings.parse_binding_chunk(struct.pack("<4I", 5, 0, 0, 0)))

    def test_export_end_to_end(self):
        blk = struct.pack("<HHI", 0x001F, 0xF800, 0xFFFFFFFF)   # 3-colour DXT1, all transparent
        with tempfile.TemporaryDirectory() as d:
            wad, out = os.path.join(d, "wad"), os.path.join(d, "out")
            os.makedirs(wad)
            with open(os.path.join(wad, "p.pak"), "wb") as f:
                f.write(pack([item(0xA, [(0x47, prop_payload(TRI, [(0, 1, 2)]))]),
                               item(0xB, [(0x2A, tex_payload(tex_fmt(0x0C, 2, 2), blk))]),
                               item(0xE, [(0x47, prop_payload(TRI, [(0, 2, 1)]))]),
                               item(0xF, [(0x47, prop_payload(TRI, [(0, 1, 2)])[:0x80])])]))
            with open(os.path.join(wad, "x.glr"), "wb") as f:
                f.write(item(0x99, [(0x31, b"\x00" * 16),
                                    (0x46, self.table([(1, 0, 0xA, 0xB, 0, 0x20, 0x20, 0x40, 0)]))]))
            summary, entries = cli.export(wad, out, log=lambda *a: None)
            self.assertEqual((summary["total"], summary["textured"], summary["untextured"], summary["failed"]),
                             (3, 1, 1, 1))
            with open(os.path.join(out, "props", "index.json")) as f:
                index = json.load(f)
            by = {e["hash"]: e for e in index["props"]}
            self.assertEqual(by["0000000a"]["base_color"]["alpha_mode"], "MASK")
            self.assertEqual(by["0000000e"]["reason"], "no binding record in the glr 0x46 table")
            self.assertEqual(by["0000000f"]["status"], "failed")
            with open(os.path.join(out, "props", "0000000a.glb"), "rb") as f:
                info = gltf.check_glb(f.read())
            self.assertEqual((info["images"], info["alphaMode"]), (1, "MASK"))
            self.assertTrue(os.path.exists(os.path.join(out, "textures", "0000000b.png")))

    def test_export_characters_end_to_end(self):
        blk = struct.pack("<HHI", 0xF800, 0x001F, 0)   # opaque DXT1
        sk = SkinTest()
        payload = char_payload(sk.verts(), [(0, 1, 2)], sk.ARM)
        lengths = {3: 0.5, 4: 1.5, 28: 1.0, 31: 1.0}   # bone lengths of the synthetic rig (others at origin)
        pose = b"".join(struct.pack("<4f", 0, 0, lengths.get(j, 0.0), 1) for j in range(34))
        skins = struct.pack("<4I", 2, 0, 0, 0)
        skins += struct.pack("<8I", 0x77, 1, 0xC0, 0xD0, 0, 0x40, 0x40, 0x20)   # other skin, missing texture
        skins += struct.pack("<8I", 0xC1, 1, 0xC0, 0xB0, 0, 0x40, 0x40, 0x20)   # exact chunk id
        with tempfile.TemporaryDirectory() as d:
            wad, out = os.path.join(d, "wad"), os.path.join(d, "out")
            os.makedirs(os.path.join(wad, "paks"))
            with open(os.path.join(wad, "paks", "l99gang.pak"), "wb") as f:
                f.write(pack([item(0xB0, [(0x2A, tex_payload(tex_fmt(0x0C, 2, 2), blk))])]))
            # the character item: a 0x47 chunk (hash 0xC1) and its 0x28 pose, under item hash 0xC0
            body = (struct.pack("<IIII", 0x47, len(payload), 0, 0xC1) + payload
                    + struct.pack("<IIII", 0x28, len(pose), 0, 0xC2) + pose)
            char_item = struct.pack("<IIII", 2, len(payload) + len(pose), 0, 0xC0) + body
            with open(os.path.join(wad, "paks", "l98crew.pak"), "wb") as f:
                f.write(pack([char_item]))
            with open(os.path.join(wad, "x.glr"), "wb") as f:
                f.write(item(0x99, [(0x31, b"\x00" * 16), (0x44, skins)]))
            summary, entries = cli.export_characters(wad, out, log=lambda *a: None)
            self.assertEqual((summary["total"], summary["textured"], summary["failed"]), (1, 1, 0), entries)
            e = entries[0]
            self.assertEqual((e["name"], e["vertices"], e["triangles"]), ("l98crew_000000c1", 3, 1))
            self.assertEqual(e["base_color"]["hash"], "000000b0")
            self.assertEqual(e["base_color"]["binding"], "chunk id")
            self.assertEqual(e["skins"], ["000000b0", "000000d0"])
            self.assertEqual(e["joints_used"], ["bip_sw_pelvis", "bip_sw_spine"])
            self.assertLess(e["rest_pose_bone_length_residual"], 1e-5)
            # what the Blender add-on / mesh_pack from-gltf need to go back into the game
            tex = tex_payload(tex_fmt(0x0C, 2, 2), blk)
            mine = {"wmesh_hash": "%016x" % skin.mesh_hash(payload), "wmesh_slots": [0, 1],
                    "texture_pack_hash": "%016x" % xtex.runtime_hash(tex)}
            self.assertEqual({k: e[k] for k in mine}, mine)
            with open(os.path.join(out, "characters", "l98crew_000000c1.glb"), "rb") as f:
                glb = f.read()
            info = gltf.check_glb(glb)
            extras = gltf.read_glb(glb)[0]["nodes"][0]["extras"]
            self.assertEqual(extras, dict(mine, hash="000000c1", source="paks/l98crew.pak"))
            self.assertEqual((info["joints"], info["images"]), (34, 1))
            with open(os.path.join(out, "characters", "index.json")) as f:
                self.assertEqual(json.load(f)["summary"]["skeleton"]["parents"][3], 1)

    def test_export_skins_end_to_end(self):
        blk = struct.pack("<HHI", 0xF800, 0x001F, 0)   # opaque DXT1
        blk2 = struct.pack("<HHI", 0x07E0, 0x001F, 0)
        sk = SkinTest()
        payload = char_payload(sk.verts(), [(0, 1, 2)], sk.ARM)
        skins_t = struct.pack("<4I", 3, 0, 0, 0)
        skins_t += struct.pack("<8I", 0xC1, 0x5E, 0xC0, 0xB0, 0, 0x40, 0x40, 0x20)   # own skin
        skins_t += struct.pack("<8I", 0x77, 0x5E, 0xC0, 0xB1, 0, 0x40, 0x40, 0x20)   # alternative skin
        skins_t += struct.pack("<8I", 0x78, 0x5E, 0xC0, 0xD0, 0, 0x40, 0x40, 0x20)   # missing texture
        anim = b"hurr_walk\x00anm.b\x00"
        with tempfile.TemporaryDirectory() as d:
            wad, out = os.path.join(d, "wad"), os.path.join(d, "out")
            os.makedirs(os.path.join(wad, "paks"))
            with open(os.path.join(wad, "paks", "l97tex.pak"), "wb") as f:
                f.write(pack([item(0xB0, [(0x2A, tex_payload(tex_fmt(0x0C, 2, 2), blk))]),
                              item(0xB1, [(0x2A, tex_payload(tex_fmt(0x0C, 2, 2), blk2))])]))
            body = struct.pack("<IIII", 0x47, len(payload), 0, 0xC1) + payload
            with open(os.path.join(wad, "paks", "l98crew.pak"), "wb") as f:
                f.write(pack([struct.pack("<IIII", 1, len(payload), 0, 0xC0) + body]))
            with open(os.path.join(wad, "x.glr"), "wb") as f:
                f.write(item(0x99, [(0x31, b"\x00" * 16), (0x44, skins_t)]))
            with open(os.path.join(wad, "grp.bin"), "wb") as f:
                f.write(item(0x5E, [(0x02, anim), (0x02, b"hurr_run\x00anm.b\x00")]))
            summary, entries = cli.export_characters(wad, out, skins=True, log=lambda *a: None)
            self.assertEqual(summary["variants"], 2)
            self.assertEqual(summary["skins"]["region_maps"], 2)
            with open(os.path.join(out, "characters", "l98crew_000000c1.glb"), "rb") as f:
                self.assertEqual(gltf.check_glb(f.read())["variants"], 2)
            with open(os.path.join(out, "skins", "index.json")) as f:
                idx = json.load(f)
            m = idx["models"][0]
            self.assertEqual([s["texture"] for s in m["skins"]], ["000000b0", "000000b1"])
            self.assertEqual(m["skins"][1]["group"]["gang_hint"], "Hurricanes")
            self.assertEqual(m["skins"][1]["level_packs"], ["l97tex"])
            self.assertEqual(m["missing_textures"], ["000000d0"])
            reg = m["skins"][0]["regions"]
            with open(os.path.join(out, reg)) as f:
                rec = json.load(f)
            self.assertEqual(rec["size"], [4, 4])
            self.assertEqual(rec["pack_name"], "%016x.png" % xtex.runtime_hash(tex_payload(tex_fmt(0x0C, 2, 2), blk)))
            for rel in (m["skins"][0]["overlay"], m["skins"][0]["render"], m["skins"][1]["thumbnail"]):
                self.assertTrue(os.path.exists(os.path.join(out, rel)), rel)
            with open(os.path.join(out, "skins", "index.html")) as f:
                html = f.read()
            self.assertIn("l98crew_000000c1", html)
            self.assertIn("000000b1", html)


if __name__ == "__main__":
    unittest.main()
