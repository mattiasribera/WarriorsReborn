#include "home_scene.h"
#include <cmath>

namespace launcher {

static const float PI = 3.14159265358979f, DEG = PI / 180;

float wrap_deg(float d) {
    d = fmodf(d, 360);
    if (d <= -180) d += 360;
    if (d > 180) d -= 360;
    return d;
}

/* v rotated by the unit quaternion q (x, y, z, w): v + 2w (u x v) + 2 u x (u x v). */
static void rotate(const float q[4], const float v[3], float out[3]) {
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    float c[3] = {y * v[2] - z * v[1], z * v[0] - x * v[2], x * v[1] - y * v[0]};
    float c2[3] = {y * c[2] - z * c[1], z * c[0] - x * c[2], x * c[1] - y * c[0]};
    for (int k = 0; k < 3; k++) out[k] = v[k] + 2 * (w * c[k] + c2[k]);
}

float scene_roll_deg(const float quat[4]) {
    static const float up[3] = {0, 0, 1};
    float u[3];
    rotate(quat, up, u);
    /* front view: screen right = -world y, screen up = +world z; the angle of up from screen up */
    const float sx = -u[1], sy = u[2];
    return atan2f(-sx, sy) / DEG;
}

void scene_clock(const Scene &scene, double t, float &frame, int &loop) {
    frame = 0, loop = 0;
    if (scene.frame_count == 0 || scene.fps <= 0 || t <= 0) return;
    const double total = t * scene.fps, n = scene.frame_count;
    const double l = floor(total / n);
    loop = (int)l;
    frame = (float)(total - l * n);
}

static float node_roll(const SceneNode &node, float frame) {
    float p[3], q[4];
    scn_sample(node, frame, p, q);
    return scene_roll_deg(q);
}

float wheel_loop_deg(const Scene &scene) {
    if ((int)scene.nodes.size() <= CONEY_SLOT_WHEEL) return 0;
    const SceneNode &w = scene.nodes[CONEY_SLOT_WHEEL];
    return wrap_deg(node_roll(w, (float)scene.frame_count) - node_roll(w, 0));
}

float wheel_turn_deg(const Scene &scene, double t) {
    if ((int)scene.nodes.size() <= CONEY_SLOT_WHEEL) return 0;
    float f;
    int loop;
    scene_clock(scene, t, f, loop);
    const SceneNode &w = scene.nodes[CONEY_SLOT_WHEEL];
    return wrap_deg(node_roll(w, f) - node_roll(w, 0)) + loop * wheel_loop_deg(scene);
}

bool neon_on(const SceneNode &node, float frame) {
    if (node.events.empty()) return true;
    bool on = node.events[0].code != 25;
    for (const ScnEvent &e : node.events)
        if (e.frame <= frame) on = e.code == 25;
    return on;
}

bool cart_bulbs(const Scene &scene, int k, double t, float out[CART_BULBS * 2]) {
    const int slot = CONEY_SLOT_RIM_CART + k;
    if (k < 0 || k >= CONEY_RIM_CARTS || (int)scene.nodes.size() <= slot || (int)scene.nodes.size() <= CONEY_SLOT_WHEEL) return false;
    float f;
    int loop;
    scene_clock(scene, t, f, loop);
    float hub[3], hq[4], p[3], q[4];
    scn_sample(scene.nodes[CONEY_SLOT_WHEEL], f, hub, hq);
    scn_sample(scene.nodes[slot], f, p, q);
    const float R = CONEY_WHEEL_RADIUS;
    const float sx = -(p[1] - hub[1]) / R, sy = (p[2] - hub[2]) / R; /* y up */
    const float extra = loop * wheel_loop_deg(scene) * DEG;
    const float ce = cosf(extra), se = sinf(extra);
    const float cx = sx * ce - sy * se, cy = -(sx * se + sy * ce); /* turned with the loops, y down */
    /* the cart hangs from its pivot: bulbs at the corners of its 3 x 2.34 unit body, turned by its
     * roll (the prototype's rotate(-roll) in y-down terms) */
    const float a = -(scene_roll_deg(q) * DEG + extra), ca = cosf(a), sa = sinf(a);
    const float CW = 3 / R, CH = CW * 440 / 564;
    static const float BULBS[CART_BULBS][2] = {{-0.44f, 0.1f}, {0.44f, 0.1f}, {-0.42f, 0.9f}, {0.42f, 0.9f}};
    for (int i = 0; i < CART_BULBS; i++) {
        const float lx = BULBS[i][0] * CW, ly = BULBS[i][1] * CH;
        out[i * 2] = cx + lx * ca - ly * sa;
        out[i * 2 + 1] = cy + lx * sa + ly * ca;
    }
    return true;
}

void prop_screen(const PropMesh &mesh, size_t i, float &x, float &y) {
    x = mesh.xyz[i * 3] / CONEY_WHEEL_RADIUS;
    y = -mesh.xyz[i * 3 + 2] / CONEY_WHEEL_RADIUS;
}

/* The texel colour at (u, v), bilinear with wrapping, as 0..1 floats. */
static void sample(const Image &tex, float u, float v, float out[4]) {
    float x = (u - floorf(u)) * tex.w - 0.5f, y = (v - floorf(v)) * tex.h - 0.5f;
    int x0 = (int)floorf(x), y0 = (int)floorf(y);
    float fx = x - x0, fy = y - y0;
    for (int c = 0; c < 4; c++) out[c] = 0;
    for (int k = 0; k < 4; k++) {
        int px = (x0 + (k & 1)) % tex.w, py = (y0 + (k >> 1)) % tex.h;
        if (px < 0) px += tex.w;
        if (py < 0) py += tex.h;
        float wgt = ((k & 1) ? fx : 1 - fx) * ((k >> 1) ? fy : 1 - fy);
        const uint8_t *s = &tex.rgba[((size_t)py * tex.w + px) * 4];
        for (int c = 0; c < 4; c++) out[c] += s[c] * wgt / 255.0f;
    }
}

Image raster_prop(const PropMesh &mesh, const Image &tex, int size, float extent, Raster mode) {
    Image out;
    if (size <= 0 || extent <= 0) return out;
    const int S = size * 2; /* supersampled */
    std::vector<float> acc((size_t)S * S * 4, 0.0f);
    const bool textured = tex.w > 0 && tex.h > 0 && tex.rgba.size() >= (size_t)tex.w * tex.h * 4;
    const size_t verts = mesh.xyz.size() / 3;
    for (size_t t = 0; textured && t + 2 < mesh.tri.size(); t += 3) {
        float P[3][2], T[3][2];
        bool bad = false;
        for (int k = 0; k < 3 && !bad; k++) {
            size_t i = mesh.tri[t + k];
            if (i >= verts || i * 2 + 1 >= mesh.uv.size()) {
                bad = true;
                break;
            }
            float x, y;
            prop_screen(mesh, i, x, y);
            P[k][0] = (x / extent * 0.5f + 0.5f) * S, P[k][1] = (y / extent * 0.5f + 0.5f) * S;
            T[k][0] = mesh.uv[i * 2], T[k][1] = mesh.uv[i * 2 + 1];
        }
        if (bad) continue;
        const float area = (P[1][0] - P[0][0]) * (P[2][1] - P[0][1]) - (P[2][0] - P[0][0]) * (P[1][1] - P[0][1]);
        if (fabsf(area) < 1e-6f) continue;
        int x0 = (int)floorf(fminf(P[0][0], fminf(P[1][0], P[2][0]))), x1 = (int)ceilf(fmaxf(P[0][0], fmaxf(P[1][0], P[2][0])));
        int y0 = (int)floorf(fminf(P[0][1], fminf(P[1][1], P[2][1]))), y1 = (int)ceilf(fmaxf(P[0][1], fmaxf(P[1][1], P[2][1])));
        x0 = x0 < 0 ? 0 : x0, y0 = y0 < 0 ? 0 : y0, x1 = x1 > S ? S : x1, y1 = y1 > S ? S : y1;
        for (int py = y0; py < y1; py++)
            for (int px = x0; px < x1; px++) {
                /* the sample point nudged off the pixel centre, so it never lies exactly on an edge two
                 * triangles share (counted twice, or by neither) */
                const float cx = px + 0.5f + 1.0f / 1024, cy = py + 0.5f + 3.0f / 4096;
                const float w0 = ((P[1][0] - cx) * (P[2][1] - cy) - (P[2][0] - cx) * (P[1][1] - cy)) / area;
                const float w1 = ((P[2][0] - cx) * (P[0][1] - cy) - (P[0][0] - cx) * (P[2][1] - cy)) / area;
                const float w2 = 1 - w0 - w1;
                if (w0 < 0 || w1 < 0 || w2 < 0) continue;
                float c[4];
                sample(tex, w0 * T[0][0] + w1 * T[1][0] + w2 * T[2][0], w0 * T[0][1] + w1 * T[1][1] + w2 * T[2][1], c);
                float *d = &acc[((size_t)py * S + px) * 4];
                if (mode == Raster::Additive) {
                    for (int k = 0; k < 3; k++) d[k] += c[k] * c[3];
                } else { /* premultiplied over */
                    for (int k = 0; k < 3; k++) d[k] = c[k] * c[3] + d[k] * (1 - c[3]);
                    d[3] = c[3] + d[3] * (1 - c[3]);
                }
            }
    }
    out.w = out.h = size;
    out.rgba.resize((size_t)size * size * 4);
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            float s[4] = {0, 0, 0, 0};
            for (int k = 0; k < 4; k++) {
                const float *a = &acc[((size_t)(y * 2 + (k >> 1)) * S + x * 2 + (k & 1)) * 4];
                for (int c = 0; c < 4; c++) s[c] += a[c] * 0.25f;
            }
            uint8_t *d = &out.rgba[((size_t)y * size + x) * 4];
            for (int c = 0; c < 3; c++) {
                float v = (mode == Raster::Additive ? s[c] : s[3] > 0 ? s[c] / s[3] : 0) * 255;
                d[c] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v + 0.5f);
            }
            const float a = mode == Raster::Additive ? 255 : s[3] * 255;
            d[3] = (uint8_t)(a > 255 ? 255 : a + 0.5f);
        }
    return out;
}

