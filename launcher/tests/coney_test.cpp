/* coney.h / xtex_image: static props unrolled to triangle lists and textures decoded to RGBA, on
 * synthetic payloads built here (no game data in the repository). */
#include "../src/coney.h"
#include "../src/xlev.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace launcher;

static int failures;
static void check(bool ok, const char *what) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) failures++;
}
static void put32(std::vector<uint8_t> &b, size_t at, uint32_t v) {
    for (int i = 0; i < 4; i++) b[at + i] = (uint8_t)(v >> (8 * i));
}

/* A static prop: 0x80-byte head {2, 0x6d}, VB/IB resource headers at 0x54, FVF xyz + one uv
 * (stride 20) at 0x70, mode (prim | stride << 8) at 0x74, primitive count at 0x78; vertices then
 * u16 indices after the head. */
static std::vector<uint8_t> make_prop(int prim, const std::vector<uint16_t> &idx, int nv, bool with_uv = true) {
    const uint32_t stride = with_uv ? 20 : 12;
    std::vector<uint8_t> b(0x80 + nv * stride + idx.size() * 2, 0);
    put32(b, 0, 2), put32(b, 4, 0x6d);
    const uint32_t vbd = 0, ibd = nv * stride, tail = ibd + (uint32_t)idx.size() * 2;
    put32(b, 12, tail);
    put32(b, 0x54, 0x00800001u), put32(b, 0x58, vbd), put32(b, 0x60, 0x00010001u), put32(b, 0x64, ibd);
    put32(b, 0x70, with_uv ? 0x102u : 0x002u);
    put32(b, 0x74, (uint32_t)prim | stride << 8);
    put32(b, 0x78, prim == 5 ? (uint32_t)idx.size() / 3 : (uint32_t)idx.size() - 2);
    for (int k = 0; k < nv; k++) {
        float v[5] = {(float)k, (float)(10 + k), (float)(20 + k), 0.25f * k, 1.0f - 0.25f * k};
        std::memcpy(&b[0x80 + k * stride], v, stride);
    }
    for (size_t i = 0; i < idx.size(); i++) b[0x80 + ibd + 2 * i] = (uint8_t)idx[i], b[0x80 + ibd + 2 * i + 1] = 0;
    return b;
}

int main() {
    std::string err;
    PropMesh m;

    std::vector<uint8_t> list = make_prop(5, {0, 1, 2}, 3);
    check(coney_prop_mesh(list.data(), list.size(), m, &err), "triangle list prop parses");
    check(m.tri == std::vector<uint16_t>({0, 1, 2}), "triangle list kept as stored");
    check(m.xyz.size() == 9 && m.xyz[3] == 1.0f && m.xyz[4] == 11.0f && m.xyz[5] == 21.0f, "positions read per vertex");
    check(m.uv.size() == 6 && m.uv[2] == 0.25f && m.uv[3] == 0.75f, "uvs read from the FVF's first texture coordinate");

    std::vector<uint8_t> strip = make_prop(6, {0, 1, 2, 3}, 4);
    check(coney_prop_mesh(strip.data(), strip.size(), m, &err), "strip prop parses");
    check(m.tri == std::vector<uint16_t>({0, 1, 2, 2, 1, 3}), "strip unrolled, odd triangle flipped");

    std::vector<uint8_t> degen = make_prop(6, {0, 1, 2, 2, 3}, 4);
    check(coney_prop_mesh(degen.data(), degen.size(), m, &err) && m.tri == std::vector<uint16_t>({0, 1, 2}),
          "degenerate strip triangles dropped");

    std::vector<uint8_t> nouv = make_prop(5, {0, 1, 2}, 3, false);
    check(!coney_prop_mesh(nouv.data(), nouv.size(), m, &err) && m.tri.empty(), "prop without uvs rejected");
    check(!coney_prop_mesh(list.data(), 0x40, m, &err), "truncated prop rejected");
    std::vector<uint8_t> junk(0x100, 0x11);
    check(!coney_prop_mesh(junk.data(), junk.size(), m, &err) && !err.empty(), "non-prop rejected with a reason");

    /* A 2x2 swizzled A8R8G8B8 texture (code 0x06, 2D, 1 level, log2 sides 1): 2x2 swizzle order is
     * row-major, texels are 0xAARRGGBB little-endian. */
    const uint32_t format = 2u << 4 | 0x06u << 8 | 1u << 16 | 1u << 20 | 1u << 24;
    const uint32_t texels[4] = {0xFFFF0000u, 0x8000FF00u, 0x400000FFu, 0x00FFFFFFu};
    Image img;
    check(xtex_image(format, 0, (const uint8_t *)texels, sizeof texels, img, &err) && img.w == 2 && img.h == 2,
          "2x2 ARGB texture decodes");
    const uint8_t want[16] = {255, 0, 0, 255, 0, 255, 0, 128, 0, 0, 255, 64, 255, 255, 255, 0};
    check(img.rgba.size() == 16 && std::memcmp(img.rgba.data(), want, 16) == 0, "texels come out as R G B A bytes");
    check(!xtex_image(format, 0, (const uint8_t *)texels, 8, img, &err) && img.rgba.empty(), "short texture data rejected");
    check(!xtex_image(0xFFFFFFFFu, 0, (const uint8_t *)texels, sizeof texels, img, &err), "unknown format rejected");

    printf(failures ? "%d coney check(s) failed\n" : "all coney checks passed\n", failures);
    return failures ? 1 : 0;
}
