/* Level file textures by runtime hash (see xlev.h). Decoding and hashing reuse the runtime's own
 * code: xtex_info / xtex_decode_level (runtime/src/xtex.h), texpack_hash (runtime/src/texpack.h)
 * and the WAD lookup disc_read_hash / disc_name_hash (runtime/src/disc.h). */
#include "xlev.h"
#include "../../runtime/src/disc.h"
extern "C" {
#include "../../runtime/src/texpack.h"
#include "../../runtime/src/xtex.h"
}
#include <cstdlib>
#include <vector>

namespace launcher {

static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

static bool fail(std::string *err, const char *msg) {
    if (err) *err = msg;
    return false;
}

static const uint32_t XLEV_VERSION = 5, XLEV_KIND = 0x6A, GPU_BASE = 0x80;
static const uint32_t RES_TEXTURE = 4, TEXTURE_BYTES = 20, BUFFER_BYTES = 12;
static const uint32_t MAX_SIDE = 4096;
static const uint32_t MAX_XLEV = 64u << 20; /* a larger level file is not the game's */

bool xlev_find_texture(const uint8_t *data, size_t n, uint64_t runtime_hash, Image &out, std::string *err) {
    out = Image();
    if (!data || n < GPU_BASE) return fail(err, "level file too short");
    if (rd32(data) != XLEV_VERSION || rd32(data + 4) != XLEV_KIND) return fail(err, "not a level (.xlev) file");
    uint64_t count = rd32(data + 8), gpu = rd32(data + 0x0C), rsz = rd32(data + 0x10);
    uint64_t blob_end = GPU_BASE + gpu, table_end = blob_end + rsz;
    if (table_end > n) return fail(err, "level file truncated (resource table past the end)");
    if (count * BUFFER_BYTES > rsz) return fail(err, "resource count past the resource table");
    uint64_t p = blob_end;
    for (uint64_t i = 0; i < count; i++) {
        if (p + 4 > table_end) return fail(err, "resource count past the resource table");
        uint32_t type = (rd32(data + p) >> 16) & 7;
        if (type != RES_TEXTURE) {
            if (type > 1) return fail(err, "unknown resource type in the level file");
            p += BUFFER_BYTES;
            continue;
        }
        if (p + TEXTURE_BYTES > table_end) return fail(err, "texture resource past the resource table");
        const uint8_t *r = data + p;
        p += TEXTURE_BYTES;
        XTexInfo t;
        if (xtex_info(rd32(r + 12), rd32(r + 16), &t) || t.w > MAX_SIDE || t.h > MAX_SIDE) continue;
        uint64_t off = GPU_BASE + (uint64_t)rd32(r + 4), need = xtex_level_bytes(&t, 0);
        if (off > blob_end || need > blob_end - off) return fail(err, "texture data past the GPU blob");
        if (texpack_hash(&t, data + off) != runtime_hash) continue;
        return xtex_image(rd32(r + 12), rd32(r + 16), data + off, need, out, err);
    }
    return fail(err, "no texture with that hash in the level file");
}

bool xtex_image(uint32_t format, uint32_t size, const uint8_t *data, size_t avail, Image &out, std::string *err) {
    out = Image();
    XTexInfo t;
    if (!data || xtex_info(format, size, &t)) return fail(err, "texture format not decodable");
    if (t.w > MAX_SIDE || t.h > MAX_SIDE) return fail(err, "texture too large");
    if (xtex_level_bytes(&t, 0) > avail) return fail(err, "texture data truncated");
    std::vector<uint32_t> bgra((size_t)t.w * t.h);
    if (xtex_decode_level(&t, 0, data, bgra.data())) return fail(err, "texture format not decodable");
    out.w = (int)t.w, out.h = (int)t.h;
    out.rgba.resize(bgra.size() * 4);
    for (size_t k = 0; k < bgra.size(); k++) { /* 0xAARRGGBB -> R G B A bytes */
        uint32_t c = bgra[k];
        uint8_t *d = &out.rgba[k * 4];
        d[0] = (uint8_t)(c >> 16), d[1] = (uint8_t)(c >> 8), d[2] = (uint8_t)c, d[3] = (uint8_t)(c >> 24);
    }
    return true;
}

bool xlev_read_texture(const std::string &disc_dir, const char *xlev_path, uint64_t runtime_hash, Image &out,
                       std::string *err) {
    out = Image();
    size_t n = 0;
    uint8_t *data = disc_read_hash(disc_dir.c_str(), disc_name_hash(xlev_path), MAX_XLEV, &n);
    if (!data) {
        if (err) *err = std::string("no ") + xlev_path + " in the game's WAD archives";
        return false;
    }
    bool ok = xlev_find_texture(data, n, runtime_hash, out, err);
    std::free(data);
    return ok;
}

} // namespace launcher
