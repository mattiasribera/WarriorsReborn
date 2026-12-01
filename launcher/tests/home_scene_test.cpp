/* Game-independent test of the Home scene's pure part: the
 * wheel's turn from the scene (relative to its start pose, continued across loops), the neons'
 * on/off events, the rim carts' bulbs, the mesh projection and rasterization, and the time curves
 * of the page's small motions. Scenes, meshes and textures are synthetic; no game data. */
#include "../src/home_scene.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace launcher;

static int failures;
#define CHECK(cond, ...) do { if (cond) printf("ok   "); else { printf("FAIL "); failures++; } \
                              printf(__VA_ARGS__); printf("\n"); } while (0)

static bool near(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) <= eps; }

static const float PI = 3.14159265358979f;
static const float HUB[3] = {515.5f, 10, 20};

/* The quaternion whose front-view roll is roll_deg: a turn about world +X by -roll. */
static ScnRotKey rot_key(uint16_t frame, float roll_deg) {
    ScnRotKey k;
    k.frame = frame;
    float h = -roll_deg * PI / 360;
    k.quat[0] = sinf(h), k.quat[1] = 0, k.quat[2] = 0, k.quat[3] = cosf(h);
    return k;
}

static ScnPosKey pos_key(uint16_t frame, float sx, float sy_down) { /* screen offset from the hub, radius units */
    ScnPosKey k;
    k.frame = frame;
    k.pos[0] = HUB[0];
    k.pos[1] = HUB[1] - sx * CONEY_WHEEL_RADIUS;
    k.pos[2] = HUB[2] - sy_down * CONEY_WHEEL_RADIUS;
    return k;
}

/* 29 nodes like the game's: the wheel at slot 16 turning from 11.8 to 56.8 degrees over the 600
 * frames, rim cart 0 at slot 17 half a radius right of the hub. */
static Scene make_scene(float cart_roll) {
    Scene s;
    s.frame_count = 600;
    s.fps = 30;
    s.nodes.resize(29);
    SceneNode &w = s.nodes[CONEY_SLOT_WHEEL];
    w.pos_keys = {pos_key(0, 0, 0), pos_key(600, 0, 0)};
    w.rot_keys = {rot_key(0, 11.8f), rot_key(600, 56.8f)};
    SceneNode &c = s.nodes[CONEY_SLOT_RIM_CART];
    c.pos_keys = {pos_key(0, 0.5f, 0), pos_key(600, 0.5f, 0)};
    c.rot_keys = {rot_key(0, cart_roll), rot_key(600, cart_roll)};
    return s;
}

static void test_angles() {
    CHECK(near(wrap_deg(190), -170) && near(wrap_deg(-180), 180) && near(wrap_deg(540), 180) && near(wrap_deg(30), 30),
          "wrap_deg folds into (-180, 180]");
    ScnRotKey k = rot_key(0, 30);
    CHECK(near(scene_roll_deg(k.quat), 30), "roll of a turn about +X by -30 deg is 30 (got %.3f)", scene_roll_deg(k.quat));
    float id[4] = {0, 0, 0, 1};
    CHECK(near(scene_roll_deg(id), 0), "identity quaternion: roll 0");
}

static void test_clock_and_wheel() {
    Scene s = make_scene(0);
    float f;
    int loop;
    scene_clock(s, 25.0, f, loop);
    CHECK(loop == 1 && near(f, 150), "25 s into a 600-frame 30 fps loop: loop 1, frame 150 (got %d, %.2f)", loop, f);
    scene_clock(s, 0, f, loop);
    CHECK(loop == 0 && near(f, 0), "t 0: loop 0, frame 0");
    CHECK(near(wheel_loop_deg(s), 45), "the wheel turns 45 deg per loop (got %.3f)", wheel_loop_deg(s));
    CHECK(near(wheel_turn_deg(s, 0), 0), "t 0: no turn (the mesh is in the start pose, not rotated by roll(0))");
    CHECK(near(wheel_turn_deg(s, 10), 22.5f), "mid loop: roll(f) - roll(0) = 22.5, not roll(f) = 34.3 (got %.3f)", wheel_turn_deg(s, 10));
    CHECK(near(wheel_turn_deg(s, 30), 67.5f), "second loop continues: 45 + 22.5 (got %.3f)", wheel_turn_deg(s, 30));
    CHECK(near(wheel_turn_deg(s, 19.999), 45, 0.01f) && near(wheel_turn_deg(s, 20.0), 45, 0.01f), "no jump at the loop seam");
    Scene empty;
    CHECK(near(wheel_turn_deg(empty, 12), 0) && near(wheel_loop_deg(empty), 0), "a scene without nodes: no turn");
}

