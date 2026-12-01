/* --char-hair: hair with volume, a silhouette and modern
 * strand shading for every character.
 *
 * The title paints each character's hair into its one opaque skin, on the head's triangles, so a
 * head reads as a painted helmet: no volume, a hard silhouette, and (under --char-pbr) a crown washed
 * grey by the key light from above. --char-hair (needs --char-lighting; turns --hair's mask on; best
 * with --char-pbr) adds, on the player's machine and from the player's own files:
 *
 *   - shells: each GPU-skinned character draw's hair triangles (a triangle with hair texels in the
 *     skin's hair mask, hair.h; char_hair_tri_has_hair) are drawn again CHAR_HAIR shells times, each
 *     layer k of n offset in the bind pose along the vertex normal by length x t (t = k / n) and a
 *     little down (gravity: CHAR_HAIR_DROOP x length x t^2; char_hair_shell_pos), and skinned by the
 *     same bone palette and vertex program as the character (renderer_draw_skinned_lit), right after
 *     it. A shell fragment keeps only the strands that reach its layer: strands run along the mask's
 *     flow in soft clumps, each reaching 82-100 % of the hair's length and thinning near its tip,
 *     clipped by the mask's weight per texel; the rest is discarded (alpha test, a TAA-friendly
 *     dither at the edges);
 *   - a level of detail: fewer shells with the distance (char_hair_lod), none far away;
 *   - --char-hair-shells 0: no shells at all (no hair mesh built, no layer drawn, none of the frame's
 *     budget used): only the strand shading below, on the painted hair of the character's own draw;
 *   - strand shading (shaders/hair.glsl, all lit hair texels of the draws marked by
 *     renderer_set_hair_shell): a strand tangent from the mask's flow (under --char-hair the flow runs
 *     from the crown down and back: char_hair_strand_dir) through the texture mapping, two shifted
 *     longitudinal lobes (Marschner's R, white, and TRT, tinted by the hair's own colour squared), a
 *     Kajiya-Kay diffuse that keeps the hair's albedo dark and rich (no grey wash from a top light),
 *     and self-shadowing towards the roots (the scalp under the shells, the inner layers).
 *
 * Off (the default): nothing is recorded or drawn and every draw is shaded exactly as before. This
 * header holds the options and the game-independent math (static inline: hair.c and hle_d3d.c use
 * it without a link dependency), tested by tests/char_hair_test.c. */
#ifndef CHAR_HAIR_H
#define CHAR_HAIR_H
#include <math.h>
#include <stddef.h>
#include <stdint.h>

#define CHAR_HAIR_SHELLS_DEFAULT 6
#define CHAR_HAIR_SHELLS_MIN 0      /* 0: the strand shading only (no shell layers, none of the budget) */
#define CHAR_HAIR_SHELLS_MAX 32
#define CHAR_HAIR_LENGTH_DEFAULT 0.012f   /* world units (the rig's metres): 1.2 cm */
#define CHAR_HAIR_LENGTH_MIN 0.002f
#define CHAR_HAIR_LENGTH_MAX 0.08f
typedef struct {
    int on;          /* --char-hair / --no-char-hair (default off; needs --char-lighting) */
    int shells;      /* --char-hair-shells N (CHAR_HAIR_SHELLS_MIN..MAX) at full detail; 0: strand shading only */
    float length;    /* --char-hair-length F (world units; CHAR_HAIR_LENGTH_MIN..MAX): the outer shell's offset */
} CharHairConfig;
#define CHAR_HAIR_DEFAULTS {0, CHAR_HAIR_SHELLS_DEFAULT, CHAR_HAIR_LENGTH_DEFAULT}

/* Parses one option (val: the next argument or NULL). Returns the arguments consumed (1 or 2), 0
 * when opt is not a char-hair option, -1 for a missing or out-of-range value (c unchanged). */
int char_hair_arg(CharHairConfig *c, const char *opt, const char *val);

/* ---- Shells ---- */
#define CHAR_HAIR_DROOP 0.2f        /* the tips fall this share of the length down (bind pose, model -z) */
/* Layer k (1..n) of n: its height in the hair, t = k / n (0 for k outside 1..n). */
static inline float char_hair_layer_t(int k, int n) { return n > 0 && k >= 1 && k <= n ? (float)k / (float)n : 0.0f; }
/* A shell vertex: pos + nrm x length x t + (0, 0, -1) x CHAR_HAIR_DROOP x length x t^2 (bind pose,
 * model space, z up; nrm unit or not: it is normalised; a zero normal gives only the droop). */
