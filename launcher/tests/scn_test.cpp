/* Game-independent test of the .scn scene reader: header and
 * node records, linear position keys, packed rotation keys (w rebuilt) with slerp, neon events, and
 * malformed input rejected without reading out of range. The scene is synthetic, assembled here
 * byte by byte; no game data. */
#include "../src/scn.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace launcher;

static int failures;
#define CHECK(cond, ...) do { if (cond) printf("ok   "); else { printf("FAIL "); failures++; } \
                              printf(__VA_ARGS__); printf("\n"); } while (0)

static bool near(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) <= eps; }

struct SynthNode {
    const char *name;
    float p0[3];
    float q0[4];
    std::vector<ScnPosKey> pos;
    struct Rot { uint16_t frame; int16_t x, y, z; };
    std::vector<Rot> rot;
    std::vector<ScnEvent> events;
};

static void put16(std::vector<uint8_t> &b, size_t at, uint16_t v) { b[at] = v & 0xFF; b[at + 1] = v >> 8; }
static void put32(std::vector<uint8_t> &b, size_t at, uint32_t v) {
    for (int i = 0; i < 4; i++) b[at + i] = (v >> (8 * i)) & 0xFF;
}
static void putf(std::vector<uint8_t> &b, size_t at, float f) {
    uint32_t v;
    memcpy(&v, &f, 4);
    put32(b, at, v);
}

/* A scene file in the game's layout (see scn.h): header, node records, track pointer table right
 * after the records, then each track (24-byte header followed by its keys and events). */
static std::vector<uint8_t> build_scene(uint32_t frame_count, const std::vector<SynthNode> &nodes) {
    size_t table = 0xC0 + 0x60 * nodes.size();
    std::vector<uint8_t> b(table + 4 * nodes.size(), 0);
    b[0x21] = (uint8_t)nodes.size();
    put32(b, 0x84, frame_count);
    put32(b, 0x9C, (uint32_t)table);
    for (size_t i = 0; i < nodes.size(); i++) {
        const SynthNode &nd = nodes[i];
        size_t r = 0xC0 + 0x60 * i;
        memcpy(&b[r], nd.name, strnlen(nd.name, 16));
        for (int k = 0; k < 3; k++) putf(b, r + 16 + 4 * k, nd.p0[k]);
        putf(b, r + 28, 1.0f);
        for (int k = 0; k < 4; k++) putf(b, r + 32 + 4 * k, nd.q0[k]);
        size_t t = b.size();
        put32(b, table + 4 * i, (uint32_t)t);
        uint32_t rotoff = 16 * (uint32_t)nd.pos.size();
        uint32_t size = rotoff + 8 * (uint32_t)nd.rot.size() + 24 * (uint32_t)nd.events.size();
        b.resize(t + 24 + size, 0);
        putf(b, t + 4, 20.0f);
        put32(b, t + 8, size);
        put32(b, t + 12, rotoff);
        put32(b, t + 16, (uint32_t)(t + 24));
        put16(b, t + 20, (uint16_t)nd.events.size());
        size_t o = t + 24;
        for (const ScnPosKey &k : nd.pos) {
            put16(b, o, k.frame);
            for (int c = 0; c < 3; c++) putf(b, o + 4 + 4 * c, k.pos[c]);
            o += 16;
        }
        for (const SynthNode::Rot &k : nd.rot) {
            put16(b, o, k.frame);
            put16(b, o + 2, (uint16_t)k.x);
            put16(b, o + 4, (uint16_t)k.y);
            put16(b, o + 6, (uint16_t)k.z);
            o += 8;
        }
        for (const ScnEvent &e : nd.events) {
            put16(b, o, e.frame);
            put16(b, o + 2, e.code);
            o += 24;
        }
    }
    return b;
}

static ScnPosKey pk(uint16_t f, float x, float y, float z) {
    ScnPosKey k;
    k.frame = f;
    k.pos[0] = x, k.pos[1] = y, k.pos[2] = z;
    return k;
}

