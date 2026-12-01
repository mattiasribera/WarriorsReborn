/* --mesh-pack-lod: a --mesh-pack replacement (src/meshpack.h) only for the characters near the
 * camera. The pack's smoothed meshes triple a character's vertices; past a
 * few metres the original mesh looks the same on screen, so a far character is drawn with it.
 *
 * Distance: the view distance (clip w) of a point of the character, scaled to the reference lens
 * (MESH_LOD_REF_PY, the y scale of the projection: the title's gameplay camera, about 51 degrees
 * vertically, measured in the hideout), so the distance is the camera's own in play and a zoomed
 * cutscene close-up of a far character counts as near. A character is HD at that distance
 * or closer; once HD it keeps HD until it is past the distance x MESH_LOD_BAND (hysteresis: no
 * flipping at the edge). Unknown distance (no usable projection): HD, as without the LOD.
 *
 * Memory: each frame's decisions by mesh (the pack's draw identity) and view-space point; a draw
 * finds last frame's decision of the same mesh nearest to its point (within
 * MESH_LOD_REACH_M + MESH_LOD_REACH_K x distance: a running character or a turning camera), so
 * several characters sharing a mesh keep their own states. Not seen last frame: decided afresh. */
#ifndef MESH_LOD_H
#define MESH_LOD_H
#include <stdint.h>

#define MESH_LOD_DEFAULT_DIST 7.0f   /* the two meshes alike on screen from about 7 m */
#define MESH_LOD_BAND 1.25f
#define MESH_LOD_REF_PY 2.07f
#define MESH_LOD_REACH_M 0.5f
#define MESH_LOD_REACH_K 0.1f
#define MESH_LOD_MAX 512   /* decisions remembered per frame (later draws: no hysteresis) */

typedef struct {
    int on;      /* --mesh-pack-lod DIST|on (default) / off: the pack's mesh for every character */
    float dist;  /* metres at the reference lens */
} MeshLodConfig;
#define MESH_LOD_DEFAULTS {1, MESH_LOD_DEFAULT_DIST}

/* The value of --mesh-pack-lod: "off", "on" (the default distance) or a distance in metres
 * (0.5-1000). 0, or -1 (c unchanged) when invalid. */
int mesh_lod_parse(MeshLodConfig *c, const char *v);
/* view_dist scaled to the reference lens (py: the projection's y scale); < 0 when unknown. */
float mesh_lod_scaled_dist(float view_dist, float py);
/* 1 (HD) or 0 (the original) for a scaled distance d (< 0: unknown) and the configured dist;
 * was: last frame's decision (1, 0) or -1 when unknown. */
int mesh_lod_hd(float d, float dist, int was);
/* The decision for one draw of mesh (its identity) in frame (the guest's frame counter) with the
 * view-space point view (x, y, z; z < 0 in front: w = -z) and projection y scale py; remembered
 * for the next frame. Always 1 when c is off. */
int mesh_lod_decide(const MeshLodConfig *c, uint32_t frame, uint64_t mesh, const float view[3], float py);
/* An offscreen pass's draw of mesh (the title's character shadow maps, drawn before the frame's
 * camera pass; their projection says nothing of the camera): 1 (HD) when the camera pass took the
 * pack's mesh for any draw of mesh last frame or so far this frame (a near character's own shadow
 * matches it), else 0. Always 1 when c is off. */
int mesh_lod_offscreen(const MeshLodConfig *c, uint32_t frame, uint64_t mesh);
/* Forgets every decision (tests, a new level). */
void mesh_lod_reset(void);
#endif
