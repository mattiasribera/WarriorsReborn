/* Game-independent --skyline-3d test: option parsing; the city mesh (src/skyline3d.h: deterministic,
 * bounded, rings at increasing distance, landmarks and the bridge); the lit-window rule; the
 * placement read from a backdrop (sky_city_anchor) and the frame's parameters (sky_city_build: the
 * clip matrix, its own depth range, parallax that shrinks with distance, scales, colours, rain). */
#include "../src/sky.h"
#include "../src/skyline3d.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(cond, ...) do { if (cond) printf("ok   "); else { printf("FAIL "); failures++; } \
                              printf(__VA_ARGS__); printf("\n"); } while (0)

static uint32_t argb(uint32_t r, uint32_t g, uint32_t b) { return 0xFF000000u | r << 16 | g << 8 | b; }

static void test_args(void) {
    SkyConfig c = SKY_DEFAULTS;
    CHECK(!c.city, "3D skyline off by default");
    CHECK(sky_arg(&c, "--skyline-3d", NULL) == 1 && c.city == 1 && c.on == 0, "--skyline-3d turns it on (and not --sky-hd)");
    CHECK(sky_arg(&c, "--no-skyline-3d", NULL) == 1 && c.city == 0, "--no-skyline-3d turns it off");
    CHECK(sky_arg(&c, "--sky-hd", NULL) == 1 && c.on == 1 && c.city == 0, "--sky-hd leaves it alone");
    CHECK(sky_arg(&c, "--skyline-3d-x", NULL) == 0, "other options are not ours");
}

static Sky3dVertex *mv, *mv2;
static uint32_t *mi, *mi2;

static void test_mesh(void) {
    Sky3dMeshInfo a, b;
    const int ra = sky3d_generate(SKY3D_SEED, mv, SKY3D_MAX_VERTS, mi, SKY3D_MAX_INDICES, &a);
    const int rb = sky3d_generate(SKY3D_SEED, mv2, SKY3D_MAX_VERTS, mi2, SKY3D_MAX_INDICES, &b);
    CHECK(ra == 0 && rb == 0, "the city fits its buffers");
    CHECK(a.nv == b.nv && a.ni == b.ni && !memcmp(mv, mv2, a.nv * sizeof *mv) && !memcmp(mi, mi2, a.ni * 4), "deterministic: the same seed, the same mesh");
    printf("     city: %u buildings, %u boxes, %u vertices, %u triangles, %u landmarks, %u bridge(s), top %.0f m\n", a.buildings, a.boxes, a.nv, a.ni / 3,
           a.landmarks, a.bridges, a.top);
    CHECK(a.nv <= SKY3D_MAX_VERTS && a.ni <= SKY3D_MAX_INDICES && a.boxes <= SKY3D_MAX_BOXES && a.buildings <= SKY3D_MAX_BUILDINGS, "within the caps");
    CHECK(a.ni / 3 <= 24000 && a.nv * sizeof(Sky3dVertex) <= 1024 * 1024, "cheap: %u triangles, %u KiB of vertices", a.ni / 3,
          (unsigned)(a.nv * sizeof(Sky3dVertex) / 1024));
    CHECK(a.ni % 3 == 0 && a.nv == 20 * a.boxes && a.ni == 30 * a.boxes, "boxes of five quads (no bottom)");
    uint32_t bad = 0;
    for (uint32_t i = 0; i < a.ni; i++) bad += mi[i] >= a.nv;
    CHECK(!bad, "every index is a vertex");
    for (int l = 0; l < SKY3D_LAYERS; l++)
        CHECK(a.layer_buildings[l] >= 30, "layer %d: %u buildings, %.0f-%.0f m from the centre", l, a.layer_buildings[l], a.layer_r_min[l], a.layer_r_max[l]);
    int rings = 1;
    for (int l = 0; l + 1 < SKY3D_LAYERS; l++) rings &= a.layer_r_max[l] < a.layer_r_min[l + 1];
    CHECK(rings, "the rings do not overlap (increasing distance)");
    CHECK(a.layer_r_min[0] >= 0.9f * SKY3D_REF_RADIUS && a.layer_r_max[SKY3D_LAYERS - 1] <= SKY3D_OUTER_RADIUS, "everything between %.0f and %.0f m",
          0.9f * SKY3D_REF_RADIUS, SKY3D_OUTER_RADIUS);
    CHECK(a.landmarks >= 1 && a.bridges == 1, "landmark towers (%u) and one bridge", a.landmarks);
    CHECK(a.top > SKY3D_LANDMARK_MIN && a.top <= SKY3D_LANDMARK_MAX + 80.0f, "the highest point %.0f m (a landmark's beacon)", a.top);
    /* per vertex: layer bits agree with the ring, faces and heights sane, windows only on walls */
    uint32_t wrong_layer = 0, below = 0, beacons = 0, walls = 0, roofs = 0;
    for (uint32_t i = 0; i < a.nv; i++) {
        const Sky3dVertex *v = &mv[i];
        const uint32_t l = SKY3D_LAYER(v->id), f = SKY3D_FACE(v->id);
        const float r = sqrtf(v->x * v->x + v->y * v->y);
        wrong_layer += r < a.layer_r_min[l] - 1 || r > a.layer_r_max[l] + 1;
        below += v->z < -SKY3D_SINK - 0.01f;
        beacons += f == SKY3D_FACE_BEACON;
        walls += f < 4;
        roofs += f == SKY3D_FACE_ROOF;
        if (f < 4 && v->v != v->z) below++;
    }
    CHECK(!wrong_layer && !below, "layer ids match the rings, nothing below the sink, wall v = height");
    CHECK(beacons > 0 && walls > roofs * 3 && roofs > 0, "walls (%u), roofs (%u) and beacons (%u)", walls, roofs, beacons);
    Sky3dMeshInfo c;
    sky3d_generate(SKY3D_SEED + 1, mv2, SKY3D_MAX_VERTS, mi2, SKY3D_MAX_INDICES, &c);
    CHECK(c.nv != a.nv || memcmp(mv, mv2, a.nv * sizeof *mv), "another seed, another city");
    Sky3dMeshInfo d;
    CHECK(sky3d_generate(SKY3D_SEED, mv2, 400, mi2, 600, &d) == -1 && d.nv <= 400 && d.ni <= 600 && d.nv == 20 * d.boxes,
          "small buffers: stops at whole boxes within them");
}

