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
    CHECK(rt_shadows_arg(&c, "--lamp-shadows", "on") == 0 && !c.on, "other options are not consumed");
    CHECK(rt_shadows_arg(&c, "--rt-shadows", "on") == 1 && c.on, "--rt-shadows turns it on (and takes no value)");
    CHECK(rt_shadows_arg(&c, "--no-rt-shadows", NULL) == 1 && !c.on, "--no-rt-shadows turns it off");
    CHECK(rt_shadows_arg(&c, "--rt-shadowsx", NULL) == 0 && !c.on, "a longer option is not ours");
}

/* --rt-world-shadows on|off: off by default, a value is required. */
static void test_world_options(void) {
    RtShadowConfig c = RT_SHADOWS_DEFAULTS;
    CHECK(!c.world && c.world_live, "world off by default (its live switch on)");
    CHECK(rt_shadows_arg(&c, "--rt-world-shadows", "on") == 2 && c.world, "--rt-world-shadows on: two arguments, on");
    CHECK(rt_shadows_arg(&c, "--rt-world-shadows", "off") == 2 && !c.world, "--rt-world-shadows off");
    CHECK(rt_shadows_arg(&c, "--rt-world-shadows", "yes") < 0 && !c.world, "another value is refused");
    CHECK(rt_shadows_arg(&c, "--rt-world-shadows", NULL) < 0, "a missing value is refused");
    CHECK(rt_shadows_arg(&c, "--rt-world-shadowsx", "on") == 0, "a longer option is not ours");
    CHECK(!c.on, "--rt-world-shadows alone does not turn --rt-shadows on");
}

/* The world rays' gate: the option, both live switches, ray tracing in the renderer and a camera. */
static void test_world_gate(void) {
    RtShadowConfig c = RT_SHADOWS_DEFAULTS;
    c.world = 1;
    CHECK(!rt_world_frame(&c, 1, 1), "without --rt-shadows: nothing");
    c.on = 1;
    CHECK(rt_world_frame(&c, 1, 1), "--rt-shadows --rt-world-shadows on, renderer, camera: world rays");
    CHECK(!rt_world_frame(&c, 0, 1), "renderer without ray tracing (in-process, no ray query): nothing");
    CHECK(!rt_world_frame(&c, 1, 0), "no camera: nothing");
    c.world_live = 0;
    CHECK(!rt_world_frame(&c, 1, 1), "xbctl opt rt-world-shadows 0: nothing");
    c.world_live = 1;
    c.live = 0;
    CHECK(!rt_world_frame(&c, 1, 1), "xbctl opt rt-shadows 0: nothing either");
    c.live = 1;
    c.world = 0;
    CHECK(!rt_world_frame(&c, 1, 1), "--rt-world-shadows off: nothing");
    char line[256];
    CHECK(!strcmp(rt_world_line(line, sizeof line, 1, RT_ON),
                  "[rt-shadows] world: on: buildings and scenery cast ray-traced sun and lamp shadows"), "on line: %s", line);
    CHECK(!strcmp(rt_world_line(line, sizeof line, 1, RT_OFF_32BIT), "[rt-shadows] world: off: --rt-shadows is off; the world shadows stay as they are"),
          "off line: %s", line);
    CHECK(rt_world_line(line, sizeof line, 0, RT_ON) == NULL, "not asked: no line");
}

/* --rt-reflections / --no-rt-reflections (S6): off by default, no value, independent of the others. */
static void test_refl_options(void) {
    RtShadowConfig c = RT_SHADOWS_DEFAULTS;
    CHECK(!c.refl && c.refl_live, "reflections off by default (their live switch on)");
    CHECK(rt_shadows_arg(&c, "--rt-reflections", NULL) == 1 && c.refl, "--rt-reflections turns them on (one argument)");
    CHECK(rt_shadows_arg(&c, "--no-rt-reflections", "on") == 1 && !c.refl, "--no-rt-reflections turns them off (the next argument is not taken)");
    CHECK(rt_shadows_arg(&c, "--rt-reflectionsx", NULL) == 0, "a longer option is not ours");
    CHECK(rt_shadows_arg(&c, "--rt-reflections", NULL) == 1 && !c.on && !c.world, "--rt-reflections alone turns neither the shadows nor the world on");
}

