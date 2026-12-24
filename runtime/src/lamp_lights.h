/* --lamp-lights: the title's lamp halos turned into point lights.
 *
 * The title has no dynamic light of its own in the world: lamps, fire and neon are halo sprites
 * (bloom.h bloom_halo_draw: FVF 0x142 particle quads centred on the lamp rims) over baked vertex
 * colour. Each frame the halo quads give light sprites (lamp_sprite_quad), the sprites of one lamp
 * are merged (lamp_cluster), and a tracker (lamp_track_update) matches them to the lights of the
 * previous frames by world position, so a light keeps its id, fades in and out instead of popping,
 * and the cap (LAMP_MAX_LIGHTS) does not flip between lights frame to frame. The renderer adds
 * those lights to the opaque world (renderer_lamp_lights). */
#ifndef LAMP_LIGHTS_H
#define LAMP_LIGHTS_H
#include <stdint.h>

#define LAMP_STRENGTH_DEFAULT 1.0f
#define LAMP_STRENGTH_MIN 0.1f
#define LAMP_STRENGTH_MAX 3.0f
typedef struct {
    int on;           /* --lamp-lights / --no-lamp-lights */
    float strength;   /* --lamp-lights-strength 0.1-3 */
    /* --light-walls 0|1 (default 1): the level's walls, from its collision
     * on the player's disc (materials.h mat_wall_map_build, the lamp shadows' wall map), stop the
     * light the port adds (lamp, level, fire, character and world lighting); 0: it passes walls. */
    int walls;
    /* --lamp-flicker / --no-lamp-flicker (default off): a few lamps
     * (about 1 in LAMP_FLICKER_ONE_IN) flicker now and then (lamp_flicker), in every effect their
     * light feeds and in their own halo. */
    int flicker;
} LampLightsConfig;
#define LAMP_LIGHTS_DEFAULTS {0, LAMP_STRENGTH_DEFAULT, 1, 0}

/* Parses one option (val: the next argument or NULL). Returns the arguments consumed (1 or 2), 0
 * when opt is not a lamp-lights option, -1 for a missing or out-of-range value (c unchanged). */
int lamp_lights_arg(LampLightsConfig *c, const char *opt, const char *val);

/* The inverse of the title's view matrix (row vectors: view = world x view; elements 0-2, 4-6, 8-10
 * the rotation, 12-14 the translation) as three rows world = out x (view x, y, z, 1)
 * (renderer.h RLampLights.to_world). Returns 0, or -1 for a singular view (out unchanged). */
int lamp_view_to_world(const float view[16], float out[3][4]);

/* One halo quad: world centre, size (its largest world extent), colour (the vertex diffuse, 0-1)
 * and weight (how much light it stands for: mean alpha x the colour's brightest channel). */
typedef struct {
    float pos[3];
    float size;
    float rgb[3];
    float weight;
} LampSprite;
/* What makes a halo quad a light (measured in level51 and the hideout):
 * lamp halos are bright (weight 1: opaque vertex alpha, warm white), 2-4 units wide; their
 * light cones on the ground are white at half alpha (weight 0.5), ~0.7 wide. The same draws carry
 * the particle atlas: sparks and blood drops (< 0.3 wide), dust and smoke (grey or brown, peak
 * channel below 0.6) and haze plumes (grey, weight 0.2): none of them is a light. */
#define LAMP_MIN_WEIGHT 0.45f
#define LAMP_MIN_PEAK 0.6f
#define LAMP_MIN_SIZE 0.3f
/* A quad (nv vertices, 3-6; world positions and D3DCOLOR ARGB diffuse) as a sprite. Returns 0 and
 * *out, or -1 when nv is out of range or it is no light: smaller than LAMP_MIN_SIZE, weight under
 * LAMP_MIN_WEIGHT or its brightest channel under LAMP_MIN_PEAK. */
int lamp_sprite_quad(const float (*world)[3], const uint32_t *argb, int nv, LampSprite *out);

/* Merges in place the sprites whose centres lie within LAMP_MERGE x the larger size of the two
 * (the halo, cone and glow quads of one lamp): weighted centre and colour, summed weight, largest
 * size. Order-independent for well-separated lamps. Returns the sprites left (at the front). */
#define LAMP_MERGE 0.75f
uint32_t lamp_cluster(LampSprite *s, uint32_t n);

/* A light for the renderer: world position, radius of influence (world units), colour (0-1)
 * and intensity (already faded), plus its stable id. */
typedef struct {
    float pos[3];
    float radius;
    float rgb[3];
    float intensity;
    uint32_t id;
} LampLight;
/* Radius from a sprite's size: LAMP_RADIUS_SCALE x size within LAMP_RADIUS_MIN-MAX. */
#define LAMP_RADIUS_SCALE 4.0f
#define LAMP_RADIUS_MIN 1.0f
#define LAMP_RADIUS_MAX 10.0f
float lamp_radius(float size);

