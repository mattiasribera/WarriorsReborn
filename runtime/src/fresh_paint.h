/* --fresh-paint: a graffiti tag the player sprays looks freshly
 * painted: wet and glossy (lamp highlights glide over it), a few drips run down from its lower edge,
 * and it dries back to the title's own look over --fresh-paint-dry seconds of game time.
 *
 * What the title does (XBE virtual addresses): the tag minigame is a CNSPlayerTag object (0x50c
 * bytes) at [[character + 0xb0] + 0x13c] while the player sprays (created by the state update
 * 0x193ea0, freed when the tag ends); its +0x4f4 / +0x268 is the share of the outline traced
 * (0x193450). The wall tag is the level object whose handle is at character + 0x32c (Lua
 * `Objects.part_spray_tagN`, `HuTag`): its world position (the tag's centre) at +0x04. The title
 * draws that tag as one textured quad (FVF 0x142, 4 vertices, alpha blended, no depth write) in
 * the world particle pass, the tag's own texture on it, widening from its left edge as the outline
 * is traced (message 0x41, the traced share). Tags painted before the session (restored from the
 * save with `ProcessTag`) never had a CNSPlayerTag: they are left alone.
 *
 * So the runtime (hle_d3d.c) reads the tagging players at each Swap into paint_tags_update, and
 * when a wet tag's quad is recorded it adds, drawn right after that quad: the sheen (the quad again
 * as a grid, adding light where the tag's texture has paint: the specular reflection of the last
 * frame's lamp halos and of a soft light above the viewer, times the wetness) and the drips (thin
 * streaks in the tag's dominant colour from the lowest paint of a few columns of its texture,
 * growing down over a few seconds, with a glossy highlight). Everything is a pure function of the
 * tag's id and the game clock (the same at 30 and 60 Hz, still while paused), from fixed pools. */
#ifndef FRESH_PAINT_H
#define FRESH_PAINT_H
#include <stdint.h>

#define PAINT_DRY_DEFAULT 90.0f   /* seconds of game time from the end of spraying to dry */
#define PAINT_DRY_MIN 30.0f
#define PAINT_DRY_MAX 300.0f
typedef struct {
    int on;        /* --fresh-paint / --no-fresh-paint */
    float dry_s;   /* --fresh-paint-dry 30-300 */
} FreshPaintConfig;
#define FRESH_PAINT_DEFAULTS {0, PAINT_DRY_DEFAULT}

/* Parses one option (val: the next argument or NULL). Returns the arguments consumed (1 or 2), 0
 * when opt is not a fresh-paint option, -1 for a missing or out-of-range value (c unchanged). */
int fresh_paint_arg(FreshPaintConfig *c, const char *opt, const char *val);

/* The wet tags: at most PAINT_MAX_TAGS at once (a new one takes the place of the driest). */
#define PAINT_MAX_TAGS 4
typedef struct {
    uint8_t used, painting;
    uint32_t handle;     /* the wall tag object's handle */
    float pos[3];        /* its centre (world) */
    uint32_t start_ms;   /* game clock when the spraying started */
    uint32_t done_ms;    /* game clock when it was last seen being sprayed */
    uint32_t id;         /* 1, 2, ... in the order the tags were started (drip seeds) */
    uint64_t tex;        /* the texture of its quad, learnt at the first match (0: none yet) */
} PaintTag;
typedef struct {
    PaintTag t[PAINT_MAX_TAGS];
    uint32_t next_id;
} PaintTags;
/* A player spraying now: the tag object's handle and centre. */
typedef struct {
    uint32_t handle;
    float pos[3];
} PaintSeen;
/* At a Swap: the tags being sprayed now (seen, n of them) start or stay painting (same handle, or a
 * centre within PAINT_SAME_DIST of a wet tag's: spraying the same wall again), the others stop;
 * tags dry for dry_s seconds are dropped. Returns the tags in use. */
#define PAINT_SAME_DIST 0.5f
int paint_tags_update(PaintTags *tags, const PaintSeen *seen, int n, uint32_t now_ms, float dry_s);
/* Wetness 0-1: 1 while sprayed, then falling smoothly to 0 at dry_s seconds after the spraying. */
float paint_wetness(const PaintTag *t, uint32_t now_ms, float dry_s);
/* The wet tag whose centre lies within PAINT_MATCH_DIST of c (the centre of a quad), or NULL. */
#define PAINT_MATCH_DIST 1.2f
PaintTag *paint_tag_near(PaintTags *tags, const float c[3]);

/* A tag texture (level 0, 0xAARRGGBB): its dominant colour (alpha-weighted mean of the painted
 * texels, the saturated ones counting more than grey outlines and highlights, 0-1) and, for each
 * of PAINT_COLS columns, the lowest painted row as v (0 top, 1 bottom; -1 none). Painted: alpha
 * at least PAINT_ALPHA_MIN. Returns 0, or -1 for an empty or unpainted texture. */