/* Two nodes: a cart with a 16-character name (no NUL in the record) and a neon with events. Keys
 * span frames 0..10, the scene's frame count. 23170 / 32767 = sin(45 deg): a 90-degree turn about z. */
static std::vector<uint8_t> sample_scene() {
    SynthNode cart{"dyn_s_wwcart_sim", {1, 2, 3}, {0, 0, 0, 1}, {pk(0, 0, 0, 0), pk(10, 10, -20, 4)},
                   {{0, 0, 0, 0}, {10, 0, 0, 23170}}, {}};
    SynthNode neon{"dyn_s_neon_a", {5, 6, 7}, {0, 0, 0, 1}, {pk(0, 5, 6, 7)}, {{0, 0, 0, 0}, {10, 0, 0, 0}},
                   {{2, 25}, {7, 24}}};
    return build_scene(10, {cart, neon});
}

static void test_header() {
    std::vector<uint8_t> b = sample_scene();
    Scene s;
    std::string err;
    bool ok = scn_parse(b.data(), b.size(), s, &err);
    CHECK(ok, "header: a well-formed scene parses (%s)", err.c_str());
    CHECK(s.nodes.size() == 2, "header: node count byte at 0x21 gives 2 nodes (got %zu)", s.nodes.size());
    CHECK(s.frame_count == 10, "header: frame count at 0x84 is 10 (got %u)", s.frame_count);
    CHECK(s.fps == 30, "header: keys are at 30 fps");
    if (s.nodes.size() != 2) return;
    CHECK(s.nodes[0].name == "dyn_s_wwcart_sim", "header: 16-char name without NUL kept whole (%s)",
          s.nodes[0].name.c_str());
    CHECK(s.nodes[1].name == "dyn_s_neon_a", "header: NUL-terminated name (%s)", s.nodes[1].name.c_str());
    CHECK(near(s.nodes[0].start_pos[0], 1) && near(s.nodes[0].start_pos[2], 3) && near(s.nodes[0].start_quat[3], 1),
          "header: start pose read from the node record");
    CHECK(near(s.nodes[0].duration, 20), "header: track duration 20 s");
}

static void test_position() {
    std::vector<uint8_t> b = sample_scene();
    Scene s;
    if (!scn_parse(b.data(), b.size(), s, nullptr) || s.nodes.empty()) {
        CHECK(false, "position: scene parses");
        return;
    }
    const SceneNode &n = s.nodes[0];
    CHECK(n.pos_keys.size() == 2, "position: 2 position keys (got %zu)", n.pos_keys.size());
    float p[3], q[4];
    scn_sample(n, 5.0f, p, q);
    CHECK(near(p[0], 5) && near(p[1], -10) && near(p[2], 2), "position: midpoint frame 5 is linear (%g %g %g)", p[0],
          p[1], p[2]);
    scn_sample(n, 2.5f, p, q);
    CHECK(near(p[0], 2.5f) && near(p[1], -5), "position: fractional frame 2.5 (%g %g)", p[0], p[1]);
    scn_sample(n, -3.0f, p, q);
    CHECK(near(p[0], 0) && near(p[1], 0), "position: clamped before the first key");
    scn_sample(n, 99.0f, p, q);
    CHECK(near(p[0], 10) && near(p[1], -20) && near(p[2], 4), "position: clamped after the last key");
}

