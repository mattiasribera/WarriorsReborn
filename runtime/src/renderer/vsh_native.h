/* Vertex-program translator: one guest vertex program, decoded
 * (src/vsh.h VshProgram), becomes one native SPIR-V compute shader that does what
 * shaders/vsh_skin.comp does for that program, with the program's instructions and the draw's
 * vertex layout baked in. The interpreter keeps its registers in arrays indexed at run time
 * (local memory on the GPU: ~42 ns per vertex on an RTX 2050); here every register component is
 * an SSA value, so the device compiler keeps them in hardware registers.
 *
 * Same interface as vsh_skin.comp: set 0 binding 0 the jobs (renderer.h RSkinJob, 44 words each),
 * 3 the constants (vec4), 4 the stream bytes, 8 the output vertices (RVertex, 23 words), 11 --taa's
 * kept clip positions (vec4; RSkinJob.pad = n + 1 keeps them from n); push constant: the first job
 * of the dispatch; workgroup (64, 1, 1), y = job, x = 64-vertex chunk. The same operations in the
 * same order, every float add / subtract / multiply NoContraction (the interpreter's `precise`),
 * so on the same device the outputs are the interpreter's bit for bit (tests/vsh_native_test.c).
 *
 * The layout baked in is the job's element list (RSkinJob.el: register, stream, type, offset);
 * the stream bases and strides stay the job's. Game independent: the module is built at run time
 * from the program the title creates (nothing derived from the game is stored).
 *
 * Every program the interpreter runs is translated (character, world and object programs; T4).
 * Device requirements are Vulkan 1.0 core only, so integrated GPUs (Intel Gen12 / Iris Xe) take
 * the same modules: SPIR-V 1.0, the Shader capability alone (no subgroup operations, no 8-, 16- or
 * 64-bit types, no shared memory), 32-bit storage-buffer loads and stores (unaligned stream reads
 * are assembled from aligned words as the interpreter does), a 64-wide workgroup and 4 bytes of
 * push constants. A pipeline the driver refuses leaves that program on the interpreter.
 *
 * Header-only (C and C++), included by the renderer and the test. */
#ifndef VSH_NATIVE_H
#define VSH_NATIVE_H
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "../vsh.h"

#ifdef __cplusplus
extern "C" {
#endif
/* Renderer side (vk_renderer.cpp; tests). Whether GPU-skinned draws run their translated
 * pipeline (1; RendererConfig.no_vsh_native 0 at renderer_init) or the interpreter (0), from the
 * next draw on. The counters: renderer.h renderer_vsh_native_stats. */
void renderer_vsh_native(int on);
#ifdef __cplusplus
}
#endif

/* RSkinJob word offsets (renderer.h; std430 Job of vsh_skin_common.glsl). */
enum {
    VN_JOB_WORDS = 44, VN_J_NV = 2, VN_J_OUT = 3, VN_J_CONSTS = 4, VN_J_PAD = 7, VN_J_SBASE = 8, VN_J_STRIDE = 12,
    VN_J_FOG_MODE = 32, VN_J_FOG_START = 33, VN_J_FOG_END = 34, VN_J_FOG_DENSITY = 35, VN_J_TSCALE = 36
};

/* FNV-1a 64 of the packed instruction words (gsk_pack_program) and the element words: the key of
 * a translated pipeline. */
static inline uint64_t vsh_native_key(const uint32_t (*ins)[4], uint32_t nins, const uint32_t *el, uint32_t nel) {
    uint64_t h = 14695981039346656037ull;
    const uint32_t head[2] = {nins, nel};
    const uint8_t *parts[3] = {(const uint8_t *)head, (const uint8_t *)ins, (const uint8_t *)el};
    const size_t len[3] = {sizeof head, (size_t)nins * 16, (size_t)nel * 4};
    for (int k = 0; k < 3; k++)
        for (size_t i = 0; i < len[k]; i++) h = (h ^ parts[k][i]) * 1099511628211ull;
    return h;
}

/* 1 for a program the renderer translates (--vsh-native): every program the interpreter runs,
 * character programs (a bone palette read relative to a0.x) and world and object programs alike
 *: 1 to VSH_MAX_INSTRUCTIONS instructions of the MAC and ILU operations
 * vsh_skin.comp implements. The layout's own checks are vsh_native_build's. */
static inline int vsh_native_eligible(const VshProgram *p) {
    if (!p->n || p->n > VSH_MAX_INSTRUCTIONS) return 0;
    for (uint32_t i = 0; i < p->n; i++)
        if (p->ins[i].mac > 13 || p->ins[i].ilu > 7) return 0;
    return 1;
}

/* ---- SPIR-V words ---- */
typedef struct {
    uint32_t *w;
    size_t n, cap;
    int bad;
} VnWords;
static inline void vn_put(VnWords *b, uint32_t x) {
    if (b->bad) return;
    if (b->n == b->cap) {
        const size_t c = b->cap ? b->cap * 2 : 1024;
        uint32_t *p = (uint32_t *)realloc(b->w, c * 4);
        if (!p) {
            b->bad = 1;
            return;
        }
        b->w = p;
        b->cap = c;
    }
    b->w[b->n++] = x;
}
/* One instruction: opcode, then n operand words. */
static inline void vn_inst(VnWords *b, uint32_t op, int n, ...) {
    va_list ap;
    va_start(ap, n);
    vn_put(b, (uint32_t)(n + 1) << 16 | op);
    for (int i = 0; i < n; i++) vn_put(b, va_arg(ap, uint32_t));
    va_end(ap);
}
static inline void vn_string_inst(VnWords *b, uint32_t op, int n, const uint32_t *pre, const char *s, int m, const uint32_t *post) {
    const uint32_t len = (uint32_t)strlen(s), sw = len / 4 + 1;
    vn_put(b, (uint32_t)(1 + n + sw + m) << 16 | op);
    for (int i = 0; i < n; i++) vn_put(b, pre[i]);
    for (uint32_t i = 0; i < sw; i++) {
        uint32_t w = 0;
        for (uint32_t k = 0; k < 4; k++)
            if (4 * i + k < len) w |= (uint32_t)(uint8_t)s[4 * i + k] << (8 * k);
        vn_put(b, w);
    }
    for (int i = 0; i < m; i++) vn_put(b, post[i]);
}

