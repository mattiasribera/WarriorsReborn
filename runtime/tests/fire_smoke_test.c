/* Game-independent test of --fire-smoke (src/fire_smoke.c): the option parser, the puffs' life
 * (bounded, continuous in time, the same at any frame rate), the pool bounds, the colour from the
 * flame, the bursts, the quads (back to front, near and overdraw bounds) and the puff texture. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/fire_light.h"
#include "../src/fire_smoke.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void test_options(void) {
    FireSmokeConfig c = FIRE_SMOKE_DEFAULTS;
    CHECK(!c.on && c.density == SMOKE_DENSITY_DEFAULT, "defaults: off, density %.2f", c.density);
    CHECK(fire_smoke_arg(&c, "--fire-light", NULL) == 0 && !c.on, "other options are not consumed");
    CHECK(fire_smoke_arg(&c, "--fire-smoke", NULL) == 1 && c.on, "--fire-smoke turns it on");
    CHECK(fire_smoke_arg(&c, "--no-fire-smoke", NULL) == 1 && !c.on, "--no-fire-smoke turns it off");
    CHECK(fire_smoke_arg(&c, "--fire-smoke-density", "1.5") == 2 && c.density == 1.5f && !c.on, "density sets the density only");
    CHECK(fire_smoke_arg(&c, "--fire-smoke-density", "0.25") == 2 && fire_smoke_arg(&c, "--fire-smoke-density", "2") == 2 && c.density == 2.0f,
          "density range 0.25-2");
    const char *bad[] = {"0", "-1", "2.5", "0.2", "abc", "1x", "", "nan", NULL};
    for (int i = 0; i < 9; i++) {
        FireSmokeConfig d = FIRE_SMOKE_DEFAULTS;
        CHECK(fire_smoke_arg(&d, "--fire-smoke-density", bad[i]) == -1 && d.density == SMOKE_DENSITY_DEFAULT, "density '%s' is rejected",
              bad[i] ? bad[i] : "(missing)");
    }
}

static void test_puff_life(void) {
    const float base[3] = {10, -4, 1};
    SmokePuff p;
    CHECK(smoke_puff(7, -1, 1.0, base, 1, &p) == -1 && smoke_puff(7, SMOKE_PER_FIRE, 1.0, base, 1, &p) == -1, "puff index out of range");
    /* Over two lives at 60 Hz: every puff stays in its column, rises, fades in and out. */
    int born = 0;
    for (int k = 0; k < SMOKE_PER_FIRE; k++) {
        float prev_z = 0, prev_a = 0, prev_x = 0, prev_y = 0;
        for (int f = 0; f <= (int)(2 * SMOKE_LIFE * 60); f++) {
            const double t = 100.0 + f / 60.0;
            CHECK(smoke_puff(7, k, t, base, 1, &p) == 0, "puff %d at %.3f", k, t);
            const float dz = p.pos[2] - base[2];
            CHECK(dz >= SMOKE_LIFT - 1e-4f && dz <= SMOKE_LIFT + SMOKE_RISE * 1.01f, "rise bounded: %.3f", dz);
            const float dx = p.pos[0] - base[0], dy = p.pos[1] - base[1];
            const float reach = SMOKE_SPREAD + SMOKE_WIND * SMOKE_LIFE + 0.2f;
            CHECK(sqrtf(dx * dx + dy * dy) <= reach, "spread bounded: %.3f", sqrtf(dx * dx + dy * dy));
            CHECK(p.alpha >= 0 && p.alpha <= SMOKE_ALPHA + 1e-6f, "alpha bounded: %.3f", p.alpha);
            CHECK(p.glow >= 0 && p.glow <= 1, "glow bounded: %.3f", p.glow);
            CHECK(p.size >= SMOKE_SIZE0 * 0.99f && p.size <= SMOKE_SIZE1 * 1.21f, "size bounded: %.3f", p.size);
            if (f) {
                if (dz < prev_z - 0.5f) {   /* reborn: only while invisible */
                    born++;
                    CHECK(prev_a < 0.02f && p.alpha < 0.02f, "rebirth while invisible: %.3f -> %.3f", prev_a, p.alpha);
                } else {
                    /* continuous: a 60 Hz step moves it a little */
                    const float step = fabsf(p.pos[0] - prev_x) + fabsf(p.pos[1] - prev_y) + fabsf(dz - prev_z);
                    CHECK(step < 0.1f, "continuous in time: step %.3f", step);
                    CHECK(dz >= prev_z - 1e-4f, "rises: %.4f after %.4f", dz, prev_z);
                }
            }
            prev_z = dz, prev_a = p.alpha, prev_x = p.pos[0], prev_y = p.pos[1];
        }
    }
    CHECK(born >= SMOKE_PER_FIRE && born <= 2 * SMOKE_PER_FIRE + SMOKE_PER_FIRE, "each puff is reborn about once a life: %d", born);
    /* Frame-rate independent: the same time gives the same puff (whatever came before). */
    SmokePuff a, b;
    smoke_puff(3, 4, 12.345, base, 1, &a);
    for (int f = 0; f < 10; f++) smoke_puff(3, 4, 12.0 + f / 30.0, base, 1, &b);
    smoke_puff(3, 4, 12.345, base, 1, &b);
    CHECK(!memcmp(&a, &b, sizeof a), "a pure function of the time");
    /* The puffs are spread over the life: at any time several are visible. */
    int vis = 0;
    for (int k = 0; k < SMOKE_PER_FIRE; k++) vis += smoke_puff(3, k, 50.0, base, 1, &a) == 0 && a.alpha > 0.05f;
    CHECK(vis >= SMOKE_PER_FIRE / 2, "spread over the life: %d visible", vis);
    /* Young puffs glow more than old ones; level scales opacity and glow. */
    float glow_young = -1, glow_old = 2;
    for (int f = 0; f < 240; f++) {
        smoke_puff(9, 0, f / 60.0, base, 1, &a);
        const float age = (a.pos[2] - base[2] - SMOKE_LIFT) / SMOKE_RISE;
        if (age < 0.15f) glow_young = fmaxf(glow_young, a.glow);
        if (age > 0.8f) glow_old = fminf(glow_old, a.glow);
    }
    CHECK(glow_young > 0.6f && glow_old < 0.1f, "lit near the flames, grey up high: %.2f %.2f", glow_young, glow_old);
    smoke_puff(9, 2, 33.3, base, 1, &a);
    smoke_puff(9, 2, 33.3, base, 0.5f, &b);
    CHECK(fabsf(b.alpha - 0.5f * a.alpha) < 1e-5f && fabsf(b.glow - 0.5f * a.glow) < 1e-5f, "level scales opacity and glow");
    /* Different fires differ. */
    smoke_puff(1, 0, 20.0, base, 1, &a);
    smoke_puff(2, 0, 20.0, base, 1, &b);
    CHECK(memcmp(&a, &b, sizeof a) != 0, "different fires differ");
}

