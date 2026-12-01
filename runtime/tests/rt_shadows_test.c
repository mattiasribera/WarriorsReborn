/* Game-independent test of --rt-shadows (src/rt_shadows.h, src/rt_shadows.c): the options, the
 * activation decision and its reasons, the per-frame gate, the lights the rays go to, the
 * acceleration structure's input built from a frame's skinned vertices (compact vertex ranges,
 * rebased indices) and their world positions through clip_to_world, and the light jitter. */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "../src/rt_shadows.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
static int near(float a, float b, float e) { return fabsf(a - b) <= e; }

static void test_options(void) {
    RtShadowConfig c = RT_SHADOWS_DEFAULTS;
    CHECK(!c.on && c.live, "off by default (live switch on: it only matters with --rt-shadows)");
    CHECK(rt_shadows_arg(&c, "--lamp-shadows") == 0 && !c.on, "other options are not consumed");
    CHECK(rt_shadows_arg(&c, "--rt-shadows") == 1 && c.on, "--rt-shadows turns it on");
    CHECK(rt_shadows_arg(&c, "--no-rt-shadows") == 1 && !c.on, "--no-rt-shadows turns it off");
    CHECK(rt_shadows_arg(&c, "--rt-shadowsx") == 0 && !c.on, "a longer option is not ours");
}

static RtCaps all_caps(void) {
    RtCaps c;
    memset(&c, 0, sizeof c);
    c.want = 1;
    c.bits64 = 1;
    c.lamp_shadow = 1;
    c.loader = RT_VK_VERSION(1, 3, 0);
    c.api = RT_VK_VERSION(1, 3, 289);
    c.ray_query = c.accel = c.deferred = c.bda = 1;
    return c;
}

static void test_decide(void) {
    RtCaps c = all_caps();
    CHECK(rt_shadows_decide(&c) == RT_ON, "everything there: on");
    c.want = 0;
    CHECK(rt_shadows_decide(&c) == RT_OFF_NOT_ASKED, "flag off: off, whatever the device");
    c = all_caps();
    c.bits64 = 0;
    CHECK(rt_shadows_decide(&c) == RT_OFF_32BIT, "in-process (32-bit) renderer: off");
    c = all_caps();
    c.lamp_shadow = 0;
    CHECK(rt_shadows_decide(&c) == RT_OFF_LAMP_SHADOWS, "without --lamp-shadows: off");
    c = all_caps();
    c.loader = RT_VK_VERSION(1, 1, 0);
    CHECK(rt_shadows_decide(&c) == RT_OFF_LOADER, "Vulkan 1.1 loader: off");
    c.loader = 0;
    CHECK(rt_shadows_decide(&c) == RT_OFF_LOADER, "unknown (1.0) loader: off");
    c = all_caps();
    c.api = RT_VK_VERSION(1, 1, 120);
    CHECK(rt_shadows_decide(&c) == RT_OFF_API, "Vulkan 1.1 device: off");
    c = all_caps();
    c.accel = 0;
    CHECK(rt_shadows_decide(&c) == RT_OFF_ACCEL, "no acceleration structures: off");
    c = all_caps();
    c.ray_query = 0;
    CHECK(rt_shadows_decide(&c) == RT_OFF_RAY_QUERY, "no ray query: off");
    c = all_caps();
    c.bda = 0;
    CHECK(rt_shadows_decide(&c) == RT_OFF_EXTS, "no buffer device address: off");
    c = all_caps();
    c.deferred = 0;
    CHECK(rt_shadows_decide(&c) == RT_OFF_EXTS, "no deferred host operations: off");
    /* the first missing thing is the reason, in the order the user can act on it */
    c = all_caps();
    c.bits64 = 0;
    c.ray_query = 0;
    CHECK(rt_shadows_decide(&c) == RT_OFF_32BIT, "32-bit before the device's features");
    /* every reason has its text, mentioning what to do or what is missing */
    for (int r = 0; r < RT_REASON_COUNT; r++) CHECK(rt_shadows_reason(r)[0] != 0, "reason %d has a text", r);
    CHECK(strstr(rt_shadows_reason(RT_OFF_32BIT), "--render-process helper") != NULL, "32-bit: points at the helper");
    CHECK(strstr(rt_shadows_reason(RT_OFF_RAY_QUERY), "VK_KHR_ray_query") != NULL, "names the extension");
    CHECK(strstr(rt_shadows_reason(RT_OFF_LAMP_SHADOWS), "--lamp-shadows") != NULL, "names the option");
    CHECK(!strcmp(rt_shadows_reason(-1), "?") && !strcmp(rt_shadows_reason(RT_REASON_COUNT), "?"), "out of range: ?");
    char line[160];
    rt_shadows_line(line, sizeof line, RT_ON, "NVIDIA GeForce RTX 2060");
    CHECK(!strcmp(line, "[rt-shadows] on: ray-query lamp character shadows on NVIDIA GeForce RTX 2060"), "on line: %s", line);
    rt_shadows_line(line, sizeof line, RT_OFF_ACCEL, "llvmpipe");
    CHECK(!strncmp(line, "[rt-shadows] off: ", 18) && strstr(line, "height-field march") != NULL, "off line: %s", line);
    rt_shadows_line(line, sizeof line, RT_OFF_LAMP_SHADOWS, "x");
    CHECK(!strcmp(line, "[rt-shadows] off: it needs --lamp-shadows (the rays replace its march)"), "no lamp shadows, no march: %s", line);
    rt_shadows_line(line, 8, RT_ON, "x");
    CHECK(strlen(line) == 7, "truncated, terminated");
}

