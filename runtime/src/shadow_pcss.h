/* --shadow-pcss: contact-hardening soft shadows for the world shadows
 * (--world-shadows) and the lamp shadows of characters (--lamp-shadows).
 *
 * Off (the default) every pipeline is as without it. On, the shadow edge is sharp where the caster
 * touches the receiver and widens with the distance between them: the world shadow looks for the
 * blockers around the point in the map (a bounded set of taps), estimates the penumbra from the mean
 * receiver-to-blocker distance and filters over a disc of that radius (a bounded set of rotated
 * taps); the lamp shadow's march widens its taps with the distance from the receiver along the ray.
 * The per-pixel rotation is fixed (no frame index), so TAA sees a stable pattern. The ray-traced
 * shadows (--rt-shadows, rt_shadows.c) are a separate path and keep their own jittered soft edge.
 * The shader (geom.frag world_shadow_pcss, lamp_occ_pcss) and these helpers share the constants. */
#ifndef SHADOW_PCSS_H
#define SHADOW_PCSS_H

#define SHADOW_PCSS_SIZE_DEFAULT 1.0f
#define SHADOW_PCSS_SIZE_MIN 0.25f
#define SHADOW_PCSS_SIZE_MAX 4.0f
typedef struct {
    int on;        /* --shadow-pcss / --no-shadow-pcss */
    float size;    /* --shadow-pcss-size F or --shadow-pcss=F: the light's size, 0.25-4 (1 = the default look) */
} ShadowPcssConfig;
#define SHADOW_PCSS_DEFAULTS {0, SHADOW_PCSS_SIZE_DEFAULT}

/* Parses one option (val: the next argument or NULL). Returns the arguments consumed (1 or 2), 0
 * when opt is not a shadow-pcss option, -1 for a missing or out-of-range value (c unchanged). */
int shadow_pcss_arg(ShadowPcssConfig *c, const char *opt, const char *val);

/* Tap bounds, the same constants as geom.frag (PCSS_SEARCH, PCSS_TAPS, PCSS_LAMP_TAPS): the world
 * shadow's blocker search and its filter, and the lamp march's extra taps per step. */
#define SHADOW_PCSS_SEARCH_TAPS 4
#define SHADOW_PCSS_TAPS 16
#define SHADOW_PCSS_LAMP_TAPS 4

/* Penumbra radius per unit of receiver-to-blocker distance (a light about 3.4 degrees across) at
 * size 1; the world shadow's penumbra is clamped to SHADOW_PCSS_WORLD_MAX world units, and to
 * SHADOW_PCSS_MIN_TEXELS..SHADOW_PCSS_MAX_TEXELS map texels (a hard contact is the plain 1 texel
 * filter, a widest penumbra stays inside the blocker search). */
#define SHADOW_PCSS_RATIO 0.06f
#define SHADOW_PCSS_WORLD_MAX 0.6f
#define SHADOW_PCSS_MIN_TEXELS 1.0f
#define SHADOW_PCSS_MAX_TEXELS 16.0f
/* The lamp march's widest tap radius, in texels of the character shadow map, and the radius below
 * which it takes the single tap of the plain march. */
#define SHADOW_PCSS_LAMP_MAX_TEXELS 6.0f
#define SHADOW_PCSS_LAMP_MIN_TEXELS 0.75f

/* The world shadow map's parameters for the shader: penumbra texels per unit of map depth
 * (*per_depth) and the widest penumbra in texels (*max_texels), from the light size (size), the
 * world units per map texel and over the map's whole depth range. Both 0 (PCSS off for the map)
 * without a usable texel or depth. */
static inline void shadow_pcss_world_params(float size, float texel, float depth, float *per_depth, float *max_texels) {
    *per_depth = *max_texels = 0.0f;
    if (!(texel > 0.0f) || !(depth > 0.0f) || !(size > 0.0f)) return;
    float mx = SHADOW_PCSS_WORLD_MAX / texel;
    mx = mx < 2.0f ? 2.0f : mx > SHADOW_PCSS_MAX_TEXELS ? SHADOW_PCSS_MAX_TEXELS : mx;
    *per_depth = SHADOW_PCSS_RATIO * size * depth / texel;
    *max_texels = mx;
}

/* The penumbra radius in map texels of a receiver at map depth zr behind blockers of mean depth
 * zb (the shader's: grows with the distance, 1 texel at contact, at most max_texels). */
static inline float shadow_pcss_penumbra(float per_depth, float max_texels, float zr, float zb) {
    const float d = zr - zb;
    float p = per_depth * (d > 0.0f ? d : 0.0f);
    p = p < SHADOW_PCSS_MIN_TEXELS ? SHADOW_PCSS_MIN_TEXELS : p;
    return p > max_texels ? max_texels : p;
}

#endif
