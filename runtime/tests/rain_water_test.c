/* Game-independent test of --rain-water and --wet-footprints (src/rain_water.c): the option parser,
 * the drip edges found in a top-down map, the drips (bounded, a pure function of the clock, falling
 * then splashing, faded by the rain and the distance), the puddle noise, the walkers' prints (only
 * out of a puddle, alternating sides, drying, the same at 30 and 60 Hz, bounded pool), their fade and
 * draws, and the atlases. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/rain_water.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void test_options(void) {
    RainWaterConfig c = RAIN_WATER_DEFAULTS;
    CHECK(!c.water && !c.footprints, "defaults: both off");
    CHECK(rain_water_arg(&c, "--rain-hd") == 0 && !c.water, "other options are not consumed");
    CHECK(rain_water_arg(&c, "--rain-water") == 1 && c.water && !c.footprints, "--rain-water turns the water on only");
    CHECK(rain_water_arg(&c, "--wet-footprints") == 1 && c.footprints && c.water, "--wet-footprints turns the prints on");
    CHECK(rain_water_arg(&c, "--no-rain-water") == 1 && !c.water && c.footprints, "--no-rain-water turns the water off only");
    CHECK(rain_water_arg(&c, "--no-wet-footprints") == 1 && !c.footprints, "--no-wet-footprints turns the prints off");
    CHECK(rain_water_arg(&c, "--rain-water=1") == 0, "no value form");
}

/* A 24 x 24 map of 0.5 m cells at the origin: ground at z 0 everywhere, an awning 2.6 m up over
 * columns 6-9 (the ground under it as the second layer), a tall wall top (12 m) over column 16, a
 * kerb (0.15 m) over column 20. */
#define MW 24
static uint16_t texels[MW * MW * 2];
static MatMap test_map(void) {
    MatMap m = {MW, MW, 0, 0, 0.5f, -1.0f, 0.01f, texels, 0};
    const uint16_t ground = (uint16_t)(MAT_ASPHALT << 12 | (uint16_t)(1 + 100));   /* z = -1 + 100 x 0.01 = 0 */
    for (int y = 0; y < MW; y++)
        for (int x = 0; x < MW; x++) {
            uint16_t top = ground, second = 0;
            if (x >= 6 && x <= 9) top = (uint16_t)(MAT_METAL << 12 | (1 + 360)), second = ground;   /* z 2.6 */
            if (x == 16) top = (uint16_t)(MAT_BRICK << 12 | (1 + 1300));                             /* z 12 */
            if (x == 20) top = (uint16_t)(MAT_CONCRETE << 12 | (1 + 115));                           /* z 0.15 */
            texels[2 * (y * MW + x)] = top, texels[2 * (y * MW + x) + 1] = second;
        }
    return m;
}

static void test_edges(void) {
    MatMap m = test_map();
    static RwEdge e[256];
    const uint32_t n = rw_drip_edges(&m, e, 256);
    CHECK(n == 2 * MW, "the awning's two long edges drip: %u edges (want %d)", n, 2 * MW);
    int left = 0, right = 0;
    for (uint32_t i = 0; i < n; i++) {
        CHECK(fabsf(e[i].p[2] - 2.6f) < 0.02f && fabsf(e[i].ground) < 0.02f, "edge %u at z %.2f over ground %.2f", i, e[i].p[2], e[i].ground);
        CHECK(fabsf(e[i].t[0]) < 1e-4f && fabsf(fabsf(e[i].t[1]) - 1) < 1e-4f && fabsf(e[i].len - 0.5f) < 1e-4f, "edge %u along y, a cell long", i);
        if (fabsf(e[i].p[0] - (3.0f - RW_DRIP_OUT)) < 1e-3f) left++;
        if (fabsf(e[i].p[0] - (5.0f + RW_DRIP_OUT)) < 1e-3f) right++;
    }
    CHECK(left == MW && right == MW, "drip lines just outside the awning: %d left, %d right", left, right);
    CHECK(rw_drip_edges(&m, e, 10) == 10, "the cap holds");
    uint32_t seeds_differ = 0;
    for (uint32_t i = 1; i < n; i++) seeds_differ += e[i].seed != e[0].seed;
    CHECK(seeds_differ == n - 1, "every edge has its own seed");
    MatMap empty = {0};
    CHECK(rw_drip_edges(&empty, e, 256) == 0, "no map, no edges");
    CHECK(rw_map_covered(&m, 4.0f, 3.0f, 0.0f), "under the awning: covered");
    CHECK(!rw_map_covered(&m, 2.0f, 3.0f, 0.0f) && !rw_map_covered(&m, 10.2f, 3.0f, 0.0f), "open ground and a kerb: not covered");
    CHECK(!rw_map_covered(&m, -5.0f, 3.0f, 0.0f) && !rw_map_covered(NULL, 4.0f, 3.0f, 0.0f), "outside the map or without one: not covered");
    CHECK(!rw_map_covered(&m, 4.0f, 3.0f, 2.6f), "on the awning itself: not covered");
}

