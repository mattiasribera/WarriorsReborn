/* --wet-chars, --fight-sweat, the title's side (hle_charsheen.h). */
#include "hle_charsheen.h"
#include <math.h>
#include <string.h>
#include <time.h>

#define STEP_COUNTER 0x005825fcu   /* ++ per 1/60 s step */
#define CHAR_POOL 0x004ff878u      /* humans */
#define CHAR_STRIDE 0x668u
#define CHAR_SLOTS 60
#define POS_TABLE 0x004fefe8u      /* positions, 0x20 apart, by the short at human +0x7a */
#define GAP_STEPS 600u             /* more steps than this between frames: start over */

static uint32_t rd32(uint32_t a) { uint32_t v; memcpy(&v, (const void *)(uintptr_t)a, 4); return v; }

static float wet;
static CshFighter fighters[CHAR_SLOTS];
static float pos[CHAR_SLOTS][3];
static uint8_t live[CHAR_SLOTS];
static int health[CHAR_SLOTS];   /* last seen, -1 unknown */
static uint32_t last_step;
static int sweat_on;
static double ms_sum;
static uint32_t ms_n;

static double now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec * 1e-6;
}

static void reset(void) {
    wet = 0;
    for (int i = 0; i < CHAR_SLOTS; i++) csh_fighter_reset(&fighters[i]), health[i] = -1, live[i] = 0;
}

static uint32_t body_of(uint32_t h) {
    const uint32_t b = rd32(h + 0x170);
    return b && rd32(b + 0x34) == h ? b : 0;
}

void hle_charsheen_frame(const CharSheenConfig *cfg, int raining) {
    if (!cfg->wet && !cfg->sweat) return;
    const double t0 = now_ms();
    const uint32_t now = rd32(STEP_COUNTER), steps = now - last_step;
    if (!last_step || steps > GAP_STEPS) {
        reset();
        last_step = now ? now : 1;
        return;
    }
    const float dt = (float)steps / 60.0f;
    last_step = now ? now : 1;
    if (cfg->wet) wet = csh_wet_step(wet, raining, dt);
    sweat_on = cfg->sweat;
    if (cfg->sweat)
        for (int i = 0; i < CHAR_SLOTS; i++) {
            const uint32_t h = CHAR_POOL + (uint32_t)i * CHAR_STRIDE, body = body_of(h);
            if (!body) {
                if (live[i]) csh_fighter_reset(&fighters[i]), health[i] = -1;
                live[i] = 0;
                continue;
            }
            float p[3];
            memcpy(p, (const void *)(uintptr_t)(POS_TABLE + 0x20u * (uint32_t)(int16_t)(rd32(h + 0x7a) & 0xffff)), sizeof p);
            if (!(isfinite(p[0]) && isfinite(p[1]) && isfinite(p[2]))) {
                live[i] = 0;
                continue;
            }
            memcpy(pos[i], p, sizeof p);
            live[i] = 1;
            const uint32_t st = rd32(h + 0xb0);
            const int hp = st ? (int)(int16_t)(rd32(st + 0x144) & 0xffff) : -1;
            const int hurt = hp >= 0 && health[i] >= 0 && hp < health[i];
            health[i] = hp;
            csh_fighter_step(&fighters[i], rd32(body + 0xa0) != 0 || hurt, dt);
        }
    ms_sum += now_ms() - t0;
    ms_n++;
}

float hle_charsheen_wet(void) { return wet; }

float hle_charsheen_sweat_at(const float p[3], float *dist) {
    if (dist) {
        float best = -1;
        for (int i = 0; i < CHAR_SLOTS; i++)
            if (live[i]) {
                const float dx = pos[i][0] - p[0], dy = pos[i][1] - p[1], d = sqrtf(dx * dx + dy * dy);
                if (best < 0 || d < best) best = d;
            }
        *dist = best;
    }
    if (!sweat_on) return 0;
    const int j = csh_match(p, (const float(*)[3])pos, live, CHAR_SLOTS);
    return j < 0 ? 0 : fighters[j].sweat;
}

void hle_charsheen_stats(int *n_live, int *fighting, float *max_sweat, double *frame_ms) {
    int n = 0, f = 0;
    float m = 0;
    for (int i = 0; i < CHAR_SLOTS; i++) {
        if (!live[i]) continue;
        n++;
        f += csh_fighting(&fighters[i]);
        if (fighters[i].sweat > m) m = fighters[i].sweat;
    }
    *n_live = n, *fighting = f, *max_sweat = m;
    *frame_ms = ms_n ? ms_sum / ms_n : 0;
    ms_sum = 0, ms_n = 0;
}
