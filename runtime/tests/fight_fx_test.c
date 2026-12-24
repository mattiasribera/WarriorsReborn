/* Game-independent test of --fight-fx (src/fight_fx.c): the option parser, the bounded pools and
 * what each event spawns, the simulation on game time (drops landing as pools, lifetimes, the same
 * at 30 and 60 Hz), the fall detector, the draw list, the quads and the atlas. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/fight_fx.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void test_options(void) {
    FightFxConfig c = FIGHT_FX_DEFAULTS;
    CHECK(!c.on, "off by default");
    CHECK(fight_fx_arg(&c, "--fire-light") == 0 && !c.on, "other options are not consumed");
    CHECK(fight_fx_arg(&c, "--fight-fx") == 1 && c.on, "--fight-fx turns it on");
    CHECK(fight_fx_arg(&c, "--no-fight-fx") == 1 && !c.on, "--no-fight-fx turns it off");
    CHECK(fight_fx_arg(&c, "--fight-fx-x") == 0 && !c.on, "a longer option is not ours");
}

static const float P0[3] = {10, 20, 1.2f};

static void test_events(void) {
    static FightFx s;
    ffx_reset(&s, 1);
    for (int k = 0; k < 5; k++) CHECK(ffx_count(&s, k) == 0, "kind %d empty after reset", k);
    ffx_hit(&s, P0, 0);
    CHECK(ffx_count(&s, FFX_SPARK) == FFX_HIT_SPARKS && ffx_count(&s, FFX_FLASH) == 1, "a body blow: %d sparks and a flash (%d, %d)",
          FFX_HIT_SPARKS, ffx_count(&s, FFX_SPARK), ffx_count(&s, FFX_FLASH));
    ffx_reset(&s, 1);
    ffx_hit(&s, P0, 1);
    CHECK(ffx_count(&s, FFX_SPARK) == FFX_WEAPON_SPARKS && ffx_count(&s, FFX_FLASH) == 1, "a weapon blow: %d sparks (%d)", FFX_WEAPON_SPARKS,
          ffx_count(&s, FFX_SPARK));
    ffx_reset(&s, 1);
    ffx_blood(&s, P0, 0, 0);
    CHECK(ffx_count(&s, FFX_DROP) == 0, "no damage, no blood");
    ffx_blood(&s, P0, 0, 1);
    CHECK(ffx_count(&s, FFX_DROP) == FFX_DROPS_MIN, "a light blow: %d drops (%d)", FFX_DROPS_MIN, ffx_count(&s, FFX_DROP));
    ffx_reset(&s, 1);
    ffx_blood(&s, P0, 0, 1000);
    CHECK(ffx_count(&s, FFX_DROP) == FFX_DROPS_MAX, "a heavy blow: at most %d drops (%d)", FFX_DROPS_MAX, ffx_count(&s, FFX_DROP));
    ffx_reset(&s, 1);
    ffx_dust(&s, P0);
    CHECK(ffx_count(&s, FFX_DUST_PUFF) == FFX_DUST_PUFFS, "a fall: %d puffs (%d)", FFX_DUST_PUFFS, ffx_count(&s, FFX_DUST_PUFF));
}

static void test_bounds(void) {
    static FightFx s;
    ffx_reset(&s, 7);
    for (int k = 0; k < 200; k++) {
        ffx_hit(&s, P0, k & 1);
        ffx_blood(&s, P0, 0, 50);
        ffx_dust(&s, P0);
        ffx_step(&s, 1.0f / 60);
    }
    CHECK(ffx_count(&s, FFX_SPARK) + ffx_count(&s, FFX_FLASH) <= FFX_SPARKS, "sparks stay in their pool");
    CHECK(ffx_count(&s, FFX_SPARK) + ffx_count(&s, FFX_FLASH) == FFX_SPARKS, "a full pool replaces (it stays full)");
    CHECK(ffx_count(&s, FFX_DROP) <= FFX_DROPS && ffx_count(&s, FFX_SPLAT) <= FFX_SPLATS && ffx_count(&s, FFX_DUST_PUFF) <= FFX_DUST,
          "drops, pools and dust stay in their pools");
    /* The newest blow is always there: a full pool gives up its oldest. */
    ffx_hit(&s, (const float[3]){-50, -50, 3}, 0);
    int fresh = 0;
    for (int i = 0; i < FFX_SPARKS; i++) fresh += s.sparks[i].live && s.sparks[i].age == 0 && s.sparks[i].p[0] == -50;
    CHECK(fresh == FFX_HIT_SPARKS + 1, "the newest blow's sparks replaced old ones (%d)", fresh);
    FfxDraw d[FFX_MAX];
    int na;
    CHECK(ffx_snapshot(&s, d, FFX_MAX, &na) <= FFX_MAX, "the draw list fits FFX_MAX");
    CHECK(ffx_snapshot(&s, d, 5, &na) == 5 && na <= 5, "the draw list respects max");
}

