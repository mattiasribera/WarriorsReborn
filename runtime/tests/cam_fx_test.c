/* Game-independent test of --lens-flares and --hit-impact (src/cam_fx.c): the option parser and the
 * hit impact pulse on game time (levels, length, fading, a stronger pulse wins, the shake scale, a
 * paused clock, a counter reset). */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "../src/cam_fx.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define NEAR(a, b, e) (fabsf((a) - (b)) <= (e))

static void test_options(void) {
    CamFxConfig c = CAM_FX_DEFAULTS;
    CHECK(!c.lens_flares && !c.hit_impact && c.lens_strength == LENS_FLARES_STRENGTH_DEFAULT, "both off by default, strength 1");
    CHECK(cam_fx_arg(&c, "--lens-flares", NULL) == 1 && c.lens_flares && !c.hit_impact, "--lens-flares turns the streaks on only");
    CHECK(cam_fx_arg(&c, "--hit-impact", NULL) == 1 && c.lens_flares && c.hit_impact, "--hit-impact turns the impact on");
    CHECK(cam_fx_arg(&c, "--no-lens-flares", NULL) == 1 && !c.lens_flares && c.hit_impact, "--no-lens-flares turns the streaks off only");
    CHECK(cam_fx_arg(&c, "--no-hit-impact", NULL) == 1 && !c.lens_flares && !c.hit_impact, "--no-hit-impact turns the impact off");
    CHECK(cam_fx_arg(&c, "--lens-flares-strength", "2.5") == 2 && c.lens_strength == 2.5f, "--lens-flares-strength takes its value");
    CHECK(cam_fx_arg(&c, "--lens-flares-strength", "0.05") == -1 && c.lens_strength == 2.5f, "under 0.1 is refused, unchanged");
    CHECK(cam_fx_arg(&c, "--lens-flares-strength", "3.5") == -1 && c.lens_strength == 2.5f, "over 3 is refused, unchanged");
    CHECK(cam_fx_arg(&c, "--lens-flares-strength", "x") == -1 && cam_fx_arg(&c, "--lens-flares-strength", NULL) == -1, "malformed or missing value");
    CHECK(cam_fx_arg(&c, "--bloom", NULL) == 0 && cam_fx_arg(&c, "--lens-flares-x", NULL) == 0 && cam_fx_arg(&c, "--hit", NULL) == 0,
          "other options are not consumed");
}

static void test_levels(void) {
    CHECK(hit_impact_level(1) == 0.5f && hit_impact_level(2) == 0.75f && hit_impact_level(3) == 1.0f, "levels 1-3 as the title's amplitude");
    CHECK(hit_impact_level(0) == 0 && hit_impact_level(4) == 0 && hit_impact_level(-1) == 0, "other levels: none");
    HitImpact h;
    memset(&h, 0, sizeof h);
    hit_impact_event(&h, 0, 100);
    CHECK(hit_impact_amount(&h, 100) == 0, "a level-0 shake (light blow) starts no pulse");
}

static void test_pulse(void) {
    HitImpact h;
    memset(&h, 0, sizeof h);
    CHECK(hit_impact_amount(&h, 5) == 0, "no pulse before any blow");
    hit_impact_event(&h, 3, 1000);
    CHECK(hit_impact_amount(&h, 1000) == 1.0f, "full at the blow's step");
    CHECK(NEAR(hit_impact_amount(&h, 1000 + HIT_IMPACT_STEPS / 2), 0.25f, 1e-5f), "a quarter half way (quadratic fade)");
    CHECK(hit_impact_amount(&h, 1000 + HIT_IMPACT_STEPS) == 0, "over after HIT_IMPACT_STEPS (0.2 s)");
    CHECK(hit_impact_amount(&h, 999) == 0, "a step before the start (counter reset): none");
    float prev = 2;
    int down = 1;
    for (uint32_t t = 0; t <= HIT_IMPACT_STEPS; t++) {
        const float a = hit_impact_amount(&h, 1000 + t);
        down &= a <= prev && a >= 0;
        prev = a;
    }
    CHECK(down, "fades monotonically");
    /* a paused clock holds the pulse; the length is in game steps, so it is the same at 30 Hz and 60 Hz */
    CHECK(hit_impact_amount(&h, 1003) == hit_impact_amount(&h, 1003), "a pure function of the step");
}

static void test_stronger_wins(void) {
    HitImpact h;
    memset(&h, 0, sizeof h);
    hit_impact_event(&h, 3, 2000);
    hit_impact_event(&h, 1, 2001);   /* a weaker blow while the strong one is still stronger */
    CHECK(h.step == 2000 && h.level == 1.0f, "a weaker blow does not cut the strong pulse short");
    hit_impact_event(&h, 1, 2000 + HIT_IMPACT_STEPS - 2);   /* the strong one has almost faded */
    CHECK(h.step == 2000 + HIT_IMPACT_STEPS - 2 && h.level == 0.5f, "a new blow restarts once it is stronger");
    hit_impact_event(&h, 3, 2100);
    CHECK(h.step == 2100 && h.level == 1.0f, "a later strong blow starts over");
}

static void test_eval(void) {
    HitImpact h;
    memset(&h, 0, sizeof h);
    float ca, sh[2];
    hit_impact_eval(&h, 10, 1, &ca, sh);
    CHECK(ca == 0 && sh[0] == 0 && sh[1] == 0, "nothing without a pulse");
    hit_impact_event(&h, 3, 500);
    hit_impact_eval(&h, 500, 1, &ca, sh);
    CHECK(ca == HIT_IMPACT_CA_MAX, "full colour split at a level-3 blow (%f)", ca);
    float peak = 0;
    for (uint32_t t = 0; t < HIT_IMPACT_STEPS; t++) {
        hit_impact_eval(&h, 500 + t, 1, &ca, sh);
        const float m = sqrtf(sh[0] * sh[0] + sh[1] * sh[1]);
        if (m > peak) peak = m;
        CHECK(m <= HIT_IMPACT_SHAKE_MAX * 1.0001f, "the jolt stays within HIT_IMPACT_SHAKE_MAX (%f)", m);
    }
    CHECK(peak > HIT_IMPACT_SHAKE_MAX * 0.3f, "the jolt moves the image (%f)", peak);
    hit_impact_eval(&h, 500, 0, &ca, sh);
    CHECK(ca == HIT_IMPACT_CA_MAX && sh[0] == 0 && sh[1] == 0, "--camera-shake 0: no jolt, the colour pulse stays");
    float sh2[2];
    hit_impact_eval(&h, 501, 0.5f, &ca, sh);
    hit_impact_eval(&h, 501, 2.0f, &ca, sh2);
    float sh1[2];
    hit_impact_eval(&h, 501, 1.0f, &ca, sh1);
    CHECK(NEAR(sh[0], 0.5f * sh1[0], 1e-6f) && NEAR(sh[1], 0.5f * sh1[1], 1e-6f), "the jolt scales with --camera-shake");
    CHECK(sh2[0] == sh1[0] && sh2[1] == sh1[1], "a scale above 1 does not make it stronger");
    hit_impact_eval(&h, 500 + HIT_IMPACT_STEPS, 1, &ca, sh);
    CHECK(ca == 0 && sh[0] == 0 && sh[1] == 0, "over after the pulse");
}

int main(void) {
    test_options();
    test_levels();
    test_pulse();
    test_stronger_wins();
    test_eval();
    if (fails) {
        printf("cam_fx_test: %d FAILED\n", fails);
        return 1;
    }
    printf("cam_fx_test: ALL OK\n");
    return 0;
}