static void test_windows(void) {
    uint32_t lit1 = 0, lit5 = 0, cells = 0, worse = 0, low = 0, any0 = 0, roof = 0;
    for (uint32_t b = 0; b < 200; b++)
        for (uint32_t f = 0; f < 4; f++)
            for (int32_t col = 0; col < 12; col++)
                for (int32_t row = 0; row < 40; row++) {
                    const int a = sky3d_window_lit(b, f, col, row, 1.0f), h = sky3d_window_lit(b, f, col, row, 0.5f);
                    if ((float)row * SKY3D_CELL_V < SKY3D_WINDOW_MIN_V) low += a;
                    else cells++, lit1 += a, lit5 += h;
                    worse += h && !a;
                    any0 += sky3d_window_lit(b, f, col, row, 0.0f);
                    roof += sky3d_window_lit(b, SKY3D_FACE_ROOF, col, row, 1.0f);
                }
    const float s1 = (float)lit1 / (float)cells, s5 = (float)lit5 / (float)cells;
    CHECK(s1 > 0.12f && s1 < 0.4f, "a night city: %.0f %% of the windows lit", 100 * s1);
    CHECK(s5 > 0.35f * s1 && s5 < 0.65f * s1 && !worse, "windows 0.5: about half as many (%.0f %%), each also lit at 1", 100 * s5);
    CHECK(!low && !any0 && !roof, "no lit window at street level, with windows 0, or on a roof");
    float lo = 1, hi = 0;
    for (uint32_t b = 0; b < 500; b++) {
        const float s = sky3d_building_share(b);
        lo = s < lo ? s : lo;
        hi = s > hi ? s : hi;
    }
    CHECK(lo >= 0.08f && hi <= 0.58f && hi - lo > 0.3f, "buildings differ: share %.2f-%.2f", lo, hi);
    CHECK(sky3d_hash(0) == 0 && sky3d_hash(1) == sky3d_hash(1) && sky3d_hash(1) != sky3d_hash(2), "hash as sky_common.glsl");
}

static RVertex vtx(float x, float y, float z) {
    RVertex v;
    memset(&v, 0, sizeof v);
    v.tex[2][0] = x, v.tex[2][1] = y, v.tex[2][2] = z;
    return v;
}

