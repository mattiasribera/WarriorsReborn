#!/usr/bin/env python3
"""Tests for tools/check_public_tree.py: images are allowed only directly under docs/screenshots/.

Each test builds a small tree in a temporary directory (not a git checkout, so the guard walks it)
and runs the guard's check() on it. Run: python3 tests/test_check_public_tree.py
"""
import importlib.util
import os
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location("check_public_tree", os.path.join(HERE, "..", "tools", "check_public_tree.py"))
guard = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(guard)

KB = 1024


class ScreenshotExceptionTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = self.tmp.name

    def tearDown(self):
        self.tmp.cleanup()

    def put(self, rel, size=1 * KB, data=None):
        path = os.path.join(self.root, rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as f:
            f.write(data if data is not None else b"\x89PNG\0" + b"x" * (size - 5))

    def findings_for(self, rel):
        return [why for where, why in guard.check(self.root) if where.split(":")[0] == rel]

    def test_images_under_docs_screenshots_are_allowed(self):
        for name in ("launcher-home.png", "game-1.jpg", "game-2.jpeg", "game-3.webp", "UPPER.PNG"):
            self.put("docs/screenshots/" + name)
        self.assertEqual(guard.check(self.root), [])

    def test_image_at_the_size_cap_is_allowed(self):
        self.put("docs/screenshots/cap.png", size=800 * KB)
        self.assertEqual(self.findings_for("docs/screenshots/cap.png"), [])

    def test_oversized_screenshot_is_a_finding(self):
        self.put("docs/screenshots/big.jpg", size=800 * KB + 1)
        found = self.findings_for("docs/screenshots/big.jpg")
        self.assertEqual(len(found), 1)
        self.assertIn("800 KB", found[0])

    def test_images_elsewhere_stay_forbidden(self):
        for rel in ("shot.png", "docs/shot.jpg", "assets/screenshots/a.webp", "docs/screenshots/sub/a.png",
                    "launcher/docs/screenshots/a.png"):
            self.put(rel)
            self.assertEqual(self.findings_for(rel), ["forbidden file type '%s'" % os.path.splitext(rel)[1]], rel)

    def test_other_image_types_under_docs_screenshots_stay_forbidden(self):
        for name in ("a.gif", "a.bmp", "a.dds", "a.tga"):
            self.put("docs/screenshots/" + name)
            self.assertEqual(self.findings_for("docs/screenshots/" + name),
                             ["forbidden file type '%s'" % os.path.splitext(name)[1]], name)

    def test_other_forbidden_types_under_docs_screenshots_stay_forbidden(self):
        for name in ("a.mp4", "a.wad", "a.exe", "a.iso"):
            self.put("docs/screenshots/" + name)
            self.assertEqual(self.findings_for("docs/screenshots/" + name),
                             ["forbidden file type '%s'" % os.path.splitext(name)[1]], name)

    def test_private_markers_in_text_still_found(self):
        home = "/" + "home/someone"  # split so this file does not trip the guard itself
        self.put("docs/notes.md", data=("see %s/game\n" % home).encode())
        self.assertEqual(self.findings_for("docs/notes.md"), ["home path: " + home])

    def test_allowed_icon_still_allowed(self):
        self.put("assets/icon/wonder-wheel.ico")
        self.assertEqual(guard.check(self.root), [])


if __name__ == "__main__":
    unittest.main()
