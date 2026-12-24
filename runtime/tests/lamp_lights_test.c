/* Game-independent test of the --lamp-lights options, the halo sprite -> light list building
 * (clustering, tracking: stable ids, fades, cap) and the falloff (src/lamp_lights.c). */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "../src/lamp_lights.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static LampSprite sprite(float x, float y, float z, float size, float r, float g, float b, float w) {
    LampSprite s = {{x, y, z}, size, {r, g, b}, w};
    return s;
}
static const LampLight *find_id(const LampLight *l, uint32_t n, uint32_t id) {
    for (uint32_t i = 0; i < n; i++)
        if (l[i].id == id) return &l[i];
    return NULL;
}

static void test_options(void) {
    LampLightsConfig c = LAMP_LIGHTS_DEFAULTS;
    CHECK(!c.on && c.strength == LAMP_STRENGTH_DEFAULT, "defaults: off, strength %.2f", c.strength);
    CHECK(lamp_lights_arg(&c, "--ssao", NULL) == 0 && !c.on, "other options are not consumed");
    CHECK(lamp_lights_arg(&c, "--lamp-lights", NULL) == 1 && c.on, "--lamp-lights turns it on");
    CHECK(lamp_lights_arg(&c, "--no-lamp-lights", NULL) == 1 && !c.on, "--no-lamp-lights turns it off");
    CHECK(lamp_lights_arg(&c, "--lamp-lights-strength", "2.5") == 2 && c.strength == 2.5f && !c.on, "strength sets the strength only");
    CHECK(lamp_lights_arg(&c, "--lamp-lights-strength", "0.1") == 2 && lamp_lights_arg(&c, "--lamp-lights-strength", "3") == 2 &&
              c.strength == 3.0f,
          "strength range 0.1-3");
    const char *bad[] = {"0", "-1", "3.5", "abc", "1x", "", "nan", NULL};
    for (int i = 0; i < 8; i++) {
        LampLightsConfig d = LAMP_LIGHTS_DEFAULTS;
        CHECK(lamp_lights_arg(&d, "--lamp-lights-strength", bad[i]) == -1 && d.strength == LAMP_STRENGTH_DEFAULT,
              "strength '%s' is rejected", bad[i] ? bad[i] : "(missing)");
    }
    /* --light-walls 0|1: on by default. */
    LampLightsConfig w = LAMP_LIGHTS_DEFAULTS;
    CHECK(w.walls == 1, "light walls on by default");
    CHECK(lamp_lights_arg(&w, "--light-walls", "0") == 2 && w.walls == 0 && !w.on, "--light-walls 0 turns them off only");
    CHECK(lamp_lights_arg(&w, "--light-walls", "1") == 2 && w.walls == 1, "--light-walls 1 turns them on");
    const char *badw[] = {"2", "on", "", "-1", NULL};
    for (int i = 0; i < 5; i++) {
        LampLightsConfig d = LAMP_LIGHTS_DEFAULTS;
        d.walls = 0;
        CHECK(lamp_lights_arg(&d, "--light-walls", badw[i]) == -1 && d.walls == 0, "light walls '%s' is rejected", badw[i] ? badw[i] : "(missing)");
    }
}

/* lamp_view_to_world: the inverse of the title's view (view = world x V, rows), so a world point
 * taken to the view and back is itself; a singular view fails. */