/* The game sends the characters and the world for the reflections when: --rt-shadows and
 * --rt-reflections with both live switches, the renderer traces, the frame reflects (wet ground or
 * glass) and a camera. */
static void test_refl_gate(void) {
    RtShadowConfig c = RT_SHADOWS_DEFAULTS;
    c.refl = 1;
    CHECK(!rt_refl_frame(&c, 1, 1, 1), "without --rt-shadows: nothing");
    c.on = 1;
    CHECK(rt_refl_frame(&c, 1, 1, 1), "--rt-shadows --rt-reflections, renderer, reflecting frame, camera: rays");
    CHECK(!rt_refl_frame(&c, 0, 1, 1), "renderer without ray tracing (in-process, no ray query): nothing");
    CHECK(!rt_refl_frame(&c, 1, 0, 1), "a frame without wet ground or glass: nothing");
    CHECK(!rt_refl_frame(&c, 1, 1, 0), "no camera: nothing");
    c.refl_live = 0;
    CHECK(!rt_refl_frame(&c, 1, 1, 1), "xbctl opt rt-reflections 0: nothing");
    c.refl_live = 1;
    c.live = 0;
    CHECK(!rt_refl_frame(&c, 1, 1, 1), "xbctl opt rt-shadows 0: nothing either");
    c.live = 1;
    c.refl = 0;
    CHECK(!rt_refl_frame(&c, 1, 1, 1), "--no-rt-reflections: nothing");
    /* the world joins the structure for the reflections even without --rt-world-shadows, but only
     * --rt-world-shadows lets the shadows' rays test it */
    CHECK(rt_world_wanted(1, 0) && rt_world_wanted(0, 1) && rt_world_wanted(1, 1) && !rt_world_wanted(0, 0), "world kept for shadows or reflections");
    CHECK(rt_world_shadow_rays(1, 1) && !rt_world_shadow_rays(1, 0) && !rt_world_shadow_rays(0, 1), "world shadow rays: in the structure and asked for");
}

/* The renderer's decision and its one log line: unchanged look (and why) without ray queries. */
static void test_refl_decide(void) {
    CHECK(rt_refl_decide(0, RT_ON, 1, 1, 1) == RT_REFL_NOT_ASKED, "not asked: off");
    CHECK(rt_refl_decide(1, RT_ON, 1, 1, 1) == RT_REFL_ON, "everything there: on");
    CHECK(rt_refl_decide(1, RT_OFF_32BIT, 1, 1, 1) == RT_REFL_OFF_RT, "in-process renderer: off");
    CHECK(rt_refl_decide(1, RT_OFF_RAY_QUERY, 1, 1, 1) == RT_REFL_OFF_RT, "no ray query (Iris Xe, older AMD): off");
    CHECK(rt_refl_decide(1, RT_OFF_NOT_ASKED, 1, 1, 1) == RT_REFL_OFF_RT, "without --rt-shadows: off");
    CHECK(rt_refl_decide(1, RT_ON, 1, 0, 1) == RT_REFL_OFF_WET, "no wet ground pass: off");
    CHECK(rt_refl_decide(1, RT_ON, 0, 1, 1) == RT_REFL_OFF_SSSR, "classic reflections: off");
    CHECK(rt_refl_decide(1, RT_ON, 1, 1, 0) == RT_REFL_OFF_SETUP, "the pipeline could not be made: off");
    CHECK(rt_refl_decide(1, RT_OFF_32BIT, 0, 0, 0) == RT_REFL_OFF_RT, "ray tracing is the first reason");
    char line[320];
    CHECK(rt_refl_line(line, sizeof line, RT_REFL_NOT_ASKED, RT_ON, "x") == NULL, "not asked: no line");
    rt_refl_line(line, sizeof line, RT_REFL_ON, RT_ON, "NVIDIA GeForce RTX 2060");
    CHECK(!strcmp(line, "[rt-reflections] on: ray-query reflections of the world and the characters in wet ground and glass on NVIDIA GeForce RTX 2060"),
          "on line: %s", line);
    rt_refl_line(line, sizeof line, RT_REFL_OFF_RT, RT_OFF_32BIT, "x");
    CHECK(!strncmp(line, "[rt-reflections] off: ", 22) && strstr(line, "--render-process helper") && strstr(line, "screen-space reflections stay"),
          "32-bit line: %s", line);
    rt_refl_line(line, sizeof line, RT_REFL_OFF_RT, RT_OFF_RAY_QUERY, "x");
    CHECK(strstr(line, "VK_KHR_ray_query") != NULL, "no ray query line names it: %s", line);
    rt_refl_line(line, sizeof line, RT_REFL_OFF_RT, RT_OFF_NOT_ASKED, "x");
    CHECK(strstr(line, "--rt-shadows") != NULL, "without --rt-shadows the line says so: %s", line);
    rt_refl_line(line, sizeof line, RT_REFL_OFF_SSSR, RT_ON, "x");
    CHECK(strstr(line, "--reflections sssr") != NULL, "classic: names the option: %s", line);
    rt_refl_line(line, sizeof line, RT_REFL_OFF_WET, RT_ON, "x");
    CHECK(strstr(line, "--rain-hd") != NULL && strstr(line, "--damp-streets") != NULL, "no wet pass: names what makes one: %s", line);
    rt_refl_line(line, 10, RT_REFL_ON, RT_ON, "x");
    CHECK(strlen(line) == 9, "truncated, terminated");
}

