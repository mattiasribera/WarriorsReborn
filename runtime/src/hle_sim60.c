/* --sim60: 60 Hz world (see hle_sim60.h). */
#include "hle_sim60.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Little-endian bytes of a 32-bit value (an operand address or a float's bits). */
#define B4(x) (uint8_t)((x) & 0xff), (uint8_t)(((x) >> 8) & 0xff), (uint8_t)(((x) >> 16) & 0xff), (uint8_t)(((x) >> 24) & 0xff)
/* An SSE load/multiply with an absolute operand (4 opcode/modrm bytes + address): from -> to. */
#define OPERAND(name, va, op0, op1, op2, op3, from, to) \
    {name, va, 8, {op0, op1, op2, op3, B4(from)}, {op0, op1, op2, op3, B4(to)}}
#define MOVSS_XMM0(name, va, from, to) OPERAND(name, va, 0xf3, 0x0f, 0x10, 0x05, from, to)
#define MULSS_XMM0(name, va, from, to) OPERAND(name, va, 0xf3, 0x0f, 0x59, 0x05, from, to)
#define NOP6 0x66, 0x0f, 0x1f, 0x44, 0x00, 0x00
/* jmp rel32 from the instruction at va (5 bytes) to target. */
#define JMP(va, target) 0xe9, B4((uint32_t)(target) - ((uint32_t)(va) + 5u))
/* test byte [0x5825fc],1: the low bit of the step counter that FUN_0016d8d0 increments once per
 * step (every step is a world update with --sim60), so code behind it runs 30 times a second. */
#define TEST_STEP_ODD 0xf6, 0x05, 0xfc, 0x25, 0x58, 0x00, 0x01

/* Read-only float constants in .rdata (title), and one we add. */
#define K_1_30 0x00410440u    /* 1/30: the world time step */
#define K_1_60 0x00410448u    /* 1/60 */
#define K_1_120 0x004306d4u   /* 1/120 */
/* 1/240 has no copy in the title: it goes into the 20 unused bytes between the end of .rdata
 * (0x44c06c) and .data (0x44c080), which no code references (checked as zero before writing). */
#define K_1_240 0x0044c070u
/* Half the litter's per-update gravity term (0.16333 / 2), in the same unused bytes. */
#define K_LITTER_G 0x0044c074u
#define F_LITTER_G 0x3da740dbu
/* Code for counters that no operand can halve: the unused tail of the image-header page
 * (SizeOfHeaders 0xbd4, the page is mapped and zero up to 0x11000; checked zero before writing). */
#define CAVE_DRAIN 0x00010c00u
#define CAVE_STRUGGLE 0x00010c20u
#define CAVE_WORKOUT 0x00010c40u
#define CAVE_FAD 0x00010c80u      /* FollowAndDefend period */
#define CAVE_FFORM 0x00010ca0u    /* FollowFormation period */
#define CAVE_FOBJ1 0x00010cc0u    /* FollowObject period, constructor 0x1f0930 */
#define CAVE_FOBJ2 0x00010ce0u    /* FollowObject period, constructor 0x1f5b70 */
#define K_QUAT_ID 0x00010d40u     /* (0, 0, 0, 1): the identity quaternion, 16 bytes */
#define CAVE_TURN 0x00010d50u     /* turn-rate cap wrapper: half the cap per update */
#define CAVE_HELD 0x00010d70u     /* held-button test: a poll counter (144 bytes, four entries) */
#define HELD_COUNTS 0x00010e00u   /* 256 one-byte poll counters (pad record offset + button bit) */
#define CAVE_TAP 0x00010f00u      /* tap test: reads the counted run on a release (100 bytes) */
#define CAVE_HITLIFE 0x00010f70u  /* weapon hit spheres: lifetime stored doubled (19 bytes) */
#define K_SHAKE_DECAY 0x00010f90u     /* sqrt(0.6): camera shake fade per 60 Hz update */
#define K_SHAKE_APPROACH 0x00010f94u  /* 1 - sqrt(0.35): camera shake rise per 60 Hz update */
#define F_SHAKE_DECAY 0x3f464bf8u
#define F_SHAKE_APPROACH 0x3ed118c2u
#define CAVE_SHAKE 0x00010fa0u    /* camera shake jitter: a new random offset on even steps (32 bytes) */
/* Per-character root rotation cache (64 x 32 bytes: quaternion, step). Past the end of the image
 * (SizeOfImage ends at 0x5d41e0); map_image rounds the mapping up to 0x5d5000, the title never
 * references 0x5d41e0-0x5d4fff, so the page tail is zero and unused. */
#define RR_CACHE 0x005d4200u
#define CAVE_ANIMSNAP 0x005d4a00u /* after RR_CACHE: anim pose sample snap (99 bytes) */
#define CAVE_KEYSEG 0x005d4a80u   /* after it: key interval of a half-frame sample (93 bytes) */
#define CAVE_CAMCUT 0x005d4b00u   /* after it: scene track cuts at half frames (215 bytes) */
#define CAVE_COUNTER 0x005d4c00u  /* AI table: the Blocking goal's counter roll on even steps (23 bytes) */
#define CAVE_RRPAIR 0x005d4c40u   /* after it: root rotation of a 60 Hz pair (367 bytes) */
#define CAVE_ROOTKEY 0x005d4dc0u  /* after it: root rotation key of a half-frame tick (75 bytes) */
#define K_RECOVER 0x005d4ea0u     /* after it: sqrt(1.002), the hit recovery factor per 60 Hz update */
#define F_RECOVER 0x3f8020c0u
#define CAVE_RRSKIP 0x005d4ec0u   /* after it: small turns of a scripted pair (29 bytes) */
#define CAVE_RRPRE 0x005d4ee0u    /* after it: the w == 1.0f check before the pair selector (70 bytes) */
#define CAVE_RRSTALE 0x005d4f70u  /* after it: a re-root repeated on the half tick (94 bytes) */
/* Follow camera smoothing (FUN_0003b450): sqrt of a residual factor, in the free tail of the
 * root-key cave's page (0x5d4e0b-0x5d4ea0, checked zero before writing). */
#define CAVE_CAMSQ 0x005d4e0cu    /* [ecx] = sqrt(max([ecx], 0)) (20 bytes) */
#define CAVE_CAMMID_A 0x005d4e20u /* target A, distance factor: sqrt of both factors (28 bytes) */
#define CAVE_CAMMID_B 0x005d4e40u /* target B, the same (28 bytes) */
#define CAVE_CAMFAR_A 0x005d4e60u /* target A, far factor from the x87 stack (22 bytes) */
#define CAVE_CAMFAR_B 0x005d4e80u /* target B, the same (22 bytes) */
/* Follow camera, gameplay class 0x41c098 (update 0x51690 -> FUN_0004e2e0): per-update smoothing
 * gains. The position gain [camera+0x374] (written by several functions) becomes 1 - sqrt(1 - g)
 * where it is read; T is the shared tail (xmm3 = 1 - g in, xmm0 = 1 - sqrt(max(xmm3, 0)) out). */
#define K_ONE 0x0040ffc8u         /* 1.0f in the title's .rdata */
#define CAVE_CAMGAIN_T 0x005d4f30u /* in the gap after the pair selector (24 bytes) */
#define CAVE_CAMGAIN_A 0x005d4f48u /* position gain, the update's first read (26 bytes) */
#define CAVE_CAMGAIN_B 0x005d4bd8u /* after the scene cut cave: the z gain max(g, 0.35) (27 bytes) */
#define K_CAMLOOK_1 0x005d4bf4u   /* 1 - sqrt(1 - 0.3) */
#define K_CAMLOOK_2 0x005d4bf8u   /* 1 - sqrt(1 - 0.405) */
#define K_CAMLOOK_3 0x005d4bfcu   /* 1 - sqrt(1 - 0.48) */
#define K_CAMRELAX 0x0044c078u    /* 0.1 = sqrt(0.01), after K_LITTER_G in the unused .rdata tail */
/* call rel32 from the instruction at va (5 bytes) to target. */
#define CALL(va, target) 0xe8, B4((uint32_t)(target) - ((uint32_t)(va) + 5u))
/* mov r32,N (opcode b8+r, imm32) used as a divisor of the brain age: N -> 2N. */
#define AGE_DIV(name, va, op, n) {name, va, 5, {op, B4(n)}, {op, B4(2u * (n))}}
#define RANDOM_RANGE 0x0023e930u  /* thiscall random integer in [a, b] (RNG object 0x5a6f14) */
#define K_1_2 0x00410174u     /* 0.5 */
#define K_1_4 0x0041b1c0u     /* 0.25 */
#define K_1_8 0x0041bfacu     /* 0.125 */
#define K_1 0x0040ffc8u       /* 1.0 */
#define K_8 0x004106e0u       /* 8.0 */
#define K_16 0x0041ac0cu      /* 16.0 */
#define K_30 0x00410408u      /* 30.0 */
#define K_60 0x0041bb84u      /* 60.0 */
#define F_1_30 0x3d088889u
#define F_1_60 0x3c888889u
#define F_1_240 0x3b888889u

/* Title patches. .text VA = file offset + 0x10000; .rdata VA 0x40fb20 = file offset 0x402000;
 * .data VA 0x44c080 = file offset 0x43f000. */
