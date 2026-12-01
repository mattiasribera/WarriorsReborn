/* Game-independent --mesh-pack-lod test (src/mesh_lod.c): option parsing, the lens-scaled distance,
 * the HD decision with hysteresis and the per-character memory across frames. */
#include "../src/mesh_lod.h"
#include <math.h>
#include <stdio.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void test_parse(void) {
    MeshLodConfig c = MESH_LOD_DEFAULTS;
    CHECK(c.on && c.dist == MESH_LOD_DEFAULT_DIST, "on by default at the default distance");
    CHECK(mesh_lod_parse(&c, "off") == 0 && !c.on, "off: every character keeps the pack's mesh (today's behaviour)");
    CHECK(mesh_lod_parse(&c, "on") == 0 && c.on && c.dist == MESH_LOD_DEFAULT_DIST, "on: the default distance");
    CHECK(mesh_lod_parse(&c, "12.5") == 0 && c.on && c.dist == 12.5f, "a distance in metres");
    CHECK(mesh_lod_parse(&c, "4") == 0 && c.on && c.dist == 4.0f, "an integer distance");
    MeshLodConfig was = c;
    CHECK(mesh_lod_parse(&c, "") == -1 && c.on == was.on && c.dist == was.dist, "empty: invalid, unchanged");
    CHECK(mesh_lod_parse(&c, "near") == -1 && c.dist == was.dist, "a word: invalid");
    CHECK(mesh_lod_parse(&c, "8m") == -1, "trailing characters: invalid");
    CHECK(mesh_lod_parse(&c, "0") == -1 && mesh_lod_parse(&c, "-3") == -1, "zero and negative: invalid");
    CHECK(mesh_lod_parse(&c, "0.4") == -1 && mesh_lod_parse(&c, "1001") == -1, "outside 0.5-1000: invalid");
    CHECK(mesh_lod_parse(&c, "nan") == -1 && mesh_lod_parse(&c, "inf") == -1, "not finite: invalid");
}

static void test_scaled_dist(void) {
    CHECK(fabsf(mesh_lod_scaled_dist(10, MESH_LOD_REF_PY) - 10) < 1e-4f, "at the reference lens the view distance itself");
    CHECK(fabsf(mesh_lod_scaled_dist(10, 2 * MESH_LOD_REF_PY) - 5) < 1e-4f, "a lens zoomed 2x: as large on screen as at half the distance");
    CHECK(mesh_lod_scaled_dist(10, 0) < 0, "unusable projection: unknown");
    CHECK(mesh_lod_scaled_dist(-1, MESH_LOD_REF_PY) < 0 && mesh_lod_scaled_dist(NAN, MESH_LOD_REF_PY) < 0, "behind the camera or NaN: unknown");
}

static void test_decision(void) {
    const float d = 8;
    CHECK(mesh_lod_hd(5, d, -1) == 1, "first seen near: HD");
    CHECK(mesh_lod_hd(8, d, -1) == 1, "first seen at the distance: HD");
    CHECK(mesh_lod_hd(8.5f, d, -1) == 0, "first seen past it: the original");
    CHECK(mesh_lod_hd(-1, d, -1) == 1 && mesh_lod_hd(-1, d, 0) == 1, "unknown distance: HD (as without the LOD)");
    /* hysteresis: HD -> original only past dist x MESH_LOD_BAND; original -> HD at dist */
    CHECK(mesh_lod_hd(d * MESH_LOD_BAND - 0.01f, d, 1) == 1, "HD stays HD inside the band");
    CHECK(mesh_lod_hd(d * MESH_LOD_BAND + 0.01f, d, 1) == 0, "HD becomes the original past the band");
    CHECK(mesh_lod_hd(d + 0.01f, d, 0) == 0, "the original stays inside the band");
    CHECK(mesh_lod_hd(d - 0.01f, d, 0) == 1, "the original becomes HD at the distance");
}

