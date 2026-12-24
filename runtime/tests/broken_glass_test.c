/* Game-independent test of --broken-glass (src/broken_glass.c): the option parser, the places glass
 * lies on (kerbs and wall feet of open asphalt, concrete or dirt; not the middle of a road, roofs,
 * wall tops or wooden floors), the scattered sites (deterministic, bounded, spread over the map),
 * the ground under a breaking sound, the fresh pool (merge, cap), the lamp pick, the frame's shards
 * and glints (bounded, culled by distance, a pure function of the sites and the camera, twinkling
 * as the camera moves, coloured by the lamps) and the atlas. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/broken_glass.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void test_options(void) {
    BrokenGlassConfig c = BROKEN_GLASS_DEFAULTS;
    CHECK(!c.on, "default off");
    CHECK(broken_glass_arg(&c, "--fresh-paint") == 0 && !c.on, "other options are not consumed");
    CHECK(broken_glass_arg(&c, "--broken-glass") == 1 && c.on, "--broken-glass turns it on");
    CHECK(broken_glass_arg(&c, "--no-broken-glass") == 1 && !c.on, "--no-broken-glass turns it off");
    CHECK(broken_glass_arg(&c, "--broken-glass=1") == 0, "no value form");
}

/* A 32 x 32 map of 0.5 m cells at the origin (z0 -1, 1 cm steps): a road (asphalt, z 0) over
 * columns 0-9, a sidewalk (concrete, z 0.15) over 10-19, a building (brick, z 12) over 20-31; rows
 * 26-31 of the road lie under a metal roof (z 3, the road as the second layer); rows 0-3 of the
 * sidewalk are a wooden floor (z 0.15). */
#define MW 32
static uint16_t texels[MW * MW * 2];
static uint16_t tx(int cls, float z) { return (uint16_t)(cls << 12 | (1 + (int)lroundf((z + 1.0f) / 0.01f))); }
static MatMap test_map(void) {
    MatMap m = {MW, MW, 0, 0, 0.5f, -1.0f, 0.01f, texels, 0};
    for (int y = 0; y < MW; y++)
        for (int x = 0; x < MW; x++) {
            uint16_t top = tx(MAT_ASPHALT, 0), second = 0;
            if (x >= 10 && x <= 19) top = tx(y <= 3 ? MAT_WOOD : MAT_CONCRETE, 0.15f);
            if (x >= 20) top = tx(MAT_BRICK, 12);
            if (x <= 9 && y >= 26) top = tx(MAT_METAL, 3), second = tx(MAT_ASPHALT, 0);
            texels[2 * (y * MW + x)] = top, texels[2 * (y * MW + x) + 1] = second;
        }
    return m;
}

static void test_eligible(void) {
    MatMap m = test_map();
    CHECK(!bg_cell_eligible(&m, 3, 10), "the middle of the road: no glass");
    CHECK(bg_cell_eligible(&m, 9, 10) && bg_cell_eligible(&m, 8, 10), "the road beside the kerb");
    CHECK(!bg_cell_eligible(&m, 7, 10), "three cells from the kerb: no");
    CHECK(bg_cell_eligible(&m, 10, 10) && bg_cell_eligible(&m, 11, 10), "the sidewalk beside the kerb");
    CHECK(!bg_cell_eligible(&m, 15, 10), "the middle of the sidewalk: no");
    CHECK(bg_cell_eligible(&m, 19, 10) && bg_cell_eligible(&m, 18, 10), "the foot of the building");
    CHECK(!bg_cell_eligible(&m, 21, 10), "the building's top: no (brick)");
    CHECK(!bg_cell_eligible(&m, 9, 28), "under the roof: no (the top surface is the roof)");
    CHECK(!bg_cell_eligible(&m, 11, 2), "a wooden floor: no");
    CHECK(!bg_cell_eligible(&m, -1, 0) && !bg_cell_eligible(&m, MW, 0), "outside the map: no");
    CHECK(!bg_cell_eligible(NULL, 0, 0), "no map: no");
}

