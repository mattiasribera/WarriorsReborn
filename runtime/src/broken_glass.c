/* --broken-glass, the game-independent part (broken_glass.h). */
#include "broken_glass.h"
#include <math.h>
#include <string.h>

const char *const bg_bottle_cues[BG_BOTTLE_CUES] = {
    "vags/breakable/bottle_01",      "vags/breakable/bottle_02",      "vags/breakable/bottle_03",         "vags/breakable/bottle_04",
    "vags/breakable/bottle_05",      "vags/breakable/bottle_06",      "vags/breakable/bottle_07",         "vags/breakable/bottle_08",
    "vags/breakable/bottle_09",      "vags/breakable/bottle_10",      "vags/breakable/bottle_11",         "vags/breakable/bottle_12",
    "vags/breakable/bottle_13",      "vags/breakable/bottle_14",      "vags/breakable/bottle_concrete2", "vags/breakable/bottle_break_01",
    "vags/breakable/bottle_head_01", "vags/breakable/bottle_human1",
};

int broken_glass_arg(BrokenGlassConfig *c, const char *opt) {
    if (!strcmp(opt, "--broken-glass")) return c->on = 1, 1;
    if (!strcmp(opt, "--no-broken-glass")) return c->on = 0, 1;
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
/* Three values in [0, 1) of three integers (rain_water.c's hash3, the same mixing). */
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
static uint32_t seed_of(const float h[3]) { return (uint32_t)(h[1] * 16777216.0f) ^ (uint32_t)(h[2] * 16777216.0f) << 8; }

/* ---- places ---- */

static float layer_z(const MatMap *m, uint16_t t) { return m->z0 + (float)((t & 0xfffu) - 1) * m->zstep; }

int bg_cell_eligible(const MatMap *m, int x, int y) {
    if (!m || !m->texels || x < 0 || y < 0 || x >= m->w || y >= m->h) return 0;
    const uint16_t t = m->texels[2 * ((size_t)y * (size_t)m->w + (size_t)x)];
    if (!(t & 0xfffu)) return 0;
    const int cls = t >> 12;
    if (cls != MAT_ASPHALT && cls != MAT_CONCRETE && cls != MAT_DIRT) return 0;
    const float z = layer_z(m, t);
    for (int dy = -BG_NEAR_CELLS; dy <= BG_NEAR_CELLS; dy++)
        for (int dx = -BG_NEAR_CELLS; dx <= BG_NEAR_CELLS; dx++) {
            const int nx = x + dx, ny = y + dy;
            if ((!dx && !dy) || nx < 0 || ny < 0 || nx >= m->w || ny >= m->h) continue;
            const uint16_t n = m->texels[2 * ((size_t)ny * (size_t)m->w + (size_t)nx)];
            if (!(n & 0xfffu)) continue;
            const float d = layer_z(m, n) - z, a = fabsf(d);
            if ((a >= BG_KERB_MIN && a <= BG_KERB_MAX) || d >= BG_WALL_MIN) return 1;
        }
    return 0;
}

#define BG_SAMPLE 0.25f   /* bg_sites counts the eligible cells among this share (by the cells' hash) */
#define BG_CELL_SALT 0x6C8E9CF5u
uint32_t bg_sites(const MatMap *m, BgSite *out, uint32_t cap) {
    if (!m || !m->texels || m->w <= 0 || m->h <= 0 || !(m->cell > 0) || !cap) return 0;
    /* each cell's first hash value decides; the eligible cells under BG_SAMPLE estimate how many there are */
    uint32_t sampled = 0;
    for (int y = 0; y < m->h; y++)
        for (int x = 0; x < m->w; x++) {
            float h[3];
            hash3((uint32_t)x, (uint32_t)y, BG_CELL_SALT, h);
            if (h[0] < BG_SAMPLE && bg_cell_eligible(m, x, y)) sampled++;
        }
    const float eligible = (float)sampled / BG_SAMPLE;
    float share = BG_SHARE;
    if (share * eligible > 0.9f * (float)cap) share = 0.9f * (float)cap / eligible;
    uint32_t n = 0;
    for (int y = 0; y < m->h; y++)
        for (int x = 0; x < m->w; x++) {
            float h[3];
            hash3((uint32_t)x, (uint32_t)y, BG_CELL_SALT, h);
            if (h[0] >= share || !bg_cell_eligible(m, x, y)) continue;
            if (n >= cap) return n;
            BgSite *s = &out[n++];
            memset(s, 0, sizeof *s);
            const uint16_t t = m->texels[2 * ((size_t)y * (size_t)m->w + (size_t)x)];
            s->p[0] = m->x0 + ((float)x + 0.15f + 0.7f * h[1]) * m->cell;
            s->p[1] = m->y0 + ((float)y + 0.15f + 0.7f * h[2]) * m->cell;
            s->p[2] = layer_z(m, t);
            s->seed = seed_of(h) ^ (uint32_t)x * 0x9E3779B1u ^ (uint32_t)y * 0x85EBCA77u;
            s->n = (uint8_t)(BG_SHARDS_MIN + s->seed % (BG_SHARDS_MAX - BG_SHARDS_MIN + 1));
        }
    return n;
}

int bg_ground(const MatMap *m, const float p[3], float *z) {
    if (!m || !m->texels || !(m->cell > 0)) return 0;
    const float fx = floorf((p[0] - m->x0) / m->cell), fy = floorf((p[1] - m->y0) / m->cell);
    if (!(fx >= 0 && fy >= 0 && fx < (float)m->w && fy < (float)m->h)) return 0;
    const uint16_t *t = m->texels + 2 * ((size_t)fy * (size_t)m->w + (size_t)fx);
    int found = 0;
    float best = 0;
    for (int l = 0; l < 2; l++) {
        if (!(t[l] & 0xfffu)) continue;
        const float s = layer_z(m, t[l]);
        if (s < p[2] - BG_GROUND_DOWN || s > p[2] + BG_GROUND_UP) continue;
        if (!found || s > best) best = s, found = 1;
    }
    if (found) *z = best;
    return found;
}

int bg_fresh_add(BgFresh *f, const float p[3], double t) {
    for (uint32_t i = 0; i < f->n; i++) {
        const BgSite *s = &f->s[i];
        const float dx = s->p[0] - p[0], dy = s->p[1] - p[1];
        if (fabs(t - s->t0) < 1.0 && dx * dx + dy * dy < BG_FRESH_MERGE * BG_FRESH_MERGE) return 0;
    }
    BgSite *s = &f->s[f->next];
    memset(s, 0, sizeof *s);
    memcpy(s->p, p, sizeof s->p);
    s->t0 = t;
    s->fresh = 1;
    s->n = BG_FRESH_SHARDS;
    uint32_t bits[3];
    memcpy(bits, p, sizeof bits);
    float h[3];
    hash3(bits[0] ^ (uint32_t)(int64_t)(t * 1000.0), bits[1], bits[2] ^ 0x27D4EB2Fu, h);
    s->seed = seed_of(h) ^ (uint32_t)(h[0] * 16777216.0f) << 4;
    f->next = (f->next + 1) % BG_FRESH;
    if (f->n < BG_FRESH) f->n++;
    return 1;
}

/* ---- lights ---- */

int bg_lights_pick(const LampSprite *sp, uint32_t n, const float eye[3], BgLight *out, int cap) {
    if (cap > BG_LIGHTS) cap = BG_LIGHTS;
    float dist[BG_LIGHTS];
    int k = 0;
    for (uint32_t i = 0; i < n && cap > 0; i++) {
        const float dx = sp[i].pos[0] - eye[0], dy = sp[i].pos[1] - eye[1], dz = sp[i].pos[2] - eye[2], d = sqrtf(dx * dx + dy * dy + dz * dz);
        if (!(d < BG_LIGHT_RANGE)) continue;
        if (k == cap && d >= dist[k - 1]) continue;
        int j = k < cap ? k++ : k - 1;
        while (j > 0 && dist[j - 1] > d) dist[j] = dist[j - 1], out[j] = out[j - 1], j--;
        dist[j] = d;
        BgLight *l = &out[j];
        memcpy(l->pos, sp[i].pos, sizeof l->pos);
        for (int c = 0; c < 3; c++) l->rgb[c] = sp[i].rgb[c] * sp[i].weight;
        const float r = LAMP_RADIUS_SCALE * sp[i].size;
        l->radius = r < LAMP_RADIUS_MIN ? LAMP_RADIUS_MIN : r > LAMP_RADIUS_MAX ? LAMP_RADIUS_MAX : r;
    }
    return k;
}

/* ---- the frame's quads ---- */

static float pow_spec(float x) {   /* x^BG_SPEC_POW (a power of two) */
    for (int e = 1; e < BG_SPEC_POW; e *= 2) x *= x;
    return x;
}
static void norm3(float v[3]) {
    const float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (l > 1e-12f) v[0] /= l, v[1] /= l, v[2] /= l;
}

/* The shards of one cluster at fade (0-1), appended to shards (*ns) and glints (*ng), each at most cap. */
static void cluster(const BgSite *s, float fade, const float eye[3], const BgLight *l, int nl, FfxDraw *shards, int *ns, FfxDraw *glints, int *ng,
                    int cap) {
    static const float tints[3][3] = {{0.22f, 0.55f, 0.30f}, {0.55f, 0.33f, 0.14f}, {0.72f, 0.78f, 0.80f}};   /* green, brown, clear */
    static const float sky[3] = {0.55f, 0.62f, 0.75f};
    const float radius = s->fresh ? BG_FRESH_R : BG_CLUSTER_R;
    for (int j = 0; j < s->n && *ns < cap; j++) {
        float a[3], b[3];
        hash3(s->seed, (uint32_t)j, 0x165667B1u, a);
        hash3(s->seed, (uint32_t)j, 0xD3A2646Cu, b);
        const float r = radius * sqrtf(a[0]), ang = 6.2831853f * a[1];
        const float p[3] = {s->p[0] + r * cosf(ang), s->p[1] + r * sinf(ang), s->p[2] + BG_LIFT};
        const float size = BG_SHARD_MIN + (BG_SHARD_MAX - BG_SHARD_MIN) * a[2] * a[2];
        float nrm[3] = {(b[0] - 0.5f) * 2 * BG_TILT, (b[1] - 0.5f) * 2 * BG_TILT, 1};
        norm3(nrm);
        const float *tint = tints[b[2] < 0.45f ? 0 : b[2] < 0.8f ? 1 : 2];
        float v[3] = {eye[0] - p[0], eye[1] - p[1], eye[2] - p[2]};
        norm3(v);
        float diff[3] = {BG_AMBIENT, BG_AMBIENT, BG_AMBIENT}, spec[3] = {0, 0, 0};
        for (int i = 0; i < nl; i++) {
            float ld[3] = {l[i].pos[0] - p[0], l[i].pos[1] - p[1], l[i].pos[2] - p[2]};
            const float d2 = ld[0] * ld[0] + ld[1] * ld[1] + ld[2] * ld[2];
            const float att = 1.0f / (1.0f + d2 / (l[i].radius * l[i].radius));
            norm3(ld);
            const float ndl = fmaxf(0.0f, nrm[0] * ld[0] + nrm[1] * ld[1] + nrm[2] * ld[2]);
            float h[3] = {ld[0] + v[0], ld[1] + v[1], ld[2] + v[2]};
            norm3(h);
            const float sp = pow_spec(fmaxf(0.0f, nrm[0] * h[0] + nrm[1] * h[1] + nrm[2] * h[2])) * att;
            for (int c = 0; c < 3; c++) diff[c] += l[i].rgb[c] * att * (0.35f + 0.65f * ndl), spec[c] += l[i].rgb[c] * sp;
        }
        float hs[3] = {v[0], v[1], v[2] + 1};   /* the sky: a dim light straight above */
        norm3(hs);
        const float ss = BG_SKY * pow_spec(fmaxf(0.0f, nrm[0] * hs[0] + nrm[1] * hs[1] + nrm[2] * hs[2]));
        for (int c = 0; c < 3; c++) spec[c] += sky[c] * ss;
        FfxDraw *o = &shards[(*ns)++];
        memset(o, 0, sizeof *o);
        o->kind = FFX_SPLAT;
        memcpy(o->p, p, sizeof o->p);
        o->size = size;
        o->var = (uint8_t)(b[0] * 97.0f + b[1] * 159.0f);
        o->color = argb(BG_SHARD_ALPHA * fade, tint[0] * diff[0] + 0.5f * spec[0], tint[1] * diff[1] + 0.5f * spec[1], tint[2] * diff[2] + 0.5f * spec[2]);
        const float peak = fmaxf(spec[0], fmaxf(spec[1], spec[2]));
        if (peak < BG_GLINT_MIN || *ng >= cap) continue;
        FfxDraw *g = &glints[(*ng)++];
        memset(g, 0, sizeof *g);
        g->kind = FFX_FLASH;
        g->p[0] = p[0], g->p[1] = p[1], g->p[2] = p[2] + 0.3f * size;
        g->size = size * (1.2f + 2.5f * fminf(peak, 1.0f));
        g->color = argb(fminf(peak, 1.0f) * fade, spec[0] / peak, spec[1] / peak, spec[2] / peak);
    }
}

int bg_draws(const BgSite *s, uint32_t n, const BgFresh *f, const float eye[3], const BgLight *l, int nl, double t, FfxDraw *shards,
             FfxDraw *glints, int cap, int *nglints) {
    int ns = 0, ng = 0;
    *nglints = 0;
    if (cap <= 0) return 0;
    uint32_t pick[BG_ACTIVE];
    float dist[BG_ACTIVE];
    int np = 0;
    for (uint32_t i = 0; i < n; i++) {   /* the nearest BG_ACTIVE within the range (sorted, ties by index) */
        const float dx = s[i].p[0] - eye[0], dy = s[i].p[1] - eye[1], dz = s[i].p[2] - eye[2], d = sqrtf(dx * dx + dy * dy + dz * dz);
        if (!(d < BG_RANGE)) continue;
        if (np == BG_ACTIVE && d >= dist[np - 1]) continue;
        int k = np < BG_ACTIVE ? np++ : np - 1;
        while (k > 0 && dist[k - 1] > d) dist[k] = dist[k - 1], pick[k] = pick[k - 1], k--;
        dist[k] = d, pick[k] = i;
    }
    for (int k = 0; k < np; k++) cluster(&s[pick[k]], 1 - smooth(BG_RANGE - BG_FADE, BG_RANGE, dist[k]), eye, l, nl, shards, &ns, glints, &ng, cap);
    for (uint32_t i = 0; f && i < f->n; i++) {
        const BgSite *e = &f->s[i];
        const float dx = e->p[0] - eye[0], dy = e->p[1] - eye[1], dz = e->p[2] - eye[2], d = sqrtf(dx * dx + dy * dy + dz * dz);
        if (!(d < BG_RANGE) || t < e->t0) continue;
        const float in = clamp01((float)(t - e->t0) / BG_FRESH_IN);
        cluster(e, in * (1 - smooth(BG_RANGE - BG_FADE, BG_RANGE, d)), eye, l, nl, shards, &ns, glints, &ng, cap);
    }
    *nglints = ng;
    return ns;
}

/* ---- atlas ---- */

/* The shard: an irregular convex sliver in a tile's 0-32 texel coordinates. */
static const float shard_poly[5][2] = {{6, 9}, {25, 5}, {27, 20}, {14, 27}, {5, 19}};
/* Signed distance (texels) to the shard's outline, positive inside. */
static float shard_inside(float x, float y) {
    float area = 0;
    for (int i = 0; i < 5; i++) {
        const float *a = shard_poly[i], *b = shard_poly[(i + 1) % 5];
        area += a[0] * b[1] - b[0] * a[1];
    }
    const float sgn = area > 0 ? 1.0f : -1.0f;
    float in = 1e9f;
    for (int i = 0; i < 5; i++) {
        const float *a = shard_poly[i], *b = shard_poly[(i + 1) % 5];
        const float ex = b[0] - a[0], ey = b[1] - a[1], len = sqrtf(ex * ex + ey * ey);
        in = fminf(in, sgn * (ex * (y - a[1]) - ey * (x - a[0])) / len);
    }
    return in;
}

void bg_texture(uint32_t *texels) {
    const int S = FFX_TEX_SIZE, H = S / 2;
    for (int y = 0; y < S; y++)
        for (int x = 0; x < S; x++) {
            const int tx = x % H, ty = y % H, t = (x / H) + 2 * (y / H);
            float a = 0, rgb[3] = {1, 1, 1};
            if (tx > 0 && ty > 0 && tx < H - 1 && ty < H - 1) {
                const float fx = (float)tx + 0.5f, fy = (float)ty + 0.5f;
                if (t == 0) {   /* the glint: a core and four thin rays, two fainter diagonal ones */
                    const float dx = fx - 16.0f, dy = fy - 16.0f, r2 = dx * dx + dy * dy;
                    const float core = expf(-r2 / (2 * 1.6f * 1.6f));
                    const float ray = fmaxf(0.0f, 1 - fabsf(dx) / 15.0f) * expf(-dy * dy / 0.8f) + fmaxf(0.0f, 1 - fabsf(dy) / 15.0f) * expf(-dx * dx / 0.8f);
                    const float u = (dx + dy) * 0.70710678f, w = (dx - dy) * 0.70710678f;
                    const float diag = 0.3f * (fmaxf(0.0f, 1 - fabsf(u) / 8.0f) * expf(-w * w / 0.6f) + fmaxf(0.0f, 1 - fabsf(w) / 8.0f) * expf(-u * u / 0.6f));
                    a = clamp01(core + 0.8f * ray + diag);
                } else if (t == 3) {   /* the shard: clear glass, a brighter rim and a streak of reflection */
                    const float in = shard_inside(fx, fy);
                    if (in > -0.5f) {
                        const float cover = clamp01(in + 0.5f);
                        const float rim = 1 - smooth(0.5f, 2.0f, in);
                        const float q = (fx - 0.8f * fy - 2.0f) / 2.2f, streak = expf(-q * q);
                        a = cover * (0.72f + 0.28f * fmaxf(rim, streak));
                        rgb[0] = rgb[1] = rgb[2] = 0.8f + 0.2f * fmaxf(rim, streak);
                    }
                }
            }
            if (a <= 0) rgb[0] = rgb[1] = rgb[2] = 0;
            texels[y * S + x] = argb(a, rgb[0], rgb[1], rgb[2]);
        }
}
