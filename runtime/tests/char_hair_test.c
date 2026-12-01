/* Game-independent test of --char-hair (src/char_hair.h, src/char_hair.c): the options, the shells'
 * layers and offsets, the level of detail, which triangles grow hair from a hair mask,
 * the hair's compact mesh and the strand direction from the crown. */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "../src/char_hair.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
static int near(float a, float b, float e) { return fabsf(a - b) <= e; }
static float dot3(const float *a, const float *b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

static void test_options(void) {
    CharHairConfig c = CHAR_HAIR_DEFAULTS;
    CHECK(!c.on && c.shells == CHAR_HAIR_SHELLS_DEFAULT && c.length == CHAR_HAIR_LENGTH_DEFAULT, "off by default, default shells and length");
    CHECK(char_hair_arg(&c, "--hair", NULL) == 0 && !c.on, "other options are not consumed");
    CHECK(char_hair_arg(&c, "--char-hair", NULL) == 1 && c.on, "--char-hair turns it on");
    CHECK(char_hair_arg(&c, "--no-char-hair", NULL) == 1 && !c.on, "--no-char-hair turns it off");
    CHECK(char_hair_arg(&c, "--char-hair-shells", "16") == 2 && c.shells == 16, "--char-hair-shells 16");
    CHECK(char_hair_arg(&c, "--char-hair-shells", "33") == -1 && c.shells == 16, "33 shells: rejected, unchanged");
    CHECK(char_hair_arg(&c, "--char-hair-shells", "-1") == -1 && c.shells == 16, "-1 shells: rejected");
    for (int k = 1; k <= 32; k++) {
        char b[8];
        snprintf(b, sizeof b, "%d", k);
        CHECK(char_hair_arg(&c, "--char-hair-shells", b) == 2 && c.shells == k, "%d shells accepted", k);
    }
    /* 0: the strand shading only (no shell layers drawn, none of the frame's budget used) */
    CHECK(char_hair_arg(&c, "--char-hair-shells", "0") == 2 && c.shells == 0, "0 shells: accepted (shading only)");
    CHECK(char_hair_lod(c.shells, 1.0f) == 0 && char_hair_lod(c.shells, 5.0f) == 0, "0 shells: no layers at any distance");
    {
        const float dist[3] = {1.0f, 3.0f, 0.5f};
        int want[3], out[3];
        for (int i = 0; i < 3; i++) want[i] = char_hair_lod(c.shells, dist[i]);
        char_hair_allot(dist, want, 3, CHAR_HAIR_FRAME_LAYERS, out);
        CHECK(out[0] == 0 && out[1] == 0 && out[2] == 0, "0 shells: nothing allotted (%d %d %d)", out[0], out[1], out[2]);
    }
    CHECK(char_hair_arg(&c, "--char-hair-shells", "16") == 2 && c.shells == 16, "back to 16");
    CHECK(char_hair_arg(&c, "--char-hair-shells", "8x") == -1 && c.shells == 16, "not a number: rejected");
    CHECK(char_hair_arg(&c, "--char-hair-shells", NULL) == -1, "missing value: rejected");
    CHECK(char_hair_arg(&c, "--char-hair-length", "0.02") == 2 && near(c.length, 0.02f, 1e-7f), "--char-hair-length 0.02");
    CHECK(char_hair_arg(&c, "--char-hair-length", "0.5") == -1 && near(c.length, 0.02f, 1e-7f), "too long: rejected, unchanged");
    CHECK(char_hair_arg(&c, "--char-hair-length", "0.001") == -1, "too short: rejected");
    CHECK(char_hair_arg(&c, "--char-hair-length", "") == -1, "empty: rejected");
    CHECK(char_hair_arg(&c, "--char-hair-length", NULL) == -1, "missing value: rejected");
}

static void test_layers(void) {
    CHECK(char_hair_layer_t(1, 4) == 0.25f && char_hair_layer_t(4, 4) == 1.0f, "k / n");
    CHECK(char_hair_layer_t(0, 4) == 0.0f && char_hair_layer_t(5, 4) == 0.0f && char_hair_layer_t(1, 0) == 0.0f, "outside 1..n: 0");
    /* the offset: along the (normalised) normal by length x t, the droop down by DROOP x length x t^2 */
    const float p[3] = {0.1f, 0.2f, 1.6f}, n[3] = {0, 2, 0};
    float o[3];
    char_hair_shell_pos(p, n, 0.5f, 0.02f, o);
    CHECK(near(o[0], 0.1f, 1e-6f) && near(o[1], 0.2f + 0.01f, 1e-6f) && near(o[2], 1.6f - CHAR_HAIR_DROOP * 0.02f * 0.25f, 1e-6f),
          "half way: %f %f %f", o[0], o[1], o[2]);
    char_hair_shell_pos(p, n, 0.0f, 0.02f, o);
    CHECK(o[0] == p[0] && o[1] == p[1] && o[2] == p[2], "layer 0 is the surface");
    const float up[3] = {0, 0, 1};
    char_hair_shell_pos(p, up, 1.0f, 0.02f, o);
    CHECK(near(o[2], 1.6f + 0.02f - CHAR_HAIR_DROOP * 0.02f, 1e-6f), "on the crown the droop shortens the tip: %f", o[2]);
    const float z[3] = {0, 0, 0};
    char_hair_shell_pos(p, z, 1.0f, 0.02f, o);
    CHECK(o[0] == p[0] && o[1] == p[1] && near(o[2], 1.6f - CHAR_HAIR_DROOP * 0.02f, 1e-6f), "no normal: only the droop");
}

static void test_lod(void) {
    CHECK(char_hair_lod(10, 1.0f) == 10 && char_hair_lod(10, CHAR_HAIR_LOD_NEAR) == 10, "all shells up close");
    CHECK(char_hair_lod(10, 2 * CHAR_HAIR_LOD_NEAR) == 5, "half at twice the distance");
    CHECK(char_hair_lod(10, CHAR_HAIR_LOD_FAR - 0.1f) == CHAR_HAIR_LOD_MIN, "at least the minimum before far");
    CHECK(char_hair_lod(10, CHAR_HAIR_LOD_FAR) == 0 && char_hair_lod(10, 100) == 0, "none far away");
    CHECK(char_hair_lod(10, 0) == 0 && char_hair_lod(10, -2) == 0 && char_hair_lod(10, NAN) == 0, "behind the camera or unknown: none");
    CHECK(char_hair_lod(1, 10) == 1 && char_hair_lod(0, 1) == 0, "one shell stays one; none stays none");
    int prev = 99, mono = 1;
    for (float d = 0.5f; d < 30; d += 0.25f) {
        const int k = char_hair_lod(16, d);
        mono &= k <= prev;
        prev = k;
    }
    CHECK(mono, "never more shells further away");
    /* the layers of a reduced stack: evenly spread over the full stack's, ending at the outer one */
    int ks[16], ok = 1;
    for (int i = 1; i <= 5; i++) ks[i] = char_hair_lod_layer(i, 5, 10);
    CHECK(ks[1] == 2 && ks[2] == 4 && ks[3] == 6 && ks[4] == 8 && ks[5] == 10, "5 of 10: every second (%d %d %d %d %d)", ks[1], ks[2], ks[3], ks[4], ks[5]);
    for (int i = 1; i <= 10; i++) ok &= char_hair_lod_layer(i, 10, 10) == i;
    CHECK(ok, "all of them: each once");
    for (int i = 1; i <= 3; i++) ks[i] = char_hair_lod_layer(i, 3, 10);
    CHECK(ks[1] >= 1 && ks[1] < ks[2] && ks[2] < ks[3] && ks[3] == 10, "3 of 10: increasing, the outer last (%d %d %d)", ks[1], ks[2], ks[3]);
    CHECK(char_hair_lod_layer(0, 3, 10) == 0 && char_hair_lod_layer(4, 3, 10) == 0 && char_hair_lod_layer(1, 0, 10) == 0, "outside: 0");
}

/* the frame's budget: a character gets what it wants while the frame has room, then the rest of it */
static void test_budget(void) {
    CHECK(char_hair_budget(6, 0, 36) == 6 && char_hair_budget(6, 30, 36) == 6, "room: all of it");
    CHECK(char_hair_budget(6, 33, 36) == 3, "the rest of the budget");
    CHECK(char_hair_budget(6, 36, 36) == 0 && char_hair_budget(6, 40, 36) == 0, "spent: none");
    CHECK(char_hair_budget(0, 0, 36) == 0 && char_hair_budget(-1, 0, 36) == 0, "none wanted: none");
    CHECK(char_hair_budget(6, 0, 0) == 6, "budget 0: unlimited");
}

/* the frame's budget goes to the nearest characters first, whatever their draw order */
static void test_allot(void) {
    const float dist[5] = {12, 1.5f, 6, 3, 30};
    const int want[5] = {2, 6, 2, 4, 0};
    int out[5];
    char_hair_allot(dist, want, 5, 9, out);
    CHECK(out[1] == 6 && out[3] == 3 && out[2] == 0 && out[0] == 0 && out[4] == 0, "nearest first: %d %d %d %d %d", out[0], out[1], out[2], out[3], out[4]);
    char_hair_allot(dist, want, 5, 0, out);
    CHECK(out[0] == 2 && out[1] == 6 && out[2] == 2 && out[3] == 4 && out[4] == 0, "budget 0: everyone what they want");
    const float tie[3] = {5, 5, 5};
    const int w3[3] = {2, 2, 2};
    char_hair_allot(tie, w3, 3, 4, out);
    CHECK(out[0] == 2 && out[1] == 2 && out[2] == 0, "a tie keeps the draw order");
}

static void test_tri_has_hair(void) {
    /* a 4 x 4 mask: hair (R 255) in the texel (2, 1) only, weak hair (R 40) at (0, 3) */
    uint32_t m[16] = {0};
    m[1 * 4 + 2] = 0x80FF8080u;   /* 0xAARRGGBB */
    m[3 * 4 + 0] = 0x80288080u;
    const float on_corner[3][2] = {{0.6f, 0.3f}, {0.9f, 0.9f}, {0.9f, 0.6f}};
    CHECK(char_hair_tri_has_hair(m, 4, 4, on_corner, CHAR_HAIR_TRI_THRESH), "a corner on hair");
    const float centre[3][2] = {{0.4f, 0.1f}, {0.9f, 0.1f}, {0.65f, 0.6f}};   /* corners off, centre (0.65, 0.27) on */
    CHECK(char_hair_tri_has_hair(m, 4, 4, centre, CHAR_HAIR_TRI_THRESH), "the centre on hair");
    const float off[3][2] = {{0.05f, 0.05f}, {0.2f, 0.05f}, {0.05f, 0.2f}};
    CHECK(!char_hair_tri_has_hair(m, 4, 4, off, CHAR_HAIR_TRI_THRESH), "no hair texel under it");
    const float weak[3][2] = {{0.05f, 0.8f}, {0.2f, 0.8f}, {0.05f, 0.95f}};
    CHECK(!char_hair_tri_has_hair(m, 4, 4, weak, CHAR_HAIR_TRI_THRESH) && char_hair_tri_has_hair(m, 4, 4, weak, 32), "under the threshold: none");
    const float wrapped[3][2] = {{1.6f, -0.7f}, {1.7f, -0.7f}, {1.6f, -0.6f}};   /* wraps to (0.6, 0.3) */
    CHECK(char_hair_tri_has_hair(m, 4, 4, wrapped, CHAR_HAIR_TRI_THRESH), "coordinates wrap as the sampler's");
    const float bad[3][2] = {{NAN, 0}, {0, 0}, {0, 0}};
    CHECK(!char_hair_tri_has_hair(m, 4, 4, bad, CHAR_HAIR_TRI_THRESH) && !char_hair_tri_has_hair(NULL, 4, 4, on_corner, 1), "no mask or NaN: none");
}

static void test_compact(void) {
    /* 6 vertices, 3 triangles; the first and last have hair */
    const uint32_t idx[] = {0, 1, 2, 2, 1, 3, 3, 4, 5, 9, 1, 2};
    const uint8_t tri[] = {1, 0, 1, 1};   /* the fourth is out of range */
    uint32_t map[6], verts[6], out[12], no = 99;
    const uint32_t hv = char_hair_compact(idx, 12, tri, 6, map, verts, out, &no);
    CHECK(hv == 6 && no == 6, "6 vertices, 6 indices: %u %u", hv, no);
    const uint32_t ev[] = {0, 1, 2, 3, 4, 5}, eo[] = {0, 1, 2, 3, 4, 5};
    CHECK(!memcmp(verts, ev, sizeof ev) && !memcmp(out, eo, sizeof eo), "in order of first use");
    const uint8_t mid[] = {0, 1, 0, 0};
    const uint32_t hv2 = char_hair_compact(idx, 12, mid, 6, map, verts, out, &no);
    CHECK(hv2 == 3 && no == 3 && verts[0] == 2 && verts[1] == 1 && verts[2] == 3 && out[0] == 0 && out[1] == 1 && out[2] == 2, "renumbered");
    const uint8_t none[] = {0, 0, 0, 0};
    CHECK(char_hair_compact(idx, 12, none, 6, map, verts, out, &no) == 0 && no == 0, "no hair: empty");
    CHECK(char_hair_compact(idx, 11, tri, 6, map, verts, out, &no) == 6 && no == 6, "a partial last triangle is dropped");
}

static void test_strand_dir(void) {
    const float crown[3] = {0, -0.02f, 1.75f}, fwd[3] = {0, 1, 0};
    float d[3];
    /* the back of the head: down (and along the surface) */
    const float pb[3] = {0, -0.1f, 1.65f}, nb[3] = {0, -1, 0};
    char_hair_strand_dir(pb, nb, crown, fwd, d);
    CHECK(near(dot3(d, d), 1, 1e-4f) && near(dot3(d, nb), 0, 1e-4f), "unit, along the surface");
    CHECK(d[2] < -0.9f, "the back falls down: %f %f %f", d[0], d[1], d[2]);
    /* the side: down, a little back */
    const float ps[3] = {0.09f, 0, 1.68f}, ns[3] = {1, 0, 0};
    char_hair_strand_dir(ps, ns, crown, fwd, d);
    CHECK(d[2] < -0.7f && d[1] <= 0.05f && near(dot3(d, ns), 0, 1e-4f), "the side falls down and back: %f %f %f", d[0], d[1], d[2]);
    /* the top, in front of the crown: forward from the crown (combed from the whorl), a little down */
    const float pt[3] = {0, 0.05f, 1.74f}, nt[3] = {0, 0.2f, 0.98f};
    char_hair_strand_dir(pt, nt, crown, fwd, d);
    CHECK(d[1] > 0.3f && near(dot3(d, d), 1, 1e-4f), "the top combs forward from the crown: %f %f %f", d[0], d[1], d[2]);
    /* at the crown itself (no radial part): gravity's backward share along the flat top */
    const float nc[3] = {0, 0, 1};
    char_hair_strand_dir(crown, nc, crown, fwd, d);
    CHECK(d[1] < -0.99f && near(d[2], 0, 1e-4f), "the crown points back: %f %f %f", d[0], d[1], d[2]);
    /* degenerate: facing down, at the crown, no forward: still a unit direction */
    const float nd[3] = {0, 0, -1}, f0[3] = {0, 0, 0};
    char_hair_strand_dir(crown, nd, crown, f0, d);
    CHECK(near(dot3(d, d), 1, 1e-4f) && isfinite(d[0]), "always a unit direction: %f %f %f", d[0], d[1], d[2]);
}

int main(void) {
    test_options();
    test_layers();
    test_lod();
    test_budget();
    test_allot();
    test_tri_has_hair();
    test_compact();
    test_strand_dir();
    if (fails) {
        printf("char_hair_test: %d failure(s)\n", fails);
        return 1;
    }
    printf("char_hair_test: all passed\n");
    return 0;
}