static void test_neons() {
    SceneNode n;
    n.events = {{50, 25}, {200, 24}};
    CHECK(!neon_on(n, 10) && neon_on(n, 50) && neon_on(n, 120) && !neon_on(n, 250), "25 on, 24 off, off before a first 'on'");
    SceneNode m;
    m.events = {{50, 24}};
    CHECK(neon_on(m, 0) && !neon_on(m, 60), "on before a first 'off'");
    SceneNode d;
    CHECK(neon_on(d, 0) && neon_on(d, 599), "no events: always lit (neon_d)");
}

static void test_cart_bulbs() {
    const float CW = 3 / CONEY_WHEEL_RADIUS, CH = CW * 440 / 564;
    Scene s = make_scene(0);
    float b[CART_BULBS * 2];
    CHECK(cart_bulbs(s, 0, 0, b), "rim cart 0 has bulbs");
    CHECK(near(b[0], 0.5f - 0.44f * CW) && near(b[1], 0.1f * CH) && near(b[6], 0.5f + 0.42f * CW) && near(b[7], 0.9f * CH),
          "upright cart: bulbs hang below its pivot (%.4f %.4f, %.4f %.4f)", b[0], b[1], b[6], b[7]);
    Scene r = make_scene(90);
    cart_bulbs(r, 0, 0, b);
    CHECK(near(b[0], 0.5f + 0.1f * CH) && near(b[1], 0.44f * CW), "cart rolled 90 deg: bulbs turn with it (%.4f %.4f)", b[0], b[1]);
    cart_bulbs(s, 0, 20.0, b); /* one loop later: the cart turned 45 deg about the hub like the wheel */
    float c = cosf(PI / 4), sn = sinf(PI / 4), lx = -0.44f * CW, ly = 0.1f * CH;
    float ex = 0.5f * c + (lx * c + ly * sn), ey = -0.5f * sn + (-lx * sn + ly * c);
    CHECK(near(b[0], ex) && near(b[1], ey), "after a loop: turned 45 deg with the wheel (%.4f %.4f, want %.4f %.4f)", b[0], b[1], ex, ey);
    CHECK(!cart_bulbs(s, 8, 0, b) && !cart_bulbs(Scene(), 0, 0, b), "no node for the cart: no bulbs");
}

/* A square of half side h in screen space as two triangles, uv 0..1 (scaled by uvs). */
static PropMesh square(float h, float uvs = 1) {
    PropMesh m;
    const float R = CONEY_WHEEL_RADIUS;
    m.xyz = {-h * R, 0, h * R, h * R, 0, h * R, h * R, 0, -h * R, -h * R, 0, -h * R};
    m.uv = {0, 0, uvs, 0, uvs, uvs, 0, uvs};
    m.tri = {0, 1, 2, 0, 2, 3};
    return m;
}

static Image flat(int w, int h, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    Image t;
    t.w = w, t.h = h;
    for (int i = 0; i < w * h; i++) t.rgba.insert(t.rgba.end(), {r, g, b, a});
    return t;
}

static const uint8_t *px(const Image &im, int x, int y) { return &im.rgba[((size_t)y * im.w + x) * 4]; }

