/* --rt-shadows (docs/RT_SHADOWS.md): the lamp character shadows of
 * --lamp-shadows traced with Vulkan ray queries against the frame's characters, in the 64-bit render
 * helper (--render-process helper) on a device with VK_KHR_ray_query and VK_KHR_acceleration_structure.
 * Without it (flag off, the in-process 32-bit renderer, a device without ray tracing, or
 * `xbctl opt rt-shadows 0`) the lamp shadows are the height-field march through the title's shadow map,
 * exactly as before.
 *
 * The renderer's side (activation, the reason line, the lights, the acceleration structure's input and
 * the light jitter) is header-only: vk_renderer.cpp uses it in both renderer builds and the tests
 * check it without a GPU. rt_shadows.c holds the game side (the option, clip_to_world). */
#ifndef RT_SHADOWS_H
#define RT_SHADOWS_H

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "renderer.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int on;     /* --rt-shadows (a start option: the renderer decides at its init) */
    int live;   /* `xbctl opt rt-shadows 0|1`: 0 sends no frame, so the march draws (A/B of one frame) */
} RtShadowConfig;
#define RT_SHADOWS_DEFAULTS {0, 1}
/* --rt-shadows / --no-rt-shadows: 1 (consumed), 0 not ours. */
int rt_shadows_arg(RtShadowConfig *c, const char *opt);

/* The camera's clip (x, y, w, 1) -> world rows from its world-view-projection rows (the title's
 * c69-c72, clip = wvp (x, y, z, 1)); 0, or -1 when the x, y, w rows are singular. */
int rt_clip_to_world(const float wvp[4][4], float out[3][4]);

/* The world position of the clip-space position c (x, y, z, w; z unused). Also what
 * shaders/rt_verts.comp does to each character vertex. */
static inline void rt_clip_apply(const float m[3][4], const float *c, float out[3]) {
    for (int i = 0; i < 3; i++) out[i] = m[i][0] * c[0] + m[i][1] * c[1] + m[i][2] * c[3] + m[i][3];
}

/* Whether the game sends this frame's renderer_rt_frame (and flags its characters RENDERER_RT_CASTER):
 * the option and its live switch, the renderer has it (renderer_rt_shadows_on), lamp shadow lights
 * this frame and a camera to take the characters to the world. */
static inline int rt_shadows_frame(const RtShadowConfig *c, int renderer_on, int lights, int has_camera) {
    return c->on && c->live && renderer_on && lights > 0 && has_camera;
}

/* ---- the renderer's side ---- */

#define RT_VK_VERSION(a, b, c) (((uint32_t)(a) << 22) | ((uint32_t)(b) << 12) | (uint32_t)(c))
typedef struct {
    int want;          /* RendererConfig.rt_shadows */
    int bits64;        /* a 64-bit renderer (the render helper): the i386 driver has no ray tracing */
    int lamp_shadow;   /* RendererConfig.lamp_shadow: the rays replace its march */
    uint32_t loader;   /* vkEnumerateInstanceVersion (0: a 1.0 loader) */
    uint32_t api;      /* the device's apiVersion */
    int ray_query, accel, deferred, bda;   /* extensions with their feature bits (bda: Vulkan 1.2's bufferDeviceAddress) */
} RtCaps;
enum {
    RT_OFF_NOT_ASKED,
    RT_ON,
    RT_OFF_32BIT,
    RT_OFF_LAMP_SHADOWS,
    RT_OFF_LOADER,
    RT_OFF_API,
    RT_OFF_ACCEL,
    RT_OFF_RAY_QUERY,
    RT_OFF_EXTS,
    RT_OFF_SETUP,   /* the device has it, but creating the device or the resources failed */
    RT_REASON_COUNT
};
/* RT_ON, or the first reason it is off (in the order the user can act on). */
static inline int rt_shadows_decide(const RtCaps *c) {
    if (!c->want) return RT_OFF_NOT_ASKED;
    if (!c->bits64) return RT_OFF_32BIT;
    if (!c->lamp_shadow) return RT_OFF_LAMP_SHADOWS;
    if (c->loader < RT_VK_VERSION(1, 2, 0)) return RT_OFF_LOADER;
    if ((c->api & ~0xfffu) < RT_VK_VERSION(1, 2, 0)) return RT_OFF_API;
    if (!c->accel) return RT_OFF_ACCEL;
    if (!c->ray_query) return RT_OFF_RAY_QUERY;
    if (!c->bda || !c->deferred) return RT_OFF_EXTS;
    return RT_ON;
}
static inline const char *rt_shadows_reason(int r) {
    static const char *const t[RT_REASON_COUNT] = {
        "not asked for (--rt-shadows)",
        "ray-query lamp character shadows",
        "the in-process renderer is 32-bit and the i386 Vulkan drivers have no ray tracing: use --render-process helper",
        "it needs --lamp-shadows (the rays replace its march)",
        "the Vulkan loader is older than 1.2",
        "the device's Vulkan is older than 1.2",
        "the device has no VK_KHR_acceleration_structure",
        "the device has no VK_KHR_ray_query",
        "the device lacks buffer device addresses or VK_KHR_deferred_host_operations",
        "setting up the acceleration structures failed",
    };
    return r >= 0 && r < RT_REASON_COUNT ? t[r] : "?";
}
/* The startup line: "[rt-shadows] on: ray-query lamp character shadows on <device>" or
 * "[rt-shadows] off: <reason>; the height-field march stays" (without the march's clause when there
 * are no lamp shadows; truncated to cap, always terminated). */
