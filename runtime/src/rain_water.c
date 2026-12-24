/* --rain-water and --wet-footprints, the game-independent part (rain_water.h). */
#include "rain_water.h"
#include <math.h>
#include <string.h>

int rain_water_arg(RainWaterConfig *c, const char *opt) {
    if (!strcmp(opt, "--rain-water")) return c->water = 1, 1;
    if (!strcmp(opt, "--no-rain-water")) return c->water = 0, 1;
    if (!strcmp(opt, "--wet-footprints")) return c->footprints = 1, 1;
    if (!strcmp(opt, "--no-wet-footprints")) return c->footprints = 0, 1;
    return 0;
}

static float clamp01(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }
static float smooth(float a, float b, float x) {
    const float t = clamp01((x - a) / (b - a));
    return t * t * (3 - 2 * t);
}
static uint32_t argb(float a, float r, float g, float b) {
    return (uint32_t)(clamp01(a) * 255 + 0.5f) << 24 | (uint32_t)(clamp01(r) * 255 + 0.5f) << 16 | (uint32_t)(clamp01(g) * 255 + 0.5f) << 8 |
           (uint32_t)(clamp01(b) * 255 + 0.5f);
}
/* wet.frag hash3, bit for bit: three values in [0, 1). */
static void hash3(uint32_t x, uint32_t y, uint32_t z, float out[3]) {
    uint32_t v[3] = {x * 1664525u + 1013904223u, y * 1664525u + 1013904223u, z * 1664525u + 1013904223u};
    v[0] += v[1] * v[2];
    v[1] += v[2] * v[0];
    v[2] += v[0] * v[1];
    for (int i = 0; i < 3; i++) v[i] ^= v[i] >> 16;
    v[0] += v[1] * v[2];
    v[1] += v[2] * v[0];
    v[2] += v[0] * v[1];
    for (int i = 0; i < 3; i++) out[i] = (float)(v[i] >> 8) * (1.0f / 16777216.0f);
}

/* ---- drips ---- */

uint32_t rw_drip_edges(const MatMap *m, RwEdge *out, uint32_t cap) {
    if (!m || !m->texels || m->w <= 0 || m->h <= 0 || !(m->cell > 0)) return 0;
    static const int dx[4] = {-1, 1, 0, 0}, dy[4] = {0, 0, -1, 1};
    uint32_t n = 0;
    for (int y = 0; y < m->h; y++)
        for (int x = 0; x < m->w; x++) {
            const uint32_t h0 = m->texels[2 * ((size_t)y * (size_t)m->w + (size_t)x)] & 0xfffu;
            if (!h0) continue;
            const float zt = m->z0 + (float)(h0 - 1) * m->zstep;
            for (int d = 0; d < 4; d++) {
                const int nx = x + dx[d], ny = y + dy[d];
                if (nx < 0 || ny < 0 || nx >= m->w || ny >= m->h) continue;
                const uint32_t hn = m->texels[2 * ((size_t)ny * (size_t)m->w + (size_t)nx)] & 0xfffu;
                if (!hn) continue;
                const float zn = m->z0 + (float)(hn - 1) * m->zstep, fall = zt - zn;
                if (fall < RW_DRIP_FALL_MIN || fall > RW_DRIP_FALL_MAX) continue;
                if (n >= cap) return n;
                RwEdge *e = &out[n++];
                const float out_d = 0.5f * m->cell + RW_DRIP_OUT;
                e->p[0] = m->x0 + ((float)x + 0.5f) * m->cell + (float)dx[d] * out_d;
                e->p[1] = m->y0 + ((float)y + 0.5f) * m->cell + (float)dy[d] * out_d;
                e->p[2] = zt;
                e->ground = zn;
                e->t[0] = (float)-dy[d], e->t[1] = (float)dx[d];
                e->len = m->cell;
                float h[3];
                hash3((uint32_t)x, (uint32_t)y, 0x9E3779B9u + (uint32_t)d, h);
                e->seed = (uint32_t)(h[0] * 16777216.0f) ^ (uint32_t)(h[1] * 16777216.0f) << 8;
            }
        }
    return n;
}

