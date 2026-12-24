/* --fight-fx options, particle pools and simulation, fall detector, quads and atlas (fight_fx.h). */
#include "fight_fx.h"
#include <math.h>
#include <string.h>

int fight_fx_arg(FightFxConfig *c, const char *opt) {
    if (!strcmp(opt, "--fight-fx") || !strcmp(opt, "--no-fight-fx")) {
        c->on = opt[2] != 'n';
        return 1;
    }
    return 0;
}

/* ---- pools ---- */

static uint32_t rnd(FightFx *s) {
    uint32_t x = s->rng;
    x ^= x << 13, x ^= x >> 17, x ^= x << 5;
    return s->rng = x;
}
static float rnd01(FightFx *s) { return (float)(rnd(s) >> 8) * (1.0f / 16777216.0f); }
static float rnd_in(FightFx *s, float a, float b) { return a + (b - a) * rnd01(s); }

void ffx_reset(FightFx *s, uint32_t seed) {
    memset(s, 0, sizeof *s);
    s->rng = seed ? seed : 0x9e3779b9u;
}

/* A free particle of a pool, else the one furthest through its life. */
static FfxParticle *take(FfxParticle *pool, int n) {
    FfxParticle *best = &pool[0];
    float worst = -1;
    for (int i = 0; i < n; i++) {
        if (!pool[i].live) {
            best = &pool[i];
            break;
        }
        const float f = pool[i].age / pool[i].life;
        if (f > worst) worst = f, best = &pool[i];
    }
    memset(best, 0, sizeof *best);
    best->live = 1;
    return best;
}

void ffx_hit(FightFx *s, const float p[3], int weapon) {
    const int n = weapon ? FFX_WEAPON_SPARKS : FFX_HIT_SPARKS;
    for (int k = 0; k < n; k++) {
        FfxParticle *q = take(s->sparks, FFX_SPARKS);
        /* a random direction, mostly upwards and outwards */
        const float a = rnd_in(s, 0, 6.2831853f), z = rnd_in(s, -0.3f, 1.0f), h = sqrtf(1 - z * z);
        const float sp = weapon ? rnd_in(s, 3.0f, 7.0f) : rnd_in(s, 2.5f, 5.5f);
        memcpy(q->p, p, sizeof q->p);
        q->v[0] = cosf(a) * h * sp, q->v[1] = sinf(a) * h * sp, q->v[2] = z * sp;
        q->life = rnd_in(s, 0.15f, 0.35f);
        q->size = rnd_in(s, 0.007f, 0.013f);
        q->kind = FFX_SPARK;
    }
    FfxParticle *f = take(s->sparks, FFX_SPARKS);
    memcpy(f->p, p, sizeof f->p);
    f->life = 0.08f;
    f->size = weapon ? 0.2f : 0.15f;
    f->kind = FFX_FLASH;
    f->var = (uint8_t)rnd(s);
}

void ffx_blood(FightFx *s, const float p[3], float ground, int amount) {
    if (amount <= 0) return;
    int n = FFX_DROPS_MIN + amount / 4;
    if (n > FFX_DROPS_MAX) n = FFX_DROPS_MAX;
    for (int k = 0; k < n; k++) {
        FfxParticle *q = take(s->drops, FFX_DROPS);
        const float a = rnd_in(s, 0, 6.2831853f), sp = rnd_in(s, 0.8f, 2.2f);
        memcpy(q->p, p, sizeof q->p);
        q->v[0] = cosf(a) * sp, q->v[1] = sinf(a) * sp, q->v[2] = rnd_in(s, 0.8f, 2.5f);
        q->life = 3.0f;   /* until it lands */
        q->size = rnd_in(s, 0.012f, 0.022f);
        q->ground = ground;
        q->kind = FFX_DROP;
        q->var = (uint8_t)rnd(s);
    }
}

