/* Game-independent test of the vertex-program translator (src/renderer/vsh_native.h): a synthetic character-style program (a bone palette read relative to
 * a0.x, every MAC and ILU operation, paired MAC + ILU, swizzles and negation, out-of-range
 * relative reads, every output register) over a two-stream layout with every element type the
 * device fetches (an 18-byte stride: unaligned reads), drawn with four fog modes.
 *
 * World and object programs (T4): a synthetic transform-and-light program without a bone palette
 * over the two vertex layouts world draws use (one stream of floats and a D3DCOLOR; a packed one
 * with NORMPACKED3, NORMSHORT2 and a second SHORT2 stream), and 80 distinct world programs in one
 * frame (past the old 64-pipeline cap).
 *
 *  1. The module: built, eligibility and keys; spirv-val accepts it when the tool is installed.
 *  2. On the device (exit 77 without one): the same draws through the interpreter
 *     (shaders/vsh_skin.comp) and through the translated pipeline, compared bit for bit, and the
 *     native path's counters (renderer_vsh_native_stats). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "../src/gpu_skin.h"
#include "../src/renderer.h"
#include "../src/renderer/vsh_native.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static VshSrc S(int mux, int reg, int neg, const char *sw) {
    VshSrc s;
    memset(&s, 0, sizeof s);
    s.mux = (uint8_t)mux;
    s.reg = (uint8_t)reg;
    s.neg = (uint8_t)neg;
    for (int k = 0; k < 4; k++) s.swz[k] = (uint8_t)(sw[k] == 'x' ? 0 : sw[k] == 'y' ? 1 : sw[k] == 'z' ? 2 : 3);
    return s;
}
#define T(r) S(1, r, 0, "xyzw")
#define NONE S(0, 0, 0, "xyzw")
/* One instruction: MAC mac (writes r<out_r> by mac_mask), ILU ilu (writes ilu_mask: r1 when paired,
 * else r<out_r>), operands a b c reading v<vreg> / c[creg (+ a0.x when rel)], output register o_addr
 * (-1: none) by o_mask from the MAC or (o_ilu) the ILU. */
