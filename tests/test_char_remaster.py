"""Game-independent tests of tools/char_remaster (next-gen material maps for one character skin): the
island-aware image operations, the texel rasterizer (same coverage rule as tools/model_extract/regions.py)
and the channel packing of the <hash>_n / <hash>_s companions. Every image and mesh is synthetic.
Skipped when numpy is missing.
"""
import os
import sys
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
try:
    import numpy as np
except ImportError:   # numpy missing
    np = None
if np is not None:
    from char_remaster import imageops, packing, raster  # noqa: E402
    from model_extract import regions  # noqa: E402


def two_islands(h=32, w=48):
    """Island 0: columns 4..19, island 1: columns 24..43 (rows 4..27); -1 elsewhere (the gutter)."""
    isl = np.full((h, w), -1, dtype=np.int32)
    isl[4:28, 4:20] = 0
    isl[4:28, 24:44] = 1
    return isl


@unittest.skipIf(np is None, "numpy missing")
class DilateIslands(unittest.TestCase):
    def test_gutter_takes_the_nearest_island_and_islands_are_untouched(self):
        isl = two_islands()
        img = np.zeros(isl.shape + (3,), dtype=np.float32)
        img[isl == 0] = (1.0, 0.0, 0.0)
        img[isl == 1] = (0.0, 0.0, 1.0)
        out = imageops.dilate_islands(img, isl, 8)
        np.testing.assert_array_equal(out[isl == 0], img[isl == 0])
        np.testing.assert_array_equal(out[isl == 1], img[isl == 1])
        # gutter next to each island copies that island (never a mix of the two)
        np.testing.assert_array_equal(out[10, 21], (1.0, 0.0, 0.0))
        np.testing.assert_array_equal(out[10, 23], (0.0, 0.0, 1.0))
        np.testing.assert_array_equal(out[2, 10], (1.0, 0.0, 0.0))
        np.testing.assert_array_equal(out[30, 30], (0.0, 0.0, 1.0))
        mixed = (out[..., 0] > 0) & (out[..., 2] > 0)
        self.assertFalse(mixed.any())

    def test_texels_beyond_the_reach_keep_the_fill_value(self):
        isl = np.full((16, 16), -1, dtype=np.int32)
        isl[0:2, 0:2] = 0
        img = np.ones((16, 16), dtype=np.float32)
        out = imageops.dilate_islands(img, isl, 2, fill=0.5)
        self.assertEqual(out[3, 3], 1.0)
        self.assertEqual(out[15, 15], 0.5)


@unittest.skipIf(np is None, "numpy missing")
class HighPass(unittest.TestCase):
    def test_flat_island_on_dark_background_has_no_edge_bulge(self):
        isl = two_islands()
        lum = np.where(isl >= 0, 0.8, 0.0).astype(np.float32)   # bright islands, black gutter
        lum[isl == 1] = 0.3
        hp = imageops.high_pass(lum, isl, 4)
        self.assertLess(float(np.abs(hp).max()), 1e-4)   # a naive blur would dip at every island edge

    def test_local_detail_is_kept_and_does_not_cross_islands(self):
        isl = two_islands()
        lum = np.where(isl >= 0, 0.5, 0.0).astype(np.float32)
        lum[15, 18] = 1.0   # a bright speck at island 0's right edge
        hp = imageops.high_pass(lum, isl, 4)
        self.assertGreater(hp[15, 18], 0.3)
        self.assertLess(float(np.abs(hp[isl == 1]).max()), 1e-4)
        self.assertTrue((hp[isl < 0] == 0).all())


@unittest.skipIf(np is None, "numpy missing")
class BorderDistance(unittest.TestCase):
    def test_rings_from_the_island_border_capped(self):
        isl = np.full((12, 20), -1, dtype=np.int32)
        isl[1:11, 1:10] = 0
        isl[1:11, 10:19] = 1   # touches island 0: their shared edge is a border too
        d = imageops.border_distance(isl, 3)
        self.assertEqual(d[0, 0], 0)
        self.assertEqual(d[1, 5], 1)
        self.assertEqual(d[2, 5], 2)
        self.assertEqual(d[5, 5], 3)    # capped
        self.assertEqual(d[5, 9], 1)    # next to island 1
        self.assertEqual(d[5, 10], 1)
        self.assertEqual(d[5, 8], 2)


