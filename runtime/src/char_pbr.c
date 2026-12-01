/* --char-pbr: options, BRDF, the key / fill / rim lights and the skinned authored normals (char_pbr.h). */
#include "char_pbr.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "geom.h"

static const float PI_F = 3.14159265358979f;

int char_pbr_arg(CharPbrConfig *c, const char *opt, const char *val) {
    if (!strcmp(opt, "--char-pbr") || !strcmp(opt, "--no-char-pbr")) {
        c->on = opt[2] == 'c';
        return 1;
    }
    if (!strcmp(opt, "--char-pbr-strength")) {
        if (!val) return -1;
        char *end;
        const float v = strtof(val, &end);
        if (end == val || *end || !(v >= CHAR_PBR_STRENGTH_MIN && v <= CHAR_PBR_STRENGTH_MAX)) return -1;
        c->strength = v;
        return 2;
    }
    return 0;
}

static float alpha_of(float rough) {
    const float a = rough * rough;
    return a > CHAR_PBR_ALPHA_MIN ? a : CHAR_PBR_ALPHA_MIN;
}
float char_pbr_ggx_d(float ndh, float rough) {
    const float a2 = alpha_of(rough) * alpha_of(rough);
    const float d = ndh * ndh * (a2 - 1) + 1;
    return a2 / (PI_F * d * d);
}
float char_pbr_smith_v(float ndv, float ndl, float rough) {
    const float a2 = alpha_of(rough) * alpha_of(rough);
    const float gv = ndl * sqrtf(ndv * ndv * (1 - a2) + a2), gl = ndv * sqrtf(ndl * ndl * (1 - a2) + a2);
    return 0.5f / fmaxf(gv + gl, 1e-6f);
}
float char_pbr_fresnel(float f0, float vdh) {
    const float x = 1 - (vdh < 0 ? 0 : vdh > 1 ? 1 : vdh), x2 = x * x;
    return f0 + (1 - f0) * x2 * x2 * x;
}