static void test_frame_gate(void) {
    RtShadowConfig c = RT_SHADOWS_DEFAULTS;
    CHECK(!rt_shadows_frame(&c, 1, 3, 1), "flag off: no frame");
    c.on = 1;
    CHECK(rt_shadows_frame(&c, 1, 3, 1), "flag, renderer, lights, camera: traced");
    CHECK(!rt_shadows_frame(&c, 0, 3, 1), "renderer without it (in-process or no RT): march");
    CHECK(!rt_shadows_frame(&c, 1, 0, 1), "no lamp shadow lights this frame: nothing");
    CHECK(!rt_shadows_frame(&c, 1, 3, 0), "no camera (clip_to_world unknown): march");
    c.live = 0;
    CHECK(!rt_shadows_frame(&c, 1, 3, 1), "xbctl opt rt-shadows 0: march");
}

static void test_lamps(void) {
    RLampShadowLight l[RENDERER_LAMP_SHADOW_MAX + 2];
    memset(l, 0, sizeof l);
    for (int i = 0; i < RENDERER_LAMP_SHADOW_MAX + 2; i++) {
        l[i].radius = 8;
        l[i].weight = 0.5f;
    }
    CHECK(rt_shadows_lamps(l, 3) == 0x7u, "three lights: bits 0-2");
    l[1].weight = 0;
    CHECK(rt_shadows_lamps(l, 3) == 0x5u, "a light of weight 0 gets no rays");
    l[1].weight = 0.5f;
    l[2].radius = 0;
    CHECK(rt_shadows_lamps(l, 3) == 0x3u, "a light without a radius gets no rays");
    l[2].radius = 8;
    CHECK(rt_shadows_lamps(l, RENDERER_LAMP_SHADOW_MAX + 2) == 0xFFu, "at most %d lights", RENDERER_LAMP_SHADOW_MAX);
    CHECK(rt_shadows_lamps(l, 0) == 0 && rt_shadows_lamps(NULL, 3) == 0, "none");
}

/* A perspective camera at (2, -5, 1.6) looking along +y (world up +z), as the title's c69-c72 rows:
 * clip = M (x, y, z, 1). */
static void camera(float m[4][4]) {
    const float eye[3] = {2, -5, 1.6f};
    /* view: x right = world x, y up = world z, looking along world +y (view -z = world +y) */
    const float view[4][4] = {{1, 0, 0, -eye[0]}, {0, 0, 1, -eye[2]}, {0, -1, 0, eye[1]}, {0, 0, 0, 1}};
    const float f = 1.0f / tanf(0.5f * 1.0f), aspect = 16.0f / 9.0f, zn = 0.1f, zf = 300.0f;
    const float proj[4][4] = {{f / aspect, 0, 0, 0}, {0, f, 0, 0}, {0, 0, zf / (zn - zf), zn * zf / (zn - zf)}, {0, 0, -1, 0}};
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) {
            float v = 0;
            for (int k = 0; k < 4; k++) v += proj[i][k] * view[k][j];
            m[i][j] = v;
        }
}
static void to_clip(const float m[4][4], const float p[3], RVertex *v) {
    float c[4];
    for (int i = 0; i < 4; i++) c[i] = m[i][0] * p[0] + m[i][1] * p[1] + m[i][2] * p[2] + m[i][3];
    memset(v, 0, sizeof *v);
    v->x = c[0];
    v->y = c[1];
    v->z = c[2];
    v->w = c[3];
}

static void test_clip_to_world(void) {
    float m[4][4], c2w[3][4];
    camera(m);
    CHECK(rt_clip_to_world(m, c2w) == 0, "an invertible camera");
    const float pts[3][3] = {{2, 3, 0}, {-4.5f, 20, 1.8f}, {7, 60, 12}};
    for (int k = 0; k < 3; k++) {
        RVertex v;
        to_clip(m, pts[k], &v);
        float w[3];
        rt_clip_apply(c2w, &v.x, w);
        CHECK(near(w[0], pts[k][0], 1e-3f) && near(w[1], pts[k][1], 1e-3f) && near(w[2], pts[k][2], 1e-3f), "point %d back: %f %f %f", k, w[0],
              w[1], w[2]);
    }
    float flat[4][4];
    memset(flat, 0, sizeof flat);
    flat[0][0] = flat[1][1] = 1;   /* no w row: singular */
    CHECK(rt_clip_to_world(flat, c2w) < 0, "a singular camera is refused");
}

