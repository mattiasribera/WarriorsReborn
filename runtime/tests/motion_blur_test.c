/* Game-independent test of the --motion-blur options, the blur length (clamp, dead zone) and the
 * tap weights the renderer's shader shares (src/motion_blur.c). */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "../src/motion_blur.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void test_options(void) {
    MotionBlurConfig c = MOTION_BLUR_DEFAULTS;
    CHECK(!c.on && c.strength == MOTION_BLUR_STRENGTH_DEFAULT, "defaults: off, strength %.2f", c.strength);
    CHECK(motion_blur_arg(&c, "--bloom", NULL) == 0 && !c.on, "other options are not consumed");
    CHECK(motion_blur_arg(&c, "--motion-blur", NULL) == 1 && c.on && c.strength == 1.0f, "--motion-blur turns it on");
    CHECK(motion_blur_arg(&c, "--no-motion-blur", NULL) == 1 && !c.on, "--no-motion-blur turns it off");
    CHECK(motion_blur_arg(&c, "--motion-blur=1.5", NULL) == 1 && c.on && c.strength == 1.5f, "--motion-blur=F turns it on with a strength");
    CHECK(motion_blur_arg(&c, "--no-motion-blur", NULL) == 1 && !c.on && c.strength == 1.5f, "off keeps the strength");
    CHECK(motion_blur_arg(&c, "--motion-blur-strength", "0.5") == 2 && !c.on && c.strength == 0.5f, "--motion-blur-strength sets the strength only");
    CHECK(motion_blur_arg(&c, "--motion-blur=0.1", NULL) == 1 && motion_blur_arg(&c, "--motion-blur=2", NULL) == 1 && c.strength == 2.0f,
          "strength range 0.1-2");
    const char *bad[] = {"0", "-1", "2.5", "abc", "1x", "", "nan", NULL};
    for (int i = 0; i < 8; i++) {
        MotionBlurConfig d = MOTION_BLUR_DEFAULTS;
        CHECK(motion_blur_arg(&d, "--motion-blur-strength", bad[i]) == -1 && d.strength == MOTION_BLUR_STRENGTH_DEFAULT && !d.on,
              "--motion-blur-strength '%s' is rejected", bad[i] ? bad[i] : "(missing)");
        char opt[32];
        snprintf(opt, sizeof opt, "--motion-blur=%s", bad[i] ? bad[i] : "");
        CHECK(motion_blur_arg(&d, opt, NULL) == -1 && d.strength == MOTION_BLUR_STRENGTH_DEFAULT && !d.on, "%s is rejected", opt);
    }
}

static void test_length(void) {
    float v[2];
    CHECK(motion_blur_length(0, 0, 1, 1080, v) == 0 && v[0] == 0 && v[1] == 0, "no motion: no blur");
    CHECK(motion_blur_length(0.9f, 0.0f, 1, 1080, v) == 0 && v[0] == 0, "under the dead zone (0.45 px of blur): none");
    float len = motion_blur_length(20, 0, 1, 1080, v);
    CHECK(fabsf(len - 10) < 1e-4f && fabsf(v[0] - 10) < 1e-4f && v[1] == 0, "20 px of motion at strength 1: a 10 px blur (%.3f)", len);
    len = motion_blur_length(-6, 8, 1, 1080, v);
    CHECK(fabsf(len - 5) < 1e-4f && fabsf(v[0] + 3) < 1e-4f && fabsf(v[1] - 4) < 1e-4f, "the direction is kept (%.2f, %.2f)", v[0], v[1]);
    len = motion_blur_length(20, 0, 2, 1080, v);
    CHECK(fabsf(len - 20) < 1e-4f, "strength 2 doubles it (%.3f)", len);
    len = motion_blur_length(1000, 0, 1, 1080, v);
    CHECK(fabsf(len - MOTION_BLUR_MAX_FRAC * 1080) < 1e-3f && fabsf(v[0] - len) < 1e-3f && v[1] == 0, "clamped to %.0f%% of the height (%.2f px)",
          MOTION_BLUR_MAX_FRAC * 100, len);
    len = motion_blur_length(600, 800, 2, 480, v);
    CHECK(fabsf(len - MOTION_BLUR_MAX_FRAC * 480) < 1e-3f && fabsf(v[0] / v[1] - 0.75f) < 1e-3f, "clamp keeps the direction (%.2f px, %.2f)", len, v[0] / v[1]);
    CHECK(motion_blur_length(NAN, 3, 1, 1080, v) == 0 && v[0] == 0 && v[1] == 0, "a non-finite motion is no blur");
    CHECK(motion_blur_length(INFINITY, 0, 1, 1080, v) == 0, "an infinite motion is no blur");
}

static void test_weights(void) {
    CHECK(motion_blur_tap_weight(10, 10, 0, 5) == 1.0f, "a tap at the centre's distance weighs 1");
    CHECK(motion_blur_tap_weight(10, 10.4f, 0, 5) == 1.0f && motion_blur_tap_weight(10, 9.6f, 5, 5) == 1.0f, "within the near band: 1");
    CHECK(motion_blur_tap_weight(10, 5, 0, 5) == 0.0f, "a still nearer tap does not smear over the centre");
    const float half = motion_blur_tap_weight(10, 5, 5, 5);
    CHECK(fabsf(half - 0.5f) < 1e-5f, "a nearer tap whose blur reaches half the way weighs half (%.3f)", half);
    CHECK(motion_blur_tap_weight(10, 5, 50, 5) == 1.0f, "a nearer tap whose blur reaches the centre weighs 1");
    CHECK(motion_blur_tap_weight(10, 5, 1, 0) == 1.0f, "no distance: the tap is at the centre");
    CHECK(motion_blur_tap_weight(10, 1000, 30, 5) == 0.0f, "a far background tap weighs 0");
    float prev = 1;
    for (float z = 10.5f; z < 20; z += 0.5f) {
        const float w = motion_blur_tap_weight(10, z, 0, 5);
        CHECK(w <= prev + 1e-6f && w >= 0, "farther taps never weigh more (z %.1f: %.3f)", z, w);
        prev = w;
    }
    CHECK(prev == 0.0f, "and reach 0");
}

int main(void) {
    test_options();
    test_length();
    test_weights();
    if (fails) {
        printf("%d FAILED\n", fails);
        return 1;
    }
    printf("ALL OK\n");
    return 0;
}