enum {
    VN_OpExtInstImport = 11, VN_OpExtInst = 12, VN_OpMemoryModel = 14, VN_OpEntryPoint = 15, VN_OpExecutionMode = 16, VN_OpCapability = 17,
    VN_OpTypeVoid = 19, VN_OpTypeBool = 20, VN_OpTypeInt = 21, VN_OpTypeFloat = 22, VN_OpTypeVector = 23, VN_OpTypeRuntimeArray = 29,
    VN_OpTypeStruct = 30, VN_OpTypePointer = 32, VN_OpTypeFunction = 33, VN_OpConstant = 43, VN_OpFunction = 54, VN_OpFunctionEnd = 56,
    VN_OpVariable = 59, VN_OpLoad = 61, VN_OpStore = 62, VN_OpAccessChain = 65, VN_OpDecorate = 71, VN_OpMemberDecorate = 72,
    VN_OpCompositeConstruct = 80, VN_OpCompositeExtract = 81, VN_OpConvertFToU = 109, VN_OpConvertFToS = 110, VN_OpConvertSToF = 111,
    VN_OpConvertUToF = 112, VN_OpBitcast = 124, VN_OpFNegate = 127, VN_OpIAdd = 128, VN_OpFAdd = 129, VN_OpISub = 130, VN_OpFSub = 131,
    VN_OpIMul = 132, VN_OpFMul = 133, VN_OpFDiv = 136, VN_OpIsNan = 156, VN_OpLogicalOr = 166, VN_OpLogicalAnd = 167, VN_OpLogicalNot = 168,
    VN_OpSelect = 169, VN_OpIEqual = 170, VN_OpINotEqual = 171, VN_OpSGreaterThan = 173, VN_OpSGreaterThanEqual = 175, VN_OpULessThan = 176,
    VN_OpSLessThan = 177, VN_OpFOrdEqual = 180, VN_OpFUnordNotEqual = 183, VN_OpFOrdLessThan = 184, VN_OpFOrdGreaterThan = 186,
    VN_OpFOrdGreaterThanEqual = 190, VN_OpShiftRightLogical = 194, VN_OpShiftRightArithmetic = 195, VN_OpShiftLeftLogical = 196,
    VN_OpBitwiseOr = 197, VN_OpBitwiseAnd = 199, VN_OpBitFieldSExtract = 202, VN_OpSelectionMerge = 247, VN_OpLabel = 248,
    VN_OpBranch = 249, VN_OpBranchConditional = 250, VN_OpReturn = 253
};
enum { VN_FAbs = 4, VN_Floor = 8, VN_Pow = 26, VN_Exp = 27, VN_Exp2 = 29, VN_Log2 = 30, VN_Sqrt = 31 };

#define VN_MAX_CONSTS 1024
typedef struct {
    VnWords ann, glob, code;
    uint32_t next;
    uint32_t glsl, t_void, t_fn, t_bool, t_uint, t_int, t_float, t_v3u, t_v4f;
    uint32_t p_u, p_v4, p_pcu, p_in3;
    uint32_t v_jobs, v_cst, v_data, v_verts, v_kept, v_pc, v_wg, v_lid;
    struct {
        uint32_t type, bits, id;
    } k[VN_MAX_CONSTS];
    int nk;
} Vn;

static inline uint32_t vn_id(Vn *v) { return v->next++; }
static inline uint32_t vn_const(Vn *v, uint32_t type, uint32_t bits) {
    for (int i = 0; i < v->nk; i++)
        if (v->k[i].type == type && v->k[i].bits == bits) return v->k[i].id;
    const uint32_t id = vn_id(v);
    vn_inst(&v->glob, VN_OpConstant, 3, type, id, bits);
    if (v->nk < VN_MAX_CONSTS) {
        v->k[v->nk].type = type;
        v->k[v->nk].bits = bits;
        v->k[v->nk++].id = id;
    }
    return id;
}
static inline uint32_t vn_f(Vn *v, float f) {
    uint32_t b;
    memcpy(&b, &f, 4);
    return vn_const(v, v->t_float, b);
}
static inline uint32_t vn_u(Vn *v, uint32_t u) { return vn_const(v, v->t_uint, u); }
static inline uint32_t vn_i(Vn *v, int32_t i) { return vn_const(v, v->t_int, (uint32_t)i); }

/* Arithmetic and logic in the function body; float add / subtract / multiply are NoContraction. */
static inline uint32_t vn_op2(Vn *v, uint32_t op, uint32_t type, uint32_t a, uint32_t b) {
    const uint32_t id = vn_id(v);
    vn_inst(&v->code, op, 4, type, id, a, b);
    if (op == VN_OpFAdd || op == VN_OpFSub || op == VN_OpFMul || op == VN_OpFDiv) vn_inst(&v->ann, VN_OpDecorate, 2, id, 42u);
    return id;
}
static inline uint32_t vn_op1(Vn *v, uint32_t op, uint32_t type, uint32_t a) {
    const uint32_t id = vn_id(v);
    vn_inst(&v->code, op, 3, type, id, a);
    return id;
}
static inline uint32_t vn_sel(Vn *v, uint32_t type, uint32_t c, uint32_t a, uint32_t b) {
    const uint32_t id = vn_id(v);
    vn_inst(&v->code, VN_OpSelect, 5, type, id, c, a, b);
    return id;
}
static inline uint32_t vn_ext1(Vn *v, uint32_t fn, uint32_t a) {
    const uint32_t id = vn_id(v);
    vn_inst(&v->code, VN_OpExtInst, 5, v->t_float, id, v->glsl, fn, a);
    return id;
}
static inline uint32_t vn_ext2(Vn *v, uint32_t fn, uint32_t a, uint32_t b) {
    const uint32_t id = vn_id(v);
    vn_inst(&v->code, VN_OpExtInst, 6, v->t_float, id, v->glsl, fn, a, b);
    return id;
}
static inline uint32_t vn_fadd(Vn *v, uint32_t a, uint32_t b) { return vn_op2(v, VN_OpFAdd, v->t_float, a, b); }
static inline uint32_t vn_fsub(Vn *v, uint32_t a, uint32_t b) { return vn_op2(v, VN_OpFSub, v->t_float, a, b); }
static inline uint32_t vn_fmul(Vn *v, uint32_t a, uint32_t b) { return vn_op2(v, VN_OpFMul, v->t_float, a, b); }
static inline uint32_t vn_fdiv(Vn *v, uint32_t a, uint32_t b) { return vn_op2(v, VN_OpFDiv, v->t_float, a, b); }
static inline uint32_t vn_flt(Vn *v, uint32_t a, uint32_t b) { return vn_op2(v, VN_OpFOrdLessThan, v->t_bool, a, b); }
static inline uint32_t vn_fgt(Vn *v, uint32_t a, uint32_t b) { return vn_op2(v, VN_OpFOrdGreaterThan, v->t_bool, a, b); }
static inline uint32_t vn_fself(Vn *v, uint32_t c, uint32_t a, uint32_t b) { return vn_sel(v, v->t_float, c, a, b); }
static inline uint32_t vn_isnan(Vn *v, uint32_t a) { return vn_op1(v, VN_OpIsNan, v->t_bool, a); }
static inline uint32_t vn_uadd(Vn *v, uint32_t a, uint32_t b) { return vn_op2(v, VN_OpIAdd, v->t_uint, a, b); }
static inline uint32_t vn_ushr(Vn *v, uint32_t a, uint32_t n) { return vn_op2(v, VN_OpShiftRightLogical, v->t_uint, a, n); }
static inline uint32_t vn_ushl(Vn *v, uint32_t a, uint32_t n) { return vn_op2(v, VN_OpShiftLeftLogical, v->t_uint, a, n); }
static inline uint32_t vn_uand(Vn *v, uint32_t a, uint32_t b) { return vn_op2(v, VN_OpBitwiseAnd, v->t_uint, a, b); }
static inline uint32_t vn_uor(Vn *v, uint32_t a, uint32_t b) { return vn_op2(v, VN_OpBitwiseOr, v->t_uint, a, b); }