static void test_anchor(void) {
    RVertex v[64];
    for (int i = 0; i < 64; i++) {
        const float a = 6.2831853f * (float)i / 64.0f;
        v[i] = vtx(45 + 300 * cosf(a), -16 + 210 * sinf(a), i & 1 ? 47.0f : -216.0f);
    }
    SkyCityAnchor an;
    CHECK(sky_city_anchor(v, 64, &an) == 1, "anchor from a backdrop");
    CHECK(fabsf(an.centre[0] - 45) < 0.5f && fabsf(an.centre[1] + 16) < 0.5f && an.centre[2] == -216.0f, "centre (%.1f, %.1f) on the ground %.1f",
          an.centre[0], an.centre[1], an.centre[2]);
    CHECK(fabsf(an.radius - 300) < 0.5f && fabsf(an.height - 263) < 0.01f, "radius %.1f (the larger half extent), height %.1f", an.radius, an.height);
    SkyCityAnchor keep = an;
    CHECK(sky_city_anchor(v, 2, &an) == 0 && !memcmp(&an, &keep, sizeof an), "fewer than 3 vertices: none");
    for (int i = 0; i < 64; i++) v[i] = vtx((float)(i % 8), (float)(i / 8), 0);
    CHECK(sky_city_anchor(v, 64, &an) == 0, "a tiny backdrop: none");
}

/* A camera at eye looking along +x (z up), as the title's: right-handed view, projection with
 * P11 = -1, near 39 / far 560 (the skyline draw's). Row vectors. */
static void camera(const float eye[3], float view[16], float proj[16]) {
    const float r[3] = {0, -1, 0}, u[3] = {0, 0, 1}, b[3] = {-1, 0, 0};
    memset(view, 0, 64);
    for (int i = 0; i < 3; i++) {
        view[4 * i + 0] = r[i];
        view[4 * i + 1] = u[i];
        view[4 * i + 2] = b[i];
    }
    view[12] = -(eye[0] * r[0] + eye[1] * r[1] + eye[2] * r[2]);
    view[13] = -(eye[0] * u[0] + eye[1] * u[1] + eye[2] * u[2]);
    view[14] = -(eye[0] * b[0] + eye[1] * b[1] + eye[2] * b[2]);
    view[15] = 1;
    memset(proj, 0, 64);
    proj[0] = 1.397f;
    proj[5] = 1.995f;
    proj[10] = -1.0749f;
    proj[11] = -1;
    proj[14] = -41.919f;
}
static void xform(const float m[16], const float p[3], float o[4]) {
    for (int j = 0; j < 4; j++) o[j] = p[0] * m[j] + p[1] * m[4 + j] + p[2] * m[8 + j] + m[12 + j];
}
static void mul(const float a[16], const float b[16], float o[16]) {
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) {
            float s = 0;
            for (int k = 0; k < 4; k++) s += a[4 * i + k] * b[4 * k + j];
            o[4 * i + j] = s;
        }
}