static void test_blas(void) {
    /* A synthetic frame: a world draw (not a caster), then two skinned characters, as the frame's
     * vertex array; the casters' indices are relative to their first vertex. */
    float m[4][4], c2w[3][4];
    camera(m);
    rt_clip_to_world(m, c2w);
    RVertex verts[64];
    float world[64][3];
    for (int i = 0; i < 64; i++) {
        world[i][0] = 1.0f + 0.1f * (float)(i % 7);
        world[i][1] = 4.0f + 0.05f * (float)i;
        world[i][2] = 0.02f * (float)(i % 11);
        to_clip(m, world[i], &verts[i]);
    }
    const uint32_t a_idx[] = {0, 1, 2, 2, 1, 3, 3, 3, 4, 4, 5, 6, 9};   /* a degenerate triangle and a stray index past the last one */
    const uint32_t b_idx[] = {0, 2, 1, 1, 2, 3};
    uint32_t idx[32];
    RtDrawRange ranges[4];
    RtBlasInput b;
    rt_blas_begin(&b, idx, 32, ranges, 4, 1000);
    CHECK(rt_blas_add(&b, 20, a_idx, 13) == 3, "character a: 3 triangles (one degenerate dropped, a stray 13th index ignored)");
    CHECK(b.nv == 7 && b.ndraws == 1 && ranges[0].src_first == 20 && ranges[0].count == 7 && ranges[0].dst_first == 0,
          "a: vertices 20..26 (up to its largest index) at 0");
    CHECK(rt_blas_add(&b, 40, b_idx, 6) == 2, "character b: 2 triangles");
    CHECK(b.nv == 11 && b.ni == 15 && b.ndraws == 2 && ranges[1].src_first == 40 && ranges[1].count == 4 && ranges[1].dst_first == 7,
          "b: vertices 40..43 at 7 (nv %u ni %u)", b.nv, b.ni);
    const uint32_t want[15] = {0, 1, 2, 2, 1, 3, 4, 5, 6, 7, 9, 8, 8, 9, 10};
    CHECK(!memcmp(idx, want, sizeof want), "indices rebased onto the compact vertices");
    CHECK(b.dropped == 1, "one triangle dropped (%u)", b.dropped);
    /* what the device does with them (shaders/rt_verts.comp): each compact vertex is its source
     * vertex's clip (x, y, w) through clip_to_world */
    for (uint32_t d = 0; d < b.ndraws; d++)
        for (uint32_t k = 0; k < ranges[d].count; k++) {
            const uint32_t src = ranges[d].src_first + k;
            float w[3];
            rt_clip_apply(c2w, &verts[src].x, w);
            CHECK(near(w[0], world[src][0], 1e-3f) && near(w[1], world[src][1], 1e-3f) && near(w[2], world[src][2], 1e-3f),
                  "compact vertex %u = source %u in the world", ranges[d].dst_first + k, src);
        }
    /* the caps: a draw that does not fit is left out whole */
    CHECK(rt_blas_add(&b, 0, b_idx, 6) == 2 && b.ndraws == 3, "a third draw fits");
    const uint32_t big[24] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23};
    CHECK(rt_blas_add(&b, 0, big, 24) == 0 && b.ni == 21 && b.dropped == 9, "past the index capacity: left out whole");
    RtBlasInput v;
    rt_blas_begin(&v, idx, 32, ranges, 4, 5);
    CHECK(rt_blas_add(&v, 0, b_idx, 6) == 2 && rt_blas_add(&v, 0, b_idx, 6) == 0 && v.nv == 4, "past the vertex capacity: left out");
    CHECK(rt_blas_add(&v, 0, b_idx, 2) == 0 && v.dropped == 2, "fewer than 3 indices: nothing");
}

static void test_jitter(void) {
    float a[2], b[2], sum[2] = {0, 0};
    for (uint32_t f = 0; f < 64; f++) {
        rt_shadows_jitter(f, a);
        rt_shadows_jitter(f, b);
        CHECK(a[0] == b[0] && a[1] == b[1], "frame %u: the same point every time", f);
        CHECK(a[0] * a[0] + a[1] * a[1] <= 1.0f + 1e-6f, "frame %u: inside the unit disk", f);
        float c[2];
        rt_shadows_jitter(f + 1, c);
        CHECK(fabsf(c[0] - a[0]) + fabsf(c[1] - a[1]) > 1e-3f, "frame %u: the next frame moves", f);
        sum[0] += a[0];
        sum[1] += a[1];
    }
    CHECK(fabsf(sum[0] / 64) < 0.1f && fabsf(sum[1] / 64) < 0.1f, "centred over 64 frames: %f %f", sum[0] / 64, sum[1] / 64);
    rt_shadows_jitter(RT_JITTER_PERIOD, a);
    rt_shadows_jitter(0, b);
    CHECK(a[0] == b[0] && a[1] == b[1], "periodic (%d frames)", RT_JITTER_PERIOD);
}

int main(void) {
    test_options();
    test_decide();
    test_frame_gate();
    test_lamps();
    test_clip_to_world();
    test_blas();
    test_jitter();
    if (fails) {
        printf("rt_shadows_test: %d failures\n", fails);
        return 1;
    }
    printf("rt_shadows_test: ALL OK\n");
    return 0;
}
