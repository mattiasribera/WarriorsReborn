/* Game-independent test of --interior-smoke (src/interior_smoke.c): the option parser, the roof
 * cover round the camera (a room, an awning, the open street, no map), the indoor target from rain,
 * dome and cover, the eased level (bounded, linear, the same at 30 and 60 Hz, no jump after a pause),
 * the density and the smoke layer's height profile. */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "../src/interior_smoke.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void test_options(void) {
    InteriorSmokeConfig c = INTERIOR_SMOKE_DEFAULTS;
    CHECK(!c.on, "defaults: off");
    CHECK(interior_smoke_arg(&c, "--volfog") == 0 && !c.on, "other options are not consumed");
    CHECK(interior_smoke_arg(&c, "--interior-smoke") == 1 && c.on, "--interior-smoke turns it on");
    CHECK(interior_smoke_arg(&c, "--no-interior-smoke") == 1 && !c.on, "--no-interior-smoke turns it off");
    CHECK(interior_smoke_arg(&c, "--interior-smoke=1") == 0 && !c.on, "no value form");
}

/* A 64 x 64 map of 0.5 m cells at the origin, ground at z 0: a room's roof (z 3.5, the floor as the
 * second layer) over x, y 0-16 m; an awning (z 3) over the strip x 20-22 m; open street elsewhere. */
#define MW 64
static uint16_t texels[MW * MW * 2];
static MatMap test_map(void) {
    MatMap m = {MW, MW, 0, 0, 0.5f, -1.0f, 0.01f, texels, 0};
    const uint16_t ground = (uint16_t)(MAT_ASPHALT << 12 | (1 + 100));   /* z = -1 + 100 x 0.01 = 0 */
    for (int y = 0; y < MW; y++)
        for (int x = 0; x < MW; x++) {
            uint16_t top = ground, second = 0;
            if (x < 32 && y < 32) top = (uint16_t)(MAT_CONCRETE << 12 | (1 + 450)), second = ground;   /* z 3.5 */
            else if (x >= 40 && x < 44) top = (uint16_t)(MAT_METAL << 12 | (1 + 400)), second = ground; /* z 3 */
            texels[2 * (y * MW + x)] = top, texels[2 * (y * MW + x) + 1] = second;
        }
    return m;
}

static void test_cover(void) {
    const MatMap m = test_map();
    CHECK(ismoke_cover_share(&m, 8, 8, 0) == 1.0f, "the middle of the room: all covered (%.2f)", ismoke_cover_share(&m, 8, 8, 0));
    CHECK(ismoke_cover_share(&m, 28, 26, 0) == 0.0f, "the open street: nothing covered (%.2f)", ismoke_cover_share(&m, 28, 26, 0));
    const float awning = ismoke_cover_share(&m, 21, 26, 0);
    CHECK(awning > 0 && awning < ISMOKE_COVER_FROM, "under an awning strip: some, below the indoor threshold (%.2f)", awning);
    const float door = ismoke_cover_share(&m, 15.5f, 8, 0);
    CHECK(door > 0.3f && door < 1, "at the room's wall: part covered (%.2f)", door);
    CHECK(ismoke_cover_share(&m, 8, 8, 2.0f) == 0.0f, "a floor 2 m higher: the roof 1.5 m above it is no roof over heads");
    CHECK(ismoke_cover_share(NULL, 8, 8, 0) == 0.0f, "no map: 0");
    MatMap empty = m;
    empty.texels = NULL;
    CHECK(ismoke_cover_share(&empty, 8, 8, 0) == 0.0f, "a map without texels: 0");
    CHECK(ismoke_cover_share(&m, -100, -100, 0) == 0.0f, "outside the map: 0");
}

static void test_target(void) {
    CHECK(ismoke_target(0, 1, 1) == 0, "rain layers drawn: outdoors, whatever the rest");
    CHECK(ismoke_target(1, 1, 1) == 0, "rain with a dome and a roof: outdoors");
    CHECK(ismoke_target(0, 0, 0) == 1, "no dome, no rain: an interior level");
    CHECK(ismoke_target(1, 0, 0) == 0, "a dome and no roof: outdoors");
    CHECK(ismoke_target(1, 0, 1) == 1, "a dome and a roof all round: a room");
    CHECK(ismoke_target(1, 0, ISMOKE_COVER_FROM) == 0 && ismoke_target(1, 0, ISMOKE_COVER_TO) == 1, "the cover ramp's ends");
    const float mid = ismoke_target(1, 0, 0.5f * (ISMOKE_COVER_FROM + ISMOKE_COVER_TO));
    CHECK(fabsf(mid - 0.5f) < 1e-4f, "the ramp's middle: 0.5 (%.3f)", mid);
    float prev = 0;
    int mono = 1;
    for (int i = 0; i <= 20; i++) {
        const float t = ismoke_target(1, 0, i / 20.0f);
        mono &= t >= prev - 1e-6f && t >= 0 && t <= 1;
        prev = t;
    }
    CHECK(mono, "the target grows with the cover, within 0-1");
}

