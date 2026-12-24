"""Game-independent tests of tools/char_remaster's hair data (hair.py, the <hash>_h companion of
packing.py, the batch planner of batch.py and the mouth-island rule of materials.py). Every image and
mesh is synthetic. Skipped when numpy is missing (the relief venv has it, see tools/README.md).
"""
import json
import os
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
try:
    import numpy as np
except ImportError:   # numpy missing
    np = None
if np is not None:
    from char_remaster import batch, hair, materials, packing  # noqa: E402


@unittest.skipIf(np is None, "numpy missing")
class Components(unittest.TestCase):
    def test_labels_4_connected_blobs(self):
        m = np.zeros((10, 12), dtype=bool)
        m[1:3, 1:4] = True          # blob A
        m[6:9, 6:11] = True         # blob B
        m[3, 3] = True              # touches A from below: same blob
        m[4, 4] = True              # only diagonal to (3, 3): its own blob
        lab, n = hair.components(m)
        self.assertEqual(n, 3)
        self.assertTrue((lab[~m] == -1).all())
        self.assertEqual(lab[1, 1], lab[3, 3])
        self.assertNotEqual(lab[1, 1], lab[7, 7])
        self.assertNotEqual(lab[4, 4], lab[3, 3])
        self.assertEqual(sorted(np.unique(lab[m]).tolist()), [0, 1, 2])


@unittest.skipIf(np is None, "numpy missing")
class Prune(unittest.TestCase):
    def setUp(self):
        self.h, self.w = 40, 40
        self.anchor = np.zeros((self.h, self.w), dtype=bool)
        self.anchor[0, :] = True    # e.g. the island border at the hairline

    def test_small_isolated_blob_dropped_anchored_and_large_kept(self):
        m = np.zeros((self.h, self.w), dtype=bool)
        m[0:4, 5:15] = True         # hairline touching the anchor
        m[20:22, 20:22] = True      # a cheek patch / nostril rim: small, alone
        m[25:39, 2:16] = True       # large, alone (the back of the head)
        out = hair.prune_components(m, self.anchor, min_area=50)
        self.assertTrue(out[1, 6])
        self.assertFalse(out[20, 20])
        self.assertTrue(out[30, 5])

    def test_anchored_specks_need_min_touching(self):
        m = np.zeros((self.h, self.w), dtype=bool)
        m[0:2, 30:32] = True        # a speck on the anchor
        m[0:4, 5:15] = True
        out = hair.prune_components(m, self.anchor, min_area=50, min_touching=10)
        self.assertFalse(out[0, 30])
        self.assertTrue(out[1, 6])

    def test_fill_holes_closes_enclosed_small_gaps_only(self):
        m = np.zeros((20, 20), dtype=bool)
        m[2:18, 2:18] = True
        m[8:10, 8:10] = False       # small enclosed hole: filled
        m[4:16, 12:14] = False      # long gap reaching... still enclosed but large
        m[2:18, 17] = False
        out = hair.fill_holes(m, np.zeros((20, 20), np.int32), max_area=8)
        self.assertTrue(out[8, 8])
        self.assertFalse(out[10, 12])
        self.assertFalse(out[0, 0])     # the outside is never a hole

    def test_vivid_and_smooth_components_are_not_hair(self):
        m = np.zeros((self.h, self.w), dtype=bool)
        m[0:10, 0:12] = True        # blue cap, anchored
        m[0:10, 20:32] = True       # brown hair, anchored
        m[20:30, 20:32] = True      # brown but perfectly smooth (a painted helmet)
        rgb = np.zeros((self.h, self.w, 3), dtype=np.float32)
        rgb[0:10, 0:12] = (0.1, 0.2, 0.7)
        rng = np.random.default_rng(1)
        rgb[0:10, 20:32] = np.array([0.35, 0.22, 0.12]) * (1 + 0.3 * rng.standard_normal((10, 12, 1)))
        rgb[20:30, 20:32] = (0.35, 0.22, 0.12)
        texture = hair.texture_energy(materials.luma(rgb), np.where(m, 0, -1).astype(np.int32), 1)
        anchor = self.anchor.copy()
        anchor[20, :] = True
        out = hair.prune_components(m, anchor, min_area=10, rgb=rgb, texture=texture)
        self.assertFalse(out[5, 5])     # vivid blue: headwear
        self.assertTrue(out[5, 25])     # textured brown: hair
        self.assertFalse(out[25, 25])   # smooth: headwear

    def test_grey_cloth_with_little_detail_is_headwear(self):
        m = np.zeros((self.h, self.w), dtype=bool)
        m[0:10, 0:12] = True        # grey cap cloth: neutral, faint weave
        m[0:10, 20:32] = True       # black-brown hair: a little tint, clear strands
        rng = np.random.default_rng(4)
        rgb = np.zeros((self.h, self.w, 3), dtype=np.float32)
        rgb[0:10, 0:12] = 0.22 * (1 + 0.04 * rng.standard_normal((10, 12, 1)))
        rgb[0:10, 20:32] = np.array([0.12, 0.09, 0.07]) * (1 + 0.3 * rng.standard_normal((10, 12, 1)))
        texture = hair.texture_energy(materials.luma(rgb), np.where(m, 0, -1).astype(np.int32), 1)
        out = hair.prune_components(m, self.anchor, min_area=10, rgb=rgb, texture=texture)
        self.assertFalse(out[5, 5])
        self.assertTrue(out[5, 25])


