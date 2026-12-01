/* Game-independent test of the worn-hat pose table fix (src/hle_hatpose.h): a planted copy of the
 * title's table, filled past a slot's 48 entries as Dirty Fights does, read back with the title's
 * lookup. */
#include "../src/hle_hatpose.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

#define GUARD 0x40
static uint8_t buf[GUARD + HATPOSE_SLOTS * HATPOSE_STRIDE + GUARD];
static uint8_t *const table = buf + GUARD;

static void fresh(void) {   /* the title's table before CfgHats: every name "none" */
    memset(buf, 0xcd, sizeof buf);
    memset(table, 0, HATPOSE_SLOTS * HATPOSE_STRIDE);
    for (int s = 0; s < HATPOSE_SLOTS; s++)
        for (int e = 0; e < HATPOSE_ENTRIES; e++)
            strcpy((char *)table + s * HATPOSE_STRIDE + HATPOSE_NAMES + e * HATPOSE_NAME_LEN, "none");
    hatpose_reset();
}

static uint32_t id_of(int slot) {
    uint32_t v;
    memcpy(&v, table + slot * HATPOSE_STRIDE + HATPOSE_ID, 4);
    return v;
}

static int guards_intact(void) {
    for (int i = 0; i < GUARD; i++)
        if (buf[i] != 0xcd || buf[GUARD + HATPOSE_SLOTS * HATPOSE_STRIDE + i] != 0xcd) return 0;
    return 1;
}

/* Fills `slot` for character `id` with hats "h<id>_<n>" (offset n, rotation {0, 0, 0, 1}). */
static void fill(int slot, uint32_t id, int count) {
    for (int n = 0; n < count; n++) {
        char name[24];
        const float o[3] = {(float)n, 0, 0}, q[4] = {0, 0, 0, 1};
        snprintf(name, sizeof name, "h%u_%d", id, n);
        hatpose_store(table, slot, id, name, o, q, NULL);
    }
}

int main(void) {
    const float cap_o[3] = {0.15568f, 0.03232f, 0.01368f}, cap_q[4] = {0.53588f, -0.53816f, 0.47265f, -0.44701f};
    float got[8];
    int where = -9;

    /* The title's store while the slot has room: layout, id, lookup. */
    fresh();
    CHECK(hatpose_store(table, 1, 1, "dyn_pimp_va", cap_o, cap_q, &where) == HATPOSE_STORED && where == 1, "room: stored in slot 1 (%d)", where);
    CHECK(!strcmp((char *)table + HATPOSE_STRIDE + HATPOSE_NAMES, "dyn_pimp_va") && id_of(1) == 1, "room: name at +0x600, id at +0xa80");
    CHECK(hatpose_find(table, 1, "dyn_pimp_va", got) && got[0] == cap_o[0] && got[3] == 1.0f && got[4] == cap_q[0] && got[7] == cap_q[3],
          "room: the title's lookup reads offset, 1.0, rotation");
    CHECK(!hatpose_find(table, 5, "dyn_pimp_va", got), "room: another character has no entry");

    /* Snow (id 33, slot 32) after Dirty Fights: 48 hats, then the red cap. Slot 31 is id 32. */
    fresh();
    fill(31, 32, 40);
    fill(32, 33, HATPOSE_ENTRIES);
    float last_before[8];
    CHECK(hatpose_find(table, 33, "h33_47", last_before), "full slot: its 48th hat is there");
    CHECK(hatpose_store(table, 32, 33, "dyn_we_ma2", cap_o, cap_q, &where) == HATPOSE_MOVED && where == HATPOSE_SLOTS - 1,
          "full slot: the red cap moved to the highest free slot (%d)", where);
    CHECK(hatpose_find(table, 33, "dyn_we_ma2", got) && got[0] == cap_o[0] && got[1] == cap_o[1] && got[4] == cap_q[0] && got[7] == cap_q[3],
          "full slot: the title's lookup finds the red cap for Snow with its pose");
    CHECK(id_of(31) == 32 && hatpose_find(table, 32, "h32_39", got) && got[0] == 39.0f, "full slot: the slot before keeps its id and hats");
    CHECK(hatpose_find(table, 33, "h33_47", got) && !memcmp(got, last_before, sizeof got), "full slot: the 48th hat keeps its pose");
    CHECK(guards_intact(), "full slot: nothing written outside the table");

    /* More entries for the same character join the borrowed slot; another character gets the next. */
    CHECK(hatpose_store(table, 32, 33, "dyn_turn_so", cap_o, cap_q, &where) == HATPOSE_MOVED && where == HATPOSE_SLOTS - 1, "same id: same borrowed slot (%d)", where);
    fill(1, 1, HATPOSE_ENTRIES);
    CHECK(hatpose_store(table, 1, 1, "dyn_we_ma2", cap_o, cap_q, &where) == HATPOSE_MOVED && where == HATPOSE_SLOTS - 2, "Cleon: the next free slot (%d)", where);
    CHECK(hatpose_find(table, 1, "dyn_we_ma2", got) && hatpose_find(table, 33, "dyn_turn_so", got) && id_of(HATPOSE_SLOTS - 1) == 33 && id_of(HATPOSE_SLOTS - 2) == 1,
          "two borrowed slots, each with its character");

    /* A CfgHat naming a borrowed slot for another character is moved; the borrowed slot keeps its id. */
    CHECK(hatpose_store(table, HATPOSE_SLOTS - 1, 7, "dyn_late", cap_o, cap_q, &where) == HATPOSE_MOVED && where != HATPOSE_SLOTS - 1,
          "named borrowed slot: moved (%d)", where);
    CHECK(id_of(HATPOSE_SLOTS - 1) == 33 && hatpose_find(table, 7, "dyn_late", got) && hatpose_find(table, 33, "dyn_we_ma2", got),
          "named borrowed slot: both found, its id kept");

    /* A slot some CfgHat named is never borrowed, even while empty. */
    fresh();
    fill(HATPOSE_SLOTS - 1, 9, 1);
    fill(2, 3, HATPOSE_ENTRIES);
    CHECK(hatpose_store(table, 2, 3, "dyn_x", cap_o, cap_q, &where) == HATPOSE_MOVED && where == HATPOSE_SLOTS - 2, "named slot skipped (%d)", where);

    /* No room anywhere: dropped, nothing else changes. */
    fresh();
    for (int s = 0; s < HATPOSE_SLOTS; s++) fill(s, 100 + s, HATPOSE_ENTRIES);
    static uint8_t copy[sizeof buf];
    memcpy(copy, buf, sizeof buf);
    CHECK(hatpose_store(table, 4, 104, "dyn_y", cap_o, cap_q, &where) == HATPOSE_DROPPED && !memcmp(copy, buf, sizeof buf), "all full: dropped, table unchanged");
    CHECK(hatpose_store(table, HATPOSE_SLOTS, 1, "dyn_y", cap_o, cap_q, &where) == HATPOSE_BAD_SLOT && !memcmp(copy, buf, sizeof buf), "slot out of range: refused");

    if (fails) {
        printf("hle_hatpose_test: %d FAILED\n", fails);
        return 1;
    }
    printf("hle_hatpose_test: ALL OK\n");
    return 0;
}