/* Element k of a uint storage array (binding var) at word index idx. */
static inline uint32_t vn_load_u(Vn *v, uint32_t var, uint32_t idx) {
    const uint32_t p = vn_id(v), id = vn_id(v);
    vn_inst(&v->code, VN_OpAccessChain, 5, v->p_u, p, var, vn_i(v, 0), idx);
    vn_inst(&v->code, VN_OpLoad, 3, v->t_uint, id, p);
    return id;
}
static inline void vn_store_u(Vn *v, uint32_t var, uint32_t idx, uint32_t val) {
    const uint32_t p = vn_id(v);
    vn_inst(&v->code, VN_OpAccessChain, 5, v->p_u, p, var, vn_i(v, 0), idx);
    vn_inst(&v->code, VN_OpStore, 2, p, val);
}
static inline uint32_t vn_bits_f(Vn *v, uint32_t u) { return vn_op1(v, VN_OpBitcast, v->t_float, u); }
static inline uint32_t vn_f_bits(Vn *v, uint32_t f) { return vn_op1(v, VN_OpBitcast, v->t_uint, f); }

/* The translation's register file: each component its own value. */
typedef struct {
    Vn *v;
    uint32_t R[12][4], O[13][4], V[16][4];
    uint32_t a0;                   /* int */
    uint32_t cst[VSH_NCONST][4];   /* constants read at a fixed index, loaded once */
    uint32_t consts, jb, i;        /* the job's first constant, its first word, the vertex */
    uint32_t zero, one;
} VnProg;

static inline void vn_const_reg(VnProg *g, uint32_t c, uint32_t out[4]) {
    Vn *v = g->v;
    if (!g->cst[c][0]) {
        const uint32_t p = vn_id(v), id = vn_id(v);
        vn_inst(&v->code, VN_OpAccessChain, 5, v->p_v4, p, v->v_cst, vn_i(v, 0), vn_uadd(v, g->consts, vn_u(v, c)));
        vn_inst(&v->code, VN_OpLoad, 3, v->t_v4f, id, p);
        for (uint32_t k = 0; k < 4; k++) {
            g->cst[c][k] = vn_id(v);
            vn_inst(&v->code, VN_OpCompositeExtract, 4, v->t_float, g->cst[c][k], id, k);
        }
    }
    memcpy(out, g->cst[c], sizeof g->cst[c]);
}
/* vsh_skin.comp src(): the operand's register, swizzled, negated. */
static inline void vn_src(VnProg *g, const VshSrc *s, const VshIns *x, uint32_t out[4]) {
    Vn *v = g->v;
    uint32_t b[4] = {g->zero, g->zero, g->zero, g->zero};
    if (s->mux == 1) {
        if (s->reg == 12) memcpy(b, g->O[0], sizeof b);
        else if (s->reg < 12) memcpy(b, g->R[s->reg], sizeof b);
    } else if (s->mux == 2) {
        memcpy(b, g->V[x->vreg & 15], sizeof b);
    } else if (s->mux == 3) {
        if (!x->a0x) {
            if (x->creg < VSH_NCONST) vn_const_reg(g, x->creg, b);
        } else {   // i = creg + a0, read only in 0..191, else 0
            const uint32_t idx = vn_op2(v, VN_OpIAdd, v->t_int, vn_i(v, (int32_t)x->creg), g->a0);
            const uint32_t in = vn_op2(v, VN_OpLogicalAnd, v->t_bool, vn_op2(v, VN_OpSGreaterThanEqual, v->t_bool, idx, vn_i(v, 0)),
                                       vn_op2(v, VN_OpSLessThan, v->t_bool, idx, vn_i(v, VSH_NCONST)));
            const uint32_t safe = vn_op1(v, VN_OpBitcast, v->t_uint, vn_sel(v, v->t_int, in, idx, vn_i(v, 0)));
            const uint32_t p = vn_id(v), id = vn_id(v);
            vn_inst(&v->code, VN_OpAccessChain, 5, v->p_v4, p, v->v_cst, vn_i(v, 0), vn_uadd(v, g->consts, safe));
            vn_inst(&v->code, VN_OpLoad, 3, v->t_v4f, id, p);
            for (uint32_t k = 0; k < 4; k++) {
                const uint32_t e = vn_id(v);
                vn_inst(&v->code, VN_OpCompositeExtract, 4, v->t_float, e, id, k);
                b[k] = vn_fself(v, in, e, g->zero);
            }
        }
    }
    for (int k = 0; k < 4; k++) {
        out[k] = b[s->swz[k] & 3];
        if (s->neg) out[k] = vn_op1(v, VN_OpFNegate, v->t_float, out[k]);
    }
}
static inline void vn_masked(uint32_t dst[4], const uint32_t val[4], uint32_t mask) {
    for (int k = 0; k < 4; k++)
        if (mask & (8u >> k)) dst[k] = val[k];
}
static inline uint32_t vn_vmin(Vn *v, uint32_t a, uint32_t b, int max) {
    const uint32_t ab = vn_fself(v, max ? vn_fgt(v, a, b) : vn_flt(v, a, b), a, b);
    return vn_fself(v, vn_isnan(v, a), b, vn_fself(v, vn_isnan(v, b), a, ab));
}
static inline uint32_t vn_sat(Vn *v, uint32_t x) {
    return vn_fself(v, vn_fgt(v, x, vn_f(v, 0.0f)), vn_fself(v, vn_flt(v, x, vn_f(v, 1.0f)), x, vn_f(v, 1.0f)), vn_f(v, 0.0f));
}