static float dot3(const float *a, const float *b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static float norm3(float *a) {
    const float l = sqrtf(dot3(a, a));
    if (l > 1e-12f)
        for (int k = 0; k < 3; k++) a[k] /= l;
    return l;
}
static void cross3(const float *a, const float *b, float *o) {
    const float r[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
    memcpy(o, r, sizeof r);
}

void char_pbr_brdf(const float n[3], const float v[3], const float l[3], float rough, float f0, float *diffuse, float *specular) {
    const float ndl = dot3(n, l), ndv = dot3(n, v);
    *diffuse = *specular = 0;
    if (ndl <= 0 || ndv <= 0) return;
    float h[3] = {l[0] + v[0], l[1] + v[1], l[2] + v[2]};
    if (norm3(h) <= 1e-12f) return;
    const float f = char_pbr_fresnel(f0, dot3(v, h));
    *diffuse = (1 - char_pbr_fresnel(f0, ndv)) * ndl;   /* what the surface does not reflect towards the eye enters it */
    *specular = PI_F * char_pbr_ggx_d(fmaxf(dot3(n, h), 0), rough) * char_pbr_smith_v(ndv, ndl, rough) * f * ndl;
}

int char_pbr_view_rows(const float wvp[4][4], float rows[3][3]) {
    float x[3] = {wvp[0][0], wvp[0][1], wvp[0][2]}, y[3] = {wvp[1][0], wvp[1][1], wvp[1][2]}, z[3] = {-wvp[3][0], -wvp[3][1], -wvp[3][2]};
    if (norm3(z) < 1e-6f) return -1;
    const float xz = dot3(x, z);
    for (int k = 0; k < 3; k++) x[k] -= xz * z[k];
    if (norm3(x) < 1e-6f) return -1;
    const float yz = dot3(y, z), yx = dot3(y, x);
    for (int k = 0; k < 3; k++) y[k] -= yz * z[k] + yx * x[k];
    if (norm3(y) < 1e-6f) return -1;
    memcpy(rows[0], x, sizeof x);
    memcpy(rows[1], y, sizeof y);
    memcpy(rows[2], z, sizeof z);
    return 0;
}

/* cos el x h + sin el x up (degrees). */
static void lift(const float h[3], const float up[3], float el, float out[3]) {
    const float r = el * PI_F / 180;
    for (int k = 0; k < 3; k++) out[k] = cosf(r) * h[k] + sinf(r) * up[k];
    norm3(out);
}
/* The direction around up at deg from the camera's (ch) towards its right (sd); negative: its left. */
static void around(const float ch[3], const float sd[3], float deg, float out[3]) {
    const float r = deg * PI_F / 180;
    for (int k = 0; k < 3; k++) out[k] = cosf(r) * ch[k] + sinf(r) * sd[k];
    norm3(out);
}

/* The fixed normals of the brightness mean: cosine-weighted over the hemisphere around +z (towards
 * the camera), NORM_RINGS x NORM_SECTORS cells, each at its centre. */
#define NORM_RINGS 16
#define NORM_SECTORS 32
int char_pbr_lights(const float *sun, const float rows[3][3], float strength, CharPbrLights *out) {
    float up[3] = {rows[0][2], rows[1][2], rows[2][2]};
    if (norm3(up) < 0.5f) return -1;   /* the rows are a rotation: world z keeps its unit length */
    /* The camera's direction around up (towards it) and its right. */
    float ch[3] = {0, 0, 1};
    const float cu = dot3(ch, up);
    for (int k = 0; k < 3; k++) ch[k] -= cu * up[k];
    if (norm3(ch) < 1e-3f) {   /* looking straight down or up: view y around up instead */
        ch[0] = 0, ch[1] = up[2] > 0 ? 1.0f : -1.0f, ch[2] = 0;
        const float yu = dot3(ch, up);
        for (int k = 0; k < 3; k++) ch[k] -= yu * up[k];
        if (norm3(ch) < 1e-3f) return -1;
    }
    float sd[3];
    cross3(up, ch, sd);
    norm3(sd);
    /* Towards the light: -sun, into view space. */
    float l[3];
    int known = 0;
    if (sun) {
        float s[3] = {-sun[0], -sun[1], -sun[2]};
        if (norm3(s) >= 0.1f) {
            for (int r = 0; r < 3; r++) l[r] = dot3(rows[r], s);
            known = norm3(l) > 0.5f;
        }
    }
    if (!known) {   /* the camera's upper left */
        float h[3];
        around(ch, sd, -35, h);
        lift(h, up, 40, l);
    }
    const float e = dot3(l, up);
    float el = asinf(e < -1 ? -1 : e > 1 ? 1 : e) * 180 / PI_F;
    float h[3] = {l[0] - e * up[0], l[1] - e * up[1], l[2] - e * up[2]};
    if (norm3(h) < 0.05f) {   /* from straight above (or below): the camera's direction turned to its left */
        around(ch, sd, -CHAR_PBR_KEY_SIDE_MAX, h);
        el = e >= 0 ? 90.0f : -90.0f;
    }
    const float a = dot3(h, ch), b = dot3(h, sd);
    float key_h[3], rim_h[3];
    const int back = a < 0;
    if (back) {   /* behind the character: the rim light; the key from the same side, mirrored in front */
        memcpy(rim_h, h, sizeof h);
        for (int k = 0; k < 3; k++) key_h[k] = -a * ch[k] + b * sd[k];
        norm3(key_h);
    } else memcpy(key_h, h, sizeof h);
    float ka = dot3(key_h, ch), kb = dot3(key_h, sd);
    if (atan2f(fabsf(kb), ka) * 180 / PI_F > CHAR_PBR_KEY_SIDE_MAX) {
        around(ch, sd, kb < 0 ? -CHAR_PBR_KEY_SIDE_MAX : CHAR_PBR_KEY_SIDE_MAX, key_h);
        ka = dot3(key_h, ch), kb = dot3(key_h, sd);
    }
    if (!back)
        for (int k = 0; k < 3; k++) rim_h[k] = -key_h[k];
    float fill_h[3];
    for (int k = 0; k < 3; k++) fill_h[k] = ka * ch[k] - kb * sd[k];
    norm3(fill_h);
    CharPbrLights o;
    memcpy(o.up, up, sizeof up);
    lift(key_h, up, el < CHAR_PBR_KEY_EL_MIN ? CHAR_PBR_KEY_EL_MIN : el > CHAR_PBR_KEY_EL_MAX ? CHAR_PBR_KEY_EL_MAX : el, o.key);
    lift(fill_h, up, CHAR_PBR_FILL_EL, o.fill);
    lift(rim_h, up, CHAR_PBR_RIM_EL, o.rim);
    const float st = strength > 0 ? strength : 0;
    o.amb = CHAR_PBR_AMB;
    o.wkey = CHAR_PBR_KEY * st;
    o.wfill = CHAR_PBR_FILL * st;
    o.wrim = CHAR_PBR_RIM * st;
    double sum = 0;
    for (int i = 0; i < NORM_RINGS; i++) {
        const float r = sqrtf((i + 0.5f) / NORM_RINGS), z = sqrtf(1 - r * r);
        for (int j = 0; j < NORM_SECTORS; j++) {
            const float p = (j + 0.5f) * 2 * PI_F / NORM_SECTORS;
            const float n[3] = {r * cosf(p), r * sinf(p), z};
            const float sky = CHAR_PBR_SKY_LOW + (1 - CHAR_PBR_SKY_LOW) * 0.5f * (1 + dot3(n, up));
            sum += o.amb * sky + o.wkey * fmaxf(dot3(n, o.key), 0) + o.wfill * fmaxf(dot3(n, o.fill), 0);
        }
    }
    const double mean = sum / (NORM_RINGS * NORM_SECTORS);
    o.norm = mean > 1e-6 ? (float)(1 / mean) : 1.0f;
    *out = o;
    return 0;
}

int char_pbr_skin_normals(const float (*c)[4], int pal_base, const float wvp[4][4], uint32_t nrm_type, const uint8_t *nrm,
                          uint32_t nrm_stride, uint32_t idx_type, const uint8_t *idx, uint32_t idx_stride, uint32_t w_type,
                          const uint8_t *w, uint32_t w_stride, uint32_t nv, float *out) {
    float rows[3][3];
    if (!nv || char_pbr_view_rows(wvp, rows)) return -1;
    for (uint32_t v = 0; v < nv; v++) {
        float n[4], bi[4], bw[4];
        geom_fetch(nrm_type, nrm + (size_t)v * nrm_stride, n);
        geom_fetch(idx_type, idx + (size_t)v * idx_stride, bi);
        geom_fetch(w_type, w + (size_t)v * w_stride, bw);
        float m[3] = {0, 0, 0};
        for (int k = 0; k < 3; k++) {
            if (bw[k] == 0) continue;
            const int r = (int)lrintf(bi[k]) + pal_base;
            if (r < 0 || r + 2 >= 192) continue;
            for (int i = 0; i < 3; i++) m[i] += bw[k] * (c[r + i][0] * n[0] + c[r + i][1] * n[1] + c[r + i][2] * n[2]);
        }
        float *o = out + 3 * (size_t)v;
        for (int i = 0; i < 3; i++) o[i] = dot3(rows[i], m);
        if (!(norm3(o) >= 1e-6f) || !isfinite(o[0] + o[1] + o[2])) o[0] = 0, o[1] = 0, o[2] = 1;   /* NaN-safe */
    }
    return 0;
}

float char_pbr_skin_specular(const float n[3], const float v[3], const float l[3], float rough, float f0) {
    float d, s1, s2;
    char_pbr_brdf(n, v, l, rough, f0, &d, &s1);
    char_pbr_brdf(n, v, l, rough * CHAR_PBR_SKIN_LOBE2_ROUGH, f0, &d, &s2);
    return (1 - CHAR_PBR_SKIN_LOBE2_MIX) * s1 + CHAR_PBR_SKIN_LOBE2_MIX * s2;
}
float char_pbr_charlie_d(float ndh, float rough) {
    const float inv = 1 / alpha_of(rough), c = ndh < 0 ? 0 : ndh > 1 ? 1 : ndh;
    const float sin2 = 1 - c * c;
    return (2 + inv) * powf(sin2 > 0 ? sin2 : 0, 0.5f * inv) / (2 * PI_F);
}
float char_pbr_sheen_v(float ndv, float ndl) { return 1 / (4 * fmaxf(ndl + ndv - ndl * ndv, 1e-6f)); }
float char_pbr_sheen_albedo(float ndv, float rough) {
    const float r = rough > 0.05f ? rough : 0.05f, e = (0.33f + 0.27f / r) * expf(-0.95f * ndv / r);
    return e < 1 ? e : 1;
}
void char_pbr_cloth_brdf(const float n[3], const float v[3], const float l[3], float rough, float sh, float *diffuse, float *sheen) {
    const float ndl = dot3(n, l), ndv = dot3(n, v);
    *diffuse = *sheen = 0;
    if (ndl <= 0 || ndv <= 0) return;
    float h[3] = {l[0] + v[0], l[1] + v[1], l[2] + v[2]};
    if (norm3(h) <= 1e-12f) return;
    *diffuse = (1 - sh * char_pbr_sheen_albedo(ndv, rough)) * ndl;
    *sheen = sh * PI_F * char_pbr_charlie_d(dot3(n, h), rough) * char_pbr_sheen_v(ndv, ndl) * ndl;
}
float char_pbr_detail_rough(float rough, float detail, float amount) {
    const float d = detail < -1 ? -1 : detail > 1 ? 1 : detail, r = rough - amount * d;
    return r < 0.08f ? 0.08f : r > 1 ? 1 : r;
}
float char_pbr_spec_occlusion(float ndv, float ao, float rough) {
    const float so = powf(fmaxf(ndv + ao, 0), exp2f(-16 * rough - 1)) - 1 + ao;
    return so < 0 ? 0 : so > 1 ? 1 : so;
}
float char_pbr_horizon(const float r[3], const float ng[3]) {
    float hz = 1 + CHAR_PBR_HORIZON_FADE * dot3(r, ng);
    hz = hz < 0 ? 0 : hz > 1 ? 1 : hz;
    return hz * hz;
}
