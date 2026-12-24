/* --wet-chars, --fight-sweat, the title's side (char_sheen.h has the rules and options).
 *
 * Polled once per replayed frame on the frame's (host) thread, no hook:
 *   - rain: the title draws its rain layers (hle_d3d.c counts them as --sky-hd does) only while the
 *     player is outdoors in a rainy level, so they are the rain and cover signal for the wetness;
 *   - fighters: every human of the pool (0x4ff878, 60 slots of 0x668, as combat_debug.h) with a live
 *     collision body: its position (the table 0x4fefe8 by the short at human +0x7a), whether it
 *     attacks (strike mask body +0xa0 non-zero) and its health (human +0xb0 -> +0x144, short): a drop
 *     is a blow taken. Either is an action of csh_fighter_step.
 * The game clock is the title's 1/60 s step counter (frozen while paused); a gap of more than 10 s
 * (a level load) starts over dry.
 * A character draw is matched to a fighter by its bone palette's root (hle_d3d.c records its clip
 * position and takes it back into the world with the frame's world camera: csh_unproject) with
 * csh_match. */
#ifndef HLE_CHARSHEEN_H
#define HLE_CHARSHEEN_H
#include <stdint.h>
#include "char_sheen.h"

/* One frame: raining = the title's rain layers were drawn in it. Reads the step counter and (with
 * cfg->sweat) the fighters. */
void hle_charsheen_frame(const CharSheenConfig *cfg, int raining);
/* The wetness now (0 without cfg->wet). */
float hle_charsheen_wet(void);
/* The sweat of the fighter whose position matches the world point p (0: nobody, or without
 * cfg->sweat); *dist (optional) the horizontal distance to the nearest live fighter (-1: none). */
float hle_charsheen_sweat_at(const float p[3], float *dist);
/* For --stats: live fighters, fighting now, the highest sweat; mean milliseconds of
 * hle_charsheen_frame since the last call (then reset). */
void hle_charsheen_stats(int *live, int *fighting, float *max_sweat, double *frame_ms);

#endif