static int count_kind(const FfxDraw *d, int n, int kind) {
    int k = 0;
    for (int i = 0; i < n; i++) k += d[i].kind == kind;
    return k;
}

static void test_drips(void) {
    MatMap m = test_map();
    static RwEdge e[256];
    const uint32_t n = rw_drip_edges(&m, e, 256);
    const float eye[3] = {4, 6, 1.7f};
    static FfxDraw d[RW_DRIP_DRAW_MAX], d2[RW_DRIP_DRAW_MAX];
    int max_n = 0, falls = 0, splats = 0, drops = 0;
    for (int f = 0; f < 600; f++) {   /* 10 s at 60 Hz */
        const double t = 50.0 + f / 60.0;
        const int k = rw_drips(e, n, eye, t, 1.0f, d, RW_DRIP_DRAW_MAX);
        CHECK(k >= 0 && k <= RW_DRIP_DRAW_MAX, "bounded: %d", k);
        if (k > max_n) max_n = k;
        falls += count_kind(d, k, FFX_SPARK), splats += count_kind(d, k, FFX_SPLAT), drops += count_kind(d, k, FFX_DROP);
        for (int i = 0; i < k; i++) {
            CHECK(d[i].p[2] >= -0.01f && d[i].p[2] <= 2.61f, "draw %d between the ground and the edge: z %.2f", i, d[i].p[2]);
            CHECK((d[i].color >> 24) > 0, "visible draws only");
            if (d[i].kind == FFX_SPLAT) CHECK(fabsf(d[i].p[2]) < 0.05f, "rings lie on the ground: z %.3f", d[i].p[2]);
        }
        /* a pure function of the clock: the same t gives the same draws whatever came before */
        const int k2 = rw_drips(e, n, eye, t, 1.0f, d2, RW_DRIP_DRAW_MAX);
        CHECK(k2 == k && !memcmp(d, d2, (size_t)k * sizeof d[0]), "same t, same draws");
    }
    CHECK(falls > 0 && splats > 0 && drops > 0, "drops fall (%d), splash (%d rings, %d droplets)", falls, splats, drops);
    CHECK(max_n <= RW_DRIP_DRAW_MAX, "max %d", max_n);
    /* a drop falls: the streaks of one edge move down from frame to frame until they land */
    RwEdge one = e[0];   /* an edge that drips (RW_DRIP_SHARE of them do) */
    for (uint32_t i = 0, found = 0; i < n && !found; i++)
        for (int f = 0; f < 180 && !found; f++) {
            const int k = rw_drips(&e[i], 1, eye, 80.0 + f / 60.0, 1.0f, d, RW_DRIP_DRAW_MAX);
            if (count_kind(d, k, FFX_SPARK)) one = e[i], found = 1;
        }
    int down = 0, up = 0;
    float prev = 1e9f;
    for (int f = 0; f < 240; f++) {
        const int k = rw_drips(&one, 1, eye, 80.0 + f / 240.0, 1.0f, d, RW_DRIP_DRAW_MAX);
        float lo = 1e9f;
        for (int i = 0; i < k; i++)
            if (d[i].kind == FFX_SPARK && d[i].p[2] < lo) lo = d[i].p[2];
        if (lo < 1e8f && prev < 1e8f) { if (lo < prev) down++; else up++; }
        prev = lo < 1e8f ? lo : 1e9f;
    }
    CHECK(down > 3 * up, "the lowest drop moves down (%d) more often than a new one starts (%d)", down, up);
    /* the rain's level and the distance fade them */
    CHECK(rw_drips(e, n, eye, 60.0, 0.0f, d, RW_DRIP_DRAW_MAX) == 0, "no rain, no drips");
    const float far_eye[3] = {4, 6 + RW_DRIP_RANGE + 20, 1.7f};
    CHECK(rw_drips(e, n, far_eye, 60.0, 1.0f, d, RW_DRIP_DRAW_MAX) == 0, "nothing beyond the range");
    int ka = 0, kb = 0;
    unsigned sa = 0, sb = 0;
    for (int f = 0; f < 120; f++) {
        ka = rw_drips(e, n, eye, 60.0 + f / 60.0, 1.0f, d, RW_DRIP_DRAW_MAX);
        for (int i = 0; i < ka; i++) sa += d[i].color >> 24;
        kb = rw_drips(e, n, eye, 60.0 + f / 60.0, 0.5f, d, RW_DRIP_DRAW_MAX);
        for (int i = 0; i < kb; i++) sb += d[i].color >> 24;
    }
    CHECK(sb < sa * 0.6 && sb > sa * 0.4, "half the rain, half the alpha: %u vs %u", sb, sa);
    /* at most RW_DRIP_ACTIVE edges drip: many edges at one spot give a bounded count */
    static RwEdge many[1000];
    for (int i = 0; i < 1000; i++) many[i] = e[0], many[i].seed = (uint32_t)i * 2654435761u;
    for (int f = 0; f < 60; f++) {
        const int k = rw_drips(many, 1000, eye, 70.0 + f / 60.0, 1.0f, d, RW_DRIP_DRAW_MAX);
        CHECK(k <= RW_DRIP_DRAW_MAX, "many edges, bounded: %d", k);
    }
    CHECK(rw_drips(e, n, eye, 60.0, 1.0f, d, 5) <= 5, "the cap holds");
}

