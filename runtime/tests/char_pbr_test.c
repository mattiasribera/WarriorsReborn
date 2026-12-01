/* Game-independent test of --char-pbr (src/char_pbr.c): the options, the BRDF (GGX normalisation,
 * Smith visibility, Fresnel, energy conservation), the world-to-view rows, the key / fill / rim lights
 * derived from the level's shadow light with their brightness normalisation, the skinned authored
 * normals, and the de-plastic terms (two-lobe skin, cloth sheen, roughness detail, specular occlusion). */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "../src/char_pbr.h"
#include "../src/geom.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
static const double PI = 3.14159265358979323846;

static float dot3(const float *a, const float *b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static float len3(const float *a) { return sqrtf(dot3(a, a)); }

static void test_options(void) {
    CharPbrConfig c = CHAR_PBR_DEFAULTS;
    CHECK(!c.on && c.strength == CHAR_PBR_STRENGTH_DEFAULT, "off by default, default strength");
    CHECK(char_pbr_arg(&c, "--char-lighting", NULL) == 0 && !c.on, "other options are not consumed");
    CHECK(char_pbr_arg(&c, "--char-pbr", NULL) == 1 && c.on, "--char-pbr turns it on");
    CHECK(char_pbr_arg(&c, "--no-char-pbr", NULL) == 1 && !c.on, "--no-char-pbr turns it off");
    CHECK(char_pbr_arg(&c, "--char-pbr-strength", "0.5") == 2 && c.strength == 0.5f, "--char-pbr-strength 0.5");
    CHECK(char_pbr_arg(&c, "--char-pbr-strength", "3") == -1 && c.strength == 0.5f, "out of range: rejected, unchanged");
    CHECK(char_pbr_arg(&c, "--char-pbr-strength", "x") == -1 && c.strength == 0.5f, "not a number: rejected");
    CHECK(char_pbr_arg(&c, "--char-pbr-strength", NULL) == -1, "missing value: rejected");
    CHECK(char_pbr_arg(&c, "--char-pbr-strength", "0") == 2 && c.strength == 0.0f, "0: the ambient alone");
}

/* The microfacet distribution is normalised: the projected area of the microfacets is the
 * macro-surface's, integral of D(h) (n.h) over the hemisphere = 1. */
static void test_ggx_normalised(void) {
    const float r[] = {0.25f, 0.4f, 0.6f, 0.8f, 1.0f};
    for (unsigned k = 0; k < sizeof r / sizeof r[0]; k++) {
        const int steps = 200000;
        double sum = 0;
        for (int i = 0; i < steps; i++) {
            const double t = (i + 0.5) * (PI / 2) / steps;
            sum += char_pbr_ggx_d((float)cos(t), r[k]) * cos(t) * sin(t);
        }
        sum *= 2 * PI * (PI / 2) / steps;
        CHECK(fabs(sum - 1) < 0.01, "roughness %.2f: integral of D (n.h) = %.4f, not 1", r[k], sum);
    }
    CHECK(char_pbr_ggx_d(1, 0.5f) > char_pbr_ggx_d(0.9f, 0.5f), "D peaks at the normal");
    CHECK(char_pbr_ggx_d(1, 0.3f) > char_pbr_ggx_d(1, 0.7f), "smoother: a higher peak");
}

static void test_smith_fresnel(void) {
    CHECK(fabsf(char_pbr_smith_v(1, 1, 0.5f) - 0.25f) < 1e-4f, "facing: G = 1, V = 1 / 4 (%.5f)", char_pbr_smith_v(1, 1, 0.5f));
    CHECK(char_pbr_smith_v(0.1f, 0.1f, 0.8f) * 4 * 0.1f * 0.1f < char_pbr_smith_v(1, 1, 0.8f) * 4, "grazing: G below 1");
    CHECK(char_pbr_smith_v(0.5f, 0.5f, 0.2f) > char_pbr_smith_v(0.5f, 0.5f, 0.9f), "rougher: more shadowing");
    CHECK(fabsf(char_pbr_fresnel(0.04f, 1) - 0.04f) < 1e-6f, "head on: F0");
    CHECK(fabsf(char_pbr_fresnel(0.04f, 0) - 1) < 1e-6f, "grazing: 1");
    CHECK(char_pbr_fresnel(0.04f, 0.3f) > char_pbr_fresnel(0.04f, 0.8f), "rises towards grazing");
}

/* White furnace: a white surface under a uniform white sky reflects at most all of it (energy
 * conservation) and, being a dielectric with a Lambert base, most of it. */
static void test_energy(void) {
    const float n[3] = {0, 0, 1};
    const float views[] = {0, 45, 80};
    const float rough[] = {0.2f, 0.5f, 0.8f, 1.0f};
    for (unsigned a = 0; a < 3; a++)
        for (unsigned b = 0; b < 4; b++) {
            const double th = views[a] * PI / 180;
            const float v[3] = {(float)sin(th), 0, (float)cos(th)};
            const int nt = 600, np = 300;
            double e = 0;
            for (int i = 0; i < nt; i++) {
                const double t = (i + 0.5) * (PI / 2) / nt;
                for (int j = 0; j < np; j++) {
                    const double p = (j + 0.5) * 2 * PI / np;
                    const float l[3] = {(float)(sin(t) * cos(p)), (float)(sin(t) * sin(p)), (float)cos(t)};
                    float d, s;
                    char_pbr_brdf(n, v, l, rough[b], 0.04f, &d, &s);
                    e += (d + s) * sin(t);
                }
            }
            e *= ((PI / 2) / nt) * (2 * PI / np) / PI;   /* the light's colour C = irradiance / pi */
            /* single-scattering GGX loses some energy at grazing views on rough surfaces */
            const double lo = views[a] < 60 ? 0.8 : 0.6;
            CHECK(e <= 1.01 && e > lo, "view %.0f deg, roughness %.1f: white furnace %.4f (want %.1f-1)", views[a], rough[b], e, lo);
        }
    const float back[3] = {0, 0, -1}, v[3] = {0, 0, 1};
    float d = 1, s = 1;
    char_pbr_brdf(n, v, back, 0.5f, 0.04f, &d, &s);
    CHECK(d == 0 && s == 0, "a light behind the surface adds nothing");
    const float l45[3] = {0.7071068f, 0, 0.7071068f};
    char_pbr_brdf(n, v, l45, 0.5f, 0.04f, &d, &s);
    CHECK(fabsf(d - (1 - char_pbr_fresnel(0.04f, 1)) * 0.7071068f) < 1e-4f, "diffuse = (1 - F(n.v)) n.l (%.4f)", d);
}

/* A camera looking along world +y, level: view x = world x, view y = world z, view z = -world y. */
static const float LEVEL[3][3] = {{1, 0, 0}, {0, 0, 1}, {0, -1, 0}};

static void test_view_rows(void) {
    /* wvp = projection (px 1.5, py 2, perspective w = -view z) x [LEVEL | t] */
    const float t[3] = {3, -2, 7};
    float wvp[4][4] = {{0}};
    for (int k = 0; k < 3; k++) {
        wvp[0][k] = 1.5f * LEVEL[0][k];
        wvp[1][k] = 2.0f * LEVEL[1][k];
        wvp[2][k] = 0.9f * LEVEL[2][k];
        wvp[3][k] = -LEVEL[2][k];
    }
    wvp[0][3] = 1.5f * t[0], wvp[1][3] = 2 * t[1], wvp[2][3] = 0.9f * t[2] - 0.1f, wvp[3][3] = -t[2];
    float rows[3][3];
    CHECK(char_pbr_view_rows((const float (*)[4])wvp, rows) == 0, "a perspective camera's rows");
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < 3; k++) CHECK(fabsf(rows[r][k] - LEVEL[r][k]) < 1e-5f, "row %d column %d: %.5f, not %.0f", r, k, rows[r][k], LEVEL[r][k]);
    float flat[4][4] = {{0}};
    CHECK(char_pbr_view_rows((const float (*)[4])flat, rows) == -1, "no camera: refused");
}