static void test_sites(void) {
    MatMap m = test_map();
    static BgSite a[4096], b[4096];
    /* every cell eligible on a large open map with kerb lines every 4 cells: the share */
    const uint32_t n = bg_sites(&m, a, 4096), n2 = bg_sites(&m, b, 4096);
    CHECK(n == n2 && !memcmp(a, b, n * sizeof *a), "deterministic: the same sites every load (%u, %u)", n, n2);
    uint32_t elig = 0;
    for (int y = 0; y < MW; y++)
        for (int x = 0; x < MW; x++) elig += (uint32_t)bg_cell_eligible(&m, x, y);
    CHECK(elig > 100, "the test map has eligible cells (%u)", elig);
    CHECK(n <= elig && n >= 1, "some sites: %u of %u eligible cells", n, elig);
    for (uint32_t i = 0; i < n; i++) {
        const int cx = (int)floorf(a[i].p[0] / 0.5f), cy = (int)floorf(a[i].p[1] / 0.5f);
        CHECK(bg_cell_eligible(&m, cx, cy), "site %u in an eligible cell (%d, %d)", i, cx, cy);
        const float gz = cx >= 10 ? 0.15f : 0.0f;
        CHECK(fabsf(a[i].p[2] - gz) < 0.011f, "site %u on its cell's ground (z %.3f)", i, a[i].p[2]);
        CHECK(a[i].n >= BG_SHARDS_MIN && a[i].n <= BG_SHARDS_MAX && !a[i].fresh, "site %u: %u shards", i, a[i].n);
    }
    /* a bigger map: the share, and a small cap keeps its spread */
    static uint16_t big[512 * 512 * 2];
    MatMap g = {512, 512, 0, 0, 0.5f, -1.0f, 0.01f, big, 0};
    for (int y = 0; y < 512; y++)
        for (int x = 0; x < 512; x++) big[2 * (y * 512 + x)] = tx(MAT_CONCRETE, (x / 4) % 2 ? 0.15f : 0.0f), big[2 * (y * 512 + x) + 1] = 0;
    uint32_t ge = 0;
    for (int y = 0; y < 512; y++)
        for (int x = 0; x < 512; x++) ge += (uint32_t)bg_cell_eligible(&g, x, y);
    static BgSite s[BG_SITES_MAX];
    const uint32_t gn = bg_sites(&g, s, BG_SITES_MAX);
    CHECK(gn <= BG_SITES_MAX, "the cap holds (%u)", gn);
    const float want = fminf(BG_SHARE * (float)ge, (float)BG_SITES_MAX * 0.9f);
    CHECK(fabsf((float)gn - want) < 0.25f * want, "about the share: %u sites of %u eligible (want ~%.0f)", gn, ge, want);
    const uint32_t cn = bg_sites(&g, s, 200);
    float ymax = 0;
    for (uint32_t i = 0; i < cn; i++) ymax = fmaxf(ymax, s[i].p[1]);
    CHECK(cn <= 200 && cn > 120, "a cap of 200: %u sites", cn);
    CHECK(ymax > 200.0f, "a small cap still spreads over the map (last row %.1f m of 256)", ymax);
    CHECK(bg_sites(NULL, s, 10) == 0, "no map: none");
}

static void test_ground_fresh(void) {
    MatMap m = test_map();
    float z = -9;
    CHECK(bg_ground(&m, (const float[3]){7.0f, 5.0f, 1.7f}, &z) && fabsf(z - 0.15f) < 0.011f, "a bottle on a head over the sidewalk: ground 0.15 (%.3f)", z);
    CHECK(bg_ground(&m, (const float[3]){2.0f, 14.0f, 1.0f}, &z) && fabsf(z) < 0.011f, "under the roof: the road, not the roof (%.3f)", z);
    CHECK(bg_ground(&m, (const float[3]){2.0f, 14.0f, 3.2f}, &z) && fabsf(z - 3) < 0.011f, "on the roof: the roof (%.3f)", z);
    CHECK(!bg_ground(&m, (const float[3]){2.0f, 5.0f, 9.0f}, &z), "too high above any ground: none");
    CHECK(!bg_ground(&m, (const float[3]){-3.0f, 5.0f, 1.0f}, &z) && !bg_ground(NULL, (const float[3]){1, 1, 1}, &z), "outside the map, no map: none");

    BgFresh f;
    memset(&f, 0, sizeof f);
    CHECK(bg_fresh_add(&f, (const float[3]){1, 1, 0}, 10.0) && f.n == 1, "a break adds a cluster");
    CHECK(f.s[0].fresh && f.s[0].n == BG_FRESH_SHARDS && f.s[0].t0 == 10.0, "fresh, %u shards, its time", f.s[0].n);
    CHECK(!bg_fresh_add(&f, (const float[3]){1.3f, 1, 0}, 10.4) && f.n == 1, "a second sound of the same break adds none");
    CHECK(bg_fresh_add(&f, (const float[3]){1.3f, 1, 0}, 11.5) && f.n == 2, "a later break at the same place adds one");
    CHECK(bg_fresh_add(&f, (const float[3]){4, 1, 0}, 11.6) && f.n == 3, "a break elsewhere at once adds one");
    CHECK(f.s[0].seed != f.s[1].seed && f.s[1].seed != f.s[2].seed, "each cluster its own seed");
    for (int i = 0; i < 40; i++) bg_fresh_add(&f, (const float[3]){(float)(10 + 2 * i), 1, 0}, 20.0 + i);
    CHECK(f.n == BG_FRESH, "the pool holds %d (%u)", BG_FRESH, f.n);
    int newest = 0;
    for (int i = 0; i < BG_FRESH; i++) newest |= f.s[i].t0 == 59.0;
    int oldest = 0;
    for (int i = 0; i < BG_FRESH; i++) oldest |= f.s[i].t0 == 10.0;
    CHECK(newest && !oldest, "the oldest are replaced");
}