static void test_build(void) {
    SkyPalette p;
    for (int k = 0; k < SKY_RAMP; k++) p.ramp[k] = argb(10, 10, 20);
    p.ramp[0] = argb(0x4d, 0x60, 0x7e);
    p.silhouette = argb(0x0d, 0x11, 0x10);
    p.stars = 0.35f;
    const SkyCityAnchor an = {{45, -16, -216}, 300, 263};
    const float eye[3] = {45, -16, -210};
    float view[16], proj[16];
    camera(eye, view, proj);
    RSkyline3d s;
    const uint32_t shade = argb(128, 128, 128);
    CHECK(sky_city_build(&an, &p, shade, view, proj, 0, 12.5f, &s) == 1, "3D skyline built");
    const float su = 300.0f / SKY3D_REF_RADIUS;
    CHECK(fabsf(s.scale_u - su) < 1e-4f, "scale across %.3f = radius / %.0f", s.scale_u, SKY3D_REF_RADIUS);
    CHECK(fabsf(s.scale_v - su * SKY_CITY_UP_MAX) < 1e-4f, "a tall backdrop (263 over 300): up %.3f = across x %.1f (clamped)", s.scale_v, SKY_CITY_UP_MAX);
    CHECK(s.facade == argb(0x07, 0x09, 0x08) && s.haze == argb(0x27, 0x30, 0x3f) && s.glow == s.haze, "colours: silhouette and horizon times shade");
    CHECK(fabsf(s.haze_max - SKY_CITY_HAZE_MAX) < 1e-6f && fabsf(s.haze_dist - SKY_CITY_HAZE_DIST * su) < 1e-3f && s.windows == 1 && s.seconds == 12.5f,
          "haze %.2f over %.0f units, all windows, the clock", s.haze_max, s.haze_dist);
    /* the clip matrix = placement x view x proj in x, y, w; its own depth range */
    const float d[3] = {SKY3D_REF_RADIUS, 0, 100};   /* design point straight ahead, layer 0 */
    const float wp[3] = {45 + su * d[0], -16 + su * d[1], -216 + s.scale_v * d[2]};
    float c[4], vp[16], cv[4];
    xform(s.clip, d, c);
    mul(view, proj, vp);
    xform(vp, wp, cv);
    CHECK(fabsf(c[0] - cv[0]) < 1e-2f && fabsf(c[1] - cv[1]) < 1e-2f && fabsf(c[3] - cv[3]) < 1e-2f, "clip x, y, w as the title's camera (%.2f %.2f %.2f)",
          c[0], c[1], c[3]);
    CHECK(fabsf(c[3] - su * SKY3D_REF_RADIUS) < 0.05f, "w = view distance (%.1f)", c[3]);
    const float z1 = c[2] / c[3];
    const float far_d[3] = {SKY3D_OUTER_RADIUS - 50, 0, 100};
    float cf[4];
    xform(s.clip, far_d, cf);
    const float z2 = cf[2] / cf[3];
    CHECK(z1 > 0 && z1 < z2 && z2 < 1, "depth in range and in order: layer 0 %.5f, far ring %.5f", z1, z2);
    const float far = SKY_CITY_FAR_MUL * su * SKY3D_OUTER_RADIUS;
    const float want = far / (far - SKY_CITY_NEAR) * (1 - SKY_CITY_NEAR / c[3]);
    CHECK(fabsf(z1 - want) < 1e-4f, "depth from near %.0f to far %.0f units (%.5f, want %.5f)", SKY_CITY_NEAR, far, z1, want);
    /* parallax: the camera steps 20 units sideways; the near ring shifts on screen, the far one less */
    const float eye2[3] = {45, 4, -210};
    float view2[16];
    RSkyline3d s2;
    camera(eye2, view2, proj);
    sky_city_build(&an, &p, shade, view2, proj, 0, 12.5f, &s2);
    const float nd[3] = {450, 0, 50}, fd[3] = {1800, 0, 50};
    float n1[4], n2[4], f1[4], f2[4];
    xform(s.clip, nd, n1);
    xform(s2.clip, nd, n2);
    xform(s.clip, fd, f1);
    xform(s2.clip, fd, f2);
    const float dn = fabsf(n2[0] / n2[3] - n1[0] / n1[3]), df = fabsf(f2[0] / f2[3] - f1[0] / f1[3]);
    CHECK(dn > 0.05f && df > 0 && dn > 3.5f * df, "parallax: near ring moves %.3f, far ring %.3f (NDC)", dn, df);
    CHECK(fabsf(dn / df - 1800.0f / 450.0f) < 0.3f, "shift ratio %.2f ~ distance ratio 4", dn / df);
    /* flat backdrop: the up scale clamps at the minimum */
    const SkyCityAnchor flat = {{0, 0, 0}, 300, 10};
    sky_city_build(&flat, &p, shade, view, proj, 0, 0, &s2);
    CHECK(fabsf(s2.scale_v - s2.scale_u * SKY_CITY_UP_MIN) < 1e-4f, "a low backdrop: up = across x %.1f", SKY_CITY_UP_MIN);
    const SkyCityAnchor mid = {{0, 0, 0}, 420, 420 * SKY3D_REF_HEIGHT_RATIO};
    sky_city_build(&mid, &p, shade, view, proj, 0, 0, &s2);
    CHECK(fabsf(s2.scale_u - 1) < 1e-4f && fabsf(s2.scale_v - 1) < 1e-4f, "a backdrop shaped as the design: scale 1, 1");
    /* rain */
    sky_city_build(&an, &p, shade, view, proj, 1, 0, &s2);
    CHECK(fabsf(s2.windows - 0.6f) < 1e-5f && fabsf(s2.haze_max - SKY_CITY_HAZE_RAIN) < 1e-5f, "rain: fewer windows (%.2f), more haze (%.2f)", s2.windows,
          s2.haze_max);
    /* no perspective: nothing */
    RSkyline3d keep = s;
    proj[11] = 0;
    CHECK(sky_city_build(&an, &p, shade, view, proj, 0, 0, &s) == 0 && !memcmp(&s, &keep, sizeof s), "no perspective projection: none");
}

int main(void) {
    mv = malloc(SKY3D_MAX_VERTS * sizeof *mv);
    mv2 = malloc(SKY3D_MAX_VERTS * sizeof *mv2);
    mi = malloc(SKY3D_MAX_INDICES * 4);
    mi2 = malloc(SKY3D_MAX_INDICES * 4);
    test_args();
    test_mesh();
    test_windows();
    test_anchor();
    test_build();
    printf(failures ? "%d FAILED\n" : "ALL OK\n", failures);
    return failures ? 1 : 0;
}