/* Mean of the diffuse sum the shader forms, over n normals (cosine-weighted Fibonacci points on the
 * hemisphere facing the camera, a different set than the module's). */
static double mean_diffuse(const CharPbrLights *L) {
    const int n = 4096;
    double s = 0;
    for (int i = 0; i < n; i++) {
        const double r = sqrt((i + 0.5) / n), p = i * 2.399963229728653;
        const float nn[3] = {(float)(r * cos(p)), (float)(r * sin(p)), (float)sqrt(1 - r * r)};
        const float sky = CHAR_PBR_SKY_LOW + (1 - CHAR_PBR_SKY_LOW) * 0.5f * (1 + dot3(nn, L->up));
        s += L->amb * sky + L->wkey * fmaxf(dot3(nn, L->key), 0) + L->wfill * fmaxf(dot3(nn, L->fill), 0);
    }
    return s / n * L->norm;
}
static float elevation(const float d[3], const float up[3]) { return asinf(fmaxf(-1, fminf(1, dot3(d, up)))) * 180 / (float)PI; }
/* The angle around up between d and the camera's direction (+z projected), degrees. */
static float side_angle(const float d[3], const float up[3]) {
    const float cz[3] = {0, 0, 1};
    float h[3], c[3];
    for (int k = 0; k < 3; k++) h[k] = d[k] - dot3(d, up) * up[k], c[k] = cz[k] - dot3(cz, up) * up[k];
    return acosf(fmaxf(-1, fminf(1, dot3(h, c) / (len3(h) * len3(c))))) * 180 / (float)PI;
}
static void check_common(const CharPbrLights *L, const char *what) {
    CHECK(fabsf(len3(L->key) - 1) < 1e-4f && fabsf(len3(L->fill) - 1) < 1e-4f && fabsf(len3(L->rim) - 1) < 1e-4f, "%s: unit directions", what);
    const float ek = elevation(L->key, L->up);
    CHECK(ek >= CHAR_PBR_KEY_EL_MIN - 0.01f && ek <= CHAR_PBR_KEY_EL_MAX + 0.01f, "%s: key %.1f deg high", what, ek);
    CHECK(side_angle(L->key, L->up) <= CHAR_PBR_KEY_SIDE_MAX + 0.01f, "%s: key %.1f deg off the camera", what, side_angle(L->key, L->up));
    CHECK(fabsf(elevation(L->fill, L->up) - CHAR_PBR_FILL_EL) < 0.05f, "%s: fill height", what);
    CHECK(fabsf(elevation(L->rim, L->up) - CHAR_PBR_RIM_EL) < 0.05f, "%s: rim height", what);
    CHECK(side_angle(L->rim, L->up) > 90, "%s: the rim comes from behind (%.1f deg)", what, side_angle(L->rim, L->up));
    CHECK(L->key[0] * L->fill[0] <= 1e-6f, "%s: the fill on the other side of the key (x %.3f / %.3f)", what, L->key[0], L->fill[0]);
    const double m = mean_diffuse(L);
    CHECK(fabs(m - 1) < 0.03, "%s: mean diffuse over the camera-facing normals %.4f, not 1", what, m);
}
static void test_lights(void) {
    CharPbrLights L;
    /* The light travels away from the camera, down and to the right: it comes from behind the
     * camera, upper left: the key from there. Travel (0.3, 0.8, -0.6) in the world = from (-0.3, -0.8, 0.6). */
    const float front[3] = {0.3f, 0.8f, -0.6f};
    CHECK(char_pbr_lights(front, LEVEL, 1, &L) == 0, "front light");
    check_common(&L, "front light");
    CHECK(L.key[0] < 0 && L.key[2] > 0, "front light: key from the camera's left, in front (%.3f %.3f %.3f)", L.key[0], L.key[1], L.key[2]);
    CHECK(L.rim[0] > 0 && L.rim[2] < 0, "front light: rim behind, the other side");
    CHECK(fabsf(side_angle(L.key, L.up) - 20.6f) < 0.5f, "front light: the key keeps its own direction (%.1f)", side_angle(L.key, L.up));
    /* Travelling towards the camera: a back light. The rim keeps its side, the key is mirrored in front. */
    const float back[3] = {-0.4f, -0.7f, -0.5f};
    CHECK(char_pbr_lights(back, LEVEL, 1, &L) == 0, "back light");
    check_common(&L, "back light");
    CHECK(L.rim[0] > 0 && L.rim[2] < 0, "back light: rim from where the light is (right, behind)");
    CHECK(L.key[0] > 0 && L.key[2] > 0, "back light: key on the same side, in front");
    /* From the side: kept within the maximum angle off the camera. */
    const float side[3] = {-1, 0.05f, -0.3f};
    CHECK(char_pbr_lights(side, LEVEL, 1, &L) == 0, "side light");
    check_common(&L, "side light");
    CHECK(fabsf(side_angle(L.key, L.up) - CHAR_PBR_KEY_SIDE_MAX) < 0.1f, "side light: clamped to %.0f deg (%.1f)", CHAR_PBR_KEY_SIDE_MAX,
          side_angle(L.key, L.up));
    /* Straight down: no direction around up; the key from the camera's left, as high as allowed. */
    const float down[3] = {0, 0, -1};
    CHECK(char_pbr_lights(down, LEVEL, 1, &L) == 0, "light from above");
    check_common(&L, "light from above");
    CHECK(L.key[0] < 0 && fabsf(elevation(L.key, L.up) - CHAR_PBR_KEY_EL_MAX) < 0.05f, "light from above: key upper left at the maximum height");
    /* Low sun: raised to the minimum. */
    const float low[3] = {0.2f, 1, -0.02f};
    CHECK(char_pbr_lights(low, LEVEL, 1, &L) == 0, "low light");
    check_common(&L, "low light");
    CHECK(fabsf(elevation(L.key, L.up) - CHAR_PBR_KEY_EL_MIN) < 0.05f, "low light: raised to the minimum height");
    /* Unknown: from the camera's upper left. */
    CHECK(char_pbr_lights(NULL, LEVEL, 1, &L) == 0, "no light known");
    check_common(&L, "no light known");
    CHECK(L.key[0] < 0 && L.key[1] > 0 && L.key[2] > 0, "no light known: key upper left, in front");
    const float tiny[3] = {0.01f, 0, 0};
    CharPbrLights T;
    CHECK(char_pbr_lights(tiny, LEVEL, 1, &T) == 0 && fabsf(T.key[0] - L.key[0]) < 1e-6f, "too short a direction counts as unknown");
    /* A tilted camera (looking down 40 degrees): up is not view y; the rules hold around world up. */
    const float c = cosf(40 * (float)PI / 180), s = sinf(40 * (float)PI / 180);
    const float tilt[3][3] = {{1, 0, 0}, {0, s, c}, {0, -c, s}};
    CHECK(char_pbr_lights(front, tilt, 1, &L) == 0, "tilted camera");
    check_common(&L, "tilted camera");
    CHECK(fabsf(L.up[1] - c) < 1e-4f && fabsf(L.up[2] - s) < 1e-4f, "tilted camera: world up in view space");
    /* Strength: the lights scale, the ambient stays; 0 leaves the ambient alone. */
    CharPbrLights H;
    char_pbr_lights(front, LEVEL, 0.5f, &H);
    char_pbr_lights(front, LEVEL, 1, &L);
    CHECK(fabsf(H.wkey - 0.5f * L.wkey) < 1e-6f && fabsf(H.wrim - 0.5f * L.wrim) < 1e-6f && H.amb == L.amb, "strength scales the lights");
    char_pbr_lights(front, LEVEL, 0, &H);
    CHECK(H.wkey == 0 && H.wfill == 0 && H.wrim == 0 && H.amb > 0, "strength 0: ambient only");
    CHECK(fabs(mean_diffuse(&H) - 1) < 0.03, "strength 0: still normalised");
    CHECK(L.wkey > L.wfill && L.wrim > 0 && L.amb > 0, "key brighter than fill");
    const float bad[3][3] = {{0}};
    CHECK(char_pbr_lights(front, bad, 1, &L) == -1, "unusable rows: refused");
}