@unittest.skipIf(np is None, "numpy missing")
class HeightToNormal(unittest.TestCase):
    def test_constant_height_per_island_is_flat_even_at_borders(self):
        isl = two_islands()
        hgt = np.where(isl == 0, 5.0, np.where(isl == 1, -3.0, 0.0)).astype(np.float32)
        n = imageops.height_to_normal(hgt, isl, 1.0)
        np.testing.assert_allclose(n[isl >= 0], np.tile([0.0, 0.0, 1.0], ((isl >= 0).sum(), 1)), atol=1e-6)

    def test_opengl_convention(self):
        isl = np.zeros((16, 16), dtype=np.int32)
        ramp = np.tile(np.arange(16, dtype=np.float32), (16, 1))   # rises to the right
        n = imageops.height_to_normal(ramp, isl, 1.0)
        self.assertLess(n[8, 8, 0], 0)   # tilts left, away from the rise
        up = np.tile(np.arange(16, dtype=np.float32)[::-1, None], (1, 16))   # rises up the image
        n = imageops.height_to_normal(up, isl, 1.0)
        self.assertLess(n[8, 8, 1], 0)   # +Y is up the image (OpenGL): the normal tilts down


@unittest.skipIf(np is None, "numpy missing")
class Packing(unittest.TestCase):
    def test_flat_normal_packs_to_128_128_255(self):
        n = np.zeros((4, 4, 3), dtype=np.float32)
        n[..., 2] = 1.0
        out = packing.pack_normal(n)
        self.assertEqual(out.dtype, np.uint8)
        self.assertEqual(out.shape, (4, 4, 4))
        np.testing.assert_array_equal(out[0, 0], (128, 128, 255, 255))

    def test_pbr_contract(self):
        rough = np.array([[0.0, 0.5, 1.0]], dtype=np.float32)
        f0 = np.array([[1.0, 0.5, 0.0]], dtype=np.float32)
        mat = np.array([[0, 1, 8]], dtype=np.uint8)
        aniso = np.array([[0.0, 0.0, 1.0]], dtype=np.float32)
        out = packing.pack_spec(rough, f0, mat, aniso, contract="pbr")
        np.testing.assert_array_equal(out[0, :, 0], (0, 128, 255))   # R roughness
        np.testing.assert_array_equal(out[0, :, 1], (255, 128, 0))   # G specular (F0) scale
        np.testing.assert_array_equal(out[0, :, 2], (0, 16, 128))    # B material id x 16
        np.testing.assert_array_equal(out[0, :, 3], (0, 0, 255))     # A hair anisotropy

    def test_legacy_contract_is_the_current_runtime_reading(self):
        rough = np.array([[0.0, 1.0]], dtype=np.float32)
        f0 = np.array([[1.0, 1.0]], dtype=np.float32)
        mat = np.array([[1, 1]], dtype=np.uint8)
        out = packing.pack_spec(rough, f0, mat, np.zeros((1, 2), np.float32), contract="legacy")
        self.assertGreater(out[0, 0, 0], out[0, 1, 0])        # R intensity: smooth shines more
        np.testing.assert_array_equal(out[0, :, 1], (255, 0))   # G gloss = 1 - roughness

    def test_unknown_contract_is_refused(self):
        with self.assertRaises(ValueError):
            packing.pack_spec(np.zeros((1, 1)), np.zeros((1, 1)), np.zeros((1, 1), np.uint8), np.zeros((1, 1)), "x")


