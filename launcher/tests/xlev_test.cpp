/* Test of the level texture reader: a texture of a
 * sectors/<level>.xlev file found by its runtime hash and decoded to RGBA8, an unknown hash, and
 * truncated or malformed files. The .xlev files are synthetic, built here; no game data. */
#include "../src/xlev.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

using namespace launcher;

static int failures;
#define CHECK(cond, ...) do { if (cond) printf("ok   "); else { printf("FAIL "); failures++; } \
                              printf(__VA_ARGS__); printf("\n"); } while (0)

static void put32(std::vector<uint8_t> &b, size_t at, uint32_t v) {
    if (b.size() < at + 4) b.resize(at + 4);
    for (int i = 0; i < 4; i++) b[at + i] = (uint8_t)(v >> (8 * i));
}

/* FNV-1a 64 over {code, w, h, 0} (u32 LE) and the level-0 bytes: the runtime texture hash, written
 * out here independently of the reader. */
static uint64_t fnv_hash(uint32_t code, uint32_t w, uint32_t h, const uint8_t *data, size_t n) {
    uint8_t hdr[16] = {};
    uint32_t v[3] = {code, w, h};
    for (int k = 0; k < 3; k++)
        for (int i = 0; i < 4; i++) hdr[k * 4 + i] = (uint8_t)(v[k] >> (8 * i));
    uint64_t hh = 0xcbf29ce484222325ull;
    for (uint8_t c : hdr) hh = (hh ^ c) * 0x100000001b3ull;
    for (size_t i = 0; i < n; i++) hh = (hh ^ data[i]) * 0x100000001b3ull;
    return hh;
}

/* A swizzled 4x4 DXT1 Format dword (dimension 2, code 0x0C, one level, log2 sizes 2). */
static const uint32_t FMT_DXT1_4X4 = 0x02210C29u;
/* Two DXT1 blocks: colour0 red (0xF800), colour1 blue (0x001F); A has rows 0-1 index 0 and rows
 * 2-3 index 1, B is all colour1. */
static const uint8_t BLOCK_A[8] = {0x00, 0xF8, 0x1F, 0x00, 0x00, 0x00, 0x55, 0x55};
static const uint8_t BLOCK_B[8] = {0x00, 0xF8, 0x1F, 0x00, 0x55, 0x55, 0x55, 0x55};

/* A level file: header (version 5, kind 0x6a), a GPU blob at 0x80 with both blocks, then the
 * resource table: a vertex buffer (12 bytes) and two textures (20 bytes each), then an empty CPU
 * block. */
static std::vector<uint8_t> make_level() {
    std::vector<uint8_t> b(0x80, 0);
    const uint32_t gpu = 0x20, rsz = 12 + 20 + 20;
    put32(b, 0x00, 5);
    put32(b, 0x04, 0x6A);
    put32(b, 0x08, 3);
    put32(b, 0x0C, gpu);
    put32(b, 0x10, rsz);
    put32(b, 0x14, 0);
    b.resize(0x80 + gpu, 0);
    memcpy(&b[0x80 + 0x00], BLOCK_A, 8);
    memcpy(&b[0x80 + 0x10], BLOCK_B, 8);
    size_t r = 0x80 + gpu;
    put32(b, r + 0, 0x00010001u); /* vertex buffer: type 0 in bits 16-18 */
    put32(b, r + 4, 0x18);
    put32(b, r + 8, 0);
    r += 12;
    for (uint32_t data : {0x00u, 0x10u}) {
        put32(b, r + 0, 0x00040001u); /* texture: type 4 */
        put32(b, r + 4, data);
        put32(b, r + 8, 0);
        put32(b, r + 12, FMT_DXT1_4X4);
        put32(b, r + 16, 0);
        r += 20;
    }
    return b;
}

static bool pixel_is(const Image &im, int x, int y, uint8_t r, uint8_t g, uint8_t bl, uint8_t a) {
    const uint8_t *p = &im.rgba[((size_t)y * im.w + x) * 4];
    return p[0] == r && p[1] == g && p[2] == bl && p[3] == a;
}

