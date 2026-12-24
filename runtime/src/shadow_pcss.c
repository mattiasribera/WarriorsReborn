/* --shadow-pcss options (shadow_pcss.h). */
#include "shadow_pcss.h"
#include <stdlib.h>
#include <string.h>

static int parse_size(const char *s, float *out) {
    char *end;
    if (!s || !*s) return 0;
    const float f = (float)strtod(s, &end);
    if (*end || !(f >= SHADOW_PCSS_SIZE_MIN && f <= SHADOW_PCSS_SIZE_MAX)) return 0;   /* NaN fails the range check */
    *out = f;
    return 1;
}

int shadow_pcss_arg(ShadowPcssConfig *c, const char *opt, const char *val) {
    if (!strcmp(opt, "--shadow-pcss") || !strcmp(opt, "--no-shadow-pcss")) {
        c->on = opt[2] == 's';
        return 1;
    }
    if (!strncmp(opt, "--shadow-pcss=", 14)) {
        float f;
        if (!parse_size(opt + 14, &f)) return -1;
        c->on = 1;
        c->size = f;
        return 1;
    }
    if (!strcmp(opt, "--shadow-pcss-size")) {
        float f;
        if (!parse_size(val, &f)) return -1;
        c->size = f;
        return 2;
    }
    return 0;
}
