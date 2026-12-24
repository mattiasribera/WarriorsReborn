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
#include <stdlib.h>
#include <string.h>
#include "renderer.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int on;     /* --rt-shadows (a start option: the renderer decides at its init) */
    int live;   /* `xbctl opt rt-shadows 0|1`: 0 sends no frame, so the march draws (A/B of one frame) */
    int world;        /* --rt-world-shadows on|off (phase 2, default off): buildings and scenery in the rays too */
    int world_live;   /* `xbctl opt rt-world-shadows 0|1`: 0 sends no world, so the frame is as without it */
    int refl;         /* --rt-reflections (docs/RT_REFLECTIONS.md, default off): wet ground and glass reflect by rays too */
    int refl_live;    /* `xbctl opt rt-reflections 0|1`: 0 sends no reflection frame, so the reflections are screen-space only */
} RtShadowConfig;
#define RT_SHADOWS_DEFAULTS {0, 1, 0, 1, 0, 1}
/* --rt-shadows / --no-rt-shadows (1 consumed), --rt-reflections / --no-rt-reflections (1 consumed),
 * --rt-world-shadows on|off (2 consumed, val its value);
 * 0 not ours, -1 an invalid or missing value. */
int rt_shadows_arg(RtShadowConfig *c, const char *opt, const char *val);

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

/* Whether the game sends this frame's world (RRtFrame.world) and flags its opaque world draws
 * RENDERER_RT_WORLD: --rt-shadows and --rt-world-shadows on with both live switches, the renderer
 * traces (renderer_rt_shadows_on) and a camera. Independent of the lamp lights: the sun's rays need
 * none. */
static inline int rt_world_frame(const RtShadowConfig *c, int renderer_on, int has_camera) {
    return c->on && c->live && c->world && c->world_live && renderer_on && has_camera;
}

/* Whether the game sends this frame's renderer_rt_frame for --rt-reflections (RRtFrame.refl: the
 * characters flagged RENDERER_RT_CASTER and the world RENDERER_RT_WORLD, even without lamp lights or
 * --rt-world-shadows): --rt-shadows and --rt-reflections with both live switches, the renderer traces
 * (renderer_rt_shadows_on), the frame reflects (wet ground or glass) and a camera. */
