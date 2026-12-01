/* --char-pbr: physically based shading of the character draws.
 *
 * Without it a character's colour is the title's combiners over its baked per-vertex (Gouraud)
 * light, and --char-lighting only scales that by (1 + the lamps' light): with no lamp near, nothing
 * changes and the character looks as it did in 2005. With --char-pbr (and --char-lighting, whose lit
 * draws it shades) every character pixel is shaded again (shaders/char_pbr.glsl):
 *
 *   - albedo: the combiners run once more with a white vertex colour (and the title's shadow stage
 *     lit), so the texture and the program's own colour terms stay the title's;
 *   - ambient / occlusion: the baked light becomes the scale and tint of the scene's light at the
 *     pixel (the combined colour over the albedo), not its shading;
 *   - direct light: a key, a fill and a rim light derived from the level's own shadow light (c90
 *     c_vSunDir, `xshadowdir`; char_pbr_lights), a hemisphere ambient, and the lamp lights of
 *     --char-lighting, each through an energy-conserving diffuse ((1 - F(n.v)) Lambert) and a GGX
 *     specular (Trowbridge-Reitz D, height-correlated Smith visibility, Schlick Fresnel), in linear
 *     light (the frame's colours are gamma 2.2). Where the title's own character shadow darkens the
 *     baked light, these lights darken with it (as the plain look does); the lamps keep their light
 *     there, as with --char-lighting;
 *   - brightness: the direct terms are normalised (CharPbrLights.norm) so that, averaged over the
 *     normals facing the camera, the diffuse light equals the baked light: the character keeps the
 *     world's brightness, only its form comes from the new lights;
 *   - normals: the mesh's own vertex normals (a --mesh-pack replacement's authored ones, the title's
 *     otherwise), skinned on the host by the same bone palette the title's vertex program uses
 *     (char_pbr_skin_normals), instead of --char-lighting's welded rebuild; the tangent frame is the
 *     cotangent frame of the derivatives (geom.frag relief_setup);
 *   - materials: a texture's `_s` companion (normal_maps.h) in the "pbr" contract (its pack holds
 *     NORMAL_MAPS_PBR_MARKER: R = roughness, G = F0 scale, B = material id x 16) gives roughness R and
 *     F0 = CHAR_PBR_F0_PER_LEVEL x G (hair and eye ids keep their own highlights); a legacy one (R =
 *     specular level, G = smoothness) F0 = CHAR_PBR_F0_PER_LEVEL x R and roughness 1 - G; without one the --skin / --cloth masks pick
 *     skin, leather, denim and cotton values, else a matte default. --hair keeps its Kajiya-Kay lobes
 *     (no GGX on hair), --eyes its glint (no GGX on eyes); both, and --skin's light through thin parts,
 *     are fed by the key, fill and rim lights as by the lamps;
 *   - beyond one plastic highlight (T8, S10): the map's material id (else the masks) picks skin (two
 *     GGX lobes, a diffuse wrapped and blurred more in red: char_pbr_skin_specular), cloth (a Charlie
 *     sheen instead of GGX: char_pbr_cloth_brdf) and leather (its highlight broken by the grain); the
 *     roughness follows the albedo's detail (char_pbr_detail_rough) and creases and facets turned
 *     away hide the highlights (char_pbr_spec_occlusion, char_pbr_horizon); the rim is an accent.
 *
 * Off (the default): no field of the renderer's uniform block is set and every draw is shaded exactly
 * as before. This file holds the options and the game-independent math, mirrored by the shader and
 * tested by tests/char_pbr_test.c. */
#ifndef CHAR_PBR_H
#define CHAR_PBR_H
#include <stdint.h>

#define CHAR_PBR_STRENGTH_DEFAULT 1.0f
#define CHAR_PBR_STRENGTH_MIN 0.0f
#define CHAR_PBR_STRENGTH_MAX 2.0f
typedef struct {
    int on;           /* --char-pbr / --no-char-pbr (default off; needs --char-lighting) */
    float strength;   /* --char-pbr-strength 0-2: the key, fill and rim lights' weight (0 = only the ambient) */
} CharPbrConfig;
#define CHAR_PBR_DEFAULTS {0, CHAR_PBR_STRENGTH_DEFAULT}

/* Parses one option (val: the next argument or NULL). Returns the arguments consumed (1 or 2), 0
 * when opt is not a char-pbr option, -1 for a missing or out-of-range value (c unchanged). */
int char_pbr_arg(CharPbrConfig *c, const char *opt, const char *val);