static void add(VshProgram *p, int mac, int ilu, int mac_mask, int ilu_mask, int out_r, int vreg, int creg, int rel, VshSrc a, VshSrc b,
                VshSrc c, int o_addr, int o_mask, int o_ilu) {
    VshIns *x = &p->ins[p->n++];
    memset(x, 0, sizeof *x);
    x->mac = (uint8_t)mac, x->ilu = (uint8_t)ilu, x->mac_mask = (uint8_t)mac_mask, x->ilu_mask = (uint8_t)ilu_mask, x->out_r = (uint8_t)out_r;
    x->vreg = (uint8_t)vreg, x->creg = (uint16_t)creg, x->a0x = (uint8_t)rel;
    x->a = a, x->b = b, x->c = c;
    if (o_addr >= 0) x->o_reg = 1, x->o_addr = (uint8_t)o_addr, x->o_mask = (uint8_t)o_mask, x->o_ilu = (uint8_t)o_ilu;
}
static void program(VshProgram *p) {
    memset(p, 0, sizeof *p);
    const VshSrc IN = S(2, 0, 0, "xyzw"), C = S(3, 0, 0, "xyzw");
    add(p, 13, 0, 0, 0, 0, 4, 0, 0, S(2, 0, 0, "xxxx"), NONE, NONE, -1, 0, 0);      // arl a0.x, v4.x (the bone)
    add(p, 7, 0, 8, 0, 0, 0, 10, 1, IN, C, NONE, -1, 0, 0);                          // dp4 r0.x, v0, c[a0.x + 10]
    add(p, 7, 0, 4, 0, 0, 0, 11, 1, IN, C, NONE, -1, 0, 0);                          // dp4 r0.y, v0, c[a0.x + 11]
    add(p, 7, 0, 2, 0, 0, 0, 12, 1, IN, C, NONE, -1, 0, 0);                          // dp4 r0.z, v0, c[a0.x + 12]
    add(p, 1, 0, 1, 0, 0, 0, 1, 0, S(3, 0, 0, "xxxx"), NONE, NONE, -1, 0, 0);        // mov r0.w, c1.x
    add(p, 2, 0, 15, 0, 2, 5, 0, 0, T(0), S(2, 0, 0, "xxxx"), NONE, -1, 0, 0);       // mul r2, r0, v5.x
    add(p, 4, 0, 15, 0, 3, 1, 2, 0, IN, C, S(1, 2, 1, "yzwx"), -1, 0, 0);            // mad r3, v1, c2, -r2.yzwx
    add(p, 5, 0, 8, 0, 4, 1, 0, 0, T(3), IN, NONE, -1, 0, 0);                         // dp3 r4.x, r3, v1
    add(p, 6, 0, 4, 0, 4, 0, 3, 0, IN, C, NONE, -1, 0, 0);                            // dph r4.y, v0, c3
    add(p, 8, 0, 15, 0, 5, 0, 0, 0, T(3), T(4), NONE, -1, 0, 0);                      // dst r5, r3, r4
    add(p, 9, 0, 15, 0, 6, 0, 0, 0, T(3), S(1, 5, 1, "xyzw"), NONE, -1, 0, 0);        // min r6, r3, -r5
    add(p, 10, 0, 15, 0, 7, 0, 4, 0, T(3), C, NONE, -1, 0, 0);                        // max r7, r3, c4
    add(p, 11, 0, 15, 0, 8, 0, 0, 0, T(3), S(1, 7, 0, "wzyx"), NONE, -1, 0, 0);       // slt r8, r3, r7.wzyx
    add(p, 12, 0, 15, 0, 9, 2, 0, 0, T(3), IN, NONE, -1, 0, 0);                       // sge r9, r3, v2
    add(p, 4, 0, 0, 0, 0, 0, 1, 0, T(6), S(3, 0, 0, "xxxx"), T(2), 0, 15, 0);        // mad oPos, r6, c1.x, r2
    add(p, 1, 2, 15, 8, 10, 0, 0, 0, T(9), NONE, S(1, 4, 0, "xxxx"), -1, 0, 0);       // mov r10, r9 + rcp r1.x, r4.x
    add(p, 0, 3, 0, 4, 11, 0, 0, 0, NONE, NONE, S(1, 4, 0, "yyyy"), -1, 0, 0);        // rcc r11.y, r4.y
    add(p, 0, 4, 0, 2, 11, 0, 0, 0, NONE, NONE, S(1, 3, 1, "zzzz"), -1, 0, 0);        // rsq r11.z, -r3.z
    add(p, 0, 5, 0, 0, 0, 0, 0, 0, NONE, NONE, S(1, 3, 0, "wwww"), 9, 15, 1);         // exp oT0, r3.w
    add(p, 0, 6, 0, 0, 0, 6, 0, 0, NONE, NONE, S(2, 0, 0, "yyyy"), 10, 12, 1);        // log oT1.xy, v6.y (zero for some vertices)
    add(p, 1, 0, 0, 0, 0, 0, 0, 0, S(1, 11, 0, "xxyz"), NONE, NONE, 10, 3, 0);        // mov oT1.zw, r11.xxyz
    add(p, 0, 7, 0, 0, 0, 0, 0, 0, NONE, NONE, T(3), 11, 15, 1);                      // lit oT2, r3
    add(p, 3, 0, 0, 0, 0, 0, 0, 0, S(1, 1, 0, "xxxx"), NONE, T(4), 12, 12, 0);        // add oT3.xy, r1.x, r4
    add(p, 4, 0, 0, 0, 0, 3, 6, 0, IN, C, S(1, 12, 0, "xyzw"), 3, 15, 0);             // mad oD0, v3, c6, oPos (r12)
    add(p, 4, 0, 15, 0, 8, 0, 1, 0, T(6), S(3, 0, 0, "xxxx"), T(8), -1, 0, 0);        // mad r8, r6, c1.x, r8
    add(p, 7, 0, 0, 0, 0, 7, 0, 0, T(8), IN, NONE, 5, 8, 0);                          // dp4 oFog.x, r8, v7
    add(p, 13, 0, 0, 0, 0, 0, 7, 0, S(3, 0, 0, "xxxx"), NONE, NONE, -1, 0, 0);       // arl a0.x, c7.x (out of the palette)
    add(p, 1, 0, 15, 0, 7, 0, 3, 1, C, NONE, NONE, -1, 0, 0);                         // mov r7, c[a0.x + 3] (out of range: 0)
    add(p, 3, 0, 0, 0, 0, 0, 0, 0, T(7), NONE, S(1, 11, 0, "xxyz"), 12, 3, 0);        // add oT3.zw, r7, r11.xxyz
    add(p, 13, 1, 0, 15, 0, 4, 10, 1, S(2, 0, 0, "yyyy"), NONE, C, -1, 0, 0);         // arl a0.x, v4.y + mov r1, c[a0.x + 10] (sees the new a0)
    add(p, 3, 0, 0, 0, 0, 0, 0, 0, T(1), NONE, T(10), 4, 15, 0);                      // add oD1, r1, r10
    add(p, 4, 0, 0, 0, 0, 8, 1, 0, S(2, 0, 1, "xxxx"), C, S(1, 0, 0, "xyzw"), 6, 15, 0);   // mad oPts, -v8.x, c1, r0 (not in RVertex)
}

