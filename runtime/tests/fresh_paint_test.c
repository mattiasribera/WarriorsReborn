/* Game-independent test of --fresh-paint (src/fresh_paint.c): the option parser, the wet tags
 * (start, same wall again, pool bound, drying on the game clock), the texture analysis (dominant
 * colour, lowest paint per column), the tag quad's frame, the sheen (bounded, view dependent, zero
 * when dry) and the drips (growth on the clock alone, bounded, below the paint, fading when dry)
 * and the drip texture. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/fresh_paint.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void test_options(void) {
    FreshPaintConfig c = FRESH_PAINT_DEFAULTS;
    CHECK(!c.on && c.dry_s == PAINT_DRY_DEFAULT, "defaults: off, dry %.0f s", c.dry_s);
    CHECK(fresh_paint_arg(&c, "--fire-smoke", NULL) == 0 && !c.on, "other options are not consumed");
    CHECK(fresh_paint_arg(&c, "--fresh-paint", NULL) == 1 && c.on, "--fresh-paint turns it on");
    CHECK(fresh_paint_arg(&c, "--no-fresh-paint", NULL) == 1 && !c.on, "--no-fresh-paint turns it off");
    CHECK(fresh_paint_arg(&c, "--fresh-paint-dry", "120") == 2 && c.dry_s == 120.0f && !c.on, "dry sets the time only");
    CHECK(fresh_paint_arg(&c, "--fresh-paint-dry", "30") == 2 && fresh_paint_arg(&c, "--fresh-paint-dry", "300") == 2 && c.dry_s == 300.0f,
          "dry range 30-300");
    const char *bad[] = {"29", "301", "-5", "abc", "60s", "", "nan", NULL};
    for (int i = 0; i < 8; i++) {
        FreshPaintConfig d = FRESH_PAINT_DEFAULTS;
        CHECK(fresh_paint_arg(&d, "--fresh-paint-dry", bad[i]) == -1 && d.dry_s == PAINT_DRY_DEFAULT, "dry '%s' is rejected", bad[i] ? bad[i] : "(missing)");
    }
}

static void test_tags(void) {
    PaintTags tags;
    memset(&tags, 0, sizeof tags);
    const float dry = 90;
    CHECK(paint_tags_update(&tags, NULL, 0, 1000, dry) == 0, "nothing sprayed: no tag");
    const PaintSeen a = {0x039001ac, {350.28f, 89.28f, 1.34f}};
    CHECK(paint_tags_update(&tags, &a, 1, 2000, dry) == 1, "spraying starts a tag");
    PaintTag *t = paint_tag_near(&tags, (const float[3]){350.27f, 88.94f, 1.34f});
    CHECK(t && t->painting && t->start_ms == 2000 && t->done_ms == 2000 && t->id == 1, "the tag: painting from 2000, id 1");
    CHECK(t && paint_wetness(t, 2000, dry) == 1.0f, "wet while sprayed");
    paint_tags_update(&tags, &a, 1, 5000, dry);
    CHECK(t && t->start_ms == 2000 && t->done_ms == 5000, "still spraying: start kept, done moves on");
    paint_tags_update(&tags, NULL, 0, 5033, dry);
    CHECK(t && !t->painting && t->done_ms == 5000, "spraying ended at 5000");
    /* Drying: 1 at the end of spraying, falling, 0 at dry seconds; the same at any frame rate (the
     * clock alone decides). */
    float prev = 2;
    for (uint32_t ms = 5000; ms <= 5000 + 95000; ms += 500) {
        const float w = paint_wetness(t, ms, dry);
        CHECK(w >= 0 && w <= 1 && w <= prev + 1e-6f, "wetness %.3f at %u falls", w, ms);
        prev = w;
    }
    CHECK(paint_wetness(t, 5000, dry) == 1.0f && paint_wetness(t, 5000 + 90000, dry) == 0.0f, "1 at the end of spraying, 0 at 90 s");
    CHECK(fabsf(paint_wetness(t, 5000 + 45000, dry) - 0.5f) < 0.01f, "half wet half way");
    /* the same wall again (a new handle, same place): the same tag, wet again, its start kept */
    const PaintSeen a2 = {0x05000123, {350.40f, 89.20f, 1.30f}};
    paint_tags_update(&tags, &a2, 1, 40000, dry);
    CHECK(t && t->painting && t->done_ms == 40000 && t->start_ms == 2000 && t->id == 1, "the same wall sprayed again: the same tag");
    /* dry tags are dropped */
    CHECK(paint_tags_update(&tags, NULL, 0, 40000 + 90001, dry) == 0 && !paint_tag_near(&tags, a.pos), "a dry tag is dropped");
    /* the pool: a fifth tag takes the place of the driest */
    memset(&tags, 0, sizeof tags);
    for (int i = 0; i < PAINT_MAX_TAGS + 1; i++) {
        const PaintSeen s = {(uint32_t)(0x100 + i), {10.0f * (float)i, 0, 1}};
        paint_tags_update(&tags, &s, 1, 1000u + 1000u * (uint32_t)i, dry);
        paint_tags_update(&tags, NULL, 0, 1100u + 1000u * (uint32_t)i, dry);
    }
    int used = 0;
    for (int i = 0; i < PAINT_MAX_TAGS; i++) used += tags.t[i].used;
    CHECK(used == PAINT_MAX_TAGS, "pool bounded at %d (%d)", PAINT_MAX_TAGS, used);
    CHECK(!paint_tag_near(&tags, (const float[3]){0, 0, 1}) && paint_tag_near(&tags, (const float[3]){40, 0, 1}), "the oldest (driest) tag made room");
    CHECK(!paint_tag_near(&tags, (const float[3]){5, 0, 1}), "a quad between tags matches none");
    /* the clock wrapping around keeps the ages right */
    memset(&tags, 0, sizeof tags);
    paint_tags_update(&tags, &a, 1, 0xFFFFF000u, dry);
    paint_tags_update(&tags, NULL, 0, 0xFFFFF100u, dry);
    t = paint_tag_near(&tags, a.pos);
    CHECK(t && fabsf(paint_wetness(t, 0x00001000u, dry) - paint_wetness(t, 0xFFFFF000u + 0x2000u, dry)) < 1e-6f && paint_wetness(t, 0x00001000u, dry) > 0.95f &&
              paint_wetness(t, 0x00001000u, dry) < 1.0f,
          "clock wrap");
}