Image add_glow(const Image &in, float sigma, float gain) {
    Image blur = blur_darken(in, in.w >= in.h ? in.w : in.h, sigma, 1, 0), out = in;
    if (blur.w != in.w || blur.h != in.h) return out;
    for (size_t i = 0; i < out.rgba.size(); i += 4) {
        for (int c = 0; c < 3; c++) {
            float v = in.rgba[i + c] + gain * blur.rgba[i + c];
            out.rgba[i + c] = (uint8_t)(v > 255 ? 255 : v + 0.5f);
        }
        out.rgba[i + 3] = 255;
    }
    return out;
}

HomeBaked home_bake(const ConeyArt &art) {
    HomeBaked b;
    if (art.wheel.tri.empty() || art.wheel_tex.w <= 0) {
        b.err = "no wheel mesh or texture";
        return b;
    }
    for (const PropMesh &n : art.neon)
        if (n.tri.empty() || art.neon_tex.w <= 0) {
            b.err = "no neon mesh or texture";
            return b;
        }
    b.wheel = raster_prop(art.wheel, art.wheel_tex, HOME_ART_SIZE, HOME_ART_EXTENT, Raster::Over);
    /* the prototype's neon filter: a 1.6 px blur at a 236 px wheel, in pixels of this image */
    const float sigma = 1.6f * HOME_ART_SIZE / (236 * HOME_ART_EXTENT);
    for (int i = 0; i < 4; i++) {
        /* the tubes a little dimmer than the texture, so they stay pink under their glow instead
         * of burning out to white */
        Image tube = raster_prop(art.neon[i], art.neon_tex, HOME_ART_SIZE, HOME_ART_EXTENT, Raster::Additive);
        for (size_t k = 0; k < tube.rgba.size(); k++)
            if ((k & 3) != 3) tube.rgba[k] = (uint8_t)(tube.rgba[k] * 0.45f + 0.5f);
        b.neon[i] = add_glow(tube, sigma, 1.1f);
    }
    b.sign = art.sign;
    b.scene = art.scene;
    b.ok = true;
    return b;
}