/* Runs seconds of game time at hz frames per second. */
static void run(FightFx *s, float seconds, int hz) {
    for (int k = 0, n = (int)lroundf(seconds * (float)hz); k < n; k++) ffx_step(s, 1.0f / (float)hz);
}

static void test_life(void) {
    static FightFx s;
    ffx_reset(&s, 3);
    ffx_hit(&s, P0, 1);
    run(&s, 0.05f, 60);
    CHECK(ffx_count(&s, FFX_SPARK) == FFX_WEAPON_SPARKS, "sparks fly for a moment");
    run(&s, 1.0f, 60);
    CHECK(ffx_count(&s, FFX_SPARK) == 0 && ffx_count(&s, FFX_FLASH) == 0, "sparks are gone within a second");
    /* Drops fall to the ground and leave pools there. */
    ffx_reset(&s, 3);
    ffx_blood(&s, P0, 0.0f, 10);
    const int drops = ffx_count(&s, FFX_DROP);
    run(&s, 2.0f, 60);
    CHECK(ffx_count(&s, FFX_DROP) == 0, "every drop landed (%d left)", ffx_count(&s, FFX_DROP));
    CHECK(ffx_count(&s, FFX_SPLAT) >= 1 && ffx_count(&s, FFX_SPLAT) <= drops, "the drops left pools (%d of %d)", ffx_count(&s, FFX_SPLAT), drops);
    int on_ground = 1;
    for (int i = 0; i < FFX_SPLATS; i++)
        if (s.splats[i].live) on_ground &= fabsf(s.splats[i].p[2] - 0.0f) < 0.05f && fabsf(s.splats[i].p[0] - P0[0]) < 2.0f;
    CHECK(on_ground, "pools lie on the ground near the blow");
    run(&s, FFX_SPLAT_LIFE, 30);
    CHECK(ffx_count(&s, FFX_SPLAT) == 0, "pools fade away after %.0f s", FFX_SPLAT_LIFE);
    ffx_reset(&s, 3);
    ffx_dust(&s, P0);
    run(&s, 2.5f, 30);
    CHECK(ffx_count(&s, FFX_DUST_PUFF) == 0, "dust settles within 2.5 s");
}

static void test_clock(void) {
    /* Same seed, same events: after the same game time at 30 and 60 Hz the particles are close. */
    static FightFx a, b;
    ffx_reset(&a, 9);
    ffx_reset(&b, 9);
    ffx_blood(&a, P0, 0.0f, 5);
    ffx_blood(&b, P0, 0.0f, 5);
    ffx_dust(&a, P0);
    ffx_dust(&b, P0);
    run(&a, 0.2f, 30);
    run(&b, 0.2f, 60);
    float worst = 0;
    for (int i = 0; i < FFX_DROPS; i++)
        if (a.drops[i].live && b.drops[i].live)
            for (int k = 0; k < 3; k++) worst = fmaxf(worst, fabsf(a.drops[i].p[k] - b.drops[i].p[k]));
    for (int i = 0; i < FFX_DUST; i++)
        if (a.dust[i].live && b.dust[i].live)
            for (int k = 0; k < 3; k++) worst = fmaxf(worst, fabsf(a.dust[i].p[k] - b.dust[i].p[k]));
    CHECK(worst < 0.03f, "30 and 60 Hz agree within 3 cm after 0.2 s (%.3f)", worst);
    /* A paused game: nothing moves; a long hitch advances at most FFX_STEP_MAX. */
    FightFx c = a;
    ffx_step(&c, 0);
    CHECK(!memcmp(&c, &a, sizeof c), "dt 0 changes nothing");
    ffx_step(&c, -1);
    CHECK(!memcmp(&c, &a, sizeof c), "dt < 0 changes nothing");
    FightFx d = a;
    ffx_step(&c, 5.0f);
    ffx_step(&d, FFX_STEP_MAX);
    CHECK(!memcmp(&c, &d, sizeof c), "a long hitch advances FFX_STEP_MAX");
}

