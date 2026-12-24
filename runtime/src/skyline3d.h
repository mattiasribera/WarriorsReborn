/* --skyline-3d (needs --sky-hd): the procedural New York skyline that
 * replaces the title's flat skyline backdrop. This header holds what the renderer (which builds the
 * mesh once, at renderer_init) and the runtime (sky.c: placement and the frame's parameters) share:
 * the mesh's design space, its deterministic generator, and the lit-window rule that
 * shaders/skyline3d.frag mirrors. Header-only and C/C++-compatible (static functions), so the
 * renderer builds (in-process and the render64 helper) need no extra source file.
 *
 * Design space: metres, z up, the ground at z = 0, the city centred on the origin. Four rings of
 * buildings (layers) at increasing distance from the centre, from SKY3D_REF_RADIUS outwards, so
 * that a camera moving inside the ring sees the near rings shift more than the far ones (parallax).
 * Each building is one to four stacked boxes (setbacks), some with a water tower, the tallest
 * (landmark towers) with a spire and a red beacon; the far ring has one suspension-bridge-like
 * silhouette (two towers, a deck and stepped cables). The runtime scales the design space to the
 * level (sky.h sky_city_build). */
#ifndef SKYLINE3D_H
#define SKYLINE3D_H
#include <stdint.h>
#include <math.h>

/* One vertex of the mesh: design position, facade coordinates in design metres (u across the face
 * from its left edge, v = height above the ground; the window grid) and the id: building, face kind
 * and layer (SKY3D_ID). 24 bytes. */
typedef struct {
    float x, y, z;
    float u, v;
    uint32_t id;
} Sky3dVertex;

#define SKY3D_LAYERS 4
#define SKY3D_REF_RADIUS 420.0f       /* design metres: the inner radius of layer 0 */
#define SKY3D_REF_HEIGHT_RATIO 0.33f  /* layer 0's tallest ordinary building over SKY3D_REF_RADIUS */
#define SKY3D_SINK 40.0f              /* the boxes start this far below the ground (uneven levels) */
#define SKY3D_OUTER_RADIUS 2100.0f    /* no geometry beyond this distance from the centre */
#define SKY3D_MAX_BUILDINGS 420u
#define SKY3D_MAX_BOXES 1700u
#define SKY3D_MAX_VERTS (SKY3D_MAX_BOXES * 20u)
#define SKY3D_MAX_INDICES (SKY3D_MAX_BOXES * 30u)
#define SKY3D_SEED 0x4E59u             /* the one city every level shows */

/* Face kinds (SKY3D_FACE): walls 0-3 carry windows, roofs none; beacons glow red; plain faces
 * (bridge, water towers, spires) are bare. */
enum { SKY3D_FACE_WALL = 0, SKY3D_FACE_ROOF = 4, SKY3D_FACE_BEACON = 5, SKY3D_FACE_PLAIN = 6 };
#define SKY3D_ID(b, face, layer) ((uint32_t)(b) | (uint32_t)(face) << 16 | (uint32_t)(layer) << 20)
#define SKY3D_BUILDING(id) ((id) & 0xFFFFu)
#define SKY3D_FACE(id) ((id) >> 16 & 15u)
#define SKY3D_LAYER(id) ((id) >> 20 & 3u)

/* Layer rings in design metres: radius range of the building centres, height range, width range
 * (across, facing the centre), and the share of buildings that are landmark towers. */
typedef struct {
    float r_min, r_max, h_min, h_max, w_min, w_max, landmarks;
} Sky3dLayer;
static const Sky3dLayer sky3d_layers[SKY3D_LAYERS] = {
    {420.0f, 500.0f, 30.0f, 140.0f, 24.0f, 52.0f, 0.0f},
    {640.0f, 780.0f, 45.0f, 200.0f, 30.0f, 64.0f, 0.0f},
    {1000.0f, 1220.0f, 60.0f, 270.0f, 36.0f, 80.0f, 0.035f},
    {1600.0f, 1950.0f, 50.0f, 230.0f, 50.0f, 110.0f, 0.0f},
};
#define SKY3D_LANDMARK_MIN 330.0f
#define SKY3D_LANDMARK_MAX 420.0f