/* Piecewise linear through (position 0..1, value) keys. */
static float keyframes(const float (*k)[2], int n, float p) {
    for (int i = 1; i < n; i++)
        if (p <= k[i][0]) {
            const float span = k[i][0] - k[i - 1][0], u = span > 0 ? (p - k[i - 1][0]) / span : 1;
            return k[i - 1][1] + (k[i][1] - k[i - 1][1]) * u;
        }
    return k[n - 1][1];
}

/* Where t is in a cycle of the given period, 0..1. */
static float cycle(double t, double period) {
    double p = fmod(t, period) / period;
    return (float)(p < 0 ? p + 1 : p);
}

float lamp_flicker(double t) {
    static const float K[][2] = {{0, 1}, {0.41f, 1}, {0.42f, 0.35f}, {0.43f, 0.95f}, {0.44f, 0.5f}, {0.46f, 1},
                                 {0.77f, 0.9f}, {0.78f, 0.6f}, {0.79f, 1}, {1, 1}};
    return keyframes(K, (int)(sizeof K / sizeof K[0]), cycle(t, 11));
}

void train_sweep(double t, float &offset, float &opacity) {
    static const float POS[][2] = {{0, -600}, {0.8f, -600}, {0.95f, 900}, {0.97f, 1000}, {1, 1000}};
    static const float OP[][2] = {{0, 0}, {0.8f, 0}, {0.82f, 0.5f}, {0.95f, 0.5f}, {0.97f, 0}, {1, 0}};
    const float p = cycle(t, 16);
    offset = keyframes(POS, (int)(sizeof POS / sizeof POS[0]), p);
    opacity = keyframes(OP, (int)(sizeof OP / sizeof OP[0]), p);
}