static void test_texture(void) {
    enum { W = 32, H = 32 };
    static uint32_t px[W * H];
    PaintTexInfo ti;
    memset(px, 0, sizeof px);
    CHECK(paint_tex_analyze(px, W, H, &ti) == -1, "an unpainted texture is rejected");
    CHECK(paint_tex_analyze(px, 0, H, &ti) == -1, "an empty texture is rejected");
    /* a red bar in columns 8-23, rows 4-19, a taller red leg at columns 12-15 down to row 27, a white
     * outline row 3 (white counts less than the saturated red) */
    for (int y = 4; y < 20; y++)
        for (int x = 8; x < 24; x++) px[y * W + x] = 0xFFE01010u;
    for (int y = 20; y < 28; y++)
        for (int x = 12; x < 16; x++) px[y * W + x] = 0xFFE01010u;
    for (int x = 8; x < 24; x++) px[3 * W + x] = 0xFFFFFFFFu;
    CHECK(paint_tex_analyze(px, W, H, &ti) == 0, "a painted texture");
    CHECK(ti.rgb[0] > 0.8f && ti.rgb[1] < 0.2f && ti.rgb[2] < 0.2f, "dominant colour red (%.2f %.2f %.2f)", ti.rgb[0], ti.rgb[1], ti.rgb[2]);
    /* 16 columns of 2 texels: columns 0-3 and 12-15 empty, 6-7 the leg (bottom row 27), the rest row 19 */
    for (int c = 0; c < PAINT_COLS; c++) {
        const float want = c < 4 || c >= 12 ? -1.0f : c == 6 || c == 7 ? 28.0f / H : 20.0f / H;
        CHECK(fabsf(ti.bottom_v[c] - want) < 1e-4f, "column %d bottom %.3f (want %.3f)", c, ti.bottom_v[c], want);
    }
}

/* The level87 tag: an upright quad facing +x, 1.6 m wide, 0.92 m tall, uv 0-1. */
static void tag_quad(float w[4][3], float uv[4][2], float width) {
    const float c[3] = {350.27f, 89.28f, 1.34f};
    const float x[4] = {-0.5f, 0.5f, 0.5f, -0.5f}, z[4] = {0.46f, 0.46f, -0.46f, -0.46f};
    for (int k = 0; k < 4; k++) {
        w[k][0] = c[0];
        w[k][1] = c[1] + x[k] * width;
        w[k][2] = c[2] + z[k];
        uv[k][0] = x[k] + 0.5f;
        uv[k][1] = 0.5f - z[k] / 0.92f;
    }
}