/* The hybrid: the screen-space hit where it is trusted, the ray's hit for the rest; and the ray's
 * fade with distance and roughness. */
static void test_refl_blend(void) {
    const float s[3] = {1, 0, 0}, r[3] = {0, 0, 1};
    float o[3];
    float a = rt_refl_blend(s, 1.0f, r, 1.0f, o);
    CHECK(near(a, 1, 1e-6f) && near(o[0], 1, 1e-6f) && near(o[2], 0, 1e-6f), "a sure screen hit wins: %f (%f %f %f)", a, o[0], o[1], o[2]);
    a = rt_refl_blend(s, 0.0f, r, 1.0f, o);
    CHECK(near(a, 1, 1e-6f) && near(o[0], 0, 1e-6f) && near(o[2], 1, 1e-6f), "a screen miss takes the ray's: %f", a);
    a = rt_refl_blend(s, 0.0f, r, 0.0f, o);
    CHECK(a == 0 && o[0] == 0 && o[1] == 0 && o[2] == 0, "both miss: nothing");
    a = rt_refl_blend(s, 0.5f, r, 1.0f, o);
    CHECK(near(a, 1, 1e-6f) && near(o[0], 0.5f, 1e-6f) && near(o[2], 0.5f, 1e-6f), "half and half: %f %f", o[0], o[2]);
    a = rt_refl_blend(s, 0.5f, r, 0.5f, o);
    CHECK(near(a, 0.75f, 1e-6f) && near(o[0] * a, 0.5f, 1e-6f) && near(o[2] * a, 0.25f, 1e-6f), "weights: a %f", a);
    /* fade */
    CHECK(near(rt_refl_fade(0, RT_REFL_REACH, 0), 1, 1e-6f), "at the surface: whole");
    CHECK(rt_refl_fade(RT_REFL_REACH, RT_REFL_REACH, 0) == 0, "at the reach: gone");
    CHECK(rt_refl_fade(RT_REFL_REACH * 0.5f, RT_REFL_REACH, 0) > 0.99f, "half the reach on a mirror: whole");
    CHECK(rt_refl_fade(10, RT_REFL_REACH, 0.3f) < rt_refl_fade(10, RT_REFL_REACH, 0.02f), "rougher fades sooner");
    CHECK(rt_refl_fade(20, RT_REFL_REACH, 0.1f) < rt_refl_fade(5, RT_REFL_REACH, 0.1f), "farther fades more");
    /* a hit counts as seen on screen when the screen's depth there is the hit's (within its tolerance) */
    CHECK(rt_refl_seen(10.0f, 10.1f) && !rt_refl_seen(10.0f, 6.0f) && !rt_refl_seen(10.0f, 14.0f), "seen: the same depth only");
    CHECK(rt_refl_seen(40.0f, 41.5f), "farther: a wider tolerance");
}

