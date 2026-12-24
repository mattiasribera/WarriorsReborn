/* --lens-flares, --hit-impact: options and rules (cam_fx.h). */
#include "cam_fx.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

int cam_fx_arg(CamFxConfig *c, const char *opt, const char *val) {
    if (!strcmp(opt, "--lens-flares")) return c->lens_flares = 1, 1;
    if (!strcmp(opt, "--no-lens-flares")) return c->lens_flares = 0, 1;
    if (!strcmp(opt, "--hit-impact")) return c->hit_impact = 1, 1;
    if (!strcmp(opt, "--no-hit-impact")) return c->hit_impact = 0, 1;
    if (!strcmp(opt, "--lens-flares-strength")) {
        if (!val || !*val) return -1;
        char *end;
        const float v = strtof(val, &end);
        if (*end || !(v >= LENS_FLARES_STRENGTH_MIN && v <= LENS_FLARES_STRENGTH_MAX)) return -1;
        c->lens_strength = v;
        return 2;
    }
    return 0;
}

float hit_impact_level(int level) {
    return level == 1 ? 0.5f : level == 2 ? 0.75f : level == 3 ? 1.0f : 0.0f;
}

float hit_impact_amount(const HitImpact *h, uint32_t step) {
    if (!h->step || !(h->level > 0)) return 0;
    const uint32_t t = step - h->step;   /* a step before the start wraps to a huge t */
    if (t >= HIT_IMPACT_STEPS) return 0;
    const float f = 1.0f - (float)t / (float)HIT_IMPACT_STEPS;
    return h->level * f * f;
}

void hit_impact_event(HitImpact *h, int level, uint32_t step) {
    const float l = hit_impact_level(level);
    if (!(l > 0)) return;
    if (!step) step = 1;   /* 0 means none */
    if (hit_impact_amount(h, step) > l) return;
    h->step = step;
    h->level = l;
    h->seed = step * 2654435761u ^ (uint32_t)level * 40503u;
}

void hit_impact_eval(const HitImpact *h, uint32_t step, float shake_scale, float *ca, float shake[2]) {
    const float a = hit_impact_amount(h, step);
    *ca = a * HIT_IMPACT_CA_MAX;
    shake[0] = shake[1] = 0;
    const float s = shake_scale < 0 ? 0 : shake_scale > 1 ? 1 : shake_scale;
    if (!(a > 0) || !(s > 0)) return;
    /* A direction per blow, then a damped oscillation along it with a slight sideways wobble: a kick,
     * not a drift. sin starts at the phase's quarter so the first frame already moves. */
    const float ang = (float)(h->seed >> 8 & 1023u) * (6.2831853f / 1024.0f);
    const float t = (float)(step - h->step);
    const float w = cosf(6.2831853f * t / HIT_IMPACT_PERIOD), side = 0.35f * sinf(6.2831853f * t / HIT_IMPACT_PERIOD);
    const float m = a * HIT_IMPACT_SHAKE_MAX * s;
    const float dx = cosf(ang), dy = sinf(ang);
    shake[0] = m * (w * dx - side * dy) / 1.0594f;   /* |(w, side)| <= sqrt(1 + 0.35^2) = 1.0595 */
    shake[1] = m * (w * dy + side * dx) / 1.0594f;
}