@unittest.skipIf(np is None, "numpy missing")
class Raster(unittest.TestCase):
    UV = [(0.1, 0.1), (0.6, 0.1), (0.1, 0.7), (0.7, 0.2), (0.95, 0.2), (0.95, 0.9)]
    IDX = [0, 1, 2, 3, 4, 5]

    def test_same_coverage_as_regions_rasterize(self):
        tri = raster.triangle_map(self.UV, self.IDX, 37, 29)
        rm = regions.rasterize(self.UV, self.IDX, ["face", "legs"], 37, 29)
        face = np.frombuffer(bytes(rm.masks["face"]), np.uint8).reshape(29, 37)
        legs = np.frombuffer(bytes(rm.masks["legs"]), np.uint8).reshape(29, 37)
        np.testing.assert_array_equal(tri == 0, face == 1)
        np.testing.assert_array_equal(tri == 1, legs == 1)

    def test_uv_islands_split_unconnected_triangles(self):
        uv = self.UV + [(0.6, 0.7)]
        idx = self.IDX + [1, 2, 6]   # shares an edge with triangle 0
        self.assertEqual(raster.uv_islands(uv, idx), [0, 1, 0])


if __name__ == "__main__":
    unittest.main()


class StubLayout:
    """The parts of materials.Layout that classify reads, for a 64 x 64 atlas of one island: face rows
    0-19, torso 20-39, legs 40-63."""

    def __init__(self):
        self.w = self.h = 64
        self.isl = np.zeros((64, 64), dtype=np.int32)
        self.facial = np.zeros((64, 64), dtype=bool)
        rows = np.arange(64)[:, None] * np.ones((1, 64), dtype=np.int32)
        self.names = ["face", "hair", "torso", "legs", "arms", "hands"]
        self.regions = {"face": rows < 20, "hair": rows < 0, "torso": (rows >= 20) & (rows < 40),
                        "legs": rows >= 40, "arms": rows < 0, "hands": rows < 0}

    def region_mask(self, name):
        return self.regions[name]

    def joint_mask(self, names):
        return np.zeros((64, 64), dtype=bool)

    def features_box(self):
        return None

    def near_mouth(self):
        return np.zeros((64, 64), dtype=bool)


def legs_albedo(legs_rgb, bare_rows=0):
    """Skin-coloured head and torso, legs of one colour; the first `bare_rows` leg rows are bare skin."""
    skin = (0.78, 0.55, 0.42)
    a = np.empty((64, 64, 3), dtype=np.float32)
    a[:40] = skin
    a[40:] = legs_rgb
    a[40:40 + bare_rows] = skin
    return a


@unittest.skipIf(np is None, "numpy missing")
class LegsMaterial(unittest.TestCase):
    def setUp(self):
        from char_remaster import materials
        self.materials, self.ID = materials, packing.MATERIAL_ID

    def legs(self, albedo, **kw):
        m = self.materials.classify(StubLayout(), albedo, **kw)
        return m[44:56, 8:56]    # leg rows clear of the 3 x 3 blur at the borders

    def test_trousers_are_denim_by_default_and_the_option_forces_another_material(self):
        albedo = legs_albedo((0.15, 0.25, 0.55))
        self.assertEqual(list(np.unique(self.legs(albedo))), [self.ID["denim"]])
        self.assertEqual(list(np.unique(self.legs(albedo, legs="cotton"))), [self.ID["cotton"]])

    def test_bare_legs_stay_skin_whatever_the_trousers_material(self):
        albedo = legs_albedo((0.15, 0.25, 0.55), bare_rows=14)   # rows 40-53 bare; dark boots below
        albedo[58:] = (0.05, 0.05, 0.05)
        m = self.materials.classify(StubLayout(), albedo, legs="cotton")
        self.assertTrue((m[44:51, 8:56] == self.ID["skin"]).all())
        self.assertTrue((m[60:62, 8:56] == self.ID["leather"]).all())

    def test_a_few_tan_texels_among_trousers_are_not_bare_legs(self):
        albedo = legs_albedo((0.15, 0.25, 0.55))
        albedo[48:50, 30:32] = (0.78, 0.55, 0.42)    # a skin-coloured speck
        m = self.materials.classify(StubLayout(), albedo)
        self.assertTrue((m[44:56, 8:56] == self.ID["denim"]).all())