void ffx_dust(FightFx *s, const float p[3]) {
    for (int k = 0; k < FFX_DUST_PUFFS; k++) {
        FfxParticle *q = take(s->dust, FFX_DUST);
        const float a = 6.2831853f * ((float)k + rnd01(s) * 0.6f) / FFX_DUST_PUFFS, c = cosf(a), sn = sinf(a);
        const float sp = rnd_in(s, 0.8f, 1.4f);
        q->p[0] = p[0] + c * 0.15f, q->p[1] = p[1] + sn * 0.15f, q->p[2] = p[2] + 0.1f;
        q->v[0] = c * sp, q->v[1] = sn * sp, q->v[2] = rnd_in(s, 0.15f, 0.35f);
        q->life = rnd_in(s, 0.9f, 1.5f);
        q->size = rnd_in(s, 0.16f, 0.22f);
        q->kind = FFX_DUST_PUFF;
        q->var = (uint8_t)rnd(s);
    }
}

/* A landed drop: a pool on the ground, or a bigger one where a fresh pool already lies. */
static void land(FightFx *s, const FfxParticle *d) {
    for (int i = 0; i < FFX_SPLATS; i++) {
        FfxParticle *q = &s->splats[i];
        const float dx = q->p[0] - d->p[0], dy = q->p[1] - d->p[1];
        if (q->live && q->age < 0.5f && dx * dx + dy * dy < 0.12f * 0.12f) {
            q->size = fminf(q->size + 0.015f, 0.2f);
            return;
        }
    }
    FfxParticle *q = take(s->splats, FFX_SPLATS);
    q->p[0] = d->p[0], q->p[1] = d->p[1], q->p[2] = d->ground + 0.012f;   /* just above the ground: no fight with its depth */
    q->life = FFX_SPLAT_LIFE;
    q->size = d->size * 3.5f;
    q->kind = FFX_SPLAT;
    q->var = d->var;
}

static void step_pool(FightFx *s, FfxParticle *pool, int n, float dt, float drag, float g) {
    const float e = drag > 0 ? expf(-drag * dt) : 1.0f;
    for (int i = 0; i < n; i++) {
        FfxParticle *q = &pool[i];
        if (!q->live) continue;
        q->age += dt;
        if (q->age >= q->life) {
            q->live = 0;
            continue;
        }
        const float nv[3] = {q->v[0] * e, q->v[1] * e, q->v[2] * e - g * dt};
        for (int k = 0; k < 3; k++) q->p[k] += 0.5f * (q->v[k] + nv[k]) * dt, q->v[k] = nv[k];
        if (q->kind == FFX_DROP && q->v[2] < 0 && q->p[2] <= q->ground) {
            q->p[2] = q->ground;
            land(s, q);
            q->live = 0;
        }
    }
}

void ffx_step(FightFx *s, float dt) {
    if (!(dt > 0)) return;
    if (dt > FFX_STEP_MAX) dt = FFX_STEP_MAX;
    step_pool(s, s->sparks, FFX_SPARKS, dt, 1.5f, FFX_GRAVITY);
    step_pool(s, s->drops, FFX_DROPS, dt, 0.4f, FFX_GRAVITY);
    step_pool(s, s->dust, FFX_DUST, dt, 3.0f, 0);
    step_pool(s, s->splats, FFX_SPLATS, dt, 0, 0);
}

int ffx_count(const FightFx *s, int kind) {
    const FfxParticle *pools[4] = {s->sparks, s->drops, s->splats, s->dust};
    const int sizes[4] = {FFX_SPARKS, FFX_DROPS, FFX_SPLATS, FFX_DUST};
    int n = 0;
    for (int p = 0; p < 4; p++)
        for (int i = 0; i < sizes[p]; i++) n += pools[p][i].live && pools[p][i].kind == kind;
    return n;
}

/* ---- fall detector ---- */

int ffx_fall_update(FfxFall *f, float height, uint32_t step) {
    if (!f->valid) {
        f->valid = 1;
        f->down = height < FFX_DOWN_H;
        f->stood = height > FFX_STAND_H ? step : step - FFX_FALL_STEPS - 1;
        return 0;
    }
    if (height > FFX_STAND_H) {
        f->stood = step;
        f->down = 0;
        return 0;
    }
    if (height < FFX_DOWN_H && !f->down) {
        f->down = 1;
        return step - f->stood <= FFX_FALL_STEPS;
    }
    return 0;
}

/* ---- draw list ---- */

