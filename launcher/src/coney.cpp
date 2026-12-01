/* coney.h: the Coney Island art from the player's game files. Props and textures come from the
 * disc's chunk list (runtime/src/disc.h), level textures from xlev.h, the scene from scn.h. */
#include "coney.h"
#include "xlev.h"
#include "../../runtime/src/disc.h"
#include <cstdlib>
#include <cstring>

namespace launcher {

static bool fail(std::string *err, const std::string &msg) {
    if (err) *err = msg;
    return false;
}

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

bool coney_prop_mesh(const uint8_t *payload, size_t n, PropMesh &out, std::string *err) {
    out = PropMesh();
    DiscProp p;
    char why[128] = "";
    if (!payload || !disc_is_prop(payload, n) || disc_prop_parse(payload, n, &p, why, sizeof why))
        return fail(err, std::string("not a static prop") + (why[0] ? std::string(": ") + why : ""));
    if (p.uv0 < 0) return fail(err, "static prop has no uvs");
    out.xyz.resize((size_t)p.nv * 3);
    out.uv.resize((size_t)p.nv * 2);
    for (uint32_t k = 0; k < p.nv; k++) {
        const uint8_t *v = p.vb + (size_t)k * p.stride;
        std::memcpy(&out.xyz[(size_t)k * 3], v, 12);
        std::memcpy(&out.uv[(size_t)k * 2], v + p.uv0, 8);
    }
    /* The same unrolling as modassets_build.c (prop strips) and mesh.parse_static_prop. */
    for (uint32_t i = 0; p.prim == 5 && i < p.nidx; i++) out.tri.push_back(rd16(p.idx + 2 * i));
    for (uint32_t i = 0; p.prim == 6 && i + 2 < p.nidx; i++) {
        uint16_t a = rd16(p.idx + 2 * i), b = rd16(p.idx + 2 * i + 2), d = rd16(p.idx + 2 * i + 4);
        if (a == b || b == d || a == d) continue;
        out.tri.push_back(i % 2 ? b : a), out.tri.push_back(i % 2 ? a : b), out.tri.push_back(d);
    }
    for (uint16_t t : out.tri)
        if (t >= p.nv) return out = PropMesh(), fail(err, "static prop index past its vertices");
    if (out.tri.empty()) return fail(err, "static prop has no triangles");
    return true;
}

static const DiscChunk *find_chunk(const Disc &d, uint32_t cls, uint32_t hash) {
    for (uint32_t i = 0; i < d.nchunks; i++)
        if (d.chunks[i].cls == cls && d.chunks[i].hash == hash) return &d.chunks[i];
    return nullptr;
}

static bool load_prop(Disc &d, uint32_t hash, PropMesh &out, std::string *err) {
    const DiscChunk *c = find_chunk(d, 0x47, hash);
    if (!c) return fail(err, "prop not on the disc");
    uint8_t *p = disc_chunk_read(&d, c);
    if (!p) return fail(err, "prop read error");
    bool ok = coney_prop_mesh(p, c->size, out, err);
    std::free(p);
    return ok;
}

static bool load_texture(Disc &d, uint32_t hash, Image &out, std::string *err) {
    const DiscChunk *c = find_chunk(d, 0x2a, hash);
    if (!c) return fail(err, "texture not on the disc");
    uint8_t *p = disc_chunk_read(&d, c);
    if (!p) return fail(err, "texture read error");
    uint32_t format = 0, size = 0, off = 0;
    bool ok = !disc_tex_parse(p, c->size, &format, &size, &off) && off <= c->size
                  ? xtex_image(format, size, p + off, c->size - off, out, err)
                  : fail(err, "not a texture resource");
    std::free(p);
    return ok;
}

bool coney_load(const std::string &disc_dir, const std::string &chunk_list, ConeyArt &out, std::string *err) {
    out = ConeyArt();
    std::string why;
    auto piece = [&](bool ok, const char *what) {
        if (!ok && err) *err = std::string(what) + ": " + why;
        return ok;
    };
    size_t n = 0;
    uint8_t *scn = disc_read_hash(disc_dir.c_str(), disc_name_hash(CONEY_SCENE), 1u << 20, &n);
    bool ok = piece(scn != nullptr, CONEY_SCENE) && piece(scn_parse(scn, n, out.scene, &why), CONEY_SCENE) &&
              piece(out.scene.nodes.size() >= (size_t)CONEY_SLOT_NEON + 4, "wonderwheel_100.scn has too few nodes");
    std::free(scn);
    if (!ok) return false;
    if (!piece(xlev_read_texture(disc_dir, WONDER_WHEEL_SIGN_LEVEL, WONDER_WHEEL_SIGN_HASH, out.sign, &why), "sign"))
        return false;

    Disc d;
    if (disc_open(&d, disc_dir.c_str())) return fail(err, "no XBoxWad.idx in the game folder");
    int loaded = 0;
    ok = piece(disc_scan_cached(&d, chunk_list.c_str(), &loaded) > 0, "disc scan") &&
         piece(load_prop(d, CONEY_WHEEL_PROP, out.wheel, &why), "wheel") &&
         piece(load_texture(d, CONEY_WHEEL_TEX, out.wheel_tex, &why), "wheel texture") &&
         piece(load_texture(d, CONEY_NEON_TEX, out.neon_tex, &why), "neon texture");
    for (int i = 0; ok && i < 4; i++) ok = piece(load_prop(d, CONEY_NEON_PROPS[i], out.neon[i], &why), "neon");
    disc_close(&d);
    if (!ok) out = ConeyArt();
    return ok;
}

} // namespace launcher
