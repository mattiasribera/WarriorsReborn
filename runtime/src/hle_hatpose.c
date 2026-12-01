/* Worn-hat poses past the title's 48 per slot (hle_hatpose.h). */
#include "hle_hatpose.h"
#include <stdio.h>
#include <string.h>

static uint8_t *slot_at(uint8_t *table, int slot) { return table + (uint32_t)slot * HATPOSE_STRIDE; }
static char *name_at(uint8_t *s, int e) { return (char *)s + HATPOSE_NAMES + (uint32_t)e * HATPOSE_NAME_LEN; }

/* The title's 0x150af0: the first "none" entry, -1 when all are taken. */
static int free_entry(uint8_t *s) {
    for (int e = 0; e < HATPOSE_ENTRIES; e++)
        if (!strcmp(name_at(s, e), "none")) return e;
    return -1;
}

static void put(uint8_t *s, int e, const char *model, const float *o, const float *q) {
    char *n = name_at(s, e);
    const float pose[8] = {o[0], o[1], o[2], 1.0f, q[0], q[1], q[2], q[3]};
    n[0x17] = 0;
    strncpy(n, model, 0x17);
    memcpy(s + (uint32_t)e * 0x20, pose, sizeof pose);
}

/* Slots some CfgHat call named, and the ones this fix borrowed (with the id it gave them). */
static uint8_t named[HATPOSE_SLOTS], borrowed[HATPOSE_SLOTS];
static uint32_t borrowed_id[HATPOSE_SLOTS];

void hatpose_reset(void) {
    memset(named, 0, sizeof named);
    memset(borrowed, 0, sizeof borrowed);
}

/* Where an entry for `id` goes when its slot is full: a slot borrowed for `id` with room, else a
 * new one (never named, all names "none"), the highest index first; -1 when none is left. */
static int borrow(uint8_t *table, uint32_t id) {
    for (int k = HATPOSE_SLOTS - 1; k >= 0; k--)
        if (borrowed[k] && borrowed_id[k] == id && free_entry(slot_at(table, k)) >= 0) return k;
    for (int k = HATPOSE_SLOTS - 1; k >= 0; k--) {
        if (named[k] || borrowed[k]) continue;
        uint8_t *s = slot_at(table, k);
        int e = 0;
        while (e < HATPOSE_ENTRIES && !strcmp(name_at(s, e), "none")) e++;
        if (e < HATPOSE_ENTRIES) continue;
        borrowed[k] = 1, borrowed_id[k] = id;
        memcpy(s + HATPOSE_ID, &id, 4);
        return k;
    }
    return -1;
}

int hatpose_store(uint8_t *table, int slot, uint32_t id, const char *model, const float *offset, const float *rotation, int *where) {
    if (slot < 0 || slot >= HATPOSE_SLOTS) return HATPOSE_BAD_SLOT;
    uint8_t *s = slot_at(table, slot);
    int e = -1, used = slot;
    if (!borrowed[slot]) {   /* the title's store: the slot's id, its first free entry */
        named[slot] = 1;
        memcpy(s + HATPOSE_ID, &id, 4);
        e = free_entry(s);
    } else if (borrowed_id[slot] == id) {
        e = free_entry(s);
    }
    if (e < 0) {   /* full (the title wrote at index -1), or borrowed for another character */
        used = borrow(table, id);
        if (used < 0) return HATPOSE_DROPPED;
        s = slot_at(table, used);
        e = free_entry(s);
    }
    put(s, e, model, offset, rotation);
    if (where) *where = used;
    return used == slot ? HATPOSE_STORED : HATPOSE_MOVED;
}

int hatpose_find(const uint8_t *table, uint32_t id, const char *model, float out[8]) {
    for (int slot = 0; slot < HATPOSE_SLOTS; slot++) {
        uint8_t *s = slot_at((uint8_t *)table, slot);
        uint32_t sid;
        memcpy(&sid, s + HATPOSE_ID, 4);
        if (sid != id) continue;
        for (int e = 0; e < HATPOSE_ENTRIES; e++)
            if (!strcmp(name_at(s, e), model)) {
                memcpy(out, s + (uint32_t)e * 0x20, 8 * sizeof(float));
                return 1;
            }
    }
    return 0;
}

/* The hook: the title's store's own arguments (cdecl; jumped to, so it returns to lua_CfgHat). */
__attribute__((force_align_arg_pointer, cdecl, used)) static void hook_store(int slot, uint32_t id, const char *model, const float *offset, const float *rotation) {
    static uint8_t told[HATPOSE_SLOTS];
    int where = -1;
    const int r = hatpose_store((uint8_t *)(uintptr_t)HATPOSE_TABLE, slot, id, model, offset, rotation, &where);
    if (r == HATPOSE_MOVED && !told[where]) {
        told[where] = 1;
        printf("[hats] CfgHat: slot %d (character %u) holds %d hats; %s and the next ones go to slot %d\n", slot, id, HATPOSE_ENTRIES, model, where);
    } else if (r < 0) {
        printf("[hats] CfgHat: no room for %s (slot %d, character %u): not stored\n", model, slot, id);
    }
}

int hle_hatpose_install(void) {
    static int done;
    /* sub esp,0x20; push esi; mov esi,[esp+0x28]; imul esi,esi,0xa84; push edi; add esi,0x550590:
     * pins the slot stride and the table address the replacement store hard-codes */
    static const uint8_t want[] = {0x83, 0xec, 0x20, 0x56, 0x8b, 0x74, 0x24, 0x28, 0x69, 0xf6, 0x84, 0x0a,
                                   0x00, 0x00, 0x57, 0x81, 0xc6, 0x90, 0x05, 0x55, 0x00};
    uint8_t *p = (uint8_t *)(uintptr_t)HATPOSE_STORE;
    if (done) return done;
    if (memcmp(p, want, sizeof want)) {
        printf("[hats] CfgHat store at %08x holds other bytes: hat poses past 48 per slot are lost\n", HATPOSE_STORE);
        return done = -1;
    }
    const int32_t rel = (int32_t)((uintptr_t)hook_store - (uintptr_t)(p + 5));
    p[0] = 0xe9;
    memcpy(p + 1, &rel, 4);
    return done = 1;
}
