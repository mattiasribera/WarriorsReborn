/* --fresh-paint options, wet tags, texture analysis, sheen, drips and drip texture (fresh_paint.h). */
#include "fresh_paint.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

int fresh_paint_arg(FreshPaintConfig *c, const char *opt, const char *val) {
    if (!strcmp(opt, "--fresh-paint") || !strcmp(opt, "--no-fresh-paint")) {
        c->on = opt[2] == 'f';
        return 1;
    }
    if (!strcmp(opt, "--fresh-paint-dry")) {
        char *end;
        if (!val || !*val) return -1;
        const float f = (float)strtod(val, &end);
        if (*end || !(f >= PAINT_DRY_MIN && f <= PAINT_DRY_MAX)) return -1;   /* NaN fails the range check */
        c->dry_s = f;
        return 2;
    }
    return 0;
}

static float dist2(const float a[3], const float b[3]) {
    const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return x * x + y * y + z * z;
}
/* Seconds from a to b on the 32-bit millisecond clock (wraps around). */
static float secs(uint32_t a, uint32_t b) { return (float)(int32_t)(b - a) / 1000.0f; }

float paint_wetness(const PaintTag *t, uint32_t now_ms, float dry_s) {
    if (!t->used) return 0;
    if (t->painting) return 1;
    const float x = secs(t->done_ms, now_ms) / dry_s;
    if (x <= 0) return 1;
    if (x >= 1) return 0;
    return 1 - x * x * (3 - 2 * x);   /* smooth: glossy for a while, then dull */
}

int paint_tags_update(PaintTags *tags, const PaintSeen *seen, int n, uint32_t now_ms, float dry_s) {
    for (int i = 0; i < PAINT_MAX_TAGS; i++) tags->t[i].painting = 0;
    for (int s = 0; s < n; s++) {
        PaintTag *t = NULL;
        for (int i = 0; i < PAINT_MAX_TAGS && !t; i++)
            if (tags->t[i].used && (tags->t[i].handle == seen[s].handle || dist2(tags->t[i].pos, seen[s].pos) < PAINT_SAME_DIST * PAINT_SAME_DIST))
                t = &tags->t[i];
        if (!t) {   /* a free slot, else the driest tag's */
            float driest = 2;
            for (int i = 0; i < PAINT_MAX_TAGS; i++) {
                if (!tags->t[i].used) {
                    t = &tags->t[i];
                    break;
                }
                const float w = paint_wetness(&tags->t[i], now_ms, dry_s);
                if (w < driest) driest = w, t = &tags->t[i];
            }
            memset(t, 0, sizeof *t);
            t->used = 1;
            t->start_ms = now_ms;
            t->id = ++tags->next_id;
        }
        t->handle = seen[s].handle;
        memcpy(t->pos, seen[s].pos, sizeof t->pos);
        t->painting = 1;
        t->done_ms = now_ms;
    }
    int used = 0;
    for (int i = 0; i < PAINT_MAX_TAGS; i++) {
        PaintTag *t = &tags->t[i];
        if (t->used && paint_wetness(t, now_ms, dry_s) <= 0) memset(t, 0, sizeof *t);
        used += t->used;
    }
    return used;
}

PaintTag *paint_tag_near(PaintTags *tags, const float c[3]) {
    PaintTag *best = NULL;
    float bd = PAINT_MATCH_DIST * PAINT_MATCH_DIST;
    for (int i = 0; i < PAINT_MAX_TAGS; i++) {
        PaintTag *t = &tags->t[i];
        if (!t->used) continue;
        const float d = dist2(t->pos, c);
        if (d < bd) bd = d, best = t;
    }
    return best;
}

int paint_tex_analyze(const uint32_t *argb, uint32_t w, uint32_t h, PaintTexInfo *out) {
    if (!argb || !w || !h) return -1;
    double sum[3] = {0, 0, 0}, wsum = 0;
    for (int c = 0; c < PAINT_COLS; c++) out->bottom_v[c] = -1;
    for (uint32_t y = 0; y < h; y++)
        for (uint32_t x = 0; x < w; x++) {
            const uint32_t p = argb[y * w + x];
            const uint32_t a = p >> 24;
            if (a < PAINT_ALPHA_MIN) continue;
            const float r = (float)((p >> 16) & 0xFF) / 255, g = (float)((p >> 8) & 0xFF) / 255, b = (float)(p & 0xFF) / 255;
            const float mx = fmaxf(r, fmaxf(g, b)), mn = fminf(r, fminf(g, b));
            const double wt = (double)a / 255 * (0.05 + (mx - mn) * (mx - mn));   /* saturated paint over grey outlines */
            sum[0] += wt * r, sum[1] += wt * g, sum[2] += wt * b, wsum += wt;
            const int c = (int)(x * PAINT_COLS / w);
            const float v = (float)(y + 1) / (float)h;
            if (v > out->bottom_v[c]) out->bottom_v[c] = v;
        }
    if (wsum <= 0) return -1;
    for (int k = 0; k < 3; k++) out->rgb[k] = (float)(sum[k] / wsum);
    return 0;
}