static void test_view_to_world(void) {
    /* A camera at (10, -4, 2) turned 30 degrees about z (z up stays the view's y; the view looks down -z). */
    const float c = cosf(0.5236f), s = sinf(0.5236f), eye[3] = {10, -4, 2};
    const float R[3][3] = {{c, 0, -s}, {s, 0, c}, {0, 1, 0}};   /* row k: world axis k in view coordinates */
    float v[16] = {0};
    for (int k = 0; k < 3; k++)
        for (int j = 0; j < 3; j++) v[4 * k + j] = R[k][j];
    for (int j = 0; j < 3; j++) v[12 + j] = -(eye[0] * R[0][j] + eye[1] * R[1][j] + eye[2] * R[2][j]);
    v[15] = 1;
    float tw[3][4];
    CHECK(lamp_view_to_world(v, tw) == 0, "the view inverts");
    const float w[3] = {3.5f, 7, -1.25f};
    float vw[3], back[3];
    for (int j = 0; j < 3; j++) vw[j] = w[0] * v[j] + w[1] * v[4 + j] + w[2] * v[8 + j] + v[12 + j];
    for (int r = 0; r < 3; r++) back[r] = tw[r][0] * vw[0] + tw[r][1] * vw[1] + tw[r][2] * vw[2] + tw[r][3];
    CHECK(fabsf(back[0] - w[0]) < 1e-4f && fabsf(back[1] - w[1]) < 1e-4f && fabsf(back[2] - w[2]) < 1e-4f, "world -> view -> world (%.4f %.4f %.4f)",
          back[0], back[1], back[2]);
    CHECK(fabsf(tw[0][3] - eye[0]) < 1e-4f && fabsf(tw[1][3] - eye[1]) < 1e-4f && fabsf(tw[2][3] - eye[2]) < 1e-4f, "the view origin is the eye");
    const float flat[16] = {1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    CHECK(lamp_view_to_world(flat, tw) == -1, "a singular view fails");
}

static void test_sprite(void) {
    const float q[4][3] = {{0, 0, 0}, {2, 0, 0}, {2, 0, 2}, {0, 0, 2}};
    const uint32_t warm[4] = {0x80FFC080u, 0x80FFC080u, 0x80FFC080u, 0x80FFC080u};
    LampSprite s;
    CHECK(lamp_sprite_quad(q, warm, 4, &s) == 0, "a lit quad is a sprite");
    CHECK(fabsf(s.pos[0] - 1) < 1e-5f && fabsf(s.pos[1]) < 1e-5f && fabsf(s.pos[2] - 1) < 1e-5f, "centre %.2f %.2f %.2f", s.pos[0], s.pos[1],
          s.pos[2]);
    CHECK(fabsf(s.size - 2) < 1e-5f, "size: largest extent %.2f", s.size);
    CHECK(fabsf(s.rgb[0] - 1) < 1e-3f && fabsf(s.rgb[1] - 192 / 255.0f) < 1e-3f && fabsf(s.rgb[2] - 128 / 255.0f) < 1e-3f, "colour %.3f %.3f %.3f",
          s.rgb[0], s.rgb[1], s.rgb[2]);
    CHECK(fabsf(s.weight - 128 / 255.0f) < 1e-3f, "weight: alpha x brightest channel %.3f", s.weight);
    const uint32_t dim[4] = {0x05FFFFFFu, 0x05FFFFFFu, 0x05FFFFFFu, 0x05FFFFFFu};
    CHECK(lamp_sprite_quad(q, dim, 4, &s) == -1, "a faded quad is no light");
    const uint32_t black[4] = {0xFF000000u, 0xFF000000u, 0xFF000000u, 0xFF000000u};
    CHECK(lamp_sprite_quad(q, black, 4, &s) == -1, "a black quad is no light");
    const uint32_t haze[4] = {0x96515356u, 0x96515356u, 0x96515356u, 0x96515356u};   /* level51 haze plume: grey, alpha 150 */
    CHECK(lamp_sprite_quad(q, haze, 4, &s) == -1, "haze is no light");
    const uint32_t smoke[4] = {0xE0808080u, 0xE0808080u, 0xE0808080u, 0xE0808080u};   /* grey 128, alpha 224: peak 0.5 */
    CHECK(lamp_sprite_quad(q, smoke, 4, &s) == -1, "grey smoke is no light");
    const uint32_t cone[4] = {0x80FFFFFFu, 0x80FFFFFFu, 0x80FFFFFFu, 0x80FFFFFFu};   /* light cone: white, alpha 128 */
    const float small[4][3] = {{0, 0, 0}, {0.65f, 0, 0}, {0.65f, 0.65f, 0}, {0, 0.65f, 0}};
    CHECK(lamp_sprite_quad(small, cone, 4, &s) == 0, "a light cone on the ground is a light");
    const float spark[4][3] = {{0, 0, 0}, {0.1f, 0, 0}, {0.1f, 0.1f, 0}, {0, 0.1f, 0}};
    const uint32_t white[4] = {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};
    CHECK(lamp_sprite_quad(spark, white, 4, &s) == -1, "a spark is no light");
    const float pt[4][3] = {{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}};
    CHECK(lamp_sprite_quad(pt, warm, 4, &s) == -1, "a degenerate quad is no light");
    CHECK(lamp_sprite_quad(q, warm, 2, &s) == -1 && lamp_sprite_quad(q, warm, 7, &s) == -1, "3-6 vertices only");
}

static void test_cluster(void) {
    /* Two quads of one lamp (halo and cone, overlapping), one lamp far away. */
    LampSprite s[3] = {sprite(0, 0, 3, 1, 1, 0.8f, 0.5f, 0.6f), sprite(10, 0, 3, 1, 0, 0, 1, 0.5f), sprite(0.4f, 0, 3, 0.5f, 1, 0.8f, 0.5f, 0.2f)};
    uint32_t n = lamp_cluster(s, 3);
    CHECK(n == 2, "dedup: 3 quads of 2 lamps -> %u", n);
    int a = fabsf(s[0].pos[0]) < 1 ? 0 : 1, b = 1 - a;
    CHECK(fabsf(s[a].pos[0] - 0.1f) < 1e-4f, "merged centre weighted by weight %.3f", s[a].pos[0]);
    CHECK(fabsf(s[a].weight - 0.8f) < 1e-5f && fabsf(s[a].size - 1) < 1e-5f, "merged weight %.2f (sum), size %.2f (largest)", s[a].weight, s[a].size);
    CHECK(fabsf(s[a].rgb[0] - 1) < 1e-5f && fabsf(s[a].rgb[1] - 0.8f) < 1e-5f, "merged colour kept");
    CHECK(fabsf(s[b].pos[0] - 10) < 1e-5f && s[b].weight == 0.5f, "the far lamp stays alone");
    /* Order independence. */
    LampSprite r[3] = {sprite(0.4f, 0, 3, 0.5f, 1, 0.8f, 0.5f, 0.2f), sprite(10, 0, 3, 1, 0, 0, 1, 0.5f), sprite(0, 0, 3, 1, 1, 0.8f, 0.5f, 0.6f)};
    CHECK(lamp_cluster(r, 3) == 2, "order-independent count");
    CHECK(lamp_cluster(s, 0) == 0, "empty");
}

static void test_radius_falloff(void) {
    CHECK(lamp_radius(1) == LAMP_RADIUS_SCALE, "radius from size %.2f", lamp_radius(1));
    CHECK(lamp_radius(0.001f) == LAMP_RADIUS_MIN && lamp_radius(1000) == LAMP_RADIUS_MAX, "radius clamped");
    CHECK(fabsf(lamp_falloff(0, 4) - 1) < 1e-6f, "falloff 1 at the light");
    CHECK(lamp_falloff(4, 4) == 0 && lamp_falloff(5, 4) == 0, "0 at and beyond the radius");
    float prev = 2;
    int mono = 1;
    for (int i = 0; i <= 100; i++) {
        float f = lamp_falloff(4 * i / 100.0f, 4);
        mono &= f <= prev && f >= 0;
        prev = f;
    }
    CHECK(mono, "monotonic, never negative");
    CHECK(lamp_falloff(3.96f, 4) < 1e-3f, "smooth to zero at the edge (%.5f)", lamp_falloff(3.96f, 4));
    const float x = 0.5f, e = (1 - x * x) * (1 - x * x) / (1 + LAMP_FALLOFF_K * x * x);
    CHECK(fabsf(lamp_falloff(2, 4) - e) < 1e-6f, "formula at half the radius %.4f vs %.4f", lamp_falloff(2, 4), e);
    CHECK(lamp_falloff(1, 0) == 0, "no radius: no light");
}

static void test_track(void) {
    LampTracker k;
    lamp_tracker_reset(&k);
    const float eye[3] = {0, 0, 0};
    LampLight out[LAMP_MAX_LIGHTS];
    LampSprite s[2] = {sprite(5, 0, 3, 1, 1, 0.8f, 0.5f, 0.6f), sprite(-5, 0, 3, 1, 0, 0, 1, 0.5f)};
    uint32_t n = lamp_track_update(&k, s, 2, eye, out, LAMP_MAX_LIGHTS, NULL, NULL);
    CHECK(n == 0, "new lights start at level 0 (fade in): %u", n);
    n = lamp_track_update(&k, s, 2, eye, out, LAMP_MAX_LIGHTS, NULL, NULL);
    CHECK(n == 2, "then they show: %u", n);
    const uint32_t id0 = out[0].id, id1 = out[1].id;
    CHECK(id0 != id1, "distinct ids");
    const float i1 = out[0].intensity;
    n = lamp_track_update(&k, s, 2, eye, out, LAMP_MAX_LIGHTS, NULL, NULL);
    CHECK(n == 2 && out[0].intensity > i1, "fading in (%.3f -> %.3f)", i1, out[0].intensity);
    /* Stability: the halo jitters a little (particle motion) and the order of sprites changes. */
    for (int f = 0; f < 20; f++) {
        LampSprite j[2] = {sprite(-5 + 0.05f * (f & 1), 0, 3, 1, 0, 0, 1, 0.5f), sprite(5 - 0.05f * (f & 1), 0, 3.02f, 1.1f, 1, 0.8f, 0.5f, 0.6f)};
        n = lamp_track_update(&k, j, 2, eye, out, LAMP_MAX_LIGHTS, NULL, NULL);
    }
    const LampLight *a = find_id(out, n, id0), *b = find_id(out, n, id1);
    CHECK(n == 2 && a && b, "same ids after jitter and reordering");
    CHECK(a && b && fabsf(fabsf(a->pos[0]) - 5) < 0.1f && fabsf(fabsf(b->pos[0]) - 5) < 0.1f && a->pos[0] * b->pos[0] < 0, "positions kept");
    CHECK(a && fabsf(a->intensity - (a->pos[0] > 0 ? 0.6f : 0.5f)) < 0.02f, "full intensity reached %.3f", a ? a->intensity : -1);
    CHECK(b && fabsf(b->radius - lamp_radius(b->pos[0] > 0 ? 1.1f : 1)) < 0.05f, "radius from size %.2f", b ? b->radius : -1);
    /* One lamp's halo vanishes for a frame (culled particle): fades, keeps its id, comes back. */
    const uint32_t lost = a && a->pos[0] > 0 ? id1 : id0;   /* s[0] is the lamp at +5: the one at -5 goes */
    n = lamp_track_update(&k, s, 1, eye, out, LAMP_MAX_LIGHTS, NULL, NULL);
    const LampLight *fl = find_id(out, n, lost);
    CHECK(n == 2 && fl && fl->intensity < 0.5f && fl->intensity > 0.3f, "a missing light fades instead of popping (n %u, %.3f)", n,
          fl ? fl->intensity : -1);
    n = lamp_track_update(&k, s, 2, eye, out, LAMP_MAX_LIGHTS, NULL, NULL);
    CHECK(n == 2 && find_id(out, n, id0) && find_id(out, n, id1), "and keeps its id when it comes back");
    /* Gone for good: dropped after fading out. */
    for (int f = 0; f < 12; f++) n = lamp_track_update(&k, s, 1, eye, out, LAMP_MAX_LIGHTS, NULL, NULL);
    CHECK(n == 1 && k.n == 1, "dropped after fading out (n %u, tracks %u)", n, k.n);
    /* A new sprite elsewhere gets a new id. */
    LampSprite c = sprite(0, 20, 3, 1, 1, 1, 1, 0.5f);
    lamp_track_update(&k, &c, 1, eye, out, LAMP_MAX_LIGHTS, NULL, NULL);
    n = lamp_track_update(&k, &c, 1, eye, out, LAMP_MAX_LIGHTS, NULL, NULL);
    const LampLight *nl = NULL;
    for (uint32_t i = 0; i < n; i++)
        if (fabsf(out[i].pos[1] - 20) < 1e-3f) nl = &out[i];
    CHECK(nl && nl->id != id0 && nl->id != id1, "a new light gets a new id (%u)", nl ? nl->id : 0);
}

/* in_view for the hold test: everything with x > 0 is on screen. */
static int right_half(const float pos[3], void *ctx) {
    (void)ctx;
    return pos[0] > 0;
}
static void test_hold(void) {
    LampTracker k;
    lamp_tracker_reset(&k);
    const float eye[3] = {0, 0, 0};
    LampLight out[LAMP_MAX_LIGHTS];
    LampSprite s[2] = {sprite(5, 0, 3, 1, 1, 1, 1, 1), sprite(-5, 0, 3, 1, 1, 1, 1, 1)};
    uint32_t n = 0;
    for (int f = 0; f < 10; f++) n = lamp_track_update(&k, s, 2, eye, out, LAMP_MAX_LIGHTS, right_half, NULL);
    CHECK(n == 2, "two lights (%u)", n);
    /* Both halos are gone: the one on screen fades, the one off screen (the title draws no halo
     * there) still lights what is on screen near it, unchanged. */
    for (int f = 0; f < 12; f++) n = lamp_track_update(&k, s, 0, eye, out, LAMP_MAX_LIGHTS, right_half, NULL);
    CHECK(n == 1 && out[0].pos[0] < 0 && fabsf(out[0].intensity - 1) < 1e-3f, "off screen: held (n %u, x %.1f, %.2f)", n, n ? out[0].pos[0] : 0,
          n ? out[0].intensity : 0);
    for (int f = 0; f < LAMP_HOLD; f++) n = lamp_track_update(&k, s, 0, eye, out, LAMP_MAX_LIGHTS, right_half, NULL);
    CHECK(n == 0, "but not forever (LAMP_HOLD frames, then it fades: %u)", n);
}

static void test_cap(void) {
    LampTracker k;
    lamp_tracker_reset(&k);
    const float eye[3] = {0, 0, 0};
    LampLight out[LAMP_MAX_LIGHTS];
    enum { N = 60 };
    LampSprite s[N];
    for (int i = 0; i < N; i++) s[i] = sprite(3.0f * (i + 1), 0, 0, 1, 1, 1, 1, 0.5f);   /* farther and farther */
    uint32_t n = 0;
    for (int f = 0; f < 10; f++) n = lamp_track_update(&k, s, N, eye, out, LAMP_MAX_LIGHTS, NULL, NULL);
    CHECK(n == LAMP_MAX_LIGHTS, "cap: %u of %d lights", n, N);
    float far = 0;
    for (uint32_t i = 0; i < n; i++) far = out[i].pos[0] > far ? out[i].pos[0] : far;
    CHECK(far <= 3.0f * LAMP_MAX_LIGHTS + 0.01f, "the nearest are kept (farthest %.1f)", far);
    CHECK(lamp_track_update(&k, s, N, eye, out, 4, NULL, NULL) == 4, "a smaller cap");
    /* Hysteresis: two equal lights at nearly the same priority, cap 1: the shown one stays. */
    lamp_tracker_reset(&k);
    LampSprite two[2] = {sprite(10, 0, 0, 1, 1, 1, 1, 0.5f), sprite(-10, 0, 0, 1, 1, 1, 1, 0.5f)};
    for (int f = 0; f < 10; f++) n = lamp_track_update(&k, two, 2, eye, out, 1, NULL, NULL);
    const uint32_t shown = out[0].id;
    int flips = 0;
    for (int f = 0; f < 20; f++) {
        float e2[3] = {(f & 1) ? 0.3f : -0.3f, 0, 0};   /* the camera sways between them */
        n = lamp_track_update(&k, two, 2, e2, out, 1, NULL, NULL);
        flips += n == 1 && out[0].id != shown;
    }
    CHECK(flips == 0, "the shown light is kept against a near tie (%d flips)", flips);
    /* A lamp whose halo and glow merged (weight 1.3): its light is no brighter than one opaque halo. */
    lamp_tracker_reset(&k);
    LampSprite hot = sprite(4, 0, 0, 1, 1, 1, 1, 1.3f);
    for (int f = 0; f < 10; f++) n = lamp_track_update(&k, &hot, 1, eye, out, LAMP_MAX_LIGHTS, NULL, NULL);
    CHECK(n == 1 && out[0].intensity <= 1.0f + 1e-6f, "intensity capped at 1 (%.2f)", n ? out[0].intensity : -1);
    /* Too many sprites for the tracker: no overflow. */
    static LampSprite many[LAMP_TRACK_MAX + 40];
    for (int i = 0; i < LAMP_TRACK_MAX + 40; i++) many[i] = sprite(3.0f * i, 50, 0, 1, 1, 1, 1, 0.5f);
    lamp_track_update(&k, many, LAMP_TRACK_MAX + 40, eye, out, LAMP_MAX_LIGHTS, NULL, NULL);
    CHECK(k.n <= LAMP_TRACK_MAX, "tracks bounded (%u)", k.n);
}


/* --lamp-flicker: the option, which lamps flicker, the curve and the
 * spots that carry a lamp's flicker to its light, level light and halo. */
static void test_flicker_options(void) {
    LampLightsConfig c = LAMP_LIGHTS_DEFAULTS;
    CHECK(!c.flicker, "flicker: off by default");
    CHECK(lamp_lights_arg(&c, "--lamp-flicker", NULL) == 1 && c.flicker && !c.on, "--lamp-flicker turns the flicker on only");
    CHECK(lamp_lights_arg(&c, "--no-lamp-flicker", NULL) == 1 && !c.flicker, "--no-lamp-flicker turns it off");
    CHECK(lamp_lights_arg(&c, "--lamp-flickers", NULL) == 0, "flicker: a near name is not consumed");
}

/* A position on the grid whose lamp is picked (want 1) or not (want 0), the k-th of them. */
static void grid_lamp(int want, int k, float pos[3]) {
    for (int i = 0;; i++) {
        pos[0] = 3.0f * (i % 97) + 0.5f, pos[1] = 3.0f * (i / 97) + 0.5f, pos[2] = 4.5f;
        if (lamp_flicker_chosen(lamp_flicker_seed(pos)) == want && k-- == 0) return;
    }
}

static void test_flicker_choice(void) {
    int picked = 0, n = 0;
    for (int x = 0; x < 80; x++)
        for (int y = 0; y < 50; y++, n++) {
            const float p[3] = {2.5f * x + 0.3f, 2.5f * y + 0.3f, 5.2f};
            const uint32_t s = lamp_flicker_seed(p);
            CHECK(s == lamp_flicker_seed(p), "flicker: the seed is deterministic");
            picked += lamp_flicker_chosen(s);
        }
    const float share = (float)picked / n;
    CHECK(share > 0.09f && share < 0.16f, "flicker: about 1 in 8 lamps picked (%.3f of %d)", share, n);
    const float a[3] = {10.2f, 20.3f, 4.1f}, b[3] = {10.7f, 20.9f, 4.6f};   /* the same cell */
    CHECK(lamp_flicker_seed(a) == lamp_flicker_seed(b), "flicker: a lamp's seed is its cell's");
    float q[3];
    grid_lamp(0, 0, q);
    float maxd = 0;
    for (int i = 0; i < 20000; i++) maxd = fmaxf(maxd, fabsf(lamp_flicker(lamp_flicker_seed(q), i * 0.037) - 1.0f));
    CHECK(maxd == 0, "flicker: a lamp not picked stays at 1 (max diff %.4f)", maxd);
}

static void test_flicker_curve(void) {
    int seeds = 0, stutters = 0;
    float diff = 0;
    for (int k = 0; k < 6; k++) {
        float p[3];
        grid_lamp(1, k, p);
        const uint32_t s = lamp_flicker_seed(p);
        seeds++;
        /* 30 minutes at 1 kHz */
        const int N = 30 * 60 * 1000;
        float lo = 2, hi = -1, maxstep = 0, prev = lamp_flicker(s, 0);
        int below = 0, dips = 0, in_dip = 0, max_per_s = 0, deep_long = 0;
        int window[1000] = {0}, per_s = 0;   /* deep dips started in the last second (1 ms bins) */
        for (int i = 0; i < N; i++) {
            const double t = i / 1000.0;
            const float f = lamp_flicker(s, t);
            lo = fminf(lo, f), hi = fmaxf(hi, f);
            maxstep = fmaxf(maxstep, fabsf(f - prev));
            prev = f;
            below += f < 0.9f;
            per_s -= window[i % 1000];
            window[i % 1000] = 0;
            if (!in_dip && f < 0.6f) in_dip = 1, dips++, window[i % 1000] = 1, per_s++;
            else if (in_dip && f > 0.8f) in_dip = 0;
            if (per_s > max_per_s) max_per_s = per_s;
            deep_long += f < 0.6f;
            if (k < 2 && i % 7 == 0) diff += fabsf(f - lamp_flicker(lamp_flicker_seed((float[3]){p[0] + 30, p[1], p[2]}), t));
        }
        CHECK(lo >= LAMP_FLICKER_MIN - 1e-6f && hi <= 1.0f + 1e-6f, "flicker %d: within [min, 1] (%.3f .. %.3f)", k, lo, hi);
        CHECK(hi - lo > 0.3f, "flicker %d: it does dip (%.3f .. %.3f)", k, lo, hi);
        CHECK(maxstep < 0.06f, "flicker %d: continuous, no jump between frames at any rate (max 1 ms step %.3f)", k, maxstep);
        CHECK((float)below / N < 0.08f, "flicker %d: mostly steady (%.1f%% of the time under 0.9)", k, 100.0f * below / N);
        CHECK(max_per_s <= 3, "flicker %d: at most 3 deep dips in any second (%d)", k, max_per_s);
        CHECK(dips > 100 && dips < 1200, "flicker %d: occasional deep dips (%d in 30 min)", k, dips);
        CHECK((float)deep_long / N < 0.02f, "flicker %d: deep dips are brief (%.2f%% of the time)", k, 100.0f * deep_long / N);
        /* a stutter: 3 deep dips within 1.2 s */
        int st = 0;
        for (double t0 = 0; t0 < 1800 && !st; t0 += LAMP_FLICKER_SLOT_S) {
            int d = 0, in = 0;
            for (double t = t0; t < t0 + LAMP_FLICKER_SLOT_S; t += 0.002) {
                const float f = lamp_flicker(s, t);
                if (!in && f < 0.6f) in = 1, d++;
                else if (in && f > 0.8f) in = 0;
            }
            st = d >= LAMP_FLICKER_STUTTER_DIPS;
        }
        stutters += st;
    }
    CHECK(stutters >= seeds - 1, "flicker: the rare stutter shows up within 30 minutes (%d of %d lamps)", stutters, seeds);
    CHECK(diff > 50, "flicker: two lamps do not dip in step (%.1f)", diff);
    /* frame-rate independent: a pure function of the time */
    float p[3];
    grid_lamp(1, 0, p);
    const uint32_t s = lamp_flicker_seed(p);
    int same = 1;
    for (int i = 0; i < 9000; i++) same &= lamp_flicker(s, i / 30.0) == lamp_flicker(s, (2 * i) / 60.0);
    CHECK(same, "flicker: 30 and 60 fps see the same curve");
    CHECK(lamp_flicker(s, 3.6e6) >= LAMP_FLICKER_MIN && lamp_flicker(s, 3.6e6) <= 1, "flicker: bounded after an hour");
}

static void test_flicker_spots(void) {
    LampFlicker f;
    lamp_flicker_reset(&f);
    float on[3], off[3];
    grid_lamp(1, 0, on);
    grid_lamp(0, 0, off);
    LampLight l[3] = {{{on[0], on[1], on[2]}, 6, {1, 1, 1}, 1, 7}, {{off[0], off[1], off[2]}, 6, {1, 1, 1}, 1, 8},
                      {{on[0] + 0.2f, on[1], on[2]}, 6, {1, 1, 1}, 0.5f, 7}};
    lamp_flicker_update(&f, l, 2);
    CHECK(f.n == 1, "spots: only the picked lamp (%u)", f.n);
    const uint32_t seed = lamp_flicker_seed(on);
    double t = -1;   /* a moment of a dip */
    for (int i = 0; i < 600000 && t < 0; i++)
        if (lamp_flicker(seed, i / 1000.0) < 0.6f) t = i / 1000.0;
    CHECK(t >= 0, "spots: the picked lamp dips within 10 minutes");
    const float want = lamp_flicker(seed, t);
    CHECK(fabsf(lamp_flicker_at(&f, on, t) - want) < 1e-6f, "spots: the lamp's own point has its factor");
    const float near[3] = {on[0] + 1.5f, on[1] - 1, on[2] - 0.5f};   /* a level light of the same lamp */
    CHECK(fabsf(lamp_flicker_at(&f, near, t) - want) < 1e-6f, "spots: a point within reach follows the lamp");
    const float far[3] = {on[0] + 20, on[1], on[2]};
    CHECK(lamp_flicker_at(&f, far, t) == 1.0f && lamp_flicker_at(&f, off, t) == 1.0f, "spots: elsewhere 1");
    LampLight a[2] = {l[0], l[1]};
    lamp_flicker_apply(&f, a, 2, t);
    CHECK(fabsf(a[0].intensity - want) < 1e-6f && a[1].intensity == 1.0f, "apply: the picked lamp's intensity x factor (%.3f), the other unchanged",
          a[0].intensity);
    /* the seed stays with the id: the same light moved into the next cell keeps flickering */
    LampLight moved = l[0];
    moved.pos[0] = floorf(on[0] / LAMP_FLICKER_CELL) * LAMP_FLICKER_CELL + 1.01f * LAMP_FLICKER_CELL;
    lamp_flicker_update(&f, &moved, 1);
    CHECK(f.n == 1 && f.s[0].seed == seed, "spots: a light keeps its seed by id when its centre crosses a cell");
    lamp_flicker_update(&f, NULL, 0);
    CHECK(f.n == 0 && lamp_flicker_at(&f, on, t) == 1.0f, "spots: none without lights");
    /* the cache holds more ids than a frame's lights: an old id is dropped only after LAMP_TRACK_MAX others */
    for (uint32_t i = 0; i < 3 * LAMP_TRACK_MAX; i++) {
        LampLight x = {{off[0], off[1], off[2]}, 6, {1, 1, 1}, 1, 1000 + i};
        lamp_flicker_update(&f, &x, 1);
    }
    CHECK(f.nids == LAMP_TRACK_MAX, "spots: the id cache is bounded (%u)", f.nids);
}

int main(void) {
    test_options();
    test_sprite();
    test_view_to_world();
    test_cluster();
    test_radius_falloff();
    test_track();
    test_hold();
    test_cap();
    test_flicker_options();
    test_flicker_choice();
    test_flicker_curve();
    test_flicker_spots();
    if (fails) {
        printf("%d FAILED\n", fails);
        return 1;
    }
    printf("ALL OK\n");
    return 0;
}
