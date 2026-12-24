"""Tests of the WR icons (assets/icon/wr-tile.ico, wr-bare.ico) embedded in TheWarriors.exe and
the launcher. 32-bit DIB-only icons were 381 KB each (747 KB of resources in a 2 KB loader stub,
a profile antivirus engines flag), so the large sizes are PNGs. Checks the directory (every size,
PNG or well-formed DIB, sizes inside the file), the size budget, the resource indexes the game
reads back (thewarriors.rc 1 and 2), and that the launcher's header-only PNG reader
(launcher/src/ico_png.h) gives the same pixels as an independent decoder here.
"""
import os
import re
import shutil
import struct
import subprocess
import tempfile
import unittest
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ICONS = os.path.join(ROOT, "assets", "icon")
SIZES = (256, 128, 64, 48, 40, 32, 24, 20, 16)
PNG_MIN = 40  # make_icon.py: PNG from this size up, 32-bit DIB below
BUDGET = 40 * 1024  # each .ico; the pair is embedded in the exe (about 60 KB; it was 762 KB)
PNG_SIG = b"\x89PNG\r\n\x1a\n"


def entries(path):
    with open(path, "rb") as f:
        d = f.read()
    reserved, kind, count = struct.unpack("<HHH", d[:6])
    assert (reserved, kind) == (0, 1)
    out = []
    for i in range(count):
        w, h, _, _, planes, bpp, size, off = struct.unpack("<BBBBHHII", d[6 + 16 * i:22 + 16 * i])
        out.append((w or 256, h or 256, planes, bpp, d[off:off + size], off + size <= len(d)))
    return d, out