static void test_puddle(void) {
    int in = 0, tot = 0;
    float lo = 1, hi = 0;
    for (int y = 0; y < 200; y++)
        for (int x = 0; x < 200; x++) {
            const float v = rw_puddle(x * 0.37f - 30, y * 0.41f + 12);
            if (v < lo) lo = v;
            if (v > hi) hi = v;
            in += v >= RW_PUD_T, tot++;
        }
    CHECK(lo >= 0 && hi <= 1, "noise in 0-1: %.3f-%.3f", lo, hi);
    CHECK(in > tot / 50 && in < tot / 3, "a few puddles: %.1f %% of the ground", 100.0 * in / tot);
    CHECK(rw_puddle(3.3f, -7.1f) == rw_puddle(3.3f, -7.1f), "deterministic");
    /* continuous: neighbouring points differ little */
    float jump = 0;
    for (int i = 0; i < 1000; i++) jump = fmaxf(jump, fabsf(rw_puddle(i * 0.05f, 2.0f) - rw_puddle(i * 0.05f + 0.01f, 2.0f)));
    CHECK(jump < 0.05f, "smooth: %.3f", jump);
}

/* Walks a character from x = 0 to x = len along y = 0 at speed m/s, in steps of 1/hz s; the first
 * `puddle` metres in a puddle. Returns the prints laid. */