@unittest.skipIf(np is None, "numpy missing")
class UvDirection(unittest.TestCase):
    def test_world_down_maps_to_image_down_on_a_plain_wall(self):
        # texel x -> +X world, texel row y (down the image) -> -Z world
        jac = np.array([[[1.0, 0.0], [0.0, 0.0], [0.0, -1.0]]])   # N x 3 x 2: columns dP/dx, dP/dy
        v = hair.uv_direction(jac, np.array([[0.0, 0.0, -1.0]]))
        np.testing.assert_allclose(v[0], (0.0, 1.0), atol=1e-6)
        v = hair.uv_direction(jac, np.array([[1.0, 0.0, -1.0]]))
        np.testing.assert_allclose(v[0], (2 ** -0.5, 2 ** -0.5), atol=1e-6)

    def test_mirrored_island_flips_x_and_degenerate_is_zero(self):
        jac = np.array([[[-2.0, 0.0], [0.0, 0.0], [0.0, -2.0]], [[0.0, 0.0], [0.0, 0.0], [0.0, 0.0]]])
        v = hair.uv_direction(jac, np.array([[1.0, 0.0, 0.0], [1.0, 0.0, 0.0]]))
        np.testing.assert_allclose(v[0], (-1.0, 0.0), atol=1e-6)
        np.testing.assert_array_equal(v[1], (0.0, 0.0))

    def test_texel_jacobians_and_positions_of_one_triangle(self):
        # a triangle on the plane z = 0: u -> X, v -> Y (rows grow with Y)
        pos = [(0.0, 0.0, 0.0), (8.0, 0.0, 0.0), (0.0, 8.0, 0.0)]
        uv = [(0.0, 0.0), (1.0, 0.0), (0.0, 1.0)]
        tri = np.full((8, 8), -1, np.int32)
        tri[np.add.outer(np.arange(8), np.arange(8)) < 7] = 0
        jac = hair.triangle_jacobians(pos, uv, [0, 1, 2], 8, 8)
        np.testing.assert_allclose(jac[0], [[1, 0], [0, 1], [0, 0]], atol=1e-9)
        p = hair.texel_positions(pos, uv, [0, 1, 2], tri)
        np.testing.assert_allclose(p[2, 3], (3.5, 2.5, 0.0), atol=1e-6)
        self.assertTrue(np.isnan(p[7, 7]).all())


@unittest.skipIf(np is None, "numpy missing")
class GrowthDirections(unittest.TestCase):
    def test_scalp_strands_run_away_from_the_crown_in_the_tangent_plane(self):
        crown = np.array([0.0, 0.0, 1.0])
        p = np.array([[1.0, 0.0, 0.0]])            # the side of a unit head
        n = np.array([[1.0, 0.0, 0.0]])
        d = hair.scalp_direction(p, n, crown, droop=0.0)
        np.testing.assert_allclose(d[0], (0.0, 0.0, -1.0), atol=1e-6)   # down the side
        self.assertAlmostEqual(float(np.linalg.norm(d[0])), 1.0, places=6)

    def test_tangent_project_removes_the_normal_part(self):
        d = hair.tangent_project(np.array([[1.0, 0.0, 1.0]]), np.array([[0.0, 0.0, 1.0]]))
        np.testing.assert_allclose(d[0], (1.0, 0.0, 0.0), atol=1e-6)