/* ---- T8 (S10, "se ven como de plastico"): skin, cloth, roughness detail, specular occlusion ---- */

/* Directional albedo (cosine-weighted, light colour = irradiance / pi) of a BRDF callback at view angle th. */
typedef void (*Brdf)(const float n[3], const float v[3], const float l[3], float p0, float p1, float *d, float *s);
static double furnace(Brdf f, double th, float p0, float p1, int with_diffuse) {
    const float n[3] = {0, 0, 1}, v[3] = {(float)sin(th), 0, (float)cos(th)};
    const int nt = 400, np = 200;
    double e = 0;
    for (int i = 0; i < nt; i++) {
        const double t = (i + 0.5) * (PI / 2) / nt;
        for (int j = 0; j < np; j++) {
            const double p = (j + 0.5) * 2 * PI / np;
            const float l[3] = {(float)(sin(t) * cos(p)), (float)(sin(t) * sin(p)), (float)cos(t)};
            float d, s;
            f(n, v, l, p0, p1, &d, &s);
            e += ((with_diffuse ? d : 0) + s) * sin(t);
        }
    }
    return e * ((PI / 2) / nt) * (2 * PI / np) / PI;
}
static void skin_cb(const float n[3], const float v[3], const float l[3], float rough, float f0, float *d, float *s) {
    *s = char_pbr_skin_specular(n, v, l, rough, f0);
    float dd, ss;
    char_pbr_brdf(n, v, l, rough, f0, &dd, &ss);
    *d = dd;
}
static void ggx_cb(const float n[3], const float v[3], const float l[3], float rough, float f0, float *d, float *s) {
    char_pbr_brdf(n, v, l, rough, f0, d, s);
}
static void cloth_cb(const float n[3], const float v[3], const float l[3], float rough, float sheen, float *d, float *s) {
    char_pbr_cloth_brdf(n, v, l, rough, sheen, d, s);
}

