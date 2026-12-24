/* --interior-smoke: options, indoor detection, easing and the smoke layer (interior_smoke.h). */
#include "interior_smoke.h"
#include <math.h>
#include <string.h>
#include "rain_water.h"

int interior_smoke_arg(InteriorSmokeConfig *c, const char *opt) {
    if (!strcmp(opt, "--interior-smoke")) return c->on = 1, 1;
    if (!strcmp(opt, "--no-interior-smoke")) return c->on = 0, 1;
    return 0;
}

static float clamp01(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }
static float smooth(float a, float b, float x) {
    const float t = clamp01((x - a) / (b - a));
    return t * t * (3 - 2 * t);
}

float ismoke_cover_share(const MatMap *m, float x, float y, float ground_z) {
    if (!m || !m->texels || !(m->cell > 0)) return 0;
    /* rw_map_covered: a top surface more than RW_COVER_ABOVE over its z. */
    const float z = ground_z + ISMOKE_COVER_ABOVE - RW_COVER_ABOVE;
    int n = rw_map_covered(m, x, y, z);
    for (int i = 0; i < ISMOKE_RING_N; i++) {
        const float a = 6.2831853f * (float)i / ISMOKE_RING_N;
        n += rw_map_covered(m, x + ISMOKE_RING * cosf(a), y + ISMOKE_RING * sinf(a), z);
    }
    return (float)n / (float)(ISMOKE_RING_N + 1);
}

float ismoke_target(int dome, int raining, float cover) {
    if (raining) return 0;
    if (!dome) return 1;
    return smooth(ISMOKE_COVER_FROM, ISMOKE_COVER_TO, cover);
}

float ismoke_step(float level, float target, float dt) {
    level = clamp01(level);
    target = clamp01(target);
    if (!(dt > 0)) return level;
    if (dt > ISMOKE_DT_MAX) dt = ISMOKE_DT_MAX;
    const float d = dt / ISMOKE_FADE_S;
    return level < target ? (level + d < target ? level + d : target) : (level - d > target ? level - d : target);
}

float ismoke_density(float strength, float level) { return level > 0 ? ISMOKE_DENSITY * strength * level : 0; }

float ismoke_layer(float h) { return ISMOKE_FLOOR + (1 - ISMOKE_FLOOR) * smooth(ISMOKE_LOW, ISMOKE_HIGH, h); }