static int walk(RwPrints *pool, float len, float speed, int hz, float puddle) {
    RwWalker w;
    memset(&w, 0, sizeof w);
    int laid = 0;
    const int frames = (int)(len / speed * (float)hz) + 1;
    for (int f = 0; f <= frames; f++) {
        float x = speed * (float)f / (float)hz;
        if (x > len) x = len;
        const float pos[3] = {x, 0, 0};
        laid += rw_walk(&w, pos, x < puddle, 10.0 + (double)f / hz, pool);
    }
    return laid;
}

static void test_walk(void) {
    static RwPrints a, b;
    memset(&a, 0, sizeof a), memset(&b, 0, sizeof b);
    const int na = walk(&a, 20, 1.6f, 60, 1.0f), nb = walk(&b, 20, 1.6f, 30, 1.0f);
    int want = 0;
    for (float wv = 1; wv >= RW_WET_MIN; wv *= RW_WET_KEEP) want++;
    CHECK(na == want, "prints out of a puddle until the soles dry: %d (want %d)", na, want);
    CHECK(na == nb, "the same at 30 Hz: %d vs %d", nb, na);
    for (int i = 0; i < na && i < nb; i++) {
        CHECK(fabsf(a.p[i].p[0] - b.p[i].p[0]) < 0.06f && fabsf(a.p[i].p[1] - b.p[i].p[1]) < 1e-3f, "print %d at the same place (within a 30 Hz frame of walking)", i);
        CHECK(a.p[i].p[0] >= 1.0f - 1e-3f, "print %d out of the puddle: x %.2f", i, a.p[i].p[0]);
        CHECK(fabsf(fabsf(a.p[i].p[1]) - RW_FOOT_SIDE) < 1e-4f, "print %d beside the path", i);
        if (i) {
            CHECK((a.p[i].p[1] > 0) != (a.p[i - 1].p[1] > 0), "print %d on the other foot", i);
            CHECK(fabsf(a.p[i].p[0] - a.p[i - 1].p[0] - RW_STRIDE) < 1e-3f, "a stride apart: %.3f", a.p[i].p[0] - a.p[i - 1].p[0]);
            CHECK(a.p[i].wet < a.p[i - 1].wet, "drier each step");
        }
        CHECK(fabsf(a.p[i].yaw) < 1e-4f, "facing the walk: yaw %.3f", a.p[i].yaw);
    }
    static RwPrints c;
    memset(&c, 0, sizeof c);
    CHECK(walk(&c, 20, 1.6f, 60, 0.0f) == 0, "no puddle, no prints");
    /* the ground jumping (stairs, a fall) or the character warping lays nothing */
    RwWalker w;
    memset(&w, 0, sizeof w);
    memset(&c, 0, sizeof c);
    const float p0[3] = {0, 0, 0}, p1[3] = {0.5f, 0, 0}, p2[3] = {1.2f, 0, 1.0f}, p3[3] = {9, 0, 1.0f};
    rw_walk(&w, p0, 1, 1.0, &c);
    rw_walk(&w, p1, 0, 1.1, &c);
    CHECK(rw_walk(&w, p2, 0, 1.2, &c) == 0 && c.n == 0, "a step up of 1 m: no print");
    CHECK(rw_walk(&w, p3, 0, 1.3, &c) == 0 && c.n == 0, "a warp: no print");
    /* bounded pool: the oldest goes */
    static RwPrints big;
    memset(&big, 0, sizeof big);
    for (int i = 0; i < 1000; i++) {
        memset(&w, 0, sizeof w);
        const float s[3] = {0, (float)i, 0}, e1[3] = {RW_STRIDE + 0.01f, (float)i, 0};
        rw_walk(&w, s, 1, i, &big);
        rw_walk(&w, e1, 0, i + 0.5, &big);
    }
    CHECK(big.n == RW_PRINTS, "pool full at %u", big.n);
    double newest = 0;
    for (int i = 0; i < RW_PRINTS; i++) newest = fmax(newest, big.p[i].t0);
    CHECK(newest > 998, "the newest kept: %.1f", newest);
}