static void test_lights(void) {
    LampSprite sp[12];
    memset(sp, 0, sizeof sp);
    for (int i = 0; i < 12; i++) {
        sp[i].pos[0] = 3.0f * (float)i, sp[i].pos[2] = 5;
        sp[i].size = 2, sp[i].weight = 1;
        sp[i].rgb[0] = 1, sp[i].rgb[1] = 0.8f, sp[i].rgb[2] = 0.5f;
    }
    sp[3].pos[0] = 100;   /* out of range */
    BgLight l[BG_LIGHTS];
    const int n = bg_lights_pick(sp, 12, (const float[3]){0, 0, 1.5f}, l, BG_LIGHTS);
    CHECK(n == BG_LIGHTS, "the nearest %d (%d)", BG_LIGHTS, n);
    int far = 0, has0 = 0;
    for (int i = 0; i < n; i++) far |= l[i].pos[0] > 50, has0 |= l[i].pos[0] == 0;
    CHECK(!far && has0, "nearest first, the far one left out");
    CHECK(l[0].radius > 0 && l[0].rgb[0] > l[0].rgb[2], "radius and colour");
    CHECK(bg_lights_pick(sp, 12, (const float[3]){0, 0, 1.5f}, l, 3) == 3, "the cap holds");
    CHECK(bg_lights_pick(sp, 0, (const float[3]){0, 0, 0}, l, 3) == 0, "none");
}

static BgSite site_at(float x, float y, uint32_t seed) {
    BgSite s;
    memset(&s, 0, sizeof s);
    s.p[0] = x, s.p[1] = y, s.p[2] = 0;
    s.seed = seed;
    s.n = BG_SHARDS_MAX;
    return s;
}
static FfxDraw sh[BG_DRAW_MAX], gl[BG_DRAW_MAX], sh2[BG_DRAW_MAX], gl2[BG_DRAW_MAX];