static LampLight fire(float x, float y, float z, float level, uint32_t id) {
    LampLight l = {{x, y, z}, FIRE_RADIUS, {FIRE_R, FIRE_G, FIRE_B}, level, id};
    return l;
}

static void test_fire_puffs(void) {
    const float eye[3] = {0, 0, 1.7f};
    LampLight f[12];
    for (int i = 0; i < 12; i++) f[i] = fire(3.0f + i, 0, 1, 1, (uint32_t)i + 1);
    SmokePuff out[SMOKE_MAX_PUFFS];
    uint32_t n = smoke_fire_puffs(f, 12, 10.0, eye, out, SMOKE_MAX_PUFFS);
    CHECK(n == SMOKE_MAX_FIRES * SMOKE_PER_FIRE, "at most %d fires: %u puffs", SMOKE_MAX_FIRES, n);
    CHECK(smoke_fire_puffs(f, 12, 10.0, eye, out, 25) == 25, "at most cap puffs");
    CHECK(out[0].rgb[0] == FIRE_R && out[0].rgb[1] == FIRE_G && out[0].rgb[2] == FIRE_B, "the fire's colour");
    f[0] = fire(SMOKE_MAX_DIST + 1, 0, 1.7f, 1, 1);
    CHECK(smoke_fire_puffs(f, 1, 10.0, eye, out, SMOKE_MAX_PUFFS) == 0, "a fire beyond %.0f m has no smoke", SMOKE_MAX_DIST);
    f[0] = fire(0, (SMOKE_FADE_DIST + SMOKE_MAX_DIST) / 2, 1.7f, 1, 1);
    LampLight g = fire(0, 5, 1.7f, 1, 1);
    SmokePuff far[SMOKE_PER_FIRE], nearp[SMOKE_PER_FIRE];
    CHECK(smoke_fire_puffs(f, 1, 10.0, eye, far, SMOKE_PER_FIRE) == SMOKE_PER_FIRE && smoke_fire_puffs(&g, 1, 10.0, eye, nearp, SMOKE_PER_FIRE) == SMOKE_PER_FIRE,
          "near and mid fires have smoke");
    float sa = 0, sb = 0;
    for (int k = 0; k < SMOKE_PER_FIRE; k++) sa += far[k].alpha, sb += nearp[k].alpha;
    CHECK(sa > 0.3f * sb && sa < 0.7f * sb, "fades out between %.0f and %.0f m: %.3f of %.3f", SMOKE_FADE_DIST, SMOKE_MAX_DIST, sa, sb);
    f[0] = fire(0, 5, 1.7f, 0, 1);
    CHECK(smoke_fire_puffs(f, 1, 10.0, eye, out, SMOKE_MAX_PUFFS) == 0, "a faded-out fire has no smoke");
    /* The glow flickers with the fire's light. */
    float lo = 2, hi = -1;
    for (int s = 0; s < 120; s++) {
        smoke_fire_puffs(&g, 1, 10.0 + s / 60.0, eye, nearp, 1);
        const float r = nearp[0].glow;
        lo = fminf(lo, r), hi = fmaxf(hi, r);
    }
    CHECK(hi > lo, "the glow flickers: %.3f-%.3f", lo, hi);
}