/* Window grid (design metres before sky_city_build's scale, world units after): a cell per floor and
 * bay, the window inside it; no windows under SKY3D_WINDOW_MIN_V (the street level). */
#define SKY3D_CELL_U 3.4f
#define SKY3D_CELL_V 3.6f
#define SKY3D_WINDOW_MIN_V 6.0f

/* The hash of shaders/sky_common.glsl (sky_hash, sky_hash3, sky_u01), bit for bit. */
static inline uint32_t sky3d_hash(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}
static inline uint32_t sky3d_hash3(int32_t x, int32_t y, int32_t z) {
    return sky3d_hash((uint32_t)x * 0x8da6b343u ^ (uint32_t)y * 0xd8163841u ^ (uint32_t)z * 0xcb1ab31fu);
}
static inline float sky3d_u01(uint32_t h) { return (float)(h >> 8) * (1.0f / 16777216.0f); }

/* The lit-window rule (shaders/skyline3d.frag mirrors it): a building lights a share of its windows
 * (8-58 %, office towers more), a quarter of its floors are mostly dark (a fifth of their share), and
 * each window (building, face, column, row) is lit when its hash falls under share x windows (0-1,
 * the frame's scale: fewer in the rain). Rows under SKY3D_WINDOW_MIN_V are never lit (the caller
 * passes the row's base height). */
static inline float sky3d_building_share(uint32_t building) {
    const float s = sky3d_u01(sky3d_hash(building * 0x9E3779B1u ^ 0x51u));
    return 0.08f + 0.5f * s * sqrtf(s);
}
static inline int sky3d_window_lit(uint32_t building, uint32_t face, int32_t col, int32_t row, float windows) {
    if ((float)row * SKY3D_CELL_V < SKY3D_WINDOW_MIN_V || face > 3u) return 0;
    float share = sky3d_building_share(building);
    if (sky3d_u01(sky3d_hash3((int32_t)building, row, 0x2D)) < 0.25f) share *= 0.2f;
    return sky3d_u01(sky3d_hash3((int32_t)building, (int32_t)(face * 4096u) + col, row)) < share * windows;
}

/* What sky3d_generate built. */
typedef struct {
    uint32_t nv, ni, buildings, boxes;
    uint32_t layer_buildings[SKY3D_LAYERS];
    float layer_r_min[SKY3D_LAYERS], layer_r_max[SKY3D_LAYERS];   /* distance of any vertex from the centre (xy) */
    float top;                                                    /* the highest vertex (design metres) */
    uint32_t landmarks, bridges;
} Sky3dMeshInfo;

typedef struct {
    Sky3dVertex *v;
    uint32_t *idx;
    uint32_t vcap, icap;
    Sky3dMeshInfo *info;
    int full;
} Sky3dCtx;

/* One box: centre (cx, cy), facing the city centre along (dx, dy) (unit), half width hw across,
 * half depth hd along it, from z0 to z1; walls with windows unless face_kind is given (>= 0). */