/* A box of 12 triangles over 8 vertices at offset o (its first index is vertex 0, its last vertex 7). */
static const uint32_t box_idx[36] = {0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7, 0, 1, 5, 0, 5, 4, 2, 3, 7, 2, 7, 6, 1, 2, 6, 1, 6, 5, 0, 3, 7, 0, 7, 4};
static void box(float o[3], float pos[24]) {
    for (int k = 0; k < 8; k++) {
        pos[3 * k] = o[0] + ((k & 1) ^ ((k >> 1) & 1) ? 1.0f : 0.0f);
        pos[3 * k + 1] = o[1] + ((k >> 1) & 1 ? 1.0f : 0.0f);
        pos[3 * k + 2] = o[2] + (k >> 2 ? 1.0f : 0.0f);
    }
}
/* One frame's sighting of the box at o: what the cache says, joining it when asked. */
static int see_box(RtWorldCache *c, float o[3]) {
    float pos[24];
    box(o, pos);
    const uint64_t key = rt_world_key(box_idx, 36);
    const int r = rt_world_seen(c, key, pos, pos + 21, 12);
    if (r == RT_WORLD_JOIN) CHECK(rt_world_join(c, key, pos, pos + 21, pos, 8, box_idx, 36) == 0, "the join fits");
    return r;
}

/* The world structure's cache: a static mesh joins after RT_WORLD_STABLE frames at the same place
 * and stays (not rebuilt every frame); a level change empties it; a mesh fully in view but no
 * longer drawn leaves; the triangle budget refuses what does not fit; rebuilds are spaced. */
