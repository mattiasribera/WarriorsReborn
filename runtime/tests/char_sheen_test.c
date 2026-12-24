/* Game-independent test of --wet-chars and --fight-sweat (src/char_sheen.c): the option parser, the
 * wetness and sweat rules on game time (bounds, rates, the same at 30 and 60 Hz, a paused clock),
 * and the draw-to-fighter match. */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "../src/char_sheen.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define NEAR(a, b, e) (fabsf((a) - (b)) <= (e))

static void test_options(void) {
    CharSheenConfig c = CHAR_SHEEN_DEFAULTS;
    CHECK(!c.wet && !c.sweat, "both off by default");
    CHECK(char_sheen_arg(&c, "--wet-chars") == 1 && c.wet && !c.sweat, "--wet-chars turns the wetness on only");
    CHECK(char_sheen_arg(&c, "--fight-sweat") == 1 && c.wet && c.sweat, "--fight-sweat turns the sweat on");
    CHECK(char_sheen_arg(&c, "--no-wet-chars") == 1 && !c.wet && c.sweat, "--no-wet-chars turns the wetness off only");
    CHECK(char_sheen_arg(&c, "--no-fight-sweat") == 1 && !c.wet && !c.sweat, "--no-fight-sweat turns the sweat off");
    CHECK(char_sheen_arg(&c, "--fight-fx") == 0 && char_sheen_arg(&c, "--wet-chars-x") == 0 && char_sheen_arg(&c, "--skin") == 0 && !c.wet && !c.sweat,
          "other options are not consumed");
}

/* n steps of dt each */
static float wet_run(float w, int rain, float dt, int n) {
    for (int i = 0; i < n; i++) w = csh_wet_step(w, rain, dt);
    return w;
}

static void test_wet(void) {
    CHECK(csh_wet_step(0, 0, 1) == 0, "dry stays dry without rain");
    float w = wet_run(0, 1, 1.0f / 60, (int)(CSH_WET_RISE_S * 60) / 2);
    CHECK(NEAR(w, 0.5f, 0.01f), "half the soak time in rain: half wet (%f)", w);
    w = wet_run(w, 1, 1.0f / 60, (int)(CSH_WET_RISE_S * 60));
    CHECK(w == 1, "soaked after the soak time, and kept at 1 (%f)", w);
    float d = wet_run(1, 0, 1.0f / 60, (int)(CSH_WET_DRY_S * 60) / 4);
    CHECK(NEAR(d, 0.75f, 0.01f), "a quarter of the drying time: three quarters wet (%f)", d);
    d = wet_run(d, 0, 1.0f / 60, (int)(CSH_WET_DRY_S * 60));
    CHECK(d == 0, "dry after the drying time, and kept at 0 (%f)", d);
    /* frame rate independence: 30 Hz and 60 Hz reach the same level */
    const float a = wet_run(0, 1, 1.0f / 30, 90), b = wet_run(0, 1, 1.0f / 60, 180);
    CHECK(NEAR(a, b, 1e-4f), "3 s of rain at 30 and 60 Hz: %f vs %f", a, b);
    CHECK(csh_wet_step(0.3f, 1, 0) == 0.3f && csh_wet_step(0.3f, 1, -1) == 0.3f, "a paused clock changes nothing");
    const float big = csh_wet_step(0, 1, 100);
    CHECK(NEAR(big, CSH_STEP_MAX / CSH_WET_RISE_S, 1e-5f), "one step advances at most CSH_STEP_MAX (%f)", big);
    CHECK(csh_wet_step(5, 1, 1) == 1 && csh_wet_step(-3, 0, 1) == 0, "out-of-range input is clamped");
    CHECK(csh_wet_step(NAN, 1, 1) == csh_wet_step(0, 1, 1) && csh_wet_step(NAN, 0, 1) == 0, "NaN input counts as dry");
}

static void fight_run(CshFighter *f, int action, float dt, int n) {
    for (int i = 0; i < n; i++) csh_fighter_step(f, action, dt);
}