/* Stream 0 (40 bytes): float3 position (v0), NORMPACKED3 (v1), float2 (v2), D3DCOLOR (v3), PBYTE4
 * (v6), NORMSHORT2 (v7), float1 (v8). Stream 1 (18 bytes): SHORT3 bone offsets (v4), float3
 * weights (v5). */
static const GeomLayout LAYOUT = {{{0, 0, GEOM_FLOAT3, 0}, {1, 0, GEOM_NORMPACKED3, 12}, {2, 0, GEOM_FLOAT2, 16}, {3, 0, GEOM_D3DCOLOR, 24},
                                   {6, 0, GEOM_PBYTE4, 28}, {7, 0, GEOM_NORMSHORT2, 32}, {8, 0, GEOM_FLOAT1, 36},
                                   {4, 1, GEOM_SHORT3, 0}, {5, 1, GEOM_FLOAT3, 6}},
                                  9, {40, 18, 0, 0}};
#define NV 200
#define S0 40
#define S1 18
static uint32_t rng = 12345;
static uint32_t next_u(void) { return rng = rng * 1664525u + 1013904223u; }
static float next_f(float lo, float hi) { return lo + (hi - lo) * (float)(next_u() >> 8) / 16777216.0f; }

/* A world or object program (no bone palette, as gsk_world_program_eligible accepts): transform
 * by c0-c3, a clamped N.L diffuse term times the vertex colour, texture coordinates passed and
 * transformed, a reciprocal eye depth into oD1 (an ILU on its own) and the depth as fog. variant
 * picks the constant of one instruction (another program each). */
static void world_program(VshProgram *p, int variant) {
    memset(p, 0, sizeof *p);
    const VshSrc IN = S(2, 0, 0, "xyzw"), C = S(3, 0, 0, "xyzw");
    add(p, 7, 0, 0, 0, 0, 0, 0, 0, IN, C, NONE, 0, 8, 0);                              // dp4 oPos.x, v0, c0
    add(p, 7, 0, 0, 0, 0, 0, 1, 0, IN, C, NONE, 0, 4, 0);                              // dp4 oPos.y, v0, c1
    add(p, 7, 0, 0, 0, 0, 0, 2, 0, IN, C, NONE, 0, 2, 0);                              // dp4 oPos.z, v0, c2
    add(p, 7, 0, 0, 0, 0, 0, 3, 0, IN, C, NONE, 0, 1, 0);                              // dp4 oPos.w, v0, c3
    add(p, 5, 0, 8, 0, 0, 2, 4, 0, IN, C, NONE, -1, 0, 0);                             // dp3 r0.x, v2, c4
    add(p, 10, 0, 8, 0, 0, 0, 5, 0, T(0), S(3, 0, 0, "xxxx"), NONE, -1, 0, 0);         // max r0.x, r0, c5.x
    add(p, 2, 0, 15, 0, 1, 0, 6, 0, S(1, 0, 0, "xxxx"), C, NONE, -1, 0, 0);            // mul r1, r0.x, c6
    add(p, 3, 0, 15, 0, 1, 0, 7, 0, T(1), NONE, C, -1, 0, 0);                          // add r1, r1, c7
    add(p, 2, 0, 0, 0, 0, 3, 0, 0, T(1), IN, NONE, 3, 15, 0);                          // mul oD0, r1, v3
    add(p, 1, 0, 0, 0, 0, 9, 0, 0, IN, NONE, NONE, 9, 15, 0);                          // mov oT0, v9
    add(p, 6, 0, 0, 0, 0, 0, 20 + variant, 0, IN, C, NONE, 10, 8, 0);                  // dph oT1.x, v0, c[20 + variant]
    add(p, 7, 0, 0, 0, 0, 9, 9, 0, IN, C, NONE, 10, 4, 0);                             // dp4 oT1.y, v9, c9
    add(p, 1, 0, 0, 0, 0, 2, 0, 0, S(2, 0, 1, "xxyz"), NONE, NONE, 10, 3, 0);          // mov oT1.zw, -v2.xxyz
    add(p, 1, 0, 0, 0, 0, 10, 0, 0, IN, NONE, NONE, 11, 15, 0);                        // mov oT2, v10 (fed or not)
    add(p, 7, 0, 8, 0, 2, 0, 11, 0, IN, C, NONE, -1, 0, 0);                            // dp4 r2.x, v0, c11
    add(p, 0, 2, 0, 8, 3, 0, 0, 0, NONE, NONE, S(1, 2, 0, "xxxx"), -1, 0, 0);          // rcp r3.x, r2.x
    add(p, 2, 0, 0, 0, 0, 0, 12, 0, S(1, 3, 0, "xxxx"), C, NONE, 4, 15, 0);            // mul oD1, r3.x, c12
    add(p, 1, 0, 0, 0, 0, 0, 0, 0, S(1, 2, 0, "xxxx"), NONE, NONE, 5, 8, 0);           // mov oFog.x, r2.x
}
/* World layout A (one stream, 36 bytes): float3 position (v0), float3 normal (v2), D3DCOLOR (v3),
 * float2 texture coordinates (v9). Layout B (packed): stream 0 (24 bytes) float3 position (v0),
 * NORMPACKED3 (v2), NORMSHORT2 (v9), D3DCOLOR (v3); stream 1 (4 bytes) SHORT2 (v10). */