static uint32_t argb(float a, float r, float g, float b) {
    const float c[4] = {a, r, g, b};
    uint32_t o = 0;
    for (int k = 0; k < 4; k++) {
        const float x = c[k] < 0 ? 0 : c[k] > 1 ? 1 : c[k];
        o = o << 8 | (uint32_t)lroundf(x * 255);
    }
    return o;
}

static int put(FfxDraw *out, int n, int max, const FfxParticle *q) {
    if (n >= max) return n;
    FfxDraw *d = &out[n];
    const float t = q->age / q->life;
    memcpy(d->p, q->p, sizeof d->p);
    memset(d->d, 0, sizeof d->d);
    d->kind = q->kind, d->var = q->var;
    switch (q->kind) {
    case FFX_SPARK:   /* a streak back along its motion, white-hot to orange */
        for (int k = 0; k < 3; k++) d->d[k] = -q->v[k] * 0.03f;
        d->size = q->size;
        d->color = argb(powf(1 - t, 0.7f), 1, 0.94f - 0.55f * t, 0.7f * (1 - t) * (1 - t));
        break;
    case FFX_FLASH:
        d->size = q->size * (0.7f + 0.6f * t);
        d->color = argb((1 - t) * (1 - t), 1, 0.93f, 0.78f);
        break;
    case FFX_DROP:
        d->size = q->size;
        d->color = 0xffffffffu;   /* the atlas tile carries its colour and highlight */
        break;
    case FFX_SPLAT: {
        const float left = q->life - q->age;
        d->size = q->size * fminf(1, 0.4f + q->age / 0.15f * 0.6f);
        d->color = argb(left < FFX_SPLAT_FADE ? left / FFX_SPLAT_FADE : 1, 1, 1, 1);
        break;
    }
    default: {   /* dust: a quick rise, a slow fade, growing */
        const float a = 0.34f * (0.3f + 0.7f * fminf(1, t / 0.1f)) * (1 - t);
        d->size = q->size * (1 + 1.6f * t);
        d->color = argb(a, 0.6f, 0.56f, 0.5f);
        break;
    }
    }
    return n + 1;
}

int ffx_snapshot(const FightFx *s, FfxDraw *out, int max, int *n_alpha) {
    int n = 0;
    for (int i = 0; i < FFX_SPLATS; i++)
        if (s->splats[i].live) n = put(out, n, max, &s->splats[i]);
    for (int i = 0; i < FFX_DUST; i++)
        if (s->dust[i].live) n = put(out, n, max, &s->dust[i]);
    for (int i = 0; i < FFX_DROPS; i++)
        if (s->drops[i].live) n = put(out, n, max, &s->drops[i]);
    *n_alpha = n;
    for (int i = 0; i < FFX_SPARKS; i++)
        if (s->sparks[i].live) n = put(out, n, max, &s->sparks[i]);
    return n;
}

/* ---- quads ---- */

static void norm3(float v[3]) {
    const float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (l > 1e-12f) v[0] /= l, v[1] /= l, v[2] /= l;
}
static void cross3(const float a[3], const float b[3], float o[3]) {
    o[0] = a[1] * b[2] - a[2] * b[1], o[1] = a[2] * b[0] - a[0] * b[2], o[2] = a[0] * b[1] - a[1] * b[0];
}

/* Atlas tiles: 0 glow (top left), 1 drop (top right), 2 dust (bottom left), 3 pool (bottom right). */
static int tile_of(int kind) {
    switch (kind) {
    case FFX_DROP: return 1;
    case FFX_DUST_PUFF: return 2;
    case FFX_SPLAT: return 3;
    default: return 0;
    }
}