/* ---- BRDF (shaders/char_pbr.glsl mirrors these) ----
 * rough: perceptual roughness 0-1, alpha = rough^2 (clamped to CHAR_PBR_ALPHA_MIN). Per unit of a
 * light's colour C (C = irradiance / pi), the radiance a surface of albedo A sends to the eye is
 * A x char_pbr_diffuse + char_pbr_specular. */
#define CHAR_PBR_ALPHA_MIN 0.002f
#define CHAR_PBR_F0_DEFAULT 0.04f      /* dielectrics: cloth, leather, plastic */
#define CHAR_PBR_F0_SKIN 0.028f
#define CHAR_PBR_F0_PER_LEVEL 0.08f    /* an `_s` map's R: F0 = 0.08 R (R = 0.5: 0.04) */
float char_pbr_ggx_d(float ndh, float rough);                   /* Trowbridge-Reitz: a^2 / (pi ((n.h)^2 (a^2 - 1) + 1)^2) */
float char_pbr_smith_v(float ndv, float ndl, float rough);      /* height-correlated Smith G / (4 n.v n.l) */
float char_pbr_fresnel(float f0, float vdh);                    /* Schlick: f0 + (1 - f0) (1 - v.h)^5 */
/* For unit n, v (towards the eye) and l (towards the light): *diffuse = (1 - F(n.v)) max(n.l, 0) and
 * *specular = pi D V F max(n.l, 0) (0 for both when the light or the eye is behind the surface). */
void char_pbr_brdf(const float n[3], const float v[3], const float l[3], float rough, float f0, float *diffuse, float *specular);

/* ---- Materials beyond one plastic highlight ----
 * Skin: two GGX lobes, a broad one and a tighter, oily one (CHAR_PBR_SKIN_LOBE2_ROUGH x the skin's
 * roughness, CHAR_PBR_SKIN_LOBE2_MIX of the energy): pi (D V F)_mix n.l. */
#define CHAR_PBR_SKIN_LOBE2_ROUGH 0.6f
#define CHAR_PBR_SKIN_LOBE2_MIX 0.2f
float char_pbr_skin_specular(const float n[3], const float v[3], const float l[3], float rough, float f0);
/* Cloth (denim, cotton): no GGX highlight but a sheen. char_pbr_charlie_d: the "Charlie" sheen
 * distribution (Estevez & Kulla 2017), (2 + 1 / a) sin(theta_h)^(1 / a) / (2 pi), a = rough^2;
 * char_pbr_sheen_v: the Neubelt & Pettineo visibility 1 / (4 (n.l + n.v - n.l n.v)). For a sheen
 * weight sh (0-1, the fibres' share): *diffuse = (1 - sh E(n.v)) max(n.l, 0) and *sheen = sh pi D V
 * max(n.l, 0) (0 behind), E the sheen's directional albedo (char_pbr_sheen_albedo, a fit kept at or
 * above the integral: white furnace at most 1). */
float char_pbr_charlie_d(float ndh, float rough);
float char_pbr_sheen_v(float ndv, float ndl);
/* (0.33 + 0.27 / rough) exp(-0.95 n.v / rough), at most 1. */
float char_pbr_sheen_albedo(float ndv, float rough);
void char_pbr_cloth_brdf(const float n[3], const float v[3], const float l[3], float rough, float sh, float *diffuse, float *sheen);
/* Roughness broken by the albedo's detail (detail -1, a crease darker than the texels around it .. 1,
 * a ridge; clamped): rough - amount x detail, within 0.08-1. */
float char_pbr_detail_rough(float rough, float detail, float amount);
/* Specular occlusion from an ambient occlusion ao (Lagarde & de Rousiers 2014, "Moving Frostbite to
 * PBR"): clamp((n.v + ao)^exp2(-16 rough - 1) - 1 + ao, 0, 1). */
float char_pbr_spec_occlusion(float ndv, float ao, float rough);
/* Horizon occlusion of a normal-mapped highlight: r the unit reflection direction, ng the geometric
 * normal: clamp(1 + CHAR_PBR_HORIZON_FADE r.ng, 0, 1)^2 (a reflection under the surface is dark). */
#define CHAR_PBR_HORIZON_FADE 1.3f
float char_pbr_horizon(const float r[3], const float ng[3]);

/* ---- Lights ----
 * Right-handed view space (x right, y up, the camera looks down -z; the eye is towards +z). */