static const GeomLayout WORLD_A = {{{0, 0, GEOM_FLOAT3, 0}, {2, 0, GEOM_FLOAT3, 12}, {3, 0, GEOM_D3DCOLOR, 24}, {9, 0, GEOM_FLOAT2, 28}},
                                   4, {36, 0, 0, 0}};
static const GeomLayout WORLD_B = {{{0, 0, GEOM_FLOAT3, 0}, {2, 0, GEOM_NORMPACKED3, 12}, {9, 0, GEOM_NORMSHORT2, 16}, {3, 0, GEOM_D3DCOLOR, 20},
                                    {10, 1, GEOM_SHORT2, 0}},
                                   5, {24, 4, 0, 0}};
/* Inputs of a world layout: floats in range for the float elements, random bits for the rest. */
static void world_inputs(const GeomLayout *l, uint8_t *data, float consts[VSH_NCONST][4]) {
    for (int c = 0; c < VSH_NCONST; c++)
        for (int k = 0; k < 4; k++) consts[c][k] = next_f(-2, 2);
    consts[5][0] = 0.0f;
    uint32_t base = 0;
    for (int st = 0; st < 2; st++) {
        for (int v = 0; v < NV; v++)
            for (int k = 0; k < l->n; k++) {
                const GeomElement *e = &l->e[k];
                if (e->stream != st) continue;
                uint8_t *a = data + base + v * l->size[st] + e->offset;
                const int bytes = geom_type_size(e->type);
                for (int b = 0; b < bytes; b += 4) {
                    uint32_t u = next_u();
                    if ((e->type & 15u) == 2u) {
                        const float f = next_f(-3, 3);
                        memcpy(&u, &f, 4);
                    }
                    memcpy(a + b, &u, bytes - b < 4 ? (size_t)(bytes - b) : 4);
                }
            }
        base += NV * l->size[st];
    }
}

static void inputs(uint8_t *data, float consts[VSH_NCONST][4]) {
    for (int c = 0; c < VSH_NCONST; c++)
        for (int k = 0; k < 4; k++) consts[c][k] = next_f(-2, 2);
    consts[7][0] = 500.5f;   // the second arl: past the 192 registers
    consts[1][0] = 1.0f;
    for (int v = 0; v < NV; v++) {
        uint8_t *a = data + v * S0, *b = data + NV * S0 + v * S1;
        float f[3] = {next_f(-3, 3), next_f(-3, 3), next_f(-3, 3)};
        if (v == 0) f[0] = f[1] = f[2] = 0;
        memcpy(a, f, 12);
        uint32_t u = next_u();
        memcpy(a + 12, &u, 4);
        float t[2] = {next_f(-1, 2), next_f(-1, 2)};
        memcpy(a + 16, t, 8);
        u = next_u();
        memcpy(a + 24, &u, 4);
        u = next_u();
        if (v % 7 == 0) u &= 0xFFFF00FFu;   // v6.y = 0: log of zero
        memcpy(a + 28, &u, 4);
        u = next_u();
        memcpy(a + 32, &u, 4);
        float one = v % 11 == 0 ? 0.0f : next_f(-4, 4);
        memcpy(a + 36, &one, 4);
        const int16_t bone[3] = {(int16_t)(3 * (v % 9)), (int16_t)(3 * (v % 5) + (v % 13 == 0 ? 400 : 0)), (int16_t)-(v % 3)};
        memcpy(b, bone, 6);
        float w[3] = {next_f(0, 1), next_f(0, 1), next_f(-1, 1)};
        memcpy(b + 6, w, 12);
    }
}

