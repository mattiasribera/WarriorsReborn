"""Tests for tools/package_release.py (release zip, SHA256SUMS.txt and release notes).

Everything runs on a synthetic tree in a temporary folder: fake PE files stand in for the built
programs and short texts for the license files. No build and no game data are needed.
"""
import hashlib
import os
import subprocess
import sys
import tempfile
import unittest
import zipfile

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))

import package_release as pr  # noqa: E402

CHANGELOG = """# Changelog

## Unreleased

- Something not released yet.

## v1.2.3 (beta) - 2026-11-02

New **picture** options and `--flag` support.

### Display

- See [docs/ARGUMENTS.md](docs/ARGUMENTS.md) and [README.md](README.md#known-issues).
- Upstream: [SDL](https://www.libsdl.org/).

## v1.2.2 (beta) - 2026-11-01

Older text.
"""

FAKE_PE = b"MZ" + b"\0" * 62


def fake_pe(machine, tag):
    """A PE header with its machine field (0x14c x86, 0x8664 x64), then tag."""
    head = bytearray(b"MZ" + b"\0" * 62)
    head[0x3C:0x40] = (64).to_bytes(4, "little")
    return bytes(head) + b"PE\0\0" + machine.to_bytes(2, "little") + b"\0" * 18 + tag


def write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data if isinstance(data, bytes) else data.encode())


def make_tree(base, version="1.2.3"):
    """A minimal repository, SDL2 devel folder, zig lib folder and Vulkan-Headers folder."""
    repo = os.path.join(base, "repo")
    for mk in ("runtime/Makefile", "launcher/Makefile"):
        write(os.path.join(repo, mk), "X = 1\nRELEASE_VERSION = %s\nY = 2\n" % version)
    write(os.path.join(repo, "CHANGELOG.md"), CHANGELOG)
    write(os.path.join(repo, "LICENSE"), "GPL text\n")
    write(os.path.join(repo, "docs/ARGUMENTS.md"), "# Arguments\n")
    write(os.path.join(repo, "recomplauncher.json"), '{"format": 1}\n')
    write(os.path.join(repo, "launcher/third_party/imgui/LICENSE.txt"), "imgui\n")
    write(os.path.join(repo, "launcher/third_party/inter/LICENSE.txt"), "inter\n")
    write(os.path.join(repo, "runtime/third_party/stb/LICENSE"), "stb\n")
    for rel in ("steam-audio/LICENSE.md", "steam-audio/THIRDPARTY.md", "steam-audio/TRADEMARK_RIGHTS.md",
                "basisu/LICENSE", "basisu/NOTICE", "basisu/zstd/LICENSE",
                "notices/FidelityFX-LICENSE.txt", "notices/XeGTAO-LICENSE.txt"):
        write(os.path.join(repo, "runtime/third_party", rel), rel + "\n")
    write(os.path.join(repo, "docs/MODDING.md"), "# Lua mods\n")
    write(os.path.join(repo, "THIRD_PARTY_NOTICES.md"), "# Notices\n")
    write(os.path.join(repo, "mods/10-a/mod.ini"), "id = a\n")
    write(os.path.join(repo, "mods/10-a/a.lua"), "ModLog('a')\n")
    write(os.path.join(repo, "mods/20-b/mod.ini"), "id = b\n")
    write(os.path.join(repo, "mods/20-b/cage.col"), "; patch\n")
    # built by the player, never shipped: a subfolder, other file types, the folder's .gitignore
    write(os.path.join(repo, "mods/20-b/meshes-v1/0123456789abcdef.wmesh"), "mesh")
    write(os.path.join(repo, "mods/20-b/notes.txt"), "notes")
    write(os.path.join(repo, "mods/.gitignore"), "20-b/meshes-v1/\n")
    # a mod's own assets (own/): our own mesh ships, other file types there do not
    write(os.path.join(repo, "mods/30-c/mod.ini"), "id = c\n")
    write(os.path.join(repo, "mods/30-c/assets.ini"), "format = 1\n")
    write(os.path.join(repo, "mods/30-c/own/crate.glb"), "glTF")
    write(os.path.join(repo, "mods/30-c/own/notes.txt"), "notes")
    write(os.path.join(repo, "runtime/build/steam-audio/windows-x86/phonon.dll"), FAKE_PE + b"phonon")
    write(os.path.join(repo, "runtime/build/TheWarriors.exe"), FAKE_PE + b"exe")
    write(os.path.join(repo, "runtime/build/xbrun-core.dll"), FAKE_PE + b"dll")
    write(os.path.join(repo, "launcher/build/warriors-launcher.exe"), FAKE_PE + b"launcher")
    sdl = os.path.join(base, "SDL2-2.32.10")
    write(os.path.join(sdl, "LICENSE.txt"), "zlib\n")
    write(os.path.join(sdl, "i686-w64-mingw32/bin/SDL2.dll"), FAKE_PE + b"sdl")
    zlib = os.path.join(base, "zig/lib")
    for rel in ("libcxx/LICENSE.TXT", "libcxxabi/LICENSE.TXT", "libunwind/LICENSE.TXT",
                "libc/mingw/COPYING"):
        write(os.path.join(zlib, rel), rel + "\n")
    vk = os.path.join(base, "Vulkan-Headers")
    write(os.path.join(vk, "LICENSE.md"), "vulkan\n")
    return repo, sdl, zlib, vk