int rw_drips(const RwEdge *e, uint32_t n, const float eye[3], double t, float level, FfxDraw *out, int cap) {
    if (!(level > 0) || cap <= 0) return 0;
    /* the nearest RW_DRIP_ACTIVE edges within the range (sorted by distance, ties by index) */
    uint32_t pick[RW_DRIP_ACTIVE];
    float dist[RW_DRIP_ACTIVE];
    int np = 0;
    for (uint32_t i = 0; i < n; i++) {
        const float ex = e[i].p[0] - eye[0], ey = e[i].p[1] - eye[1], d = sqrtf(ex * ex + ey * ey);
        if (!(d < RW_DRIP_RANGE)) continue;
        if (np == RW_DRIP_ACTIVE && d >= dist[np - 1]) continue;
        int k = np < RW_DRIP_ACTIVE ? np++ : np - 1;
        while (k > 0 && dist[k - 1] > d) dist[k] = dist[k - 1], pick[k] = pick[k - 1], k--;
        dist[k] = d, pick[k] = i;
    }
    const float g = FFX_GRAVITY;
    int q = 0;
    for (int s = 0; s < np; s++) {
        const RwEdge *E = &e[pick[s]];
        float h[3];
        hash3(E->seed, 0x51ED270Bu, 7u, h);
        if (h[0] >= RW_DRIP_SHARE) continue;
        const float fall = E->p[2] - E->ground;
        if (!(fall > 0)) continue;
        const double period = RW_DRIP_PERIOD_MIN + (RW_DRIP_PERIOD_MAX - RW_DRIP_PERIOD_MIN) * h[1], phase = h[2] * period;
        const float tf = sqrtf(2 * fall / g);
        const float base = RW_DRIP_ALPHA * clamp01(level) * (1 - smooth(RW_DRIP_RANGE - RW_DRIP_FADE, RW_DRIP_RANGE, dist[s]));
        const double kf = floor((t - phase) / period);
        for (int j = 0; j < RW_DRIP_INFLIGHT; j++) {
            const double kk = kf - j, age = t - (phase + kk * period);
            if (age < 0 || age >= tf + RW_SPLASH_LIFE) continue;
            float r[3];
            hash3(E->seed, (uint32_t)(int64_t)kk, 0x2545F491u, r);
            const float off = (r[0] - 0.5f) * 0.9f * E->len;
            const float x = E->p[0] + E->t[0] * off, y = E->p[1] + E->t[1] * off;
            if (age < tf) {   /* falling: a streak back up along its last ~30 ms */
                const float a = (float)age, z = E->p[2] - 0.5f * g * a * a, len = fminf(fmaxf(g * a * 0.03f, 0.02f), 0.3f);
                const uint32_t col = argb(base * 0.9f, 0.78f, 0.84f, 0.92f);
                if (!(col >> 24)) continue;
                if (q >= cap) return q;
                FfxDraw *o = &out[q++];
                memset(o, 0, sizeof *o);
                o->kind = FFX_SPARK;
                o->p[0] = x, o->p[1] = y, o->p[2] = z;
                o->d[2] = len;
                o->size = 0.007f;
                o->color = col;
                continue;
            }
            /* landed: a ring on the ground and droplets thrown up */
            const float tau = (float)age - tf, a = tau / RW_SPLASH_LIFE;
            const uint32_t ring = argb(base * 0.8f * (1 - a) * (1 - a), 0.85f, 0.9f, 0.95f);
            if (ring >> 24) {
                if (q >= cap) return q;
                FfxDraw *o = &out[q++];
                memset(o, 0, sizeof *o);
                o->kind = FFX_SPLAT;
                o->p[0] = x, o->p[1] = y, o->p[2] = E->ground + 0.01f;
                o->size = 0.05f + 0.15f * a;
                o->var = (uint8_t)(r[1] * 255);
                o->color = ring;
            }
            const uint32_t dc = argb(base * (1 - a), 0.82f, 0.88f, 0.95f);
            if (!(dc >> 24)) continue;
            for (int i = 0; i < RW_SPLASH_DROPLETS; i++) {
                const float ang = 6.2831853f * ((float)i + r[2]) / RW_SPLASH_DROPLETS, hs = 0.45f + 0.2f * r[1], vs = 1.0f + 0.4f * r[0];
                const float z = fmaxf(E->ground + vs * tau - 0.5f * g * tau * tau, E->ground);
                if (q >= cap) return q;
                FfxDraw *o = &out[q++];
                memset(o, 0, sizeof *o);
                o->kind = FFX_DROP;
                o->p[0] = x + cosf(ang) * hs * tau, o->p[1] = y + sinf(ang) * hs * tau, o->p[2] = z;
                o->size = 0.012f;
                o->color = dc;
            }
        }
    }
    return q;
}