static inline char *rt_shadows_line(char *out, size_t cap, int r, const char *device) {
    if (!cap) return out;
    if (r == RT_ON) snprintf(out, cap, "[rt-shadows] on: %s on %s", rt_shadows_reason(r), device ? device : "?");
    else snprintf(out, cap, "[rt-shadows] off: %s%s", rt_shadows_reason(r),
                  r == RT_OFF_LAMP_SHADOWS || r == RT_OFF_NOT_ASKED ? "" : "; the height-field march stays");
    return out;
}

/* The lights the rays go to (bit i = light i of RLampShadows.l): those with a weight and a radius,
 * the first RENDERER_LAMP_SHADOW_MAX. */
static inline uint32_t rt_shadows_lamps(const RLampShadowLight *l, uint32_t n) {
    uint32_t m = 0;
    for (uint32_t i = 0; l && i < n && i < RENDERER_LAMP_SHADOW_MAX; i++)
        if (l[i].weight > 1e-3f && l[i].radius > 0) m |= 1u << i;
    return m;
}

/* The acceleration structure's input: the frame's caster draws (RENDERER_RT_CASTER) as one triangle
 * list over a compact vertex array. Each draw's vertices from its first up to its largest index are
 * copied (rt_verts.comp: through clip_to_world) to the compact array at dst_first; its triangles,
 * rebased there, are appended to idx (degenerate ones dropped). A draw that does not fit in the
 * capacities is left out whole (dropped counts its triangles). */
typedef struct {
    uint32_t src_first, count, dst_first;   /* frame vertices src_first.. -> compact vertices dst_first.. */
} RtDrawRange;
typedef struct {
    uint32_t *idx;
    uint32_t idx_cap, ni;
    RtDrawRange *draws;
    uint32_t draw_cap, ndraws;
    uint32_t nv, nv_cap;
    uint32_t dropped;   /* triangles left out */
} RtBlasInput;
static inline void rt_blas_begin(RtBlasInput *b, uint32_t *idx, uint32_t idx_cap, RtDrawRange *draws, uint32_t draw_cap, uint32_t nv_cap) {
    memset(b, 0, sizeof *b);
    b->idx = idx;
    b->idx_cap = idx_cap;
    b->draws = draws;
    b->draw_cap = draw_cap;
    b->nv_cap = nv_cap;
}
/* A draw of ni indices relative to frame vertex first: the triangles added. */
static inline uint32_t rt_blas_add(RtBlasInput *b, uint32_t first, const uint32_t *idx, uint32_t ni) {
    ni -= ni % 3;
    if (!ni) return 0;
    uint32_t top = 0;
    for (uint32_t i = 0; i < ni; i++) top = idx[i] > top ? idx[i] : top;
    const uint32_t count = top + 1;
    if (b->ndraws >= b->draw_cap || count > b->nv_cap - b->nv || ni > b->idx_cap - b->ni) {
        b->dropped += ni / 3;
        return 0;
    }
    const uint32_t base = b->nv;
    uint32_t tris = 0;
    for (uint32_t i = 0; i < ni; i += 3) {
        const uint32_t a = idx[i], c = idx[i + 1], d = idx[i + 2];
        if (a == c || c == d || a == d) {
            b->dropped++;
            continue;
        }
        b->idx[b->ni++] = a + base;
        b->idx[b->ni++] = c + base;
        b->idx[b->ni++] = d + base;
        tris++;
    }
    RtDrawRange *r = &b->draws[b->ndraws++];
    r->src_first = first;
    r->count = count;
    r->dst_first = base;
    b->nv += count;
    return tris;
}

/* The light sample of frame f (TAA accumulates the frames): a point of the unit disk from the R2
 * sequence, the same for a frame number every time; the shader turns it per pixel and scales it by
 * the light's size (RT_LIGHT_SIZE) around the light. Repeats every RT_JITTER_PERIOD frames. */
#define RT_JITTER_PERIOD 64
#define RT_LIGHT_SIZE 0.35f   /* world units: the radius of a lamp's glowing part the soft edge comes from */
static inline void rt_shadows_jitter(uint32_t f, float out[2]) {
    const double n = (double)(f % RT_JITTER_PERIOD) + 1.0;
    double u = 0.5 + 0.7548776662466927 * n, v = 0.5 + 0.5698402909980532 * n;
    u -= (double)(long long)u;
    v -= (double)(long long)v;
    const double r = sqrt(u), a = 6.283185307179586 * v;
    out[0] = (float)(r * cos(a));
    out[1] = (float)(r * sin(a));
}

#ifdef __cplusplus
}
#endif
#endif