static inline void char_hair_shell_pos(const float pos[3], const float nrm[3], float t, float length, float out[3]) {
    const float l = sqrtf(nrm[0] * nrm[0] + nrm[1] * nrm[1] + nrm[2] * nrm[2]);
    const float k = l > 1e-12f ? length * t / l : 0.0f;
    out[0] = pos[0] + nrm[0] * k;
    out[1] = pos[1] + nrm[1] * k;
    out[2] = pos[2] + nrm[2] * k - CHAR_HAIR_DROOP * length * t * t;
}

/* ---- Level of detail ----
 * The shells drawn for a character at view distance dist (world units) with n at full detail: n up
 * to CHAR_HAIR_LOD_NEAR, then n x NEAR / dist rounded (at least CHAR_HAIR_LOD_MIN, or n if smaller),
 * none from CHAR_HAIR_LOD_FAR (and for a distance that is not a positive number: behind the camera). */
#define CHAR_HAIR_LOD_NEAR 2.0f
#define CHAR_HAIR_LOD_FAR 16.0f
#define CHAR_HAIR_LOD_MIN 2
static inline int char_hair_lod(int n, float dist) {
    if (n <= 0 || !(dist > 0.0f) || dist >= CHAR_HAIR_LOD_FAR) return 0;
    if (dist <= CHAR_HAIR_LOD_NEAR) return n;
    int k = (int)lrintf((float)n * CHAR_HAIR_LOD_NEAR / dist);
    const int lo = n < CHAR_HAIR_LOD_MIN ? n : CHAR_HAIR_LOD_MIN;
    return k < lo ? lo : k > n ? n : k;
}

/* The layer (of the full stack's 1..n) that a reduced stack of m layers draws as its i-th (1..m):
 * evenly spread, round(i x n / m), so the stack keeps its length and its outer layer; 0 outside. A
 * character's shell copies are built once for the full stack (its t = k / n) and a distant one draws
 * a subset. */
static inline int char_hair_lod_layer(int i, int m, int n) {
    if (m <= 0 || n <= 0 || i < 1 || i > m) return 0;
    const int k = (int)lrintf((float)i * (float)n / (float)m);
    return k < 1 ? 1 : k > n ? n : k;
}

/* The frame's budget of shell layers (all characters): a character drawn when `used` layers are
 * already drawn this frame gets the `want` its distance gives while they fit, then what is left, then
 * none (budget 0: no limit). The GPU cost grows with the layers drawn, so a crowd costs no more than
 * CHAR_HAIR_FRAME_LAYERS layers (the characters drawn first, usually the nearest, keep theirs). */
#define CHAR_HAIR_FRAME_LAYERS 24
static inline int char_hair_budget(int want, int used, int budget) {
    if (want <= 0) return 0;
    if (budget <= 0) return want;
    const int left = budget - used;
    return left <= 0 ? 0 : want < left ? want : left;
}

/* The frame's budget shared out before drawing: n characters at view distances dist each wanting
 * want[i] layers (char_hair_lod) get theirs nearest first (equal distances in their order) while the
 * budget lasts (char_hair_budget), into out[i]. n is small (the frame's characters): insertion order
 * by distance, O(n^2). */
static inline void char_hair_allot(const float *dist, const int *want, int n, int budget, int *out) {
    int used = 0;
    for (int i = 0; i < n; i++) out[i] = -1;
    for (int k = 0; k < n; k++) {
        int best = -1;
        for (int i = 0; i < n; i++)
            if (out[i] < 0 && (best < 0 || dist[i] < dist[best])) best = i;
        out[best] = char_hair_budget(want[best], used, budget);
        used += out[best];
    }
}

/* ---- Which triangles grow hair ----
 * A triangle (its three texture coordinates, wrapped as the sampler does) has hair when the hair
 * mask (mw x mh words, hair.h: R the weight) holds at least thresh at one of its corners, its edges'
 * midpoints or its centre (nearest texel). */