static int spirv_val(const uint32_t *w, size_t n) {
    if (system("command -v spirv-val > /dev/null 2>&1") != 0) return -1;
    char dir[] = "/tmp/vsh_native_test.XXXXXX";
    if (!mkdtemp(dir)) return -1;
    char path[64], cmd[160];
    snprintf(path, sizeof path, "%s/m.spv", dir);
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    fwrite(w, 4, n, f);
    fclose(f);
    snprintf(cmd, sizeof cmd, "spirv-val --target-env vulkan1.0 %s", path);
    const int r = system(cmd);
    remove(path);
    rmdir(dir);
    return r == 0;
}

static void test_module(void) {
    VshProgram p;
    program(&p);
    GskJob j;
    memset(&j, 0, sizeof j);
    gsk_job_layout(&j, &LAYOUT);
    CHECK(gsk_program_supported(&p), "the test program is one the interpreter runs");
    CHECK(vsh_native_eligible(&p), "a program with a bone palette is translated");
    uint32_t *w = NULL;
    const size_t n = vsh_native_build(&p, j.el, j.nel, &w);
    CHECK(n > 5 && w && w[0] == 0x07230203u, "the module is built (%zu words)", n);
    const int val = n ? spirv_val(w, n) : 0;
    if (val < 0) printf("skip spirv-val: not installed\n");
    else CHECK(val == 1, "spirv-val accepts the module");
    free(w);

    VshProgram world;   // no bone palette: a world or object program, translated too (T4)
    const GeomLayout *wl[2] = {&WORLD_A, &WORLD_B};
    for (int l = 0; l < 2; l++) {
        world_program(&world, 0);
        GskJob wj;
        memset(&wj, 0, sizeof wj);
        gsk_job_layout(&wj, wl[l]);
        CHECK(gsk_world_program_eligible(&world, wl[l], NULL, 0), "the world program is one the device runs (layout %d)", l);
        CHECK(vsh_native_eligible(&world), "a world program (no bone palette) is translated (layout %d)", l);
        const size_t wn = vsh_native_build(&world, wj.el, wj.nel, &w);
        CHECK(wn > 5 && w, "the world module is built (layout %d: %zu words)", l, wn);
        const int wval = wn ? spirv_val(w, wn) : 0;
        if (wval >= 0) CHECK(wval == 1, "spirv-val accepts the world module (layout %d)", l);
        free(w);
    }
    VshProgram bad = p;
    bad.ins[3].mac = 14;
    CHECK(vsh_native_build(&bad, j.el, j.nel, &w) == 0 && !w, "an unknown MAC operation is not translated");
    bad = p;
    bad.n = 0;
    CHECK(vsh_native_build(&bad, j.el, j.nel, &w) == 0, "an empty program is not translated");
    uint32_t el[16];
    memcpy(el, j.el, sizeof el);
    el[0] = (el[0] & ~0xF0u) | 4u << 4;
    CHECK(vsh_native_build(&p, el, j.nel, &w) == 0, "a stream past 3 is not translated");

    static uint32_t words[VSH_MAX_INSTRUCTIONS][4];
    gsk_pack_program(&p, words);
    const uint64_t k1 = vsh_native_key((const uint32_t (*)[4])words, p.n, j.el, j.nel);
    el[0] = j.el[0] + (4u << 16);
    CHECK(k1 != vsh_native_key((const uint32_t (*)[4])words, p.n, el, j.nel), "another layout is another pipeline");
    words[2][1] ^= 1u << 8;
    CHECK(k1 != vsh_native_key((const uint32_t (*)[4])words, p.n, j.el, j.nel), "another program is another pipeline");
}

/* One frame with the translator on or off: the device's output vertices into out. which: 0 the
 * character program over LAYOUT, 1 the world program over WORLD_A, 2 over WORLD_B. nprog 1: four
 * draws of the program (fog off, exp, exp2, linear); else nprog draws of nprog distinct world
 * programs (variant d, the fog modes in turn). */