typedef struct {
    float key[3], fill[3], rim[3];   /* unit directions towards the lights */
    float up[3];                     /* world up (z) */
    float amb;                       /* the ambient's weight (x CHAR_PBR_SKY_LOW .. 1 from below to above) */
    float wkey, wfill, wrim;         /* the lights' weights (x strength) */
    float norm;                      /* 1 / the mean of the diffuse sum over the normals facing the camera */
} CharPbrLights;
#define CHAR_PBR_AMB 0.55f
#define CHAR_PBR_KEY 1.0f
#define CHAR_PBR_FILL 0.40f
#define CHAR_PBR_RIM 0.25f            /* an accent on the silhouette (T8: 0.60 read as a staged light) */
#define CHAR_PBR_SKY_LOW 0.70f        /* the ambient from below (1 from above): ground darker than sky */
#define CHAR_PBR_KEY_EL_MIN 15.0f     /* degrees above the horizon */
#define CHAR_PBR_KEY_EL_MAX 55.0f
#define CHAR_PBR_KEY_SIDE_MAX 60.0f   /* degrees off the camera's direction (around up): faces stay lit */
#define CHAR_PBR_FILL_EL 10.0f
#define CHAR_PBR_RIM_EL 25.0f
/* The world-to-view rotation (rows) of a world-view-projection matrix wvp (rows: clip x, y, z, w over
 * the homogeneous world position; a vertex program's c69-c72) with a symmetric perspective or
 * orthographic projection: x along wvp[0], y along wvp[1], z along -wvp[3] (view z = -w),
 * orthonormalised. Returns 0, or -1 (rows unchanged) when they are not independent. */
int char_pbr_view_rows(const float wvp[4][4], float rows[3][3]);
/* The frame's lights from the level's shadow light sun (its travel direction in the world, z up; NULL
 * or shorter than 0.1: unknown, a light from the camera's upper left is taken), the world-to-view
 * rotation rows and the strength (CharPbrConfig.strength):
 *   - the light comes from -sun; split into its height above the horizon (along up) and its
 *     direction around up;
 *   - a light from behind the character (its direction around up away from the camera) is the rim
 *     light, and the key comes from the same side mirrored to the camera's side; a light from the
 *     camera's side is the key, and the rim comes from directly opposite it (behind, the other side);
 *     a light from straight above (no direction around up) takes the camera's direction turned
 *     CHAR_PBR_KEY_SIDE_MAX to its left;
 *   - the key is kept within CHAR_PBR_KEY_SIDE_MAX of the camera's direction around up and
 *     CHAR_PBR_KEY_EL_MIN-MAX above the horizon; the fill is the key mirrored across the camera's
 *     direction, CHAR_PBR_FILL_EL high; the rim CHAR_PBR_RIM_EL high;
 *   - weights CHAR_PBR_AMB, and CHAR_PBR_KEY / FILL / RIM x strength; norm = 1 / the mean, over a
 *     fixed set of unit normals spread evenly (cosine-weighted) over the hemisphere facing the camera,
 *     of amb x mix(SKY_LOW, 1, (1 + n.up) / 2) + wkey max(n.key, 0) + wfill max(n.fill, 0) (the rim is
 *     an accent on the silhouette, outside the mean).
 * Returns 0, or -1 (out unchanged) for unusable rows. */
int char_pbr_lights(const float *sun, const float rows[3][3], float strength, CharPbrLights *out);

/* ---- Authored normals ----
 * The view-space unit normals (3 floats each, into out) of nv skinned character vertices as the
 * title's vsCharacter program places them (geom.h geom_skin3: bone k of a vertex adds weight w[k]
 * times the 3 x 4 rows c[idx[k] + pal_base ..], c index 0 = c-96), through the world-view rows wvp
 * (c69-c72; char_pbr_view_rows): n_view = rows (sum_k w[k] R_k) n, normalised. Inputs as the draw's
 * streams: the normal (its type, first vertex, stride), the bone indices and the weights (geom.h
 * GEOM_* types). A vertex whose normal comes out degenerate gets (0, 0, 1). Returns 0, or -1 for
 * unusable rows or no vertex (out unchanged). */
int char_pbr_skin_normals(const float (*c)[4], int pal_base, const float wvp[4][4], uint32_t nrm_type, const uint8_t *nrm,
                          uint32_t nrm_stride, uint32_t idx_type, const uint8_t *idx, uint32_t idx_stride, uint32_t w_type,
                          const uint8_t *w, uint32_t w_stride, uint32_t nv, float *out);

#endif
