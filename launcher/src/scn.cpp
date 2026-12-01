#include "scn.h"
#include <cmath>
#include <cstring>

namespace launcher {

static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static float rdf(const uint8_t *p) {
    uint32_t v = rd32(p);
    float f;
    memcpy(&f, &v, 4);
    return f;
}

static bool fail(std::string *err, const std::string &what) {
    if (err) *err = what;
    return false;
}

/* True when [at, at + len) lies inside a buffer of n bytes (64-bit operands: no overflow). */
static bool inside(size_t n, uint64_t at, uint64_t len) { return at <= n && len <= n - at; }

static const size_t kRecords = 0xC0, kRecordSize = 0x60, kTrackHeader = 24;

static bool parse_track(const uint8_t *d, size_t n, uint32_t frame_count, uint32_t t, SceneNode &node,
                        std::string *err) {
    if (!inside(n, t, kTrackHeader)) return fail(err, "scene track header out of range");
    node.duration = rdf(d + t + 4);
    uint32_t size = rd32(d + t + 8), rotoff = rd32(d + t + 12), keys = rd32(d + t + 16);
    uint16_t event_count = rd16(d + t + 20);
    if (!inside(n, keys, size)) return fail(err, "scene track keys out of range");
    if (rotoff > size || rotoff % 16 != 0) return fail(err, "bad scene rotation-key offset");
    const uint8_t *k = d + keys;
    for (uint32_t i = 0; i < rotoff / 16; i++) {
        const uint8_t *o = k + 16 * i;
        ScnPosKey key;
        key.frame = rd16(o);
        for (int c = 0; c < 3; c++) key.pos[c] = rdf(o + 4 + 4 * c);
        node.pos_keys.push_back(key);
    }
    /* Rotation keys run while the frame increases, up to the first key at or past the scene end;
     * whatever follows in the track is the event list. */
    uint32_t rest = size - rotoff, count = 0;
    int last = -1;
    while (8 * (uint64_t)(count + 1) <= rest) {
        const uint8_t *o = k + rotoff + 8 * count;
        uint16_t frame = rd16(o);
        if ((int)frame <= last) break;
        ScnRotKey key;
        key.frame = frame;
        float x = (int16_t)rd16(o + 2) / 32767.0f, y = (int16_t)rd16(o + 4) / 32767.0f,
              z = (int16_t)rd16(o + 6) / 32767.0f, ww = 1 - x * x - y * y - z * z;
        key.quat[0] = x, key.quat[1] = y, key.quat[2] = z, key.quat[3] = ww > 0 ? std::sqrt(ww) : 0;
        node.rot_keys.push_back(key);
        last = frame;
        count++;
        if (frame >= frame_count) break;
    }
    /* Events only when they fill the rest of the track exactly (as in the game's scenes). */
    uint32_t tail = rest - 8 * count;
    if (event_count && tail == 24u * event_count) {
        const uint8_t *e = k + rotoff + 8 * count;
        for (uint32_t i = 0; i < event_count; i++) {
            ScnEvent ev;
            ev.frame = rd16(e + 24 * i);
            ev.code = rd16(e + 24 * i + 2);
            node.events.push_back(ev);
        }
    }
    return true;
}

bool scn_parse(const uint8_t *data, size_t n, Scene &out, std::string *err) {
    out = Scene();
    if (!data || n < kRecords) return fail(err, "scene file too short");
    uint32_t count = data[0x21], frame_count = rd32(data + 0x84), table = rd32(data + 0x9C);
    if (!inside(n, kRecords, (uint64_t)kRecordSize * count)) return fail(err, "scene node records out of range");
    if (!inside(n, table, 4ull * count)) return fail(err, "scene track table out of range");
    Scene s;
    s.frame_count = frame_count;
    s.nodes.resize(count);
    for (uint32_t i = 0; i < count; i++) {
        SceneNode &node = s.nodes[i];
        const uint8_t *r = data + kRecords + kRecordSize * i;
        node.name.assign((const char *)r, strnlen((const char *)r, 16));
        for (int c = 0; c < 3; c++) node.start_pos[c] = rdf(r + 16 + 4 * c);
        for (int c = 0; c < 4; c++) node.start_quat[c] = rdf(r + 32 + 4 * c);
        if (!parse_track(data, n, frame_count, rd32(data + table + 4 * i), node, err)) return false;
    }
    out = std::move(s);
    return true;
}

/* The key pair around frame f, clamped to the key range: indices a, b and the blend factor t. */
template <class Key> static void bracket(const std::vector<Key> &keys, float f, size_t &a, size_t &b, float &t) {
    a = b = 0;
    t = 0;
    if (f <= keys[0].frame) return;
    for (size_t i = 0; i + 1 < keys.size(); i++) {
        float f0 = keys[i].frame, f1 = keys[i + 1].frame;
        if (f0 <= f && f <= f1) {
            a = i, b = i + 1;
            t = f1 == f0 ? 0 : (f - f0) / (f1 - f0);
            return;
        }
    }
    a = b = keys.size() - 1;
}

/* Shortest-arc slerp, normalized; nearly parallel quaternions blend linearly. */
static void slerp(const float *a, const float *b0, float t, float *out) {
    float b[4] = {b0[0], b0[1], b0[2], b0[3]};
    float dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
    if (dot < 0) {
        for (float &v : b) v = -v;
        dot = -dot;
    }
    float s0 = 1 - t, s1 = t;
    if (dot <= 0.9995f) {
        float th = std::acos(dot), st = std::sin(th);
        s0 = std::sin((1 - t) * th) / st;
        s1 = std::sin(t * th) / st;
    }
    float m = 0;
    for (int c = 0; c < 4; c++) {
        out[c] = s0 * a[c] + s1 * b[c];
        m += out[c] * out[c];
    }
    m = std::sqrt(m);
    if (m > 0)
        for (int c = 0; c < 4; c++) out[c] /= m;
}

void scn_sample(const SceneNode &node, float frame, float pos[3], float quat[4]) {
    size_t a, b;
    float t;
    if (node.pos_keys.empty()) {
        for (int c = 0; c < 3; c++) pos[c] = node.start_pos[c];
    } else {
        bracket(node.pos_keys, frame, a, b, t);
        for (int c = 0; c < 3; c++)
            pos[c] = node.pos_keys[a].pos[c] + (node.pos_keys[b].pos[c] - node.pos_keys[a].pos[c]) * t;
    }
    if (node.rot_keys.empty()) {
        for (int c = 0; c < 4; c++) quat[c] = node.start_quat[c];
    } else {
        bracket(node.rot_keys, frame, a, b, t);
        if (a == b)
            for (int c = 0; c < 4; c++) quat[c] = node.rot_keys[a].quat[c];
        else
            slerp(node.rot_keys[a].quat, node.rot_keys[b].quat, t, quat);
    }
}

} // namespace launcher