/* Stream reads at byte offset o (uint), as vsh_skin.comp rd8 / rd16 / rd32: integer results, so
 * any way of assembling them is the same; these read only the words holding the bytes. */
static inline uint32_t vn_rd8(Vn *v, uint32_t o) {
    const uint32_t w = vn_load_u(v, v->v_data, vn_ushr(v, o, vn_u(v, 2)));
    return vn_uand(v, vn_ushr(v, w, vn_ushl(v, vn_uand(v, o, vn_u(v, 3)), vn_u(v, 3))), vn_u(v, 0xFF));
}
static inline uint32_t vn_rd16(Vn *v, uint32_t o) {
    const uint32_t w = vn_load_u(v, v->v_data, vn_ushr(v, o, vn_u(v, 2)));
    const uint32_t even = vn_uand(v, vn_ushr(v, w, vn_ushl(v, vn_uand(v, o, vn_u(v, 2)), vn_u(v, 3))), vn_u(v, 0xFFFF));
    const uint32_t odd = vn_uor(v, vn_rd8(v, o), vn_ushl(v, vn_rd8(v, vn_uadd(v, o, vn_u(v, 1))), vn_u(v, 8)));
    const uint32_t is_even = vn_op2(v, VN_OpIEqual, v->t_bool, vn_uand(v, o, vn_u(v, 1)), vn_u(v, 0));
    return vn_sel(v, v->t_uint, is_even, even, odd);
}
static inline uint32_t vn_rd32(Vn *v, uint32_t o) {
    const uint32_t w = vn_load_u(v, v->v_data, vn_ushr(v, o, vn_u(v, 2)));
    const uint32_t un = vn_uor(v, vn_rd16(v, o), vn_ushl(v, vn_rd16(v, vn_uadd(v, o, vn_u(v, 2))), vn_u(v, 16)));
    const uint32_t al = vn_op2(v, VN_OpIEqual, v->t_bool, vn_uand(v, o, vn_u(v, 3)), vn_u(v, 0));
    return vn_sel(v, v->t_uint, al, w, un);
}
static inline uint32_t vn_s16(Vn *v, uint32_t u) {   // float((int(u) << 16) >> 16)
    const uint32_t s = vn_op1(v, VN_OpBitcast, v->t_int, u);
    const uint32_t sh = vn_op2(v, VN_OpShiftRightArithmetic, v->t_int, vn_op2(v, VN_OpShiftLeftLogical, v->t_int, s, vn_i(v, 16)), vn_i(v, 16));
    return vn_op1(v, VN_OpConvertSToF, v->t_float, sh);
}
/* vsh_skin.comp fetch(): missing components (0, 0, 0, 1). */
static inline void vn_fetch(VnProg *g, uint32_t type, uint32_t o, uint32_t r[4]) {
    Vn *v = g->v;
    r[0] = r[1] = r[2] = g->zero;
    r[3] = g->one;
    if (type == 0x40u) {
        const uint32_t u = vn_rd32(v, o), d = vn_f(v, 255.0f);
        const uint32_t sh[4] = {16, 8, 0, 24};
        for (int k = 0; k < 4; k++) {
            uint32_t c = sh[k] ? vn_ushr(v, u, vn_u(v, sh[k])) : u;
            if (k < 3) c = vn_uand(v, c, vn_u(v, 0xFF));
            r[k] = vn_fdiv(v, vn_op1(v, VN_OpConvertUToF, v->t_float, c), d);
        }
        return;
    }
    if (type == 0x16u) {
        const uint32_t u = vn_op1(v, VN_OpBitcast, v->t_int, vn_rd32(v, o));
        const int32_t at[3] = {0, 11, 22}, n[3] = {11, 11, 10};
        const float d[3] = {1023.0f, 1023.0f, 511.0f};
        for (int k = 0; k < 3; k++) {
            const uint32_t e = vn_id(v);
            vn_inst(&v->code, VN_OpBitFieldSExtract, 5, v->t_int, e, u, vn_i(v, at[k]), vn_i(v, n[k]));
            r[k] = vn_fdiv(v, vn_op1(v, VN_OpConvertSToF, v->t_float, e), vn_f(v, d[k]));
        }
        r[3] = g->one;
        return;
    }
    const uint32_t count = (type >> 4) & 15u, kind = type & 15u;
    for (uint32_t i = 0; i < count && i < 4u; i++) {
        if (kind == 2u) r[i] = vn_bits_f(v, vn_rd32(v, vn_uadd(v, o, vn_u(v, 4 * i))));
        else if (kind == 1u) r[i] = vn_fdiv(v, vn_s16(v, vn_rd16(v, vn_uadd(v, o, vn_u(v, 2 * i)))), vn_f(v, 32767.0f));
        else if (kind == 5u) r[i] = vn_s16(v, vn_rd16(v, vn_uadd(v, o, vn_u(v, 2 * i))));
        else if (kind == 4u) r[i] = vn_fdiv(v, vn_op1(v, VN_OpConvertUToF, v->t_float, vn_rd8(v, vn_uadd(v, o, vn_u(v, i)))), vn_f(v, 255.0f));
    }
}