def decode_png(data):
    """Independent decoder: 8-bit non-interlaced RGBA or palette PNG -> (w, h, rows of BGRA bytes)."""
    pos, idat, pal, trns = 8, b"", b"", b""
    while pos < len(data):
        n = struct.unpack(">I", data[pos:pos + 4])[0]
        kind, body = data[pos + 4:pos + 8], data[pos + 8:pos + 8 + n]
        assert zlib.crc32(kind + body) & 0xFFFFFFFF == struct.unpack(">I", data[pos + 8 + n:pos + 12 + n])[0]
        if kind == b"IHDR":
            w, h, depth, ctype, _, _, interlace = struct.unpack(">IIBBBBB", body)
            assert depth == 8 and ctype in (3, 6) and interlace == 0
        elif kind == b"PLTE":
            pal = body
        elif kind == b"tRNS":
            trns = body
        elif kind == b"IDAT":
            idat += body
        pos += 12 + n
    bpp = 4 if ctype == 6 else 1
    raw = zlib.decompress(idat)
    stride = w * bpp
    rows, prev = [], bytearray(stride)
    for y in range(h):
        f, line = raw[y * (stride + 1)], bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for x in range(stride):
            a = line[x - bpp] if x >= bpp else 0
            b = prev[x]
            c = prev[x - bpp] if x >= bpp else 0
            if f == 1:
                line[x] = (line[x] + a) & 255
            elif f == 2:
                line[x] = (line[x] + b) & 255
            elif f == 3:
                line[x] = (line[x] + (a + b) // 2) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        prev = line
        out = bytearray()
        for x in range(w):
            if ctype == 6:
                r, g, bl, al = line[4 * x:4 * x + 4]
            else:
                i = line[x]
                r, g, bl = pal[3 * i:3 * i + 3]
                al = trns[i] if i < len(trns) else 255
            out += bytes((bl, g, r, al))
        rows.append(bytes(out))
    return w, h, rows


class IconFiles(unittest.TestCase):
    def test_directory_and_images(self):
        for name in ("wr-tile.ico", "wr-bare.ico"):
            path = os.path.join(ICONS, name)
            self.assertLess(os.path.getsize(path), BUDGET, name)
            _, ents = entries(path)
            self.assertEqual(tuple(e[0] for e in ents), SIZES, name)
            for w, h, planes, bpp, data, inside in ents:
                self.assertTrue(inside, f"{name} {w}: entry runs past the file")
                self.assertEqual((w, h, planes, bpp), (w, w, 1, 32), f"{name} {w}")
                if w >= PNG_MIN:
                    self.assertTrue(data.startswith(PNG_SIG), f"{name} {w} should be a PNG")
                    pw, ph, _ = decode_png(data)
                    self.assertEqual((pw, ph), (w, w))
                else:
                    stride = ((w + 31) // 32) * 4
                    self.assertEqual(len(data), 40 + w * w * 4 + stride * w, f"{name} {w} DIB size")
                    hdr = struct.unpack("<IiiHHI", data[:20])
                    self.assertEqual(hdr, (40, w, 2 * w, 1, 32, 0), f"{name} {w} DIB header")

    def test_resource_indexes_still_referenced(self):
        with open(os.path.join(ROOT, "runtime", "src", "thewarriors.rc")) as f:
            rc = f.read()
        self.assertRegex(rc, r'(?m)^1 ICON "\.\./\.\./assets/icon/wr-tile\.ico"')
        self.assertRegex(rc, r'(?m)^2 ICON "\.\./\.\./assets/icon/wr-bare\.ico"')
        # win32.c reads icon 2 back with LoadImageW; a PNG entry needs Vista or later, which the
        # manifest's PerMonitorV2 already requires.
        with open(os.path.join(ROOT, "runtime", "src", "platform", "win32.c")) as f:
            self.assertIn("MAKEINTRESOURCEW(2)", f.read())


DRIVER = r'''
#include "ico_png.h"
#include <cstdio>
#include <cstdlib>
int main(int argc, char **argv) {
    FILE *f = fopen(argv[1], "rb");
    std::vector<uint8_t> d;
    int c;
    while ((c = fgetc(f)) != EOF) d.push_back((uint8_t)c);
    int size = atoi(argv[2]);
    unsigned n = d[4] | d[5] << 8;
    for (unsigned i = 0; i < n; i++) {
        const uint8_t *e = &d[6 + 16 * i];
        if ((e[0] ? e[0] : 256) != size) continue;
        uint32_t bytes = e[8] | e[9] << 8 | e[10] << 16 | (uint32_t)e[11] << 24, off = e[12] | e[13] << 8 | e[14] << 16 | (uint32_t)e[15] << 24;
        std::vector<uint8_t> px;
        if (!icopng::decode(&d[off], bytes, size, px)) return 2;
        fwrite(px.data(), 1, px.size(), stdout);
        std::vector<uint8_t> bad(&d[off], &d[off] + bytes);
        bad.resize(bytes / 2);                       /* a truncated PNG must be refused, not read past */
        return icopng::decode(bad.data(), bad.size(), size, px) ? 3 : 0;
    }
    return 4;
}
'''


class LauncherPngReader(unittest.TestCase):
    def test_matches_independent_decoder(self):
        cxx = shutil.which("c++") or shutil.which("g++") or shutil.which("clang++")
        if not cxx:
            self.skipTest("no C++ compiler")
        with tempfile.TemporaryDirectory() as tmp:
            src, exe = os.path.join(tmp, "d.cpp"), os.path.join(tmp, "d")
            with open(src, "w") as f:
                f.write(DRIVER)
            subprocess.run([cxx, "-std=c++17", "-O1", "-Wall", "-Werror", "-I", os.path.join(ROOT, "launcher", "src"),
                            "-o", exe, src], check=True)
            for name, sizes in (("wr-tile.ico", (64, 128, 256)), ("wr-bare.ico", (64, 128, 256))):
                path = os.path.join(ICONS, name)
                _, ents = entries(path)
                for size in sizes:
                    got = subprocess.run([exe, path, str(size)], capture_output=True)
                    self.assertEqual(got.returncode, 0, f"{name} {size}")
                    png = next(e[4] for e in ents if e[0] == size)
                    _, _, rows = decode_png(png)
                    self.assertEqual(got.stdout, b"".join(rows), f"{name} {size}")


if __name__ == "__main__":
    unittest.main()