/* CSS ease-in, cubic-bezier(0.42, 0, 1, 1): y for x, by bisection. */
static float ease_in(float x) {
    float lo = 0, hi = 1, s = x;
    for (int i = 0; i < 24; i++) {
        s = (lo + hi) / 2;
        const float bx = 3 * (1 - s) * (1 - s) * s * 0.42f + 3 * (1 - s) * s * s + s * s * s;
        if (bx < x) lo = s;
        else hi = s;
    }
    return 3 * (1 - s) * s * s + s * s * s;
}

float drip_scale(double t, double delay) {
    const float p = cycle(t + delay, 7);
    if (p >= 0.7f) return 1;
    return 0.25f + 0.75f * ease_in(p / 0.7f);
}

static float hash01(uint32_t x) {
    x ^= x >> 16, x *= 0x7feb352du, x ^= x >> 15, x *= 0x846ca68bu, x ^= x >> 16;
    return (x & 0xffffff) / 16777216.0f;
}

void rain_drop(int i, double t, float w, float h, float &x, float &y, float &len) {
    const uint32_t seed = (uint32_t)i * 4u;
    const float v = (5 + hash01(seed) * 4) * 60; /* px per second: the prototype's per-frame speed at 60 fps */
    len = 8 + hash01(seed + 1) * 12;
    const double run = h + 20, travel = hash01(seed + 2) * run + v * (t > 0 ? t : 0);
    const double k = floor(travel / run);
    const float fall = (float)(travel - k * run); /* since the drop (re)appeared above the top */
    const float drift = 0.28f * (float)run, x0 = drift + hash01(seed + 3 + (uint32_t)k * 7919u) * (w + 120 - drift);
    y = fall - 20;
    x = x0 - 0.28f * fall;
}

} // namespace launcher
