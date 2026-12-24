/* Game-independent --sim60 patch test: a host buffer stands in for guest memory. Checks the
 * option parsing, that the patch set is written only when enabled and only as a whole (one
 * mismatching or malformed entry writes nothing and is reported), that an already patched image
 * is left alone, and that every entry of the title's table applies to a planted copy of its own
 * original bytes, with the key sites (step pairs, world gate, time step) changed as intended. */
#include "../src/hle_sim60.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(cond, ...) do { if (cond) printf("ok   "); else { printf("FAIL "); failures++; } \
                              printf(__VA_ARGS__); printf("\n"); } while (0)

static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static float rdf(const uint8_t *p) { float v; memcpy(&v, p, 4); return v; }

/* Target of a jmp rel32 (e9) at va in the image, 0 when there is none. */
static uint32_t jmp_target(const uint8_t *img, uint32_t va) {
    if (img[va] != 0xe9) return 0;
    return va + 5 + rd32(img + va + 1);
}
static uint32_t call_target(const uint8_t *img, uint32_t va) {
    if (img[va] != 0xe8) return 0;
    return va + 5 + rd32(img + va + 1);
}
/* test byte [0x5825fc],1 at va (the world step counter's low bit). */
static int gates_parity(const uint8_t *img, uint32_t va) {
    return !memcmp(img + va, (const uint8_t[]){0xf6, 0x05, 0xfc, 0x25, 0x58, 0x00, 0x01}, 7);
}

enum { BASE = 0x00100000u, SIZE = 0x1000 };
static uint8_t mem[SIZE], before[SIZE];

/* Guest image stand-in for the title table: VAs up to the end of the image's last page. */
enum { IMG_SIZE = 0x005d5000 };
static uint8_t img[IMG_SIZE];

static const Sim60Patch fakes[] = {
    /* jne rel32 -> 6-byte nop */
    {"gate", BASE + 0x10, 6, {0x0f, 0x85, 0x03, 0x08, 0x00, 0x00}, {0x66, 0x0f, 0x1f, 0x44, 0x00, 0x00}},
    /* mov dword [esp+0x14], 2 -> 1 */
    {"pairs", BASE + 0x40, 8, {0xc7, 0x44, 0x24, 0x14, 0x02, 0x00, 0x00, 0x00}, {0xc7, 0x44, 0x24, 0x14, 0x01, 0x00, 0x00, 0x00}},
    /* movss xmm0, [0x410440] -> [0x410448] */
    {"dt", BASE + 0x80, 8, {0xf3, 0x0f, 0x10, 0x05, 0x40, 0x04, 0x41, 0x00}, {0xf3, 0x0f, 0x10, 0x05, 0x48, 0x04, 0x41, 0x00}},
};
enum { NFAKE = 3 };

static void plant(void) {
    memset(mem, 0xcc, sizeof mem);
    for (int i = 0; i < NFAKE; i++) memcpy(mem + (fakes[i].va - BASE), fakes[i].orig, fakes[i].len);
    memcpy(before, mem, sizeof mem);
}


#if defined(__linux__) && defined(__i386__)
/* Runs the held/tap pad tests of the patched image as the title's binding loop (FUN_0006b460)
 * does: once per pad poll, the held table (FUN_00069440, B -> tackle 0xe) before the tap table
 * (FUN_00069350, B -> grab 0xd). The image is copied to its own addresses (the caves use
 * absolute operands); a pad record is 0x50 bytes at 0x4ac790 with an 8-entry button history at
 * +0x1c and its index at +0x2c; CfgButtonHeldFrames N = [0x458774] = 7. */
#include <sys/mman.h>
#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif
enum { G_LO = 0x10000u, G_HI = 0x4b0000u, PAD0 = 0x4ac790u, PAD_SIZE = 0x50u, HELD_N = 7 };
typedef uint8_t (*PadTest)(uint32_t pad, uint32_t mask);   /* cdecl, result in al */
static uint8_t *G(uint32_t va) { return (uint8_t *)(uintptr_t)va; }
static void pad_poll(uint32_t pad, uint16_t buttons) {
    uint32_t idx = (rd32(G(pad + 0x2c)) + 1) & 7;
    memcpy(G(pad + 0x2c), &idx, 4);
    memcpy(G(pad + 0x1c + 2 * idx), &buttons, 2);
}
static uint16_t pad_entry(uint32_t pad, uint32_t back) { uint16_t v; memcpy(&v, G(pad + 0x1c + 2 * ((rd32(G(pad + 0x2c)) - back) & 7)), 2); return v; }
/* FUN_00069350 as shipped: up now, down one poll ago, and up again within the 8 entries (a down
 * run of at most 6 polls). Used when the image leaves the tap test unpatched. */
static int tap_shipped(uint32_t pad, uint32_t mask) {
    if (pad_entry(pad, 0) & mask || !(pad_entry(pad, 1) & mask)) return 0;
    for (uint32_t k = 2; k < 8; k++) if (!(pad_entry(pad, k) & mask)) return 1;
    return 0;
}
/* Presses of 1..40 polls at 60 Hz: one action per press, as at 30 Hz with presses of the same
 * length in time: the grab (tap) when released before 2N polls, else the tackle (hold) at 2N. */
