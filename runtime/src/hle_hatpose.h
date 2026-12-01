/* Worn-hat poses: no more lost or overwritten entries when mods register more hats than the
 * title's table holds (docs/MODDING.md, CfgHat).
 *
 * CfgHat(slot, character, model, offset, rotation) (Lua native 0x27cc80 -> store 0x150dc0) records
 * where a hat model sits on the head joint of one character type (CfgChar id; the Warriors are
 * 1 Cleon, 5 Swan, 11 Ajax, 21 Fox, 26 Vermin, 30 Rembrandt, 33 Snow ...). `slot` only chooses the
 * storage. The table (bss 0x550590, HATPOSE_SLOTS slots of HATPOSE_STRIDE bytes):
 *   +0x000 HATPOSE_ENTRIES poses of 0x20 bytes: offset x, y, z, 1.0, rotation x, y, z, w
 *   +0x600 HATPOSE_ENTRIES names of 0x18 bytes ("none" = free; strncpy 0x17)
 *   +0xa80 the character id of the slot (written by every CfgHat call on the slot)
 * The store takes the slot's first "none" entry (0x150af0, which answers -1 when all 48 are
 * taken). A worn hat (0x2b37b0, called with 0xb for the offset and 0xc for the rotation) asks the
 * table only when the wearer's class uses it (class record +0x11a == 3: the Warriors): the first
 * slot of any index whose id is the wearer's (human +0xac when some slot has it, else +0xa8) and
 * whose names hold the hat model (0x150bb0 / 0x150c90). No entry: offset 0 and rotation 1, the
 * head joint's own frame, so the hat sits inside the head, turned on its side. Other wearers use
 * the hat's own attach transform (CfgObj arguments 21, 22).
 *
 * The title's CfgHats fills its slots to 40-43 hats. Mods that make more headgear fly add their
 * poses to the same slots (Dirty Fights 1.5: 12-13 models in every slot it fills, after the
 * title's own; More hats fly: the two other police caps). Past 48 the title's store writes the
 * entry at index -1: the name over the slot's last pose (garbage numbers for the 48th hat), the
 * pose over the end of the slot before it (its last name and its character id), and the hat
 * itself is never found. Dirty Fights registers its models in name order, so the last ones lost
 * their place on every Warrior: the red cap of the Coney Island dealer (dyn_we_ma2), worn by the
 * player, sat on the side of his head.
 *
 * The fix replaces the store (jmp at 0x150dc0; its first bytes are checked, on any difference
 * nothing is written) with hatpose_store: the title's store while the slot has room; when it is
 * full, the entry goes to a slot of the same character this fix borrowed before, or to a new
 * borrowed slot (one no CfgHat call named, all its names "none", the highest index first), whose
 * id it sets. The title's lookup walks every slot, so it finds the entry there. A later CfgHat
 * that names a borrowed slot for another character is moved the same way. Nothing is written
 * outside a slot; with no slot left the entry is dropped and logged. Installed with mods. */
#ifndef HLE_HATPOSE_H
#define HLE_HATPOSE_H
#include <stdint.h>

#define HATPOSE_STORE 0x00150dc0u   /* the title's CfgHat store (cdecl: slot, id, model, offset[3], rotation[4]) */
#define HATPOSE_TABLE 0x00550590u
#define HATPOSE_STRIDE 0xa84u
#define HATPOSE_SLOTS 51
#define HATPOSE_ENTRIES 48
#define HATPOSE_NAMES 0x600u
#define HATPOSE_NAME_LEN 0x18u
#define HATPOSE_ID 0xa80u

/* Results of hatpose_store. */
enum { HATPOSE_STORED = 0, HATPOSE_MOVED = 1, HATPOSE_DROPPED = -1, HATPOSE_BAD_SLOT = -2 };

/* Stores one CfgHat entry in the table at `table` (the title's layout). Returns HATPOSE_STORED in
 * the named slot, HATPOSE_MOVED (*where = the slot used) or HATPOSE_DROPPED / HATPOSE_BAD_SLOT. */
int hatpose_store(uint8_t *table, int slot, uint32_t id, const char *model, const float *offset, const float *rotation, int *where);
/* The title's lookup (0x150bb0 / 0x150c90): the 8 floats of the first entry for `id` and `model`;
 * 0 when none (the title then uses offset 0 and rotation 1). For tests. */
int hatpose_find(const uint8_t *table, uint32_t id, const char *model, float out[8]);
/* Forgets the borrowed and named slots (a new table; tests). */
void hatpose_reset(void);
/* Writes the hook (once). 1 written, -1 unexpected bytes (nothing written). */
int hle_hatpose_install(void);

#endif