static void test_step(void) {
    CHECK(ismoke_step(0, 1, ISMOKE_FADE_S * 0.1f) > 0.099f && ismoke_step(0, 1, ISMOKE_FADE_S * 0.1f) < 0.101f, "a tenth of the fade: a tenth of the way");
    CHECK(ismoke_step(0.95f, 1, 0.2f) == 1, "never past the target (up)");
    CHECK(ismoke_step(0.05f, 0, 0.2f) == 0, "never past the target (down)");
    CHECK(ismoke_step(0.4f, 0.4f, 0.2f) == 0.4f, "at the target: stays");
    CHECK(ismoke_step(0, 1, 100) <= ISMOKE_DT_MAX / ISMOKE_FADE_S + 1e-6f, "a long pause or a load does not jump (%.3f)", ismoke_step(0, 1, 100));
    CHECK(ismoke_step(0.5f, 1, -1) == 0.5f, "a negative step changes nothing");
    CHECK(ismoke_step(-1, 0, 0) == 0 && ismoke_step(2, 1, 0) == 1, "clamped to 0-1");
    /* The same after one second at 30 and at 60 Hz. */
    float a = 0, b = 0;
    for (int i = 0; i < 30; i++) a = ismoke_step(a, 1, 1.0f / 30);
    for (int i = 0; i < 60; i++) b = ismoke_step(b, 1, 1.0f / 60);
    CHECK(fabsf(a - b) < 1e-4f && fabsf(a - 1.0f / ISMOKE_FADE_S) < 1e-3f, "30 and 60 Hz agree (%.4f, %.4f)", a, b);
    /* The full fade in and out over ISMOKE_FADE_S. */
    float l = 0;
    for (int i = 0; i < 60 * 2; i++) l = ismoke_step(l, 1, 1.0f / 60);
    CHECK(l == 1, "in after 2 s");
    for (int i = 0; i < 60 * 2; i++) l = ismoke_step(l, 0, 1.0f / 60);
    CHECK(l == 0, "out after 2 s");
}

static void test_density_layer(void) {
    CHECK(ismoke_density(1, 0) == 0 && ismoke_density(1, -0.5f) == 0, "level 0: no smoke");
    CHECK(fabsf(ismoke_density(1, 1) - ISMOKE_DENSITY) < 1e-6f, "full level, strength 1: ISMOKE_DENSITY");
    CHECK(fabsf(ismoke_density(2, 0.5f) - ISMOKE_DENSITY) < 1e-6f, "strength x level");
    CHECK(ismoke_layer(0) == ISMOKE_FLOOR && ismoke_layer(-1) == ISMOKE_FLOOR, "at and below the floor: ISMOKE_FLOOR");
    CHECK(ismoke_layer(ISMOKE_LOW) == ISMOKE_FLOOR, "thin up to ISMOKE_LOW");
    CHECK(ismoke_layer(ISMOKE_HIGH) == 1 && ismoke_layer(10) == 1, "full under the ceiling");
    const float mid = ismoke_layer(0.5f * (ISMOKE_LOW + ISMOKE_HIGH));
    CHECK(fabsf(mid - 0.5f * (1 + ISMOKE_FLOOR)) < 1e-4f, "half way at the ramp's middle (%.3f)", mid);
    float prev = 0;
    int mono = 1;
    for (int i = 0; i <= 40; i++) {
        const float v = ismoke_layer(i * 0.1f);
        mono &= v >= prev;
        prev = v;
    }
    CHECK(mono, "thicker with height");
}

int main(void) {
    test_options();
    test_cover();
    test_target();
    test_step();
    test_density_layer();
    if (fails) {
        printf("%d FAILED\n", fails);
        return 1;
    }
    printf("interior_smoke_test: ALL OK\n");
    return 0;
}