/* Skin: two GGX lobes (a broad one and a tighter, oily one) instead of one plastic highlight: the same
 * energy as one lobe, a sharper core. */
static void test_skin_lobes(void) {
    const float n[3] = {0, 0, 1}, v[3] = {0, 0, 1};
    const float rough[] = {0.4f, 0.5f, 0.6f};
    for (unsigned k = 0; k < 3; k++) {
        const double e2 = furnace(skin_cb, 0.3, rough[k], CHAR_PBR_F0_SKIN, 0), e1 = furnace(ggx_cb, 0.3, rough[k], CHAR_PBR_F0_SKIN, 0);
        CHECK(e2 > 0 && fabs(e2 / e1 - 1) < 0.08, "skin roughness %.1f: dual-lobe specular energy %.4f vs one lobe %.4f", rough[k], e2, e1);
        const double t = furnace(skin_cb, 0.3, rough[k], CHAR_PBR_F0_SKIN, 1);
        CHECK(t <= 1.01, "skin roughness %.1f: white furnace %.4f", rough[k], t);
        float d, s;
        char_pbr_brdf(n, v, v, rough[k], CHAR_PBR_F0_SKIN, &d, &s);
        CHECK(char_pbr_skin_specular(n, v, v, rough[k], CHAR_PBR_F0_SKIN) > s * 1.1f, "skin roughness %.1f: a tighter core than one lobe", rough[k]);
    }
    const float back[3] = {0, 0, -1};
    CHECK(char_pbr_skin_specular(n, v, back, 0.5f, CHAR_PBR_F0_SKIN) == 0, "skin: no highlight from behind");
}