#define MAXPROG 80
static int frame_n(int native, int which, int nprog, RVertex *out, uint32_t *draws, uint32_t *verts) {
    static VshProgram p;
    static uint32_t words[MAXPROG][VSH_MAX_INSTRUCTIONS][4];
    const int ndraws = nprog == 1 ? 4 : nprog;
    const GeomLayout *l = which == 0 ? &LAYOUT : which == 1 ? &WORLD_A : &WORLD_B;
    for (int d = 0; d < nprog; d++) {
        if (which == 0) program(&p);
        else world_program(&p, d);
        gsk_pack_program(&p, words[d]);
    }
    static float consts[VSH_NCONST][4];
    static uint8_t data[NV * (S0 + S1)];
    rng = 12345;
    if (which == 0) inputs(data, consts);
    else world_inputs(l, data, consts);
    static uint32_t idx[NV];
    for (uint32_t i = 0; i < NV; i++) idx[i] = i;
    renderer_vsh_native(native);
    renderer_begin(NULL, 0);
    renderer_clear(RENDERER_CLEAR_COLOR | RENDERER_CLEAR_DEPTH, 0, 1.0f);
    const RViewport full = {0, 0, 64, 64, 0, 1};
    static int32_t first[MAXPROG];
    const uint32_t modes[4] = {GSK_FOG_OFF, 1, 2, 3};
    for (int d = 0; d < ndraws; d++) {
        GskJob j;
        memset(&j, 0, sizeof j);
        gsk_job_layout(&j, l);
        j.nins = p.n;
        j.nv = NV;
        j.stride[0] = l->size[0];
        j.stride[1] = l->size[1];
        j.sbase[1] = NV * l->size[0];
        j.fog_mode = modes[d % 4];
        j.fog_start = 0.5f;
        j.fog_end = d % 4 == 3 ? 4.0f : 0.5f;
        j.fog_density = 0.7f;
        for (int k = 0; k < 8; k++) j.tscale[k] = 1.0f + 0.25f * (float)k;
        first[d] = renderer_draw_skinned(&full, RENDERER_DEPTH_TEST, &j, (const uint32_t (*)[4])words[nprog == 1 ? 0 : d], (const float (*)[4])consts,
                                         data, sizeof data, idx, NV - NV % 3, NULL);
        if (first[d] < 0) return -1;
    }
    static uint32_t px[64 * 64];
    if (renderer_end(px, 64 * 4)) return -1;
    const RVertex *v = renderer_debug_vertices();
    if (!v) return -1;
    for (int d = 0; d < ndraws; d++) memcpy(out + d * NV, v + first[d], NV * sizeof(RVertex));
    uint32_t pipes;
    renderer_vsh_native_stats(draws, verts, &pipes);
    return 0;
}
static int frame(int native, int which, RVertex *out, uint32_t *draws, uint32_t *verts) { return frame_n(native, which, 1, out, draws, verts); }

/* The words of n draws that differ between a and b (the first ones printed). */
static uint32_t compare(const char *what, const RVertex *a0, const RVertex *b0, uint32_t ndraws) {
    static const char *const field[23] = {"x", "y", "z", "w", "oD0", "oD1", "t0s", "t0t", "t0r", "t0q", "t1s", "t1t", "t1r", "t1q",
                                          "t2s", "t2t", "t2r", "t2q", "t3s", "t3t", "t3r", "t3q", "fog"};
    uint32_t off = 0, shown = 0;
    for (uint32_t i = 0; i < ndraws * NV; i++) {
        const uint32_t *a = (const uint32_t *)&a0[i], *b = (const uint32_t *)&b0[i];
        for (int k = 0; k < 23; k++)
            if (a[k] != b[k]) {
                off++;
                if (shown++ < 8) {
                    float fa, fb;
                    memcpy(&fa, &a[k], 4);
                    memcpy(&fb, &b[k], 4);
                    printf("  %s: draw %u vertex %u %s: interpreter %08x (%g), native %08x (%g)\n", what, i / NV, i % NV, field[k], a[k], fa, b[k], fb);
                }
            }
    }
    return off;
}

static RVertex interp[4 * NV], interp_world[4 * NV];
static void test_device(void) {
    static RVertex native[4 * NV];
    uint32_t d0 = 9, v0 = 9, d1 = 0, v1 = 0;
    if (frame(0, 0, interp, &d0, &v0) || frame(1, 0, native, &d1, &v1) || frame(1, 0, native, &d1, &v1)) {
        CHECK(0, "device frames: %s", renderer_error());
        return;
    }
    CHECK(d0 == 0 && v0 == 0, "translator off: no native draws (%u draws, %u vertices)", d0, v0);
    CHECK(d1 == 4 && v1 == 4 * NV, "translator on: the four draws run natively (%u draws, %u vertices)", d1, v1);
    uint32_t off = compare("character", interp, native, 4);
    CHECK(off == 0, "native output is the interpreter's bit for bit (%u of %u words differ)", off, 4 * NV * 23);
    // World and object programs (T4): both layouts, natively, word for word.
    for (int which = 1; which <= 2; which++) {
        RVertex *ref = which == 1 ? interp_world : native;
        static RVertex tmp[4 * NV];
        if (which == 2) ref = tmp;
        uint32_t dw = 9, vw = 9, dn = 0, vn = 0;
        if (frame(0, which, ref, &dw, &vw) || frame(1, which, native, &dn, &vn) || frame(1, which, native, &dn, &vn)) {
            CHECK(0, "world device frames: %s", renderer_error());
            return;
        }
        CHECK(dw == 0, "world layout %d, translator off: no native draws (%u)", which, dw);
        CHECK(dn == 4 && vn == 4 * NV, "world layout %d, translator on: the four draws run natively (%u draws, %u vertices)", which, dn, vn);
        off = compare(which == 1 ? "world A" : "world B", ref, native, 4);
        CHECK(off == 0, "world layout %d: native output is the interpreter's bit for bit (%u of %u words differ)", which, off, 4 * NV * 23);
    }
}