/* ---- wet footprints ---- */

static float vnoise(float x, float y) {
    const float ix = floorf(x), iy = floorf(y);
    float fx = x - ix, fy = y - iy;
    fx = fx * fx * (3 - 2 * fx), fy = fy * fy * (3 - 2 * fy);
    const uint32_t cx = (uint32_t)(int32_t)ix, cy = (uint32_t)(int32_t)iy;
    float a[3], b[3], d[3], e[3];
    hash3(cx, cy, 0x7F4A7C15u, a);
    hash3(cx + 1, cy, 0x7F4A7C15u, b);
    hash3(cx, cy + 1, 0x7F4A7C15u, d);
    hash3(cx + 1, cy + 1, 0x7F4A7C15u, e);
    const float lo = a[0] + (b[0] - a[0]) * fx, hi = d[0] + (e[0] - d[0]) * fx;
    return lo + (hi - lo) * fy;
}
float rw_puddle(float x, float y) {
    /* wet.frag puddle_rain: three octaves on rotated grids (GLSL mat2 is column-major) */
    const float f0 = 0.14f, f1 = 0.45f, f2 = 1.5f;
    return 0.55f * vnoise((0.8f * x - 0.6f * y) * f0 + 3.7f, (0.6f * x + 0.8f * y) * f0 + 11.1f) +
           0.30f * vnoise((0.28f * x - 0.96f * y) * f1 + 17.3f, (0.96f * x + 0.28f * y) * f1 + 5.1f) +
           0.15f * vnoise((-0.6f * x - 0.8f * y) * f2 + 41.9f, (0.8f * x - 0.6f * y) * f2 + 23.4f);
}

int rw_map_covered(const MatMap *m, float x, float y, float z) {
    if (!m || !m->texels || !(m->cell > 0)) return 0;
    const float fx = floorf((x - m->x0) / m->cell), fy = floorf((y - m->y0) / m->cell);
    if (!(fx >= 0 && fy >= 0 && fx < (float)m->w && fy < (float)m->h)) return 0;
    const uint32_t h = m->texels[2 * ((size_t)fy * (size_t)m->w + (size_t)fx)] & 0xfffu;
    return h && m->z0 + (float)(h - 1) * m->zstep > z + RW_COVER_ABOVE;
}

int rw_walk(RwWalker *w, const float pos[3], int in_puddle, double t, RwPrints *pool) {
    const float jx = pos[0] - w->prev[0], jy = pos[1] - w->prev[1];
    const int jump = !w->valid || jx * jx + jy * jy > RW_JUMP * RW_JUMP;
    w->prev[0] = pos[0], w->prev[1] = pos[1];
    if (jump || in_puddle) {
        memcpy(w->last, pos, sizeof w->last);
        if (jump) w->wet = 0, w->side = 0;
        if (in_puddle) w->wet = 1;
        w->valid = 1;
        return 0;
    }
    int laid = 0;
    for (;;) {
        const float vx = pos[0] - w->last[0], vy = pos[1] - w->last[1], d = sqrtf(vx * vx + vy * vy);
        if (!(d >= RW_STRIDE)) break;
        if (fabsf(pos[2] - w->last[2]) > RW_STEP_Z) {   /* stairs, a fall: start over from here */
            memcpy(w->last, pos, sizeof w->last);
            break;
        }
        const float ux = vx / d, uy = vy / d, k = RW_STRIDE / d;
        const float px = w->last[0] + ux * RW_STRIDE, py = w->last[1] + uy * RW_STRIDE, pz = w->last[2] + (pos[2] - w->last[2]) * k;
        if (w->wet >= RW_WET_MIN && pool) {
            const float s = w->side ? -RW_FOOT_SIDE : RW_FOOT_SIDE;
            RwPrint *p = &pool->p[pool->next];
            p->p[0] = px - uy * s, p->p[1] = py + ux * s, p->p[2] = pz;
            p->yaw = atan2f(uy, ux);
            p->t0 = t;
            p->wet = w->wet;
            pool->next = (pool->next + 1) % RW_PRINTS;
            if (pool->n < RW_PRINTS) pool->n++;
            w->wet *= RW_WET_KEEP;
            w->side ^= 1;
            laid++;
        }
        w->last[0] = px, w->last[1] = py, w->last[2] = pz;
    }
    return laid > 0;
}