static void test_raster() {
    PropMesh m = square(0.5f);
    float x, y;
    prop_screen(m, 0, x, y);
    CHECK(near(x, -0.5f) && near(y, -0.5f), "prop vertex: (x / R, -z / R) (got %.3f %.3f)", x, y);
    Image over = raster_prop(m, flat(4, 4, 200, 20, 10, 255), 64, 1, Raster::Over);
    CHECK(over.w == 64 && over.h == 64 && over.rgba.size() == 64 * 64 * 4, "the image is size x size");
    const uint8_t *c = px(over, 32, 32), *o = px(over, 2, 2);
    CHECK(c[0] == 200 && c[1] == 20 && c[3] == 255 && o[3] == 0, "over: textured inside (%d %d a%d), clear outside (a%d)", c[0], c[1], c[3], o[3]);
    const uint8_t *top = px(over, 32, 17); /* screen y -0.5 is the upper edge: image row 16 */
    CHECK(top[3] == 255 && px(over, 32, 14)[3] == 0, "y grows downwards: the square spans rows 16..47");
    Image half = raster_prop(m, flat(4, 4, 200, 20, 10, 128), 64, 1, Raster::Over);
    CHECK(near(px(half, 32, 32)[3], 128, 1.5f) && px(half, 32, 32)[0] == 200, "over: straight alpha kept (a%d)", px(half, 32, 32)[3]);

    /* additive: two copies of the square add up; black adds nothing */
    PropMesh two = m;
    two.tri.insert(two.tri.end(), m.tri.begin(), m.tri.end());
    Image add1 = raster_prop(m, flat(4, 4, 100, 0, 0, 128), 64, 1, Raster::Additive);
    Image add2 = raster_prop(two, flat(4, 4, 100, 0, 0, 128), 64, 1, Raster::Additive);
    CHECK(near(px(add1, 32, 32)[0], 50, 1.5f) && near(px(add2, 32, 32)[0], 100, 1.5f) && px(add2, 32, 32)[3] == 255 &&
              px(add2, 2, 2)[0] == 0 && px(add2, 2, 2)[3] == 255,
          "additive: colour x alpha summed (%d, %d), alpha 255, black outside", px(add1, 32, 32)[0], px(add2, 32, 32)[0]);

    /* uv wrap: a texture whose left half is red and right half blue, mapped with u 0..2 shows both twice */
    Image lr = flat(8, 1, 255, 0, 0, 255);
    for (int i = 4; i < 8; i++) lr.rgba[i * 4] = 0, lr.rgba[i * 4 + 2] = 255;
    Image wrap = raster_prop(square(1, 2), lr, 64, 1, Raster::Over);
    const uint8_t *q1 = px(wrap, 4, 32), *q2 = px(wrap, 20, 32), *q3 = px(wrap, 36, 32), *q4 = px(wrap, 52, 32);
    CHECK(q1[0] > 200 && q2[2] > 200 && q3[0] > 200 && q4[2] > 200, "uv wraps: red blue red blue across u 0..2");

    Image dot = flat(9, 9, 0, 0, 0, 255);
    dot.rgba[(4 * 9 + 4) * 4] = 255;
    Image glow = add_glow(dot, 1.5f, 2);
    CHECK(glow.w == 9 && px(glow, 4, 4)[0] == 255 && px(glow, 5, 4)[0] > 0 && px(glow, 0, 0)[0] < px(glow, 5, 4)[0] && px(glow, 5, 4)[3] == 255,
          "glow: the light spreads to its neighbours (%d), keeps its centre", px(glow, 5, 4)[0]);
}