static void test_color(void) {
    const float rgb[3] = {FIRE_R, FIRE_G, FIRE_B};
    const uint32_t grey = smoke_argb(rgb, 0, 0.5f);
    const int g = (int)((grey >> 16) & 255);
    CHECK(g == (int)((grey >> 8) & 255) && g == (int)(grey & 255) && abs(g - (int)lroundf(SMOKE_GREY * 255)) <= 1, "unlit: grey %08x", grey);
    CHECK(abs((int)(grey >> 24) - 128) <= 1, "alpha 0.5: %08x", grey);
    const uint32_t lit = smoke_argb(rgb, 1, 1);
    const int r = (lit >> 16) & 255, gg = (lit >> 8) & 255, b = lit & 255;
    CHECK(r > gg && gg > b && r >= 250 && (lit >> 24) == 255, "lit: warm, red over green over blue %08x", lit);
    const uint32_t half = smoke_argb(rgb, 0.5f, 1);
    CHECK(((half >> 16) & 255) > (uint32_t)g && ((half >> 16) & 255) < (uint32_t)r, "glow in between %08x", half);
    CHECK(smoke_argb(rgb, 4, 3) == smoke_argb(rgb, 1, 1) || ((smoke_argb(rgb, 4, 3) >> 24) == 255), "clamped");
}

