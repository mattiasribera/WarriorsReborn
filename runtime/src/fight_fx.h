/* --fight-fx: fight details. Hit sparks where a blow lands, a puff of
 * dust where a character falls to the ground, and HD blood: glossy drops that fly from a damaging
 * hit and leave small wet pools on the ground.
 *
 * Game-independent part (tests/fight_fx_test.c): the option parser, the particle pools (fixed
 * size, no allocation; a full pool replaces its oldest particle), the simulation on the title's
 * clock (seconds of game time: the same at 30 and 60 Hz and frozen while the game is paused), the
 * fall detector and the quads in D3D clip space. The game side (hle_fightfx.c) feeds the events from
 * the title's contact and damage entries and the characters' body shapes; hle_d3d.c draws the
 * quads after the opaque world with depth test and no depth writes, through the plain renderer
 * calls, so the 64-bit render helper draws them as well. */
#ifndef FIGHT_FX_H
#define FIGHT_FX_H
#include <stdint.h>
#include "renderer.h"

typedef struct {
    int on;   /* --fight-fx / --no-fight-fx */
} FightFxConfig;
#define FIGHT_FX_DEFAULTS {0}

/* Parses one option. Returns 1 when opt is --fight-fx or --no-fight-fx, else 0. */
int fight_fx_arg(FightFxConfig *c, const char *opt);

/* Pool sizes: the most of each kind alive at once. */
#define FFX_SPARKS 96
#define FFX_DROPS 64
#define FFX_SPLATS 24
#define FFX_DUST 48
#define FFX_MAX (FFX_SPARKS + FFX_DROPS + FFX_SPLATS + FFX_DUST)

/* Per event. */
#define FFX_HIT_SPARKS 10       /* a body blow */
#define FFX_WEAPON_SPARKS 16    /* a held weapon's blow */
#define FFX_DUST_PUFFS 10
#define FFX_DROPS_MIN 4
#define FFX_DROPS_MAX 10

#define FFX_GRAVITY 9.8f        /* m/s^2, world up is +z */
#define FFX_STEP_MAX 0.1f       /* the most one ffx_step advances (a long pause does not fling them) */
#define FFX_SPLAT_LIFE 9.0f     /* seconds a pool stays (fading over the last FFX_SPLAT_FADE) */
#define FFX_SPLAT_FADE 3.0f

enum { FFX_SPARK, FFX_FLASH, FFX_DROP, FFX_SPLAT, FFX_DUST_PUFF };

typedef struct {
    float p[3], v[3];
    float age, life;   /* seconds */
    float size;        /* metres: half width of a billboard, the streak's width for a spark */
    float ground;      /* world z the particle lands on (drops) */
    uint8_t kind, live, var;
} FfxParticle;

typedef struct {
    FfxParticle sparks[FFX_SPARKS], drops[FFX_DROPS], splats[FFX_SPLATS], dust[FFX_DUST];
    uint32_t rng;
} FightFx;

void ffx_reset(FightFx *s, uint32_t seed);
/* A blow lands at p (weapon: a held weapon's): sparks and a short flash. */
void ffx_hit(FightFx *s, const float p[3], int weapon);
/* A damaging blow at p on a character standing on ground z: glossy drops (amount: the damage) that
 * fall to the ground and leave pools there. */
void ffx_blood(FightFx *s, const float p[3], float ground, int amount);
/* A character falls at p (ground level): a ring of dust. */
void ffx_dust(FightFx *s, const float p[3]);
/* Advances dt seconds of game time (at most FFX_STEP_MAX; <= 0: nothing moves). */
void ffx_step(FightFx *s, float dt);
/* Live particles of a kind (tests, --stats). */
int ffx_count(const FightFx *s, int kind);

/* The fall detector of one character, fed with the height of its body shapes (top - bottom, in
 * metres) once per frame at step (1/60 s steps of game time). A character counts as standing above
 * FFX_STAND_H and down under FFX_DOWN_H; going down within FFX_FALL_STEPS of having stood is a fall
 * (returns 1, once: it must stand again before the next one). Lying around, crouching or blocking
 * is not. */
#define FFX_STAND_H 1.15f
#define FFX_DOWN_H 0.75f
#define FFX_FALL_STEPS 120u
typedef struct {
    uint32_t stood;   /* last step seen standing */
    uint8_t valid, down;
} FfxFall;
int ffx_fall_update(FfxFall *f, float height, uint32_t step);

/* What the renderer draws of one particle. */
typedef struct {
    float p[3];
    float d[3];        /* a spark: its streak back from p; a pool: unused */
    float size;
    uint32_t color;    /* ARGB */
    uint8_t kind, var;
} FfxDraw;
/* The particles to draw now (at most max), the alpha-blended kinds first: returns the count, and
 * in *n_alpha how many of them are alpha-blended (the rest add light: sparks and flashes). */
int ffx_snapshot(const FightFx *s, FfxDraw *out, int max, int *n_alpha);

/* The atlas texture: FFX_TEX_SIZE square, BGRA8 (0xAARRGGBB), 2 x 2 tiles: a soft glow (sparks,
 * flashes), a glossy drop (dark red with a wet highlight), a dust puff and a blood pool (with its wet
 * sheen). levels: the mip chain (FFX_TEX_LEVELS levels one after the other). */
#define FFX_TEX_SIZE 64
#define FFX_TEX_LEVELS 3
#define FFX_TEX_TEXELS (64 * 64 + 32 * 32 + 16 * 16)
void ffx_texture(uint32_t *texels);

/* The quads of n particles (4 vertices, 6 indices each) in D3D clip space through the world-to-clip
 * matrix m (rows: clip x, y, z, w of a world point), billboards facing the camera, sparks as streaks
 * along their motion, pools flat on the ground. A quad with a corner behind the camera is left out.
 * Returns the quads written (v: 4 x n, idx: 6 x n). */
int ffx_quads(const FfxDraw *d, int n, const float m[4][4], RVertex *v, uint32_t *idx);

#endif
