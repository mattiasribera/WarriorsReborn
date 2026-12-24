/* --hit-impact, the title's side (cam_fx.h has the pulse).
 *
 * The event: the camera's shake entry (vtable +0xa8 -> 0x3c6c0: this = a player's camera, then who,
 * level, flag; it checks the camera with 0x38720 and calls SetShake 0x39b80). The hit reaction
 * FUN_00187df0 calls it with the shake level of the blow's move (bits 4-5 of its attack data): at
 * 0x187f6b (returning to 0x187f71) for the attacker's camera when a player lands the blow, and at
 * 0x187fab (returning to 0x187fb1) for the victim's camera when a player takes a blow of level 2 or
 * more. Measured in the m8 street fight with X,A combos: finishers level 2, the other blows level 0
 * (no pulse). The same entry also serves the sprint's footfalls and landings (other return
 * addresses, e.g. 0x14d3a): not blows, ignored. Nothing else hooks this entry (--camera-shake and
 * --sim60 patch the shake's update, FUN_00037330). The hook is a watch stub: the title runs exactly as
 * before, its own camera shake included. */
#ifndef HLE_HITIMPACT_H
#define HLE_HITIMPACT_H
#include <stdint.h>

#define HITIMPACT_SITE 0x0003c6c0u      /* the camera's shake entry: push esi; push edi; mov edi,[esp+0xc] */
#define HITIMPACT_SITE_LEN 6
#define HITIMPACT_HIT_RETURN 0x00187f71u   /* after the hit reaction's call for the attacker's camera */
#define HITIMPACT_HURT_RETURN 0x00187fb1u  /* after its call for the victim's camera */

/* Installs the hook when on (the shake scale is --camera-shake's). Returns 1 when running. */
int hle_hitimpact_install(int on, float camera_shake);
/* At the frame's swap: the pulse's values at the title's clock (cam_fx.h hit_impact_eval). */
void hle_hitimpact_frame(float *ca, float shake[2]);
/* Blows by level 1-3 since the start (--stats). */
void hle_hitimpact_stats(uint32_t out[3]);

#endif
