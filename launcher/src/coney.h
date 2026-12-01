/* The Coney Island art of the Home page, read at run time from the player's own game files (the
 * launcher ships none of it): the Wonder Wheel prop and its texture, its four neon rings and their
 * texture, the "WONDER WHEEL" sign of level100 and the menu scene wonderwheel_100.scn that turns
 * the wheel, rocks the rim carts and switches the neons. Pure data: no SDL, no ImGui. */
#ifndef LAUNCHER_CONEY_H
#define LAUNCHER_CONEY_H
#include "scn.h"
#include "titleimage.h"
#include <cstdint>
#include <string>
#include <vector>

namespace launcher {

/* Hashes of the pieces (0x47 prop and 0x2a texture chunk name hashes; the binding of each CfgObj
 * name, e.g. dyn_s_wwheel_a, is the CRC-32 of the name in warriors.glr's 0x46 table). */
constexpr uint32_t CONEY_WHEEL_PROP = 0x30b55063, CONEY_WHEEL_TEX = 0xad06c88d;
constexpr uint32_t CONEY_NEON_TEX = 0xf2a65bf6;
/* dyn_s_neon_a, _b, _c, _d in the scene's slot order (slots CONEY_SLOT_NEON + 0..3). */
constexpr uint32_t CONEY_NEON_PROPS[4] = {0xe9a8b5bf, 0xae08cf6f, 0x9368e6df, 0x21483acf};
constexpr const char *CONEY_SCENE = "wonderwheel_100.scn";
/* Scene nodes are matched to objects by slot (the stored names are cut from the front), in the
 * SceneAddObject order of level100main.lua: carts a..a07 and b..b07, the wheel, carts c..c07 (fixed
 * on the rim), neons a..d. */
constexpr int CONEY_SLOT_WHEEL = 16, CONEY_SLOT_RIM_CART = 17, CONEY_RIM_CARTS = 8, CONEY_SLOT_NEON = 25;
/* The wheel's radius in world units (its prop spans +-22.44 in its local x and z). */
constexpr float CONEY_WHEEL_RADIUS = 22.44f;

/* A static prop as a triangle list: local positions (x, y, z), uvs (u, v) and indices. */
struct PropMesh {
    std::vector<float> xyz, uv;
    std::vector<uint16_t> tri;
};

struct ConeyArt {
    PropMesh wheel, neon[4];
    Image wheel_tex, neon_tex, sign;
    Scene scene;
};

/* The triangle list of a static prop payload (a 0x47 chunk with head {2, 0x6d}), strips unrolled
 * as mesh.parse_static_prop: degenerate triangles dropped, odd triangles flipped. False with the
 * reason in *err when it is not a prop or has no uvs. */
bool coney_prop_mesh(const uint8_t *payload, size_t n, PropMesh &out, std::string *err);

/* Every piece from the game folder disc_dir (XBoxWad.idx + wads). chunk_list is the file that keeps
 * the disc's chunk list (disc_scan_cached: the first run walks the container headers and writes it,
 * later runs read it), e.g. <launcher cache>/disc-chunks.bin.
 * False with the reason in *err when any piece is missing: the Home then draws no wheel. */
bool coney_load(const std::string &disc_dir, const std::string &chunk_list, ConeyArt &out, std::string *err);

} // namespace launcher
#endif