static void camera(float m[4][4]);
static void test_world_cache(void) {
    float m[4][4];
    camera(m);   /* at (2, -5, 1.6) looking along +y */
    RtWorldCache c;
    rt_world_init(&c, 1000);
    CHECK(rt_world_level(&c, 7) == 1 && !rt_world_should_build(&c), "the first level: empty, nothing to build");
    CHECK(rt_world_key(box_idx, 36) == rt_world_key(box_idx, 36) && rt_world_key(box_idx, 36) != rt_world_key(box_idx, 33),
          "the key follows the indices");
    float a[3] = {1, 10, 0};
    for (int f = 1; f < RT_WORLD_STABLE; f++) {
        CHECK(see_box(&c, a) == RT_WORLD_WAIT, "frame %d: a candidate waits", f);
        rt_world_end_frame(&c, m);
    }
    CHECK(see_box(&c, a) == RT_WORLD_JOIN, "frame %d: it joins", RT_WORLD_STABLE);
    rt_world_end_frame(&c, m);
    CHECK(c.tris == 12 && c.nv == 8 && c.members == 1, "one member of 12 triangles: %u %u %u", c.tris, c.nv, c.members);
    CHECK(rt_world_should_build(&c), "a new member: build");
    float pos[24];
    uint32_t idx[36];
    CHECK(rt_world_gather(&c, pos, idx) == 12 && idx[35] == 4 && near(pos[0], 1, 1e-6f) && near(pos[1], 10, 1e-6f), "the gathered geometry");
    rt_world_built(&c, 1);
    CHECK(!rt_world_should_build(&c), "built: nothing to do");
    /* drawn again with clip -> world noise: the same member, no rebuild */
    for (int f = 0; f < 3 * RT_WORLD_GONE; f++) {
        float n[3] = {a[0] + 0.01f * (f & 1), a[1] - 0.01f, a[2]};
        CHECK(see_box(&c, n) == RT_WORLD_KNOWN, "frame %d: known (noise)", f);
        rt_world_end_frame(&c, m);
    }
    CHECK(!rt_world_should_build(&c) && c.members == 1, "a static mesh is not rebuilt");
    /* the same mesh elsewhere is another one: it waits, joins, and the rebuild waits RT_WORLD_REBUILD_GAP frames after the last */
    float b[3] = {6, 12, 0};
    rt_world_built(&c, 1);
    int joined_at = -1, build_at = -1;
    for (int f = 0; f < RT_WORLD_STABLE + RT_WORLD_REBUILD_GAP + 2; f++) {
        CHECK(see_box(&c, a) == RT_WORLD_KNOWN, "frame %d: the first box stays known", f);
        if (see_box(&c, b) == RT_WORLD_JOIN) joined_at = f;
        if (build_at < 0 && rt_world_should_build(&c)) build_at = f;
        rt_world_end_frame(&c, m);
    }
    CHECK(joined_at == RT_WORLD_STABLE - 1 && c.members == 2, "the copy joined at %d", joined_at);
    CHECK(build_at == RT_WORLD_REBUILD_GAP, "its rebuild waited for the gap: %d", build_at);
    rt_world_built(&c, 1);
    /* the second box is no longer drawn: fully in view, it leaves after RT_WORLD_GONE frames */
    int gone_at = -1;
    for (int f = 0; f < RT_WORLD_GONE + 2; f++) {
        see_box(&c, a);
        rt_world_end_frame(&c, m);
        if (gone_at < 0 && c.members == 1) gone_at = f;
    }
    CHECK(gone_at == RT_WORLD_GONE - 1 && c.tris == 12, "gone after %d frames in view without a draw", gone_at);
    /* out of view (behind the camera), a member stays however long it is not drawn */
    float behind[3] = {2, -20, 0};
    for (int f = 0; f < RT_WORLD_STABLE; f++) {
        see_box(&c, a);
        see_box(&c, behind);
        rt_world_end_frame(&c, m);
    }
    CHECK(c.members == 2, "the box behind the camera joined");
    for (int f = 0; f < 5 * RT_WORLD_GONE; f++) {
        see_box(&c, a);
        rt_world_end_frame(&c, m);
    }
    CHECK(c.members == 2, "out of view: kept (it still casts into the view)");
    /* a failed build: no more builds on this level, the cache keeps its members */
    rt_world_built(&c, 0);
    float d[3] = {-3, 15, 0};
    for (int f = 0; f < RT_WORLD_STABLE + RT_WORLD_REBUILD_GAP; f++) {
        see_box(&c, d);
        rt_world_end_frame(&c, m);
    }
    CHECK(c.failed && !rt_world_should_build(&c), "after a failed build: no retry on this level");
    /* a level change empties it and allows builds again */
    CHECK(rt_world_level(&c, 7) == 0 && c.members == 3, "the same level: kept");
    CHECK(rt_world_level(&c, 8) == 1 && c.members == 0 && c.tris == 0 && !c.failed, "a new level: emptied");
    CHECK(see_box(&c, a) == RT_WORLD_WAIT, "a former member waits again");
    rt_world_free(&c);
    /* the budget: a mesh past the triangle cap is refused and counted */
    rt_world_init(&c, 20);
    rt_world_level(&c, 1);
    for (int f = 0; f < RT_WORLD_STABLE; f++) {
        see_box(&c, a);
        rt_world_end_frame(&c, m);
    }
    float pos2[24];
    box(b, pos2);
    const uint64_t key = rt_world_key(box_idx, 36);
    int r = RT_WORLD_WAIT;
    for (int f = 0; f < RT_WORLD_STABLE && r == RT_WORLD_WAIT; f++) {
        r = rt_world_seen(&c, key, pos2, pos2 + 21, 12);
        rt_world_end_frame(&c, m);
    }
    CHECK(r == RT_WORLD_FULL && c.members == 1 && c.refused == 1, "over the budget: refused (%d, %u members)", r, c.members);
    CHECK(rt_world_join(&c, key, pos2, pos2 + 21, pos2, 8, box_idx, 36) < 0 && c.members == 1, "a join past the budget is refused");
    rt_world_free(&c);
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
    test_world_options();
    test_world_gate();
    test_world_cache();
    test_refl_options();
    test_refl_gate();
    test_refl_decide();
    test_refl_blend();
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