static void test_draws(void) {
    int ng = -1;
    const float eye[3] = {0, -3, 1.7f};
    CHECK(bg_draws(NULL, 0, NULL, eye, NULL, 0, 1.0, sh, gl, BG_DRAW_MAX, &ng) == 0 && ng == 0, "nothing: no quads");
    BgSite one = site_at(0, 0, 0x1234);
    const int n = bg_draws(&one, 1, NULL, eye, NULL, 0, 1.0, sh, gl, BG_DRAW_MAX, &ng);
    CHECK(n == BG_SHARDS_MAX, "a near cluster: its %d shards (%d)", BG_SHARDS_MAX, n);
    for (int i = 0; i < n; i++) {
        const float r = hypotf(sh[i].p[0], sh[i].p[1]);
        CHECK(sh[i].kind == FFX_SPLAT && r <= BG_CLUSTER_R + 1e-4f, "shard %d flat, within the cluster (%.3f m)", i, r);
        CHECK(fabsf(sh[i].p[2] - BG_LIFT) < 1e-5f, "shard %d just above the ground", i);
        CHECK(sh[i].size >= BG_SHARD_MIN - 1e-6f && sh[i].size <= BG_SHARD_MAX + 1e-6f, "shard %d size %.3f", i, sh[i].size);
        CHECK((sh[i].color >> 24) > 0, "shard %d visible", i);
    }
    BgSite far = site_at(0, BG_RANGE + 2, 7);
    CHECK(bg_draws(&far, 1, NULL, (const float[3]){0, -1, 1.7f}, NULL, 0, 1.0, sh, gl, BG_DRAW_MAX, &ng) == 0, "beyond the range: nothing");
    /* the scattered glass does not change with time: a pure function of the sites and the camera */
    static BgSite many[300];
    for (int i = 0; i < 300; i++) many[i] = site_at((float)(i % 20) * 0.9f - 9, (float)(i / 20) * 0.9f - 6, 1000u + (uint32_t)i);
    int g1, g2;
    const int a = bg_draws(many, 300, NULL, eye, NULL, 0, 1.0, sh, gl, BG_DRAW_MAX, &g1);
    const int b = bg_draws(many, 300, NULL, eye, NULL, 0, 500.0, sh2, gl2, BG_DRAW_MAX, &g2);
    CHECK(a == b && g1 == g2 && !memcmp(sh, sh2, (size_t)a * sizeof *sh) && !memcmp(gl, gl2, (size_t)g1 * sizeof *gl), "the same at any time");
    CHECK(a <= BG_ACTIVE * BG_SHARDS_MAX && a > BG_ACTIVE * BG_SHARDS_MAX / 2, "at most %d clusters drawn (%d shards)", BG_ACTIVE, a);
    float dmax = 0;
    for (int i = 0; i < a; i++) dmax = fmaxf(dmax, hypotf(sh[i].p[0] - eye[0], sh[i].p[1] - eye[1]));
    CHECK(dmax < 8.0f, "the nearest clusters (farthest shard %.1f m)", dmax);
    CHECK(bg_draws(many, 300, NULL, eye, NULL, 0, 1.0, sh, gl, 50, &g1) == 50 && g1 <= 50, "the cap holds");
    /* glints: the sky alone gives a few; a lamp more, in its colour; moving the camera changes them */
    int gsky;
    bg_draws(many, 300, NULL, eye, NULL, 0, 1.0, sh, gl, BG_DRAW_MAX, &gsky);
    BgLight red = {{0, 4, 4}, {3, 0.2f, 0.1f}, 6};
    int glamp;
    bg_draws(many, 300, NULL, eye, &red, 1, 1.0, sh, gl, BG_DRAW_MAX, &glamp);
    CHECK(gsky > 0, "the sky makes a few shards glint (%d)", gsky);
    CHECK(glamp > gsky, "a lamp makes more glint (%d > %d)", glamp, gsky);
    float rs = 0, bs = 0;
    for (int i = 0; i < glamp; i++) {
        CHECK(gl[i].kind == FFX_FLASH, "glint %d a billboard", i);
        rs += (float)(gl[i].color >> 16 & 255) * (float)(gl[i].color >> 24);
        bs += (float)(gl[i].color & 255) * (float)(gl[i].color >> 24);
    }
    CHECK(rs > 2 * bs, "the glints take the red lamp's colour (r %.0f, b %.0f)", rs, bs);
    static FfxDraw gm[BG_DRAW_MAX];
    int gmove;
    bg_draws(many, 300, NULL, (const float[3]){1.5f, -3, 1.7f}, &red, 1, 1.0, sh, gm, BG_DRAW_MAX, &gmove);
    int same = 0;
    for (int i = 0; i < gmove; i++)
        for (int k = 0; k < glamp; k++) same += !memcmp(gm[i].p, gl[k].p, sizeof gm[i].p);
    CHECK(gmove > 0 && same < gmove && same < glamp, "moving the camera changes which shards glint (%d of %d / %d the same)", same, gmove, glamp);
    /* a shard's colour is lit by the lamp too */
    bg_draws(&one, 1, NULL, eye, NULL, 0, 1.0, sh, gl, BG_DRAW_MAX, &ng);
    uint32_t dark = 0, lit = 0;
    for (int i = 0; i < BG_SHARDS_MAX; i++) dark += (sh[i].color >> 16 & 255);
    BgLight near = {{0, 0, 2}, {3, 3, 3}, 6};
    bg_draws(&one, 1, NULL, eye, &near, 1, 1.0, sh, gl, BG_DRAW_MAX, &ng);
    for (int i = 0; i < BG_SHARDS_MAX; i++) lit += (sh[i].color >> 16 & 255);
    CHECK(lit > dark + 50, "a lamp overhead lights the shards (%u > %u)", lit, dark);
}