static void test_quad(void) {
    float w[4][3], uv[4][2];
    const float eye[3] = {354, 89.5f, 1.7f};
    PaintQuad q;
    tag_quad(w, uv, 1.6f);
    CHECK(paint_quad((const float (*)[3])w, (const float (*)[2])uv, eye, &q) == 0, "an upright quad");
    CHECK(q.n[0] > 0.99f, "normal towards the eye (%.2f %.2f %.2f)", q.n[0], q.n[1], q.n[2]);
    CHECK(fabsf(q.du[1] - 1.6f) < 1e-3f && fabsf(q.dv[2] + 0.92f) < 1e-3f, "du along the wall, dv down");
    CHECK(q.u0 == 0 && q.u1 == 1 && q.v0 == 0 && q.v1 == 1, "uv rectangle");
    const float eye2[3] = {346, 89.5f, 1.7f};
    CHECK(paint_quad((const float (*)[3])w, (const float (*)[2])uv, eye2, &q) == 0 && q.n[0] < -0.99f, "seen from behind: the normal flips to the eye");
    tag_quad(w, uv, 0);
    for (int k = 0; k < 4; k++) uv[k][0] = 0.004f;
    CHECK(paint_quad((const float (*)[3])w, (const float (*)[2])uv, eye, &q) == -1, "no width yet: degenerate");
    float g[4][3] = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0.1f}, {0, 1, 0.1f}};
    float guv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    CHECK(paint_quad((const float (*)[3])g, (const float (*)[2])guv, eye, &q) == -1, "a ground decal is not a tag");
}

static float gloss_of(uint32_t c) { return (float)((c >> 16) & 0xFF) / 255.0f; }

static void test_sheen(void) {
    float w[4][3], uv[4][2];
    tag_quad(w, uv, 1.6f);
    PaintQuad q;
    const float eye[3] = {354, 89.5f, 1.7f};
    paint_quad((const float (*)[3])w, (const float (*)[2])uv, eye, &q);
    static PaintVert v[PAINT_SHEEN_VERTS];
    static uint32_t idx[PAINT_SHEEN_INDICES];
    CHECK(paint_sheen(&q, eye, NULL, 0, 0, v, idx) == 0, "dry: no sheen");
    /* a lamp mirrored in the wall towards the eye: the highlight is where the reflection is */
    const PaintLight lamp = {{354, 89.9f, 1.0f}, {0.4f, 0.36f, 0.3f}, 8};   /* dim: no channel clips */
    const int nv = paint_sheen(&q, eye, &lamp, 1, 1, v, idx);
    CHECK(nv == PAINT_SHEEN_VERTS, "grid of %d vertices (%d)", PAINT_SHEEN_VERTS, nv);
    int in_range = 1;
    for (int i = 0; i < PAINT_SHEEN_INDICES; i++) in_range &= idx[i] < (uint32_t)nv;
    CHECK(in_range, "indices in range");
    /* the lamp's part: the gloss with it less the gloss without it (the soft light) */
    static PaintVert base[PAINT_SHEEN_VERTS], h[PAINT_SHEEN_VERTS];
    paint_sheen(&q, eye, NULL, 0, 1, base, idx);
    float peak = 0, low = 1;
    int peak_i = 0;
    for (int i = 0; i < nv; i++) {
        const float g = gloss_of(v[i].gloss) - gloss_of(base[i].gloss);
        if (g > peak) peak = g, peak_i = i;
        low = g < low ? g : low;
        const float dx = v[i].pos[0] - 350.27f;
        CHECK(fabsf(dx) < 1e-3f, "vertex on the wall plane (%.4f)", dx);
    }
    CHECK(peak > 0.2f && low < 0.25f * peak, "the lamp's highlight (peak %.2f) is a spot (least %.2f)", peak, low);
    /* mirror point: halfway in y and z between eye and lamp */
    CHECK(fabsf(v[peak_i].pos[1] - 89.7f) < 0.35f && fabsf(v[peak_i].pos[2] - 1.35f) < 0.3f, "highlight near the mirror point (%.2f %.2f)", v[peak_i].pos[1],
          v[peak_i].pos[2]);
    /* half wet: half the gloss (where nothing is clipped) */
    paint_sheen(&q, eye, &lamp, 1, 0.5f, h, idx);
    float most = 0;
    int ok_half = 1;
    for (int i = 0; i < nv; i++)
        if (gloss_of(v[i].gloss) < 0.99f) ok_half &= fabsf(gloss_of(h[i].gloss) - 0.5f * gloss_of(v[i].gloss)) < 0.01f;
    CHECK(ok_half, "half wet, half the gloss");
    for (int i = 0; i < nv; i++) most = fmaxf(most, gloss_of(base[i].gloss));
    CHECK(most > 0.1f && most < 0.7f, "the soft light alone: a gloss (%.2f), not a glare", most);
    /* the highlight moves when the eye moves */
    const float eye3[3] = {354, 88.0f, 1.7f};
    paint_sheen(&q, eye3, &lamp, 1, 1, h, idx);
    static PaintVert base3[PAINT_SHEEN_VERTS];
    paint_sheen(&q, eye3, NULL, 0, 1, base3, idx);
    int peak3 = 0;
    for (int i = 0; i < nv; i++)
        if (gloss_of(h[i].gloss) - gloss_of(base3[i].gloss) > gloss_of(h[peak3].gloss) - gloss_of(base3[peak3].gloss)) peak3 = i;
    CHECK(peak3 != peak_i, "view dependent highlight");
}