static void sub(const float a[3], const float b[3], float o[3]) { o[0] = a[0] - b[0], o[1] = a[1] - b[1], o[2] = a[2] - b[2]; }
static float dot(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static float norm(float v[3]) {
    const float l = sqrtf(dot(v, v));
    if (l > 0) v[0] /= l, v[1] /= l, v[2] /= l;
    return l;
}
static void cross(const float a[3], const float b[3], float o[3]) {
    o[0] = a[1] * b[2] - a[2] * b[1], o[1] = a[2] * b[0] - a[0] * b[2], o[2] = a[0] * b[1] - a[1] * b[0];
}

int paint_quad(const float w[4][3], const float uv[4][2], const float eye[3], PaintQuad *q) {
    /* The affine map from the corner whose two edges span uv best (k, its neighbours a and b). */
    int best = -1;
    float bdet = 0;
    for (int k = 0; k < 4; k++) {
        const int a = (k + 1) & 3, b = (k + 3) & 3;
        const float det = (uv[a][0] - uv[k][0]) * (uv[b][1] - uv[k][1]) - (uv[b][0] - uv[k][0]) * (uv[a][1] - uv[k][1]);
        if (fabsf(det) > fabsf(bdet)) bdet = det, best = k;
    }
    if (best < 0 || fabsf(bdet) < 1e-6f) return -1;
    const int k = best, a = (k + 1) & 3, b = (k + 3) & 3;
    const float s0 = uv[a][0] - uv[k][0], t0 = uv[a][1] - uv[k][1], s1 = uv[b][0] - uv[k][0], t1 = uv[b][1] - uv[k][1];
    float ea[3], eb[3];
    sub(w[a], w[k], ea);
    sub(w[b], w[k], eb);
    for (int i = 0; i < 3; i++) {
        q->du[i] = (ea[i] * t1 - eb[i] * t0) / bdet;
        q->dv[i] = (eb[i] * s0 - ea[i] * s1) / bdet;
        q->o[i] = w[k][i] - uv[k][0] * q->du[i] - uv[k][1] * q->dv[i];
    }
    cross(q->du, q->dv, q->n);
    if (norm(q->n) < 1e-6f || fabsf(q->n[2]) > 0.94f) return -1;   /* no area, or lying (within 20 degrees of flat) */
    float to_eye[3];
    sub(eye, w[k], to_eye);
    if (dot(q->n, to_eye) < 0) q->n[0] = -q->n[0], q->n[1] = -q->n[1], q->n[2] = -q->n[2];
    q->u0 = q->u1 = uv[0][0], q->v0 = q->v1 = uv[0][1];
    for (int i = 1; i < 4; i++) {
        q->u0 = fminf(q->u0, uv[i][0]), q->u1 = fmaxf(q->u1, uv[i][0]);
        q->v0 = fminf(q->v0, uv[i][1]), q->v1 = fmaxf(q->v1, uv[i][1]);
    }
    if (q->u1 - q->u0 < 1e-4f || q->v1 - q->v0 < 1e-4f) return -1;
    return 0;
}
static void quad_at(const PaintQuad *q, float u, float v, float lift, float out[3]) {
    for (int i = 0; i < 3; i++) out[i] = q->o[i] + u * q->du[i] + v * q->dv[i] + lift * q->n[i];
}
static uint32_t to8(float x) {
    x = x < 0 ? 0 : x > 1 ? 1 : x;
    return (uint32_t)(x * 255.0f + 0.5f);
}
static uint32_t argb(float a, float r, float g, float b) { return to8(a) << 24 | to8(r) << 16 | to8(g) << 8 | to8(b); }

/* Blinn-Phong highlight of one light at p (normal n, unit vector to the eye ve), its colour added to acc. */
static void highlight(const float p[3], const float n[3], const float ve[3], const float lp[3], const float rgb[3], float radius, float shine, float acc[3]) {
    float l[3];
    sub(lp, p, l);
    const float d = norm(l);
    if (dot(l, n) <= 0) return;   /* behind the wall */
    float hv[3] = {l[0] + ve[0], l[1] + ve[1], l[2] + ve[2]};
    norm(hv);
    const float nh = dot(n, hv);
    if (nh <= 0) return;
    const float x = d / radius, att = 1 / (1 + x * x);
    const float s = powf(nh, shine) * att;
    for (int i = 0; i < 3; i++) acc[i] += s * rgb[i];
}

int paint_sheen(const PaintQuad *q, const float eye[3], const PaintLight *lights, int nl, float wet, PaintVert *v, uint32_t *idx) {
    if (wet <= 0) return 0;
    /* The soft light: in front of the tag's centre, PAINT_SKY_OUT out and PAINT_SKY_RISE up. */
    float sky[3];
    quad_at(q, 0.5f * (q->u0 + q->u1), 0.5f * (q->v0 + q->v1), PAINT_SKY_OUT, sky);
    sky[2] += PAINT_SKY_RISE;
    const float sky_rgb[3] = {PAINT_SKY_LEVEL, PAINT_SKY_LEVEL * 0.97f, PAINT_SKY_LEVEL * 0.92f};
    int nv = 0;
    for (int j = 0; j <= PAINT_GY; j++)
        for (int i = 0; i <= PAINT_GX; i++) {
            const float u = q->u0 + (q->u1 - q->u0) * (float)i / PAINT_GX, vv = q->v0 + (q->v1 - q->v0) * (float)j / PAINT_GY;
            PaintVert *o = &v[nv++];
            quad_at(q, u, vv, 0, o->pos);
            o->uv[0] = u, o->uv[1] = vv;
            float ve[3];
            sub(eye, o->pos, ve);
            norm(ve);
            const float c = fmaxf(dot(q->n, ve), 0);
            const float base = PAINT_BASE_GLOSS * (0.3f + 0.7f * (1 - c) * (1 - c));   /* wet paint shows more at a grazing look */
            float acc[3] = {base, base, base};
            highlight(o->pos, q->n, ve, sky, sky_rgb, 12, PAINT_SKY_SHININESS, acc);
            for (int k = 0; k < nl; k++) highlight(o->pos, q->n, ve, lights[k].pos, lights[k].rgb, lights[k].radius, PAINT_SHININESS, acc);
            o->gloss = argb(1, acc[0] * wet, acc[1] * wet, acc[2] * wet);
            o->body = 0;
        }
    int ni = 0;
    for (int j = 0; j < PAINT_GY; j++)
        for (int i = 0; i < PAINT_GX; i++) {
            const uint32_t a = (uint32_t)(j * (PAINT_GX + 1) + i), b = a + 1, c = a + PAINT_GX + 1, d = c + 1;
            idx[ni++] = a, idx[ni++] = b, idx[ni++] = c;
            idx[ni++] = b, idx[ni++] = d, idx[ni++] = c;
        }
    return nv;
}

/* A well-mixed 32-bit hash of two words, and its top 24 bits as [0, 1). */
static uint32_t paint_hash(uint32_t a, uint32_t b) {
    uint32_t h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u + (a << 6) + (a >> 2));
    h ^= h >> 16;
    h *= 0x85EBCA6Bu;
    h ^= h >> 13;
    h *= 0xC2B2AE35u;
    h ^= h >> 16;
    return h;
}
static float u01(uint32_t h) { return (float)(h >> 8) * (1.0f / 16777216.0f); }