const Sim60Patch sim60_table[] = {
    /* Step loop FUN_002b2430: steps run in pairs (inner count 2) and only when two are due
     * (threshold = step << 1, computed with shld/shl at both checks). Count 1, threshold 1 step:
     * with the frame-locked guest clock one step per presented frame. */
    {"step count", 0x002b24a0u, 8, {0xc7, 0x44, 0x24, 0x14, 0x02, 0x00, 0x00, 0x00}, {0xc7, 0x44, 0x24, 0x14, 0x01, 0x00, 0x00, 0x00}},
    {"step due", 0x002b2476u, 6, {0x0f, 0xa4, 0xea, 0x01, 0xd1, 0xe5}, {NOP6}},
    {"step again", 0x002b2572u, 6, {0x0f, 0xa4, 0xea, 0x01, 0xd1, 0xe5}, {NOP6}},
    /* FUN_0016d8d0: ++[0x5825fc]; test al,1; jne skip -> the world update runs on every step. */
    {"world gate", 0x0016d8d9u, 13, {0xa8, 0x01, 0xa3, 0xfc, 0x25, 0x58, 0x00, 0x0f, 0x85, 0x03, 0x08, 0x00, 0x00},
     {0xa8, 0x01, 0xa3, 0xfc, 0x25, 0x58, 0x00, NOP6}},
    /* AI round-robin FUN_001afab0(counter): human i thinks (FUN_001aa8a0) when i % 5 ==
     * (counter >> 1) % 5, once per 5 world updates (6 times a second). With an update per step
     * the slot would last two updates: counter % 10 == i % 5 keeps one think per 1/6 s. */
    {"ai think", 0x001afacau, 13, {0x8b, 0x44, 0x24, 0x04, 0xd1, 0xe8, 0x33, 0xd2, 0xb9, 0x05, 0x00, 0x00, 0x00},
     {0x8b, 0x44, 0x24, 0x04, 0x89, 0xc0, 0x33, 0xd2, 0xb9, 0x0a, 0x00, 0x00, 0x00}},
    /* The game clock [0x4aca1c] in fixed-step mode (+0x4c = 1: menus and front end) adds one
     * frame per update, 1/fps s with fps = [0x458860] (30), plus [0x458878] = 1/30 s in ticks to
     * its second accumulator. At 60 presented frames that is twice real time: two steps (two world
     * updates, two pad polls) per frame, so a button press seen by the first poll is gone by the
     * second and menus miss it. 60 fps and 1/60 s: one step per frame (data and static init). */
    {"frontend fps", 0x00458860u, 4, {0x1e, 0, 0, 0}, {0x3c, 0, 0, 0}},
    {"frontend fps init", 0x0006c93au, 5, {0xba, 0x1e, 0x00, 0x00, 0x00}, {0xba, 0x3c, 0x00, 0x00, 0x00}},
    {"frontend frame", 0x00458878u, 4, {B4(0x0174fe1cu)}, {B4(0x00ba7f0eu)}},
    {"frontend frame init", 0x0006c9c3u, 10, {0xc7, 0x05, 0x78, 0x88, 0x45, 0x00, B4(0x0174fe1cu)},
     {0xc7, 0x05, 0x78, 0x88, 0x45, 0x00, B4(0x00ba7f0eu)}},
    /* World time step [0x45cc38]: initial value, then every writer (normal and slow motion). */
    {"dt initial", 0x0045cc38u, 4, {B4(F_1_30)}, {B4(F_1_60)}},
    {"1/240", K_1_240, 4, {0, 0, 0, 0}, {B4(F_1_240)}},
    MULSS_XMM0("dt scale", 0x0015aa26u, K_1_30, K_1_60),        /* dt = scale * 1/30 */
    MOVSS_XMM0("dt reset", 0x0015aa40u, K_1_30, K_1_60),        /* dt = 1/30 */
    MULSS_XMM0("dt human scale", 0x0015fe07u, K_1_30, K_1_60),  /* 0 < scale < 1: dt = scale/30 */
    MOVSS_XMM0("dt human reset", 0x0015fe2cu, K_1_30, K_1_60),
    MOVSS_XMM0("dt slow 1/2", 0x001b9025u, K_1_60, K_1_120),    /* slow motion: 1/60 -> 1/120 */
    MOVSS_XMM0("dt slow 1/4", 0x001b9069u, K_1_120, K_1_240),
    MOVSS_XMM0("dt slow end", 0x001b9088u, K_1_30, K_1_60),
    MOVSS_XMM0("dt slow end 2", 0x001b90b0u, K_1_30, K_1_60),
    MOVSS_XMM0("dt slow 1/4 b", 0x001b938cu, K_1_120, K_1_240),
    MOVSS_XMM0("dt slow end 3", 0x001b93acu, K_1_30, K_1_60),
    MULSS_XMM0("dt script scale", 0x00335ed4u, K_1_30, K_1_60), /* dt = [0x460e98] * 1/30 */
    MOVSS_XMM0("dt script reset", 0x00335f11u, K_1_30, K_1_60),
    MOVSS_XMM0("dt script reset 2", 0x00335f29u, K_1_30, K_1_60),
    /* World update, per human with a model fading out (human+0xb4): the alpha byte (+0x2b of
     * the colour at +0x28) drops by 10 per update while above 10. cmp cl,10; jbe; sub cl,10 -> 5. */
    {"human fade", 0x0016dc30u, 8, {0x80, 0xf9, 0x0a, 0x76, 0x1e, 0x80, 0xe9, 0x0a}, {0x80, 0xf9, 0x0a, 0x76, 0x1e, 0x80, 0xe9, 0x05}},
    /* End of the world update: the cameras step by max(dt, 1/30). */
    OPERAND("camera dt floor", 0x0016e0bfu, 0xf3, 0x0f, 0x10, 0x0d, K_1_30, K_1_60),
    /* Camera shake (Cam_ICamera FUN_00037330, run by every camera's update once per world update;
     * started by the camera's SetShake, vtable +0xa8 -> FUN_00039b80, from the animation event 0x20
     * of a clip such as the sprint's footfalls (FUN_00013d70), landings and hits). Per update and
     * per entry: the intensity +0x1b0 rises to the target +0x198 by 0.65 of the gap while the
     * timer +0x1a4 runs, then fades x0.6 (zero below 0.001); the timer drops by the rate +0x190 x
     * min(dt x 54, 1); the rate is the camera step (max(dt, 1/30) above), so it halves with the
     * world step by itself. Then a new random offset o = 0.5 (rand - 0.5) + 0.5 o, x intensity, is
     * added to the camera. At 60 Hz the jitter had twice the frequency and the pulses rose, faded
     * and ended twice as fast: the sprint shake looked too fast. The rise and fade per update
     * become 1 - sqrt(0.35) and sqrt(0.6), the timer factor min(dt x 60, 1) (1 at both steps, so
     * the timer drops by the already halved rate: 1.0 a second as at 30 Hz; the shipped 54 gave
     * 0.9, and an earlier cap of 0.5 on top of the halved rate made every pulse last twice as
     * long: measured time to peak 283 ms against 133 ms at 30 Hz), and on odd steps the random draw is skipped: the camera gets the
     * offset of the last even step, a new one 30 times a second as at 30 Hz. */
    MULSS_XMM0("shake rise", 0x000373e4u, 0x0041b824u, K_SHAKE_APPROACH),
    MULSS_XMM0("shake fade", 0x00037413u, 0x0041b820u, K_SHAKE_DECAY),
    MULSS_XMM0("shake timer factor", 0x000374ffu, 0x0041b814u, K_60),
    {"shake rise constant", K_SHAKE_APPROACH, 4, {0, 0, 0, 0}, {B4(F_SHAKE_APPROACH)}},
    {"shake fade constant", K_SHAKE_DECAY, 4, {0, 0, 0, 0}, {B4(F_SHAKE_DECAY)}},
    /* mov ecx,0x5a6f18 (the random generator) before the first draw -> the cave: odd step: xmm1 =
     * 1.0 (the offset's w) and on to the offset add at 0x3772c; even: the draw as shipped. */
    {"shake jitter gate", 0x00037629u, 5, {0xb9, 0x18, 0x6f, 0x5a, 0x00}, {JMP(0x00037629u, CAVE_SHAKE)}},
    {"shake jitter cave", CAVE_SHAKE, 32, {0},
     {TEST_STEP_ODD, 0x75, 0x0a, 0xb9, 0x18, 0x6f, 0x5a, 0x00, JMP(CAVE_SHAKE + 14u, 0x0003762eu),
      0xf3, 0x0f, 0x10, 0x0d, B4(K_1), JMP(CAVE_SHAKE + 27u, 0x0003772cu)}},
    /* Follow camera (the update from 0x3ba90 calls FUN_0003b450(camera, target_a, target_b) once per
     * world update, no dt): each of the two stored positions (+0x170 and +0x1dc) keeps a fraction
     * s of its offset from the target, new = target + s x offset (FUN_0002feb0 scales, FUN_000256f0
     * adds), s a constant or computed from the offset (the bobbing run cycle moves the target).
     * At 60 Hz the smoothing ran twice as often, so the camera followed the bounce more tightly
     * and rocked. Every s becomes sqrt(s): two updates leave the fraction one 30 Hz update did.
     * Per target: s = 0.5 (height above 0.5 -> also height x 0.25) and s = 0.25 (farther than 1
     * out) are the pushed immediates 0.5 -> sqrt(0.5) and 0.25 -> 0.5, the height factor 0.25
     * (0x41b1c0) reads 0.5 (0x410174) instead; the factors computed in code (height 0.1-0.5: xyz
     * min(2 g, 1), height g; distance 0.4-1: 1 - (d - 0.4) x 0.75 / 0.6) go through the caves. */
    {"follow camera A 1/2", 0x0003b6b1u, 5, {0x68, B4(0x3f000000u)}, {0x68, B4(0x3f3504f3u)}},
    {"follow camera A 1/4", 0x0003b72fu, 5, {0x68, B4(0x3e800000u)}, {0x68, B4(0x3f000000u)}},
    {"follow camera B 1/2", 0x0003b9afu, 5, {0x68, B4(0x3f000000u)}, {0x68, B4(0x3f3504f3u)}},
    {"follow camera B 1/4", 0x0003ba2au, 5, {0x68, B4(0x3e800000u)}, {0x68, B4(0x3f000000u)}},
    MULSS_XMM0("follow camera A height", 0x0003b718u, K_1_4, K_1_2),
    MULSS_XMM0("follow camera B height", 0x0003ba09u, K_1_4, K_1_2),
    /* mov edx,[esp+f]; push edx (the factor pushed for the scale) -> the cave: sqrt of f and of the
     * height factor g (stored at [esp+8] for A, [esp+0x48] for B), then as shipped. */
    {"follow camera A distance", 0x0003b580u, 5, {0x8b, 0x54, 0x24, 0x40, 0x52}, {JMP(0x0003b580u, CAVE_CAMMID_A)}},
    {"follow camera B distance", 0x0003b88du, 5, {0x8b, 0x54, 0x24, 0x44, 0x52}, {JMP(0x0003b88du, CAVE_CAMMID_B)}},
    /* fstp [esp+o]; mov ecx,[esp+o] (the far factor, pushed next) -> the cave. */
    {"follow camera A far", 0x0003b63eu, 8, {0xd9, 0x5c, 0x24, 0x44, 0x8b, 0x4c, 0x24, 0x44},
     {JMP(0x0003b63eu, CAVE_CAMFAR_A), 0x90, 0x90, 0x90}},
    {"follow camera B far", 0x0003b945u, 8, {0xd9, 0x5c, 0x24, 0x48, 0x8b, 0x4c, 0x24, 0x48},
     {JMP(0x0003b945u, CAVE_CAMFAR_B), 0x90, 0x90, 0x90}},
    {"follow camera sqrt", CAVE_CAMSQ, 20, {0},
     {0xf3, 0x0f, 0x10, 0x01, 0x0f, 0x57, 0xc9, 0xf3, 0x0f, 0x5f, 0xc1, 0xf3, 0x0f, 0x51, 0xc0,
      0xf3, 0x0f, 0x11, 0x01, 0xc3}},
    {"follow camera A distance cave", CAVE_CAMMID_A, 28, {0},
     {0x8d, 0x4c, 0x24, 0x08, CALL(CAVE_CAMMID_A + 4u, CAVE_CAMSQ), 0x8d, 0x4c, 0x24, 0x40,
      CALL(CAVE_CAMMID_A + 13u, CAVE_CAMSQ), 0x8b, 0x54, 0x24, 0x40, 0x52, JMP(CAVE_CAMMID_A + 23u, 0x0003b585u)}},
    {"follow camera B distance cave", CAVE_CAMMID_B, 28, {0},
     {0x8d, 0x4c, 0x24, 0x48, CALL(CAVE_CAMMID_B + 4u, CAVE_CAMSQ), 0x8d, 0x4c, 0x24, 0x44,
      CALL(CAVE_CAMMID_B + 13u, CAVE_CAMSQ), 0x8b, 0x54, 0x24, 0x44, 0x52, JMP(CAVE_CAMMID_B + 23u, 0x0003b892u)}},
    {"follow camera A far cave", CAVE_CAMFAR_A, 22, {0},
     {0xd9, 0x5c, 0x24, 0x44, 0x8d, 0x4c, 0x24, 0x44, CALL(CAVE_CAMFAR_A + 8u, CAVE_CAMSQ), 0x8b, 0x4c, 0x24, 0x44,
      JMP(CAVE_CAMFAR_A + 17u, 0x0003b646u)}},
    {"follow camera B far cave", CAVE_CAMFAR_B, 22, {0},
     {0xd9, 0x5c, 0x24, 0x48, 0x8d, 0x4c, 0x24, 0x48, CALL(CAVE_CAMFAR_B + 8u, CAVE_CAMSQ), 0x8b, 0x4c, 0x24, 0x48,
      JMP(CAVE_CAMFAR_B + 17u, 0x0003b94du)}},
    /* Follow camera used in gameplay (vtable 0x41c098, class checked in a --sim60 run: the camera
     * slot [0x4a7aec] holds it through mission 8). FUN_0004e2e0 runs once per world update with
     * per-update exponential gains that are not scaled by dt; at 60 Hz each becomes 1 - sqrt(1 - g)
     * (a fraction kept s becomes sqrt(s)), so two updates move the 30 Hz share.
     * 1. Position: new = old + (target - old) x g, g = [camera+0x374]: 0.22 (constructor), 0.27 less
     *    stick input, 0.8 and 0.05 in two states, then eased by 0.005 per update (0x487b1), so it
     *    is converted where it is read, at the two uses (0x50a44; and 0x50b47 for z, as
     *    max(g, 0.35)), not at the writers. The caves use xmm3, dead at both sites. */
    {"follow camera gain A", 0x00050a44u, 8, {0xf3, 0x0f, 0x10, 0x85, B4(0x374)}, {JMP(0x00050a44u, CAVE_CAMGAIN_A), 0x90, 0x90, 0x90}},
    {"follow camera gain B", 0x00050b5fu, 6, {0xf3, 0x0f, 0x10, 0x44, 0x24, 0x30}, {CALL(0x00050b5fu, CAVE_CAMGAIN_B), 0x90}},
    {"follow camera gain tail", CAVE_CAMGAIN_T, 24, {0},
     {0x0f, 0x57, 0xc0, 0xf3, 0x0f, 0x5f, 0xd8, 0xf3, 0x0f, 0x51, 0xdb, 0xf3, 0x0f, 0x10, 0x05, B4(K_ONE),
      0xf3, 0x0f, 0x5c, 0xc3, 0xc3}},
    {"follow camera gain A cave", CAVE_CAMGAIN_A, 26, {0},
     {0xf3, 0x0f, 0x10, 0x1d, B4(K_ONE), 0xf3, 0x0f, 0x5c, 0x9d, B4(0x374), CALL(CAVE_CAMGAIN_A + 16u, CAVE_CAMGAIN_T),
      JMP(CAVE_CAMGAIN_A + 21u, 0x00050a4cu)}},
    {"follow camera gain B cave", CAVE_CAMGAIN_B, 27, {0},
     {0xf3, 0x0f, 0x10, 0x1d, B4(K_ONE), 0xf3, 0x0f, 0x5c, 0xd9, CALL(CAVE_CAMGAIN_B + 12u, CAVE_CAMGAIN_T),
      0x0f, 0x28, 0xc8, 0xf3, 0x0f, 0x10, 0x44, 0x24, 0x34, 0xc3}},
    /* 2. Vertical look-at: new = old + (target - old) x [0x384] x f, [0x384] = 1.0 throughout
     *    gameplay (a 60 Hz mission 8 run); f = 0.3, 0.405 (0x41c3ac), 0.48 (0x41c3a8) load from
     *    constants other code shares, so the three loads read their own sqrt forms. */
    OPERAND("follow look f 0.3", 0x0004f94bu, 0xf3, 0x0f, 0x10, 0x0d, 0x0041b1e4u, K_CAMLOOK_1),
    OPERAND("follow look f 0.405", 0x0004f977u, 0xf3, 0x0f, 0x10, 0x0d, 0x0041c3acu, K_CAMLOOK_2),
    OPERAND("follow look f 0.48", 0x0004f98du, 0xf3, 0x0f, 0x10, 0x0d, 0x0041c3a8u, K_CAMLOOK_3),
    {"follow look constants", K_CAMLOOK_1, 12, {0}, {B4(0x3e274298u), B4(0x3e6a1ff8u), B4(0x3e8ecaa3u)}},
    /* 3. Dead-zone ring relax: one load (0x41040c = 0.01, shared by 80 other sites) feeds the four
     *    new = (old - bound) x 0.01 + bound steps of the ring (0x5075b, 0x50795, 0x507ce, 0x50807). */
    OPERAND("follow relax factor", 0x00050745u, 0xf3, 0x0f, 0x10, 0x0d, 0x0041040cu, K_CAMRELAX),
    {"follow relax constant", K_CAMRELAX, 4, {0}, {B4(0x3dcccccdu)}},
    /* 4. Look-ahead (0x4e760, 0.4): y = a + 0.4 (a - y_previous) with the previous result kept at
     *    0x4e941, a recursive filter rather than a per-update delta extrapolation: left as shipped. */
    /* Litter pool 1 (FUN_0008bc00, first call of the world update; 64 pieces of 0x70 bytes):
     * position += velocity (units/s) * 1/30 per update. Everything else is counted in updates and
     * doubles below, so the litter moves, falls, tumbles and respawns as at 30 Hz. The wind kick
     * FUN_0008b270 sets velocity = velocity * 0.7 + wind * 1/30 (a velocity, not a step) every
     * +0x68 = random(1, 30) updates: with the interval doubled it keeps the title's 1/30 (halving
     * it, with the damping per kick, gave half the 30 Hz drift speed). */
    MOVSS_XMM0("litter step", 0x0008c390u, K_1_30, K_1_60),
    {"litter probe", 0x0008bd6du, 4, {0xc6, 0x46, 0x6e, 0x14}, {0xc6, 0x46, 0x6e, 0x28}},  /* ground ray every 20 -> 40 */
    /* Settle time +0x66 = random(600, 900) updates on the ground, then the lifetime starts. */
    {"litter settle", 0x0008ae04u, 10, {0x68, B4(900u), 0x68, B4(600u)}, {0x68, B4(1800u), 0x68, B4(1200u)}},
    /* Lifetime +0x64 = 60 updates (settled, or far from the camera), then the piece respawns. */
    {"litter life", 0x0008be8fu, 6, {0x66, 0xc7, 0x46, 0x64, 0x3c, 0x00}, {0x66, 0xc7, 0x46, 0x64, 0x78, 0x00}},
    {"litter life far", 0x0008bf6bu, 6, {0x66, 0xc7, 0x46, 0x64, 0x3c, 0x00}, {0x66, 0xc7, 0x46, 0x64, 0x78, 0x00}},
    /* Wind kick interval +0x68 = random(1, 30) (push 30; push 1), at spawn and after each kick. */
    {"litter kick init", 0x0008adc8u, 4, {0x6a, 0x1e, 0x6a, 0x01}, {0x6a, 0x3c, 0x6a, 0x02}},
    {"litter kick", 0x0008bf80u, 4, {0x6a, 0x1e, 0x6a, 0x01}, {0x6a, 0x3c, 0x6a, 0x02}},
    /* Tumble: a kick in the air blends the rotation over +0x60 = +0x62 = random(30, 60) updates
     * (weight +0x62 / +0x60, +0x62 counted down per update). */
    {"litter tumble", 0x0008b79bu, 7, {0x6a, 0x3c, 0x89, 0x48, 0x0c, 0x6a, 0x1e}, {0x6a, 0x78, 0x89, 0x48, 0x0c, 0x6a, 0x3c}},
    /* Gravity: vz -= (0.5 - 0.5 |n.z|) * 0.32667 + 0.16333 per update (0x420778, 0x420774):
     * 4.9-9.8 units/s^2 at 30 Hz. Half per update: x 0.16333 (0x420774) + 0.081667 (added). */
    {"litter gravity", 0x0008bfd2u, 12, {0xd8, 0x0d, B4(0x00420778u), 0xd8, 0x05, B4(0x00420774u)},
     {0xd8, 0x0d, B4(0x00420774u), 0xd8, 0x05, B4(K_LITTER_G)}},
    {"litter gravity constant", K_LITTER_G, 4, {0, 0, 0, 0}, {B4(F_LITTER_G)}},
    /* Litter pool 2 (FUN_0008d0c0; 36 pieces of 0x5c bytes, rotation only): the kick interval +0x54
     * = random(20, 60) (spawn FUN_0008caa0, refresh), the sway blend +0x4c = +0x4e = random(30, 60)
     * (kick FUN_0008ce00) and the lifetime +0x50 = 60 updates. */
    {"litter2 kick init", 0x0008cd6fu, 4, {0x6a, 0x3c, 0x6a, 0x14}, {0x6a, 0x78, 0x6a, 0x28}},
    {"litter2 kick", 0x0008d1fau, 4, {0x6a, 0x3c, 0x6a, 0x14}, {0x6a, 0x78, 0x6a, 0x28}},
    {"litter2 sway", 0x0008d094u, 7, {0x6a, 0x3c, 0x89, 0x48, 0x0c, 0x6a, 0x1e}, {0x6a, 0x78, 0x89, 0x48, 0x0c, 0x6a, 0x3c}},
    {"litter2 life", 0x0008d1e7u, 6, {0x66, 0xc7, 0x46, 0x50, 0x3c, 0x00}, {0x66, 0xc7, 0x46, 0x50, 0x78, 0x00}},
    /* Airborne fail-safe (human update, reached through the human vtable): while the character's
     * state has 0x4000000 (airborne) +0x344 counts updates; at 60, when the mover (+0x170,
     * FUN_002503a0, once per update from FUN_00168780) has also failed to resolve its collision
     * for 60 consecutive moves (+0x68, reset by a free move), FUN_00142220 puts the character back
     * at its last safe position (+0x348). 2 s at 30 Hz, 1 s at 60 Hz: both limits 120. */
    {"airborne count", 0x0016b292u, 3, {0x83, 0xf8, 0x3c}, {0x83, 0xf8, 0x78}},
    {"airborne stuck count", 0x0016b2a7u, 4, {0x83, 0x78, 0x68, 0x3c}, {0x83, 0x78, 0x68, 0x78}},
    /* Button-tap run (HuSetButtonTapControl -> FUN_0015ae00 -> human state FUN_00169d00): the
     * mission 8 cart chase (also bound in missions 14 and 18). Per update, a tap (action 0x2d)
     * stores the updates since the last tap in +0x610, otherwise +0x614 counts up (capped at 10,
     * which also sets +0x610); the run speed is max * (1 - clamp((+0x610 - 2) / 8, 0, 1)), and a
     * slower target is approached by 1/30 of the difference per update. Taps T s apart give 30T - 1
     * at 30 Hz and 60T - 1 at 60 Hz: (60T - 1 - 5) / 16 = (30T - 1 - 2) / 8; cap 21 = 2 x 10 + 1
     * (idle stop after the same 0.37 s); 1/60 per update for the slow-down. 16.0 and 60.0 are
     * existing .rdata constants. */
    {"tap cap", 0x0016a0a7u, 5, {0xb8, 0x0a, 0x00, 0x00, 0x00}, {0xb8, 0x15, 0x00, 0x00, 0x00}},
    {"tap offset", 0x0016a0c5u, 3, {0x83, 0xea, 0x02}, {0x83, 0xea, 0x05}},
    OPERAND("tap range", 0x0016a0ccu, 0xf3, 0x0f, 0x5e, 0x05, K_8, K_16),
    OPERAND("tap slow-down", 0x0016a15cu, 0xf3, 0x0f, 0x5e, 0x15, K_30, K_60),
    /* Scene task FUN_002b0270 (in-engine cinematics, fixed scenes, scene animations): the scene
     * camera and objects follow keyframes at 30 per s, interpolated with the task's own elapsed
     * time, and the task calls the scene camera's update. It runs on the task wheel FUN_002b2fc0
     * (one slot per 1/60 s step) and reschedules itself every 2 steps (FUN_002b1080(2)): 30 Hz, in
     * step with the 30 Hz world. With the 60 Hz world the cinematic camera would move on every
     * second frame only, under characters animating at 60 Hz: run it every step. Its per-run
     * counters keep their duration: the start delay (+0xc0, frames) drops 0.5 per run (0.5 at
     * 0x410174), the skip lock-out (+0xc8 = 60 runs, set in FUN_002abe00) becomes 120 runs. */
    {"scene task rate", 0x002b0300u, 2, {0x6a, 0x02}, {0x6a, 0x01}},
    OPERAND("scene delay", 0x002b032au, 0xf3, 0x0f, 0x5c, 0x05, K_1, K_1_2),
    {"scene skip lock", 0x002abe68u, 10, {0xc7, 0x86, 0xc8, 0x00, 0x00, 0x00, 0x3c, 0x00, 0x00, 0x00},
     {0xc7, 0x86, 0xc8, 0x00, 0x00, 0x00, 0x78, 0x00, 0x00, 0x00}},
    /* Health drain in the 0x4000 state (FUN_0014cee0: 3 s from a hazard zone, e.g. fire): FUN_0017a6f0
     * runs once per world update and takes 1 health per update (`dec word [edi+0x144]`), so at 60 Hz
     * the same 3 s took twice the health. The decrement runs on even step counts only. */
    {"drain gate", 0x0017a754u, 7, {0x66, 0xff, 0x8f, 0x44, 0x01, 0x00, 0x00}, {JMP(0x0017a754u, CAVE_DRAIN), 0x66, 0x90}},
    {"drain cave", CAVE_DRAIN, 21, {0},
     {TEST_STEP_ODD, 0x75, 0x07, 0x66, 0xff, 0x8f, 0x44, 0x01, 0x00, 0x00, JMP(CAVE_DRAIN + 16u, 0x0017a75bu)}},
    /* The hazard check before it: human update FUN_0016adb0 counts +0x660 down once per update
     * from [0x45cae4] = 30 (1 s), then FUN_00142150 (inside a hazard zone of the list at 0x4fe018)
     * starts the 0x4000 state. 60 updates keep the second. */
    {"hazard delay", 0x0045cae4u, 4, {0x1e, 0, 0, 0}, {0x3c, 0, 0, 0}},
    /* Struggle meter (CfgButtonMash(15, 250, 1000); FUN_0019d890, grapples): each press adds,
     * each update without one subtracts [0x45cb28] (15, set from Lua, so not patchable as data)
     * from the meter at +0x40. The cave subtracts it on even step counts and 0 on odd ones. */
    {"struggle gate", 0x0019d9aau, 7, {0x66, 0x8b, 0x0d, 0x28, 0xcb, 0x45, 0x00}, {JMP(0x0019d9aau, CAVE_STRUGGLE), 0x66, 0x90}},
    {"struggle cave", CAVE_STRUGGLE, 23, {0},
     {0x66, 0x8b, 0x0d, 0x28, 0xcb, 0x45, 0x00, TEST_STEP_ODD, 0x74, 0x02, 0x31, 0xc9,
      JMP(CAVE_STRUGGLE + 18u, 0x0019d9b1u)}},
    /* Gym workouts (CfgWorkoutParams; human state FUN_0017b020: chin-ups, push-ups, ...): a press
     * (action 0x12) sets the hold count +0x614 from a table; every update without one decrements it
     * and, while it is non-zero, adds the gain to the progress +0x610, else subtracts the decay
     * (both from Lua tables). At 60 Hz the decay per second doubled and the hold ran out in half the
     * time: "mash hard and barely move". Presses are still seen on every update; the countdown and
     * the gain/decay step run on even step counts only, the odd ones keep the progress. */
    {"workout gate", 0x0017b3f4u, 6, {0x8b, 0x86, 0x14, 0x06, 0x00, 0x00}, {JMP(0x0017b3f4u, CAVE_WORKOUT), 0x90}},
    {"workout cave", CAVE_WORKOUT, 36, {0},
     {TEST_STEP_ODD, 0x75, 0x0b, 0x8b, 0x86, 0x14, 0x06, 0x00, 0x00, JMP(CAVE_WORKOUT + 15u, 0x0017b3fau),
      0xc1, 0xe7, 0x02, 0xf3, 0x0f, 0x10, 0x86, 0x10, 0x06, 0x00, 0x00, JMP(CAVE_WORKOUT + 31u, 0x0017b481u)}},
    /* Blood gush effect attached for 30 updates (+0x31c, FUN_0016fea0; counted down in FUN_0016adb0). */
    {"blood gush", 0x00170016u, 10, {0xc7, 0x87, 0x1c, 0x03, 0x00, 0x00, 0x1e, 0x00, 0x00, 0x00},
     {0xc7, 0x87, 0x1c, 0x03, 0x00, 0x00, 0x3c, 0x00, 0x00, 0x00}},
    /* AI brain age: FUN_001afab0 runs the brain tick FUN_001a8870
     * for every brain on every world update; it counts the age [brain+0x28] and runs the goal's
     * update, and goals do their periodic work when age % N == 0 (pedestrians re-decide, cower,
     * scatter, cull and fade out, followers re-path, ...). At 60 Hz each fired twice per second:
     * NPCs "rushed" in scripted scenes. Every divisor is doubled, so the same decisions happen per
     * game second (a 2N period at 60 updates/s). */
    AGE_DIV("age ManWeaponPile 10", 0x001c0748u, 0xb9, 10),
    AGE_DIV("age ObjectThrower 15", 0x001c0ec5u, 0xb9, 15),
    AGE_DIV("age ObjectThrower 45", 0x001c0f06u, 0xbf, 45),
    AGE_DIV("age ObjectThrower 5", 0x001c101eu, 0xb9, 5),
    AGE_DIV("age AreaWalker 7", 0x001c3da6u, 0xb9, 7),
    AGE_DIV("age PedReaction 30", 0x001c61e1u, 0xb9, 30),
    AGE_DIV("age goal_1c6cb0 300", 0x001c6cc0u, 0xbe, 300),
    AGE_DIV("age Pedestrian 90", 0x001c70edu, 0xbd, 90),
    AGE_DIV("age Pedestrian 20", 0x001c7559u, 0xb9, 20),
    AGE_DIV("age Peddler 30", 0x001c832cu, 0xb9, 30),
    AGE_DIV("age Grabbed 30", 0x001cb841u, 0xb9, 30),
    AGE_DIV("age Mounted 30", 0x001cbac6u, 0xb9, 30),
    AGE_DIV("age HelpRespond 30", 0x001cbd7eu, 0xbf, 30),
    AGE_DIV("age StandGround 30", 0x001cda43u, 0xbd, 30),
    AGE_DIV("age goal_1ce1d0 20", 0x001ce235u, 0xb9, 20),
    AGE_DIV("age Spectate 30", 0x001d1660u, 0xb9, 30),
    AGE_DIV("age Spectate 5", 0x001d1873u, 0xb9, 5),
    AGE_DIV("age FightBackOff 45", 0x001d23cau, 0xb9, 45),
    AGE_DIV("age SaveHuman 5", 0x001d2b97u, 0xb9, 5),
    AGE_DIV("age SaveHuman 3", 0x001d2d16u, 0xb9, 3),
    AGE_DIV("age ObjectPile 10", 0x001d3d52u, 0xb9, 10),
    AGE_DIV("age ObjectPile 30", 0x001d3e7du, 0xbb, 30),
    AGE_DIV("age GrabTarget 30", 0x001d426bu, 0xb9, 30),
    AGE_DIV("age goal_1d5d20 20", 0x001d5d8eu, 0xbe, 20),
    AGE_DIV("age FollowAndAttack 20", 0x001d641au, 0xb9, 20),
    AGE_DIV("age goal_1d68e0 20", 0x001d694eu, 0xbe, 20),
    AGE_DIV("age goal_1dade0 40", 0x001dadefu, 0xbe, 40),
    AGE_DIV("age Patrol 90", 0x001dd9c1u, 0xb9, 90),
    AGE_DIV("age Patrol 192", 0x001ddbd7u, 0xbd, 192),
    AGE_DIV("age goal_1e5ac0 45", 0x001e5ac9u, 0xbe, 45),
    AGE_DIV("age AddressPerson 30", 0x001e6846u, 0xb9, 30),
    AGE_DIV("age goal_1e7300 10", 0x001e7332u, 0xb9, 10),
    AGE_DIV("age Steal 30", 0x001e7ce1u, 0xb9, 30),
    AGE_DIV("age Riot 60", 0x001e9cc3u, 0xb9, 60),
    AGE_DIV("age Riot 90", 0x001e9d5cu, 0xb9, 90),
    AGE_DIV("age Scatter 90", 0x001eaab5u, 0xbf, 90),
    AGE_DIV("age Cower 90", 0x001eb5bfu, 0xbf, 90),
    AGE_DIV("age Cower 45", 0x001eb668u, 0xb9, 45),
    AGE_DIV("age Cower 45", 0x001eb6aau, 0xb9, 45),
    AGE_DIV("age goal_1f26d0 30", 0x001f2b39u, 0xbd, 30),
    AGE_DIV("age MoveToUseFlag 15", 0x001f3248u, 0xbf, 15),
    AGE_DIV("age DestroyCar 30", 0x001f4a5eu, 0xb9, 30),
    AGE_DIV("age FollowPlayer 30", 0x001f53d1u, 0xb9, 30),
    AGE_DIV("age TrackHuman 30", 0x001f5943u, 0xb9, 30),
    AGE_DIV("age TrackHuman 40", 0x001f596du, 0xbb, 40),
    AGE_DIV("age FollowFormation 6", 0x001f6065u, 0xb9, 6),
    AGE_DIV("age goal_1f64c0 10", 0x001f659du, 0xb9, 10),
    AGE_DIV("age AvoidEnemies 30", 0x001f895bu, 0xb9, 30),
    AGE_DIV("age goal_1f8cc0 30", 0x001f8d68u, 0xb9, 30),
    AGE_DIV("age Confront 15", 0x001f8e40u, 0xb9, 15),
    AGE_DIV("age Shopkeeper 10", 0x001fb894u, 0xb9, 10),
    AGE_DIV("age StationaryThrower 5", 0x001fe701u, 0xbf, 5),
    AGE_DIV("age BigThrower 5", 0x002062ddu, 0xbf, 5),
    AGE_DIV("age StationaryShooterA 30", 0x00208dcfu, 0xb9, 30),
    AGE_DIV("age LutherShooter 30", 0x0020938au, 0xb9, 30),
    AGE_DIV("age LutherShooter 3", 0x00209406u, 0xb9, 3),
    AGE_DIV("age StationaryShooterB 30", 0x0020a3f3u, 0xb9, 30),
    AGE_DIV("age HideAndSeek 30", 0x0020bf08u, 0xbf, 30),
    AGE_DIV("age goal_1e5da0 30", 0x001e5dceu, 0xbe, 30),
    AGE_DIV("age brain health 90", 0x001a888bu, 0xbf, 90),
    /* The age == 30 test (FUN_001a0e20: one second after creation). */
    {"age 30 test", 0x001a0e25u, 4, {0x83, 0x7e, 0x28, 0x1e}, {0x83, 0x7e, 0x28, 0x3c}},
    /* Periods kept in the goal: FollowAndDefend +0x32 = random(45, 75) and FollowFormation +0x37 =
     * random(2, 7), stored doubled; FollowObject +0x2c comes from the caller (two constructors). */
    {"FollowAndDefend gate", 0x001d5932u, 8, {CALL(0x001d5932u, RANDOM_RANGE), 0x88, 0x46, 0x32},
     {JMP(0x001d5932u, CAVE_FAD), 0x90, 0x90, 0x90}},
    {"FollowAndDefend cave", CAVE_FAD, 15, {0},
     {CALL(CAVE_FAD, RANDOM_RANGE), 0x02, 0xc0, 0x88, 0x46, 0x32, JMP(CAVE_FAD + 10u, 0x001d593au)}},
    {"FollowFormation gate", 0x001f0b0bu, 8, {CALL(0x001f0b0bu, RANDOM_RANGE), 0x88, 0x46, 0x37},
     {JMP(0x001f0b0bu, CAVE_FFORM), 0x90, 0x90, 0x90}},
    {"FollowFormation cave", CAVE_FFORM, 15, {0},
     {CALL(CAVE_FFORM, RANDOM_RANGE), 0x02, 0xc0, 0x88, 0x46, 0x37, JMP(CAVE_FFORM + 10u, 0x001f0b13u)}},
    {"FollowObject gate 1", 0x001f096cu, 6, {0x89, 0x48, 0x2c, 0xc2, 0x10, 0x00}, {JMP(0x001f096cu, CAVE_FOBJ1), 0x90}},
    {"FollowObject cave 1", CAVE_FOBJ1, 8, {0}, {0x01, 0xc9, 0x89, 0x48, 0x2c, 0xc2, 0x10, 0x00}},
    {"FollowObject gate 2", 0x001f5bdau, 8, {0xf3, 0x0f, 0x11, 0x40, 0x28, 0x89, 0x50, 0x2c},
     {JMP(0x001f5bdau, CAVE_FOBJ2), 0x90, 0x90, 0x90}},
    {"FollowObject cave 2", CAVE_FOBJ2, 15, {0},
     {0xf3, 0x0f, 0x11, 0x40, 0x28, 0x01, 0xd2, 0x89, 0x50, 0x2c, JMP(CAVE_FOBJ2 + 10u, 0x001f5be2u)}},
    /* Animation root rotation: the
     * human update FUN_0016adb0 takes the clip's root delta (character vtable +0x58 = FUN_001610a0,
     * records at 0x571e80 + anim * 0x464: a translation that is integrated with dt, and a rotation
     * quaternion per 1/30 s, the pose's bone 0 key) and FUN_00164f50 multiplies the rotation into the
     * character's facing once per world update. With char+0x250 == -1 it scales the angle by dt * 30
     * first; otherwise (scripted clips: cutscene walks, turns to marks, lying and carried bodies) the
     * quaternion is applied as it is: at 60 Hz every scripted turn would be twice as far per second.
     * A 60 Hz pair is the half-frame tick k + 0.5 and the whole tick k + 1 (the 30 Hz update): the
     * pose interpolates towards key k + 1 on the first and reaches it on the second, so the facing
     * has to turn the same way. Before the angle test (0x165097, no branch lands inside the 9 bytes)
     * a scripted clip's sample s goes through a cave: on the half-frame (odd) step it applies
     * h = (s + 1) / |s + 1| (half the angle about the same axis) and keeps h with the step count per
     * character slot (char+0x7a & 63); on the whole (even) step after it, s x conj(h), so the pair
     * turns exactly as far as the 30 Hz update also when the two samples differ (a loop or a clip
     * switch inside the pair); a whole step without its half step applies s. An earlier pairing
     * (the whole tick, then the half tick after it) turned one tick behind the pose: where a clip
     * re-roots (the root bone jumps while the clip turns the facing back by as much, invisible at
     * 30 Hz) lying, kneeling and carried bodies jumped for two ticks (l80_c7, l93_c5, l99_c7). The
     * angle test then sees the applied quaternion (the identity skips the rotation code).
     * w = min(w, 1) keeps acos defined. */
    {"root rotation sample gate", 0x00165097u, 9, {0x8b, 0x56, 0x1c, 0x52, CALL(0x0016509bu, 0x00036970u)},
     {JMP(0x00165097u, CAVE_RRPRE), 0x90, 0x90, 0x90, 0x90}},
    {"root rotation pairs", CAVE_RRPAIR, 40, {0},
     {0x83, 0xbb, 0x50, 0x02, 0x00, 0x00, 0xff, 0x0f, 0x84, 0x54, 0x01, 0x00, 0x00, 0x0f, 0xbf, 0x43, 0x7a, 0x83, 0xe0, 0x3f, 0xc1, 0xe0, 0x05, 0x05, 0x00, 0x42, 0x5d, 0x00, 0x8b, 0x0d, 0xfc, 0x25, 0x58, 0x00, 0x0f, 0x10, 0x46, 0x10, 0xf6, 0xc1}},
    {"root rotation pairs 2", CAVE_RRPAIR + 40u, 40, {0},
     {0x01, 0x74, 0x37, 0x0f, 0x10, 0x0d, 0x40, 0x0d, 0x01, 0x00, 0x0f, 0x58, 0xc1, 0x0f, 0x28, 0xc8, 0x0f, 0x59, 0xc9, 0x0f, 0x12, 0xd1, 0x0f, 0x58, 0xca, 0x0f, 0x28, 0xd1, 0x0f, 0xc6, 0xd2, 0x55, 0xf3, 0x0f, 0x58, 0xca, 0xf3, 0x0f, 0x51, 0xc9}},
    {"root rotation pairs 3", CAVE_RRPAIR + 80u, 40, {0},
     {0x0f, 0xc6, 0xc9, 0x00, 0x0f, 0x5e, 0xc1, 0x0f, 0x11, 0x00, 0x89, 0x48, 0x10, 0xe9, 0xfb, 0x00, 0x00, 0x00, 0x49, 0x39, 0x48, 0x10, 0x0f, 0x85, 0xf5, 0x00, 0x00, 0x00, 0xf3, 0x0f, 0x10, 0x20, 0xf3, 0x0f, 0x10, 0x68, 0x04, 0xf3, 0x0f, 0x10}},
    {"root rotation pairs 4", CAVE_RRPAIR + 120u, 40, {0},
     {0x70, 0x08, 0xf3, 0x0f, 0x10, 0x78, 0x0c, 0xf3, 0x0f, 0x10, 0x5e, 0x10, 0xf3, 0x0f, 0x59, 0xdc, 0xf3, 0x0f, 0x10, 0x4e, 0x14, 0xf3, 0x0f, 0x59, 0xcd, 0xf3, 0x0f, 0x58, 0xd9, 0xf3, 0x0f, 0x10, 0x4e, 0x18, 0xf3, 0x0f, 0x59, 0xce, 0xf3, 0x0f}},
    {"root rotation pairs 5", CAVE_RRPAIR + 160u, 40, {0},
     {0x58, 0xd9, 0xf3, 0x0f, 0x10, 0x4e, 0x1c, 0xf3, 0x0f, 0x59, 0xcf, 0xf3, 0x0f, 0x58, 0xd9, 0xf3, 0x0f, 0x5d, 0x1d, 0xc8, 0xff, 0x40, 0x00, 0xf3, 0x0f, 0x10, 0x46, 0x10, 0xf3, 0x0f, 0x59, 0xc7, 0xf3, 0x0f, 0x10, 0x4e, 0x1c, 0xf3, 0x0f, 0x59}},
    {"root rotation pairs 6", CAVE_RRPAIR + 200u, 40, {0},
     {0xcc, 0xf3, 0x0f, 0x5c, 0xc1, 0xf3, 0x0f, 0x10, 0x4e, 0x14, 0xf3, 0x0f, 0x59, 0xce, 0xf3, 0x0f, 0x5c, 0xc1, 0xf3, 0x0f, 0x10, 0x4e, 0x18, 0xf3, 0x0f, 0x59, 0xcd, 0xf3, 0x0f, 0x58, 0xc1, 0xf3, 0x0f, 0x11, 0x00, 0xf3, 0x0f, 0x10, 0x46, 0x14}},
    {"root rotation pairs 7", CAVE_RRPAIR + 240u, 40, {0},
     {0xf3, 0x0f, 0x59, 0xc7, 0xf3, 0x0f, 0x10, 0x4e, 0x1c, 0xf3, 0x0f, 0x59, 0xcd, 0xf3, 0x0f, 0x5c, 0xc1, 0xf3, 0x0f, 0x10, 0x4e, 0x18, 0xf3, 0x0f, 0x59, 0xcc, 0xf3, 0x0f, 0x5c, 0xc1, 0xf3, 0x0f, 0x10, 0x4e, 0x10, 0xf3, 0x0f, 0x59, 0xce, 0xf3}},
    {"root rotation pairs 8", CAVE_RRPAIR + 280u, 40, {0},
     {0x0f, 0x58, 0xc1, 0xf3, 0x0f, 0x11, 0x40, 0x04, 0xf3, 0x0f, 0x10, 0x46, 0x18, 0xf3, 0x0f, 0x59, 0xc7, 0xf3, 0x0f, 0x10, 0x4e, 0x1c, 0xf3, 0x0f, 0x59, 0xce, 0xf3, 0x0f, 0x5c, 0xc1, 0xf3, 0x0f, 0x10, 0x4e, 0x10, 0xf3, 0x0f, 0x59, 0xcd, 0xf3}},
    {"root rotation pairs 9", CAVE_RRPAIR + 320u, 37, {0},
     {0x0f, 0x5c, 0xc1, 0xf3, 0x0f, 0x10, 0x4e, 0x14, 0xf3, 0x0f, 0x59, 0xcc, 0xf3, 0x0f, 0x58, 0xc1, 0xf3, 0x0f, 0x11, 0x40, 0x08, 0xf3, 0x0f, 0x11, 0x58, 0x0c, 0x0f, 0x10, 0x00, 0x0f, 0x11, 0x46, 0x10, 0x8b, 0x56, 0x1c, 0x52}},
    /* tail: the replaced mov edx,[esi+0x1c]; push edx (above); then the small-turn cave below */
    {"root rotation pairs tail", CAVE_RRPAIR + 357u, 10, {0},
     {JMP(CAVE_RRPAIR + 357u, CAVE_RRSKIP), 0x90, 0x90, 0x90, 0x90, 0x90}},
    /* Small turns: after the acos (0x36970) of w the title skips the rotation when the angle
     * 2 acos(w) is exactly 0 (0x1650bb), and otherwise sends a scripted clip (char+0x250 != -1) to
     * 0x165123, which multiplies the quaternion into the facing as it is. A 30 Hz step of about
     * 0.07 degrees (idle and walking cutscene clips turn by such steps) has w 3 ulps below 1; its
     * halves h and s x conj(h) have w rounding to 1.0f, so the angle came out 0 and both halves
     * were dropped: the facing drifted by whole steps (l84_sw_mercy: Mercy 1.1 degrees off within
     * 10 s, then 0.13 -> 0.24 m off her 30 Hz place, walking hand in hand with Swan). A scripted
     * clip now goes to the multiply without the zero test; free movement (+0x250 == -1, the angle
     * scaled by dt x 30) keeps the title's path. Samples the title skips at 30 Hz (w exactly
     * 1.0f, still a few hundredths of a degree about z) are skipped on both ticks by the check
     * below, before the pair selector, so the pair turns exactly when the 30 Hz update does.
     * call 0x36970; cmp [ebx+0x250],-1; jne +5; jmp 0x1650a0; fstp st0; add esp,4; jmp 0x165123 */
    {"small turns cave", CAVE_RRSKIP, 29, {0},
     {CALL(CAVE_RRSKIP, 0x00036970u), 0x83, 0xbb, 0x50, 0x02, 0x00, 0x00, 0xff, 0x75, 0x05,
      JMP(CAVE_RRSKIP + 14u, 0x001650a0u), 0xdd, 0xd8, 0x83, 0xc4, 0x04, JMP(CAVE_RRSKIP + 24u, 0x00165123u)}},
    /* The angle test's gate lands here. A sample with w != 1.0f, or the whole tick of a slot whose
     * half tick kept h on the step before (the pair has to complete as s x conj(h) even when the
     * whole tick's sample is the identity: a clip switch inside the pair), goes to the pair selector;
     * any other sample with w == 1.0f (and free movement with it) takes the title's own path, which
     * skips it as the 30 Hz update does, and keeps no half. cmp dword [esi+0x1c],1.0f; jne pair;
     * cmp [ebx+0x250],-1; je title; eax = (slot & 63) x 32; ecx = step; odd: title;
     * [RR_CACHE + eax + 0x10] == step - 1: pair; title: mov edx,[esi+0x1c]; push edx;
     * call 0x36970; jmp 0x1650a0 */
    {"small turns check", CAVE_RRPRE, 40, {0},
     {0x81, 0x7e, 0x1c, B4(0x3f800000u), 0x0f, 0x85, B4(CAVE_RRSTALE - (CAVE_RRPRE + 13u)),
      0x83, 0xbb, 0x50, 0x02, 0x00, 0x00, 0xff, 0x74, 0x22, 0x0f, 0xbf, 0x43, 0x7a, 0x83, 0xe0, 0x3f,
      0xc1, 0xe0, 0x05, 0x8b, 0x0d, 0xfc, 0x25, 0x58, 0x00, 0xf6, 0xc1}},
    {"small turns check 2", CAVE_RRPRE + 40u, 30, {0},
     {0x01, 0x75, 0x0d, 0x49, 0x39, 0x88, B4(RR_CACHE + 0x10u), 0x0f, 0x84, B4(CAVE_RRSTALE - (CAVE_RRPRE + 56u)),
      0x8b, 0x56, 0x1c, 0x52, CALL(CAVE_RRPRE + 60u, 0x00036970u), JMP(CAVE_RRPRE + 65u, 0x001650a0u)}},
    /* Both ways into the pair selector pass a check first. Some scripted clips refresh their root
     * sample only on whole ticks (l80_c1: Cleon's push-ups; measured: every half tick's sample is
     * its whole tick's, bit for bit), so the half tick predicts the pair's turn from the step before.
     * That is close for a turn, but where the step before was a re-root (the facing jumps while the
     * root bone jumps back, -53.6 degrees in one 30 Hz step) the half tick turned the body half of
     * it again, 26.8 degrees out, and the whole tick back (the 30 Hz update after a re-root samples
     * the clip that follows, here no turn): each push-up swung him out and back for a frame, on runs
     * where the re-root fell on a whole tick. The whole tick keeps its sample's w and its step in
     * the slot's cache (+0x14, +0x18); a half tick whose sample has the same w as the whole tick on
     * the step before, and turns more than 20 degrees (|w| < cos 10 degrees: no turn of a body,
     * 600 degrees a second), reads no turn instead, and the whole tick applies its own sample.
     * Smaller repeated samples, and a re-root that is the half tick's own sample, are unchanged.
     * cmp [ebx+0x250],-1; je pair; eax = RR_CACHE + (slot & 63) x 32; ecx = step; edx = w;
     * even: [eax+0x14] = edx, [eax+0x18] = ecx, pair; odd: [eax+0x18] != step - 1: pair;
     * [eax+0x14] != edx: pair; |w| >= cos 10: pair; the sample = (0, 0, 0, 1); pair: jmp CAVE_RRPAIR */
    {"repeated re-root", CAVE_RRSTALE, 39, {0},
     {0x83, 0xbb, 0x50, 0x02, 0x00, 0x00, 0xff, 0x74, 0x50, 0x0f, 0xbf, 0x43, 0x7a, 0x83, 0xe0, 0x3f, 0xc1, 0xe0, 0x05,
      0x05, B4(RR_CACHE), 0x8b, 0x0d, 0xfc, 0x25, 0x58, 0x00, 0x8b, 0x56, 0x1c, 0xf6, 0xc1, 0x01, 0x75, 0x08, 0x89}},
    {"repeated re-root 2", CAVE_RRSTALE + 39u, 39, {0},
     {0x50, 0x14, 0x89, 0x48, 0x18, 0xeb, 0x2b, 0x49, 0x39, 0x48, 0x18, 0x75, 0x25, 0x39, 0x50, 0x14, 0x75, 0x20,
      0x81, 0xe2, 0xff, 0xff, 0xff, 0x7f, 0x81, 0xfa, B4(0x3f7c1c5cu), 0x73, 0x12, 0x31, 0xd2, 0x89, 0x56, 0x10,
      0x89, 0x56}},
    {"repeated re-root 3", CAVE_RRSTALE + 78u, 16, {0},
     {0x14, 0x89, 0x56, 0x18, 0xc7, 0x46, 0x1c, B4(0x3f800000u), JMP(CAVE_RRSTALE + 89u, CAVE_RRPAIR)}},
    /* The half-frame tick's sample: the pose sampler FUN_000180e0 reads bone 0's rotation key at
     * the track's cursor without interpolating (FUN_00015a10 at 0x182f9); the clip frame rounds
     * with + 0.25 ("clip frame" below), so on the half-frame tick k + 0.5 the cursor is still key k,
     * the turn the step before applied. The call (0x182ef, 15 bytes, no branch lands inside) goes
     * through a cave that passes the next key record when its frame (cursor frame +0xdc + its dt)
     * is at or before time x 30 + 0.75 (the time adds up 1/60 s steps in float: a half
     * frame can be just below k + 0.5) and it is not the track's last key (frame = duration x 30,
     * which no 30 Hz update samples: the clip restarts there). Whole frames read the cursor's key. */
    {"root key gate", 0x000182efu, 15, {0x8b, 0x0b, 0x8d, 0x44, 0x24, 0x28, 0x50, 0x83, 0xc1, 0x02, CALL(0x000182f9u, 0x00015a10u)},
     {JMP(0x000182efu, CAVE_ROOTKEY), 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90}},
    {"root key", CAVE_ROOTKEY, 40, {0},
     {0x8b, 0x0b, 0x0f, 0xb6, 0x41, 0x08, 0x85, 0xc0, 0x74, 0x2f, 0x80, 0x79, 0x10, 0x00, 0x74, 0x29, 0x0f, 0xb7, 0x16, 0x01, 0xd0, 0xf3, 0x0f, 0x2a, 0xc8, 0xf3, 0x0f, 0x10, 0x44, 0x24, 0x18, 0xf3, 0x0f, 0x58, 0x05, 0x74, 0x01, 0x41, 0x00, 0xf3}},
    {"root key 2", CAVE_ROOTKEY + 40u, 25, {0},
     {0x0f, 0x58, 0x05, 0xc0, 0xb1, 0x41, 0x00, 0x0f, 0x2f, 0xc8, 0x7a, 0x05, 0x77, 0x03, 0x83, 0xc1, 0x08, 0x8d, 0x44, 0x24, 0x28, 0x50, 0x83, 0xc1, 0x02}},
    {"root key tail", CAVE_ROOTKEY + 65u, 10, {0},
     {CALL(CAVE_ROOTKEY + 65u, 0x00015a10u), JMP(CAVE_ROOTKEY + 70u, 0x000182feu)}},
    {"identity quaternion", K_QUAT_ID, 16, {0}, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, B4(0x3f800000u)}},
    /* Turn-rate caps (sim60-polish T1): FUN_00149af0 (thiscall, no stack arguments, result in
     * st0) returns a character's maximum turn per world update in radians, from the table at
     * 0x45ca90 that Lua sets with CfgSetTurnRates (1.5 to 24 degrees per update: 45 to 720 degrees
     * per second at 30 Hz) or two constants. The human states add an acceleration of cap * f to
     * the turn speed +0x588 and clamp it to the cap once per world update, so at 60 Hz every turn
     * was twice as fast. The entry jumps to a wrapper that calls the body (with the replaced
     * prologue) and multiplies the result by 0.5 (0x410174): cap and acceleration per update
     * halve, the same degrees per second. The decay of +0x588 (x0.8 per update, Lua-set) is kept:
     * the steady turn speed per second is unchanged by it, only the ease-in of small corrections
     * settles in half the time. Other readers of the table (FUN_00149a10 from route planning,
     * 0x1527e0, 0x152930, 0x20fff1) keep the 30 Hz per-update values the planner was built on. */
    {"turn cap gate", 0x00149af0u, 6, {0x83, 0xec, 0x08, 0x56, 0x8b, 0xf1}, {JMP(0x00149af0u, CAVE_TURN), 0x90}},
    /* call body; fmul dword [0.5]; ret; body: sub esp,8; push esi; mov esi,ecx; jmp 0x149af6 */
    {"turn cap cave", CAVE_TURN, 23, {0},
     {CALL(CAVE_TURN, CAVE_TURN + 12u), 0xd8, 0x0d, B4(K_1_2), 0xc3,
      0x83, 0xec, 0x08, 0x56, 0x8b, 0xf1, JMP(CAVE_TURN + 18u, 0x00149af6u)}},
    /* Held-button test (sim60-polish T2): FUN_00069440(pad, mask) (cdecl, result in al) is true
     * once a button has been down for the last N = [0x458774] polls (CfgButtonHeldFrames(7)) of the
     * pad's 8-entry history (+0x1c, index +0x2c) and was up within it, i.e. exactly once per hold,
     * at the N-th poll. The pad is polled per world update, so at 60 Hz a hold was recognised after
     * 117 ms instead of 233 ms: Y and B presses of 7-13 frames gave the hold actions (0xb, 0xe) on
     * top of the press actions (measured). 2N polls do not fit the history, so the entry jumps to
     * a replacement that counts consecutive down polls in a byte per pad record and button bit
     * (HELD_COUNTS, zero page tail) and is true when the count reaches 2N: once per hold, after the
     * same 233 ms. Its only caller, the binding loop FUN_0006b460 (0x6b56f), tests each held
     * binding once per poll, before the tap bindings. On the poll that releases the button the
     * byte keeps the run length with bit 7 set (cleared on the next up poll, restarted by a press)
     * for the tap test below. */
    {"held gate", 0x00069440u, 6, {0x8b, 0x15, 0x74, 0x87, 0x45, 0x00}, {JMP(0x00069440u, CAVE_HELD), 0x90}},
    /* Tap test FUN_00069350(pad, mask) (cdecl, al; its only caller is the same loop, 0x6b7ac): true
     * on the poll that releases a button that was down for at most 6 polls (the history holds 8):
     * a B tap is the grab (action 0xd), B held for N polls the tackle (0xe). At 30 Hz every B press
     * is one of the two: a tap up to 200 ms, a hold from 233 ms. With the hold at 2N polls only, B
     * presses of 7-13 polls at 60 Hz (117-217 ms) gave neither: the grab "did nothing" (measured,
     * fix-weapon-heavy). The entry jumps to a replacement that, on a release, reads the run the held
     * counter kept and is true when it was shorter than 2N polls; without a counted run (a button
     * the held table does not test) it runs the title's own test. */
    {"tap gate", 0x00069350u, 7, {0x8b, 0x4c, 0x24, 0x04, 0x8b, 0x41, 0x2c}, {JMP(0x00069350u, CAVE_TAP), 0x90, 0x90}},
    /* held: ecx = pad; ebx = mask; edi = (pad - 0x4ac790 + bsf(mask)) & 0xff (counter index);
     * latest entry [ecx+0x1c+2*(idx&7)] down: previous entry down and no run-ended flag: count + 1
     * (capped at 127), else 1; al = count == 2 * [0x458774]. Latest up: previous down: flag the
     * count (bit 7), else clear it; al = 0. */
    {"held cave", CAVE_HELD, 40, {0},
     {0x8b, 0x4c, 0x24, 0x04, 0x53, 0x56, 0x57, 0x0f, 0xb7, 0x5c, 0x24, 0x14, 0x0f, 0xbc, 0xd3, 0x74,
      0x79, 0x8d, 0x7c, 0x11, 0x70, 0x81, 0xe7, 0xff, 0x00, 0x00, 0x00, 0x8b, 0x41, 0x2c, 0x89, 0xc2,
      0x83, 0xe2, 0x07, 0x0f, 0xb7, 0x74, 0x51, 0x1c}},
    {"held cave 2", CAVE_HELD + 40u, 40, {0},
     {0x21, 0xde, 0x39, 0xde, 0x75, 0x37, 0x48, 0x83, 0xe0, 0x07, 0x0f, 0xb7, 0x74, 0x41, 0x1c, 0x21,
      0xde, 0x0f, 0xb6, 0x87, 0x00, 0x0e, 0x01, 0x00, 0x39, 0xde, 0x75, 0x04, 0xa8, 0x80, 0x74, 0x02,
      0x31, 0xc0, 0x83, 0xf8, 0x7f, 0x83, 0xd0, 0x00}},
    {"held cave 3", CAVE_HELD + 80u, 40, {0},
     {0x88, 0x87, 0x00, 0x0e, 0x01, 0x00, 0x8b, 0x15, 0x74, 0x87, 0x45, 0x00, 0x01, 0xd2, 0x39, 0xd0,
      0x0f, 0x94, 0xc0, 0xeb, 0x27, 0x48, 0x83, 0xe0, 0x07, 0x0f, 0xb7, 0x74, 0x41, 0x1c, 0x0f, 0xb6,
      0x87, 0x00, 0x0e, 0x01, 0x00, 0x85, 0xde, 0x74}},
    {"held cave 4", CAVE_HELD + 120u, 24, {0},
     {0x0a, 0x0c, 0x80, 0x88, 0x87, 0x00, 0x0e, 0x01, 0x00, 0xeb, 0x07, 0xc6, 0x87, 0x00, 0x0e, 0x01,
      0x00, 0x00, 0x31, 0xc0, 0x5f, 0x5e, 0x5b, 0xc3}},
    /* tap: latest entry up and previous down for the mask, else 0; counter flagged with a run of
     * 1..127: al = run < 2 * [0x458774]; otherwise replay the replaced prologue and continue in the
     * title's test at 0x69357. */
    {"tap cave", CAVE_TAP, 40, {0},
     {0x8b, 0x4c, 0x24, 0x04, 0x8b, 0x41, 0x2c, 0x0f, 0xb7, 0x54, 0x41, 0x1c, 0x56, 0x57, 0x8b, 0x74,
      0x24, 0x10, 0x85, 0xd6, 0x75, 0x3b, 0x8d, 0x50, 0xff, 0x83, 0xe2, 0x07, 0x0f, 0xb7, 0x54, 0x51,
      0x1c, 0x85, 0xd6, 0x74, 0x2c, 0x0f, 0xbc, 0xd6}},
    {"tap cave 2", CAVE_TAP + 40u, 40, {0},
     {0x8d, 0x7c, 0x11, 0x70, 0x81, 0xe7, 0xff, 0x00, 0x00, 0x00, 0x0f, 0xb6, 0x97, 0x00, 0x0e, 0x01,
      0x00, 0x84, 0xd2, 0x79, 0x19, 0x83, 0xe2, 0x7f, 0x74, 0x14, 0xa1, 0x74, 0x87, 0x45, 0x00, 0x01,
      0xc0, 0x39, 0xc2, 0x0f, 0x92, 0xc0, 0x5f, 0x5e}},
    {"tap cave 3", CAVE_TAP + 80u, 20, {0},
     {0xc3, 0x31, 0xc0, 0x5f, 0x5e, 0xc3, 0x5f, 0x5e, 0x8b, 0x4c, 0x24, 0x04, 0x8b, 0x41, 0x2c, JMP(CAVE_TAP + 95u, 0x00069357u)}},
    /* Weapon hit spheres (fix-weapon-heavy): a held weapon's attack calls FUN_00162370(human, N),
     * which adds spheres along the weapon (FUN_0016ce20) to the attacker's collision body (human
     * vtable +0x74) and sets their lifetime body+0xb0 = N + 1; the collision update counts it down
     * once per world update and drops the spheres at 0. Hits are swept sphere tests between two
     * updates (FUN_00251130 from the human update), so only the part of the swing inside the
     * lifetime can hit: 6 updates = 200 ms at 30 Hz, but only 100 ms with --sim60, the first half
     * of the arc. A bat's heavy swing (move 0x24) then ended before reaching an enemy in front
     * (measured: hit spheres present at 7125-7135 at 30 Hz, 7123-7128 with --sim60, same path per
     * second) and downed enemies, low in the arc, were never hit. The store
     * `mov eax,[esp+0x3c]; inc eax; mov [edi+0xb0],eax` jumps to a cave that stores 2 x (N + 1). */
    {"hit life gate", 0x001623a8u, 11, {0x8b, 0x44, 0x24, 0x3c, 0x40, 0x89, 0x87, 0xb0, 0x00, 0x00, 0x00},
     {JMP(0x001623a8u, CAVE_HITLIFE), 0x90, 0x90, 0x90, 0x90, 0x90, 0x90}},
    /* mov eax,[esp+0x3c]; lea eax,[eax+eax+2]; mov [edi+0xb0],eax; jmp 0x1623b3 */
    {"hit life cave", CAVE_HITLIFE, 19, {0},
     {0x8b, 0x44, 0x24, 0x3c, 0x8d, 0x44, 0x00, 0x02, 0x89, 0x87, 0xb0, 0x00, 0x00, 0x00, JMP(CAVE_HITLIFE + 14u, 0x001623b3u)}},
    /* Stealth walk (fix-weapon-heavy): in stealth the state dispatcher (0x1801a1) keeps the walk
     * state (table 0x45d390 entry 4) only while the character's current speed is at least
     * FUN_0013fa40() x 0.25 (the walk speed, 1.73); else it falls back to stealth idle (0x182510 ->
     * 0x17f860), which resets the speed. The speed ramps up by 0.8 per update at 30 Hz but 0.4 at
     * 60 Hz (dt-scaled), so the first 60 Hz walk update was always below 0.43: walk one update,
     * idle ten, and the character stood still (measured 4.0 units in 2.3 s at 30 Hz, 0.09 with
     * --sim60). The threshold is 0.125 x the walk speed, which the first 60 Hz step reaches. */
    {"stealth walk threshold", 0x00180453u, 6, {0xd8, 0x0d, B4(K_1_4)}, {0xd8, 0x0d, B4(K_1_8)}},
    /* Hit recovery (human update, 0x16b02c..0x16b06a): while the speed multiplier +0x35c (gait
     * speeds and the run cycle; 1.0 at creation, 0.65 in a recovery state after a hit) is below 1,
     * it is multiplied by 1.002 (0x42e938) once per world update and clamped to 1: 0.65 -> 1 in
     * 216 updates, 7.2 s at 30 Hz but 3.6 s at 60 Hz. sqrt(1.002) per update keeps the 7.2 s. */
    OPERAND("hit recovery rate", 0x0016b045u, 0xf3, 0x0f, 0x59, 0x0d, 0x0042e938u, K_RECOVER),
    {"hit recovery constant", K_RECOVER, 4, {0, 0, 0, 0}, {B4(F_RECOVER)}},
    /* Climb pop: the pose sampler FUN_000180e0 samples a clip at
     * cursor time +0x18 x 30, linear between keys; the whole-frame counter +0x1c (rounded time x 30,
     * FUN_00015890) fires the clip's events (FUN_00013d70) when base +0x128 + counter reaches their
     * frame. The climb clips (gen_climb_wall_stand_p2 and three more, the only ones with an event of
     * type 0x40) jump the hips 1.35-2.55 m between key 0 and key 1 and cancel it with that event, an
     * actor offset teleport at frame 1. At 30 Hz the sample time is a whole frame; at 60 Hz the tick
     * between the keys drew the hips half way across the jump: the climber popped about a metre
     * (out of place, into a wall or another light) for one frame on every climb. The load of the
     * sample time jumps to a cave that keeps time x 30 except when the next whole frame carries a
     * 0x40 event: then it samples at the counter, the same key the teleport has (or has not yet)
     * been applied for. */
    {"anim snap gate", 0x00018104u, 16,
     {0xf3, 0x0f, 0x10, 0x45, 0x18, 0x8b, 0x55, 0x04, 0xf3, 0x0f, 0x59, 0x05, B4(K_30)},
     {JMP(0x00018104u, CAVE_ANIMSNAP), 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90}},
    /* movss xmm0,[ebp+0x18]; mov edx,[ebp+4] (clip); mulss xmm0,[30.0]; push ebx/esi/edi/ecx;
     * movzx ebx,word [edx+0x1a] (events); test ebx,ebx; jz done; esi = [edx+0x1c] + word [edx+0x10]
     * + word [edx+0x12] + [edx+0x14] (event list); ecx = trunc(xmm0) + 1 + word [ebp+0x128] */
    {"anim snap cave", CAVE_ANIMSNAP, 40, {0},
     {0xf3, 0x0f, 0x10, 0x45, 0x18, 0x8b, 0x55, 0x04, 0xf3, 0x0f, 0x59, 0x05, B4(K_30), 0x53, 0x56, 0x57, 0x51,
      0x0f, 0xb7, 0x5a, 0x1a, 0x85, 0xdb, 0x74, 0x3e, 0x8b, 0x72, 0x1c, 0x0f, 0xb7, 0x7a, 0x10, 0x01, 0xfe,
      0x0f, 0xb7, 0x7a}},
    /* loop: cmp word [esi+2],0x40; jne next; movzx edi,word [esi]; cmp edi,ecx; jne next;
     * movzx edi,word [ebp+0x1c]; cvtsi2ss xmm0,edi (the counter); jmp done */
    {"anim snap cave 2", CAVE_ANIMSNAP + 40u, 40, {0},
     {0x12, 0x01, 0xfe, 0x03, 0x72, 0x14, 0xf3, 0x0f, 0x2c, 0xc8, 0x41, 0x0f, 0xb7, 0xbd, 0x28, 0x01, 0x00, 0x00,
      0x01, 0xf9, 0x66, 0x83, 0x7e, 0x02, 0x40, 0x75, 0x11, 0x0f, 0xb7, 0x3e, 0x39, 0xcf, 0x75, 0x0a, 0x0f, 0xb7,
      0x7d, 0x1c, 0xf3, 0x0f}},
    /* next: add esi,0x18; dec ebx; jnz loop; done: pop ecx/edi/esi/ebx; jmp 0x18114 */
    {"anim snap cave 3", CAVE_ANIMSNAP + 80u, 19, {0},
     {0x2a, 0xc7, 0xeb, 0x06, 0x83, 0xc6, 0x18, 0x4b, 0x75, 0xe2, 0x59, 0x5f, 0x5e, 0x5b,
      JMP(CAVE_ANIMSNAP + 94u, 0x00018114u)}},
    /* Ground pops: the sampler interpolates each track between its
     * cursor key and the next, rotations with FUN_00018070 and the two position tracks with
     * FUN_00015f90 (cdecl: key record, out, key frame, time x 30; fraction (time x 30 - frame) /
     * dt of record + 8). The cursors advance with the whole-frame counter, and that is rounded
     * (trunc(time x 30 + 0.5), FUN_00015890), so on a 60 Hz tick half way to a key the cursor
     * already sits on that key: the fraction is -0.5 / dt, the pose extrapolated backwards along
     * the next interval. Where the motion turns at that key (a body hitting the floor, a limb
     * bouncing, the end of a stomp) the extrapolation drew a pose no key holds for one frame;
     * a 30 Hz tick is a whole frame and always at or after its key. Both functions are called
     * only by the sampler; their entries call a check that, when the key frame lies after the
     * time and the key is not the first of its track (dt byte != 0), passes the previous record
     * and its frame (frame - dt): the interval the time falls in. Climb snaps sample at the
     * counter, never before the key, and are left alone. */
    {"key interval gate rotation", 0x00018070u, 8, {0x83, 0xec, 0x20, 0x0f, 0xb7, 0x4c, 0x24, 0x2c},
     {JMP(0x00018070u, CAVE_KEYSEG + 0x30u), 0x90, 0x90, 0x90}},
    {"key interval gate position", 0x00015f90u, 7, {0x83, 0xec, 0x20, 0x8b, 0x44, 0x24, 0x24},
     {JMP(0x00015f90u, CAVE_KEYSEG + 0x50u), 0x90, 0x90}},
    /* check (called at the entry: record [esp+8], frame [esp+0x10], time x 30 [esp+0x14]):
     * movzx ecx,word [esp+0x10]; mov eax,[esp+8]; movzx edx,byte [eax] (dt into this key);
     * test edx,edx; jz ret; push ecx; fild dword [esp]; pop ecx; fcomp dword [esp+0x14];
     * fnstsw ax; sahf; jbe ret (frame <= time, or unordered) */
    {"key interval check", CAVE_KEYSEG, 30, {0},
     {0x0f, 0xb7, 0x4c, 0x24, 0x10, 0x8b, 0x44, 0x24, 0x08, 0x0f, 0xb6, 0x10, 0x85, 0xd2, 0x74, 0x19,
      0x51, 0xdb, 0x04, 0x24, 0x59, 0xd8, 0x5c, 0x24, 0x14, 0xdf, 0xe0, 0x9e, 0x76, 0x0b}},
    /* sub dword [esp+8],8 (previous record); sub ecx,edx; mov [esp+0x10],ecx (its frame); ret */
    {"key interval check 2", CAVE_KEYSEG + 30u, 12, {0},
     {0x83, 0x6c, 0x24, 0x08, 0x08, 0x29, 0xd1, 0x89, 0x4c, 0x24, 0x10, 0xc3}},
    /* call check; the replaced sub esp,0x20; movzx ecx,word [esp+0x2c]; jmp 0x18078 */
    {"key interval rotation", CAVE_KEYSEG + 0x30u, 18, {0},
     {CALL(CAVE_KEYSEG + 0x30u, CAVE_KEYSEG), 0x83, 0xec, 0x20, 0x0f, 0xb7, 0x4c, 0x24, 0x2c,
      JMP(CAVE_KEYSEG + 0x3du, 0x00018078u)}},
    /* call check; the replaced sub esp,0x20; mov eax,[esp+0x24]; jmp 0x15f97 */
    {"key interval position", CAVE_KEYSEG + 0x50u, 17, {0},
     {CALL(CAVE_KEYSEG + 0x50u, CAVE_KEYSEG), 0x83, 0xec, 0x20, 0x8b, 0x44, 0x24, 0x24,
      JMP(CAVE_KEYSEG + 0x5cu, 0x00015f97u)}},
    /* Scene keyframe players: FUN_0026f1a0 advances a scene track (the
     * scene camera, scene actors and scene objects, e.g. the bottle or bat a cutscene character
     * holds, which follows its own keys in the scene, not the hand's bone) by dt and moves its key
     * cursors (FUN_0026e890) at the whole frame ftol((time + dt) x 30 + 0.5), i.e. rounded. At
     * 30 Hz the time is a whole frame; on a 60 Hz tick half way to a key the rounded frame already
     * sits on that key and the fraction is -0.5: the prop (or camera) was drawn extrapolated
     * backwards along the next interval, off the hand that the character's own sampler (key interval
     * patch above) interpolates. + 0.25 instead of + 0.5 (fadds [0.25]) keeps the half-frame tick in
     * the interval it falls in; whole frames (float error well below 0.25) are unchanged. The end
     * frame two instructions later keeps + 0.5, so clips end on the same tick as at 30 Hz. */
    {"scene key frame", 0x0026f1b4u, 6, {0xd8, 0x05, B4(K_1_2)}, {0xd8, 0x05, B4(K_1_4)}},
    /* Scene track cuts: a scene cuts by a jump between two adjacent key frames, which a 30 Hz tick
     * never samples between. With the cursor frame above, a 60 Hz tick half way through such a jump
     * interpolated it: the scene camera stood half way between two shots for one frame (before it,
     * the rounded cursor extrapolated the frame before a cut half a jump the other way). The game
     * already holds the first key across a cut that turns the camera (the quaternion test of
     * FUN_0026e890's camera tracks), not across a cut that only moves it. The position fraction
     * (0x26ef0f: (time - key0) / (key1 - key0), stored at [esp+4]) jumps to a cave that keeps
     * fraction 0 when the interval is one frame long, the jump is over 0.5 units and over 4 x the
     * next interval's speed (or it is the track's last interval); anything else is interpolated as
     * before. Cave (215 bytes): the replaced fraction in xmm1; push eax/ecx/edx; eax = [esi+0x28]
     * (key0), ecx = [esi+0x2c] (key1); frames (u16 at +0) differ by 1? d01^2 = |key1.p - key0.p|^2
     * (floats at +4) > 0.25 ([0x41b1c0])? key2 = key1 + 16 below the end [esi+0x30]? (else snap)
     * d12^2 / (frame2 - frame1)^2 x 16 ([0x41ac0c]) < d01^2: snap (xorps xmm1,xmm1); pop; movss
     * [esp+4],xmm1; jmp 0x26ef26. xmm2-xmm4 are reloaded after it. */
    {"scene cut gate", 0x0026ef0fu, 23,
     {0xf3, 0x0f, 0x10, 0x4e, 0x10, 0xf3, 0x0f, 0x5c, 0xcb, 0xf3, 0x0f, 0x5c, 0xd3, 0xf3, 0x0f, 0x5e, 0xca,
      0xf3, 0x0f, 0x11, 0x4c, 0x24, 0x04},
     {JMP(0x0026ef0fu, CAVE_CAMCUT), 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90,
      0x90, 0x90, 0x90, 0x90, 0x90}},
    {"scene cut cave", CAVE_CAMCUT + 0u, 40, {0},
     {0xf3, 0x0f, 0x10, 0x4e, 0x10, 0xf3, 0x0f, 0x5c, 0xcb, 0xf3, 0x0f, 0x5c, 0xd3, 0xf3, 0x0f, 0x5e, 0xca, 0x50, 0x51, 0x52, 0x8b, 0x46, 0x28, 0x8b, 0x4e, 0x2c, 0x0f, 0xb7, 0x11, 0x0f, 0xb7, 0x00, 0x29, 0xc2, 0x83, 0xfa, 0x01, 0x0f, 0x85, 0x9e}},
    {"scene cut cave 2", CAVE_CAMCUT + 40u, 40, {0},
     {0x00, 0x00, 0x00, 0x8b, 0x46, 0x28, 0xf3, 0x0f, 0x10, 0x51, 0x04, 0xf3, 0x0f, 0x5c, 0x50, 0x04, 0xf3, 0x0f, 0x59, 0xd2, 0xf3, 0x0f, 0x10, 0x59, 0x08, 0xf3, 0x0f, 0x5c, 0x58, 0x08, 0xf3, 0x0f, 0x59, 0xdb, 0xf3, 0x0f, 0x58, 0xd3, 0xf3, 0x0f}},
    {"scene cut cave 3", CAVE_CAMCUT + 80u, 40, {0},
     {0x10, 0x59, 0x0c, 0xf3, 0x0f, 0x5c, 0x58, 0x0c, 0xf3, 0x0f, 0x59, 0xdb, 0xf3, 0x0f, 0x58, 0xd3, 0x0f, 0x2f, 0x15, 0xc0, 0xb1, 0x41, 0x00, 0x76, 0x60, 0x8d, 0x51, 0x10, 0x3b, 0x56, 0x30, 0x73, 0x55, 0xf3, 0x0f, 0x10, 0x5a, 0x04, 0xf3, 0x0f}},
    {"scene cut cave 4", CAVE_CAMCUT + 120u, 40, {0},
     {0x5c, 0x59, 0x04, 0xf3, 0x0f, 0x59, 0xdb, 0xf3, 0x0f, 0x10, 0x62, 0x08, 0xf3, 0x0f, 0x5c, 0x61, 0x08, 0xf3, 0x0f, 0x59, 0xe4, 0xf3, 0x0f, 0x58, 0xdc, 0xf3, 0x0f, 0x10, 0x62, 0x0c, 0xf3, 0x0f, 0x5c, 0x61, 0x0c, 0xf3, 0x0f, 0x59, 0xe4, 0xf3}},
    {"scene cut cave 5", CAVE_CAMCUT + 160u, 40, {0},
     {0x0f, 0x58, 0xdc, 0x0f, 0xb7, 0x02, 0x0f, 0xb7, 0x11, 0x29, 0xd0, 0x7e, 0x19, 0xf3, 0x0f, 0x2a, 0xe0, 0xf3, 0x0f, 0x59, 0xe4, 0xf3, 0x0f, 0x5e, 0xdc, 0xf3, 0x0f, 0x59, 0x1d, 0x0c, 0xac, 0x41, 0x00, 0x0f, 0x2f, 0xd3, 0x76, 0x03, 0x0f, 0x57}},
    {"scene cut cave 6", CAVE_CAMCUT + 200u, 15, {0},
     {0xc9, 0x5a, 0x59, 0x58, 0xf3, 0x0f, 0x11, 0x4c, 0x24, 0x04, 0xe9, 0x4f, 0xa3, 0xc9, 0xff}},
    /* The characters' clip player FUN_00015890 (every skeletal clip: walk cycles, fights, the
     * cutscene performances) has the same rounding: a clip ended, and a looping or chained clip
     * restarted, one 60 Hz tick before its last frame, so a character ran 1/60 s further ahead of
     * the scene's tracks with every clip restart (measured: a looping scene's gun one more frame
     * behind its holder's hand per loop, l55_rem_smash; 30 Hz: none). + 0.25 here too: the cursor
     * frame is the 30 Hz one on whole frames and the frame before on half frames (the key interval
     * check above then finds the time inside its interval); the end frame keeps + 0.5. */
    {"clip frame", 0x000158a4u, 6, {0xd8, 0x05, B4(K_1_2)}, {0xd8, 0x05, B4(K_1_4)}},
};
const int sim60_count = (int)(sizeof sim60_table / sizeof sim60_table[0]);