/* MAXPROG distinct world programs in one frame (each its own pipeline, past the old cap of 64):
 * every draw native, the interpreter's output word for word. */
static void test_many(void) {
    static RVertex a[MAXPROG * NV], b[MAXPROG * NV];
    uint32_t d0 = 9, v0 = 9, d1 = 0, v1 = 0, pipes = 0;
    if (frame_n(0, 1, MAXPROG, a, &d0, &v0) || frame_n(1, 1, MAXPROG, b, &d1, &v1) || frame_n(1, 1, MAXPROG, b, &d1, &v1)) {
        CHECK(0, "many: device frames: %s", renderer_error());
        return;
    }
    renderer_vsh_native_stats(&d0, &v0, &pipes);
    CHECK(d1 == MAXPROG && v1 == MAXPROG * NV, "many: %d distinct world programs run natively (%u draws, %u pipelines)", MAXPROG, d1, pipes);
    const uint32_t off = compare("many", a, b, MAXPROG);
    CHECK(off == 0, "many: native output is the interpreter's bit for bit (%u words differ)", off);
}

/* pipeline_async (the game's default): the pipeline is built on its own thread; the draws run on the
 * interpreter until it is ready, then natively, with the same output. */
static void test_async(void) {
    renderer_shutdown();
    RendererConfig c = {.samples = 1, .gpu_skin = 1, .pipeline_async = 1};
    renderer_configure(&c);
    if (renderer_init(64, 64) || !renderer_skin_on()) {
        CHECK(0, "async: renderer_init: %s", renderer_error());
        return;
    }
    static RVertex out[4 * NV];
    uint32_t d = 0, v = 0;
    int frames = 0;
    while (frames < 500 && d == 0) {
        if (frame(1, 0, out, &d, &v)) break;
        frames++;
        if (!d) usleep(2000);
    }
    CHECK(d == 4, "async: the draws run natively once the pipeline is built (%u draws after %d frames)", d, frames);
    CHECK(!memcmp(out, interp, sizeof out), "async: native output is the interpreter's bit for bit");
    // A world program likewise, and MAXPROG distinct ones (bounded concurrent builds): all native in time.
    d = 0;
    for (frames = 0; frames < 500 && d == 0; frames++) {
        if (frame(1, 1, out, &d, &v)) break;
        if (!d) usleep(2000);
    }
    CHECK(d == 4, "async: the world draws run natively once the pipeline is built (%u draws after %d frames)", d, frames);
    CHECK(!memcmp(out, interp_world, sizeof out), "async: world native output is the interpreter's bit for bit");
    static RVertex many[MAXPROG * NV];
    d = 0;
    for (frames = 0; frames < 400 && d < MAXPROG; frames++) {
        if (frame_n(1, 1, MAXPROG, many, &d, &v)) break;
        if (d < MAXPROG) usleep(20000);
    }
    CHECK(d == MAXPROG, "async: %d distinct world programs all run natively in time (%u draws after %d frames)", MAXPROG, d, frames);
}

/* Shutdown while a native pipeline is still building: the build thread is joined before the shared
 * pipeline cache is destroyed (run under validation layers or TSan to see the race), and a fresh
 * renderer still produces the interpreter's output natively. */
static void test_async_shutdown(void) {
    static RVertex out[4 * NV];
    uint32_t d = 0, v = 0;
    for (int round = 0; round < 5; round++) {
        renderer_shutdown();
        RendererConfig c = {.samples = 1, .gpu_skin = 1, .pipeline_async = 1};
        renderer_configure(&c);
        if (renderer_init(64, 64) || !renderer_skin_on()) {
            CHECK(0, "async shutdown: renderer_init: %s", renderer_error());
            return;
        }
        frame(1, 0, out, &d, &v); /* starts the build; shut down right away */
    }
    test_async();
}

