#include "motion_blur.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

int motion_blur_arg(MotionBlurConfig *c, const char *opt, const char *val) {
    if (!strcmp(opt, "--motion-blur") || !strcmp(opt, "--no-motion-blur")) {
        c->on = opt[2] == 'm';
        return 1;
    }
    const char *num = NULL;
    int used = 1;
    if (!strncmp(opt, "--motion-blur=", 14)) {
        num = opt + 14;
    } else if (!strcmp(opt, "--motion-blur-strength")) {
        num = val;
        used = 2;
    } else {
        return 0;
    }
    char *end;
    if (!num || !*num) return -1;
    const float f = (float)strtod(num, &end);
    if (*end || !(f >= MOTION_BLUR_STRENGTH_MIN && f <= MOTION_BLUR_STRENGTH_MAX)) return -1;   /* NaN fails the range check */
    c->strength = f;
    if (used == 1) c->on = 1;   /* --motion-blur=F is --motion-blur with a strength */
    return used;
}

float motion_blur_length(float mx, float my, float strength, float height, float out[2]) {
    out[0] = out[1] = 0;
    if (!isfinite(mx) || !isfinite(my)) return 0;
    const float k = MOTION_BLUR_SHUTTER * strength;
    float vx = mx * k, vy = my * k;
    float len = sqrtf(vx * vx + vy * vy);
    if (!(len >= MOTION_BLUR_MIN_PX)) return 0;
    const float cap = MOTION_BLUR_MAX_FRAC * height;
    if (len > cap) {
        vx *= cap / len;
        vy *= cap / len;
        len = cap;
    }
    out[0] = vx;
    out[1] = vy;
    return len;
}

float motion_blur_tap_weight(float zc, float zt, float vlen, float dist) {
    if (zt < zc * (1.0f - MOTION_BLUR_DEPTH_NEAR)) {   /* nearer: reaches the centre only with its own blur */
        const float w = 0.5f * vlen / (dist > 0.5f ? dist : 0.5f);   /* its blur reaches half its length each way */
        return w < 0 ? 0 : w > 1 ? 1 : w;
    }
    if (zt <= zc * (1.0f + MOTION_BLUR_DEPTH_NEAR)) return 1.0f;
    const float w = 1.0f - (zt - zc * (1.0f + MOTION_BLUR_DEPTH_NEAR)) / (MOTION_BLUR_DEPTH_FADE * zc + MOTION_BLUR_DEPTH_BIAS);
    return w < 0 ? 0 : w > 1 ? 1 : w;
}