/* vsh.c ifloor: truncation minus one below zero; out of range and NaN give INT_MIN. */
static inline uint32_t vn_ifloor(Vn *v, uint32_t x) {
    const uint32_t ok = vn_flt(v, vn_ext1(v, VN_FAbs, x), vn_f(v, 2147483648.0f));
    const uint32_t xs = vn_fself(v, ok, x, vn_f(v, 0.0f));
    const uint32_t t = vn_op1(v, VN_OpConvertFToS, v->t_int, xs);
    const uint32_t down = vn_fgt(v, vn_op1(v, VN_OpConvertSToF, v->t_float, t), xs);
    const uint32_t r = vn_sel(v, v->t_int, down, vn_op2(v, VN_OpISub, v->t_int, t, vn_i(v, 1)), t);
    return vn_sel(v, v->t_int, ok, r, vn_i(v, INT32_MIN));
}

/* One instruction (vsh_skin.comp's loop body). */
static inline void vn_instruction(VnProg *g, const VshIns *x) {
    Vn *v = g->v;
    uint32_t m[4] = {0}, l[4] = {0};
    int has_m = 0, has_l = 0;
    if (x->mac) {
        uint32_t a[4], b[4], c[4];
        vn_src(g, &x->a, x, a);
        vn_src(g, &x->b, x, b);
        vn_src(g, &x->c, x, c);
        has_m = 1;
        switch (x->mac) {
        case 1: memcpy(m, a, sizeof m); break;
        case 2: for (int k = 0; k < 4; k++) m[k] = vn_fmul(v, a[k], b[k]); break;
        case 3: for (int k = 0; k < 4; k++) m[k] = vn_fadd(v, a[k], c[k]); break;
        case 4: for (int k = 0; k < 4; k++) m[k] = vn_fadd(v, vn_fmul(v, a[k], b[k]), c[k]); break;
        case 5: case 6: case 7: {
            uint32_t d = vn_fadd(v, vn_fadd(v, vn_fmul(v, a[0], b[0]), vn_fmul(v, a[1], b[1])), vn_fmul(v, a[2], b[2]));
            if (x->mac == 6) d = vn_fadd(v, d, b[3]);
            if (x->mac == 7) d = vn_fadd(v, d, vn_fmul(v, a[3], b[3]));
            m[0] = m[1] = m[2] = m[3] = d;
            break;
        }
        case 8: m[0] = g->one, m[1] = vn_fmul(v, a[1], b[1]), m[2] = a[2], m[3] = b[3]; break;
        case 9: case 10: for (int k = 0; k < 4; k++) m[k] = vn_vmin(v, a[k], b[k], x->mac == 10); break;
        case 11: case 12:
            for (int k = 0; k < 4; k++)
                m[k] = vn_fself(v, vn_op2(v, x->mac == 11 ? VN_OpFOrdLessThan : VN_OpFOrdGreaterThanEqual, v->t_bool, a[k], b[k]), g->one, g->zero);
            break;
        case 13:   // ARL
            g->a0 = vn_ifloor(v, vn_fadd(v, a[0], vn_f(v, (float)0.001)));
            has_m = 0;
            break;
        default: has_m = 0; break;
        }
    }
    if (x->ilu) {   // reads its operand after the MAC (an ARL in the same instruction is seen)
        uint32_t c[4];
        vn_src(g, &x->c, x, c);
        const uint32_t s = c[0];
        has_l = 1;
        switch (x->ilu) {
        case 1: memcpy(l, c, sizeof l); break;
        case 2: l[0] = l[1] = l[2] = l[3] = vn_fdiv(v, g->one, s); break;
        case 3: {
            const uint32_t r = vn_fdiv(v, g->one, s), mag0 = vn_ext1(v, VN_FAbs, r);
            const uint32_t lo = vn_f(v, (float)5.42101e-020), hi = vn_f(v, (float)1.84467e+019);
            const uint32_t over = vn_op2(v, VN_OpLogicalOr, v->t_bool, vn_fgt(v, mag0, hi), vn_isnan(v, mag0));
            const uint32_t mag = vn_fself(v, vn_flt(v, mag0, lo), lo, vn_fself(v, over, hi, mag0));
            const uint32_t neg = vn_op2(v, VN_OpINotEqual, v->t_bool, vn_ushr(v, vn_f_bits(v, r), vn_u(v, 31)), vn_u(v, 0));
            l[0] = l[1] = l[2] = l[3] = vn_fself(v, neg, vn_op1(v, VN_OpFNegate, v->t_float, mag), mag);
            break;
        }
        case 4: l[0] = l[1] = l[2] = l[3] = vn_fdiv(v, g->one, vn_ext1(v, VN_Sqrt, vn_ext1(v, VN_FAbs, s))); break;
        case 5: {
            const uint32_t fl = vn_ext1(v, VN_Floor, s);
            l[0] = vn_ext1(v, VN_Exp2, fl), l[1] = vn_fsub(v, s, fl), l[2] = vn_ext1(v, VN_Exp2, s), l[3] = g->one;
            break;
        }
        case 6: {
            const uint32_t as = vn_ext1(v, VN_FAbs, s), zero = vn_op2(v, VN_OpFOrdEqual, v->t_bool, as, g->zero);
            const uint32_t ninf = vn_bits_f(v, vn_u(v, 0xFF800000u));
            const uint32_t lg = vn_ext1(v, VN_Log2, as), e = vn_ext1(v, VN_Floor, lg);
            l[0] = vn_fself(v, zero, ninf, e);
            l[1] = vn_fself(v, zero, g->one, vn_fdiv(v, as, vn_ext1(v, VN_Exp2, e)));
            l[2] = vn_fself(v, zero, ninf, lg);
            l[3] = g->one;
            break;
        }
        default: {   // LIT
            const uint32_t lo = vn_f(v, (float)-127.9961), hi = vn_f(v, (float)127.9961);
            const uint32_t p = vn_fself(v, vn_flt(v, c[3], lo), lo, vn_fself(v, vn_fgt(v, c[3], hi), hi, c[3]));
            const uint32_t xp = vn_fgt(v, c[0], g->zero);
            const uint32_t both = vn_op2(v, VN_OpLogicalAnd, v->t_bool, xp, vn_fgt(v, c[1], g->zero));
            l[0] = g->one;
            l[1] = vn_fself(v, xp, c[0], g->zero);
            l[2] = vn_fself(v, both, vn_ext2(v, VN_Pow, c[1], p), g->zero);
            l[3] = g->one;
            break;
        }
        }
    }
    if (has_m && x->mac_mask && x->out_r < 12) vn_masked(g->R[x->out_r], m, x->mac_mask);
    if (has_l && x->ilu_mask) {
        const uint32_t r = x->mac ? 1u : x->out_r;   // a paired ILU writes r1
        if (r < 12) vn_masked(g->R[r], l, x->ilu_mask);
    }
    if (x->o_mask && x->o_reg && x->o_addr < 13 && (x->o_ilu ? has_l : has_m)) vn_masked(g->O[x->o_addr], x->o_ilu ? l : m, x->o_mask);
}