/* Cloth: no GGX highlight but a sheen (Charlie distribution, Estevez & Kulla 2017, with the Neubelt &
 * Pettineo visibility); the diffuse gives up what the sheen takes. */
static void test_cloth(void) {
    const float r[] = {0.3f, 0.5f, 0.7f, 1.0f};
    for (unsigned k = 0; k < 4; k++) {
        const int steps = 200000;
        double sum = 0;
        for (int i = 0; i < steps; i++) {
            const double t = (i + 0.5) * (PI / 2) / steps;
            sum += char_pbr_charlie_d((float)cos(t), r[k]) * cos(t) * sin(t);
        }
        sum *= 2 * PI * (PI / 2) / steps;
        CHECK(fabs(sum - 1) < 0.01, "sheen roughness %.1f: integral of D (n.h) = %.4f, not 1", r[k], sum);
    }
    CHECK(char_pbr_charlie_d(0.0f, 0.5f) > char_pbr_charlie_d(1.0f, 0.5f), "sheen: brightest with the microfibres edge on (grazing)");
    CHECK(char_pbr_sheen_v(0.5f, 0.5f) > 0 && char_pbr_sheen_v(1, 1) == 0.25f, "sheen visibility (%.4f)", char_pbr_sheen_v(1, 1));
    const float views[] = {0, 45, 80};
    for (unsigned a = 0; a < 3; a++)
        for (unsigned k = 0; k < 4; k++)
            for (float sh = 0; sh <= 1.0f; sh += 0.5f) {
                const double e = furnace(cloth_cb, views[a] * PI / 180, r[k], sh, 1);
                CHECK(e <= 1.01 && e > 0.6, "cloth view %.0f, roughness %.1f, sheen %.1f: white furnace %.4f", views[a], r[k], sh, e);
            }
    const float n[3] = {0, 0, 1}, v[3] = {0, 0, 1}, l45[3] = {0.7071068f, 0, 0.7071068f};
    float d, s;
    char_pbr_cloth_brdf(n, v, l45, 0.6f, 0, &d, &s);
    CHECK(fabsf(d - 0.7071068f) < 1e-4f && s == 0, "sheen 0: plain Lambert, no highlight (%.4f %.4f)", d, s);
    char_pbr_cloth_brdf(n, v, l45, 0.6f, 1, &d, &s);
    CHECK(d < 0.7071068f && s > 0, "sheen 1: the diffuse gives up what the sheen takes");
}

