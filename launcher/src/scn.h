/* Reader for the game's .scn scene animations (for example wonderwheel_100.scn, the Wonder Wheel
 * title/menu animation), read at run time from the player's own game files. Pure data: no SDL or
 * ImGui. Layout (little endian):
 *   0x21  u8 node count          0x84  u32 frame count (600 for the wheel; keys are at 30 fps)
 *   0x9C  u32 offset of the track pointer table (one u32 per node, 0xC10 in the wheel scene)
 *   0xC0  node records, 0x60 bytes each: name[16] (truncated, not always NUL-terminated),
 *         start position f32[3], f32 1.0, start quaternion f32[4] (xyzw), end pose likewise.
 *   track: u32 ?, f32 duration, u32 size, u32 rotation-key offset, u32 key offset, u16 event count.
 *     At key offset: position keys, 16 bytes {u16 frame, u16 pad, f32 x,y,z} (rotation-key offset
 *     / 16 of them); then at key offset + rotation-key offset: rotation keys, 8 bytes {u16 frame,
 *     s16 x,y,z / 32767, w = +sqrt(1 - x2 - y2 - z2)}, as long as the frame increases and has not
 *     passed the frame count; then, filling the rest of the track exactly, 24-byte events {u16
 *     frame, u16 code (24/25: neon on/off), 20 bytes 0}.
 * Nodes map to the scene's Lua objects by slot order. */
#ifndef LAUNCHER_SCN_H
#define LAUNCHER_SCN_H
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace launcher {

struct ScnPosKey {
    uint16_t frame = 0;
    float pos[3] = {0, 0, 0};
};

struct ScnRotKey {
    uint16_t frame = 0;
    float quat[4] = {0, 0, 0, 1}; /* x, y, z, w */
};

struct ScnEvent {
    uint16_t frame = 0;
    uint16_t code = 0;
};

struct SceneNode {
    std::string name; /* at most 16 characters */
    float start_pos[3] = {0, 0, 0};
    float start_quat[4] = {0, 0, 0, 1};
    float duration = 0; /* seconds, from the track header */
    std::vector<ScnPosKey> pos_keys;
    std::vector<ScnRotKey> rot_keys;
    std::vector<ScnEvent> events;
};

struct Scene {
    uint32_t frame_count = 0;
    float fps = 30;
    std::vector<SceneNode> nodes;
};

/* Parses a whole .scn file. Every read is bounds-checked: malformed input returns false (with a
 * reason in *err when err is not null) and never reads outside data[0, n). */
bool scn_parse(const uint8_t *data, size_t n, Scene &out, std::string *err);

/* The node's pose at a (fractional) frame: position interpolated linearly, rotation by slerp
 * (shortest arc, normalized), both clamped to their key range. A node without keys of one kind
 * yields its start pose for that kind. */
void scn_sample(const SceneNode &node, float frame, float pos[3], float quat[4]);

} // namespace launcher
#endif