@unittest.skipIf(np is None, "numpy missing")
class StructureTensor(unittest.TestCase):
    def test_stripes_give_their_direction_with_high_coherence(self):
        y, x = np.mgrid[0:64, 0:64].astype(np.float32)
        lum = 0.5 + 0.4 * np.sin(2 * np.pi * x / 6.0)       # vertical strands (vary across x)
        isl = np.zeros((64, 64), np.int32)
        ang, coh = hair.structure_orientation(lum, isl, 3)
        a = ang[20:44, 20:44]
        self.assertTrue((np.abs(np.cos(a)) < 0.1).all())     # along +-y
        self.assertGreater(float(coh[20:44, 20:44].min()), 0.9)

    def test_noise_has_low_coherence(self):
        rng = np.random.default_rng(0)
        lum = rng.random((64, 64)).astype(np.float32)
        _, coh = hair.structure_orientation(lum, np.zeros((64, 64), np.int32), 4)
        self.assertLess(float(np.median(coh[16:48, 16:48])), 0.4)

    def test_refine_follows_agreeing_texture_keeps_sign_and_ignores_crossing_texture(self):
        mesh = np.array([[[0.0, 1.0]], [[0.0, 1.0]]], dtype=np.float32)        # 2 x 1 x 2, downwards
        ang = np.array([[np.deg2rad(-80.0)], [0.0]], dtype=np.float32)         # near-vertical, horizontal
        coh = np.ones((2, 1), np.float32)
        f = hair.refine_flow(mesh, ang, coh, max_weight=0.8)
        self.assertGreater(f[0, 0, 1], 0.9)                 # still downwards (sign of the mesh)
        self.assertLess(f[0, 0, 0], -0.05)                  # pulled towards the texture's lean
        np.testing.assert_allclose(f[1, 0], (0.0, 1.0), atol=1e-6)   # 90 deg off: mesh only
        np.testing.assert_allclose(np.linalg.norm(f, axis=-1), 1.0, atol=1e-5)


@unittest.skipIf(np is None, "numpy missing")
class LengthAndStrands(unittest.TestCase):
    def test_length_tapers_at_the_hairline_but_not_at_island_borders(self):
        isl = np.full((20, 40), -1, np.int32)
        isl[:, 0:30] = 0
        m = np.zeros((20, 40), bool)
        m[:, 10:30] = True           # hair from column 10 to the island's right border (29)
        ln = hair.taper_length(m, isl, 6)
        self.assertEqual(ln[5, 5], 0.0)
        self.assertLess(ln[5, 10], 0.3)                     # at the hairline
        self.assertAlmostEqual(float(ln[5, 29]), 1.0)       # island border: hair goes on elsewhere
        self.assertAlmostEqual(float(ln[5, 20]), 1.0)

    def test_strand_noise_is_uniform_and_constant_along_strands(self):
        y, x = np.mgrid[0:128, 0:128].astype(np.float32)
        flow = np.zeros((128, 128, 2), np.float32)
        flow[..., 1] = 1.0           # strands run down the image
        m = np.ones((128, 128), bool)
        a = hair.strand_noise(x, y, flow, np.ones((128, 128), np.float32), m, seed=3)
        self.assertAlmostEqual(float(a.mean()), 0.5, delta=0.03)
        self.assertGreater(float(a.std()), 0.25)            # ~ uniform 0..1 (std 0.289)
        along = np.abs(np.diff(a, axis=0)).mean()
        across = np.abs(np.diff(a, axis=1)).mean()
        self.assertLess(along * 4, across)


@unittest.skipIf(np is None, "numpy missing")
class HairPacking(unittest.TestCase):
    def test_h_contract(self):
        flow = np.array([[[1.0, 0.0], [0.0, 1.0], [0.0, -1.0], [0.0, 0.0]]], np.float32)   # image axes
        length = np.array([[1.0, 0.5, 0.0, 0.0]], np.float32)
        strand = np.array([[0.0, 1.0, 0.5, 0.0]], np.float32)
        out = packing.pack_hair(flow, length, strand)
        self.assertEqual(out.dtype, np.uint8)
        np.testing.assert_array_equal(out[0, 0], (255, 128, 255, 0))   # right
        np.testing.assert_array_equal(out[0, 1], (128, 0, 128, 255))   # down the image: -Y (OpenGL)
        np.testing.assert_array_equal(out[0, 2], (128, 255, 0, 128))   # up the image: +Y
        np.testing.assert_array_equal(out[0, 3], (128, 128, 0, 0))     # no hair

    def test_unpack_inverts_pack(self):
        rng = np.random.default_rng(2)
        a = rng.uniform(0, 2 * np.pi, (8, 8))
        flow = np.stack([np.cos(a), np.sin(a)], -1).astype(np.float32)
        f, ln, st = packing.unpack_hair(packing.pack_hair(flow, np.full((8, 8), 0.75), np.full((8, 8), 0.25)))
        np.testing.assert_allclose(f, flow, atol=0.02)
        np.testing.assert_allclose(ln, 0.75, atol=0.003)
        np.testing.assert_allclose(st, 0.25, atol=0.003)