static void test_fade_draws(void) {
    RwPrint p = {{1, 2, 0}, 1.0f, 100.0, 0.8f};
    CHECK(fabsf(rw_print_alpha(&p, 100.0) - 0.8f) < 1e-4f, "fresh: its wetness");
    CHECK(rw_print_alpha(&p, 99.0) == 0, "not before it was laid");
    CHECK(rw_print_alpha(&p, 100.0 + RW_PRINT_LIFE) == 0 && rw_print_alpha(&p, 1000.0) == 0, "gone after its life");
    float prev = 1;
    for (int i = 0; i <= 100; i++) {
        const float a = rw_print_alpha(&p, 100.0 + RW_PRINT_LIFE * i / 100.0);
        CHECK(a <= prev + 1e-6f, "fading");
        prev = a;
    }
    static RwPrints pool;
    memset(&pool, 0, sizeof pool);
    pool.p[0] = p, pool.p[1] = p, pool.p[1].t0 = 0.0, pool.n = 2;
    FfxDraw dark[4], gloss[4];
    const int n = rw_print_draws(&pool, 104.0, dark, gloss, 4);
    CHECK(n == 1, "faded prints are not drawn: %d", n);
    CHECK(dark[0].kind == FFX_SPLAT && fabsf(dark[0].p[2] - RW_PRINT_LIFT) < 1e-5f && dark[0].size == RW_PRINT_SIZE, "a flat quad just above the ground");
    const unsigned want_a = (unsigned)(RW_PRINT_DARK * rw_print_alpha(&p, 104.0) * 255 + 0.5f);
    CHECK((dark[0].color >> 24) == want_a, "darkening alpha %u (want %u)", dark[0].color >> 24, want_a);
    CHECK((gloss[0].color & 0xffffff) != 0 && (gloss[0].color & 0xffffff) <= 0x404040u, "a faint sheen: %08x", gloss[0].color);
    /* the quad's v axis (the sole) along the walk: var turns it by yaw - 90 degrees */
    const float a = (float)dark[0].var * 6.2831853f / 256.0f;
    CHECK(fabsf(-sinf(a) - cosf(1.0f)) < 0.03f && fabsf(cosf(a) - sinf(1.0f)) < 0.03f, "turned along the yaw");
    CHECK(rw_print_draws(&pool, 104.0, dark, NULL, 0) == 0, "cap 0");
}

static void test_texture(void) {
    static uint32_t t[FFX_TEX_SIZE * FFX_TEX_SIZE];
    rw_texture(t, 0);
    const int H = FFX_TEX_SIZE / 2;
    CHECK((t[(H / 2) * FFX_TEX_SIZE + H / 2] >> 24) > 200, "drips: the glow is bright in the middle");
    CHECK((t[0] >> 24) == 0, "tile borders clear");
    CHECK((t[(H + H / 2) * FFX_TEX_SIZE + H + H / 2] >> 24) < 40, "the ring is hollow");
    rw_texture(t, 1);
    CHECK((t[(H + H / 2) * FFX_TEX_SIZE + H + H / 2] >> 24) > 150, "prints: the sole is solid");
    CHECK((t[(H + H / 2) * FFX_TEX_SIZE + H + 2] >> 24) == 0, "prints: narrower than long");
    CHECK((t[(H + 2) * FFX_TEX_SIZE + H + H / 2] >> 24) == 0, "prints: clear at the tile's end");
}

int main(void) {
    test_options();
    test_edges();
    test_drips();
    test_puddle();
    test_walk();
    test_fade_draws();
    test_texture();
    if (fails) {
        printf("%d FAILED\n", fails);
        return 1;
    }
    printf("rain_water_test: ALL OK\n");
    return 0;
}