static void test_drips(void) {
    float w[4][3], uv[4][2];
    tag_quad(w, uv, 1.6f);
    PaintQuad q;
    const float eye[3] = {354, 89.5f, 1.7f};
    paint_quad((const float (*)[3])w, (const float (*)[2])uv, eye, &q);
    PaintTexInfo ti;
    ti.rgb[0] = 0.9f, ti.rgb[1] = 0.05f, ti.rgb[2] = 0.05f;
    for (int c = 0; c < PAINT_COLS; c++) ti.bottom_v[c] = c < 3 ? -1.0f : 0.8f;
    PaintVert v[PAINT_DRIPS * 4];
    uint32_t idx[PAINT_DRIPS * 6];
    CHECK(paint_drips(&q, &ti, 1, 0.0f, 1, v, idx) == 0, "no drip at the first moment");
    const int n = paint_drips(&q, &ti, 1, 30.0f, 1, v, idx);
    CHECK(n == PAINT_DRIPS, "all drips after 30 s (%d)", n);
    for (int d = 0; d < n; d++) {
        float top = -1e9f, bottom = 1e9f, y0 = 1e9f, y1 = -1e9f;
        for (int k = 0; k < 4; k++) {
            const PaintVert *p = &v[d * 4 + k];
            top = fmaxf(top, p->pos[2]);
            bottom = fminf(bottom, p->pos[2]);
            y0 = fminf(y0, p->pos[1]);
            y1 = fmaxf(y1, p->pos[1]);
            CHECK(p->pos[0] > 350.27f && p->pos[0] < 350.27f + 0.01f, "drip just in front of the wall (%.4f)", p->pos[0]);
            CHECK(((p->body >> 16) & 0xFF) > 200 && ((p->body >> 8) & 0xFF) < 30 && (p->body >> 24) > 240, "drip in the tag's colour, opaque (%08x)", p->body);
        }
        /* from the lowest paint (v 0.8: z = 1.80 - 0.8 x 0.92 = 1.064) down */
        CHECK(top <= 1.064f + 0.01f && top > 1.03f, "drip %d leaves the paint (%.3f)", d, top);
        const float len = top - bottom, wid = y1 - y0;
        CHECK(len >= PAINT_DRIP_L0 * 0.92f * 0.9f && len <= PAINT_DRIP_L1 * 0.92f + 0.03f, "drip %d length %.3f", d, len);
        CHECK(wid >= PAINT_DRIP_W0 * 0.99f && wid <= PAINT_DRIP_W1 * 1.01f, "drip %d width %.3f", d, wid);
        const float u = (0.5f * (y0 + y1) - (89.28f - 0.8f)) / 1.6f;
        CHECK(u >= 3.0f / PAINT_COLS - 0.02f, "drip %d under a painted column (u %.3f)", d, u);
        for (int k = 0; k < 6; k++) CHECK(idx[d * 6 + k] >= (uint32_t)d * 4 && idx[d * 6 + k] < (uint32_t)d * 4 + 4, "drip indices");
    }
    /* growth: never shorter later; the same at any frame rate (the age alone decides) */
    /* each drip, known by where it hangs (its centre along the wall), only grows */
    float seen_y[PAINT_DRIPS], seen_len[PAINT_DRIPS];
    int nseen = 0, ok = 1;
    for (int f = 0; f <= 20 * 30; f++) {
        PaintVert a[PAINT_DRIPS * 4];
        uint32_t ai[PAINT_DRIPS * 6];
        const int m = paint_drips(&q, &ti, 7, f / 30.0f, 1, a, ai);
        for (int d = 0; d < m; d++) {
            float top = -1e9f, bottom = 1e9f, y = 0;
            for (int k = 0; k < 4; k++) top = fmaxf(top, a[d * 4 + k].pos[2]), bottom = fminf(bottom, a[d * 4 + k].pos[2]), y += a[d * 4 + k].pos[1] / 4;
            int j = 0;
            while (j < nseen && fabsf(seen_y[j] - y) > 1e-4f) j++;
            if (j == nseen && nseen < PAINT_DRIPS) seen_y[nseen] = y, seen_len[nseen++] = 0;
            if (j < nseen) {
                ok &= top - bottom >= seen_len[j] - 1e-5f;
                seen_len[j] = top - bottom;
            }
        }
    }
    CHECK(nseen == PAINT_DRIPS, "%d distinct drips", nseen);
    CHECK(ok, "drips only grow");
    /* drying: the paint fades only at the end, the highlight with the wetness */
    paint_drips(&q, &ti, 1, 30.0f, 0.5f, v, idx);
    CHECK((v[0].body >> 24) > 240 && fabsf((float)((v[0].gloss >> 16) & 0xFF) / 255.0f - 0.5f * PAINT_DRIP_GLOSS) < 0.02f, "half wet: paint opaque, half the highlight");
    paint_drips(&q, &ti, 1, 30.0f, 0.1f, v, idx);
    CHECK((v[0].body >> 24) < 128, "nearly dry: the drips fade (%u)", v[0].body >> 24);
    CHECK(paint_drips(&q, &ti, 1, 30.0f, 0, v, idx) == 0, "dry: no drips");
    /* no painted column: no drips */
    for (int c = 0; c < PAINT_COLS; c++) ti.bottom_v[c] = -1;
    CHECK(paint_drips(&q, &ti, 1, 30.0f, 1, v, idx) == 0, "nothing painted: no drips");
}