static void test_rotation() {
    std::vector<uint8_t> b = sample_scene();
    Scene s;
    if (!scn_parse(b.data(), b.size(), s, nullptr) || s.nodes.empty()) {
        CHECK(false, "rotation: scene parses");
        return;
    }
    const SceneNode &n = s.nodes[0];
    CHECK(n.rot_keys.size() == 2, "rotation: 2 rotation keys (got %zu)", n.rot_keys.size());
    if (n.rot_keys.size() != 2) return;
    const float *k1 = n.rot_keys[1].quat;
    CHECK(near(k1[2], 23170 / 32767.0f, 1e-6f) && near(k1[3], std::sqrt(1 - k1[2] * k1[2]), 1e-6f) &&
              near(k1[3], 0.70711f),
          "rotation: s16 / 32767 and w = +sqrt(1 - x2 - y2 - z2) (%g %g %g %g)", k1[0], k1[1], k1[2], k1[3]);
    CHECK(near(n.rot_keys[0].quat[3], 1), "rotation: zero vector part gives w = 1");
    float p[3], q[4];
    scn_sample(n, 5.0f, p, q);
    CHECK(near(q[0], 0) && near(q[1], 0) && near(q[2], 0.38268f) && near(q[3], 0.92388f),
          "rotation: slerp midpoint is a 45-degree turn (%g %g %g %g)", q[0], q[1], q[2], q[3]);
    scn_sample(n, 50.0f, p, q);
    CHECK(near(q[2], k1[2]) && near(q[3], k1[3]), "rotation: clamped after the last key");
}

static void test_events() {
    std::vector<uint8_t> b = sample_scene();
    Scene s;
    if (!scn_parse(b.data(), b.size(), s, nullptr) || s.nodes.size() != 2) {
        CHECK(false, "events: scene parses");
        return;
    }
    const SceneNode &neon = s.nodes[1];
    CHECK(neon.rot_keys.size() == 2, "events: rotation keys stop at the frame count, before the events (got %zu)",
          neon.rot_keys.size());
    CHECK(neon.events.size() == 2, "events: 2 events (got %zu)", neon.events.size());
    if (neon.events.size() == 2)
        CHECK(neon.events[0].frame == 2 && neon.events[0].code == 25 && neon.events[1].frame == 7 &&
                  neon.events[1].code == 24,
              "events: frame and code read (%u/%u, %u/%u)", neon.events[0].frame, neon.events[0].code,
              neon.events[1].frame, neon.events[1].code);
    CHECK(s.nodes[0].events.empty(), "events: a track without events has none");
}

static void test_malformed() {
    std::vector<uint8_t> good = sample_scene();
    int accepted = 0;
    for (size_t n = 0; n < good.size(); n++) {
        /* An exact-size heap copy, so an out-of-range read would hit past the allocation. */
        std::vector<uint8_t> cut(good.begin(), good.begin() + n);
        Scene s;
        if (scn_parse(cut.empty() ? nullptr : cut.data(), cut.size(), s, nullptr)) accepted++;
    }
    CHECK(accepted == 0, "malformed: every truncation of the file is rejected (%d accepted)", accepted);

    std::string err;
    Scene s;
    CHECK(!scn_parse(nullptr, 0, s, &err) && !err.empty(), "malformed: empty input rejected with a reason (%s)",
          err.c_str());

    size_t table = 0xC0 + 0x60 * 2, t0 = good[table] | good[table + 1] << 8 | good[table + 2] << 16;
    struct Corruption {
        const char *what;
        size_t at;
        uint32_t value;
    } cases[] = {
        {"track table offset past the end", 0x9C, 0xFFFFFFF0u},
        {"track pointer past the end", table, 0x7FFFFFFFu},
        {"track size overflowing", t0 + 8, 0xFFFFFFFFu},
        {"key offset past the end", t0 + 16, 0xFFFFFF00u},
        {"rotation-key offset beyond the track size", t0 + 12, 0x1000u},
        {"rotation-key offset not a multiple of 16", t0 + 12, 17},
    };
    for (const Corruption &c : cases) {
        std::vector<uint8_t> b = good;
        put32(b, c.at, c.value);
        Scene bad;
        CHECK(!scn_parse(b.data(), b.size(), bad, nullptr), "malformed: %s rejected", c.what);
    }
    std::vector<uint8_t> b = good;
    b[0x21] = 200; /* records and table would run past the file */
    CHECK(!scn_parse(b.data(), b.size(), s, nullptr), "malformed: node count larger than the file rejected");
}

int main() {
    test_header();
    test_position();
    test_rotation();
    test_events();
    test_malformed();
    if (failures) printf("%d check(s) failed\n", failures);
    else printf("all scn checks passed\n");
    return failures ? 1 : 0;
}