float rw_print_alpha(const RwPrint *p, double t) {
    const double age = t - p->t0;
    if (age < 0 || age >= RW_PRINT_LIFE) return 0;
    const float f = 1 - (float)(age / RW_PRINT_LIFE);
    return p->wet * f * (2 - f);   /* eases out: visible most of its life */
}

int rw_print_draws(const RwPrints *pool, double t, FfxDraw *dark, FfxDraw *gloss, int cap) {
    static const float sheen[3] = {0.8f, 0.88f, 1.0f};   /* the night sky's cool gloss */
    int q = 0;
    for (uint32_t i = 0; i < pool->n && q < cap; i++) {
        const RwPrint *p = &pool->p[i];
        const float a = rw_print_alpha(p, t);
        const uint32_t col = argb(RW_PRINT_DARK * a, 0, 0, 0);
        if (!(col >> 24)) continue;
        FfxDraw *o = &dark[q];
        memset(o, 0, sizeof *o);
        o->kind = FFX_SPLAT;
        o->p[0] = p->p[0], o->p[1] = p->p[1], o->p[2] = p->p[2] + RW_PRINT_LIFT;
        o->size = RW_PRINT_SIZE;
        /* ffx_quads turns a pool's v axis to (-sin, cos) of var: along the walk at yaw - 90 degrees */
        const float turn = (p->yaw - 1.5707963f) * (256.0f / 6.2831853f);
        o->var = (uint8_t)((int)lroundf(turn) & 255);
        o->color = col;
        if (gloss) {
            gloss[q] = *o;
            const float k = RW_PRINT_GLOSS * a;
            gloss[q].color = argb(1, sheen[0] * k, sheen[1] * k, sheen[2] * k);
        }
        q++;
    }
    return q;
}

/* ---- atlases ---- */

static void tile_texel(int t, int prints, int x, int y, float *a, float rgb[3]) {
    const float px = (float)x + 0.5f - 16, py = (float)y + 0.5f - 16, r = sqrtf(px * px + py * py);
    rgb[0] = rgb[1] = rgb[2] = 1;
    *a = 0;
    if (prints) {
        if (t != 3) return;
        /* a shoe print, toes up (small y): forefoot and heel ellipses, blotchy like a wet sole */
        const float fx = px / 6.5f, fy = (py + 4) / 9.0f, hx = px / 5.0f, hy = (py - 8.5f) / 4.5f;
        const float fore = clamp01((1 - sqrtf(fx * fx + fy * fy)) * 6), heel = clamp01((1 - sqrtf(hx * hx + hy * hy)) * 6);
        const float blot = 0.8f + 0.2f * sinf(px * 1.7f + py * 0.9f) * sinf(py * 1.3f - px * 0.5f);
        *a = fmaxf(fore, heel) * blot;
        return;
    }
    switch (t) {
    case 0: {   /* glow: soft, white (streaks, the vertex colour tints) */
        const float f = clamp01(1 - r / 14.5f);
        *a = f * f;
        break;
    }
    case 1: {   /* a water bead with a highlight up left */
        *a = clamp01((10.75f - r) / 1.5f) * 0.85f;
        const float hx = px + 3.5f, hy = py + 3.5f, h = expf(-(hx * hx + hy * hy) / 6.0f);
        rgb[0] = rgb[1] = rgb[2] = 0.75f + 0.25f * h;
        *a = fmaxf(*a, h);
        break;
    }
    case 3: {   /* a thin ring */
        const float d = fabsf(r - 11.5f);
        *a = clamp01(1 - d / 2.2f);
        break;
    }
    default: break;
    }
}

void rw_texture(uint32_t *texels, int prints) {
    const int S = FFX_TEX_SIZE, H = S / 2;
    for (int y = 0; y < S; y++)
        for (int x = 0; x < S; x++) {
            const int tx = x % H, ty = y % H, t = (x / H) + 2 * (y / H);
            float a = 0, rgb[3] = {0, 0, 0};
            if (tx > 0 && ty > 0 && tx < H - 1 && ty < H - 1) tile_texel(t, prints, tx, ty, &a, rgb);
            if (a <= 0) rgb[0] = rgb[1] = rgb[2] = 0;
            texels[y * S + x] = argb(a, rgb[0], rgb[1], rgb[2]);
        }
}
