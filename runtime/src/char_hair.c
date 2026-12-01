/* --char-hair: the options (char_hair.h; the math is static inline there). */
#include "char_hair.h"
#include <stdlib.h>
#include <string.h>

int char_hair_arg(CharHairConfig *c, const char *opt, const char *val) {
    if (!strcmp(opt, "--char-hair") || !strcmp(opt, "--no-char-hair")) {
        c->on = opt[2] == 'c';
        return 1;
    }
    if (!strcmp(opt, "--char-hair-shells")) {
        if (!val) return -1;
        char *end;
        const long v = strtol(val, &end, 10);
        if (end == val || *end || v < CHAR_HAIR_SHELLS_MIN || v > CHAR_HAIR_SHELLS_MAX) return -1;
        c->shells = (int)v;
        return 2;
    }
    if (!strcmp(opt, "--char-hair-length")) {
        if (!val) return -1;
        char *end;
        const float v = strtof(val, &end);
        if (end == val || *end || !(v >= CHAR_HAIR_LENGTH_MIN && v <= CHAR_HAIR_LENGTH_MAX)) return -1;
        c->length = v;
        return 2;
    }
    return 0;
}