int paint_drips(const PaintQuad *q, const PaintTexInfo *tex, uint32_t id, float age_s, float wet, PaintVert *v, uint32_t *idx) {
    if (wet <= 0) return 0;
    int cols[PAINT_COLS], nc = 0;
    for (int c = 0; c < PAINT_COLS; c++)
        if (tex->bottom_v[c] > 0) cols[nc++] = c;
    if (!nc) return 0;
    /* The tag's height and the world's down direction along the wall. */
    const float height = sqrtf(dot(q->dv, q->dv)) * (q->v1 - q->v0);
    float down[3] = {0, 0, -1};
    const float dn = dot(down, q->n);
    for (int i = 0; i < 3; i++) down[i] -= dn * q->n[i];
    if (norm(down) < 1e-3f) return 0;
    float side[3];
    cross(q->n, down, side);
    const float alpha = wet >= PAINT_DRIP_FADE ? 1 : wet / PAINT_DRIP_FADE;
    const uint32_t body = argb(alpha, tex->rgb[0], tex->rgb[1], tex->rgb[2]), gloss = argb(1, PAINT_DRIP_GLOSS * wet, PAINT_DRIP_GLOSS * wet, PAINT_DRIP_GLOSS * wet);
    int nd = 0;
    uint32_t taken = 0;
    for (int d = 0; d < PAINT_DRIPS; d++) {
        /* Its column: picked by the id, the next free one when taken (fewer columns than drips: shared). */
        const uint32_t h = paint_hash(id, (uint32_t)d);
        const uint32_t first = (h >> 4) % (uint32_t)nc;
        int c = cols[first];
        for (uint32_t s = 1; s < (uint32_t)nc && (taken >> c & 1); s++) c = cols[(first + s) % (uint32_t)nc];
        taken |= 1u << c;
        const float t0 = PAINT_DRIP_T0 + (PAINT_DRIP_T1 - PAINT_DRIP_T0) * u01(paint_hash(h, 1));
        if (age_s <= t0) continue;
        const float lmax = (PAINT_DRIP_L0 + (PAINT_DRIP_L1 - PAINT_DRIP_L0) * u01(paint_hash(h, 2))) * height;
        const float len = lmax * (1 - expf(-(age_s - t0) / PAINT_DRIP_TAU));
        if (len < 1e-4f) continue;
        const float wid = PAINT_DRIP_W0 + (PAINT_DRIP_W1 - PAINT_DRIP_W0) * u01(paint_hash(h, 3));
        const float u = ((float)c + 0.2f + 0.6f * u01(paint_hash(h, 4))) / PAINT_COLS;
        /* The texture's u at that column; the quad covers u0-u1 so far (traced from the left). */
        if (u < q->u0 || u > q->u1) continue;
        const float tv = tex->bottom_v[c] - 0.5f / 64;
        float top[3];
        quad_at(q, u, tv, PAINT_DRIP_LIFT, top);
        PaintVert *o = &v[nd * 4];
        const float sx[4] = {-0.5f, 0.5f, 0.5f, -0.5f}, sy[4] = {0, 0, 1, 1};
        for (int k = 0; k < 4; k++) {
            for (int i = 0; i < 3; i++) o[k].pos[i] = top[i] + sx[k] * wid * side[i] + sy[k] * len * down[i];
            o[k].uv[0] = sx[k] + 0.5f, o[k].uv[1] = sy[k];
            o[k].body = body, o[k].gloss = gloss;
        }
        const uint32_t b = (uint32_t)nd * 4;
        uint32_t *x = &idx[nd * 6];
        x[0] = b, x[1] = b + 1, x[2] = b + 2, x[3] = b, x[4] = b + 2, x[5] = b + 3;
        nd++;
    }
    return nd;
}

void paint_drip_texture(uint32_t *px) {
    const float bead_c = 0.88f, bead_r = 0.10f;
    for (int y = 0; y < PAINT_TEX_H; y++) {
        const float fy = ((float)y + 0.5f) / PAINT_TEX_H;
        /* half width (of the texture's 1): a thread widening downwards, ending in a round bead */
        const float by = (fy - bead_c) / bead_r;
        const float bead = by > -1 && by < 1 ? 0.46f * sqrtf(1 - by * by) : 0;
        float hw = fy > bead_c ? bead : fmaxf(0.14f + 0.14f * fy, bead);
        for (int x = 0; x < PAINT_TEX_W; x++) {
            const float fx = ((float)x + 0.5f) / PAINT_TEX_W - 0.5f;
            const float r = hw > 0 ? fabsf(fx) / hw : 2;
            const float a = r < 1 ? fminf(1, (1 - r) * 3) : 0;
            const float s = (fx + 0.3f * hw) / (0.25f * hw + 0.02f);
            const float hl = r < 1 ? expf(-s * s) : 0;   /* the light line, left of centre */
            const uint32_t g = to8(hl);
            px[y * PAINT_TEX_W + x] = to8(a) << 24 | g << 16 | g << 8 | g;
        }
    }
}
