/* --mesh-pack-lod (src/mesh_lod.h). */
#include "mesh_lod.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

int mesh_lod_parse(MeshLodConfig *c, const char *v) {
    if (!v || !*v) return -1;
    if (!strcmp(v, "off")) {
        c->on = 0;
        return 0;
    }
    if (!strcmp(v, "on")) {
        c->on = 1;
        c->dist = MESH_LOD_DEFAULT_DIST;
        return 0;
    }
    char *end;
    const float d = strtof(v, &end);
    if (*end || !isfinite(d) || d < 0.5f || d > 1000.0f) return -1;
    c->on = 1;
    c->dist = d;
    return 0;
}

float mesh_lod_scaled_dist(float view_dist, float py) {
    if (!(view_dist > 0) || !(py > 0) || !isfinite(view_dist) || !isfinite(py)) return -1;
    return view_dist * MESH_LOD_REF_PY / py;
}

int mesh_lod_hd(float d, float dist, int was) {
    if (!(d >= 0)) return 1;
    return d <= (was == 1 ? dist * MESH_LOD_BAND : dist);
}

typedef struct {
    uint64_t mesh;
    float view[3];
    int hd;
} LodEntry;
static LodEntry lod[2][MESH_LOD_MAX];
static int lod_n[2];
static uint32_t lod_frame;   /* the frame lod[cur] holds */
static int lod_cur, lod_started;

void mesh_lod_reset(void) {
    lod_n[0] = lod_n[1] = 0;
    lod_cur = 0;
    lod_started = 0;
}

int mesh_lod_decide(const MeshLodConfig *c, uint32_t frame, uint64_t mesh, const float view[3], float py) {
    if (!c->on) return 1;
    if (!lod_started || frame != lod_frame) {   /* a new frame: the current one becomes last frame's */
        const int consecutive = lod_started && frame == lod_frame + 1;
        lod_cur ^= 1;
        lod_n[lod_cur] = 0;
        if (!consecutive) lod_n[lod_cur ^ 1] = 0;   /* a gap: nothing to keep */
        lod_frame = frame;
        lod_started = 1;
    }
    const float d = mesh_lod_scaled_dist(-view[2], py);
    int was = -1;
    if (d >= 0) {
        const LodEntry *prev = lod[lod_cur ^ 1];
        const float reach = MESH_LOD_REACH_M + MESH_LOD_REACH_K * -view[2];
        float best = reach * reach;
        for (int i = 0; i < lod_n[lod_cur ^ 1]; i++) {
            if (prev[i].mesh != mesh) continue;
            const float dx = prev[i].view[0] - view[0], dy = prev[i].view[1] - view[1], dz = prev[i].view[2] - view[2];
            const float e = dx * dx + dy * dy + dz * dz;
            if (e <= best) best = e, was = prev[i].hd;
        }
    }
    const int hd = mesh_lod_hd(d, c->dist, was);
    if (lod_n[lod_cur] < MESH_LOD_MAX) {
        LodEntry *e = &lod[lod_cur][lod_n[lod_cur]++];
        e->mesh = mesh;
        memcpy(e->view, view, sizeof e->view);
        e->hd = hd;
    }
    return hd;
}

int mesh_lod_offscreen(const MeshLodConfig *c, uint32_t frame, uint64_t mesh) {
    if (!c->on) return 1;
    if (!lod_started) return 0;
    for (int b = 0; b < 2; b++) {
        /* lod[lod_cur] is lod_frame's, lod[lod_cur ^ 1] the frame before it */
        const uint32_t f = b ? lod_frame - 1 : lod_frame;
        if (f != frame && f + 1 != frame) continue;
        const LodEntry *e = lod[lod_cur ^ b];
        for (int i = 0; i < lod_n[lod_cur ^ b]; i++)
            if (e[i].mesh == mesh && e[i].hd) return 1;
    }
    return 0;
}