/* psh_argb of saturated channels. */
static inline uint32_t vn_argb(Vn *v, const uint32_t c[4]) {
    uint32_t o = 0;
    const uint32_t sh[4] = {16, 8, 0, 24};
    for (int k = 0; k < 4; k++) {
        const uint32_t s = vn_sat(v, c[k]);
        const uint32_t sc = vn_fadd(v, vn_fmul(v, s, vn_f(v, 255.0f)), vn_f(v, 0.5f));
        const uint32_t in = vn_sel(v, v->t_uint, vn_flt(v, s, vn_f(v, 1.0f)), vn_op1(v, VN_OpConvertFToU, v->t_uint, sc), vn_u(v, 255));
        const uint32_t b = vn_sel(v, v->t_uint, vn_fgt(v, s, vn_f(v, 0.0f)), in, vn_u(v, 0));
        const uint32_t shifted = sh[k] ? vn_ushl(v, b, vn_u(v, sh[k])) : b;
        o = o ? vn_uor(v, o, shifted) : shifted;
    }
    return o;
}

/* Builds the module for program p with the element words el[0..nel-1] (RSkinJob.el). Returns the
 * number of words with *out (malloc'd; the caller frees it), or 0 when the program or layout is
 * one this does not translate (the draw stays on the interpreter): no instructions or more than
 * VSH_MAX_INSTRUCTIONS, an operation past ARL / LIT, more than 16 elements or a stream past 3. */