/* Rule: the texture whose runtime hash matches is found and decoded to RGBA8 rows, top to bottom. */
static void test_found_and_decoded() {
    std::vector<uint8_t> lev = make_level();
    uint64_t ha = fnv_hash(0x0C, 4, 4, BLOCK_A, 8), hb = fnv_hash(0x0C, 4, 4, BLOCK_B, 8);
    Image im;
    std::string err;
    bool ok = xlev_find_texture(lev.data(), lev.size(), ha, im, &err);
    CHECK(ok && im.w == 4 && im.h == 4 && im.rgba.size() == 64, "first texture found by hash, 4x4 (%s)", err.c_str());
    bool rows = ok;
    for (int y = 0; ok && y < 4; y++)
        for (int x = 0; x < 4; x++)
            rows = rows && (y < 2 ? pixel_is(im, x, y, 255, 0, 0, 255) : pixel_is(im, x, y, 0, 0, 255, 255));
    CHECK(rows, "first texture decodes to red rows 0-1 and blue rows 2-3, RGBA order");

    Image im2;
    ok = xlev_find_texture(lev.data(), lev.size(), hb, im2, &err);
    bool blue = ok && im2.w == 4 && im2.h == 4;
    for (int i = 0; blue && i < 16; i++) blue = pixel_is(im2, i % 4, i / 4, 0, 0, 255, 255);
    CHECK(blue, "second texture (after a vertex buffer and a texture) found and all blue (%s)", err.c_str());
}

/* Rule: a hash no texture of the file has returns false with a reason and leaves out empty. */
static void test_unknown_hash() {
    std::vector<uint8_t> lev = make_level();
    Image im;
    std::string err;
    bool ok = xlev_find_texture(lev.data(), lev.size(), 0x223bffaba9711e10ull, im, &err);
    CHECK(!ok && !err.empty() && im.w == 0 && im.rgba.empty(), "unknown hash: false (%s)", err.c_str());
}

/* Runs the reader on an exact-size heap copy, so a read past the end touches memory it does not own
 * (caught by a sanitizer build). */
static bool find_copy(const std::vector<uint8_t> &b, size_t n, uint64_t hash) {
    uint8_t *p = (uint8_t *)malloc(n ? n : 1);
    if (n) memcpy(p, b.data(), n);
    Image im;
    std::string err;
    bool ok = xlev_find_texture(p, n, hash, im, &err);
    free(p);
    return ok;
}

/* Rule: truncated or malformed files are rejected without reading out of range. */
static void test_malformed() {
    std::vector<uint8_t> lev = make_level();
    uint64_t hb = fnv_hash(0x0C, 4, 4, BLOCK_B, 8);
    bool any = false;
    for (size_t n = 0; n < lev.size(); n++) any = any || find_copy(lev, n, hb);
    CHECK(!any, "every truncation of the file (0..%zu bytes) is rejected", lev.size() - 1);
    Image none;
    CHECK(!xlev_find_texture(nullptr, 0, hb, none, nullptr), "null data with no err is rejected");

    std::vector<uint8_t> bad = lev;
    put32(bad, 0x00, 4);
    CHECK(!find_copy(bad, bad.size(), hb), "wrong version rejected");
    bad = lev;
    put32(bad, 0x04, 0x6F);
    CHECK(!find_copy(bad, bad.size(), hb), "wrong kind rejected");
    bad = lev;
    put32(bad, 0x0C, 0xFFFFFFF0u);
    CHECK(!find_copy(bad, bad.size(), hb), "GPU blob size past the end rejected");
    bad = lev;
    put32(bad, 0x08, 0x7FFFFFFFu);
    CHECK(!find_copy(bad, bad.size(), hb), "resource count past the table rejected");
    bad = lev;
    put32(bad, 0x80 + 0x20, 0x00070001u);
    CHECK(!find_copy(bad, bad.size(), hb), "unknown resource type stops the walk");
    bad = lev;
    put32(bad, 0x80 + 0x20 + 12 + 20 + 4, 0xFFFFFFF8u);
    CHECK(!find_copy(bad, bad.size(), hb), "texture data offset past the end rejected");
    bad = lev;
    put32(bad, 0x80 + 0x20 + 12 + 20 + 4, 0x1C);
    CHECK(!find_copy(bad, bad.size(), hb), "texture data running past the end of the blob rejected");
    bad = lev;
    put32(bad, 0x80 + 0x20 + 12 + 20 + 12, 0x0BB10C29u); /* 2048x2048 DXT1 in a tiny file */
    CHECK(!find_copy(bad, bad.size(), hb), "texture larger than the file rejected");
}

/* Rule: the disc loader reports a missing disc folder instead of failing silently. */
static void test_missing_disc() {
    Image im;
    std::string err;
    bool ok = xlev_read_texture("/nonexistent-warriors-disc", WONDER_WHEEL_SIGN_LEVEL, WONDER_WHEEL_SIGN_HASH, im, &err);
    CHECK(!ok && !err.empty() && im.rgba.empty(), "missing disc folder: false (%s)", err.c_str());
}

int main() {
    test_found_and_decoded();
    test_unknown_hash();
    test_malformed();
    test_missing_disc();
    printf("%s (%d failures)\n", failures ? "FAILED" : "all passed", failures);
    return failures ? 1 : 0;
}