static void test_fall(void) {
    FfxFall f = {0};
    uint32_t t = 100;
    CHECK(!ffx_fall_update(&f, 0.4f, t++), "first seen lying: no fall");
    for (int k = 0; k < 30; k++) CHECK(!ffx_fall_update(&f, 0.4f, t++), "lying on: no fall");
    for (int k = 0; k < 30; k++) CHECK(!ffx_fall_update(&f, 1.7f, t++), "standing: no fall");
    CHECK(!ffx_fall_update(&f, 0.95f, t++), "crouching or blocking: no fall");
    CHECK(!ffx_fall_update(&f, 1.0f, t++), "half way down: no fall yet");
    CHECK(ffx_fall_update(&f, 0.5f, t++) == 1, "down after standing: a fall");
    for (int k = 0; k < 60; k++) CHECK(!ffx_fall_update(&f, 0.4f, t++), "still down: once");
    CHECK(!ffx_fall_update(&f, 1.0f, t++), "getting up: no fall");
    CHECK(!ffx_fall_update(&f, 0.5f, t++), "down again without having stood: no fall");
    CHECK(!ffx_fall_update(&f, 1.6f, t++), "stands again");
    CHECK(ffx_fall_update(&f, 0.6f, t + 10) == 1, "a second fall after standing");
    /* Standing long ago (a gap in the feed, e.g. not drawn) does not count. */
    FfxFall g = {0};
    CHECK(!ffx_fall_update(&g, 1.7f, 1000), "stands");
    CHECK(!ffx_fall_update(&g, 0.5f, 1000 + FFX_FALL_STEPS + 1), "down long after: no fall");
    /* The step counter wraps. */
    FfxFall h = {0};
    CHECK(!ffx_fall_update(&h, 1.7f, 0xfffffff0u), "stands before the wrap");
    CHECK(ffx_fall_update(&h, 0.5f, 0x10u) == 1, "falls after the wrap");
}

static void test_snapshot(void) {
    static FightFx s;
    ffx_reset(&s, 5);
    ffx_hit(&s, P0, 0);
    ffx_dust(&s, P0);
    ffx_blood(&s, P0, 0, 5);
    FfxDraw d[FFX_MAX];
    int na = -1;
    const int n = ffx_snapshot(&s, d, FFX_MAX, &na);
    const int want = FFX_HIT_SPARKS + 1 + FFX_DUST_PUFFS + ffx_count(&s, FFX_DROP);
    CHECK(n == want, "every live particle is drawn (%d of %d)", n, want);
    CHECK(na == FFX_DUST_PUFFS + ffx_count(&s, FFX_DROP), "alpha-blended: dust and drops (%d)", na);
    int order = 1;
    for (int i = 0; i < n; i++) {
        const int additive = d[i].kind == FFX_SPARK || d[i].kind == FFX_FLASH;
        order &= additive == (i >= na);
    }
    CHECK(order, "the alpha-blended kinds come first");
    int bright = 1;
    for (int i = 0; i < n; i++) bright &= (d[i].color >> 24) > 0;
    CHECK(bright, "fresh particles are visible (alpha > 0)");
}

/* A camera at the origin looking along +y, z up: clip x = world x, clip y = world z,
 * w = world y, z = (y - 0.1) * k (0 at 0.1 m, w at the far plane). */
static void camera(float m[4][4]) {
    memset(m, 0, sizeof(float) * 16);
    m[0][0] = 1;
    m[1][2] = 1;
    m[2][1] = 1.001f, m[2][3] = -0.1001f;
    m[3][1] = 1;
}