static void test_drip_texture(void) {
    static uint32_t px[PAINT_TEX_W * PAINT_TEX_H];
    paint_drip_texture(px);
    const uint32_t mid = PAINT_TEX_W / 2;
    CHECK((px[0] >> 24) == 0 && (px[PAINT_TEX_H / 2 * PAINT_TEX_W] >> 24) < 40, "edges transparent");
    CHECK((px[PAINT_TEX_H / 2 * PAINT_TEX_W + mid] >> 24) > 200, "body opaque");
    /* the bead near the bottom is wider than the thread near the top */
    int top_w = 0, bead_w = 0;
    for (uint32_t x = 0; x < PAINT_TEX_W; x++) {
        top_w += (px[6 * PAINT_TEX_W + x] >> 24) > 128;
        bead_w += (px[(PAINT_TEX_H - 6) * PAINT_TEX_W + x] >> 24) > 128;
    }
    CHECK(bead_w > top_w && top_w > 0, "bead %d wider than the top %d", bead_w, top_w);
    uint32_t hi = 0;
    for (uint32_t x = 0; x < PAINT_TEX_W; x++) hi = (px[PAINT_TEX_H / 2 * PAINT_TEX_W + x] & 0xFF) > hi ? (px[PAINT_TEX_H / 2 * PAINT_TEX_W + x] & 0xFF) : hi;
    CHECK(hi > 180 && (px[PAINT_TEX_H / 2 * PAINT_TEX_W + 1] & 0xFF) < 60, "a highlight line, dark at the side");
}

int main(void) {
    test_options();
    test_tags();
    test_texture();
    test_quad();
    test_sheen();
    test_drips();
    test_drip_texture();
    if (fails) {
        printf("%d FAILED\n", fails);
        return 1;
    }
    printf("fresh_paint_test: ALL OK\n");
    return 0;
}
