/* Game-independent test of the --shadow-pcss options, the penumbra estimate the world shadow's
 * shader shares and the shader's tap bounds (src/shadow_pcss.c, src/renderer/shaders/geom.frag). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/shadow_pcss.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void test_options(void) {
    ShadowPcssConfig c = SHADOW_PCSS_DEFAULTS;
    CHECK(!c.on && c.size == SHADOW_PCSS_SIZE_DEFAULT, "defaults: off, size %.2f", c.size);
    CHECK(shadow_pcss_arg(&c, "--shadow-soft", NULL) == 0 && !c.on, "other options are not consumed");
    CHECK(shadow_pcss_arg(&c, "--shadow-pcss", NULL) == 1 && c.on, "--shadow-pcss turns it on");
    CHECK(shadow_pcss_arg(&c, "--no-shadow-pcss", NULL) == 1 && !c.on, "--no-shadow-pcss turns it off");
    CHECK(shadow_pcss_arg(&c, "--shadow-pcss-size", "2") == 2 && c.size == 2.0f && !c.on, "--shadow-pcss-size sets the size only");
    CHECK(shadow_pcss_arg(&c, "--shadow-pcss=0.5", NULL) == 1 && c.on && c.size == 0.5f, "--shadow-pcss=F turns it on with the size");
    CHECK(shadow_pcss_arg(&c, "--shadow-pcss-size", "0.25") == 2 && shadow_pcss_arg(&c, "--shadow-pcss-size", "4") == 2 && c.size == 4.0f, "size range 0.25-4");
    const char *bad[] = {"0", "-1", "4.5", "0.2", "abc", "1x", "", "nan", NULL};
    for (int i = 0; i < 9; i++) {
        ShadowPcssConfig d = SHADOW_PCSS_DEFAULTS;
        CHECK(shadow_pcss_arg(&d, "--shadow-pcss-size", bad[i]) == -1 && d.size == SHADOW_PCSS_SIZE_DEFAULT && !d.on, "size '%s' is rejected", bad[i] ? bad[i] : "(missing)");
    }
    ShadowPcssConfig e = SHADOW_PCSS_DEFAULTS;
    CHECK(shadow_pcss_arg(&e, "--shadow-pcss=9", NULL) == -1 && !e.on && e.size == SHADOW_PCSS_SIZE_DEFAULT, "--shadow-pcss=9 is rejected, unchanged");
}

static void test_penumbra(void) {
    float pd, mx;
    shadow_pcss_world_params(1.0f, 0.044f, 100.0f, &pd, &mx);
    CHECK(pd > 0 && mx >= 2.0f && mx <= SHADOW_PCSS_MAX_TEXELS, "params for a 2048 map over 90 m: %.1f per depth, at most %.1f texels", pd, mx);
    CHECK(shadow_pcss_penumbra(pd, mx, 0.5f, 0.5f) == SHADOW_PCSS_MIN_TEXELS, "a blocker at the receiver: the 1 texel contact filter");
    CHECK(shadow_pcss_penumbra(pd, mx, 0.5f, 0.6f) == SHADOW_PCSS_MIN_TEXELS, "a blocker behind the receiver: no negative width");
    float last = 0;
    int grows = 1;
    for (int i = 0; i <= 20; i++) {
        const float p = shadow_pcss_penumbra(pd, mx, 0.5f, 0.5f - 0.0005f * i);
        if (p < last) grows = 0;
        last = p;
    }
    CHECK(grows, "the penumbra never shrinks as the blocker moves away from the receiver");
    CHECK(shadow_pcss_penumbra(pd, mx, 0.5f, 0.45f) > shadow_pcss_penumbra(pd, mx, 0.5f, 0.499f), "a farther caster: a wider penumbra");
    CHECK(shadow_pcss_penumbra(pd, mx, 0.9f, 0.0f) == mx, "clamped to the widest penumbra (%.1f texels)", mx);
    float pd2, mx2;
    shadow_pcss_world_params(2.0f, 0.044f, 100.0f, &pd2, &mx2);
    CHECK(pd2 == 2.0f * pd && mx2 == mx, "size 2 doubles the growth, not the clamp");
    shadow_pcss_world_params(1.0f, 0.0f, 100.0f, &pd, &mx);
    CHECK(pd == 0 && mx == 0, "no texel size: off for the map");
    shadow_pcss_world_params(1.0f, 0.001f, 100.0f, &pd, &mx);
    CHECK(mx == SHADOW_PCSS_MAX_TEXELS, "a very fine map: the widest penumbra is capped at %.0f texels", SHADOW_PCSS_MAX_TEXELS);
    shadow_pcss_world_params(1.0f, 1.0f, 100.0f, &pd, &mx);
    CHECK(mx == 2.0f, "a very coarse map: at least 2 texels");
}

/* The shader declares the same tap bounds: a #define it loops to. */
static int shader_define(const char *name) {
    FILE *f = fopen("src/renderer/shaders/geom.frag", "r");
    if (!f) f = fopen("runtime/src/renderer/shaders/geom.frag", "r");
    if (!f) return -1;
    char line[512], key[64];
    int v = -1;
    snprintf(key, sizeof key, "#define %s ", name);
    while (fgets(line, sizeof line, f))
        if (!strncmp(line, key, strlen(key))) v = atoi(line + strlen(key));
    fclose(f);
    return v;
}
static void test_tap_bounds(void) {
    CHECK(shader_define("PCSS_SEARCH") == SHADOW_PCSS_SEARCH_TAPS, "blocker search taps: shader %d, header %d", shader_define("PCSS_SEARCH"), SHADOW_PCSS_SEARCH_TAPS);
    CHECK(shader_define("PCSS_TAPS") == SHADOW_PCSS_TAPS, "filter taps: shader %d, header %d", shader_define("PCSS_TAPS"), SHADOW_PCSS_TAPS);
    CHECK(shader_define("PCSS_LAMP_TAPS") == SHADOW_PCSS_LAMP_TAPS, "lamp march taps: shader %d, header %d", shader_define("PCSS_LAMP_TAPS"), SHADOW_PCSS_LAMP_TAPS);
    CHECK(SHADOW_PCSS_SEARCH_TAPS + SHADOW_PCSS_TAPS <= 24, "a world shadow pixel costs at most %d gathers", SHADOW_PCSS_SEARCH_TAPS + SHADOW_PCSS_TAPS);
}

int main(void) {
    test_options();
    test_penumbra();
    test_tap_bounds();
    if (fails) {
        printf("%d failures\n", fails);
        return 1;
    }
    printf("ALL OK\n");
    return 0;
}