/* The lights followed across frames. The title draws a halo only while its lamp is on screen, but
 * the lamp lights what is on screen near it: an unmatched track whose position in_view (when given)
 * says is out of view keeps its level for up to LAMP_HOLD frames instead of fading. A sprite matches the nearest unmatched track within
 * max(LAMP_MATCH_MIN, 0.5 x its radius); a match eases the track's position, colour and weight
 * towards the sprite's and its level up by LAMP_FADE per frame; a track without a match fades by
 * LAMP_FADE per frame and is dropped at 0; a sprite without a track starts one at level 0 with a
 * new id. The output is the LAMP_MAX_LIGHTS (or cap, if smaller) tracks of highest priority
 * (weight x level x radius^2 / (distance to eye^2 + radius^2); x LAMP_KEEP for a track that was in
 * the previous output, so two similar lights do not swap every frame), each with intensity
 * min(weight, 1) x level; tracks at level 0 are left out. */
#define LAMP_MAX_LIGHTS 32
#define LAMP_TRACK_MAX 128
#define LAMP_MATCH_MIN 0.5f
#define LAMP_FADE 0.125f
#define LAMP_KEEP 1.5f
#define LAMP_HOLD 300
typedef struct {
    float pos[3], size, rgb[3], weight, level;
    uint32_t id;
    uint8_t matched, shown;
    uint16_t held;   /* frames kept out of view without a halo */
} LampTrack;
typedef struct {
    LampTrack t[LAMP_TRACK_MAX];
    uint32_t n, next_id;
} LampTracker;
void lamp_tracker_reset(LampTracker *k);
uint32_t lamp_track_update(LampTracker *k, const LampSprite *s, uint32_t n, const float eye[3], LampLight *out, uint32_t cap,
                           int (*in_view)(const float pos[3], void *ctx), void *ctx);

/* Falloff of a light at distance d with radius r (> 0): (1 - x^2)^2 / (1 + LAMP_FALLOFF_K x^2),
 * x = d / r: 1 at the light, smooth and 0 from r on (zero slope there, no ring). The renderer's
 * shader (lamp.frag) uses the same formula. */
#define LAMP_FALLOFF_K 4.0f
/* Characters gain this much more than the world around them (they gain the most: the title lights
 * them flat). */
#define LAMP_CHAR_GAIN 1.35f
float lamp_falloff(float d, float r);

/* ---- --lamp-flicker ----
 * A lamp is picked by the hash of its position (lamp_flicker_seed, on a LAMP_FLICKER_CELL grid):
 * about 1 in LAMP_FLICKER_ONE_IN seeds flicker (lamp_flicker_chosen), the same lamps on every run.
 * lamp_flicker(seed, t) is the brightness factor at time t (seconds), a pure function of t (frame-
 * rate independent): 1 for a lamp that is not picked; for a picked one a faint hum (within
 * LAMP_FLICKER_HUM of 1), now and then a brief dip (LAMP_FLICKER_DIP_MS long at most, about once
 * every 8 s) and rarely a short "dying lamp" stutter (LAMP_FLICKER_STUTTER_DIPS dips at least
 * LAMP_FLICKER_STUTTER_GAP_MS apart: under 3 per second, never a full blackout), never below
 * LAMP_FLICKER_MIN. Events live inside slots of LAMP_FLICKER_SLOT_S seconds, each slot rolled from
 * the seed and its index. */
#define LAMP_FLICKER_CELL 1.0f
#define LAMP_FLICKER_ONE_IN 8u
#define LAMP_FLICKER_MIN 0.3f
#define LAMP_FLICKER_HUM 0.04f
#define LAMP_FLICKER_SLOT_S 1.5
#define LAMP_FLICKER_DIP_MS 250
#define LAMP_FLICKER_STUTTER_DIPS 3
#define LAMP_FLICKER_STUTTER_GAP_MS 400
uint32_t lamp_flicker_seed(const float pos[3]);
int lamp_flicker_chosen(uint32_t seed);
float lamp_flicker(uint32_t seed, double t);

/* The flickering lamps of the last frame, for everything that follows a lamp: its light (halo or
 * level light), shadow, shafts, fog and halo quads. lamp_flicker_update takes the frame's halo
 * lights (lamp_track_update output) and keeps those whose seed is picked as spots; a light's seed
 * is taken from its position the first time its id is seen and kept for that id (a halo's centre
 * moves a little: a lamp near a cell edge must not switch). lamp_flicker_at gives the factor at a
 * point: the nearest spot within its reach (max(LAMP_MATCH_MIN, 0.5 x radius)), else 1.
 * lamp_flicker_apply scales the lights' intensities by it, in place. */
typedef struct {
    float pos[3], reach;
    uint32_t seed;
} LampFlickerSpot;
typedef struct {
    struct {
        uint32_t id, seed;
    } ids[LAMP_TRACK_MAX];
    uint32_t nids, next;   /* the id -> seed cache: a ring, the oldest entry replaced */
    LampFlickerSpot s[LAMP_MAX_LIGHTS];
    uint32_t n;
} LampFlicker;
void lamp_flicker_reset(LampFlicker *f);
void lamp_flicker_update(LampFlicker *f, const LampLight *l, uint32_t n);
float lamp_flicker_at(const LampFlicker *f, const float pos[3], double t);
void lamp_flicker_apply(const LampFlicker *f, LampLight *l, uint32_t n, double t);
#endif