/* VSH_NATIVE_BENCH=1: the skinning pre-pass's device time (renderer_skin_stats: inputs, programs,
 * copies) for 500 draws of NV vertices, interpreter and translated. */
static void bench(void) {
    VshProgram p;
    program(&p);
    static uint32_t words[VSH_MAX_INSTRUCTIONS][4];
    gsk_pack_program(&p, words);
    static float consts[VSH_NCONST][4];
    static uint8_t data[NV * (S0 + S1)];
    rng = 12345;
    inputs(data, consts);
    static uint32_t idx[NV];
    for (uint32_t i = 0; i < NV; i++) idx[i] = i;
    const RViewport full = {0, 0, 64, 64, 0, 1};
    for (int native = 0; native < 2; native++) {
        renderer_vsh_native(native);
        double sum = 0;
        int n = 0;
        for (int f = 0; f < 40; f++) {
            renderer_begin(NULL, 0);
            for (int d = 0; d < 500; d++) {
                GskJob j;
                memset(&j, 0, sizeof j);
                gsk_job_layout(&j, &LAYOUT);
                j.nins = p.n;
                j.nv = NV;
                j.stride[0] = S0;
                j.stride[1] = S1;
                j.sbase[1] = NV * S0;
                j.fog_mode = GSK_FOG_OFF;
                for (int k = 0; k < 8; k++) j.tscale[k] = 1;
                renderer_draw_skinned(&full, RENDERER_DEPTH_TEST, &j, (const uint32_t (*)[4])words, (const float (*)[4])consts, data, sizeof data, idx,
                                      j.nv - j.nv % 3, NULL);
            }
            static uint32_t px[64 * 64];
            renderer_end(px, 64 * 4);
            float ms;
            uint32_t dr, vt;
            renderer_skin_stats(&ms, &dr, &vt);
            if (f >= 10) sum += ms, n++;
        }
        printf("bench %s: %.3f ms per frame of 500 draws x %d vertices, %u instructions\n", native ? "native" : "interpreter", sum / n, NV, p.n);
    }    // World programs: 400 draws of MAXPROG distinct programs (one pipeline each when native).
    static VshProgram wp;
    static uint32_t ww[MAXPROG][VSH_MAX_INSTRUCTIONS][4];
    for (int d = 0; d < MAXPROG; d++) {
        world_program(&wp, d);
        gsk_pack_program(&wp, ww[d]);
    }
    rng = 12345;
    world_inputs(&WORLD_A, data, consts);
    for (int native = 0; native < 2; native++) {
        renderer_vsh_native(native);
        double sum = 0;
        int n = 0;
        for (int f = 0; f < 40; f++) {
            renderer_begin(NULL, 0);
            for (int d = 0; d < 400; d++) {
                GskJob j;
                memset(&j, 0, sizeof j);
                gsk_job_layout(&j, &WORLD_A);
                j.nins = wp.n;
                j.nv = NV;
                j.stride[0] = WORLD_A.size[0];
                j.fog_mode = GSK_FOG_OFF;
                for (int k = 0; k < 8; k++) j.tscale[k] = 1;
                renderer_draw_skinned(&full, RENDERER_DEPTH_TEST, &j, (const uint32_t (*)[4])ww[d % MAXPROG], (const float (*)[4])consts, data,
                                      sizeof data, idx, j.nv - j.nv % 3, NULL);
            }
            static uint32_t px[64 * 64];
            renderer_end(px, 64 * 4);
            float ms;
            uint32_t dr, vt;
            renderer_skin_stats(&ms, &dr, &vt);
            if (f >= 10) sum += ms, n++;
        }
        printf("bench world %s: %.3f ms per frame of 400 draws x %d vertices over %d programs, %u instructions\n", native ? "native" : "interpreter",
               sum / n, NV, MAXPROG, wp.n);
    }
}

int main(void) {
    test_module();
    RendererConfig c = {.samples = 1, .gpu_skin = 1};
    renderer_configure(&c);
    if (renderer_init(64, 64) || !renderer_skin_on()) {
        printf("skip device: %s\n", renderer_error());
        renderer_shutdown();
        if (fails) printf("%d FAILED\n", fails);
        return fails ? 1 : 77;
    }
    printf("device: %s\n", renderer_device_name());
    test_device();
    test_many();
    test_async();
    test_async_shutdown();
    if (getenv("VSH_NATIVE_BENCH")) bench();
    renderer_shutdown();
    if (fails) {
        printf("%d FAILED\n", fails);
        return 1;
    }
    printf("vsh_native_test: OK\n");
    return 0;
}
