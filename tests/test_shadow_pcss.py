"""Runs the game-independent --shadow-pcss test (runtime/build/shadow_pcss_test).

The test binary is tests/shadow_pcss_test.c linked with src/shadow_pcss.c: the option parsing
(--shadow-pcss, --no-shadow-pcss, --shadow-pcss=F, --shadow-pcss-size 0.25-4, rejected values leave
the setting unchanged), the penumbra estimate the world shadow's shader shares and the shader's tap
bounds (the #defines of geom.frag equal the header's). It needs no game data; the renderer side is
covered by renderer_test (test_shadow_pcss, test_shadow_pcss_lamp).
"""
import os
import subprocess
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RUNTIME = os.path.join(ROOT, "runtime")
TEST_BIN = os.path.join(RUNTIME, "build", "shadow_pcss_test")


class ShadowPcssTest(unittest.TestCase):
    def test_shadow_pcss(self):
        subprocess.run(["make", "-s", "-C", RUNTIME, "build/shadow_pcss_test"], check=True)
        res = subprocess.run([TEST_BIN], capture_output=True, text=True, timeout=60, cwd=RUNTIME)
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        failed = [line for line in res.stdout.splitlines() if line.startswith("FAIL")]
        self.assertEqual(failed, [])
        self.assertIn("ALL OK", res.stdout)

    def test_invalid_size_exits_2(self):
        xbrun = os.path.join(RUNTIME, "build", "xbrun")
        if not os.path.exists(xbrun):
            self.skipTest("runtime/build/xbrun not built")
        for bad in (["--shadow-pcss-size", "0.1"], ["--shadow-pcss-size", "x"], ["--shadow-pcss-size"], ["--shadow-pcss=9"]):
            res = subprocess.run([xbrun, "default.xbe", "disc", *bad], capture_output=True, text=True, timeout=30)
            self.assertEqual(res.returncode, 2, (bad, res.stdout, res.stderr))
            self.assertIn("--shadow-pcss", res.stderr)


if __name__ == "__main__":
    unittest.main()
