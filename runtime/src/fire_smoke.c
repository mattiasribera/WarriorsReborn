/* --fire-smoke options, puffs, bursts, quads and texture (fire_smoke.h). */
#include "fire_smoke.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "fire_light.h"

#define SMOKE_PI 3.14159265358979f

int fire_smoke_arg(FireSmokeConfig *c, const char *opt, const char *val) {
    if (!strcmp(opt, "--fire-smoke") || !strcmp(opt, "--no-fire-smoke")) {
        c->on = opt[2] == 'f';
        return 1;
    }
    if (!strcmp(opt, "--fire-smoke-density")) {
        char *end;
        if (!val || !*val) return -1;
        const float f = (float)strtod(val, &end);
        if (*end || !(f >= SMOKE_DENSITY_MIN && f <= SMOKE_DENSITY_MAX)) return -1;   /* NaN fails the range check */
        c->density = f;
        return 2;
    }
    return 0;
}

/* A well-mixed 32-bit hash of two words, and its top 24 bits as [0, 1). */
static uint32_t smoke_hash(uint32_t a, uint32_t b) {
    uint32_t h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u + (a << 6) + (a >> 2));
    h ^= h >> 16;
    h *= 0x85EBCA6Bu;
    h ^= h >> 13;
    h *= 0xC2B2AE35u;
    h ^= h >> 16;
    return h;
}
static float u01(uint32_t h) { return (float)(h >> 8) * (1.0f / 16777216.0f); }
static float smooth01(float e0, float e1, float x) {
    float t = (x - e0) / (e1 - e0);
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return t * t * (3 - 2 * t);
}

int smoke_puff(uint32_t id, int k, double t, const float base[3], float level, SmokePuff *out) {
    if (k < 0 || k >= SMOKE_PER_FIRE) return -1;
    /* Evenly staggered births (a little jitter inside each slot), then a fresh draw per life. */
    const double phase = (k + 0.5 * u01(smoke_hash(id, (uint32_t)k))) / SMOKE_PER_FIRE;
    const double x = t / SMOKE_LIFE + phase;
    const double cyc = floor(x);
    const float age = (float)(x - cyc);
    const uint32_t seed = smoke_hash(id * 131u + (uint32_t)k, (uint32_t)(int64_t)cyc);
    const float dir = 2 * SMOKE_PI * u01(smoke_hash(seed, 1)), reach = SMOKE_SPREAD * (0.4f + 0.6f * u01(smoke_hash(seed, 2)));
    /* A slow wind, the same for every fire, turning over a minute or so; a small per-fire sway. */
    const float wa = (float)(0.1 * t / SMOKE_LIFE) + 0.7f, sway = 0.1f * age * sinf((float)(0.9 * t) + (float)(id % 97));
    const float wind_x = SMOKE_WIND * cosf(wa) * age * SMOKE_LIFE, wind_y = SMOKE_WIND * sinf(wa) * age * SMOKE_LIFE;
    out->pos[0] = base[0] + cosf(dir) * reach * age + wind_x + sway * 0.7071f;
    out->pos[1] = base[1] + sinf(dir) * reach * age + wind_y + sway * 0.7071f;
    out->pos[2] = base[2] + SMOKE_LIFT + SMOKE_RISE * age * (1.15f - 0.15f * age);
    out->size = SMOKE_SIZE0 + (SMOKE_SIZE1 - SMOKE_SIZE0) * sqrtf(age) * (0.8f + 0.4f * u01(smoke_hash(seed, 3)));
    out->alpha = SMOKE_ALPHA * level * smooth01(0, SMOKE_FADE_IN, age) * powf(1 - age, 1.5f);
    out->glow = level * (1 - age) * (1 - age);
    out->rgb[0] = FIRE_R;
    out->rgb[1] = FIRE_G;
    out->rgb[2] = FIRE_B;
    out->spin = 2 * SMOKE_PI * u01(smoke_hash(seed, 4)) + 0.6f * age * (u01(smoke_hash(seed, 5)) - 0.5f);
    return 0;
}

uint32_t smoke_fire_puffs(const LampLight *fires, uint32_t n, double t, const float eye[3], SmokePuff *out, uint32_t cap) {
    uint32_t np = 0, nf = 0;
    for (uint32_t i = 0; i < n && nf < SMOKE_MAX_FIRES; i++) {
        const LampLight *f = &fires[i];
        const float dx = f->pos[0] - eye[0], dy = f->pos[1] - eye[1], dz = f->pos[2] - eye[2];
        const float d = sqrtf(dx * dx + dy * dy + dz * dz);
        const float level = (f->intensity > 1 ? 1 : f->intensity) * (1 - smooth01(SMOKE_FADE_DIST, SMOKE_MAX_DIST, d));
        if (!(level > 0)) continue;
        nf++;
        const float flick = fire_flicker(f->id, t);
        for (int k = 0; k < SMOKE_PER_FIRE && np < cap; k++) {
            SmokePuff *p = &out[np++];
            smoke_puff(f->id, k, t, f->pos, level, p);
            p->glow *= flick;
            memcpy(p->rgb, f->rgb, sizeof p->rgb);
        }
    }
    return np;
}

