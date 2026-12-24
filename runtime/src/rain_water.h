/* --rain-water and --wet-footprints: rain water that runs and drips,
 * and wet footprints out of the puddles.
 *
 * --rain-water (with --rain-hd): while it rains,
 *   - streams along the kerbs and the foot of walls: the wet ground's pass (shaders/wet.frag, mode 0)
 *     finds the gutters from the rain cover map and the material map as the puddles' low spots do,
 *     but one-sided (ground rising on one side only: a kerb, a wall), and lays a narrow ribbon of
 *     moving water along them (RRainWet.flow; needs --rain-hd-puddles: it is puddle water in motion);
 *   - drips from awnings, ledges and cornices: at a level load the edges of the level's top-down
 *     collision map (materials.h MatMap) where a surface stops RW_DRIP_FALL_MIN-RW_DRIP_FALL_MAX above
 *     the open ground next to it become drip points (rw_drip_edges). Each frame the nearest
 *     RW_DRIP_ACTIVE of them within RW_DRIP_RANGE of the camera let drops fall, each a pure function
 *     of its edge and the title's clock (no state: the same at 30 and 60 Hz), and a drop that lands
 *     splashes (a crown of droplets and a ring on the ground). Awnings the collision lacks (render
 *     geometry only) are covered by the splash pass instead (RRainSplash.drips): open ground right
 *     beside an edge of the rain cover map 1.2-7 m above it gets a line of denser, heavier drops.
 * --wet-footprints (with --rain-hd and its puddles): a character who walks through a puddle (the
 *   puddles' own noise field, rw_puddle, under the open sky) leaves darker, glossier footprints on
 *   the next steps (fewer and fainter as the soles dry), each fading out over RW_PRINT_LIFE seconds;
 *   a bounded pool (RW_PRINTS, the oldest replaced). Positions: the characters' body shapes (the
 *   fight details' reader, hle_fightfx_extent) at the frame's swap; a step every RW_STRIDE metres.
 *
 * Game-independent part (tests/rain_water_test.c). The runtime draws everything as quads through
 * fight_fx.h ffx_quads (streaks, droplets, flat rings and prints) after the opaque world with depth test
 * and no depth writes, through plain renderer calls: the 64-bit render helper draws them as well. */
#ifndef RAIN_WATER_H
#define RAIN_WATER_H
#include <stdint.h>
#include "fight_fx.h"
#include "materials.h"

typedef struct {
    int water;        /* --rain-water / --no-rain-water */
    int footprints;   /* --wet-footprints / --no-wet-footprints */
} RainWaterConfig;
#define RAIN_WATER_DEFAULTS {0, 0}
/* Parses one option. Returns 1 when opt is one of the four flags, else 0. */
int rain_water_arg(RainWaterConfig *c, const char *opt);

/* The gutter streams' strength (RRainWet.flow) while it rains. */
#define RW_FLOW_STRENGTH 1.0f

/* ---- drips ---- */
#define RW_DRIP_FALL_MIN 2.0f   /* metres from the edge down to the ground next to it */
#define RW_DRIP_FALL_MAX 7.0f
#define RW_DRIP_OUT 0.06f       /* the drip line lies this far out from the edge */
#define RW_EDGE_MAX 8192        /* drip edges per level at most (the first in map order) */
typedef struct {
    float p[3];      /* the drip point (world, z up): on the edge, RW_DRIP_OUT out, at the surface's height */
    float ground;    /* world z of the ground the drops land on */
    float t[2];      /* the edge's direction (unit, horizontal) */
    float len;       /* the edge's length (the map's cell): drops spread along it */
    uint32_t seed;
} RwEdge;
/* The drip edges of a map: every cell edge between a top surface and a neighbouring cell whose top
 * surface lies RW_DRIP_FALL_MIN-RW_DRIP_FALL_MAX lower (the open ground under an awning's or a
 * ledge's edge). Returns the count (at most cap). */
uint32_t rw_drip_edges(const MatMap *m, RwEdge *out, uint32_t cap);

