/* --wet-chars, --fight-sweat options and rules (char_sheen.h). */
#include "char_sheen.h"
#include <math.h>
#include <string.h>

int char_sheen_arg(CharSheenConfig *c, const char *opt) {
    if (!strcmp(opt, "--wet-chars")) c->wet = 1;
    else if (!strcmp(opt, "--no-wet-chars")) c->wet = 0;
    else if (!strcmp(opt, "--fight-sweat")) c->sweat = 1;
    else if (!strcmp(opt, "--no-fight-sweat")) c->sweat = 0;
    else return 0;
    return 1;
}

static float clamp01(float x) { return x > 0 ? (x < 1 ? x : 1) : 0; }   /* NaN -> 0 */
static float step_dt(float dt) { return dt > 0 ? (dt < CSH_STEP_MAX ? dt : CSH_STEP_MAX) : 0; }

float csh_wet_step(float wet, int raining, float dt) {
    wet = clamp01(wet);
    dt = step_dt(dt);
    return clamp01(raining ? wet + dt / CSH_WET_RISE_S : wet - dt / CSH_WET_DRY_S);
}

void csh_fighter_reset(CshFighter *f) {
    f->sweat = 0;
    f->idle = CSH_FIGHT_HOLD_S;
}

int csh_fighting(const CshFighter *f) { return f->idle < CSH_FIGHT_HOLD_S; }

void csh_fighter_step(CshFighter *f, int action, float dt) {
    dt = step_dt(dt);
    f->sweat = clamp01(f->sweat);
    if (action) f->idle = 0;
    if (dt <= 0) return;
    const int fighting = csh_fighting(f);
    f->sweat = clamp01(fighting ? f->sweat + dt / CSH_SWEAT_RISE_S : f->sweat - dt / CSH_SWEAT_FADE_S);
    if (!action) f->idle = f->idle + dt < CSH_FIGHT_HOLD_S ? f->idle + dt : CSH_FIGHT_HOLD_S;
}

int csh_match(const float p[3], const float (*pos)[3], const uint8_t *valid, int n) {
    if (!(isfinite(p[0]) && isfinite(p[1]) && isfinite(p[2]))) return -1;
    int best = -1;
    float best_d2 = CSH_MATCH_XY * CSH_MATCH_XY;
    for (int i = 0; i < n; i++) {
        if (!valid[i]) continue;
        const float dx = pos[i][0] - p[0], dy = pos[i][1] - p[1], dz = pos[i][2] - p[2], d2 = dx * dx + dy * dy;
        if (!(fabsf(dz) <= CSH_MATCH_Z) || !(d2 <= best_d2)) continue;
        best = i, best_d2 = d2;
    }
    return best;
}

int csh_unproject(const float m[4][4], const float clip[4], float out[3]) {
    double a[4][5];
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) a[r][c] = m[r][c];
        a[r][4] = clip[r];
    }
    for (int c = 0; c < 4; c++) {   /* Gaussian elimination, partial pivoting */
        int piv = c;
        for (int r = c + 1; r < 4; r++)
            if (fabs(a[r][c]) > fabs(a[piv][c])) piv = r;
        if (!(fabs(a[piv][c]) > 1e-12)) return -1;
        if (piv != c)
            for (int k = 0; k < 5; k++) {
                const double t = a[c][k];
                a[c][k] = a[piv][k], a[piv][k] = t;
            }
        for (int r = 0; r < 4; r++) {
            if (r == c) continue;
            const double f = a[r][c] / a[c][c];
            for (int k = c; k < 5; k++) a[r][k] -= f * a[c][k];
        }
    }
    double x[4];
    for (int r = 0; r < 4; r++) x[r] = a[r][4] / a[r][r];
    if (!(fabs(x[3]) > 1e-12)) return -1;
    const double p[3] = {x[0] / x[3], x[1] / x[3], x[2] / x[3]};
    if (!(isfinite(p[0]) && isfinite(p[1]) && isfinite(p[2]))) return -1;
    for (int k = 0; k < 3; k++) out[k] = (float)p[k];
    return 0;
}