int smoke_burst_detect(SmokeBursts *s, const LampSprite *c, uint32_t n, double t) {
    for (int i = 0; i < SMOKE_BURST_MAX; i++)
        if (s->b[i].live && t - s->b[i].t0 > SMOKE_BURST_LIFE) s->b[i].live = 0;
    int started = 0;
    const float m2 = SMOKE_BURST_MATCH * SMOKE_BURST_MATCH;
    for (uint32_t i = 0; i < n && s->nprev; i++) {
        if (c[i].weight < SMOKE_BURST_MIN) continue;
        float pw = 0, best = m2;
        for (uint32_t j = 0; j < s->nprev; j++) {
            const float x = c[i].pos[0] - s->prev_pos[j][0], y = c[i].pos[1] - s->prev_pos[j][1], z = c[i].pos[2] - s->prev_pos[j][2];
            const float d = x * x + y * y + z * z;
            if (d <= best) best = d, pw = s->prev_w[j];
        }
        if (c[i].weight - pw < SMOKE_BURST_JUMP) continue;
        int near = 0, slot = 0;
        for (int b = 0; b < SMOKE_BURST_MAX; b++) {
            const SmokeBurst *q = &s->b[b];
            if (q->live) {
                const float x = c[i].pos[0] - q->pos[0], y = c[i].pos[1] - q->pos[1], z = c[i].pos[2] - q->pos[2];
                near |= x * x + y * y + z * z <= m2;
            }
            /* a free slot, else the oldest */
            const SmokeBurst *o = &s->b[slot];
            if (o->live && (!q->live || q->t0 < o->t0)) slot = b;
        }
        if (near) continue;
        SmokeBurst *q = &s->b[slot];
        memcpy(q->pos, c[i].pos, sizeof q->pos);
        q->t0 = t;
        q->seed = smoke_hash(++s->seeds, 0xB0057u);
        q->live = 1;
        started++;
    }
    s->nprev = n < SMOKE_BURST_PREV ? n : SMOKE_BURST_PREV;
    for (uint32_t j = 0; j < s->nprev; j++) {
        memcpy(s->prev_pos[j], c[j].pos, sizeof s->prev_pos[j]);
        s->prev_w[j] = c[j].weight;
    }
    return started;
}

int smoke_burst_puff(const SmokeBurst *b, int k, double t, SmokePuff *out) {
    if (k < 0 || k >= SMOKE_BURST_PUFFS || !b->live) return -1;
    const float age = (float)((t - b->t0) / SMOKE_BURST_LIFE);
    if (!(age >= 0 && age < 1)) return -1;
    const uint32_t h = smoke_hash(b->seed, (uint32_t)k);
    const float az = 2 * SMOKE_PI * u01(smoke_hash(h, 1)), el = 0.9f * u01(smoke_hash(h, 2));
    const float reach = SMOKE_BURST_RADIUS * (0.55f + 0.45f * u01(smoke_hash(h, 3))) * (1 - expf(-5 * age));
    const float d[3] = {cosf(el) * cosf(az), cosf(el) * sinf(az), sinf(el)};
    for (int a = 0; a < 3; a++) out->pos[a] = b->pos[a] + d[a] * reach;
    out->pos[2] += SMOKE_BURST_RISE * age;
    out->size = SMOKE_BURST_SIZE0 + (SMOKE_BURST_SIZE1 - SMOKE_BURST_SIZE0) * sqrtf(age);
    out->alpha = SMOKE_BURST_ALPHA * smooth01(0, 0.04f, age) * powf(1 - age, 1.3f);
    out->glow = expf(-SMOKE_BURST_COOL * age);
    out->rgb[0] = FIRE_R;
    out->rgb[1] = FIRE_G;
    out->rgb[2] = FIRE_B;
    out->spin = 2 * SMOKE_PI * u01(smoke_hash(h, 4)) + 0.8f * age;
    return 0;
}

uint32_t smoke_burst_puffs(const SmokeBursts *s, double t, SmokePuff *out, uint32_t cap) {
    uint32_t n = 0;
    for (int b = 0; b < SMOKE_BURST_MAX; b++)
        for (int k = 0; k < SMOKE_BURST_PUFFS && n < cap; k++)
            if (!smoke_burst_puff(&s->b[b], k, t, &out[n])) n++;
    return n;
}

static uint32_t to8(float x) {
    x = x < 0 ? 0 : x > 1 ? 1 : x;
    return (uint32_t)lroundf(x * 255);
}
uint32_t smoke_argb(const float rgb[3], float glow, float alpha) {
    uint32_t c = to8(alpha) << 24;
    for (int i = 0; i < 3; i++) c |= to8(SMOKE_GREY + rgb[i] * glow * SMOKE_GLOW) << (16 - 8 * i);
    return c;
}

