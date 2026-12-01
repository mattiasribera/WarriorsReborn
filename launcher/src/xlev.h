/* Textures of a level file (sectors/<level>.xlev) of the player's own game, found by their runtime
 * hash (the FNV-1a 64 content hash of runtime/src/texpack.h, the name of a texture pack entry), so
 * the launcher can draw a level texture such as the Coney Island "WONDER WHEEL" sign without
 * shipping it. Layout (tools/texture_classify/xsec.py):
 *   0x00 u32 version (5)   0x04 u32 kind (0x6a)   0x08 u32 resource count
 *   0x0c u32 GPU blob size (the blob starts at 0x80)   0x10 u32 resource table size (at 0x80 + blob)
 *   0x14 u32 CPU block size (after the table)
 * The table packs Xbox D3D resource headers, Data relative to 0x80: a texture is {Common, Data,
 * Lock, Format, Size} (20 bytes, Common bits 16-18 = 4), a vertex or index buffer {Common, Data,
 * Lock} (12 bytes, type 0 or 1). Pure data: no SDL, no ImGui. */
#ifndef LAUNCHER_XLEV_H
#define LAUNCHER_XLEV_H
#include "titleimage.h"
#include <cstddef>
#include <cstdint>
#include <string>

namespace launcher {

/* The "WONDER WHEEL" neon sign of the Coney Island menu scene: 256x256 DXT1 in level100. */
constexpr uint64_t WONDER_WHEEL_SIGN_HASH = 0x223bffaba9711e10ull;
constexpr const char *WONDER_WHEEL_SIGN_LEVEL = "sectors/level100.xlev";

/* The level-0 image (RGBA8, rows top to bottom) of an Xbox D3D texture: its Format and Size words
 * and its level-0 data, of which `avail` bytes exist. False with the reason in *err (out left
 * empty) when the format is not decodable, a side is over 4096, or the data is short. Shared by
 * level textures and the 0x2a texture chunks of packs (coney.h). */
bool xtex_image(uint32_t format, uint32_t size, const uint8_t *data, size_t avail, Image &out, std::string *err);

/* The level-0 image (RGBA8) of the first texture of the level file data[0..n) whose runtime hash
 * is runtime_hash. Every read is bounds-checked: a truncated or malformed file, an unknown
 * resource type, or no such texture returns false with the reason in *err (when not null) and
 * out left empty. Textures of formats the decoder cannot sample are skipped. */
bool xlev_find_texture(const uint8_t *data, size_t n, uint64_t runtime_hash, Image &out, std::string *err);

/* The same from the WAD archives of the game folder disc_dir (XBoxWad.idx + wads): the file named
 * xlev_path ("sectors/level100.xlev", name hash disc_name_hash) is read and searched. */
bool xlev_read_texture(const std::string &disc_dir, const char *xlev_path, uint64_t runtime_hash, Image &out,
                       std::string *err);

} // namespace launcher
#endif