/* AI clocks (the ally-AI divisor scan):
 * periodic checks `counter % N == 0` on the brain age (+0x28) or on a goal's own update counter
 * (+0x18, incremented at the top of its update: Fight 0x1d10cd, HTLDefenseFight 0x1e1660,
 * HTLOffenseFight 0x1e1f90), both +1 per world update, that the main table does not cover. At
 * 60 Hz each ran twice per second (the Fight goal re-validated its target every 0.5 s, MoveMelee
 * re-pathed twice as often, Wounded and Backoff re-decided twice as often). The divisor (`mov r32,
 * N` before the div) becomes 2N; quotients are not used. Applied as a whole after sim60_table
 * unless --no-sim60-ai-clocks (A/B). */
const Sim60Patch sim60_ai_table[] = {
    AGE_DIV("Fight target check 30", 0x001d11e3u, 0xb9, 30),
    AGE_DIV("HTLDefenseFight 30", 0x001e190du, 0xb9, 30),
    AGE_DIV("HTLOffenseFight 30", 0x001e2245u, 0xb9, 30),
    AGE_DIV("MoveMelee re-path 30", 0x002106a0u, 0xb9, 30),   /* (slot + age) % 30 */
    AGE_DIV("Wounded 10", 0x001cac28u, 0xbe, 10),
    AGE_DIV("Wounded 15", 0x001cac5fu, 0xb9, 15),
    AGE_DIV("brain stance 5", 0x001a9878u, 0xb9, 5),           /* FUN_001a9870 */
    AGE_DIV("brain 44", 0x001ad2feu, 0xb9, 44),                /* brain state FUN_001ad230 */
    AGE_DIV("brain 5", 0x001ad37cu, 0xb9, 5),
    AGE_DIV("ped 20", 0x001c3539u, 0xbf, 20),                  /* FUN_001c3520 */
    AGE_DIV("brain state 2, 30", 0x001d50c1u, 0xb9, 30),       /* FUN_001d50a0 */
    AGE_DIV("brain state 3, 3", 0x001d6ee7u, 0xbe, 3),         /* FUN_001d6ec0 */
    AGE_DIV("ThrowObject 30", 0x001e7fc1u, 0xbf, 30),
    AGE_DIV("Scout 45", 0x001ed0a5u, 0xb9, 45),
    AGE_DIV("Backoff 3", 0x001ee5a5u, 0xb9, 3),
    AGE_DIV("goal_1f26d0 120", 0x001f26fdu, 0xb9, 120),
    AGE_DIV("player brain 10", 0x0021678bu, 0xbf, 10),         /* FUN_00216770 */
    AGE_DIV("player brain 20", 0x00216854u, 0xb9, 20),
    AGE_DIV("player brain 10 b", 0x00216a89u, 0xb9, 10),
    AGE_DIV("brain gang count 300", 0x00216b66u, 0xb9, 300),   /* FUN_00216b20 */
    AGE_DIV("brain 40", 0x00216c68u, 0xb9, 40),
    AGE_DIV("brain scan 13", 0x00216cbeu, 0xb9, 13),
    /* Blocking goal update FUN_001caff0 (once per world update): while the blocker's attacker is in an
     * attack or grab action aimed at it (FUN_0017ad00 / FUN_0017ab70), it rolls rand(100) < its
     * counter chance (FUN_00140920) on every update and counter-attacks on a success (action 3). At
     * 60 Hz that was twice the rolls per attack: enemies countered the player's punches more often.
     * The roll's entry (0x1cb14a: mov al,[esi+0x15]; test al,al) jumps to a cave that skips the roll
     * on odd steps as a failed roll (0x1cb114, keep blocking) and replays the test otherwise. The
     * guard-raised count +0x17 (cmp al,5 at 0x1cb000: clears human+0xb8 bit 0x800 after 5 updates)
     * becomes 10. */
    {"Blocking counter gate", 0x001cb14au, 5, {0x8a, 0x46, 0x15, 0x84, 0xc0}, {JMP(0x001cb14au, CAVE_COUNTER)}},
    {"Blocking counter cave", CAVE_COUNTER, 23, {0},
     {TEST_STEP_ODD, 0x0f, 0x85, B4(0x001cb114u - (CAVE_COUNTER + 13u)), 0x8a, 0x46, 0x15, 0x84, 0xc0,
      JMP(CAVE_COUNTER + 18u, 0x001cb14fu)}},
    {"Blocking guard count", 0x001cb000u, 2, {0x3c, 0x05}, {0x3c, 0x0a}},
};
const int sim60_ai_count = (int)(sizeof sim60_ai_table / sizeof sim60_ai_table[0]);