#define RW_DRIP_RANGE 16.0f      /* metres from the camera (fading out over the last RW_DRIP_FADE) */
#define RW_DRIP_FADE 5.0f
#define RW_DRIP_ACTIVE 48        /* the nearest edges that drip in a frame */
#define RW_DRIP_SHARE 0.75f      /* of the edges drip at all (by their seed) */
#define RW_DRIP_PERIOD_MIN 0.45f /* seconds between two drops of one edge */
#define RW_DRIP_PERIOD_MAX 1.4f
#define RW_DRIP_INFLIGHT 4       /* drops of one edge alive at once (falling or splashing) */
#define RW_SPLASH_LIFE 0.3f      /* seconds a landed drop's splash lasts */
#define RW_SPLASH_DROPLETS 3
#define RW_DRIP_ALPHA 0.55f
#define RW_DRIP_DRAW_MAX (RW_DRIP_ACTIVE * RW_DRIP_INFLIGHT * (1 + RW_SPLASH_DROPLETS))
/* The drips at time t (seconds of the title's clock) seen from eye, at the rain's level (0-1: its
 * fade): falling drops as streaks (FFX_SPARK, along their fall), landed ones as droplets thrown up
 * (FFX_DROP) and a widening ring on the ground (FFX_SPLAT); colours pale, alpha by level and
 * distance. Returns the draws written (at most cap). */
int rw_drips(const RwEdge *e, uint32_t n, const float eye[3], double t, float level, FfxDraw *out, int cap);

/* ---- wet footprints ---- */
#define RW_PUD_T 0.64f        /* wet.frag PUD_T: the puddles' noise at or above this is standing water */
/* The rain puddles' noise at world (x, y) (wet.frag puddle_rain without the low spots and bias). */
float rw_puddle(float x, float y);

/* Whether a map (NULL: none) places a surface over world (x, y) more than RW_COVER_ABOVE above z (a roof,
 * an awning: no puddles there). 0 outside the map. */
#define RW_COVER_ABOVE 1.0f
int rw_map_covered(const MatMap *m, float x, float y, float z);

#define RW_STRIDE 0.7f        /* metres between two prints of one character */
#define RW_FOOT_SIDE 0.11f    /* a print's offset from the path, left and right */
#define RW_JUMP 3.0f          /* a move longer than this between frames starts over (a warp, a cut) */
#define RW_STEP_Z 0.35f       /* no print when the ground changed more than this over a stride */
#define RW_WET_KEEP 0.8f      /* the soles' wetness kept per print */
#define RW_WET_MIN 0.1f       /* no print below this wetness */
#define RW_PRINT_LIFE 16.0f   /* seconds a print takes to fade out */
#define RW_PRINTS 128
#define RW_PRINT_SIZE 0.16f   /* half the print quad's side (metres) */
#define RW_PRINT_LIFT 0.02f   /* above the ground (no fighting with it in the depth test) */
#define RW_PRINT_DARK 0.38f   /* how much darker a fresh print is */
typedef struct {
    float last[3];   /* where the last print (or the start) was: x, y, ground */
    float prev[2];   /* the position of the last call (a jump starts over) */
    float wet;       /* the soles' wetness 0-1 */
    uint8_t valid, side;
} RwWalker;
typedef struct {
    float p[3];
    float yaw;       /* radians, the walking direction */
    double t0;       /* seconds */
    float wet;       /* 0-1 at its laying */
} RwPrint;
typedef struct {
    RwPrint p[RW_PRINTS];
    uint32_t next, n;
} RwPrints;
/* One character at time t: pos = x, y and the ground under it (z); in_puddle: it stands in standing
 * water now (soles soaked to 1). A print is laid every RW_STRIDE of its path while the soles are wet
 * (RW_WET_MIN) and it is out of the puddle, alternating left and right, then the wetness drops by
 * RW_WET_KEEP. Returns 1 when it laid one. */
int rw_walk(RwWalker *w, const float pos[3], int in_puddle, double t, RwPrints *pool);
/* A print's strength at t: wet x the fade (1 when laid, 0 after RW_PRINT_LIFE; 0 before t0). */
float rw_print_alpha(const RwPrint *p, double t);
/* The prints to draw at t (flat FFX_SPLAT quads turned by their yaw, RW_PRINT_LIFT above the ground):
 * RW_PRINT_DARK x strength as the colour's alpha, for a darkening pass; returns the count (at most
 * cap). gloss: the same prints with a cool sheen (the night sky's) x RW_PRINT_GLOSS x strength as
 * their colour, for an added pass (NULL: none). */
#define RW_PRINT_GLOSS 0.12f
int rw_print_draws(const RwPrints *pool, double t, FfxDraw *dark, FfxDraw *gloss, int cap);

/* Atlases in fight_fx.h's layout (FFX_TEX_SIZE, 2 x 2 tiles, mip 0 only; BGRA8 0xAARRGGBB): drips
 * (prints 0): tile 0 a soft glow (streaks), tile 1 a water bead, tile 3 a thin ring; prints (1): tile
 * 3 a shoe print (sole and heel, along the tile's v). */
void rw_texture(uint32_t *texels, int prints);
#endif