/* Roughness from the albedo's detail (-1 a crease, darker than around it .. 1 a ridge): creases rougher,
 * ridges smoother, within the shader's range. */
static void test_detail_rough(void) {
    CHECK(char_pbr_detail_rough(0.5f, 0, 0.1f) == 0.5f, "no detail: unchanged");
    CHECK(char_pbr_detail_rough(0.5f, -1, 0.1f) > 0.5f && char_pbr_detail_rough(0.5f, 1, 0.1f) < 0.5f, "creases rougher, ridges smoother");
    CHECK(fabsf(char_pbr_detail_rough(0.5f, -1, 0.1f) + char_pbr_detail_rough(0.5f, 1, 0.1f) - 1.0f) < 1e-6f, "symmetric (the mean kept)");
    CHECK(char_pbr_detail_rough(0.1f, 1, 0.3f) >= 0.08f && char_pbr_detail_rough(0.95f, -1, 0.3f) <= 1.0f, "kept within 0.08-1");
    CHECK(char_pbr_detail_rough(0.5f, -5, 0.1f) == char_pbr_detail_rough(0.5f, -1, 0.1f), "detail clamped to -1..1");
}

/* Specular occlusion (Lagarde & de Rousiers 2014) from an occlusion ao: none when open, all when shut,
 * monotonic; the horizon of a normal-mapped normal: a reflection under the geometric surface is dark. */