int ffx_quads(const FfxDraw *d, int n, const float m[4][4], RVertex *v, uint32_t *idx) {
    float right[3] = {m[0][0], m[0][1], m[0][2]}, up[3] = {m[1][0], m[1][1], m[1][2]}, fwd[3] = {m[3][0], m[3][1], m[3][2]};
    norm3(right), norm3(up), norm3(fwd);
    int q = 0;
    for (int i = 0; i < n; i++) {
        const FfxDraw *e = &d[i];
        float c[4][3];   /* corners: (-,-) (+,-) (-,+) (+,+) */
        if (e->kind == FFX_SPARK) {
            /* from p to p + d, 2 x size wide across the view */
            const float *axis = e->d;
            float side[3];
            cross3(axis, fwd, side);
            norm3(side);
            if (side[0] * side[0] + side[1] * side[1] + side[2] * side[2] < 0.5f) memcpy(side, right, sizeof side);
            for (int k = 0; k < 3; k++) {
                c[0][k] = e->p[k] - side[k] * e->size, c[1][k] = e->p[k] + side[k] * e->size;
                c[2][k] = c[0][k] + axis[k], c[3][k] = c[1][k] + axis[k];
            }
        } else {
            const float a = (float)e->var * (6.2831853f / 256.0f), ca = cosf(a), sa = sinf(a);
            float ax[3], ay[3];
            if (e->kind == FFX_SPLAT) {   /* flat on the ground, turned by var */
                ax[0] = ca, ax[1] = sa, ax[2] = 0;
                ay[0] = -sa, ay[1] = ca, ay[2] = 0;
            } else if (e->kind == FFX_DUST_PUFF) {   /* facing the camera, turned by var */
                for (int k = 0; k < 3; k++) ax[k] = right[k] * ca + up[k] * sa, ay[k] = -right[k] * sa + up[k] * ca;
            } else {
                memcpy(ax, right, sizeof ax), memcpy(ay, up, sizeof ay);
            }
            for (int k = 0; k < 3; k++) {
                const float x = ax[k] * e->size, y = ay[k] * e->size;
                c[0][k] = e->p[k] - x - y, c[1][k] = e->p[k] + x - y;
                c[2][k] = e->p[k] - x + y, c[3][k] = e->p[k] + x + y;
            }
        }
        RVertex *o = &v[q * 4];
        int behind = 0;
        const int t = tile_of(e->kind);
        const float u0 = (float)(t & 1) * 0.5f, v0 = (float)(t >> 1) * 0.5f;
        for (int k = 0; k < 4; k++) {
            float clip[4];
            for (int r = 0; r < 4; r++) clip[r] = m[r][0] * c[k][0] + m[r][1] * c[k][1] + m[r][2] * c[k][2] + m[r][3];
            behind |= clip[3] < 0.05f;
            memset(&o[k], 0, sizeof o[k]);
            o[k].x = clip[0], o[k].y = clip[1], o[k].z = clip[2], o[k].w = clip[3];
            o[k].color = e->color;
            o[k].tex[0][0] = u0 + (k & 1 ? 0.5f : 0.0f);
            o[k].tex[0][1] = v0 + (k & 2 ? 0.0f : 0.5f);   /* the + side is the top of the tile */
            o[k].tex[0][3] = 1;
        }
        if (behind) continue;
        static const uint8_t quad[6] = {0, 1, 2, 2, 1, 3};
        for (int k = 0; k < 6; k++) idx[q * 6 + k] = (uint32_t)(q * 4 + quad[k]);
        q++;
    }
    return q;
}

/* ---- atlas ---- */

static float hash2(int x, int y) {
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return (float)((h ^ (h >> 16)) & 0xffff) / 65535.0f;
}
static float vnoise(float x, float y) {
    const int ix = (int)floorf(x), iy = (int)floorf(y);
    const float fx = x - (float)ix, fy = y - (float)iy;
    const float a = hash2(ix, iy), b = hash2(ix + 1, iy), c = hash2(ix, iy + 1), d = hash2(ix + 1, iy + 1);
    const float sx = fx * fx * (3 - 2 * fx), sy = fy * fy * (3 - 2 * fy);
    return (a + (b - a) * sx) * (1 - sy) + (c + (d - c) * sx) * sy;
}
static float clamp01(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }

/* One texel of a tile (x, y: 1-30 from its top left), as alpha and rgb 0-1. */
static void tile_texel(int t, int x, int y, float *a, float rgb[3]) {
    const float px = (float)x + 0.5f - 16, py = (float)y + 0.5f - 16;   /* from the centre */
    const float r = sqrtf(px * px + py * py);
    switch (t) {
    case 0: {   /* glow: white, soft */
        const float f = clamp01(1 - r / 14.5f);
        *a = f * f;
        rgb[0] = rgb[1] = rgb[2] = 1;
        break;
    }
    case 1: {   /* drop: a dark red bead with a wet highlight up left and a faint rim light down right */
        const float R = 11, k = r / R;
        *a = clamp01((R + 0.75f - r) / 1.5f);
        const float shade = 0.5f + 0.5f * (1 - k * k);
        rgb[0] = 0.24f * shade, rgb[1] = 0.008f * shade, rgb[2] = 0.015f * shade;   /* dark: the night street lights it little */
        const float hx = px + 4, hy = py + 4.5f, h = 0.9f * expf(-(hx * hx + hy * hy) / (2 * 1.7f * 1.7f));
        const float lx = px - 5, ly = py - 5, l = 0.12f * expf(-(lx * lx + ly * ly) / (2 * 2.0f * 2.0f));
        for (int c = 0; c < 3; c++) rgb[c] = rgb[c] * (1 - h) + h + l * (c ? 0.2f : 0.6f);
        break;
    }
    case 2: {   /* dust: a soft, cloudy puff (the vertex colour tints it) */
        const float f = clamp01(1 - r / 14.5f), nz = 0.55f + 0.45f * vnoise((float)x / 5.0f, (float)y / 5.0f);
        *a = clamp01(powf(f, 1.5f) * nz * 1.2f);
        rgb[0] = rgb[1] = rgb[2] = 0.85f + 0.15f * nz;
        break;
    }
    default: {   /* pool: an uneven dark red puddle with a wet sheen and a few satellite drops */
        const float ang = atan2f(py, px);
        const float R = 9.5f * (1 + 0.16f * sinf(3 * ang + 1) + 0.1f * sinf(5 * ang + 2) + 0.06f * sinf(7 * ang));
        float in = clamp01((R + 0.75f - r) / 1.5f);
        static const float sat[3][3] = {{11, -6, 1.6f}, {-9, 9, 1.3f}, {4, 12.5f, 1.1f}};
        for (int s = 0; s < 3; s++) {
            const float dx = px - sat[s][0], dy = py - sat[s][1];
            in = fmaxf(in, clamp01((sat[s][2] + 0.6f - sqrtf(dx * dx + dy * dy)) / 1.2f));
        }
        *a = in * 0.85f;
        const float depth = clamp01(1 - r / 12);
        rgb[0] = 0.1f + 0.08f * depth, rgb[1] = 0.006f, rgb[2] = 0.01f;   /* nearly black red where it pools deepest */
        /* the sheen: a soft elongated highlight */
        const float sx = (px + 2.5f) / 5.0f, sy = (py + 3.0f) / 1.8f, sh = 0.45f * expf(-(sx * sx + sy * sy));
        for (int c = 0; c < 3; c++) rgb[c] = rgb[c] * (1 - sh) + sh * (c ? 0.75f : 0.9f);
        break;
    }
    }
}

void ffx_texture(uint32_t *texels) {
    const int S = FFX_TEX_SIZE, H = S / 2;
    for (int y = 0; y < S; y++)
        for (int x = 0; x < S; x++) {
            const int tx = x % H, ty = y % H, t = (x / H) + 2 * (y / H);
            float a = 0, rgb[3] = {0, 0, 0};
            if (tx > 0 && ty > 0 && tx < H - 1 && ty < H - 1) tile_texel(t, tx, ty, &a, rgb);
            if (a <= 0) rgb[0] = rgb[1] = rgb[2] = 0;
            texels[y * S + x] = argb(a, rgb[0], rgb[1], rgb[2]);
        }
    /* the mips: 2 x 2 box averages */
    uint32_t *src = texels;
    for (int l = 1, w = S / 2; l < FFX_TEX_LEVELS; l++, w /= 2) {
        uint32_t *dst = src + 4 * w * w;
        for (int y = 0; y < w; y++)
            for (int x = 0; x < w; x++) {
                uint32_t o = 0;
                for (int sh = 24; sh >= 0; sh -= 8) {
                    const uint32_t sum = (src[4 * w * y + 2 * x] >> sh & 0xff) + (src[4 * w * y + 2 * x + 1] >> sh & 0xff) +
                                         (src[4 * w * y + 2 * w + 2 * x] >> sh & 0xff) + (src[4 * w * y + 2 * w + 2 * x + 1] >> sh & 0xff);
                    o |= ((sum + 2) / 4) << sh;
                }
                dst[y * w + x] = o;
            }
        src = dst;
    }
}