static void test_fresh_draws(void) {
    BgFresh f;
    memset(&f, 0, sizeof f);
    bg_fresh_add(&f, (const float[3]){0, 0, 0}, 10.0);
    const float eye[3] = {0, -3, 1.7f};
    int ng;
    CHECK(bg_draws(NULL, 0, &f, eye, NULL, 0, 9.0, sh, gl, BG_DRAW_MAX, &ng) == 0, "before the break: nothing");
    const int n = bg_draws(NULL, 0, &f, eye, NULL, 0, 10.0 + BG_FRESH_IN + 1, sh, gl, BG_DRAW_MAX, &ng);
    CHECK(n == BG_FRESH_SHARDS, "after it: %d shards (%d)", BG_FRESH_SHARDS, n);
    uint32_t full = 0, half = 0;
    for (int i = 0; i < n; i++) full += sh[i].color >> 24;
    float rmax = 0;
    for (int i = 0; i < n; i++) rmax = fmaxf(rmax, hypotf(sh[i].p[0], sh[i].p[1]));
    CHECK(rmax <= BG_FRESH_R + 1e-4f && rmax > 0.5f * BG_FRESH_R, "spread over the fresh radius (%.2f)", rmax);
    const int n2 = bg_draws(NULL, 0, &f, eye, NULL, 0, 10.0 + 0.5 * BG_FRESH_IN, sh, gl, BG_DRAW_MAX, &ng);
    for (int i = 0; i < n2; i++) half += sh[i].color >> 24;
    CHECK(n2 == n && half < full && half > 0, "appearing over %.1f s (alpha %u then %u)", (double)BG_FRESH_IN, half, full);
    CHECK(bg_draws(NULL, 0, &f, (const float[3]){0, -40, 1.7f}, NULL, 0, 20.0, sh, gl, BG_DRAW_MAX, &ng) == 0, "a far fresh cluster: culled");
    CHECK(bg_draws(NULL, 0, &f, eye, NULL, 0, 3600.0, sh, gl, BG_DRAW_MAX, &ng) == BG_FRESH_SHARDS, "it stays for the level");
}

static void test_texture(void) {
    static uint32_t t[FFX_TEX_SIZE * FFX_TEX_SIZE];
    bg_texture(t);
    const int S = FFX_TEX_SIZE, H = S / 2;
#define A(x, y) (t[(y) * S + (x)] >> 24)
    CHECK(A(H / 2, H / 2) > 200, "the glint's core is opaque (%u)", A(H / 2, H / 2));
    CHECK(A(H / 2 + 10, H / 2) > A(H / 2 + 7, H / 2 + 7) + 30, "a ray along the axis outshines the diagonal (%u, %u)", A(H / 2 + 10, H / 2), A(H / 2 + 7, H / 2 + 7));
    CHECK(A(1, 1) == 0 && A(H - 2, H - 2) < 20, "the glint fades out at the tile's corner");
    uint32_t inside = 0, corners = A(H + 1, H + 1) + A(S - 2, H + 1) + A(H + 1, S - 2) + A(S - 2, S - 2);
    for (int y = H + 12; y < H + 20; y++)
        for (int x = H + 12; x < H + 20; x++) inside += A(x, y) > 80;
    CHECK(inside > 40 && corners == 0, "the shard: opaque inside (%u of 64), clear corners (%u)", inside, corners);
#undef A
}

static void test_cues(void) {
    int b01 = 0, drop = 0, head = 0;
    for (int i = 0; i < BG_BOTTLE_CUES; i++) {
        CHECK(bg_bottle_cues[i] && !strncmp(bg_bottle_cues[i], "vags/breakable/", 15), "cue %d named under vags/breakable", i);
        if (!bg_bottle_cues[i]) continue;
        b01 |= !strcmp(bg_bottle_cues[i], "vags/breakable/bottle_01");
        head |= !strcmp(bg_bottle_cues[i], "vags/breakable/bottle_head_01");
        drop |= !strncmp(bg_bottle_cues[i], "vags/breakable/bottledrop", 25);
    }
    CHECK(b01 && head && !drop, "the breaking cues, not a bottle landing");
}

int main(void) {
    test_options();
    test_eligible();
    test_sites();
    test_ground_fresh();
    test_lights();
    test_draws();
    test_fresh_draws();
    test_texture();
    test_cues();
    if (fails) {
        printf("%d FAILED\n", fails);
        return 1;
    }
    printf("broken_glass_test: ALL OK\n");
    return 0;
}