static inline size_t vsh_native_build(const VshProgram *p, const uint32_t *el, uint32_t nel, uint32_t **out) {
    *out = NULL;
    if (!vsh_native_eligible(p) || nel > 16) return 0;
    for (uint32_t k = 0; k < nel; k++)
        if ((el[k] >> 4 & 15u) > 3) return 0;
    Vn *v = (Vn *)calloc(1, sizeof(Vn));
    VnProg *g = (VnProg *)calloc(1, sizeof(VnProg));
    if (!v || !g) {
        free(v);
        free(g);
        return 0;
    }
    v->next = 1;
    g->v = v;
    // Types.
    v->glsl = vn_id(v);
    v->t_void = vn_id(v), v->t_fn = vn_id(v), v->t_bool = vn_id(v), v->t_uint = vn_id(v), v->t_int = vn_id(v), v->t_float = vn_id(v);
    v->t_v3u = vn_id(v), v->t_v4f = vn_id(v);
    vn_inst(&v->glob, VN_OpTypeVoid, 1, v->t_void);
    vn_inst(&v->glob, VN_OpTypeFunction, 2, v->t_fn, v->t_void);
    vn_inst(&v->glob, VN_OpTypeBool, 1, v->t_bool);
    vn_inst(&v->glob, VN_OpTypeInt, 3, v->t_uint, 32u, 0u);
    vn_inst(&v->glob, VN_OpTypeInt, 3, v->t_int, 32u, 1u);
    vn_inst(&v->glob, VN_OpTypeFloat, 2, v->t_float, 32u);
    vn_inst(&v->glob, VN_OpTypeVector, 3, v->t_v3u, v->t_uint, 3u);
    vn_inst(&v->glob, VN_OpTypeVector, 3, v->t_v4f, v->t_float, 4u);
    const uint32_t ra_u = vn_id(v), ra_v4 = vn_id(v), s_u = vn_id(v), s_v4 = vn_id(v), s_pc = vn_id(v);
    vn_inst(&v->glob, VN_OpTypeRuntimeArray, 2, ra_u, v->t_uint);
    vn_inst(&v->glob, VN_OpTypeRuntimeArray, 2, ra_v4, v->t_v4f);
    vn_inst(&v->glob, VN_OpTypeStruct, 2, s_u, ra_u);
    vn_inst(&v->glob, VN_OpTypeStruct, 2, s_v4, ra_v4);
    vn_inst(&v->glob, VN_OpTypeStruct, 2, s_pc, v->t_uint);
    vn_inst(&v->ann, VN_OpDecorate, 3, ra_u, 6u, 4u);     // ArrayStride
    vn_inst(&v->ann, VN_OpDecorate, 3, ra_v4, 6u, 16u);
    vn_inst(&v->ann, VN_OpDecorate, 2, s_u, 3u);          // BufferBlock
    vn_inst(&v->ann, VN_OpDecorate, 2, s_v4, 3u);
    vn_inst(&v->ann, VN_OpDecorate, 2, s_pc, 2u);         // Block
    vn_inst(&v->ann, VN_OpMemberDecorate, 4, s_u, 0u, 35u, 0u);   // Offset 0
    vn_inst(&v->ann, VN_OpMemberDecorate, 4, s_v4, 0u, 35u, 0u);
    vn_inst(&v->ann, VN_OpMemberDecorate, 4, s_pc, 0u, 35u, 0u);
    const uint32_t ps_u = vn_id(v), ps_v4 = vn_id(v), ps_pc = vn_id(v);
    v->p_u = vn_id(v), v->p_v4 = vn_id(v), v->p_pcu = vn_id(v), v->p_in3 = vn_id(v);
    vn_inst(&v->glob, VN_OpTypePointer, 3, ps_u, 2u, s_u);   // Uniform
    vn_inst(&v->glob, VN_OpTypePointer, 3, ps_v4, 2u, s_v4);
    vn_inst(&v->glob, VN_OpTypePointer, 3, ps_pc, 9u, s_pc);   // PushConstant
    vn_inst(&v->glob, VN_OpTypePointer, 3, v->p_u, 2u, v->t_uint);
    vn_inst(&v->glob, VN_OpTypePointer, 3, v->p_v4, 2u, v->t_v4f);
    vn_inst(&v->glob, VN_OpTypePointer, 3, v->p_pcu, 9u, v->t_uint);
    vn_inst(&v->glob, VN_OpTypePointer, 3, v->p_in3, 1u, v->t_v3u);   // Input
    // Variables.
    struct {
        uint32_t *id, type, binding;
    } vars[5] = {{&v->v_jobs, ps_u, 0}, {&v->v_cst, ps_v4, 3}, {&v->v_data, ps_u, 4}, {&v->v_verts, ps_u, 8}, {&v->v_kept, ps_v4, 11}};
    for (int i = 0; i < 5; i++) {
        *vars[i].id = vn_id(v);
        vn_inst(&v->glob, VN_OpVariable, 3, vars[i].type, *vars[i].id, 2u);
        vn_inst(&v->ann, VN_OpDecorate, 3, *vars[i].id, 34u, 0u);   // DescriptorSet 0
        vn_inst(&v->ann, VN_OpDecorate, 3, *vars[i].id, 33u, vars[i].binding);
    }
    v->v_pc = vn_id(v), v->v_wg = vn_id(v), v->v_lid = vn_id(v);
    vn_inst(&v->glob, VN_OpVariable, 3, ps_pc, v->v_pc, 9u);
    vn_inst(&v->glob, VN_OpVariable, 3, v->p_in3, v->v_wg, 1u);
    vn_inst(&v->glob, VN_OpVariable, 3, v->p_in3, v->v_lid, 1u);
    vn_inst(&v->ann, VN_OpDecorate, 3, v->v_wg, 11u, 26u);    // BuiltIn WorkgroupId
    vn_inst(&v->ann, VN_OpDecorate, 3, v->v_lid, 11u, 27u);   // BuiltIn LocalInvocationId
    g->zero = vn_f(v, 0.0f);
    g->one = vn_f(v, 1.0f);

    // main
    const uint32_t fn = vn_id(v), l0 = vn_id(v), lbody = vn_id(v), lkeep = vn_id(v), lin = vn_id(v), lend = vn_id(v);
    vn_inst(&v->code, VN_OpFunction, 4, v->t_void, fn, 0u, v->t_fn);
    vn_inst(&v->code, VN_OpLabel, 1, l0);
    const uint32_t wg = vn_id(v), lid = vn_id(v), pcp = vn_id(v), first = vn_id(v);
    vn_inst(&v->code, VN_OpLoad, 3, v->t_v3u, wg, v->v_wg);
    vn_inst(&v->code, VN_OpLoad, 3, v->t_v3u, lid, v->v_lid);
    vn_inst(&v->code, VN_OpAccessChain, 4, v->p_pcu, pcp, v->v_pc, vn_i(v, 0));
    vn_inst(&v->code, VN_OpLoad, 3, v->t_uint, first, pcp);
    uint32_t wgx = vn_id(v), wgy = vn_id(v), lx = vn_id(v);
    vn_inst(&v->code, VN_OpCompositeExtract, 4, v->t_uint, wgx, wg, 0u);
    vn_inst(&v->code, VN_OpCompositeExtract, 4, v->t_uint, wgy, wg, 1u);
    vn_inst(&v->code, VN_OpCompositeExtract, 4, v->t_uint, lx, lid, 0u);
    g->jb = vn_op2(v, VN_OpIMul, v->t_uint, vn_uadd(v, first, wgy), vn_u(v, VN_JOB_WORDS));
#define VN_JOB(w) vn_load_u(v, v->v_jobs, vn_uadd(v, g->jb, vn_u(v, (w))))
    const uint32_t nv = VN_JOB(VN_J_NV);
    g->i = vn_uadd(v, vn_op2(v, VN_OpIMul, v->t_uint, wgx, vn_u(v, 64)), lx);
    const uint32_t inside = vn_op2(v, VN_OpULessThan, v->t_bool, g->i, nv);
    vn_inst(&v->code, VN_OpSelectionMerge, 2, lend, 0u);
    vn_inst(&v->code, VN_OpBranchConditional, 3, inside, lbody, lend);
    vn_inst(&v->code, VN_OpLabel, 1, lbody);
    g->consts = VN_JOB(VN_J_CONSTS);
    // Inputs: (0, 0, 0, 1), then each element in order.
    for (int r = 0; r < 16; r++) g->V[r][0] = g->V[r][1] = g->V[r][2] = g->zero, g->V[r][3] = g->one;
    uint32_t sbase[4] = {0}, stride[4] = {0};
    for (uint32_t k = 0; k < nel; k++) {
        const uint32_t e = el[k], reg = e & 15u, st = (e >> 4) & 15u;
        if (!sbase[st]) {
            sbase[st] = VN_JOB(VN_J_SBASE + st);
            stride[st] = VN_JOB(VN_J_STRIDE + st);
        }
        const uint32_t o = vn_uadd(v, vn_uadd(v, sbase[st], vn_op2(v, VN_OpIMul, v->t_uint, g->i, stride[st])), vn_u(v, e >> 16));
        vn_fetch(g, (e >> 8) & 0xFFu, o, g->V[reg]);
    }
    for (int r = 0; r < 12; r++)
        for (int c = 0; c < 4; c++) g->R[r][c] = g->zero;
    for (int r = 0; r < 13; r++) g->O[r][0] = g->O[r][1] = g->O[r][2] = g->zero, g->O[r][3] = g->one;
    g->a0 = vn_i(v, 0);
    for (uint32_t n = 0; n < p->n; n++) vn_instruction(g, &p->ins[n]);
    // RVertex: clip position, oD0, oD1, oT0-oT3, fog.
    const uint32_t at = vn_op2(v, VN_OpIMul, v->t_uint, vn_uadd(v, VN_JOB(VN_J_OUT), g->i), vn_u(v, 23));
    const uint32_t cw = g->O[0][3];
    const uint32_t clip[4] = {vn_fmul(v, g->O[0][0], cw), vn_fmul(v, g->O[0][1], cw), vn_fmul(v, g->O[0][2], cw), cw};
    for (uint32_t k = 0; k < 4; k++) vn_store_u(v, v->v_verts, vn_uadd(v, at, vn_u(v, k)), vn_f_bits(v, clip[k]));
    vn_store_u(v, v->v_verts, vn_uadd(v, at, vn_u(v, 4)), vn_argb(v, g->O[VSH_OD0]));
    vn_store_u(v, v->v_verts, vn_uadd(v, at, vn_u(v, 5)), vn_argb(v, g->O[VSH_OD1]));
    for (uint32_t t = 0; t < 4; t++) {
        const uint32_t *T = g->O[VSH_OT0 + t];
        const uint32_t s = vn_fmul(v, T[0], vn_bits_f(v, VN_JOB(VN_J_TSCALE + 2 * t)));
        const uint32_t u = vn_fmul(v, T[1], vn_bits_f(v, VN_JOB(VN_J_TSCALE + 2 * t + 1)));
        const uint32_t val[4] = {s, u, T[2], T[3]};
        for (uint32_t k = 0; k < 4; k++) vn_store_u(v, v->v_verts, vn_uadd(v, at, vn_u(v, 6 + 4 * t + k)), vn_f_bits(v, val[k]));
    }
    {   // fog_amount: 1 - geom_fog_factor of oFog.x (every mode computed, the job's selected)
        const uint32_t mode = VN_JOB(VN_J_FOG_MODE), d = g->O[VSH_OFOG][0];
        const uint32_t fs = vn_bits_f(v, VN_JOB(VN_J_FOG_START)), fe = vn_bits_f(v, VN_JOB(VN_J_FOG_END));
        const uint32_t fd = vn_bits_f(v, VN_JOB(VN_J_FOG_DENSITY));
        const uint32_t lin_f = vn_fself(v, vn_op2(v, VN_OpFUnordNotEqual, v->t_bool, fe, fs), vn_fdiv(v, vn_fsub(v, fe, d), vn_fsub(v, fe, fs)), g->one);
        const uint32_t exp_f = vn_ext1(v, VN_Exp, vn_fmul(v, vn_op1(v, VN_OpFNegate, v->t_float, fd), d));
        const uint32_t dd = vn_fmul(v, fd, d);
        const uint32_t exp2_f = vn_ext1(v, VN_Exp, vn_fmul(v, vn_op1(v, VN_OpFNegate, v->t_float, dd), dd));
#define VN_MODE(m) vn_op2(v, VN_OpIEqual, v->t_bool, mode, vn_u(v, (m)))
        uint32_t f = vn_fself(v, VN_MODE(3), lin_f, vn_fself(v, VN_MODE(1), exp_f, vn_fself(v, VN_MODE(2), exp2_f, d)));
        f = vn_fself(v, vn_isnan(v, f), g->one, vn_sat(v, f));
        const uint32_t fog = vn_fself(v, VN_MODE(0xFFFFFFFFu), g->zero, vn_fsub(v, g->one, f));
#undef VN_MODE
        vn_store_u(v, v->v_verts, vn_uadd(v, at, vn_u(v, 22)), vn_f_bits(v, fog));
    }
    // --taa: the clip position kept from pad - 1 (pad != 0).
    const uint32_t pad = VN_JOB(VN_J_PAD), keep = vn_op2(v, VN_OpINotEqual, v->t_bool, pad, vn_u(v, 0));
    vn_inst(&v->code, VN_OpSelectionMerge, 2, lin, 0u);
    vn_inst(&v->code, VN_OpBranchConditional, 3, keep, lkeep, lin);
    vn_inst(&v->code, VN_OpLabel, 1, lkeep);
    {
        const uint32_t vec = vn_id(v), ptr = vn_id(v);
        vn_inst(&v->code, VN_OpCompositeConstruct, 6, v->t_v4f, vec, clip[0], clip[1], clip[2], clip[3]);
        const uint32_t idx = vn_uadd(v, vn_op2(v, VN_OpISub, v->t_uint, pad, vn_u(v, 1)), g->i);
        vn_inst(&v->code, VN_OpAccessChain, 5, v->p_v4, ptr, v->v_kept, vn_i(v, 0), idx);
        vn_inst(&v->code, VN_OpStore, 2, ptr, vec);
    }
#undef VN_JOB
    vn_inst(&v->code, VN_OpBranch, 1, lin);
    vn_inst(&v->code, VN_OpLabel, 1, lin);
    vn_inst(&v->code, VN_OpBranch, 1, lend);
    vn_inst(&v->code, VN_OpLabel, 1, lend);
    vn_inst(&v->code, VN_OpReturn, 0);
    vn_inst(&v->code, VN_OpFunctionEnd, 0);

    // The module: header, capability, imports, memory model, entry point, mode, then the sections.
    VnWords m = {NULL, 0, 0, 0};
    vn_put(&m, 0x07230203u);
    vn_put(&m, 0x00010000u);   // SPIR-V 1.0 (as glslangValidator -V)
    vn_put(&m, 0);
    vn_put(&m, v->next);
    vn_put(&m, 0);
    vn_inst(&m, VN_OpCapability, 1, 1u);   // Shader
    const uint32_t glsl_pre[1] = {v->glsl};
    vn_string_inst(&m, VN_OpExtInstImport, 1, glsl_pre, "GLSL.std.450", 0, NULL);
    vn_inst(&m, VN_OpMemoryModel, 2, 0u, 1u);   // Logical GLSL450
    const uint32_t ep_pre[2] = {5u, fn}, ep_post[2] = {v->v_wg, v->v_lid};   // GLCompute
    vn_string_inst(&m, VN_OpEntryPoint, 2, ep_pre, "main", 2, ep_post);
    vn_inst(&m, VN_OpExecutionMode, 5, fn, 17u, 64u, 1u, 1u);   // LocalSize 64 1 1
    const int bad = v->ann.bad || v->glob.bad || v->code.bad;
    const VnWords *sec[3] = {&v->ann, &v->glob, &v->code};
    for (int i = 0; i < 3 && !bad; i++)
        for (size_t k = 0; k < sec[i]->n; k++) vn_put(&m, sec[i]->w[k]);
    free(v->ann.w);
    free(v->glob.w);
    free(v->code.w);
    free(v);
    free(g);
    if (bad || m.bad) {
        free(m.w);
        return 0;
    }
    *out = m.w;
    return m.n;
}
#endif