@unittest.skipIf(np is None, "numpy missing")
class MouthIsland(unittest.TestCase):
    def test_teeth_strip_is_mouth_but_white_hair_island_is_not(self):
        self.assertTrue(materials.mouth_island(mouthy=0.7, near_mouth=1.0, dark=False, bright_grey=0.0))
        # teeth strip skinned to the head joint, inside the mouth
        self.assertTrue(materials.mouth_island(mouthy=0.0, near_mouth=0.9, dark=True, bright_grey=0.2))
        # a small back-of-the-head island of dark hair with grey / white streaks
        self.assertFalse(materials.mouth_island(mouthy=0.0, near_mouth=0.0, dark=True, bright_grey=0.3))
        # a sideburn strip beside the face, a little of it near the mouth's height
        self.assertFalse(materials.mouth_island(mouthy=0.0, near_mouth=0.2, dark=True, bright_grey=0.3))


@unittest.skipIf(np is None, "numpy missing")
class BatchPlan(unittest.TestCase):
    def _models(self, root):
        os.makedirs(os.path.join(root, "skins"))
        os.makedirs(os.path.join(root, "characters"))
        idx = {"models": [
            {"name": "a", "glb": "characters/a.glb", "skins": [
                {"runtime_hash": "00000000000000aa", "pack_name": "00000000000000aa.png", "own_skin": False},
                {"runtime_hash": "00000000000000bb", "pack_name": "00000000000000bb.png", "own_skin": True}]},
            {"name": "b", "glb": "characters/b.glb", "skins": [
                {"runtime_hash": "00000000000000aa", "pack_name": "00000000000000aa.png", "own_skin": True},
                {"runtime_hash": "00000000000000cc", "pack_name": "00000000000000cc.png", "own_skin": True}]},
            {"name": "gone", "glb": "characters/gone.glb", "skins": [
                {"runtime_hash": "00000000000000dd", "pack_name": "00000000000000dd.png", "own_skin": True}]}]}
        with open(os.path.join(root, "skins", "index.json"), "w") as f:
            json.dump(idx, f)
        for n in ("a", "b"):
            open(os.path.join(root, "characters", n + ".glb"), "wb").close()

    def test_one_job_per_skin_hash_preferring_the_owner_model(self):
        with tempfile.TemporaryDirectory() as d:
            models, pack = os.path.join(d, "models"), os.path.join(d, "pack")
            self._models(models)
            os.makedirs(pack)
            for h in ("aa", "bb", "dd"):
                open(os.path.join(pack, "00000000000000%s.png" % h), "wb").close()
            jobs, missing = batch.plan(models, [pack])
            got = {j["hash"]: j["model"] for j in jobs}
            self.assertEqual(got, {"00000000000000aa": "b", "00000000000000bb": "a"})
            self.assertEqual(sorted(m["hash"] for m in missing), ["00000000000000cc", "00000000000000dd"])

    def test_up_to_date_outputs_are_skipped(self):
        with tempfile.TemporaryDirectory() as d:
            src = os.path.join(d, "in.png")
            open(src, "wb").close()
            outs = [os.path.join(d, "h_%s.png" % s) for s in "nsh"]
            self.assertFalse(batch.up_to_date(outs, [src]))
            for o in outs:
                open(o, "wb").close()
            os.utime(src, (1, 1))
            self.assertTrue(batch.up_to_date(outs, [src]))
            os.utime(src, None)
            os.utime(outs[0], (1, 1))
            self.assertFalse(batch.up_to_date(outs, [src]))

    def test_no_hair_needs_only_the_lighting_maps(self):
        import contextlib
        import io
        with tempfile.TemporaryDirectory() as d:
            models, pack, out = (os.path.join(d, n) for n in ("models", "pack", "out"))
            self._models(models)
            os.makedirs(pack)
            os.makedirs(out)
            open(os.path.join(pack, "00000000000000bb.png"), "wb").close()
            for suffix in "ns":
                open(os.path.join(out, "00000000000000bb_%s.png" % suffix), "wb").close()
            args = ["--models", models, "--pack", pack, "--pack-out", out, "--select", "00000000000000bb", "--dry-run",
                    "--keep-free-gb", "0"]
            said = {}
            for extra in ([], ["--no-hair"]):
                buf = io.StringIO()
                with contextlib.redirect_stdout(buf):
                    self.assertEqual(batch.main(args + extra), 0)
                said[bool(extra)] = buf.getvalue()
            self.assertIn("0 up to date, 1 to build", said[False])    # the _h is missing
            self.assertIn("1 up to date, 0 to build", said[True])

    def test_disk_guard(self):
        self.assertIsNone(batch.disk_check(free=100 << 30, jobs=10, per_skin=1 << 30, keep=30 << 30))
        msg = batch.disk_check(free=40 << 30, jobs=20, per_skin=1 << 30, keep=30 << 30)
        self.assertIn("30", msg)


if __name__ == "__main__":
    unittest.main()