static void test_sweat(void) {
    CshFighter f;
    memset(&f, 0, sizeof f);
    csh_fighter_reset(&f);
    CHECK(f.sweat == 0 && !csh_fighting(&f), "reset: dry, not fighting");
    fight_run(&f, 0, 1.0f / 60, 600);
    CHECK(f.sweat == 0 && !csh_fighting(&f), "no action: no sweat");
    csh_fighter_step(&f, 1, 1.0f / 60);
    CHECK(csh_fighting(&f), "an action starts a fight");
    /* blows every second for half the rise time */
    for (int s = 0; s < (int)(CSH_SWEAT_RISE_S / 2); s++) {
        csh_fighter_step(&f, 1, 1.0f / 60);
        fight_run(&f, 0, 1.0f / 60, 59);
    }
    CHECK(NEAR(f.sweat, 0.5f, 0.02f) && csh_fighting(&f), "half the rise time of fighting: half the sweat (%f)", f.sweat);
    const float mid = f.sweat;
    /* a pause shorter than the hold keeps it rising */
    fight_run(&f, 0, 1.0f / 60, (int)((CSH_FIGHT_HOLD_S - 1) * 60));
    CHECK(f.sweat > mid && csh_fighting(&f), "a short pause is part of the fight (%f > %f)", f.sweat, mid);
    /* the fight ends after the hold: it fades */
    fight_run(&f, 0, 1.0f / 60, 2 * 60);
    CHECK(!csh_fighting(&f), "the fight is over after the hold");
    const float top = f.sweat;
    fight_run(&f, 0, 1.0f / 60, (int)(CSH_SWEAT_FADE_S * 60) / 4);
    CHECK(NEAR(f.sweat, top - 0.25f, 0.02f), "a quarter of the fade time: a quarter less (%f from %f)", f.sweat, top);
    fight_run(&f, 0, 1.0f / 60, (int)(CSH_SWEAT_FADE_S * 60));
    CHECK(f.sweat == 0, "dry after the fade (%f)", f.sweat);
    /* a long fight: full and kept at 1 */
    for (int s = 0; s < (int)(CSH_SWEAT_RISE_S * 2); s++) {
        csh_fighter_step(&f, 1, 1.0f / 60);
        fight_run(&f, 0, 1.0f / 60, 59);
    }
    CHECK(f.sweat == 1, "a long fight: full sweat, kept at 1 (%f)", f.sweat);
    /* 30 Hz vs 60 Hz */
    CshFighter a, b;
    csh_fighter_reset(&a);
    csh_fighter_reset(&b);
    for (int s = 0; s < 20; s++) {
        csh_fighter_step(&a, 1, 1.0f / 30);
        fight_run(&a, 0, 1.0f / 30, 29);
        csh_fighter_step(&b, 1, 1.0f / 60);
        fight_run(&b, 0, 1.0f / 60, 59);
    }
    CHECK(NEAR(a.sweat, b.sweat, 1e-3f), "20 s of fighting at 30 and 60 Hz: %f vs %f", a.sweat, b.sweat);
    /* a paused clock: nothing moves, an action still marks the fight */
    CshFighter p;
    csh_fighter_reset(&p);
    p.sweat = 0.4f;
    p.idle = 100;
    csh_fighter_step(&p, 0, 0);
    CHECK(p.sweat == 0.4f && !csh_fighting(&p), "paused: unchanged");
    csh_fighter_step(&p, 1, 0);
    CHECK(p.sweat == 0.4f && csh_fighting(&p), "paused: an action marks the fight without sweat");
    csh_fighter_step(&p, 1, 100);
    CHECK(NEAR(p.sweat, 0.4f + CSH_STEP_MAX / CSH_SWEAT_RISE_S, 1e-5f), "one step advances at most CSH_STEP_MAX (%f)", p.sweat);
}

static void test_match(void) {
    const float pos[4][3] = {{0, 0, 0}, {3, 0, 0}, {0.8f, 0.2f, 0}, {10, 10, 0}};
    uint8_t valid[4] = {1, 1, 1, 1};
    const float p[3] = {0.7f, 0.1f, 0.9f};
    CHECK(csh_match(p, pos, valid, 4) == 2, "the nearest fighter (%d)", csh_match(p, pos, valid, 4));
    valid[2] = 0;
    CHECK(csh_match(p, pos, valid, 4) == 0, "an invalid slot is skipped (%d)", csh_match(p, pos, valid, 4));
    const float far[3] = {6, 0, 0};
    CHECK(csh_match(far, pos, valid, 4) == -1, "nobody within reach: -1");
    const float high[3] = {0, 0, CSH_MATCH_Z + 0.5f};
    CHECK(csh_match(high, pos, valid, 4) == -1, "another floor: -1");
    const float edge[3] = {CSH_MATCH_XY - 0.01f, 0, 0};
    valid[1] = 0;
    CHECK(csh_match(edge, pos, valid, 4) == 0, "just within reach");
    CHECK(csh_match(p, pos, valid, 0) == -1, "no fighters: -1");
    const float nan3[3] = {NAN, 0, 0};
    CHECK(csh_match(nan3, pos, valid, 4) == -1, "a NaN point: -1");
}

static void test_unproject(void) {
    /* a perspective view-projection: camera at (10, 20, 2) looking along +x, z up */
    const float m[4][4] = {{0, -1.2f, 0, 20 * 1.2f}, {0, 0, 1.6f, -2 * 1.6f}, {1.001f, 0, 0, -10 * 1.001f - 0.1f}, {1, 0, 0, -10}};
    const float p[3] = {14, 21.5f, 1.1f};
    float clip[4];
    for (int r = 0; r < 4; r++) clip[r] = m[r][0] * p[0] + m[r][1] * p[1] + m[r][2] * p[2] + m[r][3];
    float q[3] = {0, 0, 0};
    CHECK(csh_unproject(m, clip, q) == 0 && NEAR(q[0], p[0], 1e-3f) && NEAR(q[1], p[1], 1e-3f) && NEAR(q[2], p[2], 1e-3f),
          "a clip position back into the world (%f %f %f)", q[0], q[1], q[2]);
    const float sing[4][4] = {{1, 0, 0, 0}, {1, 0, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
    float r[3] = {7, 7, 7};
    CHECK(csh_unproject(sing, clip, r) == -1 && r[0] == 7, "a singular matrix: -1, out unchanged");
}

int main(void) {
    test_unproject();
    test_options();
    test_wet();
    test_sweat();
    test_match();
    if (fails) {
        printf("char_sheen_test: %d FAILED\n", fails);
        return 1;
    }
    printf("char_sheen_test: ALL OK\n");
    return 0;
}