/* Appends "s" to the report, keeping it NUL-terminated and within cap. */
static void put(char *buf, size_t cap, size_t *len, const char *s) {
    if (*len + 1 >= cap) return;
    int n = snprintf(buf + *len, cap - *len, "%s", s);
    if (n > 0) *len += (size_t)n < cap - *len ? (size_t)n : cap - *len - 1;
}

static int patch_matches(const Sim60Patch *p, intptr_t bias) {
    if (!p->len || p->len > SIM60_BYTES_MAX) return 0;
    return !memcmp((const void *)(uintptr_t)(p->va + bias), p->orig, p->len);
}

int sim60_apply(const Sim60Patch *t, int n, int enabled, intptr_t bias, char *report, size_t cap) {
    size_t len = 0;
    if (!cap) return 0;
    report[0] = 0;
    if (!enabled) {
        put(report, cap, &len, "[sim60] off: the world updates 30 times a second (--sim60: experimental 60 Hz world)");
        return 0;
    }
    char list[16384] = "";
    size_t llen = 0;
    int bad = 0;
    for (int i = 0; i < n; i++) {
        if (patch_matches(&t[i], bias)) continue;
        char item[64];
        snprintf(item, sizeof item, "%s%s (%08x)", bad++ ? ", " : "", t[i].name, t[i].va);
        put(list, sizeof list, &llen, item);
    }
    if (bad) {
        put(report, cap, &len, "[sim60] applied: none; skipped: ");
        put(report, cap, &len, list);
        put(report, cap, &len, " (signature mismatch: nothing written, the world stays at 30 Hz)");
        return 0;
    }
    /* Diagnostic: XBRUN_SIM60_SKIP="prefix,prefix" leaves entries whose name starts with one of
     * them unwritten (bisecting a 60 Hz difference; caves of a skipped gate are then unused). */
    const char *skip = getenv("XBRUN_SIM60_SKIP");
    for (int i = 0; i < n; i++) {
        int skipped = 0;
        for (const char *q = skip; q && *q && !skipped;) {
            size_t k = strcspn(q, ",");
            skipped = k && !strncmp(t[i].name, q, k);
            q += k + (q[k] == ',');
        }
        if (skipped) {
            printf("[sim60] diagnostic: %s not applied (XBRUN_SIM60_SKIP)\n", t[i].name);
            continue;
        }
        memcpy((void *)(uintptr_t)(t[i].va + bias), t[i].repl, t[i].len);
        char item[64];
        snprintf(item, sizeof item, "%s%s (%08x)", i ? ", " : "", t[i].name, t[i].va);
        put(list, sizeof list, &llen, item);
    }
    /* A list longer than the report cuts the list (ending in "...") so the summary stays. */
    static const char head[] = "[sim60] applied: ", tail[] = "; skipped: none", more[] = " ...";
    put(report, cap, &len, head);
    size_t room = cap > len + sizeof tail ? cap - len - sizeof tail : 0;
    if (n && llen > room && room >= sizeof more) {
        list[room - (sizeof more - 1)] = 0;
        put(report, cap, &len, list);
        put(report, cap, &len, more);
    } else {
        put(report, cap, &len, n ? list : "none");
    }
    put(report, cap, &len, tail);
    return n;
}

