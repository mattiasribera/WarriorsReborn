/* --interior-smoke (user: "Interiores con humo de cigarrillo: aire
 * denso en bares y escondites, con los haces de luz marcados"): a thin layer of hanging tobacco haze
 * indoors, which makes the lamps' light in the air stand out.
 *
 * It is a profile of --volfog (volfog.h), not a pass of its own: while the camera is indoors the
 * froxel volume gets a second density layer (RVolfog.smoke: scattering per view unit), thicker from
 * head height up to the ceiling (ismoke_layer), drifting and curling slowly (a domain-warped 3D noise
 * scrolled by the title's clock in shaders/volfog_inject.comp), and lit by the port's lights (lamps,
 * fires, neon: their cones become visible beams) plus a dim warm-grey share of the room's light
 * (the shader's ISMOKE_AMBIENT tint). Without --volfog it does nothing. Outdoors: nothing changes.
 *
 * Indoors (ismoke_target), from three signals of the frame: the title draws no rain layers (it stops
 * them under cover and indoors: rain means outdoors), the sky stage classifier finds no dome
 * (sky.h: an interior level), and a roof over the camera: the level's top-down collision map
 * (materials.h MatMap) places a surface over the camera and most of a ring round it
 * (ismoke_cover_share), or, with --world-shadows, the renderer's indoor gate finds most of the view
 * ahead under a roof's shadow (render geometry: a hall's ceiling the collision lacks). The level
 * eases towards the target over ISMOKE_FADE_S seconds of the title's clock (ismoke_step): no popping
 * at a doorway, the same at 30 and 60 Hz.
 *
 * Game-independent part (tests/interior_smoke_test.c). */
#ifndef INTERIOR_SMOKE_H
#define INTERIOR_SMOKE_H
#include "materials.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int on;   /* --interior-smoke / --no-interior-smoke */
} InteriorSmokeConfig;
#define INTERIOR_SMOKE_DEFAULTS {0}
/* Parses one option. Returns 1 when opt is --interior-smoke or --no-interior-smoke, else 0. */
int interior_smoke_arg(InteriorSmokeConfig *c, const char *opt);

/* The share (0-1) of ISMOKE_RING_N points on a ring ISMOKE_RING metres round the camera's ground
 * position (x, y), plus that point itself, that the map covers: its top surface there lies more than
 * ISMOKE_COVER_ABOVE over ground_z, the ground under the camera (rain_water.h rw_map_covered: a roof
 * over the heads, not the camera's own height, which a follow camera may take near the ceiling).
 * 0 without a map. A room's roof covers all of them; an awning or an overpass only a strip. */
#define ISMOKE_RING 4.0f
#define ISMOKE_RING_N 8
#define ISMOKE_COVER_ABOVE 2.0f
/* With --world-shadows the runtime also takes the renderer's indoor gate share (renderer.h
 * renderer_world_shadow_gate: render geometry over the points ahead of the camera, the roofs the
 * collision lacks), read every ISMOKE_GATE_FRAMES frames; the larger share counts. */
#define ISMOKE_GATE_FRAMES 30
float ismoke_cover_share(const MatMap *m, float x, float y, float ground_z);

/* The indoor target (0-1): 0 while the title draws rain layers; else 1 without a dome (an interior
 * level, as --volfog's own indoor air); else smoothstep(ISMOKE_COVER_FROM, ISMOKE_COVER_TO, cover)
 * (ismoke_cover_share: a room with a roof inside a level with a sky). */
#define ISMOKE_COVER_FROM 0.6f
#define ISMOKE_COVER_TO 0.9f
float ismoke_target(int dome, int raining, float cover);

/* One step of the eased level towards target over dt seconds of the title's clock: at most dt /
 * ISMOKE_FADE_S closer (a linear ramp: the same after any split of the time), dt clamped to
 * 0-ISMOKE_DT_MAX (a pause or a load does not jump), the result within 0-1. */
#define ISMOKE_FADE_S 1.5f
#define ISMOKE_DT_MAX 0.25f
float ismoke_step(float level, float target, float dt);

/* The smoke's scattering per view unit at the layer's full height: ISMOKE_DENSITY x strength (the
 * --volfog-strength) x level; 0 for a level <= 0. */
#define ISMOKE_DENSITY 0.06f
float ismoke_density(float strength, float level);

/* The layer's share of that density at height h (view units, about metres) over the ground:
 * ISMOKE_FLOOR at the floor rising (smoothstep) between ISMOKE_LOW and ISMOKE_HIGH to 1 under the
 * ceiling (smoke rises and hangs there). The shader uses the same formula. */
#define ISMOKE_FLOOR 0.35f
#define ISMOKE_LOW 1.0f
#define ISMOKE_HIGH 2.6f
float ismoke_layer(float h);
#ifdef __cplusplus
}
#endif
#endif