static inline void sky3d_box(Sky3dCtx *c, float cx, float cy, float dx, float dy, float hw, float hd, float z0, float z1, uint32_t building,
                             int face_kind, uint32_t layer) {
    if (c->full || c->info->boxes >= SKY3D_MAX_BOXES || c->info->nv + 20u > c->vcap || c->info->ni + 30u > c->icap) {
        c->full = 1;
        return;
    }
    /* corners counter-clockwise seen from above: front-left, front-right, back-right, back-left; the
     * front faces the centre (-d), "across" is t = (-dy, dx). */
    const float tx = -dy, ty = dx;
    float px[4], py[4];
    const float sx[4] = {-1.0f, 1.0f, 1.0f, -1.0f}, sd[4] = {-1.0f, -1.0f, 1.0f, 1.0f};
    for (int k = 0; k < 4; k++) {
        px[k] = cx + tx * hw * sx[k] + dx * hd * sd[k];
        py[k] = cy + ty * hw * sx[k] + dy * hd * sd[k];
    }
    const float len[4] = {2 * hw, 2 * hd, 2 * hw, 2 * hd};
    Sky3dMeshInfo *in = c->info;
    for (int f = 0; f < 5; f++) {
        const uint32_t base = in->nv;
        Sky3dVertex *o = c->v + base;
        const uint32_t kind = face_kind >= 0 ? (uint32_t)face_kind : f < 4 ? (uint32_t)f : (uint32_t)SKY3D_FACE_ROOF;
        const uint32_t id = SKY3D_ID(building, kind, layer);
        if (f < 4) {
            const int a = f, b = (f + 1) & 3;
            const float xs[4] = {px[a], px[b], px[b], px[a]}, ys[4] = {py[a], py[b], py[b], py[a]};
            const float zs[4] = {z0, z0, z1, z1}, us[4] = {0, len[f], len[f], 0};
            for (int k = 0; k < 4; k++) {
                o[k].x = xs[k];
                o[k].y = ys[k];
                o[k].z = zs[k];
                o[k].u = us[k];
                o[k].v = zs[k];
                o[k].id = id;
            }
        } else {
            for (int k = 0; k < 4; k++) {
                o[k].x = px[k];
                o[k].y = py[k];
                o[k].z = z1;
                o[k].u = 0;
                o[k].v = z1;
                o[k].id = id;
            }
        }
        uint32_t *ix = c->idx + in->ni;
        ix[0] = base;
        ix[1] = base + 1;
        ix[2] = base + 2;
        ix[3] = base;
        ix[4] = base + 2;
        ix[5] = base + 3;
        in->nv += 4;
        in->ni += 6;
    }
    in->boxes++;
    /* extents */
    for (int k = 0; k < 4; k++) {
        const float r = sqrtf(px[k] * px[k] + py[k] * py[k]);
        if (r < in->layer_r_min[layer]) in->layer_r_min[layer] = r;
        if (r > in->layer_r_max[layer]) in->layer_r_max[layer] = r;
    }
    if (z1 > in->top) in->top = z1;
}

/* A random number in [a, b) from the building's stream (state advanced). */
static inline float sky3d_rand(uint32_t *st, float a, float b) {
    *st = sky3d_hash(*st + 0x9E3779B9u);
    return a + (b - a) * sky3d_u01(*st);
}