int hle_sim60_ai_clocks = 1;

int sim60_parse_arg(const char *arg, int *enabled) {
    if (!strcmp(arg, "--sim60")) { *enabled = 1; return 1; }
    if (!strcmp(arg, "--no-sim60")) { *enabled = 0; return 1; }
    if (!strcmp(arg, "--no-sim60-ai-clocks")) { hle_sim60_ai_clocks = 0; return 1; }
    if (!strcmp(arg, "--sim60-ai-clocks")) { hle_sim60_ai_clocks = 1; return 1; }
    return 0;
}

int hle_sim60_active;

int hle_sim60_install(int enabled) {
    char report[16384];
    int n = sim60_apply(sim60_table, sim60_count, enabled, 0, report, sizeof report);
    printf("%s\n", report);
    hle_sim60_active = n > 0;
    if (hle_sim60_active) {   /* the AI clocks only on a 60 Hz world */
        if (!hle_sim60_ai_clocks) printf("[sim60] AI clocks: off (--no-sim60-ai-clocks)\n");
        else {
            sim60_apply(sim60_ai_table, sim60_ai_count, 1, 0, report, sizeof report);
            printf("[sim60] AI clocks %s\n", report + 8);
        }
    }
    return hle_sim60_active;
}

/* Camera shake scale. The shake's final offset (FUN_00037330 0x376c7: movss xmm0,[esp+0xc] is the
 * summed intensity the offset's three components are multiplied by at 0x376ec/0x37700/0x37714)
 * is multiplied by SCALE by a cave that reloads it and runs mulss with a constant. The rumble
 * strength (+0x1c0) and the shake timers are not touched. */
