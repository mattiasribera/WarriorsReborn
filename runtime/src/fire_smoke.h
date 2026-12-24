/* --fire-smoke: smoke over the burning fires, lit by their flames.
 *
 * The fires are the --fire-light ones (fire_light.h: the flame quads of the frame as fire sprites,
 * merged per fire by fire_cluster and followed across frames by a lamp tracker of its own). Each
 * tracked fire near the camera rises a small, fixed pool of smoke puffs (SMOKE_PER_FIRE). A puff is
 * a pure function of the fire's id, its index and the time in seconds (smoke_puff): it is born just
 * above the flames, rises, spreads, grows and fades over SMOKE_LIFE seconds and is then born again,
 * so nothing is simulated per frame (the same look at 30 and 60 Hz, no state to lose) and the cost
 * is bounded by the pool. A puff is lit by its fire: the flame's colour (times its flicker,
 * fire_flicker) is added to the grey smoke, strongest when the puff is young and on its underside,
 * fading to plain grey as it rises (smoke_argb, smoke_build).
 *
 * A sudden flare of flames (many flame quads at once where there were few the frame before: an
 * explosion or a molotov catching fire) gives a short burst of puffs that is bright at first and
 * darkens as it spreads (smoke_burst_detect, smoke_burst_puff).
 *
 * The runtime draws the puffs as camera-facing quads with a soft puff texture (smoke_texture),
 * alpha blended after the opaque world, soft against the scene's depth (renderer_soft). */
#ifndef FIRE_SMOKE_H
#define FIRE_SMOKE_H
#include <stdint.h>
#include "lamp_lights.h"
#include "renderer.h"

#define SMOKE_DENSITY_DEFAULT 1.0f
#define SMOKE_DENSITY_MIN 0.25f
#define SMOKE_DENSITY_MAX 2.0f
typedef struct {
    int on;          /* --fire-smoke / --no-fire-smoke */
    float density;   /* --fire-smoke-density 0.25-2: the puffs' opacity */
} FireSmokeConfig;
#define FIRE_SMOKE_DEFAULTS {0, SMOKE_DENSITY_DEFAULT}

/* Parses one option (val: the next argument or NULL). Returns the arguments consumed (1 or 2), 0
 * when opt is not a fire-smoke option, -1 for a missing or out-of-range value (c unchanged). */
int fire_smoke_arg(FireSmokeConfig *c, const char *opt, const char *val);

/* One puff: world centre, size (world units, the quad's side), opacity (0-1), glow (0-1: how much
 * of its fire's light it shows on its underside), its fire's colour and a rotation (radians). */
typedef struct {
    float pos[3];
    float size;
    float alpha;
    float glow;
    float rgb[3];
    float spin;
} SmokePuff;

/* A fire's smoke: SMOKE_PER_FIRE puffs, each living SMOKE_LIFE seconds, born SMOKE_LIFT above the
 * flames' centre and rising SMOKE_RISE over its life (a little slower at the end), spreading up to
 * SMOKE_SPREAD sideways in its own direction and drifting with a slow wind (up to SMOKE_WIND m/s),
 * growing from SMOKE_SIZE0 to about SMOKE_SIZE1. Its opacity is SMOKE_ALPHA x level, faded in over
 * the first SMOKE_FADE_IN of its life and out as (1 - age)^1.5; its glow is level x (1 - age)^2.
 * The puffs of a fire are spread evenly over the life (one is born every SMOKE_LIFE / SMOKE_PER_FIRE
 * seconds), and a puff's direction and size change at each rebirth (when it is invisible). */
#define SMOKE_PER_FIRE 10
#define SMOKE_LIFE 4.0f
#define SMOKE_LIFT 0.3f
#define SMOKE_RISE 2.6f
#define SMOKE_SPREAD 0.6f
#define SMOKE_WIND 0.12f
#define SMOKE_SIZE0 0.45f
#define SMOKE_SIZE1 1.8f
#define SMOKE_ALPHA 0.5f
#define SMOKE_FADE_IN 0.12f
/* Puff k (0..SMOKE_PER_FIRE-1) of fire id at time t (seconds) over the flames at base, at level
 * (0-1: the fire's fade). Returns 0 and *out (rgb left to the caller), -1 for k out of range. */
int smoke_puff(uint32_t id, int k, double t, const float base[3], float level, SmokePuff *out);

/* The puffs of the tracked fires (lamp_track_update output; intensity = the fire's fade x weight) at
 * time t: the fires within SMOKE_MAX_DIST of eye (fading out from SMOKE_FADE_DIST), at most
 * SMOKE_MAX_FIRES of them in the given order (the tracker's: nearest and strongest first), each
 * with SMOKE_PER_FIRE puffs coloured by the fire's rgb, its glow times fire_flicker(id, t). Returns
 * the puffs written (at most cap). */
#define SMOKE_MAX_FIRES 8
#define SMOKE_MAX_DIST 45.0f
#define SMOKE_FADE_DIST 30.0f
uint32_t smoke_fire_puffs(const LampLight *fires, uint32_t n, double t, const float eye[3], SmokePuff *out, uint32_t cap);