/* One building of a layer at azimuth ang (radians), centre radius r, width w. */
static inline void sky3d_building(Sky3dCtx *c, uint32_t layer, uint32_t b, float ang, float r, float w, uint32_t *st) {
    const Sky3dLayer *L = &sky3d_layers[layer];
    const float dx = cosf(ang), dy = sinf(ang), cx = r * dx, cy = r * dy;
    const float depth = w * sky3d_rand(st, 0.6f, 1.1f);
    const int landmark = sky3d_rand(st, 0, 1) < L->landmarks;
    float h;
    if (landmark) {
        h = sky3d_rand(st, SKY3D_LANDMARK_MIN, SKY3D_LANDMARK_MAX);
        c->info->landmarks++;
    } else {
        const float u = sky3d_rand(st, 0, 1);
        h = L->h_min + (L->h_max - L->h_min) * u * u;   /* mostly low and mid-rise, a few tall */
    }
    /* Setbacks: each tier narrower, the tiers splitting the height. */
    const int tiers = landmark ? 4 : h > 0.75f * L->h_max ? 3 : h > 0.45f * L->h_max ? 2 : 1;
    float z = -SKY3D_SINK, hw = 0.5f * w, hd = 0.5f * depth;
    for (int t = 0; t < tiers; t++) {
        const float top = t == tiers - 1 ? h : h * (landmark ? 0.5f + 0.15f * (float)t : sky3d_rand(st, 0.55f, 0.8f) + 0.1f * (float)t);
        if (top <= z + 4.0f) break;
        sky3d_box(c, cx, cy, dx, dy, hw, hd, z, top, b, -1, layer);
        z = top;
        hw *= landmark ? 0.78f : sky3d_rand(st, 0.62f, 0.85f);
        hd *= landmark ? 0.78f : sky3d_rand(st, 0.62f, 0.85f);
    }
    if (landmark) {   /* spire and beacon */
        const float sp = sky3d_rand(st, 40.0f, 75.0f), sw = 0.12f * hw + 0.6f;
        sky3d_box(c, cx, cy, dx, dy, sw, sw, z, z + sp, b, SKY3D_FACE_PLAIN, layer);
        sky3d_box(c, cx, cy, dx, dy, 1.6f, 1.6f, z + sp, z + sp + 3.2f, b, SKY3D_FACE_BEACON, layer);
    } else if (layer < 2 && h < 120.0f && sky3d_rand(st, 0, 1) < 0.3f) {   /* a water tower on the roof */
        const float off = sky3d_rand(st, -0.5f, 0.5f) * hw;
        sky3d_box(c, cx - dy * off, cy + dx * off, dx, dy, 3.2f, 3.2f, z + 2.5f, z + 10.0f, b, SKY3D_FACE_PLAIN, layer);
    } else if (h > 0.8f * L->h_max && sky3d_rand(st, 0, 1) < 0.5f) {   /* an antenna with a beacon */
        const float an = sky3d_rand(st, 15.0f, 35.0f);
        sky3d_box(c, cx, cy, dx, dy, 0.7f, 0.7f, z, z + an, b, SKY3D_FACE_PLAIN, layer);
        sky3d_box(c, cx, cy, dx, dy, 1.3f, 1.3f, z + an, z + an + 2.6f, b, SKY3D_FACE_BEACON, layer);
    }
}

/* A suspension-bridge-like silhouette across azimuth ang at radius r: two towers 2 x half apart
 * (along the tangent), a deck between and beyond them, and stepped cables sagging from tower top
 * to deck between the towers. */
static inline void sky3d_bridge(Sky3dCtx *c, uint32_t layer, uint32_t b, float ang, float r) {
    const float dx = cosf(ang), dy = sinf(ang), tx = -dy, ty = dx, cx = r * dx, cy = r * dy;
    const float half = 260.0f, tower = 135.0f, deck = 42.0f;
    for (int s = -1; s <= 1; s += 2) {
        const float x = cx + tx * half * (float)s, y = cy + ty * half * (float)s;
        sky3d_box(c, x, y, dx, dy, 7.0f, 9.0f, -SKY3D_SINK, tower, b, SKY3D_FACE_PLAIN, layer);
    }
    /* the deck: three spans along the tangent (side, main, side) */
    const float ends[4] = {-1.75f * half, -half, half, 1.75f * half};
    for (int k = 0; k < 3; k++) {
        const float m = 0.5f * (ends[k] + ends[k + 1]), hl = 0.5f * (ends[k + 1] - ends[k]);
        /* a box whose "across" is the tangent: facing direction (dx, dy), half width hl */
        sky3d_box(c, cx + tx * m, cy + ty * m, dx, dy, hl, 10.0f, deck - 5.0f, deck, b, SKY3D_FACE_PLAIN, layer);
    }
    /* main cable: 12 steps across the main span, a parabola from the tower tops down to the deck */
    const int steps = 12;
    for (int k = 0; k < steps; k++) {
        const float t0 = -1.0f + 2.0f * (float)k / (float)steps, t1 = -1.0f + 2.0f * (float)(k + 1) / (float)steps, tm = 0.5f * (t0 + t1);
        const float z = deck + 4.0f + (tower - deck - 6.0f) * tm * tm;
        const float m = half * tm, hl = half * (t1 - t0) * 0.5f;
        sky3d_box(c, cx + tx * m, cy + ty * m, dx, dy, hl, 1.2f, z - 1.6f, z + 1.6f, b, SKY3D_FACE_PLAIN, layer);
    }
    c->info->bridges++;
}