static void test_spec_occlusion(void) {
    const float ndv[] = {0.1f, 0.5f, 1.0f};
    for (unsigned k = 0; k < 3; k++) {
        CHECK(fabsf(char_pbr_spec_occlusion(ndv[k], 1, 0.5f) - 1) < 1e-5f, "open (ao 1): no occlusion");
        CHECK(char_pbr_spec_occlusion(ndv[k], 0, 0.5f) == 0, "shut (ao 0): all");
        float prev = -1;
        for (float ao = 0; ao <= 1.0001f; ao += 0.1f) {
            const float so = char_pbr_spec_occlusion(ndv[k], ao, 0.5f);
            CHECK(so >= prev - 1e-6f && so >= 0 && so <= 1, "monotonic in ao (n.v %.1f, ao %.1f: %.4f)", ndv[k], ao, so);
            prev = so;
        }
    }
    const float ng[3] = {0, 0, 1}, up[3] = {0, 0.6f, 0.8f}, under[3] = {0, 0.995f, -0.0998f};
    CHECK(char_pbr_horizon(up, ng) == 1, "a reflection above the surface: unoccluded");
    CHECK(char_pbr_horizon(under, ng) < 0.8f, "a reflection under the surface: faded (%.3f)", char_pbr_horizon(under, ng));
}

/* The rim is an accent, not a stage light: weaker than the fill (S10, "la luz se ve falsa"). */
static void test_light_balance(void) {
    CharPbrLights L;
    const float front[3] = {0.3f, 0.8f, -0.6f};
    char_pbr_lights(front, LEVEL, 1, &L);
    CHECK(L.wrim < L.wfill && L.wfill < L.wkey, "rim %.2f < fill %.2f < key %.2f", L.wrim, L.wfill, L.wkey);
    CHECK(L.wfill <= 0.5f * L.wkey, "the fill at most half the key (%.2f / %.2f): the key gives the form", L.wfill, L.wkey);
}