#define K_CAMSHAKE_SCALE 0x00010fc0u
#define CAVE_CAMSHAKE 0x00010fd0u
#define CAMSHAKE_SITE 0x000376c7u

int camshake_parse_arg(int argc, char **argv, int *i, float *scale) {
    if (strcmp(argv[*i], "--camera-shake")) return 0;
    if (*i + 1 >= argc) return -1;
    char *end;
    double v = strtod(argv[*i + 1], &end);
    if (end == argv[*i + 1] || *end || !(v >= CAMSHAKE_MIN && v <= CAMSHAKE_MAX)) return -1;
    *scale = (float)v;
    (*i)++;
    return 1;
}

int camshake_apply(float scale, intptr_t bias, char *report, size_t cap) {
    if (scale == 1.0f) { snprintf(report, cap, "[camshake] 1 (as shipped, nothing written)"); return 0; }
    uint32_t bits;
    memcpy(&bits, &scale, 4);
    const Sim60Patch t[] = {
        {"camera shake gate", CAMSHAKE_SITE, 6, {0xf3, 0x0f, 0x10, 0x44, 0x24, 0x0c}, {JMP(CAMSHAKE_SITE, CAVE_CAMSHAKE), 0x90}},
        {"camera shake cave", CAVE_CAMSHAKE, 19, {0},
         {0xf3, 0x0f, 0x10, 0x44, 0x24, 0x0c, 0xf3, 0x0f, 0x59, 0x05, B4(K_CAMSHAKE_SCALE), JMP(CAVE_CAMSHAKE + 14u, 0x000376cdu)}},
        {"camera shake scale", K_CAMSHAKE_SCALE, 4, {0}, {B4(bits)}},
    };
    char r[1024];
    int n = sim60_apply(t, 3, 1, bias, r, sizeof r);
    if (n) snprintf(report, cap, "[camshake] scale %.3g applied", (double)scale);
    else snprintf(report, cap, "[camshake] scale %.3g not applied (signature mismatch, nothing written)", (double)scale);
    return n;
}

int hle_camshake_install(float scale) {
    char report[1100];
    int n = camshake_apply(scale, 0, report, sizeof report);
    printf("%s\n", report);
    return n;
}