/* Builds the city into v (vcap vertices) and idx (icap indices, triangle list, 32-bit): the same
 * mesh for the same seed, never more than SKY3D_MAX_BOXES boxes (SKY3D_MAX_VERTS vertices,
 * SKY3D_MAX_INDICES indices) or SKY3D_MAX_BUILDINGS buildings. Returns 0, or -1 when the buffers
 * filled up before the city was complete (what fit is kept: info->nv, info->ni). */
static inline int sky3d_generate(uint32_t seed, Sky3dVertex *v, uint32_t vcap, uint32_t *idx, uint32_t icap, Sky3dMeshInfo *info) {
    Sky3dMeshInfo in;
    uint32_t i;
    in.nv = in.ni = in.buildings = in.boxes = in.landmarks = in.bridges = 0;
    in.top = 0;
    for (i = 0; i < SKY3D_LAYERS; i++) {
        in.layer_buildings[i] = 0;
        in.layer_r_min[i] = 1e30f;
        in.layer_r_max[i] = 0;
    }
    Sky3dCtx c;
    c.v = v;
    c.idx = idx;
    c.vcap = vcap;
    c.icap = icap;
    c.info = &in;
    c.full = 0;
    const float two_pi = 6.28318531f;
    for (uint32_t layer = 0; layer < SKY3D_LAYERS && !c.full; layer++) {
        const Sky3dLayer *L = &sky3d_layers[layer];
        uint32_t st = sky3d_hash(seed * 0x632BE5ABu ^ (layer + 1u) * 0x85EBCA6Bu);
        const float start = sky3d_rand(&st, 0, two_pi);
        const int has_bridge = layer == SKY3D_LAYERS - 1;
        const float bridge_at = has_bridge ? start + sky3d_rand(&st, 0, two_pi) : 0.0f;
        float a = 0;
        while (a < two_pi && !c.full && in.buildings < SKY3D_MAX_BUILDINGS) {
            uint32_t bs = sky3d_hash(st ^ in.buildings * 0x27D4EB2Fu);
            st = sky3d_hash(st + 0x165667B1u);
            const float r = sky3d_rand(&bs, L->r_min, L->r_max), w = sky3d_rand(&bs, L->w_min, L->w_max);
            /* gap to the next building: mostly tight, now and then a wide break (a park, the river) */
            const float g = sky3d_rand(&bs, 0, 1) < 0.07f ? sky3d_rand(&bs, 2.0f, 5.0f) * w : sky3d_rand(&bs, 0.1f, 0.7f) * w;
            const float ang = start + a + 0.5f * w / r;
            /* leave the bridge's azimuth to the bridge (about +-0.3 rad at the far ring) */
            float dang = ang - bridge_at;
            dang -= two_pi * floorf(dang / two_pi + 0.5f);
            if (has_bridge && fabsf(dang) < 0.3f) {
                a += (w + g) / r;
                continue;
            }
            sky3d_building(&c, layer, in.buildings, ang, r, w, &bs);
            if (c.full) break;
            in.buildings++;
            in.layer_buildings[layer]++;
            a += (w + g) / r;
        }
        if (has_bridge && !c.full && in.buildings < SKY3D_MAX_BUILDINGS) {
            sky3d_bridge(&c, layer, in.buildings, bridge_at, L->r_min - 60.0f);
            if (!c.full) in.buildings++;
        }
    }
    if (info) *info = in;
    return c.full ? -1 : 0;
}
#endif