#define CHAR_HAIR_TRI_THRESH 64
static inline uint32_t char_hair_mask_at(const uint32_t *mask, uint32_t mw, uint32_t mh, float u, float v) {
    long x = (long)floorf(u * (float)mw), y = (long)floorf(v * (float)mh);
    x %= (long)mw;
    y %= (long)mh;
    if (x < 0) x += (long)mw;
    if (y < 0) y += (long)mh;
    return mask[(size_t)y * mw + (size_t)x];
}
static inline int char_hair_tri_has_hair(const uint32_t *mask, uint32_t mw, uint32_t mh, const float uv[3][2], uint32_t thresh) {
    if (!mask || !mw || !mh) return 0;
    for (int s = 0; s < 7; s++) {
        float u, v;
        if (s < 3) u = uv[s][0], v = uv[s][1];
        else if (s < 6) u = 0.5f * (uv[s - 3][0] + uv[(s - 2) % 3][0]), v = 0.5f * (uv[s - 3][1] + uv[(s - 2) % 3][1]);
        else u = (uv[0][0] + uv[1][0] + uv[2][0]) / 3, v = (uv[0][1] + uv[1][1] + uv[2][1]) / 3;
        if (!isfinite(u) || !isfinite(v)) return 0;
        if ((char_hair_mask_at(mask, mw, mh, u, v) >> 16 & 255) >= thresh) return 1;
    }
    return 0;
}
/* The hair's own small mesh: of a triangle list idx (ni indices into nv vertices; out-of-range
 * triangles are dropped), the triangles whose flag in tri (ni / 3 bytes) is set, with their vertices
 * renumbered in order of first use: verts (at least nv words) gets the original vertex of each new
 * one, out (at least ni words) the new triangles, map nv words of scratch. Returns the new vertex
 * count; *nout the indices. */
static inline uint32_t char_hair_compact(const uint32_t *idx, uint32_t ni, const uint8_t *tri, uint32_t nv, uint32_t *map, uint32_t *verts,
                                         uint32_t *out, uint32_t *nout) {
    /* map: nv words of scratch (old vertex -> new + 1, 0 = not yet) */
    uint32_t hv = 0, no = 0;
    for (uint32_t i = 0; i < nv; i++) map[i] = 0;
    for (uint32_t t = 0; t + 3 <= ni; t += 3) {
        if (!tri[t / 3]) continue;
        if (idx[t] >= nv || idx[t + 1] >= nv || idx[t + 2] >= nv) continue;
        for (int j = 0; j < 3; j++) {
            const uint32_t v = idx[t + (uint32_t)j];
            if (!map[v]) {
                verts[hv] = v;
                map[v] = ++hv;
            }
            out[no++] = map[v] - 1;
        }
    }
    *nout = no;
    return hv;
}

/* ---- Strand direction ----
 * Down the hair at a point p (normal n) of a head whose crown (the top of the head, a little back)
 * is crown and whose face looks along fwd (horizontal), bind pose, z up: the direction away from the
 * crown along the surface (the radial combing of a whorl), blended with gravity (down and a little
 * back, along the surface): radial weight CHAR_HAIR_RADIAL at most, less where the point is near
 * the crown (its radial part is short there). Unit and in the tangent plane; when both are
 * degenerate, (0, 0, -1) along the surface or, failing that, -fwd. */
#define CHAR_HAIR_RADIAL 0.6f
#define CHAR_HAIR_BACK 0.35f        /* gravity's backward share */
static inline float char_hair_tangent_(const float v[3], const float n[3], float o[3]) {
    const float k = v[0] * n[0] + v[1] * n[1] + v[2] * n[2];
    o[0] = v[0] - k * n[0], o[1] = v[1] - k * n[1], o[2] = v[2] - k * n[2];
    return sqrtf(o[0] * o[0] + o[1] * o[1] + o[2] * o[2]);
}
static inline void char_hair_strand_dir(const float p[3], const float n_in[3], const float crown[3], const float fwd[3], float out[3]) {
    float n[3] = {n_in[0], n_in[1], n_in[2]};
    const float nl = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    if (nl > 1e-12f) n[0] /= nl, n[1] /= nl, n[2] /= nl;
    else n[0] = 0, n[1] = 0, n[2] = 1;
    const float r[3] = {p[0] - crown[0], p[1] - crown[1], p[2] - crown[2]};
    const float rl = sqrtf(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
    float rt[3], gt[3];
    const float rtl = char_hair_tangent_(r, n, rt);
    const float g[3] = {-CHAR_HAIR_BACK * fwd[0], -CHAR_HAIR_BACK * fwd[1], -1.0f};
    const float gtl = char_hair_tangent_(g, n, gt);
    const float wr = rl > 1e-9f ? CHAR_HAIR_RADIAL * fminf(1.0f, 1.5f * rtl / rl) : 0.0f;
    float d[3] = {0, 0, 0};
    for (int k = 0; k < 3; k++) d[k] = (rtl > 1e-9f ? rt[k] / rtl * wr : 0.0f) + (gtl > 1e-6f ? gt[k] / gtl * (1.0f - wr) : 0.0f);
    float dl = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (dl < 1e-4f) {
        const float b[3] = {-fwd[0], -fwd[1], -fwd[2]};
        dl = char_hair_tangent_(b, n, d);
        if (dl < 1e-6f) d[0] = 0, d[1] = 0, d[2] = -1, dl = 1;
    }
    out[0] = d[0] / dl, out[1] = d[1] / dl, out[2] = d[2] / dl;
}

#endif
