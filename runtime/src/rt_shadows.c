/* --rt-shadows, the game's side (src/rt_shadows.h): the option and the camera's clip -> world rows. */
#include "rt_shadows.h"
#include <math.h>
#include <string.h>

int rt_shadows_arg(RtShadowConfig *c, const char *opt, const char *val) {
    if (!strcmp(opt, "--rt-shadows") || !strcmp(opt, "--no-rt-shadows")) {
        c->on = opt[2] == 'r';
        return 1;
    }
    if (!strcmp(opt, "--rt-reflections") || !strcmp(opt, "--no-rt-reflections")) {
        c->refl = opt[2] == 'r';
        return 1;
    }
    if (!strcmp(opt, "--rt-world-shadows")) {
        if (!val || (strcmp(val, "on") && strcmp(val, "off"))) return -1;
        c->world = !strcmp(val, "on");
        return 2;
    }
    return 0;
}

/* clip (x, y, w) = A p + b over the x, y and w rows: p = A^-1 ((x, y, w) - b) (world_shadow.c's rule). */
int rt_clip_to_world(const float wvp[4][4], float out[3][4]) {
    static const int rows[3] = {0, 1, 3};
    double a[3][3], b[3], inv[3][3];
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) a[i][j] = wvp[rows[i]][j];
        b[i] = wvp[rows[i]][3];
    }
    const double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                       a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
    double scale = 0;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) scale = fmax(scale, fabs(a[i][j]));
    if (!(scale > 0) || !isfinite(det) || !(fabs(det) > 1e-9 * scale * scale * scale)) return -1;
    inv[0][0] = (a[1][1] * a[2][2] - a[1][2] * a[2][1]) / det;
    inv[0][1] = (a[0][2] * a[2][1] - a[0][1] * a[2][2]) / det;
    inv[0][2] = (a[0][1] * a[1][2] - a[0][2] * a[1][1]) / det;
    inv[1][0] = (a[1][2] * a[2][0] - a[1][0] * a[2][2]) / det;
    inv[1][1] = (a[0][0] * a[2][2] - a[0][2] * a[2][0]) / det;
    inv[1][2] = (a[0][2] * a[1][0] - a[0][0] * a[1][2]) / det;
    inv[2][0] = (a[1][0] * a[2][1] - a[1][1] * a[2][0]) / det;
    inv[2][1] = (a[0][1] * a[2][0] - a[0][0] * a[2][1]) / det;
    inv[2][2] = (a[0][0] * a[1][1] - a[0][1] * a[1][0]) / det;
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) out[i][j] = (float)inv[i][j];
        out[i][3] = (float)-(inv[i][0] * b[0] + inv[i][1] * b[1] + inv[i][2] * b[2]);
    }
    return 0;
}