#define PAINT_COLS 16
#define PAINT_ALPHA_MIN 128
typedef struct {
    float rgb[3];
    float bottom_v[PAINT_COLS];
} PaintTexInfo;
int paint_tex_analyze(const uint32_t *argb, uint32_t w, uint32_t h, PaintTexInfo *out);

/* A tag quad: its four corners (world) and their texture coordinates. Gives the affine map
 * world = o + u du + v dv and the unit normal towards eye; 0, or -1 when degenerate (the quad has
 * no width yet: nothing traced) or not upright (normal within 70 degrees of vertical). */
typedef struct {
    float o[3], du[3], dv[3], n[3];
    float u0, u1, v0, v1;   /* the uv rectangle the quad covers */
} PaintQuad;
int paint_quad(const float w[4][3], const float uv[4][2], const float eye[3], PaintQuad *q);

/* A light for the sheen: position, colour (0-1, times its strength) and reach (world units). */
typedef struct {
    float pos[3];
    float rgb[3];
    float radius;
} PaintLight;
#define PAINT_MAX_LIGHTS 8

/* One vertex of the extra geometry: world position, texture coordinates (the tag's texture for the
 * sheen, the drip texture for the drips) and ARGB colours: body (the drips' paint) and gloss (the
 * light added: the sheen, the drips' highlight). */
typedef struct {
    float pos[3];
    float uv[2];
    uint32_t body, gloss;
} PaintVert;

/* The sheen: the quad's uv rectangle as a PAINT_GX x PAINT_GY grid, each vertex's gloss the
 * Blinn-Phong highlight (exponent PAINT_SHININESS) of the lights plus a broad one (exponent
 * PAINT_SKY_SHININESS) of a soft light PAINT_SKY_OUT in front of the tag and PAINT_SKY_RISE above it
 * (the street's glow: a sheen even without a lamp in view), and a faint gloss that grows at grazing angles, all times wet. Writes the vertices
 * (PAINT_SHEEN_VERTS) and indices (PAINT_SHEEN_INDICES, triangles); returns the vertex count, 0 when
 * wet is 0. */
#define PAINT_GX 8
#define PAINT_GY 6
#define PAINT_SHEEN_VERTS ((PAINT_GX + 1) * (PAINT_GY + 1))
#define PAINT_SHEEN_INDICES (PAINT_GX * PAINT_GY * 6)
#define PAINT_SHININESS 40.0f
#define PAINT_SKY_OUT 2.5f
#define PAINT_SKY_RISE 0.8f
#define PAINT_SKY_SHININESS 6.0f
#define PAINT_SKY_LEVEL 0.55f
#define PAINT_BASE_GLOSS 0.12f
int paint_sheen(const PaintQuad *q, const float eye[3], const PaintLight *lights, int nl, float wet, PaintVert *v, uint32_t *idx);

/* The drips of tag id: PAINT_DRIPS of them, each from the lowest paint of a column of the texture
 * (tex->bottom_v; columns picked by the id), PAINT_DRIP_W0-W1 wide, starting PAINT_DRIP_T0-T1 s
 * after the spraying began and running down to PAINT_DRIP_L0-L1 (scaled by the tag's height over
 * 1 m) with an easing of PAINT_DRIP_TAU s; age_s: seconds since the spraying began. The paint is
 * the tag's dominant colour, fading out over the last part of the drying (wet under
 * PAINT_DRIP_FADE); the highlight is white times PAINT_DRIP_GLOSS times wet. Each drip is a quad a little in front of the
 * wall (PAINT_DRIP_LIFT), uv over the drip texture. Writes 4 vertices and 6 indices per drip that
 * has started; returns the drips written. */
#define PAINT_DRIPS 5
#define PAINT_DRIP_W0 0.025f
#define PAINT_DRIP_W1 0.045f
#define PAINT_DRIP_L0 0.07f
#define PAINT_DRIP_L1 0.30f
#define PAINT_DRIP_T0 0.4f
#define PAINT_DRIP_T1 3.5f
#define PAINT_DRIP_TAU 1.6f
#define PAINT_DRIP_FADE 0.35f
#define PAINT_DRIP_LIFT 0.004f
#define PAINT_DRIP_GLOSS 0.6f
int paint_drips(const PaintQuad *q, const PaintTexInfo *tex, uint32_t id, float age_s, float wet, PaintVert *v, uint32_t *idx);

/* The drip texture, PAINT_TEX_W x PAINT_TEX_H B8G8R8A8 (0xAARRGGBB), top = where the drip leaves
 * the tag: alpha the drip's shape (thin at the top, a rounded bead at the bottom), rgb its highlight
 * (a bright line off-centre, black elsewhere). */
#define PAINT_TEX_W 16
#define PAINT_TEX_H 64
void paint_drip_texture(uint32_t *px);

#endif