static void test_memory(void) {
    MeshLodConfig c = MESH_LOD_DEFAULTS;
    c.dist = 8;
    const float far_in_band[3] = {0, 0, -9}, other[3] = {3, 0, -9};
    mesh_lod_reset();
    /* frame 1: a character walks into the band from near (HD) */
    CHECK(mesh_lod_decide(&c, 1, 0xA, (const float[3]){0, 0, -7.9f}, MESH_LOD_REF_PY) == 1, "near: HD");
    CHECK(mesh_lod_decide(&c, 2, 0xA, far_in_band, MESH_LOD_REF_PY) == 1, "the same character in the band next frame: still HD");
    CHECK(mesh_lod_decide(&c, 3, 0xA, (const float[3]){0, 0, -9.2f}, MESH_LOD_REF_PY) == 1, "still in the band: HD");
    CHECK(mesh_lod_decide(&c, 4, 0xA, (const float[3]){0, 0, -10.5f}, MESH_LOD_REF_PY) == 0, "past the band: the original");
    CHECK(mesh_lod_decide(&c, 5, 0xA, far_in_band, MESH_LOD_REF_PY) == 0, "back into the band from far: stays the original");
    /* another character of the same mesh far from it starts fresh (no hysteresis borrowed) */
    CHECK(mesh_lod_decide(&c, 5, 0xA, other, MESH_LOD_REF_PY) == 0, "a second character of the mesh, first seen in the band: the original");
    CHECK(mesh_lod_decide(&c, 6, 0xA, (const float[3]){0, 0, -7.5f}, MESH_LOD_REF_PY) == 1, "the first one walks in: HD");
    CHECK(mesh_lod_decide(&c, 6, 0xA, other, MESH_LOD_REF_PY) == 0, "the second keeps its own state (the original)");
    CHECK(mesh_lod_decide(&c, 7, 0xA, (const float[3]){0, 0, -8.6f}, MESH_LOD_REF_PY) == 1, "the first, back in the band: its own HD state");
    /* a different mesh at the same spot does not inherit the state */
    mesh_lod_reset();
    CHECK(mesh_lod_decide(&c, 10, 0xA, (const float[3]){0, 0, -7.9f}, MESH_LOD_REF_PY) == 1, "mesh A near: HD");
    CHECK(mesh_lod_decide(&c, 11, 0xB, far_in_band, MESH_LOD_REF_PY) == 0, "mesh B in the band, first seen: the original");
    /* the state is only last frame's: a gap forgets it */
    CHECK(mesh_lod_decide(&c, 11, 0xA, far_in_band, MESH_LOD_REF_PY) == 1, "mesh A moved into the band: HD");
    CHECK(mesh_lod_decide(&c, 13, 0xA, far_in_band, MESH_LOD_REF_PY) == 0, "two frames later (not seen in frame 12): decided afresh");
    /* several draws of one character in a frame (body, head): each finds last frame's */
    mesh_lod_reset();
    CHECK(mesh_lod_decide(&c, 20, 0xC, (const float[3]){0, 0, -7.9f}, MESH_LOD_REF_PY) == 1 &&
              mesh_lod_decide(&c, 20, 0xD, (const float[3]){0, 0.7f, -7.9f}, MESH_LOD_REF_PY) == 1,
          "body and head near: HD");
    CHECK(mesh_lod_decide(&c, 21, 0xC, (const float[3]){0, 0, -9}, MESH_LOD_REF_PY) == 1 &&
              mesh_lod_decide(&c, 21, 0xD, (const float[3]){0, 0.7f, -9}, MESH_LOD_REF_PY) == 1,
          "both in the band: both stay HD");
    /* off: always the pack's mesh */
    MeshLodConfig off = c;
    off.on = 0;
    CHECK(mesh_lod_decide(&off, 30, 0xA, (const float[3]){0, 0, -500}, MESH_LOD_REF_PY) == 1, "off: HD at any distance");
    /* a zoomed cutscene close-up of a far character is HD */
    CHECK(mesh_lod_decide(&c, 31, 0xE, (const float[3]){0, 0, -20}, 4 * MESH_LOD_REF_PY) == 1, "20 m through a 4x lens: HD");
    CHECK(mesh_lod_decide(&c, 31, 0xF, (const float[3]){0, 0, -20}, MESH_LOD_REF_PY) == 0, "20 m through the reference lens: the original");
}

/* offscreen passes (the title's character shadow maps, drawn before the frame's camera pass): the
 * pack's mesh when the camera pass took it for that mesh last frame (or already this frame) */
static void test_offscreen(void) {
    MeshLodConfig c = MESH_LOD_DEFAULTS;
    c.dist = 8;
    mesh_lod_reset();
    CHECK(mesh_lod_offscreen(&c, 40, 0xA) == 0, "never drawn by the camera: the title's mesh");
    mesh_lod_decide(&c, 40, 0xA, (const float[3]){0, 0, -3}, MESH_LOD_REF_PY);   /* near: HD */
    mesh_lod_decide(&c, 40, 0xB, (const float[3]){0, 0, -30}, MESH_LOD_REF_PY);  /* far */
    mesh_lod_decide(&c, 40, 0xC, (const float[3]){1, 0, -30}, MESH_LOD_REF_PY);  /* C far ... */
    mesh_lod_decide(&c, 40, 0xC, (const float[3]){0, 0, -2}, MESH_LOD_REF_PY);   /* ... and another C near */
    CHECK(mesh_lod_offscreen(&c, 40, 0xA) == 1, "same frame, after the camera pass: HD for the near mesh");
    CHECK(mesh_lod_offscreen(&c, 41, 0xA) == 1, "next frame, before its camera pass: last frame's HD");
    CHECK(mesh_lod_offscreen(&c, 41, 0xB) == 0, "a mesh only far last frame: the title's mesh");
    CHECK(mesh_lod_offscreen(&c, 41, 0xC) == 1, "a mesh near for any character: HD (its own shadow matches)");
    CHECK(mesh_lod_offscreen(&c, 43, 0xA) == 0, "decisions older than last frame are not used");
    MeshLodConfig off = c;
    off.on = 0;
    CHECK(mesh_lod_offscreen(&off, 41, 0xB) == 1, "off: HD");
}

int main(void) {
    test_offscreen();
    test_parse();
    test_scaled_dist();
    test_decision();
    test_memory();
    if (fails) {
        printf("%d FAILED\n", fails);
        return 1;
    }
    printf("ALL OK\n");
    return 0;
}
