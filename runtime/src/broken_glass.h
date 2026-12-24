/* --broken-glass: broken bottle glass on the street ground that
 * glints under the street lamps.
 *
 * Scattered glass: at a level load the level's top-down collision map (materials.h MatMap) gives
 * the places (bg_sites): open ground (the map's top surface of a cell, so nothing of the collision
 * lies over it) of asphalt, concrete or dirt within BG_NEAR_CELLS cells of a kerb (a neighbour
 * BG_KERB_MIN-BG_KERB_MAX higher or lower) or of a wall's foot (a neighbour BG_WALL_MIN or more
 * higher): sidewalks, alley floors, the foot of walls; not the middle of a road (no height change
 * near it), not under a roof. A share of those cells (by a hash of the cell: the same every load,
 * at most BG_SITES_MAX per level) holds a small cluster of BG_SHARDS_MIN-BG_SHARDS_MAX shards.
 *
 * Fresh glass: when the title plays a bottle's breaking sound (bg_bottle_cues: the cues its
 * material sounds name for a bottle breaking or smashing on someone), a cluster of BG_FRESH_SHARDS
 * shards lies on the ground under the sound's position for the rest of the level (a pool of
 * BG_FRESH clusters, the oldest replaced).
 *
 * Each frame the clusters within BG_RANGE of the camera (the nearest BG_ACTIVE of the scattered ones,
 * every fresh one) become tiny flat quads on the ground (each shard a pure function of its cluster's
 * seed: no state), lit by the frame's lamp halos (bg_lights_pick: the nearest BG_LIGHTS) and a dim
 * sky; a shard whose tilted face mirrors a lamp (or the sky) towards the camera adds a glint, a small
 * bright star (Blinn-Phong, exponent BG_SPEC_POW), so the glass twinkles as the camera moves.
 *
 * Game-independent part (tests/broken_glass_test.c). The runtime draws the quads through fight_fx.h
 * ffx_quads with its own atlas (bg_texture) after the opaque world, depth tested, no depth writes,
 * with plain renderer calls: the 64-bit render helper draws them as well. */
#ifndef BROKEN_GLASS_H
#define BROKEN_GLASS_H
#include <stdint.h>
#include "fight_fx.h"
#include "lamp_lights.h"
#include "materials.h"

typedef struct {
    int on;   /* --broken-glass / --no-broken-glass */
} BrokenGlassConfig;
#define BROKEN_GLASS_DEFAULTS {0}
/* Parses one option. Returns 1 when opt is --broken-glass or --no-broken-glass, else 0. */
int broken_glass_arg(BrokenGlassConfig *c, const char *opt);

/* ---- places ---- */
#define BG_KERB_MIN 0.08f     /* metres: a kerb's step */
#define BG_KERB_MAX 0.6f
#define BG_WALL_MIN 1.5f      /* a neighbour this much higher: a wall, a building */
#define BG_NEAR_CELLS 2       /* how far (map cells) the kerb or wall may be */
#define BG_SHARE 0.05f        /* of the eligible cells hold a cluster (less when BG_SITES_MAX would be passed) */
#define BG_SITES_MAX 6144
#define BG_SHARDS_MIN 3
#define BG_SHARDS_MAX 6
#define BG_FRESH 24           /* fresh clusters kept per level */
#define BG_FRESH_SHARDS 12
#define BG_FRESH_MERGE 0.6f   /* a break this close (metres) to a fresh cluster of the last second adds none */
#define BG_FRESH_IN 0.2f      /* seconds a fresh cluster takes to appear */
typedef struct {
    float p[3];      /* the cluster's centre on the ground (world, z up) */
    uint32_t seed;
    double t0;       /* fresh: the break's time (seconds of the title's clock) */
    uint8_t n;       /* shards */
    uint8_t fresh;
} BgSite;
/* Whether map cell (x, y) is a place for glass (see above). */
int bg_cell_eligible(const MatMap *m, int x, int y);
/* The level's scattered clusters (at most cap), in map order; the share is lowered so that every
 * part of the map keeps its share when the eligible cells would give more than cap. */