static inline int rt_refl_frame(const RtShadowConfig *c, int renderer_on, int reflecting, int has_camera) {
    return c->on && c->live && c->refl && c->refl_live && renderer_on && reflecting && has_camera;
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

/* The startup line of --rt-world-shadows (NULL when it was not asked for): on with the lamp rays
 * (rt_reason RT_ON), otherwise off as they are. */
static inline char *rt_world_line(char *out, size_t cap, int want, int rt_reason) {
    if (!want || !cap) return NULL;
    if (rt_reason == RT_ON) snprintf(out, cap, "[rt-shadows] world: on: buildings and scenery cast ray-traced sun and lamp shadows");
    else snprintf(out, cap, "[rt-shadows] world: off: --rt-shadows is off; the world shadows stay as they are");
    return out;
}

/* ---- --rt-reflections (docs/RT_REFLECTIONS.md): the wet ground's and the glass's reflections ----
 *
 * The stochastic screen-space reflections' rays (--reflections sssr, shaders/wet.frag) that find
 * nothing trusted on screen go on as ray queries against the same top level as the shadows: the
 * characters (mask 1) and the world (mask 2, kept as for --rt-world-shadows). */
/* The world's bottom level is kept for the shadows' world rays or for the reflections. */
static inline int rt_world_wanted(int world_shadows, int reflections) { return world_shadows || reflections; }
/* The shadows test the world only when --rt-world-shadows asked for it (the reflections alone may
 * have put it in the structure). */
static inline int rt_world_shadow_rays(int world_in_structure, int world_shadows) { return world_in_structure && world_shadows; }
enum {
    RT_REFL_NOT_ASKED,
    RT_REFL_ON,
    RT_REFL_OFF_RT,     /* the rays are off (rt_shadows_decide's reason) */
    RT_REFL_OFF_WET,    /* no wet ground pass (nothing reflects) */
    RT_REFL_OFF_SSSR,   /* the classic reflections: the rays continue SSSR's */
    RT_REFL_OFF_SETUP,  /* the ray-query wet pipeline or its descriptors could not be made */
    RT_REFL_REASON_COUNT
};
/* RT_REFL_ON, or the first reason it is off: want (RendererConfig.rt_reflections), rt_reason
 * (rt_shadows_decide or RT_OFF_SETUP), the wet pass exists (wet), runs SSSR (sssr), and its ray-query
 * pipeline was made (setup). */
static inline int rt_refl_decide(int want, int rt_reason, int sssr, int wet, int setup) {
    if (!want) return RT_REFL_NOT_ASKED;
    if (rt_reason != RT_ON) return RT_REFL_OFF_RT;
    if (!wet) return RT_REFL_OFF_WET;
    if (!sssr) return RT_REFL_OFF_SSSR;
    if (!setup) return RT_REFL_OFF_SETUP;
    return RT_REFL_ON;
}
/* The startup line (NULL when not asked for): "[rt-reflections] on: ... on <device>" or
 * "[rt-reflections] off: <why>; the screen-space reflections stay as they are". */
static inline char *rt_refl_line(char *out, size_t cap, int r, int rt_reason, const char *device) {
    if (r == RT_REFL_NOT_ASKED || !cap) return NULL;
    const char *tail = "; the screen-space reflections stay as they are";
    switch (r) {
    case RT_REFL_ON:
        snprintf(out, cap, "[rt-reflections] on: ray-query reflections of the world and the characters in wet ground and glass on %s", device ? device : "?");
        break;
    case RT_REFL_OFF_RT:
        if (rt_reason == RT_OFF_NOT_ASKED) snprintf(out, cap, "[rt-reflections] off: it needs --rt-shadows (the rays' structures)%s", tail);
        else snprintf(out, cap, "[rt-reflections] off: no ray tracing: %s%s", rt_shadows_reason(rt_reason), tail);
        break;
    case RT_REFL_OFF_WET:
        snprintf(out, cap, "[rt-reflections] off: nothing reflects without the wet ground of --rain-hd or --damp-streets (or --reflections-glass)%s", tail);
        break;
    case RT_REFL_OFF_SSSR:
        snprintf(out, cap, "[rt-reflections] off: it needs --reflections sssr (the rays continue its screen-space rays)%s", tail);
        break;
    default:
        snprintf(out, cap, "[rt-reflections] off: setting up the ray-query wet pass failed%s", tail);
        break;
    }
    return out;
}
/* Mirrored in shaders/wet.frag (RT_REFL): how far a reflection ray goes (world units), where its
 * fade starts (share of the reach), how fast a rough surface's reflection fades with the hit's
 * distance, and the depth tolerance a hit seen on screen must meet (RT_REFL_SEEN + RT_REFL_SEEN_K x
 * its distance). */
#define RT_REFL_REACH 60.0f
#define RT_REFL_FADE_FROM 0.6f
#define RT_REFL_ROUGH_K 0.6f
#define RT_REFL_SEEN 0.25f
#define RT_REFL_SEEN_K 0.04f
/* The hybrid: the screen-space hit s (trusted a, 0-1) where SSSR found one, the ray's hit r
 * (trusted b) for the rest. Returns the combined trust a + (1 - a) b; out is the colour whose
 * weight it is (out x trust = s a + r b (1 - a)); zero when neither found anything. */
static inline float rt_refl_blend(const float s[3], float a, const float r[3], float b, float out[3]) {
    const float wr = (1.0f - a) * b, t = a + wr;
    for (int i = 0; i < 3; i++) out[i] = t > 0 ? (s[i] * a + r[i] * wr) / t : 0.0f;
    return t;
}
static inline float rt_refl_smooth(float e0, float e1, float x) {
    float t = (x - e0) / (e1 - e0);
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return t * t * (3 - 2 * t);
}
/* A ray hit's weight at distance t (reach the ray's length, rough the GGX roughness): whole near the
 * surface, fading out over the last share of the reach, and sooner the rougher the surface (a rough
 * reflection of something far away is a blur that the rest of the wet ground's look already gives). */
static inline float rt_refl_fade(float t, float reach, float rough) {
    return (1.0f - rt_refl_smooth(RT_REFL_FADE_FROM * reach, reach, t)) * expf(-RT_REFL_ROUGH_K * rough * t);
}
/* A hit at view distance d is the surface the screen shows there (screen view distance sd): its
 * colour can be read from the frame; otherwise it is hidden or off screen and gets the hit shading. */
static inline int rt_refl_seen(float d, float sd) { return fabsf(sd - d) <= RT_REFL_SEEN + RT_REFL_SEEN_K * d; }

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
#define RT_SUN_CONE 0.012f    /* radians: --rt-world-shadows' sun or moon, a disk this wide (its jitter: the same sequence) */
#define RT_LAMP_CLEAR 0.5f    /* world units: --rt-world-shadows' lamp rays stop this short of the light (its own fixture) */
static inline void rt_shadows_jitter(uint32_t f, float out[2]) {
    const double n = (double)(f % RT_JITTER_PERIOD) + 1.0;
    double u = 0.5 + 0.7548776662466927 * n, v = 0.5 + 0.5698402909980532 * n;
    u -= (double)(long long)u;
    v -= (double)(long long)v;
    const double r = sqrt(u), a = 6.283185307179586 * v;
    out[0] = (float)(r * cos(a));
    out[1] = (float)(r * sin(a));
}

/* ---- --rt-world-shadows: the world's acceleration structure, cached per level ----
 *
 * The world arrives as the frame's draws in clip space like everything else; the renderer takes the
 * frame's RENDERER_RT_WORLD draws back to the world (rt_clip_apply) and keeps each static mesh it
 * has seen at the same place for RT_WORLD_STABLE frames, so the world's bottom level is built from
 * the kept meshes only when they change (at most once per RT_WORLD_REBUILD_GAP frames), never every
 * frame. A mesh is identified by its indices (rt_world_key) and two anchor vertices (its first and
 * last index's world positions, within RT_WORLD_NEAR: the clip -> world round trip is not exact), so
 * the same mesh drawn elsewhere is another one. A kept mesh whose bounds are fully in the camera's
 * view but that is not drawn for RT_WORLD_GONE frames has gone (a door opened, a car left) and
 * leaves; one out of view stays (it still casts into the view). A level change (RRtFrame.level)
 * empties the cache. Kept triangles are capped (tri_cap); a mesh past it is refused and counted. A
 * failed build stops builds until the next level (the frame then traces the characters only). */
#define RT_WORLD_STABLE 8         /* frames a mesh is seen at one place before it joins */
#define RT_WORLD_GONE 30          /* frames fully in view without its draw before a kept mesh leaves */
#define RT_WORLD_FORGET 240       /* frames without a sighting before a waiting candidate is forgotten */
#define RT_WORLD_REBUILD_GAP 20   /* frames between two builds of the world structure */
#define RT_WORLD_NEAR 0.1f        /* world units: anchors this close are the same place */
enum { RT_WORLD_KNOWN, RT_WORLD_WAIT, RT_WORLD_JOIN, RT_WORLD_FULL };
typedef struct {
    uint64_t key;        /* 0 empty, 1 a removed entry (probing goes on past it) */
    float a0[3], a1[3];  /* the anchors */
    uint32_t seen;       /* frames seen (a candidate) */
    uint32_t last;       /* the frame of its last sighting */
    uint32_t miss;       /* a member: consecutive frames fully in view without its draw */
    uint8_t member, refused;
    uint32_t tris, nv;   /* triangles (a candidate: as seen), vertices (a member) */
    float lo[3], hi[3];  /* a member's bounds */
    float *pos;          /* a member's world positions, nv x 3 */
    uint32_t *idx;       /* its triangles, tris x 3, over pos */
} RtWorldMesh;
typedef struct {
    RtWorldMesh *m;
    uint32_t cap, used, dead;   /* slots (a power of two), live entries, removed entries */
    uint32_t level;
    int has_level;
    uint32_t frame;
    uint32_t members, tris, nv;   /* the kept meshes */
    uint32_t tri_cap;             /* the budget */
    uint32_t refused;             /* meshes refused by the budget (this level) */
    int dirty, built_once, failed;
    uint32_t built_at;
} RtWorldCache;

static inline void rt_world_init(RtWorldCache *c, uint32_t tri_cap) {
    memset(c, 0, sizeof *c);
    c->tri_cap = tri_cap;
}
static inline void rt_world_drop(RtWorldMesh *e) {
    free(e->pos);
    free(e->idx);
    memset(e, 0, sizeof *e);
    e->key = 1;
}
static inline void rt_world_clear(RtWorldCache *c) {
    for (uint32_t i = 0; i < c->cap; i++) {
        free(c->m[i].pos);
        free(c->m[i].idx);
    }
    if (c->m) memset(c->m, 0, (size_t)c->cap * sizeof *c->m);
    c->used = c->dead = c->members = c->tris = c->nv = c->refused = 0;
    c->dirty = 1;
    c->built_once = c->failed = 0;
}
static inline void rt_world_free(RtWorldCache *c) {
    rt_world_clear(c);
    free(c->m);
    const uint32_t cap = c->tri_cap;
    rt_world_init(c, cap);
}
/* A new level (or the first): 1 when level differs from the cache's, which is then emptied. */
static inline int rt_world_level(RtWorldCache *c, uint32_t level) {
    if (c->has_level && c->level == level) return 0;
    rt_world_clear(c);
    c->level = level;
    c->has_level = 1;
    return 1;
}
/* A mesh's key: its triangle list (FNV-1a over the indices and their count); never 0 or 1. */
static inline uint64_t rt_world_key(const uint32_t *idx, uint32_t ni) {
    uint64_t h = 1469598103934665603ull ^ ni;
    for (uint32_t i = 0; i < ni; i++) h = (h ^ idx[i]) * 1099511628211ull;
    return h < 2 ? h + 2 : h;
}
static inline int rt_world_near3(const float *a, const float *b) {
    return fabsf(a[0] - b[0]) <= RT_WORLD_NEAR && fabsf(a[1] - b[1]) <= RT_WORLD_NEAR && fabsf(a[2] - b[2]) <= RT_WORLD_NEAR;
}
/* The entry of key at anchors a0, a1, or NULL; *slot the first free slot of its probe (for an insert). */
static inline RtWorldMesh *rt_world_find(RtWorldCache *c, uint64_t key, const float *a0, const float *a1, uint32_t *slot) {
    *slot = UINT32_MAX;
    if (!c->cap) return NULL;
    for (uint32_t k = 0, i = (uint32_t)(key ^ (key >> 32)) & (c->cap - 1); k < c->cap; k++, i = (i + 1) & (c->cap - 1)) {
        RtWorldMesh *e = &c->m[i];
        if (e->key == 0) {
            if (*slot == UINT32_MAX) *slot = i;
            return NULL;
        }
        if (e->key == 1) {
            if (*slot == UINT32_MAX) *slot = i;
            continue;
        }
        if (e->key == key && rt_world_near3(e->a0, a0) && rt_world_near3(e->a1, a1)) return e;
    }
    return NULL;
}
/* Room for one more entry (rehashed at 5/8 full, removed entries counted). 0, or -1 without memory. */
static inline int rt_world_room(RtWorldCache *c) {
    if (c->cap && (c->used + c->dead + 1) * 8 <= c->cap * 5) return 0;
    uint32_t cap = c->cap ? c->cap : 256;
    while ((c->used + 1) * 8 > cap * 5 / 2) cap *= 2;   /* at most half full after it */
    RtWorldMesh *m = (RtWorldMesh *)calloc(cap, sizeof *m);
    if (!m) return -1;
    for (uint32_t i = 0; i < c->cap; i++) {
        const RtWorldMesh *e = &c->m[i];
        if (e->key < 2) continue;
        uint32_t j = (uint32_t)(e->key ^ (e->key >> 32)) & (cap - 1);
        while (m[j].key) j = (j + 1) & (cap - 1);
        m[j] = *e;
    }
    free(c->m);
    c->m = m;
    c->cap = cap;
    c->dead = 0;
    return 0;
}
/* A sighting in this frame of a mesh of `tris` triangles with key and anchors: RT_WORLD_KNOWN (kept),
 * RT_WORLD_WAIT (a candidate), RT_WORLD_JOIN (its RT_WORLD_STABLE-th frame: the caller adds its
 * geometry with rt_world_join), RT_WORLD_FULL (past the budget, or no memory). */
static inline int rt_world_seen(RtWorldCache *c, uint64_t key, const float *a0, const float *a1, uint32_t tris) {
    uint32_t slot;
    RtWorldMesh *e = rt_world_find(c, key, a0, a1, &slot);
    if (!e) {
        if (rt_world_room(c)) return RT_WORLD_FULL;
        rt_world_find(c, key, a0, a1, &slot);
        if (slot == UINT32_MAX) return RT_WORLD_FULL;
        e = &c->m[slot];
        if (e->key == 1) c->dead--;
        memset(e, 0, sizeof *e);
        e->key = key;
        memcpy(e->a0, a0, sizeof e->a0);
        memcpy(e->a1, a1, sizeof e->a1);
        e->last = c->frame - 1;
        c->used++;
    }
    const int fresh = e->last != c->frame;
    e->last = c->frame;
    if (e->member) {
        e->miss = 0;
        return RT_WORLD_KNOWN;
    }
    if (e->refused) return RT_WORLD_FULL;
    e->tris = tris;
    if (fresh) e->seen++;
    if (e->seen < RT_WORLD_STABLE) return RT_WORLD_WAIT;
    if (tris > c->tri_cap - c->tris) {
        e->refused = 1;
        c->refused++;
        return RT_WORLD_FULL;
    }
    return RT_WORLD_JOIN;
}
/* The geometry of a mesh rt_world_seen asked for: nv world positions (x, y, z) and ni indices over
 * them (degenerate triangles dropped). 0, or -1 when it does not fit the budget or memory. */
static inline int rt_world_join(RtWorldCache *c, uint64_t key, const float *a0, const float *a1, const float *pos, uint32_t nv, const uint32_t *idx,
                                uint32_t ni) {
    uint32_t slot;
    RtWorldMesh *e = rt_world_find(c, key, a0, a1, &slot);
    ni -= ni % 3;
    if (!e || e->member || !nv || ni / 3 > c->tri_cap - c->tris) return -1;
    float *p = (float *)malloc((size_t)nv * 3 * sizeof *p);
    uint32_t *q = (uint32_t *)malloc((size_t)(ni ? ni : 3) * sizeof *q);
    if (!p || !q) {
        free(p);
        free(q);
        return -1;
    }
    memcpy(p, pos, (size_t)nv * 3 * sizeof *p);
    uint32_t n = 0;
    for (uint32_t i = 0; i < ni; i += 3) {
        const uint32_t x = idx[i], y = idx[i + 1], z = idx[i + 2];
        if (x == y || y == z || x == z || x >= nv || y >= nv || z >= nv) continue;
        q[n++] = x;
        q[n++] = y;
        q[n++] = z;
    }
    for (int k = 0; k < 3; k++) e->lo[k] = e->hi[k] = p[k];
    for (uint32_t i = 1; i < nv; i++)
        for (int k = 0; k < 3; k++) {
            const float v = p[3 * i + k];
            e->lo[k] = v < e->lo[k] ? v : e->lo[k];
            e->hi[k] = v > e->hi[k] ? v : e->hi[k];
        }
    e->pos = p;
    e->idx = q;
    e->nv = nv;
    e->tris = n / 3;
    e->member = 1;
    e->miss = 0;
    c->members++;
    c->tris += e->tris;
    c->nv += nv;
    c->dirty = 1;
    return 0;
}
/* Whether the box lo..hi is wholly inside the camera's view (clip = wvp (x, y, z, 1): every corner in
 * front, |x| and |y| within w). */
static inline int rt_world_in_view(const float wvp[4][4], const float lo[3], const float hi[3]) {
    for (int k = 0; k < 8; k++) {
        const float p[3] = {k & 1 ? hi[0] : lo[0], k & 2 ? hi[1] : lo[1], k & 4 ? hi[2] : lo[2]};
        float c[4];
        for (int i = 0; i < 4; i++) c[i] = wvp[i][0] * p[0] + wvp[i][1] * p[1] + wvp[i][2] * p[2] + wvp[i][3];
        if (!(c[3] > 0) || fabsf(c[0]) > c[3] || fabsf(c[1]) > c[3]) return 0;
    }
    return 1;
}
/* After the frame's sightings (wvp: its camera, NULL: none): the kept meshes in view without a draw
 * count towards leaving, stale candidates are forgotten; then the next frame. */
static inline void rt_world_end_frame(RtWorldCache *c, const float (*wvp)[4]) {
    for (uint32_t i = 0; i < c->cap; i++) {
        RtWorldMesh *e = &c->m[i];
        if (e->key < 2 || e->last == c->frame) continue;
        if (e->member) {
            if (!wvp || !rt_world_in_view(wvp, e->lo, e->hi) || ++e->miss < RT_WORLD_GONE) continue;
            c->members--;
            c->tris -= e->tris;
            c->nv -= e->nv;
            c->dirty = 1;
        } else if (c->frame - e->last < RT_WORLD_FORGET)
            continue;
        rt_world_drop(e);
        c->used--;
        c->dead++;
    }
    c->frame++;
}
/* Whether to build the world structure now: the kept meshes changed, the last build is
 * RT_WORLD_REBUILD_GAP frames old (or there was none) and no build failed on this level. With no
 * member left, "building" drops the structure. */
static inline int rt_world_should_build(const RtWorldCache *c) {
    return c->dirty && !c->failed && (c->members || c->built_once) && (!c->built_once || c->frame - c->built_at >= RT_WORLD_REBUILD_GAP);
}
/* The kept meshes as one triangle list: c->nv positions (x, y, z) and the triangles' indices; their
 * triangles. */
static inline uint32_t rt_world_gather(const RtWorldCache *c, float *pos, uint32_t *idx) {
    uint32_t nv = 0, ni = 0;
    for (uint32_t i = 0; i < c->cap; i++) {
        const RtWorldMesh *e = &c->m[i];
        if (e->key < 2 || !e->member) continue;
        memcpy(pos + 3 * (size_t)nv, e->pos, (size_t)e->nv * 3 * sizeof *pos);
        for (uint32_t k = 0; k < 3 * e->tris; k++) idx[ni++] = e->idx[k] + nv;
        nv += e->nv;
    }
    return ni / 3;
}
/* A build was recorded (ok) or could not be (the structures could not be made: no more on this level). */
static inline void rt_world_built(RtWorldCache *c, int ok) {
    c->dirty = 0;
    if (!ok) {
        c->failed = 1;
        return;
    }
    c->built_once = 1;
    c->built_at = c->frame;
}

#ifdef __cplusplus
}
#endif
#endif
