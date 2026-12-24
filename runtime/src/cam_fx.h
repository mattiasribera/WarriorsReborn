/* --lens-flares, --hit-impact: two camera effects of the 3D scene's
 * end, drawn by one renderer pass (renderer_camfx, shaders/camfx*.frag) at the filmic anchor (after
 * the scene, its bloom, wet ground, rain and filmic look; before the HUD).
 *
 * --lens-flares: cinematic anamorphic streaks. The strongest lights on screen (street lamps' halos,
 * neon, fires: the brightest pixels, with --bloom weighted by its light mask) are taken at 1/4 x 1/8
 * of the size, smeared far along X only (four passes of 7 taps, strides 1, 4, 16, 64: up to about
 * half the screen each side, fading), tinted slightly blue and screened onto the scene. Strength as
 * --bloom-strength (0.1-3, default 1 = subtle).
 *
 * --hit-impact: on strong blows (the title's own hit reaction asks its camera for a shake, level 1-3,
 * from the move's attack data: combo finishers and heavy blows; light blows ask for none) a short
 * radial chromatic aberration pulse and a small image jolt, HIT_IMPACT_STEPS (0.2 s of game time),
 * fading. The title's camera shake (a smoothed wobble that peaks ~130 ms later) still runs as
 * before: the jolt is an immediate image kick under it, scaled by --camera-shake (0 = none: the user
 * turned shaking off; the colour pulse stays). Gentle by default (photosensitivity: no brightness
 * flash, at most HIT_IMPACT_CA_MAX of colour split at the screen's edge).
 *
 * This file holds the options and the game-independent rules (tests/cam_fx_test.c); the title's side
 * (the shake request) is in hle_hitimpact.c. */
#ifndef CAM_FX_H
#define CAM_FX_H
#include <stdint.h>

#define LENS_FLARES_STRENGTH_DEFAULT 1.0f
#define LENS_FLARES_STRENGTH_MIN 0.1f
#define LENS_FLARES_STRENGTH_MAX 3.0f
typedef struct {
    int lens_flares;       /* --lens-flares / --no-lens-flares (default off) */
    float lens_strength;   /* --lens-flares-strength 0.1-3 */
    int hit_impact;        /* --hit-impact / --no-hit-impact (default off) */
} CamFxConfig;
#define CAM_FX_DEFAULTS {0, LENS_FLARES_STRENGTH_DEFAULT, 0}

/* Parses one option (val: the next argument or NULL). Returns the arguments consumed (1 or 2), 0
 * when opt is not one of these options, -1 for a missing or out-of-range value (c unchanged). */
int cam_fx_arg(CamFxConfig *c, const char *opt, const char *val);

/* ---- Hit impact (game time: the title's 1/60 s step counter, frozen while paused) ---- */
#define HIT_IMPACT_STEPS 12u        /* 0.2 s: the pulse's length */
#define HIT_IMPACT_CA_MAX 0.006f    /* radial colour split at the screen edge, uv units, at level 3 */
#define HIT_IMPACT_SHAKE_MAX 0.004f /* image jolt, uv units (of the screen height), at level 3 */
#define HIT_IMPACT_PERIOD 4.0f      /* steps per jolt oscillation (15 Hz) */
typedef struct {
    uint32_t step;    /* the strongest live pulse's start (0: none) */
    float level;      /* its strength: level 1/2/3 = 0.5/0.75/1, as the title's shake amplitude */
    uint32_t seed;    /* its jolt direction */
} HitImpact;

/* The strength of a shake level (1-3, the title's: 0.5, 0.75, 1); 0 for anything else. */
float hit_impact_level(int level);
/* A strong blow at step (level 1-3; others are ignored). It replaces the live pulse unless that one is
 * still stronger at this step. */
void hit_impact_event(HitImpact *h, int level, uint32_t step);
/* The pulse at step: level x (1 - t / HIT_IMPACT_STEPS)^2 over t = step - start in [0, STEPS),
 * else 0 (also for a step before the start: a counter reset at a level load). */
float hit_impact_amount(const HitImpact *h, uint32_t step);
/* The renderer's values at step: the colour split (uv at the edge) and the jolt (uv x, y), the jolt
 * times shake_scale clamped to 0-1 (--camera-shake). All 0 without a live pulse. */
void hit_impact_eval(const HitImpact *h, uint32_t step, float shake_scale, float *ca, float shake[2]);

#endif