uint32_t bg_sites(const MatMap *m, BgSite *out, uint32_t cap);

typedef struct {
    BgSite s[BG_FRESH];
    uint32_t next, n;
} BgFresh;
/* The ground under world p (a breaking sound's place): the highest surface of the map's cell from
 * BG_GROUND_DOWN below p to BG_GROUND_UP above it. Returns 1 and *z, or 0 (no map, outside it, none). */
#define BG_GROUND_DOWN 3.5f
#define BG_GROUND_UP 0.3f
int bg_ground(const MatMap *m, const float p[3], float *z);
/* A bottle broke at p (on the ground) at t: a fresh cluster. Returns 1, or 0 when one of the last
 * second lies within BG_FRESH_MERGE (one break plays more than one sound). */
int bg_fresh_add(BgFresh *f, const float p[3], double t);

/* ---- lights ---- */
#define BG_LIGHTS 8
#define BG_LIGHT_RANGE 40.0f   /* metres from the camera */
typedef struct {
    float pos[3];
    float rgb[3];    /* colour x strength */
    float radius;    /* the distance at which it gives half its light */
} BgLight;
/* The nearest BG_LIGHTS (at most cap) of n lamp halos (lamp_lights.h LampSprite: pos, size, rgb,
 * weight; already merged per lamp) within BG_LIGHT_RANGE of eye. Returns the count. */
int bg_lights_pick(const LampSprite *sprites, uint32_t n, const float eye[3], BgLight *out, int cap);

/* ---- the frame's quads ---- */
#define BG_RANGE 14.0f        /* metres from the camera (fading out over the last BG_FADE) */
#define BG_FADE 4.0f
#define BG_ACTIVE 64          /* scattered clusters drawn at most */
#define BG_CLUSTER_R 0.35f    /* a scattered cluster's radius */
#define BG_FRESH_R 0.55f
#define BG_SHARD_MIN 0.018f   /* half a shard quad's side (metres) */
#define BG_SHARD_MAX 0.045f
#define BG_LIFT 0.012f        /* above the ground */
#define BG_TILT 0.6f          /* a shard face's tilt from flat (the normal's horizontal part at most) */
#define BG_SPEC_POW 64        /* the glint's sharpness (a power of two) */
#define BG_GLINT_MIN 0.03f    /* no glint below this */
#define BG_AMBIENT 0.06f
#define BG_SKY 0.22f          /* the night sky's glint strength (a dim blue-grey light straight above) */
#define BG_SHARD_ALPHA 0.85f
#define BG_DRAW_MAX (BG_ACTIVE * BG_SHARDS_MAX + BG_FRESH * BG_FRESH_SHARDS)
/* The shards (flat FFX_SPLAT quads; alpha-blended) and their glints (FFX_FLASH billboards; added)
 * at t seen from eye, of the n scattered sites and the fresh pool (NULL: none). Returns the shards
 * written (at most cap); *nglints the glints (at most cap). */
int bg_draws(const BgSite *s, uint32_t n, const BgFresh *f, const float eye[3], const BgLight *l, int nl, double t, FfxDraw *shards,
             FfxDraw *glints, int cap, int *nglints);

/* The atlas in fight_fx.h's layout (FFX_TEX_SIZE, 2 x 2 tiles, mip 0; BGRA8 0xAARRGGBB): tile 0 a
 * glint (a bright core with four thin rays), tile 3 a glass shard (an irregular sliver, clear with a
 * brighter rim). */
void bg_texture(uint32_t *texels);

/* The title's cue names of a bottle breaking (config_preload.lua material sounds: BOTTLE on BOTTLE,
 * GLASS_FRAGILE on GLASS_FRAGILE, BROKENBOTTLE on BROKENBOTTLE, BOTTLE on HUMAN; not bottledrop, a
 * whole bottle landing). */
#define BG_BOTTLE_CUES 18
extern const char *const bg_bottle_cues[BG_BOTTLE_CUES];
#endif