static void test_bursts(void) {
    SmokeBursts s;
    memset(&s, 0, sizeof s);
    LampSprite steady = {{0, 0, 1}, 0.6f, {FIRE_R, FIRE_G, FIRE_B}, 1};
    LampSprite big = {{10, 0, 0.5f}, 2.0f, {FIRE_R, FIRE_G, FIRE_B}, 9};
    CHECK(smoke_burst_detect(&s, &big, 1, 1.0) == 0, "nothing on the first frame with flames (a cut)");
    CHECK(smoke_burst_detect(&s, &big, 1, 1.02) == 0, "a big fire that stays is no burst");
    CHECK(smoke_burst_detect(&s, &steady, 1, 1.04) == 0 && smoke_burst_detect(&s, &steady, 1, 1.06) == 0, "a barrel is no burst");
    LampSprite two[2] = {steady, big};
    CHECK(smoke_burst_detect(&s, two, 2, 1.08) == 1, "a flare of flames is a burst");
    CHECK(smoke_burst_detect(&s, two, 2, 1.10) == 0, "only once");
    LampSprite moved = big;
    moved.weight = 20;
    CHECK(smoke_burst_detect(&s, &moved, 1, 1.12) == 0, "no second burst over a live one");
    SmokePuff p[SMOKE_MAX_PUFFS];
    CHECK(smoke_burst_puffs(&s, 1.5, p, SMOKE_MAX_PUFFS) == SMOKE_BURST_PUFFS, "a live burst has its puffs");
    /* Lit at first, darker later, then gone. */
    SmokePuff a, b;
    const SmokeBurst *bb = NULL;
    for (int i = 0; i < SMOKE_BURST_MAX; i++)
        if (s.b[i].live) bb = &s.b[i];
    CHECK(bb && fabsf(bb->pos[0] - 10) < 1e-4f, "the burst is at the flare");
    if (bb) {
        CHECK(smoke_burst_puff(bb, 0, bb->t0 + 0.05, &a) == 0 && smoke_burst_puff(bb, 0, bb->t0 + 2.0, &b) == 0, "puffs while live");
        CHECK(a.glow > 0.6f && b.glow < 0.1f, "bright at first, then dark: %.2f %.2f", a.glow, b.glow);
        CHECK(b.size > a.size, "it spreads: %.2f -> %.2f", a.size, b.size);
        CHECK(smoke_burst_puff(bb, 0, bb->t0 + SMOKE_BURST_LIFE + 0.01, &a) == -1 && smoke_burst_puff(bb, 0, bb->t0 - 0.01, &a) == -1, "dead outside its life");
        CHECK(smoke_burst_puff(bb, SMOKE_BURST_PUFFS, bb->t0 + 0.5, &a) == -1, "puff index out of range");
        for (int k = 0; k < SMOKE_BURST_PUFFS; k++) {
            smoke_burst_puff(bb, k, bb->t0 + 1.0, &a);
            const float dx = a.pos[0] - 10, dy = a.pos[1], dz = a.pos[2] - 0.5f;
            CHECK(sqrtf(dx * dx + dy * dy + dz * dz) <= SMOKE_BURST_RADIUS + SMOKE_BURST_RISE + 1e-3f && dz >= -1e-4f, "burst reach bounded, upwards");
        }
    }
    CHECK(smoke_burst_detect(&s, NULL, 0, 5.0) == 0 && smoke_burst_puffs(&s, 5.0, p, SMOKE_MAX_PUFFS) == 0, "dropped after its life");
    /* The pool is bounded: many flares in one frame start at most SMOKE_BURST_MAX. */
    LampSprite none = steady;
    smoke_burst_detect(&s, &none, 1, 6.0);
    LampSprite many[10];
    for (int i = 0; i < 10; i++) many[i] = big, many[i].pos[0] = 10.0f * i;
    const int k = smoke_burst_detect(&s, many, 10, 6.02);
    CHECK(k == 10, "every flare starts one: %d", k);
    int live = 0;
    for (int i = 0; i < SMOKE_BURST_MAX; i++) live += s.b[i].live;
    CHECK(live == SMOKE_BURST_MAX && smoke_burst_puffs(&s, 6.5, p, SMOKE_MAX_PUFFS) == SMOKE_BURST_MAX * SMOKE_BURST_PUFFS, "at most %d live", SMOKE_BURST_MAX);
}