class BundledModTextTest(unittest.TestCase):
    """The launcher shows a mod's name and description from runtime/src/modini.c, which cuts each
    value to its ModInfo buffer: a longer text shows truncated."""

    def test_every_bundled_mod_text_fits(self):
        import glob
        import re
        with open(os.path.join(ROOT, "runtime/src/modini.h"), encoding="utf-8") as f:
            header = f.read()
        caps = {}
        for decl in re.findall(r"char ([^;]+);", header):
            for name, cap in re.findall(r"(\w+)\[(\d+)\]", decl):
                caps[name] = int(cap)
        keys = {"name": caps["name"], "name.es": caps["name_es"],
                "description": caps["description"], "description.es": caps["description_es"]}
        inis = sorted(glob.glob(os.path.join(ROOT, "mods", "*", "mod.ini")))
        self.assertGreaterEqual(len(inis), 13)
        for ini in inis:
            with open(ini, encoding="utf-8") as f:
                for line in f:
                    key, sep, val = line.rstrip("\n").partition(" = ")
                    if sep and key in keys:
                        n = len(val.encode("utf-8"))
                        self.assertLess(n, keys[key], "%s: %s is %d bytes, the launcher shows at most %d"
                                        % (os.path.relpath(ini, ROOT), key, n, keys[key] - 1))


class NotesTest(unittest.TestCase):
    def test_extracts_only_the_version_section(self):
        notes = pr.release_notes(CHANGELOG, "1.2.3", "owner/repo")
        self.assertTrue(notes.startswith("New **picture** options"))
        self.assertIn("### Display", notes)
        self.assertNotIn("Older text", notes)
        self.assertNotIn("not released yet", notes)
        self.assertNotIn("## v1.2.3", notes)

    def test_relative_links_point_at_the_tag(self):
        notes = pr.release_notes(CHANGELOG, "1.2.3", "owner/repo")
        self.assertIn("(https://github.com/owner/repo/blob/v1.2.3/docs/ARGUMENTS.md)", notes)
        self.assertIn("(https://github.com/owner/repo/blob/v1.2.3/README.md#known-issues)", notes)
        self.assertIn("(https://www.libsdl.org/)", notes)

    def test_missing_section_fails(self):
        with self.assertRaises(pr.ReleaseError):
            pr.release_notes(CHANGELOG, "9.9.9", "owner/repo")

    def test_summary_is_plain_text(self):
        self.assertEqual(pr.changelog_summary(CHANGELOG, "1.2.3"),
                         "New picture options and --flag support.")


class PackageTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.base = self.tmp.name
        self.repo, self.sdl, self.zlib, self.vk = make_tree(self.base)

    def tearDown(self):
        self.tmp.cleanup()

    def package(self, out, **kw):
        return pr.package(repo=self.repo, version="1.2.3", sdl2_devel=self.sdl, zig_lib=self.zlib,
                          vulkan_headers=self.vk, out_dir=out, date_epoch=1793577600, **kw)

    def test_layout_matches_the_release(self):
        zpath, _ = self.package(os.path.join(self.base, "dist"))
        self.assertEqual(os.path.basename(zpath), "WarriorsReborn-v1.2.3-windows-x64.zip")
        with zipfile.ZipFile(zpath) as z:
            names = z.namelist()
            top = "WarriorsReborn-v1.2.3/"
            expected = [top] + [top + n for n in pr.TOP_FILES] + \
                [top + "characters-hd/", top + "characters-hd/README.txt"] + [top + "licenses/"] + \
                [top + "licenses/" + n for n in sorted(pr.license_sources(self.repo, self.sdl,
                                                                           self.zlib, self.vk))] + \
                [top + "mods/", top + "mods/10-a/", top + "mods/10-a/a.lua", top + "mods/10-a/mod.ini",
                 top + "mods/20-b/", top + "mods/20-b/cage.col", top + "mods/20-b/mod.ini",
                 top + "mods/30-c/", top + "mods/30-c/own/", top + "mods/30-c/assets.ini", top + "mods/30-c/mod.ini",
                 top + "mods/30-c/own/crate.glb"]
            self.assertEqual(sorted(names), sorted(expected))
            self.assertEqual(z.read(top + "SDL2.dll"), FAKE_PE + b"sdl")
            self.assertEqual(z.read(top + "phonon.dll"), FAKE_PE + b"phonon")
            self.assertEqual(z.read(top + "MODDING.md"), b"# Lua mods\n")
            self.assertEqual(z.read(top + "THIRD_PARTY_NOTICES.txt"), b"# Notices\n")
            self.assertEqual(z.read(top + "recomplauncher.json"), b'{"format": 1}\n')
            self.assertEqual(z.read(top + "mods/10-a/a.lua"), b"ModLog('a')\n")
            self.assertEqual(z.read(top + "mods/30-c/own/crate.glb"), b"glTF")
            self.assertEqual(z.read(top + "licenses/XeGTAO-LICENSE.txt"), b"notices/XeGTAO-LICENSE.txt\n")
            self.assertEqual(z.read(top + "licenses/steam-audio-LICENSE.md"), b"steam-audio/LICENSE.md\n")
            self.assertEqual(z.read(top + "licenses/Vulkan-Headers-LICENSE.txt"), b"vulkan\n")
            self.assertEqual(z.read(top + "licenses/mingw-w64-COPYING.txt"), b"libc/mingw/COPYING\n")
            readme = z.read(top + "README.txt").decode("ascii")
            self.assertIn("WarriorsReborn v1.2.3 (beta)", readme)
            self.assertIn("New in v1.2.3", readme)
            self.assertIn("New picture options and --flag support.", readme)
            self.assertIn("\r\n", readme)
            self.assertNotIn("\n", readme.replace("\r\n", ""))
            hd = z.read(top + "characters-hd/README.txt").decode("ascii")
            self.assertIn("None are included", hd)
            self.assertIn(".wmesh", hd)
            self.assertNotIn("\n", hd.replace("\r\n", ""))
            self.assertEqual(z.getinfo(top + "characters-hd/").external_attr >> 16 & 0o40000, 0o40000)
            info = z.getinfo(top + "TheWarriors.exe")
            self.assertEqual(info.external_attr >> 16 & 0o777, 0o755)

    def test_sha256sums(self):
        zpath, sums = self.package(os.path.join(self.base, "dist"))
        with open(zpath, "rb") as f:
            digest = hashlib.sha256(f.read()).hexdigest()
        with open(sums, "rb") as f:
            self.assertEqual(f.read(), ("%s  %s\n" % (digest, os.path.basename(zpath))).encode())

    def test_output_is_deterministic(self):
        a, _ = self.package(os.path.join(self.base, "a"))
        b, _ = self.package(os.path.join(self.base, "b"))
        with open(a, "rb") as fa, open(b, "rb") as fb:
            self.assertEqual(fa.read(), fb.read())

    def test_readme_override_is_copied_as_is(self):
        readme = os.path.join(self.base, "README.txt")
        write(readme, b"hand written\r\n")
        zpath, _ = self.package(os.path.join(self.base, "dist"), readme=readme)
        with zipfile.ZipFile(zpath) as z:
            self.assertEqual(z.read("WarriorsReborn-v1.2.3/README.txt"), b"hand written\r\n")

    def test_version_must_match_the_makefiles(self):
        with self.assertRaises(pr.ReleaseError):
            pr.package(repo=self.repo, version="1.2.4", sdl2_devel=self.sdl, zig_lib=self.zlib,
                       vulkan_headers=self.vk, out_dir=os.path.join(self.base, "dist"),
                       date_epoch=0)

    def test_missing_binary_fails(self):
        os.remove(os.path.join(self.repo, "runtime/build/xbrun-core.dll"))
        with self.assertRaises(pr.ReleaseError):
            self.package(os.path.join(self.base, "dist"))

    def test_missing_phonon_fails(self):
        os.remove(os.path.join(self.repo, "runtime/build/steam-audio/windows-x86/phonon.dll"))
        with self.assertRaises(pr.ReleaseError):
            self.package(os.path.join(self.base, "dist"))

    def test_non_pe_binary_fails(self):
        write(os.path.join(self.repo, "launcher/build/warriors-launcher.exe"), b"#!/bin/sh\n")
        with self.assertRaises(pr.ReleaseError):
            self.package(os.path.join(self.base, "dist"))

    def add_render64(self):
        """The runtime has the 64-bit render helper (runtime/tools/render64/r64_helper.c), built."""
        write(os.path.join(self.repo, "runtime/tools/render64/r64_helper.c"), "int main(void) { return 0; }\n")
        write(os.path.join(self.repo, "runtime/build/win/x64/WarriorsRender64.exe"), fake_pe(0x8664, b"helper"))
        write(os.path.join(self.sdl, "x86_64-w64-mingw32/bin/SDL2.dll"), fake_pe(0x8664, b"sdl64"))

    def test_render64_helper_goes_to_x64(self):
        self.add_render64()
        zpath, _ = self.package(os.path.join(self.base, "dist"))
        top = "WarriorsReborn-v1.2.3/"
        with zipfile.ZipFile(zpath) as z:
            names = z.namelist()
            x64 = [n for n in names if n.startswith(top + "x64/")]
            self.assertEqual(x64, [top + "x64/", top + "x64/SDL2.dll", top + "x64/WarriorsRender64.exe"])
            self.assertEqual(z.read(top + "x64/WarriorsRender64.exe"), fake_pe(0x8664, b"helper"))
            self.assertEqual(z.read(top + "x64/SDL2.dll"), fake_pe(0x8664, b"sdl64"))
            self.assertEqual(z.read(top + "SDL2.dll"), FAKE_PE + b"sdl")  # the game's 32-bit one stays at the top
            self.assertEqual(z.getinfo(top + "x64/WarriorsRender64.exe").external_attr >> 16 & 0o777, 0o755)
            readme = z.read(top + "README.txt").decode("ascii")
            self.assertIn("x64\\", readme)
            self.assertIn("WarriorsRender64.exe", readme)

    def test_no_x64_folder_without_the_helper(self):
        zpath, _ = self.package(os.path.join(self.base, "dist"))
        with zipfile.ZipFile(zpath) as z:
            self.assertEqual([n for n in z.namelist() if "/x64/" in n], [])
            self.assertNotIn("WarriorsRender64", z.read("WarriorsReborn-v1.2.3/README.txt").decode("ascii"))

    def test_render64_helper_must_be_built(self):
        self.add_render64()
        os.remove(os.path.join(self.repo, "runtime/build/win/x64/WarriorsRender64.exe"))
        with self.assertRaises(pr.ReleaseError):
            self.package(os.path.join(self.base, "dist"))

    def test_render64_sdl2_must_be_64_bit(self):
        self.add_render64()
        write(os.path.join(self.sdl, "x86_64-w64-mingw32/bin/SDL2.dll"), fake_pe(0x14C, b"sdl32"))
        with self.assertRaises(pr.ReleaseError) as e:
            self.package(os.path.join(self.base, "dist"))
        self.assertIn("x64", str(e.exception))

    def test_command_line(self):
        out = os.path.join(self.base, "cli")
        r = subprocess.run([sys.executable, os.path.join(ROOT, "tools/package_release.py"),
                            "package", "--repo", self.repo, "--version", "1.2.3",
                            "--sdl2-devel", self.sdl, "--zig-lib", self.zlib,
                            "--vulkan-headers", self.vk, "--out", out],
                           capture_output=True, text=True, env=dict(os.environ,
                                                                    SOURCE_DATE_EPOCH="1793577600"))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertTrue(os.path.isfile(os.path.join(out, "SHA256SUMS.txt")))
        r = subprocess.run([sys.executable, os.path.join(ROOT, "tools/package_release.py"),
                            "version", "--repo", self.repo], capture_output=True, text=True)
        self.assertEqual((r.returncode, r.stdout), (0, "1.2.3\n"))


if __name__ == "__main__":
    unittest.main()