/* Packs a unit vector as NORMPACKED3 (11:11:10 signed). */
static uint32_t pack3(float x, float y, float z) {
    const int ix = (int)lrintf(x * 1023), iy = (int)lrintf(y * 1023), iz = (int)lrintf(z * 511);
    return ((uint32_t)ix & 0x7FF) | (((uint32_t)iy & 0x7FF) << 11) | (((uint32_t)iz & 0x3FF) << 22);
}
static void test_skin_normals(void) {
    static float c[192][4];
    memset(c, 0, sizeof c);
    const int base = 10;
    for (int i = 0; i < 3; i++) c[base + i][i] = 1;   /* bone 0 (offset 0): identity */
    c[base + 3][1] = -1, c[base + 4][0] = 1, c[base + 5][2] = 1;   /* bone 1 (offset 3): 90 deg about z, x -> y */
    c[base + 3][3] = 5;   /* a translation does not move a normal */
    /* view rows = identity: clip x = 1.2 x, clip y = 1.6 y, w = -z */
    float wvp[4][4] = {{1.2f, 0, 0, 0}, {0, 1.6f, 0, 0}, {0, 0, 0.5f, 0.1f}, {0, 0, -1, 0}};
    struct {
        uint32_t n;
        int16_t idx[3];
        float w[3];
    } v[4];
    memset(v, 0, sizeof v);
    v[0].n = pack3(1, 0, 0), v[0].idx[0] = 0, v[0].idx[1] = 3, v[0].w[0] = 0.5f, v[0].w[1] = 0.5f;
    v[1].n = pack3(1, 0, 0), v[1].idx[0] = 3, v[1].w[0] = 1;
    v[2].n = pack3(0, 0, 1), v[2].idx[0] = 3, v[2].w[0] = 1;
    v[3].n = 0, v[3].idx[0] = 0, v[3].w[0] = 1;   /* degenerate */
    float out[12];
    const uint8_t *p = (const uint8_t *)v;
    CHECK(char_pbr_skin_normals((const float (*)[4])c, base, (const float (*)[4])wvp, GEOM_NORMPACKED3, p, sizeof v[0], GEOM_SHORT3, p + 4,
                                sizeof v[0], GEOM_FLOAT3, p + 12, sizeof v[0], 4, out) == 0,
          "skinned normals");
    const float want[4][3] = {{0.7071068f, 0.7071068f, 0}, {0, 1, 0}, {0, 0, 1}, {0, 0, 1}};
    for (int i = 0; i < 4; i++)
        for (int k = 0; k < 3; k++)
            CHECK(fabsf(out[3 * i + k] - want[i][k]) < 2e-3f, "vertex %d component %d: %.4f, not %.4f", i, k, out[3 * i + k], want[i][k]);
    {   /* a NaN weight (corrupt stream) gives the fallback normal, never a NaN */
        __typeof__(v) bad;
        memcpy(bad, v, sizeof v);
        bad[0].w[0] = NAN;
        CHECK(char_pbr_skin_normals((const float (*)[4])c, base, (const float (*)[4])wvp, GEOM_NORMPACKED3, (const uint8_t *)bad,
                                    sizeof bad[0], GEOM_SHORT3, (const uint8_t *)bad + 4, sizeof bad[0], GEOM_FLOAT3,
                                    (const uint8_t *)bad + 12, sizeof bad[0], 1, out) == 0,
              "skinned normals, NaN weight");
        CHECK(out[0] == 0 && out[1] == 0 && out[2] == 1, "NaN weight: fallback normal (%f %f %f)", out[0], out[1], out[2]);
    }
    /* The view rows apply: a camera looking along world +y (LEVEL) turns world x into view x, world y into view -z. */
    float wl[4][4] = {{0}};
    for (int k = 0; k < 3; k++) wl[0][k] = 1.2f * LEVEL[0][k], wl[1][k] = 1.6f * LEVEL[1][k], wl[3][k] = -LEVEL[2][k];
    CHECK(char_pbr_skin_normals((const float (*)[4])c, base, (const float (*)[4])wl, GEOM_NORMPACKED3, p, sizeof v[0], GEOM_SHORT3, p + 4,
                                sizeof v[0], GEOM_FLOAT3, p + 12, sizeof v[0], 2, out) == 0,
          "skinned normals, level camera");
    CHECK(fabsf(out[3] - 0) < 2e-3f && fabsf(out[4]) < 2e-3f && fabsf(out[5] + 1) < 2e-3f, "world y is view -z (%.3f %.3f %.3f)", out[3], out[4], out[5]);
    float flat[4][4] = {{0}};
    CHECK(char_pbr_skin_normals((const float (*)[4])c, base, (const float (*)[4])flat, GEOM_NORMPACKED3, p, sizeof v[0], GEOM_SHORT3, p + 4,
                                sizeof v[0], GEOM_FLOAT3, p + 12, sizeof v[0], 4, out) == -1,
          "no camera: refused");
    CHECK(char_pbr_skin_normals((const float (*)[4])c, base, (const float (*)[4])wvp, GEOM_NORMPACKED3, p, sizeof v[0], GEOM_SHORT3, p + 4,
                                sizeof v[0], GEOM_FLOAT3, p + 12, sizeof v[0], 0, out) == -1,
          "no vertex: refused");
}

int main(void) {
    test_options();
    test_ggx_normalised();
    test_smith_fresnel();
    test_energy();
    test_view_rows();
    test_lights();
    test_skin_normals();
    test_skin_lobes();
    test_cloth();
    test_detail_rough();
    test_spec_occlusion();
    test_light_balance();
    if (fails) {
        printf("char_pbr_test: %d FAILED\n", fails);
        return 1;
    }
    printf("char_pbr_test: all passed\n");
    return 0;
}