/* Bursts: a fire cluster (fire_cluster output: weight = its flame quads) of at least
 * SMOKE_BURST_MIN flames that has SMOKE_BURST_JUMP more than the nearest cluster of the previous
 * frame within SMOKE_BURST_MATCH (or than nothing) starts a burst there, unless a live burst is
 * already within SMOKE_BURST_MATCH. Nothing starts in a frame after one without flames (a camera
 * cut, the first frame). At most SMOKE_BURST_MAX live at once (a new one replaces the oldest). */
#define SMOKE_BURST_MAX 4
#define SMOKE_BURST_PUFFS 14
#define SMOKE_BURST_LIFE 3.0f
#define SMOKE_BURST_MIN 6.0f
#define SMOKE_BURST_JUMP 5.0f
#define SMOKE_BURST_MATCH 2.0f
#define SMOKE_BURST_PREV 64
typedef struct {
    float pos[3];
    double t0;
    uint32_t seed;
    uint8_t live;
} SmokeBurst;
typedef struct {
    SmokeBurst b[SMOKE_BURST_MAX];
    float prev_pos[SMOKE_BURST_PREV][3], prev_w[SMOKE_BURST_PREV];
    uint32_t nprev, seeds;
} SmokeBursts;
/* One frame's clusters at time t: drops the bursts older than SMOKE_BURST_LIFE, starts the new
 * ones and keeps the clusters for the next frame. Returns the bursts started. */
int smoke_burst_detect(SmokeBursts *s, const LampSprite *c, uint32_t n, double t);
/* Puff k (0..SMOKE_BURST_PUFFS-1) of burst b at time t: thrown out from its centre in a random
 * upward direction up to SMOKE_BURST_RADIUS (fast at first), rising SMOKE_BURST_RISE, growing from
 * SMOKE_BURST_SIZE0 to SMOKE_BURST_SIZE1, opacity SMOKE_BURST_ALPHA fading out over the life and a
 * glow of exp(-SMOKE_BURST_COOL x age) (lit at the start, then darkening); colour the fire's
 * (FIRE_R/G/B). Returns 0 and *out, -1 when the burst is not live at t or k is out of range. */
#define SMOKE_BURST_RADIUS 1.6f
#define SMOKE_BURST_RISE 1.5f
#define SMOKE_BURST_SIZE0 0.7f
#define SMOKE_BURST_SIZE1 2.4f
#define SMOKE_BURST_ALPHA 0.5f
#define SMOKE_BURST_COOL 6.0f
int smoke_burst_puff(const SmokeBurst *b, int k, double t, SmokePuff *out);
/* Every puff of the live bursts at t into out (at most cap). */
uint32_t smoke_burst_puffs(const SmokeBursts *s, double t, SmokePuff *out, uint32_t cap);

/* The pool of one frame: every fire's and burst's puffs. */
#define SMOKE_MAX_PUFFS (SMOKE_MAX_FIRES * SMOKE_PER_FIRE + SMOKE_BURST_MAX * SMOKE_BURST_PUFFS)

/* A puff corner's colour: grey SMOKE_GREY plus the fire's rgb x glow x SMOKE_GLOW (each channel at
 * most 1), opacity alpha (0-1); D3DCOLOR ARGB. */
#define SMOKE_GREY 0.2f
#define SMOKE_GLOW 1.0f
uint32_t smoke_argb(const float rgb[3], float glow, float alpha);

/* The camera of the smoke's quads: view matrix (row vectors: view = world x V; the camera looks down
 * -z), clip x = px x view x, clip y = py x view y, clip w = view depth d = -view z, clip z =
 * depth_a x w - depth_b. */
typedef struct {
    const float *view;
    float px, py, depth_a, depth_b;
} SmokeCam;
/* The puffs as camera-facing quads, back to front (4 vertices and 6 indices each into v and idx):
 * a puff nearer than SMOKE_NEAR_MIN (view depth) is left out and fades in up to SMOKE_NEAR_FULL, a
 * puff is never larger on screen than SMOKE_MAX_SCREEN (half its side over half the screen height:
 * the overdraw bound), its opacity is times density (at most 1) and one under 1/255 is left out.
 * Corner colours (smoke_argb): the lower corners (view y) take the puff's whole glow, the upper ones
 * SMOKE_TOP_GLOW of it. Texture coordinates 0-1 on stage 0. Returns the quads written. */
#define SMOKE_NEAR_MIN 0.4f
#define SMOKE_NEAR_FULL 2.0f
#define SMOKE_MAX_SCREEN 0.22f
#define SMOKE_TOP_GLOW 0.3f
uint32_t smoke_build(const SmokePuff *p, uint32_t n, const SmokeCam *c, float density, RVertex *v, uint32_t *idx);

/* The puff texture: size x size B8G8R8A8 texels (0xAARRGGBB), white, alpha a soft round puff with
 * some turbulence: 0 at the border, highest round the centre. Deterministic. */
#define SMOKE_TEX_SIZE 64
void smoke_texture(uint32_t *px, int size);

#endif