typedef struct {
    float vp[3], half, alpha;
    uint32_t i;
} SmokeQuad;
uint32_t smoke_build(const SmokePuff *p, uint32_t n, const SmokeCam *c, float density, RVertex *v, uint32_t *idx) {
    SmokeQuad q[SMOKE_MAX_PUFFS];
    uint32_t nq = 0;
    const float *m = c->view;
    for (uint32_t i = 0; i < n && nq < SMOKE_MAX_PUFFS; i++) {
        float vp[3];
        for (int a = 0; a < 3; a++) vp[a] = p[i].pos[0] * m[a] + p[i].pos[1] * m[4 + a] + p[i].pos[2] * m[8 + a] + m[12 + a];
        const float d = -vp[2];
        if (!(d >= SMOKE_NEAR_MIN)) continue;
        float alpha = p[i].alpha * density * smooth01(SMOKE_NEAR_MIN, SMOKE_NEAR_FULL, d);
        alpha = alpha > 1 ? 1 : alpha;
        if (alpha * 255 < 1) continue;
        float half = 0.5f * p[i].size;
        if (half * c->py / d > SMOKE_MAX_SCREEN) half = SMOKE_MAX_SCREEN * d / c->py;   /* the overdraw bound */
        memcpy(q[nq].vp, vp, sizeof vp);
        q[nq].half = half;
        q[nq].alpha = alpha;
        q[nq].i = i;
        nq++;
    }
    /* back to front (farthest first): insertion sort, the pool is small */
    for (uint32_t i = 1; i < nq; i++) {
        const SmokeQuad x = q[i];
        uint32_t j = i;
        for (; j > 0 && q[j - 1].vp[2] > x.vp[2]; j--) q[j] = q[j - 1];
        q[j] = x;
    }
    static const float corner[4][2] = {{-1, 1}, {1, 1}, {1, -1}, {-1, -1}};   /* top left first (uv 0,0) */
    static const uint32_t tri[6] = {0, 1, 2, 0, 2, 3};
    for (uint32_t k = 0; k < nq; k++) {
        const SmokePuff *s = &p[q[k].i];
        const float cs = cosf(s->spin), sn = sinf(s->spin), h = q[k].half, w = -q[k].vp[2];
        for (int e = 0; e < 4; e++) {
            const float ox = (corner[e][0] * cs - corner[e][1] * sn) * h, oy = (corner[e][0] * sn + corner[e][1] * cs) * h;
            /* the lower corners (view y) take the whole glow, the upper ones SMOKE_TOP_GLOW of it */
            float low = 0.5f - 0.5f * oy / (h * 1.41421356f);
            low = low < 0 ? 0 : low > 1 ? 1 : low;
            const float glow = s->glow * (SMOKE_TOP_GLOW + (1 - SMOKE_TOP_GLOW) * low);
            RVertex *o = &v[k * 4 + e];
            memset(o, 0, sizeof *o);
            o->x = c->px * (q[k].vp[0] + ox);
            o->y = c->py * (q[k].vp[1] + oy);
            o->w = w;
            o->z = c->depth_a * w - c->depth_b;
            o->color = smoke_argb(s->rgb, glow, q[k].alpha);
            o->tex[0][0] = (corner[e][0] + 1) * 0.5f;
            o->tex[0][1] = (1 - corner[e][1]) * 0.5f;
            o->tex[0][3] = 1;
        }
        for (int e = 0; e < 6; e++) idx[k * 6 + e] = k * 4 + tri[e];
    }
    return nq;
}

/* Smooth value noise on a lattice of cell texels, wrapped every size texels. */
static float vnoise(float x, float y, int cell, int size, uint32_t salt) {
    const int n = size / cell;
    const float fx = x / (float)cell, fy = y / (float)cell;
    const int x0 = (int)floorf(fx), y0 = (int)floorf(fy);
    const float tx = fx - (float)x0, ty = fy - (float)y0;
    const float sx = tx * tx * (3 - 2 * tx), sy = ty * ty * (3 - 2 * ty);
    float v[2][2];
    for (int j = 0; j < 2; j++)
        for (int i = 0; i < 2; i++)
            v[j][i] = u01(smoke_hash((uint32_t)(((x0 + i) % n + n) % n) * 977u + salt, (uint32_t)(((y0 + j) % n + n) % n)));
    return (v[0][0] * (1 - sx) + v[0][1] * sx) * (1 - sy) + (v[1][0] * (1 - sx) + v[1][1] * sx) * sy;
}

void smoke_texture(uint32_t *px, int size) {
    const float c = 0.5f * (float)size, r0 = 0.5f * (float)size - 1.5f;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            const float fx = (float)x + 0.5f, fy = (float)y + 0.5f;
            const float dx = (fx - c) / r0, dy = (fy - c) / r0;
            const float r2 = dx * dx + dy * dy;
            float a = 0;
            if (r2 < 1) {
                /* turbulence: three octaves, the edge eaten more than the core */
                const float nz = 0.5f * vnoise(fx, fy, 16, size, 11) + 0.3f * vnoise(fx, fy, 8, size, 23) + 0.2f * vnoise(fx, fy, 4, size, 37);
                const float fall = (1 - r2) * (1 - r2);
                a = fall * (0.55f + 0.45f * nz) * (0.75f + 0.25f * (1 - r2));
            }
            px[y * size + x] = to8(a) << 24 | 0xFFFFFFu;
        }
}