static void test_bake() {
    ConeyArt art;
    art.wheel = square(0.9f);
    for (PropMesh &n : art.neon) n = square(0.5f);
    art.wheel_tex = flat(4, 4, 90, 90, 90, 255);
    art.neon_tex = flat(4, 4, 255, 80, 220, 255);
    art.sign = flat(8, 8, 255, 255, 0, 255);
    art.scene = make_scene(0);
    HomeBaked b = home_bake(art);
    CHECK(b.ok && b.wheel.w == HOME_ART_SIZE && b.neon[3].w == HOME_ART_SIZE && b.sign.w == 8 && b.scene.nodes.size() == 29,
          "bake: wheel and neon images, sign and scene kept");
    CHECK(px(b.neon[0], HOME_ART_SIZE / 2, HOME_ART_SIZE / 2)[0] > 100 && px(b.neon[0], 0, 0)[0] == 0 && px(b.neon[0], 0, 0)[3] == 255,
          "bake: neons are additive images (lit inside, opaque black outside)");
    ConeyArt none;
    HomeBaked nb = home_bake(none);
    CHECK(!nb.ok && !nb.err.empty(), "bake without the wheel: not ok, with a reason (%s)", nb.err.c_str());
}

static void test_motion() {
    CHECK(near(lamp_flicker(0), 1) && near(lamp_flicker(0.42 * 11), 0.35f) && near(lamp_flicker(0.44 * 11), 0.5f) &&
              near(lamp_flicker(0.78 * 11), 0.6f) && near(lamp_flicker(11 + 0.42 * 11), 0.35f) && near(lamp_flicker(0.425 * 11), 0.65f),
          "lamp: the prototype's flicker keyframes, every 11 s");
    float off, op;
    train_sweep(0, off, op);
    CHECK(near(op, 0), "train: dark between trains");
    train_sweep(0.88 * 16, off, op);
    CHECK(near(op, 0.5f) && near(off, 200, 0.5f), "train: lights sweep at 88%% (offset %.1f, opacity %.2f)", off, op);
    train_sweep(0.96 * 16, off, op);
    CHECK(near(op, 0.25f) && near(off, 950, 0.5f), "train: fading out at 96%% (offset %.1f, opacity %.2f)", off, op);
    train_sweep(16 + 0.88 * 16, off, op);
    CHECK(near(op, 0.5f), "train: every 16 s");

    CHECK(near(drip_scale(0, 0), 0.25f) && near(drip_scale(4.9, 0), 1) && near(drip_scale(6, 0), 1) && near(drip_scale(7, 0), 0.25f),
          "drip: 0.25 -> 1 over 70%% of 7 s, then holds");
    CHECK(drip_scale(1, 0) < drip_scale(2, 0) && drip_scale(2, 0) < drip_scale(3, 0), "drip: grows");
    CHECK(drip_scale(1, 0) < 0.25f + 0.75f * (1 / 4.9f), "drip: eases in (slow start)");
    CHECK(near(drip_scale(0, 1), drip_scale(1, 0)), "drip: delay shifts the cycle");

    float x0, y0, l0, x1, y1, l1, x2, y2, l2;
    rain_drop(3, 1.0, 800, 300, x0, y0, l0);
    rain_drop(3, 1.0, 800, 300, x1, y1, l1);
    rain_drop(3, 1.01, 800, 300, x2, y2, l2);
    CHECK(x0 == x1 && y0 == y1 && l0 == l1, "rain: deterministic");
    CHECK(y2 > y0 && x2 < x0 && l2 == l0, "rain: falls to the lower left");
    bool inside = true;
    for (int i = 0; i < RAIN_DROPS; i++)
        for (double t = 0; t < 5; t += 0.37) {
            float x, y, l;
            rain_drop(i, t, 800, 300, x, y, l);
            inside &= y >= -20 - 1e-3f && y <= 300 && x >= -1e-3f && x <= 800 + 120 && l >= 8 && l <= 20;
        }
    CHECK(inside, "rain: drops stay in the box (and its run-up)");
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0); /* every line out before a crash */
    test_angles();
    test_clock_and_wheel();
    test_neons();
    test_cart_bulbs();
    test_raster();
    test_bake();
    test_motion();
    if (failures) printf("%d check(s) failed\n", failures);
    else printf("all home scene checks passed\n");
    return failures ? 1 : 0;
}
