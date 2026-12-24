/* --wet-chars, --fight-sweat: characters wet from the rain and
 * sweating in long fights.
 *
 * --wet-chars: while the title rains (its rain layers are drawn: the player is outdoors; the title
 * stops them under cover and indoors), every character soaks in over CSH_WET_RISE_S seconds of game
 * time and dries over CSH_WET_DRY_S once the rain stops. Wet clothes turn darker, hair a little
 * darker, and hair and skin take a wet sheen.
 * --fight-sweat: each fighter's skin gains a sweat sheen the longer it fights without a break (its
 * own strike volumes on, or its health falling), up to full after CSH_SWEAT_RISE_S seconds of
 * fighting; CSH_FIGHT_HOLD_S after its last action the fight is over and the sweat fades over
 * CSH_SWEAT_FADE_S.
 *
 * Both are shaded by the lit character draws (--char-lighting; the skin texels by --skin's mask, the
 * hair texels by --hair's): renderer_set_char_sheen(wet, sweat) before each character draw (push
 * words 16..19 of the lit variants, shaders/char_sheen.glsl). Off (the default): it is never
 * called, the words stay 0 and every draw is shaded exactly as before.
 *
 * This file holds the options and the game-independent rules (tests/char_sheen_test.c); the title's
 * side (rain state, fighters' positions and actions, the draws' owners) is in hle_charsheen.c. */
#ifndef CHAR_SHEEN_H
#define CHAR_SHEEN_H
#include <stdint.h>

typedef struct {
    int wet;     /* --wet-chars / --no-wet-chars (default off) */
    int sweat;   /* --fight-sweat / --no-fight-sweat (default off) */
} CharSheenConfig;
#define CHAR_SHEEN_DEFAULTS {0, 0}

/* Parses one option. Returns 1 when opt is one of the four flags above, else 0. */
int char_sheen_arg(CharSheenConfig *c, const char *opt);

/* ---- Wetness (one level for every character) ---- */
#define CSH_WET_RISE_S 6.0f     /* seconds of rain from dry to soaked */
#define CSH_WET_DRY_S 90.0f     /* seconds from soaked to dry without rain */
#define CSH_STEP_MAX 0.25f      /* the most one step advances (a long pause or a hitch does not jump) */
/* The level after dt seconds of game time (raining or not); dt <= 0: unchanged. Kept in 0-1. */
float csh_wet_step(float wet, int raining, float dt);

/* ---- Sweat (per fighter) ---- */
#define CSH_FIGHT_HOLD_S 6.0f    /* a fight goes on this long after a fighter's last action */
#define CSH_SWEAT_RISE_S 75.0f   /* seconds of fighting from dry to full sweat */
#define CSH_SWEAT_FADE_S 40.0f   /* seconds from full sweat to dry after the fight */
typedef struct {
    float sweat;   /* 0-1 */
    float idle;    /* seconds since its last action (>= CSH_FIGHT_HOLD_S: not fighting) */
} CshFighter;
/* A zeroed CshFighter is dry and not fighting. */
void csh_fighter_reset(CshFighter *f);
/* One step of dt seconds of game time; action: it attacked or was hurt during it. While fighting
 * (an action now or within CSH_FIGHT_HOLD_S) the sweat rises by dt / CSH_SWEAT_RISE_S, otherwise
 * it falls by dt / CSH_SWEAT_FADE_S; kept in 0-1. dt <= 0: only an action counts (idle 0). */
void csh_fighter_step(CshFighter *f, int action, float dt);
/* Whether a fighter is in a fight now. */
int csh_fighting(const CshFighter *f);

/* ---- A draw's owner ----
 * The fighter nearest to p (a world point of a character draw: its bone palette's root) among n
 * positions pos (valid[i] 0: skipped): horizontal distance at most CSH_MATCH_XY and height
 * difference at most CSH_MATCH_Z. Returns its index, or -1. */
#define CSH_MATCH_XY 1.5f
#define CSH_MATCH_Z 2.5f
int csh_match(const float p[3], const float (*pos)[3], const uint8_t *valid, int n);

/* A clip position back into the space the matrix m maps from (rows: clip x, y, z, w over the
 * homogeneous point, as a vertex program's c69-c72): solves m (p, 1) = clip for p. A character draw's
 * palette root goes through its own world-view-projection; the world camera of the frame (a world
 * draw's view-projection) takes it back into the world. Returns 0, or -1 (out unchanged) for a
 * singular matrix or a non-finite result. */
int csh_unproject(const float m[4][4], const float clip[4], float out[3]);

#endif