static void test_quads(void) {
    float m[4][4];
    camera(m);
    FfxDraw d[4];
    memset(d, 0, sizeof d);
    d[0] = (FfxDraw){{0, 5, 1}, {0, 0, 0}, 0.2f, 0xffffffffu, FFX_DUST_PUFF, 0};
    d[1] = (FfxDraw){{0, -5, 1}, {0, 0, 0}, 0.2f, 0xffffffffu, FFX_DUST_PUFF, 0};   /* behind the camera */
    d[2] = (FfxDraw){{1, 4, 1}, {0.2f, 0, 0}, 0.01f, 0xffffffffu, FFX_SPARK, 0};
    d[3] = (FfxDraw){{0, 3, 0}, {0, 0, 0}, 0.1f, 0xffffffffu, FFX_SPLAT, 3};
    RVertex v[16];
    uint32_t idx[24];
    const int q = ffx_quads(d, 4, m, v, idx);
    CHECK(q == 3, "the quad behind the camera is left out (%d)", q);
    /* The billboard: centred on the particle, size wide, facing the camera (same w). */
    float cx = 0, cy = 0, minx = 1e9f, maxx = -1e9f;
    for (int k = 0; k < 4; k++) {
        cx += v[k].x / v[k].w / 4, cy += v[k].y / v[k].w / 4;
        minx = fminf(minx, v[k].x), maxx = fmaxf(maxx, v[k].x);
        CHECK(fabsf(v[k].w - 5) < 1e-4f, "a billboard faces the camera (w %.3f)", v[k].w);
        CHECK(v[k].z >= 0 && v[k].z <= v[k].w, "depth in range");
        CHECK(v[k].color == 0xffffffffu, "colour passed");
    }
    CHECK(fabsf(cx) < 1e-4f && fabsf(cy - 0.2f) < 1e-4f, "billboard centred (%.3f %.3f)", cx, cy);
    CHECK(fabsf(maxx - minx - 0.4f) < 1e-3f, "billboard 2 x size wide (%.3f)", maxx - minx);
    /* The spark: a streak from p back along d, size wide. */
    float sx0 = 1e9f, sx1 = -1e9f;
    for (int k = 4; k < 8; k++) sx0 = fminf(sx0, v[k].x), sx1 = fmaxf(sx1, v[k].x);
    CHECK(fabsf(sx0 - 1.0f) < 1e-3f && fabsf(sx1 - 1.2f) < 1e-3f, "the streak spans p to p + d (%.3f-%.3f)", sx0, sx1);
    /* The pool lies flat: every corner on the ground (clip y = world z = 0). */
    for (int k = 8; k < 12; k++) CHECK(fabsf(v[k].y) < 1e-4f, "a pool lies flat (y %.4f)", v[k].y);
    for (int k = 0; k < 18; k++) CHECK(idx[k] < 12, "indices in range");
    CHECK(idx[6] >= 4 && idx[12] >= 8, "each quad indexes its own vertices");
    /* Texture coordinates inside the particle's atlas tile. */
    for (int k = 0; k < 4; k++) CHECK(v[k].tex[0][0] <= 0.5f && v[k].tex[0][1] >= 0.5f, "dust: the bottom left tile (%.2f %.2f)", v[k].tex[0][0], v[k].tex[0][1]);
    for (int k = 4; k < 8; k++) CHECK(v[k].tex[0][0] <= 0.5f && v[k].tex[0][1] <= 0.5f, "spark: the top left tile");
}

static void test_texture(void) {
    static uint32_t t[FFX_TEX_TEXELS];
    ffx_texture(t);
    const int S = FFX_TEX_SIZE, H = S / 2;
#define AT(x, y) t[(y) * S + (x)]
    CHECK((AT(H / 2, H / 2) >> 24) > 200, "the glow is opaque at its centre");
    int border = 0;
    for (int i = 0; i < S; i++) border |= (AT(i, 0) >> 24) | (AT(0, i) >> 24) | (AT(i, H - 1) >> 24) | (AT(H - 1, i) >> 24) | (AT(i, S - 1) >> 24);
    CHECK(border == 0, "the tiles are clear at their edges (no bleeding)");
    /* The drop (top right tile): dark red with a bright highlight. */
    uint32_t hi = 0, body = AT(H + H / 2, H / 2 + 4);
    for (int y = 0; y < H; y++)
        for (int x = H; x < S; x++)
            if ((AT(x, y) >> 24) > 128) hi = (AT(x, y) & 0xff) > (hi & 0xff) ? AT(x, y) : hi;
    CHECK(((body >> 16) & 0xff) > ((body >> 8) & 0xff) * 2, "the drop is red (%08x)", body);
    CHECK((hi & 0xff) > 180, "the drop has a wet highlight (%08x)", hi);
    /* Mips: the next level is the average of the one above. */
    const uint32_t *m1 = t + S * S;
    const uint32_t a = (AT(10, 10) >> 24) + (AT(11, 10) >> 24) + (AT(10, 11) >> 24) + (AT(11, 11) >> 24);
    CHECK(abs((int)(m1[5 * H + 5] >> 24) - (int)(a / 4)) <= 1, "mip 1 averages level 0");
#undef AT
}

int main(void) {
    test_options();
    test_events();
    test_bounds();
    test_life();
    test_clock();
    test_fall();
    test_snapshot();
    test_quads();
    test_texture();
    if (fails) {
        printf("fight_fx_test: %d FAILED\n", fails);
        return 1;
    }
    printf("fight_fx_test: ALL OK\n");
    return 0;
}