/* Identity camera: view = world (the camera at the origin looking down -z). */
static const float ID[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

static SmokePuff puff(float x, float y, float z, float size, float alpha) {
    SmokePuff p = {{x, y, z}, size, alpha, 0.5f, {FIRE_R, FIRE_G, FIRE_B}, 0};
    return p;
}

static void test_build(void) {
    const SmokeCam cam = {ID, 1.0f, 1.5f, 1.0002f, 0.1f};
    RVertex v[4 * 8];
    uint32_t idx[6 * 8];
    SmokePuff p[5] = {puff(0, 0, -5, 1, 0.3f), puff(1, 0, -20, 1, 0.3f), puff(0, 0, -0.2f, 1, 0.3f), puff(0, 0, 5, 1, 0.3f), puff(-1, 0, -10, 1, 0.3f)};
    const uint32_t n = smoke_build(p, 5, &cam, 1, v, idx);
    CHECK(n == 3, "behind and too-near puffs are left out: %u", n);
    /* back to front: the 20 m one first, then 10 m, then 5 m */
    CHECK(n == 3 && fabsf(v[0].w - 20) < 1e-3f && fabsf(v[4].w - 10) < 1e-3f && fabsf(v[8].w - 5) < 1e-3f, "back to front: %.1f %.1f %.1f", v[0].w, v[4].w, v[8].w);
    for (uint32_t q = 0; q < n; q++) {
        for (int c = 0; c < 4; c++) {
            const RVertex *x = &v[q * 4 + c];
            CHECK(fabsf(x->z - (cam.depth_a * x->w - cam.depth_b)) < 1e-4f && x->z >= 0 && x->z <= x->w, "clip depth from the projection");
            CHECK(x->tex[0][0] >= 0 && x->tex[0][0] <= 1 && x->tex[0][1] >= 0 && x->tex[0][1] <= 1, "uv 0-1");
        }
        for (int i = 0; i < 6; i++) CHECK(idx[q * 6 + i] >= q * 4 && idx[q * 6 + i] < q * 4 + 4, "indices within the quad");
    }
    /* screen size: a 1 m puff 5 m away is 0.1 x py = 0.15 half height in NDC */
    const float hh = (fmaxf(fmaxf(v[8].y, v[9].y), fmaxf(v[10].y, v[11].y)) - fminf(fminf(v[8].y, v[9].y), fminf(v[10].y, v[11].y))) / 2 / v[8].w;
    CHECK(fabsf(hh - 0.15f) < 1e-3f, "camera-facing quad of its size: %.4f", hh);
    /* the lower corners glow more than the upper ones */
    int lower = 8, upper = 8;
    for (int c = 9; c < 12; c++) {
        if (v[c].y < v[lower].y) lower = c;
        if (v[c].y > v[upper].y) upper = c;
    }
    CHECK(((v[lower].color >> 16) & 255) > ((v[upper].color >> 16) & 255), "warm underside: %08x over %08x", v[lower].color, v[upper].color);
    /* Overdraw bound: a huge near puff is no larger than SMOKE_MAX_SCREEN. */
    SmokePuff big = puff(0, 0, -3, 10, 0.3f);
    CHECK(smoke_build(&big, 1, &cam, 1, v, idx) == 1, "big puff drawn");
    float ymax = -1e9f, ymin = 1e9f;
    for (int c = 0; c < 4; c++) ymax = fmaxf(ymax, v[c].y / v[c].w), ymin = fminf(ymin, v[c].y / v[c].w);
    CHECK((ymax - ymin) / 2 <= SMOKE_MAX_SCREEN + 1e-4f, "screen size clamped: %.3f", (ymax - ymin) / 2);
    /* Near fade, density and the 1/255 cut. */
    SmokePuff nearp = puff(0, 0, -(SMOKE_NEAR_MIN + 0.2f), 0.2f, 0.5f), mid = puff(0, 0, -5, 0.2f, 0.5f);
    smoke_build(&nearp, 1, &cam, 1, v, idx);
    const uint32_t an = v[0].color >> 24;
    smoke_build(&mid, 1, &cam, 1, v, idx);
    const uint32_t am = v[0].color >> 24;
    CHECK(an < am / 2, "fades in near the camera: %u vs %u", an, am);
    smoke_build(&mid, 1, &cam, 2, v, idx);
    CHECK((v[0].color >> 24) >= 254, "density scales the opacity (at most 1): %u", v[0].color >> 24);
    SmokePuff faint = puff(0, 0, -5, 1, 0.001f);
    CHECK(smoke_build(&faint, 1, &cam, 1, v, idx) == 0, "an invisible puff is left out");
    /* The camera's translation: a puff at the camera's position + 5 m ahead. */
    const float moved[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -100, -50, 0, 1};
    const SmokeCam mc = {moved, 1.0f, 1.5f, 1.0002f, 0.1f};
    SmokePuff w = puff(100, 50, -5, 1, 0.3f);
    CHECK(smoke_build(&w, 1, &mc, 1, v, idx) == 1 && fabsf(v[0].w - 5) < 1e-3f, "world to view: %.3f", v[0].w);
}

static void test_texture(void) {
    static uint32_t px[SMOKE_TEX_SIZE * SMOKE_TEX_SIZE], px2[SMOKE_TEX_SIZE * SMOKE_TEX_SIZE];
    smoke_texture(px, SMOKE_TEX_SIZE);
    smoke_texture(px2, SMOKE_TEX_SIZE);
    CHECK(!memcmp(px, px2, sizeof px), "deterministic");
    const int s = SMOKE_TEX_SIZE;
    uint32_t edge = 0, centre = 0;
    for (int i = 0; i < s; i++) {
        const uint32_t e[4] = {px[i], px[(s - 1) * s + i], px[i * s], px[i * s + s - 1]};
        for (int k = 0; k < 4; k++) edge = (e[k] >> 24) > edge ? e[k] >> 24 : edge;
    }
    for (int y = s / 2 - 4; y < s / 2 + 4; y++)
        for (int x = s / 2 - 4; x < s / 2 + 4; x++) centre += px[y * s + x] >> 24;
    centre /= 64;
    CHECK(edge == 0, "transparent border: %u", edge);
    CHECK(centre > 120, "dense centre: %u", centre);
    int white = 1;
    for (int i = 0; i < s * s; i++) white &= (px[i] & 0xFFFFFFu) == 0xFFFFFFu;
    CHECK(white, "white (the vertex colour colours it)");
}

int main(void) {
    test_options();
    test_puff_life();
    test_fire_puffs();
    test_color();
    test_bursts();
    test_build();
    test_texture();
    if (fails) {
        printf("%d FAILED\n", fails);
        return 1;
    }
    printf("fire_smoke_test: ALL OK\n");
    return 0;
}