static void held_tap_presses(const uint8_t *image) {
    void *m = mmap((void *)(uintptr_t)G_LO, G_HI - G_LO, PROT_READ | PROT_WRITE | PROT_EXEC,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (m != (void *)(uintptr_t)G_LO) { CHECK(0, "held/tap: guest range %08x-%08x mappable", G_LO, G_HI); return; }
    memcpy(G(G_LO), image + G_LO, G_HI - G_LO);
    uint32_t n = HELD_N;
    memcpy(G(0x458774), &n, 4);
    G(0x69357)[0] = 0xb0, G(0x69357)[1] = 0x5a, G(0x69357)[2] = 0xc3;   /* stand-in body: mov al,0x5a; ret */
    PadTest held = (PadTest)(uintptr_t)0x69440, tap = (PadTest)(uintptr_t)0x69350;
    int tap_patched = jmp_target(image, 0x69350) != 0;
    const uint32_t pad = PAD0 + PAD_SIZE, b = 0x20;   /* pad 1, B */
    int bad = 0, dead = 0, both = 0;
    for (int len = 1; len <= 40; len++) {
        int holds = 0, taps = 0, hold_at = -1, tap_at = -1;
        for (int p = 0; p < len + 10; p++) {
            pad_poll(pad, p < len ? (uint16_t)b : 0);
            if (held(pad, b) & 1) holds++, hold_at = p;
            if ((tap_patched ? tap(pad, b) : tap_shipped(pad, b)) & 1) taps++, tap_at = p;
        }
        int want_hold = len >= 2 * HELD_N;
        int ok = want_hold ? holds == 1 && hold_at == 2 * HELD_N - 1 && !taps : taps == 1 && tap_at == len && !holds;
        if (!holds && !taps) dead++;
        if (holds && taps) both++;
        if (!ok) { bad++; printf("     press of %2d polls: hold %d (poll %d), tap %d (poll %d)\n", len, holds, hold_at, taps, tap_at); }
    }
    CHECK(!bad && !dead && !both, "held/tap: B presses of 1-40 polls give the tap below %d polls, the hold at %d (%d wrong, %d with neither)",
          2 * HELD_N, 2 * HELD_N, bad, dead);
    /* A button the held table does not count: the tap falls back to the title's own test. */
    pad_poll(pad, 0x40), pad_poll(pad, 0x40), pad_poll(pad, 0);
    CHECK(tap_patched && tap(pad, 0x40) == 0x5a, "tap: a button without a counted run uses the title's 8-entry test");
    munmap(m, G_HI - G_LO);
}

/* Camera shake jitter (FUN_00037330 at 0x37629, the first random draw): run the cave with the step
 * counter [0x5825fc] even and odd. Stand-ins: the draw path at 0x3762e returns ecx (the random
 * generator the replaced mov loads), the offset add at 0x3772c returns xmm1's bits (the offset's w,
 * 1.0 there). */
static uint32_t shake_call(uint32_t step) {
    memcpy(G(0x5825fc), &step, 4);
    uint32_t r;
    __asm__ volatile("xorps %%xmm1, %%xmm1\n\txor %%ecx, %%ecx\n\tcall *%%edi"
                     : "=a"(r) : "D"((uint32_t)0x37629u) : "ecx", "edx", "xmm1", "memory", "cc");
    return r;
}
static void shake_samples(const uint8_t *image) {
    void *m = mmap((void *)(uintptr_t)G_LO, G_HI - G_LO, PROT_READ | PROT_WRITE | PROT_EXEC,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    void *s = mmap((void *)(uintptr_t)0x582000u, 0x1000, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (m != (void *)(uintptr_t)G_LO || s != (void *)(uintptr_t)0x582000u) {
        CHECK(0, "shake: guest ranges mappable");
        if (m != MAP_FAILED) munmap(m, G_HI - G_LO);
        if (s != MAP_FAILED) munmap(s, 0x1000);
        return;
    }
    memcpy(G(G_LO), image + G_LO, G_HI - G_LO);
    memcpy(G(0x3762e), (const uint8_t[]){0x89, 0xc8, 0xc3}, 3);               /* mov eax,ecx; ret */
    memcpy(G(0x3772c), (const uint8_t[]){0x66, 0x0f, 0x7e, 0xc8, 0xc3}, 5);   /* movd eax,xmm1; ret */
    const float one = 1.0f;
    memcpy(G(0x40ffc8), &one, 4);   /* the title's 1.0 in .rdata */
    int even_ok = 1, odd_ok = 1;
    for (uint32_t step = 0; step < 8; step++) {
        uint32_t r = shake_call(step);
        if (step & 1) odd_ok &= r == 0x3f800000u;
        else even_ok &= r == 0x5a6f18u;
    }
    CHECK(even_ok, "shake: even steps draw a new offset (the generator 0x5a6f18 loaded, on to 0x3762e)");
    CHECK(odd_ok, "shake: odd steps keep the last offset (w = 1.0 in xmm1, on to the offset add at 0x3772c)");
    munmap(s, 0x1000);
    munmap(m, G_HI - G_LO);
}

/* Follow camera smoothing (FUN_0003b450): the caves for the factors computed in code, run at their
 * guest addresses as the patched function reaches them. The wrapper builds the function's frame
 * (esp as at the site), enters the site by jmp and a stand-in at the cave's return address hands
 * the values back and returns to C through the saved esp at 0x582100. */
enum { CAM_SAVED_ESP = 0x582100u };
/* Distance branch: f (the factor pushed for the scale) at [esp+fo], the height factor g at [esp+go]. */
static void cam_mid(uint32_t site, uint32_t f, uint32_t g, uint32_t fo, uint32_t go, uint32_t *rf, uint32_t *rg) {
    uint32_t outf, outg;
    __asm__ volatile("call 1f\n\tjmp 3f\n"
                     "1:\tmovl %%esp, 0x582100\n\tsubl $0x80, %%esp\n"
                     "\tmovl %[f], (%%esp,%[fo])\n\tmovl %[g], (%%esp,%[go])\n\tjmp *%%edi\n"
                     "3:"
                     : "=a"(outg), "=d"(outf)
                     : "D"(site), [f] "r"(f), [g] "r"(g), [fo] "r"(fo), [go] "r"(go)
                     : "ecx", "xmm0", "xmm1", "memory", "cc");
    *rf = outf;
    *rg = outg;
}
/* Far branch: the x87 top of stack holds the factor; the cave stores it at [esp+o], squares it
 * away (sqrt) and loads it into ecx for the push. */
static uint32_t cam_far(uint32_t site, float v) {
    uint32_t r;
    __asm__ volatile("flds %[v]\n\tcall 1f\n\tjmp 3f\n"
                     "1:\tmovl %%esp, 0x582100\n\tsubl $0x80, %%esp\n"
                     "\tjmp *%%edi\n"
                     "3:"
                     : "=c"(r)
                     : "D"(site), [v] "m"(v)
                     : "eax", "edx", "xmm0", "xmm1", "st", "memory", "cc");
    return r;
}
static float bits_f(uint32_t b) { float v; memcpy(&v, &b, 4); return v; }
static uint32_t f_bits(float v) { uint32_t b; memcpy(&b, &v, 4); return b; }
enum { K_ONE_VA = 0x40ffc8 };
/* Follow camera position gain (FUN_0004e2e0, 0x50a44 and 0x50b5f): the patched sites run at their
 * guest addresses; stand-ins at the return points hand xmm0 (A) or xmm1 (B) back to C. */
static uint32_t cam_gain_a(float g) {
    static uint8_t obj[0x400];
    memcpy(obj + 0x374, &g, 4);
    uint32_t r;
    __asm__ volatile("movl %%ebp, 0x582104\n\tmovl %[o], %%ebp\n\tcall 1f\n\tjmp 3f\n"
                     "1:\tmovl %%esp, 0x582100\n\tsubl $0x80, %%esp\n\tjmp *%%edi\n"
                     "3:\tmovl 0x582104, %%ebp"
                     : "=a"(r)
                     : "D"(0x50a44), [o] "r"(obj)
                     : "ecx", "edx", "xmm0", "xmm3", "memory", "cc");
    return r;
}
static uint32_t cam_gain_b(float g) {
    uint32_t r;
    __asm__ volatile("movd %[g], %%xmm1\n\tmovl %%ebp, 0x582104\n\tcall 1f\n\tjmp 3f\n"
                     "1:\tmovl %%esp, 0x582100\n\tsubl $0x80, %%esp\n\tjmp *%%edi\n"
                     "3:\tmovl 0x582104, %%ebp"
                     : "=a"(r)
                     : "D"(0x50b5f), [g] "r"(f_bits(g))
                     : "ecx", "edx", "xmm0", "xmm1", "xmm3", "memory", "cc");
    return r;
}
static void camera_gain_samples(const uint8_t *image) {
    void *m = mmap((void *)(uintptr_t)G_LO, G_HI - G_LO, PROT_READ | PROT_WRITE | PROT_EXEC,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    void *s = mmap((void *)(uintptr_t)0x582000u, 0x1000, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    void *c = mmap((void *)(uintptr_t)0x5d4000u, 0x1000, PROT_READ | PROT_WRITE | PROT_EXEC,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (m != (void *)(uintptr_t)G_LO || s != (void *)(uintptr_t)0x582000u || c != (void *)(uintptr_t)0x5d4000u) {
        CHECK(0, "camera gain: guest ranges mappable");
        if (m != MAP_FAILED) munmap(m, G_HI - G_LO);
        if (s != MAP_FAILED) munmap(s, 0x1000);
        if (c != MAP_FAILED) munmap(c, 0x1000);
        return;
    }
    memcpy(G(G_LO), image + G_LO, G_HI - G_LO);
    memcpy(G(0x5d4000u), image + 0x5d4000u, 0x1000);
    /* movd eax,xmm0 / xmm1; mov esp,[0x582100]; ret at the return points 0x50a4c and 0x50b65 */
    static const uint8_t back_a[] = {0x66, 0x0f, 0x7e, 0xc0, 0x8b, 0x25, 0x00, 0x21, 0x58, 0x00, 0xc3};
    static const uint8_t back_b[] = {0x66, 0x0f, 0x7e, 0xc8, 0x8b, 0x25, 0x00, 0x21, 0x58, 0x00, 0xc3};
    memcpy(G(0x50a4c), back_a, sizeof back_a);
    memcpy(G(0x50b65), back_b, sizeof back_b);
    /* 1.0 as the title holds it (the caves read 0x40ffc8; the image is a planted copy) */
    memcpy(G(K_ONE_VA), (const uint8_t[]){0x00, 0x00, 0x80, 0x3f}, 4);
    static const float in[] = {0.22f, 0.8f, 0.05f, 0.35f, 0.27f, 1.0f, 0.0f, 1.5f};
    static const float want[] = {0.1170f, 0.5528f, 0.0253f, 0.1938f, 0.1456f, 1.0f, 0.0f, 1.0f};
    int a_ok = 1, b_ok = 1;
    for (int i = 0; i < 8; i++) {
        float ra = bits_f(cam_gain_a(in[i])), rb = bits_f(cam_gain_b(in[i]));
        if (getenv("CAMGAIN_DEBUG")) fprintf(stderr, "g %g: A %g B %g (want %g)\n", in[i], ra, rb, want[i]);
        a_ok &= fabsf(ra - want[i]) < 1e-3f && !isnan(ra);
        b_ok &= fabsf(rb - want[i]) < 1e-3f && !isnan(rb);
        /* two 60 Hz updates leave the residual one 30 Hz update did: (1 - g')^2 = 1 - g */
        if (in[i] >= 0.0f && in[i] <= 1.0f) a_ok &= fabsf((1 - ra) * (1 - ra) - (1 - in[i])) < 1e-5f;
    }
    CHECK(a_ok, "camera position gain A (0x50a44): g becomes 1 - sqrt(1 - g), (1 - g')^2 = 1 - g, no NaN above 1");
    CHECK(b_ok, "camera position gain B (0x50b5f, z after max(g, 0.35)): the same conversion, xmm0 reloaded from [esp+0x30]");
    munmap(c, 0x1000);
    munmap(s, 0x1000);
    munmap(m, G_HI - G_LO);
}
static void camera_samples(const uint8_t *image) {
    void *m = mmap((void *)(uintptr_t)G_LO, G_HI - G_LO, PROT_READ | PROT_WRITE | PROT_EXEC,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    void *s = mmap((void *)(uintptr_t)0x582000u, 0x1000, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    void *c = mmap((void *)(uintptr_t)0x5d4000u, 0x1000, PROT_READ | PROT_WRITE | PROT_EXEC,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (m != (void *)(uintptr_t)G_LO || s != (void *)(uintptr_t)0x582000u || c != (void *)(uintptr_t)0x5d4000u) {
        CHECK(0, "camera: guest ranges mappable");
        if (m != MAP_FAILED) munmap(m, G_HI - G_LO);
        if (s != MAP_FAILED) munmap(s, 0x1000);
        if (c != MAP_FAILED) munmap(c, 0x1000);
        return;
    }
    memcpy(G(G_LO), image + G_LO, G_HI - G_LO);
    memcpy(G(0x5d4000u), image + 0x5d4000u, 0x1000);
    /* stand-ins at the return addresses: mov eax,[esp+gslot]; mov esp,[0x582100]; ret (distance)
     * and mov eax,ecx; mov esp,[0x582100]; ret (far) */
    static const uint8_t back[] = {0x8b, 0x25, 0x00, 0x21, 0x58, 0x00, 0xc3};
    memcpy(G(0x3b585), (const uint8_t[]){0x8b, 0x44, 0x24, 0x0c}, 4); memcpy(G(0x3b589), back, 7);
    memcpy(G(0x3b892), (const uint8_t[]){0x8b, 0x44, 0x24, 0x4c}, 4); memcpy(G(0x3b896), back, 7);
    memcpy(G(0x3b646), (const uint8_t[]){0x89, 0xc8}, 2); memcpy(G(0x3b648), back, 7);
    memcpy(G(0x3b94d), (const uint8_t[]){0x89, 0xc8}, 2); memcpy(G(0x3b94f), back, 7);
    static const float in[] = {0.64f, 0.36f, 1.0f, 0.25f, 0.8f, 0.9f, 0.0f, -0.5f, -0.1f};
    static const float want[] = {0.8f, 0.6f, 1.0f, 0.5f, 0.894427f, 0.948683f, 0.0f, 0.0f, 0.0f};
    int mid_ok = 1, far_ok = 1;
    for (int i = 0; i + 1 < 9; i += 2) {
        uint32_t rf, rg;
        cam_mid(0x3b580, f_bits(in[i]), f_bits(in[i + 1]), 0x40, 0x08, &rf, &rg);
        mid_ok &= fabsf(bits_f(rf) - want[i]) < 1e-6f && fabsf(bits_f(rg) - want[i + 1]) < 1e-6f;
        cam_mid(0x3b88d, f_bits(in[i]), f_bits(in[i + 1]), 0x44, 0x48, &rf, &rg);
        mid_ok &= fabsf(bits_f(rf) - want[i]) < 1e-6f && fabsf(bits_f(rg) - want[i + 1]) < 1e-6f;
    }
    for (int i = 0; i < 9; i++) {
        far_ok &= fabsf(bits_f(cam_far(0x3b63e, in[i])) - want[i]) < 1e-6f;
        far_ok &= fabsf(bits_f(cam_far(0x3b945, in[i])) - want[i]) < 1e-6f;
    }
    CHECK(mid_ok, "camera distance caves (both targets): f and g become sqrt, negative values 0 (0.64/0.36 -> 0.8/0.6, 1/0.25 -> 1/0.5)");
    CHECK(far_ok, "camera far caves (both targets): the x87 factor becomes sqrt, negative values 0 (0.49 -> 0.7 as 0.64 -> 0.8)");
    munmap(c, 0x1000);
    munmap(s, 0x1000);
    munmap(m, G_HI - G_LO);
}

/* Pose sample time of the anim sampler FUN_000180e0 (cursor +0x18 seconds x 30 at 0x18104,
 * result in xmm0, continuing at 0x18114) for one cursor, run as the patched image does. A clip
 * header holds the event list (+0x1c + u16 +0x10 + u16 +0x12 + u32 +0x14, u16 count +0x1a,
 * 0x18-byte records {u16 frame, u16 type}); the cursor holds the clip (+4), its time (+0x18), the
 * whole-frame counter (+0x1c) and the event frame base (+0x128). */
static float sample_frame(uint8_t *cursor) {
    float f;
    __asm__ volatile("push %%ebp\n\tmov %%esi, %%ebp\n\tcall *%%edi\n\tpop %%ebp\n\tmovss %%xmm0, %0"
                     : "=m"(f) : "S"(cursor), "D"(0x18104u) : "eax", "ecx", "edx", "xmm0", "memory");
    return f;
}
static float snap_case(uint8_t *cursor, uint8_t *clip, float frame, uint16_t counter, uint16_t base, uint16_t ev_frame,
                       uint16_t ev_type, uint16_t n_events) {
    static uint8_t data[0x100];
    memset(clip, 0, 0x40), memset(cursor, 0, 0x130), memset(data, 0, sizeof data);
    uint32_t keys = (uint32_t)(uintptr_t)data, off = 0x10;   /* events at keys + 0x8 + 0x4 + 0x4 */
    memcpy(clip + 0x1c, &keys, 4);
    clip[0x10] = 0x8, clip[0x12] = 0x4;
    memcpy(clip + 0x14, (const uint32_t[]){4}, 4);
    memcpy(clip + 0x1a, &n_events, 2);
    memcpy(data + off, (const uint16_t[]){3, 0x32}, 4);   /* another event first */
    memcpy(data + off + 0x18, (const uint16_t[]){ev_frame, ev_type}, 4);
    uint32_t c = (uint32_t)(uintptr_t)clip;
    memcpy(cursor + 4, &c, 4);
    float t = frame / 30.0f;
    memcpy(cursor + 0x18, &t, 4);
    memcpy(cursor + 0x1c, &counter, 2);
    memcpy(cursor + 0x128, &base, 2);
    return sample_frame(cursor);
}
/* Climb clips (gen_climb_wall_stand_p2 ...) jump the hips by 1.35-2.55 m between key 0 and key 1
 * and cancel it with an actor offset teleport (event type 0x40 at frame 1) that fires when the
 * whole-frame counter reaches the frame. At 60 Hz the pose was sampled half way across the jump
 * on the tick between the two keys: the snap samples that interval at the counter instead. */
static void anim_snap_samples(const uint8_t *image) {
    static const uint32_t pages[] = {0x18000u, 0x410000u, 0x5d4000u};
    void *m[3];
    for (int i = 0; i < 3; i++) {
        m[i] = mmap((void *)(uintptr_t)pages[i], 0x1000, PROT_READ | PROT_WRITE | PROT_EXEC,
                    MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        if (m[i] != (void *)(uintptr_t)pages[i]) { CHECK(0, "anim snap: guest page %08x mappable", pages[i]); return; }
        memcpy(m[i], image + pages[i], 0x1000);
    }
    memcpy(G(0x410408), (const float[]){30.0f}, 4);
    G(0x18114)[0] = 0xc3;   /* stand-in for the rest of the sampler: return to the test */
    static uint8_t cursor[0x130], clip[0x40];
    /* 2 events: type 0x32 at frame 3, then the given one. */
    float a = snap_case(cursor, clip, 0.5f, 1, 0, 1, 0x40, 2);
    float b = snap_case(cursor, clip, 0.5f, 0, 0, 1, 0x40, 2);
    float c = snap_case(cursor, clip, 1.5f, 2, 0, 1, 0x40, 2);
    float d = snap_case(cursor, clip, 0.5f, 1, 0, 1, 0x33, 2);
    float e = snap_case(cursor, clip, 0.5f, 1, 0, 1, 0x40, 0);
    float f = snap_case(cursor, clip, 0.5f, 1, 5, 6, 0x40, 2);
    float g = snap_case(cursor, clip, 3.5f, 4, 0, 4, 0x40, 2);
    float h = snap_case(cursor, clip, 3.0f, 3, 0, 4, 0x40, 2);
    CHECK(a == 1.0f && b == 0.0f, "anim snap: between key 0 and an offset teleport at frame 1 the pose is sampled at the "
          "counter (fired: %g, not yet: %g)", a, b);
    CHECK(c == 1.5f && h == 3.0f, "anim snap: other intervals and whole frames keep their time (%g, %g)", c, h);
    CHECK(d == 0.5f && e == 0.5f, "anim snap: clips without a 0x40 event keep the 60 Hz time (%g, %g)", d, e);
    CHECK(f == 1.0f && g == 4.0f, "anim snap: the event frame counts from the cursor's base, any frame (%g, %g)", f, g);
    for (int i = 0; i < 3; i++) munmap(m[i], 0x1000);
}

/* Key interval of a half-frame sample (FUN_00018070 rotation, FUN_00015f90 position: cdecl
 * (key record, out, key frame, time x 30), interpolating record -> record + 8 at
 * (time x 30 - frame) / [record + 8]). The track cursors advance with the whole-frame counter,
 * which is rounded (trunc(time x 30 + 0.5), FUN_00015890), so on a 60 Hz tick half way to a key
 * the cursor already sits on that key and the sample extrapolated backwards from it along the
 * next interval (f = -0.5 / dt): a pose that no key holds, far off wherever the motion turns at
 * the key (an impact on the floor). The pair is moved back to the interval the time falls in. */
static void keyseg_call(uint32_t fn, uint32_t args[4]) {
    __asm__ volatile("sub $16, %%esp\n\t"
                     "mov 0(%%esi), %%eax\n\tmov %%eax, 0(%%esp)\n\tmov 4(%%esi), %%eax\n\tmov %%eax, 4(%%esp)\n\t"
                     "mov 8(%%esi), %%eax\n\tmov %%eax, 8(%%esp)\n\tmov 12(%%esi), %%eax\n\tmov %%eax, 12(%%esp)\n\t"
                     "call *%%edi\n\t"
                     "mov 0(%%esp), %%eax\n\tmov %%eax, 0(%%esi)\n\tmov 8(%%esp), %%eax\n\tmov %%eax, 8(%%esi)\n\t"
                     "add $16, %%esp"
                     : : "S"(args), "D"(fn) : "eax", "ecx", "edx", "memory", "cc");
}
/* Scene track cuts (FUN_0026e890, the position half of a scene track's sample: the scene camera,
 * actors and objects): with the key cursor on the frame a 60 Hz tick falls after ("scene key
 * frame"), a tick half way through a cut (a jump the scene makes between two adjacent frames, which
 * a 30 Hz tick never samples between) drew the camera half way along it: a camera position no shot
 * has, for one frame. The cave keeps the interval's first key (fraction 0) when the interval is one
 * frame long, moves more than 0.5 units and more than 4 times as fast as the next interval (or is
 * the last one); everything else is interpolated as before. Track: +0x10 time (s), +0x28 cursor
 * key, +0x2c next key, +0x30 end; keys of 16 bytes: u16 frame, position at +4. */
static float camcut_call(const uint8_t *track, float cur30, float next30) {
    float out;
    uint32_t bits;
    /* the operands are loaded before esp moves (memory operands may be esp-relative) */
    __asm__ volatile("movss %1, %%xmm3\n\tmovss %2, %%xmm2\n\t"
                     "sub $8, %%esp\n\t"
                     "mov $0x5d4b00, %%eax\n\tcall *%%eax\n\t"
                     "mov 0(%%esp), %%eax\n\t"
                     "add $8, %%esp\n\tmov %%eax, %%edi"
                     : "=D"(bits) : "m"(cur30), "m"(next30), "S"(track) : "eax", "ecx", "edx", "xmm1", "xmm2", "xmm3", "xmm4", "memory", "cc");
    memcpy(&out, &bits, 4);
    return out;
}
/* Fraction the cave stores for a time t30 (frames) between keys k and k + 1 of n keys. */
static float camcut_case(const uint16_t *frames, const float *x, int n, int k, float t30) {
    static uint8_t keys[16 * 8], track[0x40];
    memset(keys, 0, sizeof keys), memset(track, 0, sizeof track);
    for (int i = 0; i < n; i++) memcpy(keys + 16 * i, &frames[i], 2), memcpy(keys + 16 * i + 4, &x[i], 4);
    const float t = t30 / 30.0f;
    const uint32_t cur = (uint32_t)(uintptr_t)(keys + 16 * k), next = cur + 16, end = (uint32_t)(uintptr_t)(keys + 16 * n);
    memcpy(track + 0x10, &t, 4), memcpy(track + 0x28, &cur, 4), memcpy(track + 0x2c, &next, 4), memcpy(track + 0x30, &end, 4);
    return camcut_call(track, frames[k] / 30.0f, frames[k + 1] / 30.0f);
}
static void camcut_samples(const uint8_t *image) {
    static const uint32_t pages[] = {0x26e000u, 0x41a000u, 0x41b000u, 0x5d4000u};
    void *m[4];
    for (int i = 0; i < 4; i++) {
        m[i] = mmap((void *)(uintptr_t)pages[i], 0x1000, PROT_READ | PROT_WRITE | PROT_EXEC,
                    MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        if (m[i] != (void *)(uintptr_t)pages[i]) { CHECK(0, "scene cut: guest page %08x mappable", pages[i]); return; }
        memcpy(m[i], image + pages[i], 0x1000);
    }
    const float q = 0.25f, k16 = 16.0f;   /* the title's .rdata constants the cave reads */
    memcpy(G(0x41b1c0), &q, 4), memcpy(G(0x41ac0c), &k16, 4);
    G(0x26ef26)[0] = 0xc3;   /* stand-in for the rest of the sampler: return */
    const uint16_t f1[] = {0, 1, 2, 3}, f2[] = {0, 2, 3};
    const float cut[] = {0, 1.5f, 1.5f, 1.52f}, move[] = {0, 1.0f, 2.0f, 3.0f}, small[] = {0, 0.3f, 0.3f, 0.3f},
                whip[] = {0, 1.84f, 2.83f, 3.8f}, last[] = {0, 0, 7.25f};
    CHECK(camcut_case(f1, cut, 4, 0, 0.5f) == 0.0f && camcut_case(f1, last, 3, 1, 1.5f) == 0.0f,
          "scene cut: half way through a one-frame jump (or the last interval's) the first key is kept");
    CHECK(fabsf(camcut_case(f1, move, 4, 0, 0.5f) - 0.5f) < 1e-4f && fabsf(camcut_case(f1, whip, 4, 0, 0.5f) - 0.5f) < 1e-4f &&
              fabsf(camcut_case(f1, small, 4, 0, 0.5f) - 0.5f) < 1e-4f && fabsf(camcut_case(f2, cut, 3, 0, 1.0f) - 0.5f) < 1e-4f,
          "scene cut: steady or fast moves, small jumps and longer intervals interpolate (%g %g %g %g)",
          camcut_case(f1, move, 4, 0, 0.5f), camcut_case(f1, whip, 4, 0, 0.5f), camcut_case(f1, small, 4, 0, 0.5f),
          camcut_case(f2, cut, 3, 0, 1.0f));
    const float w = camcut_case(f1, cut, 4, 0, 0.0f), a = camcut_case(f1, cut, 4, 1, 1.5f);
    CHECK(fabsf(w) < 1e-4f && fabsf(a - 0.5f) < 1e-4f,
          "scene cut: whole frames and the intervals after the cut are sampled as before (%g %g)", w, a);
    for (int i = 0; i < 4; i++) munmap(m[i], 0x1000);
}
/* -> 1 when the call left the record and frame as expected. */
static int keyseg_case(uint32_t fn, const uint8_t *keys, int key, uint16_t frame, float t30, int want_key, uint16_t want_frame) {
    uint32_t t, args[4] = {(uint32_t)(uintptr_t)(keys + 8 * key), 0, frame, 0};
    memcpy(&t, &t30, 4), args[3] = t;
    keyseg_call(fn, args);
    return args[0] == (uint32_t)(uintptr_t)(keys + 8 * want_key) && (args[2] & 0xffff) == want_frame;
}
static void keyseg_samples(const uint8_t *image) {
    static const uint32_t pages[] = {0x15000u, 0x18000u, 0x5d4000u};
    void *m[3];
    for (int i = 0; i < 3; i++) {
        m[i] = mmap((void *)(uintptr_t)pages[i], 0x1000, PROT_READ | PROT_WRITE | PROT_EXEC,
                    MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        if (m[i] != (void *)(uintptr_t)pages[i]) { CHECK(0, "key interval: guest page %08x mappable", pages[i]); return; }
        memcpy(m[i], image + pages[i], 0x1000);
    }
    /* Stand-ins for the bodies after the prologues (sub esp,0x20 + one load): undo and return. */
    memcpy(G(0x18078), (const uint8_t[]){0x83, 0xc4, 0x20, 0xc3}, 4);
    memcpy(G(0x15f97), (const uint8_t[]){0x83, 0xc4, 0x20, 0xc3}, 4);
    /* One track: keys at frames 0, 1 and 4 (dt bytes 0, 1, 3), then the next track (dt 0). */
    static uint8_t keys[32];
    memset(keys, 0, sizeof keys);
    keys[8] = 1, keys[16] = 3;
    const uint32_t fns[2] = {0x18070u, 0x15f90u};
    const char *names[2] = {"rotation", "position"};
    for (int i = 0; i < 2; i++) {
        uint32_t f = fns[i];
        CHECK(keyseg_case(f, keys, 2, 4, 3.5f, 1, 1) && keyseg_case(f, keys, 1, 1, 0.5f, 0, 0),
              "key interval (%s): a half-frame sample before the cursor's key uses the interval before it", names[i]);
        CHECK(keyseg_case(f, keys, 2, 4, 4.0f, 2, 4) && keyseg_case(f, keys, 2, 4, 4.5f, 2, 4) &&
              keyseg_case(f, keys, 1, 1, 1.0f, 1, 1),
              "key interval (%s): samples at or after the cursor's key keep it", names[i]);
        float nan;
        memcpy(&nan, (const uint32_t[]){0x7fc00000u}, 4);
        CHECK(keyseg_case(f, keys, 0, 0, -0.5f, 0, 0) && keyseg_case(f, keys, 2, 4, nan, 2, 4),
              "key interval (%s): the first key of a track and an unordered time are left alone", names[i]);
    }
    for (int i = 0; i < 3; i++) munmap(m[i], 0x1000);
}

/* Root rotation pairs: a scripted clip's root rotation (the per
 * 1/30 s turn FUN_00164f50 multiplies into the facing, from the pose's bone 0 key) and its pose
 * must move on the same 60 Hz ticks. The pose's half-frame tick k + 0.5 interpolates towards key
 * k + 1, so the turn of that 30 Hz step is split over the half-frame tick and the whole tick after
 * it: the half-frame (odd) step applies the square root of its sample and keeps it per character
 * slot, the whole (even) step applies its own sample times the inverse of that half, so every
 * pair turns exactly as far as the 30 Hz update. (The previous pairing, whole tick then the half
 * tick after it, turned one tick behind the pose: a lying body whose clip re-roots, the root bone
 * jumping while the clip turns the facing back, jumped for two ticks.) */
static void quat_z(float deg, float q[4]) {
    const float h = deg * 3.14159265f / 360.0f;
    q[0] = 0, q[1] = 0, q[2] = sinf(h), q[3] = cosf(h);
}
static float quat_z_deg(const float q[4]) { return 2.0f * atan2f(q[2], q[3]) * 180.0f / 3.14159265f; }
/* Runs the selector with record rec (quaternion at +0x10) for character chr at step count step. */
static void rrsel_call(uint8_t *chr, uint8_t *rec, uint32_t step) {
    memcpy(G(0x5825fc), &step, 4);
    __asm__ volatile("push %%ebp\n\tmov $0x165097, %%eax\n\tcall *%%eax\n\tpop %%ebp"
                     : : "b"(chr), "S"(rec) : "eax", "ecx", "edx", "edi", "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5",
                                               "xmm6", "xmm7", "memory", "cc");
}
static float rrsel_turn(uint8_t *chr, uint32_t step, float deg) {
    static uint8_t rec[0x20];
    float q[4];
    quat_z(deg, q);
    memcpy(rec + 0x10, q, 16);
    rrsel_call(chr, rec, step);
    memcpy(q, rec + 0x10, 16);
    return quat_z_deg(q);
}
static void rrsel_samples(const uint8_t *image) {
    static const uint32_t pages[] = {0x10000u, 0x36000u, 0x40f000u, 0x165000u, 0x582000u, 0x5d4000u};
    void *m[6];
    for (int i = 0; i < 6; i++) {
        m[i] = mmap((void *)(uintptr_t)pages[i], 0x1000, PROT_READ | PROT_WRITE | PROT_EXEC,
                    MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        if (m[i] != (void *)(uintptr_t)pages[i]) { CHECK(0, "root rotation pairs: guest page %08x mappable", pages[i]); return; }
        memcpy(m[i], image + pages[i], 0x1000);
    }
    const float one = 1.0f;
    memcpy(G(0x40ffc8), &one, 4);
    G(0x36970)[0] = 0xc3;                                              /* the angle function: return */
    memcpy(G(0x1650a0), (const uint8_t[]){0x83, 0xc4, 0x04, 0xc3}, 4);  /* add esp,4 (its argument); ret */
    /* The scripted multiply (0x165123, reached with the argument already popped): mark and return. */
    memcpy(G(0x165123), (const uint8_t[]){0xc6, 0x05, 0xf0, 0x4f, 0x5d, 0x00, 0x01, 0xc3}, 8);
    static uint8_t chr[0x300];
    memset(chr, 0, sizeof chr);
    chr[0x7a] = 5;                                    /* slot 5 */
    memset(chr + 0x250, 0, 4);                        /* a scripted clip */
    /* A steady turn: 16 degrees per 30 Hz step, 8 on each tick. */
    const float a = rrsel_turn(chr, 101, 16), b = rrsel_turn(chr, 102, 16);
    CHECK(fabsf(a - 8) < 0.01f && fabsf(b - 8) < 0.01f, "root rotation pairs: a steady 16-degree turn is 8 + 8 (%g %g)", a, b);
    /* A switch inside the pair (a loop or a clip ending): the whole tick completes the 30 Hz step. */
    const float c = rrsel_turn(chr, 103, 32), d = rrsel_turn(chr, 104, 0);
    CHECK(fabsf(c - 16) < 0.01f && fabsf(d + 16) < 0.01f, "root rotation pairs: 32 then 0 in one pair applies 16 then -16 (%g %g)", c, d);
    const float e = rrsel_turn(chr, 105, 0), f = rrsel_turn(chr, 106, 10);
    CHECK(fabsf(e) < 0.01f && fabsf(f - 10) < 0.01f, "root rotation pairs: 0 then 10 applies 0 then 10 (%g %g)", e, f);
    /* A half tick whose sample is still its whole tick's (l80_c1: Cleon's push-up clip refreshes its
     * root sample on whole ticks only), when that sample is a re-root (more than 20 degrees in one
     * 30 Hz step: the facing jumps while the root bone jumps back), reads no turn: the 30 Hz update
     * after the re-root samples the clip that follows. Half of it again turned the body 26.8 degrees
     * out on the half tick and back on the whole tick. */
    const float r0 = rrsel_turn(chr, 139, -2.87f), r1 = rrsel_turn(chr, 140, -53.6f);
    const float r2 = rrsel_turn(chr, 141, -53.6f), r3 = rrsel_turn(chr, 142, 0);
    CHECK(fabsf(r0 + 1.435f) < 0.01f && fabsf(r1 + 52.165f) < 0.01f && fabsf(r2) < 0.01f && fabsf(r3) < 0.01f,
          "root rotation pairs: a re-root repeated on the half tick after it reads no turn (%g %g %g %g)", r0, r1, r2, r3);
    /* A small turn repeated on the half tick keeps the half (smooth turns), and a re-root that is
     * the half tick's own sample (it differs from the whole tick's: l80_c7) is split as before. */
    const float t0 = rrsel_turn(chr, 151, 3), t1 = rrsel_turn(chr, 152, 3), t2 = rrsel_turn(chr, 153, 3);
    CHECK(fabsf(t0 - 1.5f) < 0.01f && fabsf(t1 - 1.5f) < 0.01f && fabsf(t2 - 1.5f) < 0.01f,
          "root rotation pairs: a small turn repeated on the half tick keeps its half (%g %g %g)", t0, t1, t2);
    const float u0 = rrsel_turn(chr, 162, 2), u1 = rrsel_turn(chr, 163, -53.6f), u2 = rrsel_turn(chr, 164, -53.6f);
    CHECK(fabsf(u0 - 2) < 0.01f && fabsf(u1 + 26.8f) < 0.01f && fabsf(u2 + 26.8f) < 0.01f,
          "root rotation pairs: a re-root on the half tick's own sample is split as before (%g %g %g)", u0, u1, u2);
    /* A whole tick without the half tick before it (a new character, a step it skipped) turns fully. */
    const float g = rrsel_turn(chr, 110, 12);
    CHECK(fabsf(g - 12) < 0.01f, "root rotation pairs: a whole tick without its half tick applies its sample (%g)", g);
    /* A small turn (0.07 degrees per 30 Hz step): each half has w == 1.0f, the title's zero-angle
     * test would drop it; a scripted clip goes to the multiply at 0x165123 on both ticks. */
    int multiplied = 0;
    for (int k = 0; k < 2; k++) {
        G(0x5d4ff0)[0] = 0;
        const float s = rrsel_turn(chr, 121 + k, 0.07f);
        multiplied += G(0x5d4ff0)[0] == 1 && fabsf(s - 0.035f) < 0.01f;
    }
    CHECK(multiplied == 2, "small turns: both halves of a 0.07-degree step reach the scripted multiply (%d of 2)", multiplied);
    /* A sample the title itself skips at 30 Hz (w exactly 1.0f: 2 acos(w) == 0, here 0.0001 degrees)
     * is skipped on both ticks of the pair too, through the title's own angle path. */
    int skipped = 0;
    for (int k = 0; k < 2; k++) {
        G(0x5d4ff0)[0] = 0;
        float q[4];
        quat_z(0.0001f, q);
        if (q[3] != 1.0f) break;
        const float s = rrsel_turn(chr, 131 + k, 0.0001f);
        skipped += G(0x5d4ff0)[0] == 0 && fabsf(s - 0.0001f) < 1e-5f;
    }
    CHECK(skipped == 2, "small turns: a sample with w == 1.0f is skipped on both ticks, as at 30 Hz (%d of 2)", skipped);
    /* dt-scaled clips (char+0x250 == -1) are left alone. */
    memset(chr + 0x250, 0xff, 4);
    const float h = rrsel_turn(chr, 111, 20), i = rrsel_turn(chr, 112, 20);
    CHECK(fabsf(h - 20) < 0.01f && fabsf(i - 20) < 0.01f, "root rotation pairs: dt-scaled clips keep their samples (%g %g)", h, i);
    G(0x5d4ff0)[0] = 0;
    rrsel_turn(chr, 113, 0.07f);
    CHECK(G(0x5d4ff0)[0] == 0, "small turns: dt-scaled clips keep the title's angle path (0x1650a0)");
    for (int k = 0; k < 6; k++) munmap(m[k], 0x1000);
}
/* The half-frame root rotation sample (FUN_000180e0 at 0x182ef, FUN_00015a10 on the bone 0 track):
 * the title reads the key at the track's cursor without interpolation. On a half-frame tick the
 * cursor is the key at or before the time (the clip frame rounds with + 0.25), so the tick read the
 * turn its 30 Hz step had already applied; the turn of the step it is part of is the next key's.
 * The cave passes the next key when it lies at or before time x 30 + 0.75 and is not the track's
 * last key (frame = duration x 30, which no 30 Hz update samples). Whole frames are unchanged. */
static uint32_t keyroot_case(const uint8_t *keys, int key, uint16_t frame, float t30) {
    static uint8_t slot[4];
    static uint16_t fr;
    uint32_t p = (uint32_t)(uintptr_t)(keys + 8 * key), got;
    memcpy(slot, &p, 4), fr = frame;
    /* the time is loaded before esp moves (a memory operand may be esp-relative) */
    __asm__ volatile("movss %3, %%xmm2\n\tsub $0x40, %%esp\n\tmovss %%xmm2, 0x14(%%esp)\n\t"
                     "mov $0x5d4dc0, %%eax\n\tcall *%%eax\n\t"
                     "add $0x40, %%esp\n\tmov 0x5d4f00, %%eax"
                     : "=a"(got) : "b"(slot), "S"(&fr), "m"(t30) : "ecx", "edx", "xmm0", "xmm1", "xmm2", "memory", "cc");
    return got - (uint32_t)(uintptr_t)keys;
}
static void keyroot_samples(const uint8_t *image) {
    static const uint32_t pages[] = {0x15000u, 0x18000u, 0x410000u, 0x41b000u, 0x5d4000u};
    void *m[5];
    for (int i = 0; i < 5; i++) {
        m[i] = mmap((void *)(uintptr_t)pages[i], 0x1000, PROT_READ | PROT_WRITE | PROT_EXEC,
                    MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        if (m[i] != (void *)(uintptr_t)pages[i]) { CHECK(0, "root key: guest page %08x mappable", pages[i]); return; }
        memcpy(m[i], image + pages[i], 0x1000);
    }
    const float half = 0.5f, quarter = 0.25f;
    memcpy(G(0x410174), &half, 4);
    memcpy(G(0x41b1c0), &quarter, 4);
    /* Stand-ins: FUN_00015a10 records its this (ecx) at 0x5d4f00 and pops its argument; the rest of
     * the sampler returns. */
    memcpy(G(0x15a10), (const uint8_t[]){0x89, 0x0d, 0x00, 0x4f, 0x5d, 0x00, 0xc2, 0x04, 0x00}, 9);
    G(0x182fe)[0] = 0xc3;
    /* Keys at frames 0, 1, 2, 3 and 7 (dt 0, 1, 1, 1, 4), the last at 8 (dt 1), then the next track. */
    static uint8_t keys[64];
    memset(keys, 0, sizeof keys);
    keys[8] = 1, keys[16] = 1, keys[24] = 1, keys[32] = 4, keys[40] = 1;
    CHECK(keyroot_case(keys, 0, 0, 0.5f) == 8 + 2 && keyroot_case(keys, 1, 1, 1.5f) == 16 + 2,
          "root key: a half-frame tick reads the next key, the turn of its 30 Hz step (%u %u)",
          keyroot_case(keys, 0, 0, 0.5f), keyroot_case(keys, 1, 1, 1.5f));
    /* The clip time adds up 1/60 s steps in float: a half frame can come out just below k + 0.5. */
    CHECK(keyroot_case(keys, 0, 0, 0.49998f) == 8 + 2 && keyroot_case(keys, 1, 1, 1.49997f) == 16 + 2,
          "root key: a half-frame time a little below k + 0.5 still reads the next key (%u %u)",
          keyroot_case(keys, 0, 0, 0.49998f), keyroot_case(keys, 1, 1, 1.49997f));
    CHECK(keyroot_case(keys, 0, 0, 0.0f) == 2 && keyroot_case(keys, 1, 1, 1.0f) == 8 + 2 &&
              keyroot_case(keys, 0, 0, 0.0001f) == 2 && keyroot_case(keys, 1, 1, 0.9999f) == 8 + 2,
          "root key: whole frames read the cursor's key as before");
    CHECK(keyroot_case(keys, 3, 3, 3.5f) == 24 + 2 && keyroot_case(keys, 3, 3, 6.5f) == 32 + 2,
          "root key: a next key further than half a frame waits for its frame (%u %u)",
          keyroot_case(keys, 3, 3, 3.5f), keyroot_case(keys, 3, 3, 6.5f));
    CHECK(keyroot_case(keys, 4, 7, 7.5f) == 32 + 2 && keyroot_case(keys, 5, 8, 8.5f) == 40 + 2,
          "root key: the track's last key, and the cursor on it, are left alone (%u %u)",
          keyroot_case(keys, 4, 7, 7.5f), keyroot_case(keys, 5, 8, 8.5f));
    for (int i = 0; i < 5; i++) munmap(m[i], 0x1000);
}
#endif

int main(void) {
    intptr_t bias = (intptr_t)((uintptr_t)mem - BASE);
    char report[4096];

    /* Options. */
    int enabled = 0;
    CHECK(sim60_parse_arg("--sim60", &enabled) == 1 && enabled == 1, "--sim60 parsed, enables");
    CHECK(sim60_parse_arg("--no-sim60", &enabled) == 1 && enabled == 0, "--no-sim60 parsed, disables");
    CHECK(sim60_parse_arg("--sim6", &enabled) == 0 && enabled == 0, "other options are not sim60 options");

    /* Off (the default): nothing written. */
    plant();
    int n = sim60_apply(fakes, NFAKE, 0, bias, report, sizeof report);
    CHECK(n == 0 && !memcmp(mem, before, sizeof mem), "disabled: nothing written (n=%d)", n);
    CHECK(strstr(report, "[sim60] off") != NULL, "disabled: report says off: %s", report);

    /* On, all match: every patch written. */
    n = sim60_apply(fakes, NFAKE, 1, bias, report, sizeof report);
    CHECK(n == NFAKE, "all match: %d patches applied", n);
    int same = 1;
    for (int i = 0; i < NFAKE; i++) same &= !memcmp(mem + (fakes[i].va - BASE), fakes[i].repl, fakes[i].len);
    CHECK(same, "all match: replacement bytes in place");
    for (int i = 0; i < NFAKE; i++) memcpy(mem + (fakes[i].va - BASE), fakes[i].orig, fakes[i].len);
    CHECK(!memcmp(mem, before, sizeof mem), "all match: no byte outside the patches changed");
    CHECK(strstr(report, "[sim60] applied: gate (00100010), pairs (00100040), dt (00100080); skipped: none") != NULL,
          "all match: report %s", report);

    /* Already patched: the signatures no longer match, nothing is written again. */
    sim60_apply(fakes, NFAKE, 1, bias, report, sizeof report);
    uint8_t patched[SIZE];
    memcpy(patched, mem, sizeof mem);
    n = sim60_apply(fakes, NFAKE, 1, bias, report, sizeof report);
    CHECK(n == 0 && !memcmp(mem, patched, sizeof mem), "re-application: nothing written (n=%d)", n);

    /* One mismatch (last byte of the second site): nothing at all is written, the site is named. */
    plant();
    mem[0x47] = 0x01;
    memcpy(before, mem, sizeof mem);
    n = sim60_apply(fakes, NFAKE, 1, bias, report, sizeof report);
    CHECK(n == 0 && !memcmp(mem, before, sizeof mem), "one mismatch: nothing written (n=%d)", n);
    CHECK(strstr(report, "applied: none") && strstr(report, "skipped: pairs (00100040)") && !strstr(report, "gate ("),
          "one mismatch: report %s", report);

    /* Malformed entries (length 0, length over the maximum) are mismatches. */
    plant();
    Sim60Patch bad[NFAKE + 1];
    memcpy(bad, fakes, sizeof fakes);
    bad[NFAKE] = (Sim60Patch){"empty", BASE + 0x100, 0, {0}, {0}};
    n = sim60_apply(bad, NFAKE + 1, 1, bias, report, sizeof report);
    CHECK(n == 0 && !memcmp(mem, before, sizeof mem) && strstr(report, "empty ("), "zero length: nothing written: %s", report);
    bad[NFAKE] = (Sim60Patch){"long", BASE + 0x100, SIM60_BYTES_MAX + 1, {0}, {0}};
    n = sim60_apply(bad, NFAKE + 1, 1, bias, report, sizeof report);
    CHECK(n == 0 && !memcmp(mem, before, sizeof mem) && strstr(report, "long ("), "over-long: nothing written: %s", report);

    /* A tiny report buffer stays NUL-terminated. */
    char tiny[8];
    plant();
    sim60_apply(fakes, NFAKE, 1, bias, tiny, sizeof tiny);
    CHECK(memchr(tiny, 0, sizeof tiny) != NULL, "small report buffer stays terminated");

    /* The title table: well formed, no overlaps, each entry changes something, all apply to a
     * planted image, and the key sites hold the intended values afterwards. */
    CHECK(sim60_count >= 10, "title table has %d patches", sim60_count);
    int ok = 1, overlap = 0, nochange = 0;
    for (int i = 0; i < sim60_count; i++) {
        const Sim60Patch *p = &sim60_table[i];
        if (!p->len || p->len > SIM60_BYTES_MAX || p->va < 0x10000 || p->va + p->len > IMG_SIZE) { ok = 0; continue; }
        if (!memcmp(p->orig, p->repl, p->len)) nochange++;
        for (int j = 0; j < i; j++) {
            const Sim60Patch *q = &sim60_table[j];
            if (p->va < q->va + q->len && q->va < p->va + p->len) overlap++;
        }
        memcpy(img + p->va, p->orig, p->len);
    }
    CHECK(ok && !overlap && !nochange, "title table well formed (%d overlaps, %d no-ops)", overlap, nochange);
    /* The default path (no --sim60): the full title table, disabled, writes nothing to the image. */
    {
        static uint8_t keep[IMG_SIZE];
        memcpy(keep, img, IMG_SIZE);
        n = sim60_apply(sim60_table, sim60_count, 0, (intptr_t)(uintptr_t)img, report, sizeof report);
        CHECK(n == 0 && !memcmp(keep, img, IMG_SIZE), "title table disabled (no --sim60): the image is untouched (n=%d)", n);
    }
    n = sim60_apply(sim60_table, sim60_count, 1, (intptr_t)(uintptr_t)img, report, sizeof report);
    CHECK(n == sim60_count && strstr(report, "skipped: none"), "title table applies to a planted image (%d): %s", n, report);
    int all = 1;
    for (int i = 0; i < sim60_count; i++) all &= !memcmp(img + sim60_table[i].va, sim60_table[i].repl, sim60_table[i].len);
    CHECK(all, "title table: every replacement in place");
    CHECK(rd32(img + 0x2b24a4) == 1, "step loop runs single steps (count %u)", rd32(img + 0x2b24a4));
    CHECK(!memcmp(img + 0x2b2476, (const uint8_t[]){0x66, 0x0f, 0x1f, 0x44, 0x00, 0x00}, 6) &&
          !memcmp(img + 0x2b2572, (const uint8_t[]){0x66, 0x0f, 0x1f, 0x44, 0x00, 0x00}, 6),
          "step loop threshold is one step (both checks)");
    CHECK(!memcmp(img + 0x16d8e0, (const uint8_t[]){0x66, 0x0f, 0x1f, 0x44, 0x00, 0x00}, 6), "world gate removed");
    CHECK(rdf(img + 0x45cc38) == 1.0f / 60, "initial world time step 1/60 (%g)", rdf(img + 0x45cc38));
    CHECK(rd32(img + 0x15aa44) == 0x410448u && rd32(img + 0x15aa2a) == 0x410448u, "time-scale setters use 1/60");
    CHECK(rd32(img + 0x16e0c3) == 0x410448u, "camera time step floor 1/60");
    CHECK(img[0x1afad3] == 10 && img[0x1aface] == 0x89, "AI think round-robin: counter mod 10");
    CHECK(rd32(img + 0x458860) == 60 && img[0x6c93b] == 60, "menu fixed-step clock: 60 frames per second (data and init)");
    CHECK(rd32(img + 0x458878) == 0xba7f0eu && rd32(img + 0x6c9c9) == 0xba7f0eu, "menu fixed-step clock: 1/60 s in ticks (data and init)");
    CHECK(img[0x16dc37] == 5, "character fade-out: 5 per update");
    CHECK(rdf(img + 0x44c070) == 1.0f / 240, "added constant 1/240 (%g)", rdf(img + 0x44c070));
    /* Button-tap run (HuSetButtonTapControl, FUN_00169d00): the tap interval is counted in world
     * updates, so at 60 Hz it is 2n+1 for the same presses: cap 21, offset 5, range 16.0, and the
     * per-update slow-down fraction 1/30 -> 1/60. */
    CHECK(img[0x16a0a8] == 21, "tap run: idle cap 21 updates (%u)", img[0x16a0a8]);
    CHECK(img[0x16a0c7] == 5, "tap run: interval offset 5 updates (%u)", img[0x16a0c7]);
    CHECK(rd32(img + 0x16a0d0) == 0x41ac0cu, "tap run: interval range uses 16.0 (%08x)", rd32(img + 0x16a0d0));
    CHECK(rd32(img + 0x16a160) == 0x41bb84u, "tap run: slow-down divisor uses 60.0 (%08x)", rd32(img + 0x16a160));
    /* Scene task FUN_002b0270 (cinematics, fixed scenes): reschedules itself every 2 steps (30 Hz);
     * with the world at 60 Hz it runs every step, its per-run counters at half rate. */
    CHECK(img[0x2b0301] == 1, "scene task runs every step (%u)", img[0x2b0301]);
    CHECK(rd32(img + 0x2b032e) == 0x410174u, "scene delay counter: 0.5 per run (%08x)", rd32(img + 0x2b032e));
    CHECK(rd32(img + 0x2abe6e) == 120, "scene skip lock-out: 120 runs (%u)", rd32(img + 0x2abe6e));
    /* Per-update counters that no operand patch can halve run on every second update through code
     * placed in the unused tail of the image-header page (SizeOfHeaders 0xbd4): the 0x4000-state
     * health drain, the struggle meter decay and the workout progress update. */
    CHECK(jmp_target(img, 0x17a754) == 0x10c00 && jmp_target(img, 0x10c10) == 0x17a75b,
          "health drain: jmp to the cave and back (%08x, %08x)", jmp_target(img, 0x17a754), jmp_target(img, 0x10c10));
    CHECK(gates_parity(img, 0x10c00) && !memcmp(img + 0x10c09, (const uint8_t[]){0x66, 0xff, 0x8f, 0x44, 0x01, 0x00, 0x00}, 7),
          "health drain: dec word [edi+0x144] only on even step counts");
    CHECK(jmp_target(img, 0x19d9aa) == 0x10c20 && jmp_target(img, 0x10c32) == 0x19d9b1,
          "struggle decay: jmp to the cave and back (%08x, %08x)", jmp_target(img, 0x19d9aa), jmp_target(img, 0x10c32));
    CHECK(!memcmp(img + 0x10c20, (const uint8_t[]){0x66, 0x8b, 0x0d, 0x28, 0xcb, 0x45, 0x00}, 7) && gates_parity(img, 0x10c27) &&
          img[0x10c2e] == 0x74 && img[0x10c30] == 0x31, "struggle decay: subtracts 0 on odd step counts");
    CHECK(jmp_target(img, 0x17b3f4) == 0x10c40 && jmp_target(img, 0x10c4f) == 0x17b3fa && jmp_target(img, 0x10c5f) == 0x17b481,
          "workout: jmp to the cave, back to the update (%08x) and to the store on odd counts (%08x)",
          jmp_target(img, 0x10c4f), jmp_target(img, 0x10c5f));
    CHECK(gates_parity(img, 0x10c40) && img[0x10c47] == 0x75, "workout: hold and progress step only on even step counts");
    CHECK(rd32(img + 0x45cae4) == 60, "hazard delay: 60 updates (%u)", rd32(img + 0x45cae4));
    CHECK(rd32(img + 0x17001c) == 60, "blood gush: 60 updates (%u)", rd32(img + 0x17001c));

    /* AI brain age: the brain tick FUN_001a8870 runs once per world
     * update and counts [brain+0x28]; goals act when age % N == 0 (mov r32,N; div), so every divisor
     * is doubled: the same periodic decisions per game second. */
    static const struct { uint32_t va; uint8_t op; uint32_t n; } age_div[] = {
        {0x001c0748u, 0xb9, 10},
        {0x001c0ec5u, 0xb9, 15},
        {0x001c0f06u, 0xbf, 45},
        {0x001c101eu, 0xb9, 5},
        {0x001c3da6u, 0xb9, 7},
        {0x001c61e1u, 0xb9, 30},
        {0x001c6cc0u, 0xbe, 300},
        {0x001c70edu, 0xbd, 90},
        {0x001c7559u, 0xb9, 20},
        {0x001c832cu, 0xb9, 30},
        {0x001cb841u, 0xb9, 30},
        {0x001cbac6u, 0xb9, 30},
        {0x001cbd7eu, 0xbf, 30},
        {0x001cda43u, 0xbd, 30},
        {0x001ce235u, 0xb9, 20},
        {0x001d1660u, 0xb9, 30},
        {0x001d1873u, 0xb9, 5},
        {0x001d23cau, 0xb9, 45},
        {0x001d2b97u, 0xb9, 5},
        {0x001d2d16u, 0xb9, 3},
        {0x001d3d52u, 0xb9, 10},
        {0x001d3e7du, 0xbb, 30},
        {0x001d426bu, 0xb9, 30},
        {0x001d5d8eu, 0xbe, 20},
        {0x001d641au, 0xb9, 20},
        {0x001d694eu, 0xbe, 20},
        {0x001dadefu, 0xbe, 40},
        {0x001dd9c1u, 0xb9, 90},
        {0x001ddbd7u, 0xbd, 192},
        {0x001e5ac9u, 0xbe, 45},
        {0x001e6846u, 0xb9, 30},
        {0x001e7332u, 0xb9, 10},
        {0x001e7ce1u, 0xb9, 30},
        {0x001e9cc3u, 0xb9, 60},
        {0x001e9d5cu, 0xb9, 90},
        {0x001eaab5u, 0xbf, 90},
        {0x001eb5bfu, 0xbf, 90},
        {0x001eb668u, 0xb9, 45},
        {0x001eb6aau, 0xb9, 45},
        {0x001f2b39u, 0xbd, 30},
        {0x001f3248u, 0xbf, 15},
        {0x001f4a5eu, 0xb9, 30},
        {0x001f53d1u, 0xb9, 30},
        {0x001f5943u, 0xb9, 30},
        {0x001f596du, 0xbb, 40},
        {0x001f6065u, 0xb9, 6},
        {0x001f659du, 0xb9, 10},
        {0x001f895bu, 0xb9, 30},
        {0x001f8d68u, 0xb9, 30},
        {0x001f8e40u, 0xb9, 15},
        {0x001fb894u, 0xb9, 10},
        {0x001fe701u, 0xbf, 5},
        {0x002062ddu, 0xbf, 5},
        {0x00208dcfu, 0xb9, 30},
        {0x0020938au, 0xb9, 30},
        {0x00209406u, 0xb9, 3},
        {0x0020a3f3u, 0xb9, 30},
        {0x0020bf08u, 0xbf, 30},
        {0x001e5dceu, 0xbe, 30},
        {0x001a888bu, 0xbf, 90},
    };
    int age_ok = 0, age_n = (int)(sizeof age_div / sizeof age_div[0]);
    for (int i = 0; i < age_n; i++)
        age_ok += img[age_div[i].va] == age_div[i].op && rd32(img + age_div[i].va + 1) == 2 * age_div[i].n;
    CHECK(age_ok == age_n, "brain age: %d of %d periodic divisors doubled", age_ok, age_n);
    CHECK(img[0x1a0e28] == 60, "brain age: the age == 30 test is age == 60 (%u)", img[0x1a0e28]);
    /* Goal divisors stored in the goal: FollowAndDefend +0x32 and FollowFormation +0x37 (random
     * ranges) and FollowObject +0x2c (from the caller, two constructors) are stored doubled. */
    CHECK(jmp_target(img, 0x1d5932) == 0x10c80 && call_target(img, 0x10c80) == 0x23e930 &&
          !memcmp(img + 0x10c85, (const uint8_t[]){0x02, 0xc0, 0x88, 0x46, 0x32}, 5) && jmp_target(img, 0x10c8a) == 0x1d593a,
          "FollowAndDefend: random period stored doubled at +0x32");
    CHECK(jmp_target(img, 0x1f0b0b) == 0x10ca0 && call_target(img, 0x10ca0) == 0x23e930 &&
          !memcmp(img + 0x10ca5, (const uint8_t[]){0x02, 0xc0, 0x88, 0x46, 0x37}, 5) && jmp_target(img, 0x10caa) == 0x1f0b13,
          "FollowFormation: random period stored doubled at +0x37");
    CHECK(jmp_target(img, 0x1f096c) == 0x10cc0 &&
          !memcmp(img + 0x10cc0, (const uint8_t[]){0x01, 0xc9, 0x89, 0x48, 0x2c, 0xc2, 0x10, 0x00}, 8),
          "FollowObject (0x1f0930): period stored doubled at +0x2c");
    CHECK(jmp_target(img, 0x1f5bda) == 0x10ce0 &&
          !memcmp(img + 0x10ce0, (const uint8_t[]){0xf3, 0x0f, 0x11, 0x40, 0x28, 0x01, 0xd2, 0x89, 0x50, 0x2c}, 10) &&
          jmp_target(img, 0x10cea) == 0x1f5be2, "FollowObject (0x1f5b70): period stored doubled at +0x2c");
    /* Animation root rotation (FUN_00164f50, char+0x250 != -1): the per-1/30 s rotation of a
     * scripted clip goes through the pair selector before the angle test (the native samples below
     * run it); the copy the half-angle cave once replaced (0x165123) is the title's again. */
    CHECK(jmp_target(img, 0x165097) == 0x5d4ee0 && rd32(img + 0x16509c) == 0x90909090,
          "root rotation: the angle test's argument load jumps to the w == 1 check before the pair selector (%08x)", jmp_target(img, 0x165097));
    CHECK(rd32(img + 0x5d4c40 + 0x18) == 0x5d4200 && rd32(img + 0x5d4c40 + 0x1e) == 0x5825fc && rd32(img + 0x5d4c40 + 0x2e) == 0x10d40 &&
              rdf(img + 0x10d4c) == 1.0f && rdf(img + 0x10d40) == 0.0f,
          "root rotation: per-slot cache 0x5d4200, step count 0x5825fc, identity quaternion at 0x10d40");
    CHECK(jmp_target(img, 0x5d4c40 + 357) == 0x5d4ec0 && call_target(img, 0x5d4ec0) == 0x36970 &&
              jmp_target(img, 0x5d4ece) == 0x1650a0 &&
              !memcmp(img + 0x5d4c40 + 353, (const uint8_t[]){0x8b, 0x56, 0x1c, 0x52}, 4),
          "root rotation: replays the angle test's argument and call (small-turn cave), back to 0x1650a0");
    int facing_copy = 1;
    for (int i = 0; i < sim60_count; i++)
        if (sim60_table[i].va < 0x165141u && sim60_table[i].va + sim60_table[i].len > 0x165123u) facing_copy = 0;
    CHECK(facing_copy, "root rotation: no entry touches the facing copy at 0x165123 (no half-angle cave)");
    CHECK(jmp_target(img, 0x182ef) == 0x5d4dc0 && img[0x182f4] == 0x90 && img[0x182fd] == 0x90 &&
              call_target(img, 0x5d4dc0 + 65) == 0x15a10 && jmp_target(img, 0x5d4dc0 + 70) == 0x182fe,
          "root key: the bone 0 rotation key read goes through the key check and back to 0x182fe");
    /* Turn-rate caps (FUN_00149af0, table 0x45ca90 from CfgSetTurnRates): radians per world
     * update, applied once per update by the human states; the wrapper halves the returned cap,
     * so 60 updates turn as far per second as 30. */
    CHECK(jmp_target(img, 0x149af0) == 0x10d50 && img[0x149af5] == 0x90, "turn cap: entry jumps to the wrapper (%08x)",
          jmp_target(img, 0x149af0));
    CHECK(call_target(img, 0x10d50) == 0x10d5c && !memcmp(img + 0x10d55, (const uint8_t[]){0xd8, 0x0d}, 2) &&
          rd32(img + 0x10d57) == 0x410174 && img[0x10d5b] == 0xc3,
          "turn cap: calls the body, then fmul by 0.5 (0x410174) and returns");
    CHECK(!memcmp(img + 0x10d5c, (const uint8_t[]){0x83, 0xec, 0x08, 0x56, 0x8b, 0xf1}, 6) && jmp_target(img, 0x10d62) == 0x149af6,
          "turn cap: the replaced prologue runs in the wrapper, then the body continues at 0x149af6");
    /* Held-button test (FUN_00069440, CfgButtonHeldFrames): the 8-entry per-poll history cannot
     * hold 2N polls, so a per-pad, per-button poll counter (0x10e00) fires once at 2N. */
    CHECK(jmp_target(img, 0x69440) == 0x10d70 && img[0x69445] == 0x90, "held: entry jumps to the counter (%08x)",
          jmp_target(img, 0x69440));
    CHECK(!memcmp(img + 0x10d70, (const uint8_t[]){0x8b, 0x4c, 0x24, 0x04, 0x53, 0x56, 0x57}, 7) &&
          !memcmp(img + 0x10d81, (const uint8_t[]){0x8d, 0x7c, 0x11, 0x70}, 4) && rd32(img + 0x10dac) == 0x10e00 &&
          rd32(img + 0x10dc2) == 0x10e00 && rd32(img + 0x10dc8) == 0x458774 &&
          !memcmp(img + 0x10dcc, (const uint8_t[]){0x01, 0xd2, 0x39, 0xd0, 0x0f, 0x94, 0xc0}, 7),
          "held: counts polls per pad and button at 0x10e00, fires at 2 x [0x458774]");
    CHECK(img[0x10dea] == 0x80 && rd32(img + 0x10ded) == 0x10e00 &&
          !memcmp(img + 0x10df3, (const uint8_t[]){0xc6, 0x87, 0x00, 0x0e, 0x01, 0x00, 0x00}, 7) && img[0x10dff] == 0xc3,
          "held: a release keeps the run with bit 7 set, the next up poll clears it; returns to the caller");
    /* Tap test (FUN_00069350, B -> grab): on a release, true for a counted run shorter than 2N. */
    CHECK(jmp_target(img, 0x69350) == 0x10f00 && img[0x69355] == 0x90 && img[0x69356] == 0x90,
          "tap: entry jumps to the replacement (%08x)", jmp_target(img, 0x69350));
    CHECK(rd32(img + 0x10f35) == 0x10e00 && rd32(img + 0x10f43) == 0x458774 &&
          !memcmp(img + 0x10f4b, (const uint8_t[]){0x0f, 0x92, 0xc0}, 3) && jmp_target(img, 0x10f5f) == 0x69357 &&
          !memcmp(img + 0x10f58, (const uint8_t[]){0x8b, 0x4c, 0x24, 0x04, 0x8b, 0x41, 0x2c}, 7),
          "tap: run < 2 x [0x458774] from the counter, else the replaced prologue and the title's test at 0x69357");
    /* Weapon hit spheres (FUN_00162370: a held weapon's attack adds spheres along the weapon to
     * the attacker's collision body and sets their lifetime body+0xb0 = N + 1 world updates): the
     * lifetime is stored doubled, so the spheres last as long in time as at 30 Hz. */
    CHECK(jmp_target(img, 0x1623a8) == 0x10f70 && img[0x1623ad] == 0x90 && img[0x1623b2] == 0x90,
          "weapon hit spheres: lifetime store jumps to the cave (%08x)", jmp_target(img, 0x1623a8));
    CHECK(!memcmp(img + 0x10f70, (const uint8_t[]){0x8b, 0x44, 0x24, 0x3c, 0x8d, 0x44, 0x00, 0x02, 0x89, 0x87, 0xb0, 0x00, 0x00, 0x00}, 14) &&
          jmp_target(img, 0x10f7e) == 0x1623b3, "weapon hit spheres: lifetime 2 x (N + 1) updates, back to 0x1623b3");
    /* Stealth walk (state dispatcher 0x1801a1): the walk state is kept while the current speed is
     * at least 0.25 x the walk speed (FUN_0013fa40); the speed ramps up per world update, so the
     * first 60 Hz update (half the 30 Hz step) is below it: the threshold is 0.125 (0x41bfac). */
    CHECK(!memcmp(img + 0x180453, (const uint8_t[]){0xd8, 0x0d}, 2) && rd32(img + 0x180455) == 0x41bfac,
          "stealth walk: speed threshold 0.125 x walk speed (0x41bfac, was 0.25 at 0x41b1c0)");
    /* Hit recovery (human update 0x16b045): a lowered speed multiplier +0x35c (0.65 after a hit)
     * grows x1.002 per world update back to 1. At 60 Hz the factor is sqrt(1.002) (0x5d4ea0), so
     * the recovery takes as long in time as at 30 Hz. */
    CHECK(!memcmp(img + 0x16b045, (const uint8_t[]){0xf3, 0x0f, 0x59, 0x0d}, 4) && rd32(img + 0x16b049) == 0x5d4ea0,
          "hit recovery: mulss xmm1 reads the 60 Hz factor at 0x5d4ea0 (was 1.002 at 0x42e938)");
    CHECK(rd32(img + 0x5d4ea0) == 0x3f8020c0u && rdf(img + 0x5d4ea0) * rdf(img + 0x5d4ea0) > 1.0019f &&
          rdf(img + 0x5d4ea0) * rdf(img + 0x5d4ea0) < 1.0021f,
          "hit recovery: the factor is sqrt(1.002) (%.7f)", rdf(img + 0x5d4ea0));
    /* Small turns of a pair (FUN_00164f50 0x1650a0): the title skips the rotation when 2 acos(w) is
     * exactly 0. A 30 Hz step of ~0.07 degrees split in two halves has w rounding to 1.0f, so both
     * halves were dropped and a scripted character's facing drifted off by whole steps (l84_sw_mercy:
     * 1.1 degrees, 0.24 m by 26 s). After the acos call a scripted clip (char+0x250 != -1) goes
     * straight to its quaternion multiply at 0x165123; free movement keeps the title's path. */
    CHECK(jmp_target(img, 0x5d4c40u + 357u) == 0x5d4ec0u, "root rotation pairs: the tail jumps to the small-turn cave (%08x)",
          jmp_target(img, 0x5d4c40u + 357u));
    CHECK(call_target(img, 0x5d4ec0) == 0x36970 &&
          !memcmp(img + 0x5d4ec5, (const uint8_t[]){0x83, 0xbb, 0x50, 0x02, 0x00, 0x00, 0xff, 0x75, 0x05}, 9) &&
          jmp_target(img, 0x5d4ece) == 0x1650a0 && !memcmp(img + 0x5d4ed3, (const uint8_t[]){0xdd, 0xd8, 0x83, 0xc4, 0x04}, 5) &&
          jmp_target(img, 0x5d4ed8) == 0x165123,
          "small turns: acos, then a scripted clip pops the angle and multiplies at 0x165123, else back to 0x1650a0");
    CHECK(!memcmp(img + 0x5d4ee0, (const uint8_t[]){0x81, 0x7e, 0x1c, 0x00, 0x00, 0x80, 0x3f, 0x0f, 0x85}, 9) &&
              rd32(img + 0x5d4ee9) == 0x5d4f70u - 0x5d4eedu && rd32(img + 0x5d4f14) == 0x5d4f70u - 0x5d4f18u &&
              rd32(img + 0x5d4f0e) == 0x5d4210u && !memcmp(img + 0x5d4f18, (const uint8_t[]){0x8b, 0x56, 0x1c, 0x52}, 4) &&
              call_target(img, 0x5d4f1c) == 0x36970 && jmp_target(img, 0x5d4f21) == 0x1650a0,
          "small turns: w == 1.0f takes the title's path (skipped as at 30 Hz) unless a kept half completes, else the pair selector");
    CHECK(jmp_target(img, 0x5d4f70u + 89u) == 0x5d4c40u, "root rotation pairs: the repeated re-root check goes on to the pair selector (%08x)",
          jmp_target(img, 0x5d4f70u + 89u));

    /* Anim pose sampling (FUN_000180e0): time x 30 at 0x18104 jumps to the snap at 0x5d4a00. */
    CHECK(jmp_target(img, 0x18104) == 0x5d4a00 && img[0x18109] == 0x90 && img[0x18113] == 0x90,
          "anim snap: the sample time load jumps to the snap (%08x)", jmp_target(img, 0x18104));
    CHECK(jmp_target(img, 0x5d4a5e) == 0x18114, "anim snap: back to the sampler at 0x18114");
    /* Key pairs of the sampler (FUN_00018070, FUN_00015f90): entries jump to the interval check. */
    CHECK(jmp_target(img, 0x18070) == 0x5d4ab0 && jmp_target(img, 0x15f90) == 0x5d4ad0 &&
          call_target(img, 0x5d4ab0) == 0x5d4a80 && call_target(img, 0x5d4ad0) == 0x5d4a80 &&
          jmp_target(img, 0x5d4abd) == 0x18078 && jmp_target(img, 0x5d4adc) == 0x15f97,
          "key interval: both key pair functions check the interval, then run their prologue and body");
    /* Scene keyframe players (FUN_0026f1a0 -> FUN_0026e890: the scene camera, scene actors and scene
     * objects such as the props in the cutscene characters' hands): the whole frame that moves the
     * key cursors is round(time x 30) = trunc(time x 30 + 0.5); on a 60 Hz tick half way to a key the
     * cursor sat on that key and the pose was extrapolated backwards. + 0.25 keeps the cursor on the
     * key before (whole frames still round to themselves), so the half-frame sample interpolates.
     * The clip's end frame (0x26f1cd) keeps + 0.5: clips end on the same tick as at 30 Hz. */
    CHECK(!memcmp(img + 0x26f1b4, (const uint8_t[]){0xd8, 0x05}, 2) && rd32(img + 0x26f1b6) == 0x41b1c0,
          "scene keys: the key-cursor frame rounds with + 0.25 (0x41b1c0), was + 0.5 (0x410174)");
    /* The characters' clip players (FUN_00015890, the same code for skeletal clips): the cursor
     * frame rounds the same way, so at 60 Hz a clip ended (and a looping clip restarted) one tick
     * early, a 1/60 s lead per loop over the scene tracks of the props in the hands. */
    CHECK(!memcmp(img + 0x158a4, (const uint8_t[]){0xd8, 0x05}, 2) && rd32(img + 0x158a6) == 0x41b1c0,
          "clip frame: the characters' clip cursor frame rounds with + 0.25 (0x41b1c0), was + 0.5 (0x410174)");
    int end_kept = 1;
    for (int i = 0; i < sim60_count; i++) {
        const Sim60Patch *e = &sim60_table[i];
        if ((e->va <= 0x26f1cfu && e->va + e->len > 0x26f1cdu) || (e->va <= 0x158bfu && e->va + e->len > 0x158bdu)) end_kept = 0;
    }
    CHECK(end_kept, "clip ends: no entry touches the end-frame rounding (0x26f1cd, 0x158bd): clips end on the 30 Hz tick");
    /* Camera shake (FUN_00037330): per second as at 30 Hz. Two 60 Hz rises leave 0.35 of the gap
     * (one 30 Hz rise, x0.65), two fades x0.6, and the timer drops by the (halved) camera rate x min(dt x 60, 1) = 1. */
    {
        float rise = rdf(img + 0x10f94), fade = rdf(img + 0x10f90);
        CHECK(!memcmp(img + 0x373e4, (const uint8_t[]){0xf3, 0x0f, 0x59, 0x05}, 4) && rd32(img + 0x373e8) == 0x10f94 &&
                  fabsf((1.0f - rise) * (1.0f - rise) - 0.35f) < 1e-6f,
              "shake rise: mulss reads 0x10f94 = %.7f, (1 - c)^2 = %.7f (30 Hz: 0.35 of the gap left)", rise,
              (1.0f - rise) * (1.0f - rise));
        CHECK(!memcmp(img + 0x37413, (const uint8_t[]){0xf3, 0x0f, 0x59, 0x05}, 4) && rd32(img + 0x37417) == 0x10f90 &&
                  fabsf(fade * fade - 0.6f) < 1e-6f,
              "shake fade: mulss reads 0x10f90 = %.7f, c^2 = %.7f (30 Hz: x0.6)", fade, fade * fade);
        CHECK(!memcmp(img + 0x374ff, (const uint8_t[]){0xf3, 0x0f, 0x59, 0x05}, 4) && rd32(img + 0x37503) == 0x41bb84,
              "shake timer: dt x 60 (the title's 60.0 at 0x41bb84, was 54 at 0x41b814); the cap load at 0x37507 is not in the table");
        {
            int cap_untouched = 1;
            for (int i = 0; i < sim60_count; i++)
                if (sim60_table[i].va <= 0x3750bu && sim60_table[i].va + sim60_table[i].len > 0x37507u) cap_untouched = 0;
            CHECK(cap_untouched, "shake timer: the 1.0 cap (0x37507) is the title's: no entry lowers it");
        }
        /* Per second: the title's rate +0x190 is the camera step (1/30 at 30 Hz, 1/60 with --sim60),
         * and the timer drops by rate x min(dt x k, 1) per update. A 0.15 timer must last 0.15 s. */
        {
            float t30 = 0.15f, t60 = 0.15f;
            int n30 = 0, n60 = 0;
            while (t30 > 0.0f) { t30 -= (1.0f / 30.0f) * fminf((1.0f / 30.0f) * 54.0f, 1.0f); n30++; }
            while (t60 > 0.0f) { t60 -= (1.0f / 60.0f) * fminf((1.0f / 60.0f) * 60.0f, 1.0f); n60++; }
            CHECK(fabsf(n30 / 30.0f - n60 / 60.0f) < 0.02f, "shake timer: 0.15 runs out after %d/30 s at 30 Hz and %d/60 s at 60 Hz", n30, n60);
        }
        CHECK(jmp_target(img, 0x37629) == 0x10fa0 && gates_parity(img, 0x10fa0) &&
                  !memcmp(img + 0x10fa7, (const uint8_t[]){0x75, 0x0a, 0xb9, 0x18, 0x6f, 0x5a, 0x00}, 7) &&
                  jmp_target(img, 0x10fae) == 0x3762e && rd32(img + 0x10fb7) == 0x40ffc8 && jmp_target(img, 0x10fbb) == 0x3772c,
              "shake jitter: the first random draw jumps to the parity cave, odd steps go to the offset add (0x3772c)");
    }

    /* Follow camera smoothing (FUN_0003b450, once per world update, no dt): every residual factor s
     * becomes sqrt(s), so two 60 Hz updates leave the fraction one 30 Hz update did. */
    {
        const uint8_t push[] = {0x68};
        CHECK(!memcmp(img + 0x3b6b1, push, 1) && !memcmp(img + 0x3b9af, push, 1) &&
                  rd32(img + 0x3b6b2) == 0x3f3504f3u && rd32(img + 0x3b9b0) == 0x3f3504f3u &&
                  fabsf(rdf(img + 0x3b6b2) * rdf(img + 0x3b6b2) - 0.5f) < 1e-6f,
              "camera 1/2 (both targets): pushed factor %.7f, squared %.7f (30 Hz: 0.5)", rdf(img + 0x3b6b2),
              rdf(img + 0x3b6b2) * rdf(img + 0x3b6b2));
        CHECK(!memcmp(img + 0x3b72f, push, 1) && !memcmp(img + 0x3ba2a, push, 1) &&
                  rd32(img + 0x3b730) == 0x3f000000u && rd32(img + 0x3ba2b) == 0x3f000000u &&
                  rdf(img + 0x3b730) * rdf(img + 0x3b730) == 0.25f,
              "camera 1/4 (both targets): pushed factor %.7f, squared %.7f (30 Hz: 0.25)", rdf(img + 0x3b730),
              rdf(img + 0x3b730) * rdf(img + 0x3b730));
        /* The height factor reads the title's 0.5 (0x410174) instead of its 0.25 (0x41b1c0): shared
         * constants stay as they are. */
        CHECK(!memcmp(img + 0x3b718, (const uint8_t[]){0xf3, 0x0f, 0x59, 0x05}, 4) && rd32(img + 0x3b71c) == 0x410174u &&
                  !memcmp(img + 0x3ba09, (const uint8_t[]){0xf3, 0x0f, 0x59, 0x05}, 4) && rd32(img + 0x3ba0d) == 0x410174u &&
                  0.5f * 0.5f == 0.25f,
              "camera height factor (both targets): mulss reads 0.5 at 0x410174, 0.5^2 = the shipped 0.25 (0x41b1c0 untouched)");
        CHECK(jmp_target(img, 0x3b580) == 0x5d4e20 && jmp_target(img, 0x3b88d) == 0x5d4e40 &&
                  jmp_target(img, 0x3b63e) == 0x5d4e60 && jmp_target(img, 0x3b945) == 0x5d4e80 &&
                  !memcmp(img + 0x3b643, (const uint8_t[]){0x90, 0x90, 0x90}, 3) &&
                  !memcmp(img + 0x3b94a, (const uint8_t[]){0x90, 0x90, 0x90}, 3),
              "camera computed factors: the pushes (0x3b580, 0x3b88d) and the x87 stores (0x3b63e, 0x3b945) jump to the caves");
        CHECK(call_target(img, 0x5d4e24) == 0x5d4e0c && call_target(img, 0x5d4e2d) == 0x5d4e0c &&
                  jmp_target(img, 0x5d4e37) == 0x3b585 && call_target(img, 0x5d4e44) == 0x5d4e0c &&
                  call_target(img, 0x5d4e4d) == 0x5d4e0c && jmp_target(img, 0x5d4e57) == 0x3b892 &&
                  call_target(img, 0x5d4e68) == 0x5d4e0c && jmp_target(img, 0x5d4e71) == 0x3b646 &&
                  call_target(img, 0x5d4e88) == 0x5d4e0c && jmp_target(img, 0x5d4e91) == 0x3b94d &&
                  !memcmp(img + 0x5d4e0c, (const uint8_t[]){0xf3, 0x0f, 0x10, 0x01, 0x0f, 0x57, 0xc9, 0xf3, 0x0f, 0x5f, 0xc1,
                                                            0xf3, 0x0f, 0x51, 0xc0, 0xf3, 0x0f, 0x11, 0x01, 0xc3}, 20),
              "camera caves: every one calls the sqrt helper (0x5d4e0c) and returns to its push (0x3b585, 0x3b892, 0x3b646, 0x3b94d)");
    }

    /* Follow camera used in gameplay (vtable 0x41c098): position gains converted where read, the
     * vertical look-at gains and the ring relax factor read their own sqrt forms. */
    {
        CHECK(jmp_target(img, 0x50a44) == 0x5d4f48 && !memcmp(img + 0x50a49, (const uint8_t[]){0x90, 0x90, 0x90}, 3) &&
                  call_target(img, 0x50b5f) == 0x5d4bd8 && img[0x50b64] == 0x90,
              "follow gain: the two reads of [camera+0x374] (0x50a44, 0x50b5f) go to the caves");
        CHECK(call_target(img, 0x5d4f58) == 0x5d4f30 && jmp_target(img, 0x5d4f5d) == 0x50a4c &&
                  call_target(img, 0x5d4be4) == 0x5d4f30 && rd32(img + 0x5d4f30 + 15) == 0x40ffc8u,
              "follow gain caves: both call the shared tail (0x5d4f30), A returns to 0x50a4c, the tail loads 1.0 (0x40ffc8)");
        CHECK(rd32(img + 0x4f94b + 4) == 0x5d4bf4u && rd32(img + 0x4f977 + 4) == 0x5d4bf8u && rd32(img + 0x4f98d + 4) == 0x5d4bfcu &&
                  fabsf((1 - rdf(img + 0x5d4bf4)) * (1 - rdf(img + 0x5d4bf4)) - 0.7f) < 1e-6f &&
                  fabsf((1 - rdf(img + 0x5d4bf8)) * (1 - rdf(img + 0x5d4bf8)) - 0.595f) < 1e-6f &&
                  fabsf((1 - rdf(img + 0x5d4bfc)) * (1 - rdf(img + 0x5d4bfc)) - 0.52f) < 1e-6f,
              "follow look-at: f 0.3 / 0.405 / 0.48 read 0.1633 / 0.2286 / 0.2789, (1 - f')^2 = the 30 Hz residual");
        CHECK(rd32(img + 0x50745 + 4) == 0x44c078u && fabsf(rdf(img + 0x44c078) * rdf(img + 0x44c078) - 0.01f) < 1e-6f &&
                  rd32(img + 0x50745) == 0x0d100ff3u,
              "follow ring relax: the load at 0x50745 reads 0.1 (0x44c078), 0.1^2 = the shipped 0.01 (0x41040c itself untouched)");
    }

#if defined(__linux__) && defined(__i386__)
    held_tap_presses(img);
    if (jmp_target(img, 0x18104) == 0x5d4a00) anim_snap_samples(img);
    else CHECK(0, "anim snap: sampler not patched, samples not run");
    if (jmp_target(img, 0x18070) && jmp_target(img, 0x15f90)) keyseg_samples(img);
    else CHECK(0, "key interval: key pair functions not patched, samples not run");
    if (jmp_target(img, 0x165097) == 0x5d4ee0) rrsel_samples(img);
    else CHECK(0, "root rotation pairs: the angle test's argument load does not jump to the pair selector (0x5d4c40)");
    /* The root delta keeps the title's facing rotation: turning a pair's whole-tick delta back
     * by conj(h) (fef7cfd) put bodies lying on the floor off in mission cutscenes (l80_c5). */
    CHECK(jmp_target(img, 0x164fa1) == 0, "root translation: the facing rotation of the root delta is the title's (0x164fa1)");
    if (jmp_target(img, 0x182ef) == 0x5d4dc0) keyroot_samples(img);
    else CHECK(0, "root key: the root rotation sample at 0x182ef does not jump to the key check (0x5d4dc0)");
    if (jmp_target(img, 0x37629) == 0x10fa0) shake_samples(img);
    else CHECK(0, "shake: the jitter draw does not jump to the cave (0x10fa0)");
    if (jmp_target(img, 0x3b580) == 0x5d4e20) camera_samples(img);
    else CHECK(0, "camera: the distance factor does not jump to its cave (0x5d4e20)");
    if (jmp_target(img, 0x50a44) == 0x5d4f48) camera_gain_samples(img);
    else CHECK(0, "follow gain: the position gain read at 0x50a44 does not jump to its cave");
    if (jmp_target(img, 0x26ef0f) == 0x5d4b00) camcut_samples(img);
    else CHECK(0, "scene cut: the position fraction of the scene tracks does not jump to the cut check");
#endif

    /* --camera-shake SCALE: parsing, 1 writes nothing, any other scale patches the final offset
     * multiplier load of the shake (0x376c7) through a cave that runs mulss with the scale. */
    {
        float sc = 1.0f;
        char *a1[] = {"--camera-shake", "0.4"}, *a2[] = {"--camera-shake", "3"}, *a3[] = {"--camera-shake"}, *a4[] = {"--sim60"};
        int k = 0;
        CHECK(camshake_parse_arg(2, a1, &k, &sc) == 1 && k == 1 && sc == 0.4f, "--camera-shake 0.4 parsed (%g)", sc);
        k = 0; sc = 1.0f;
        CHECK(camshake_parse_arg(2, a2, &k, &sc) == -1 && sc == 1.0f, "--camera-shake 3 is out of range");
        CHECK(camshake_parse_arg(1, a3, &k, &sc) == -1, "--camera-shake without a value is refused");
        CHECK(camshake_parse_arg(1, a4, &k, &sc) == 0, "other options are not --camera-shake");
        memset(img, 0, sizeof img);
        static const uint8_t orig[6] = {0xf3, 0x0f, 0x10, 0x44, 0x24, 0x0c};
        memcpy(img + 0x376c7, orig, 6);
        static uint8_t keep[IMG_SIZE];
        memcpy(keep, img, sizeof img);
        int nn = camshake_apply(1.0f, (intptr_t)(uintptr_t)img, report, sizeof report);
        CHECK(nn == 0 && !memcmp(keep, img, sizeof img), "scale 1: nothing written (default is byte identical)");
        nn = camshake_apply(0.5f, (intptr_t)(uintptr_t)img, report, sizeof report);
        CHECK(nn == 3 && jmp_target(img, 0x376c7) == 0x10fd0 && img[0x376cc] == 0x90, "scale 0.5: the load jumps to the cave (%d)", nn);
        CHECK(!memcmp(img + 0x10fd0, orig, 6) && !memcmp(img + 0x10fd6, (const uint8_t[]){0xf3, 0x0f, 0x59, 0x05}, 4) &&
              rd32(img + 0x10fda) == 0x10fc0 && jmp_target(img, 0x10fde) == 0x376cd && rdf(img + 0x10fc0) == 0.5f,
              "scale 0.5: cave = the replaced load, mulss [0x10fc0] (0.5), back to 0x376cd");
        nn = camshake_apply(0.5f, (intptr_t)(uintptr_t)img, report, sizeof report);
        CHECK(nn == 0 && strstr(report, "not applied"), "applied twice: signature mismatch, nothing written");
        memset(img, 0, sizeof img);
    }

    printf(failures ? "%d FAILED\n" : "ALL OK\n", failures);
    return failures ? 1 : 0;
}
