/* --fight-fx, the title's side (fight_fx.h has the effect itself).
 *
 * Events, from the entries --combat-debug documents (combat_debug.h; XBE virtual addresses):
 *   - a blow lands: the attacker's contact entry (human vtable +0x7c, 0x14dbc0) or a held weapon's
 *     (+0x78, 0x2a5250), the contact record's first argument: +0x30 the victim, +0x6c the world
 *     point of contact. Sparks and a flash there (a weapon's: more of them).
 *   - the blow hurts: AddDamage (0x1867c0: target, amount, source) with an amount > 0 on a character
 *     hit within FIGHTFX_BLOOD_STEPS: glossy blood drops from the point of contact, falling to the
 *     ground under that character (the bottom of its body shapes) and leaving pools there.
 *   - a character falls: its body part shapes (body +0x6c, whatever their flags), top minus bottom, feed
 *     the fall detector (fight_fx.h ffx_fall_update) once per frame: dust at the volumes' centre on
 *     the ground.
 * The hooks are watch stubs: the title runs exactly as before. With --combat-debug, which hooks the
 * same entries, its handlers pass the events on instead (combat_debug_contact_cb / _damage_cb).
 * Events are queued under a lock (the hooks run on the title's threads); the particles move at the
 * frame's swap on the title's clock (the 1/60 s step counter: frozen while paused). */
#ifndef HLE_FIGHTFX_H
#define HLE_FIGHTFX_H
#include <stdint.h>
#include "fight_fx.h"

#define FIGHTFX_BLOOD_STEPS 6   /* damage this many 1/60 s steps after the contact still bleeds there */

extern FightFxConfig hle_fightfx;   /* the options (main.c) */
extern int hle_fightfx_on;          /* installed and running */

/* Installs the hooks when hle_fightfx.on (after combat_debug_install). Returns 1 when running. */
int hle_fightfx_install(void);
/* At the frame's swap (the title's render thread): advances the particles to the title's clock, runs
 * the fall detector and writes the draw list (fight_fx.h ffx_snapshot). Returns the count. */
int hle_fightfx_frame(FfxDraw *out, int max, int *n_alpha);
/* The title's character slots (the human pool). */
#define HLE_CHAR_SLOTS 60
/* Character slot i's body shapes now (the title's thread, e.g. at the swap; --wet-footprints reads them
 * too): bottom and top z of its body part shapes and their centre (x, y). 1, or 0 for an empty slot or
 * one without shapes near it. */
int hle_fightfx_extent(int i, float *bottom, float *top, float c[2]);
/* Events and timing for --stats: blows, bleeding blows, falls since the start; since the last call
 * (then reset): the mean milliseconds of hle_fightfx_frame and the lowest and highest body heights
 * the fall detector saw (metres). */
void hle_fightfx_stats(uint32_t *hits, uint32_t *bleeds, uint32_t *falls, double *frame_ms, float heights[2]);

#endif
