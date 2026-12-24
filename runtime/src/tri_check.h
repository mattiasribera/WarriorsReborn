/* --tri-check (or XB_TRI_CHECK=1): an opt-in detector for broken post-transform geometry, the
 * "black triangles" / "stretched triangle out of a head" reports. Every replayed draw's clip
 * positions are checked for non-finite values and for exploded vertices (far outside the draw's
 * own robust bounds); hits are logged with the draw's path, program and mesh hash. Off by
 * default: nothing is checked or printed. Game-independent (tests/tri_check_test.c).
 * Draws whose vertices the device computes (GPU skinning, GPU world programs) are checked over the
 * device's own vertices wherever the renderer runs: in this process (renderer_set_vertex_check) or in
 * the render64 helper, whose hits come back in its per-frame acks (render_rec.c, tri_check_remote). */
#ifndef TRI_CHECK_H
#define TRI_CHECK_H
#include <stddef.h>
#include <stdint.h>

/* An exploded vertex lies more than TRI_CHECK_SPREAD times the draw's robust extent outside its
 * robust box (the 10th to 90th percentile of x, y and w over a sample of its vertices). */
#define TRI_CHECK_SPREAD 32.0f
#define TRI_CHECK_MIN_VERTS 12   /* fewer vertices: only the non-finite test */

typedef struct {
    uint32_t nonfinite;    /* vertices with a NaN or infinite x, y, z or w */
    uint32_t outliers;     /* finite vertices outside the robust box by more than the spread */
    uint32_t tris;         /* spike triangles: a non-finite vertex, or from inside the box out to an exploded one */
    uint32_t worst;        /* the worst vertex (first non-finite, else the farthest outlier) */
    float ratio;           /* its distance outside the box in units of the box extent (inf: non-finite) */
    float lo[3], hi[3];    /* the robust box (x, y, w) */
} TriCheckResult;

/* Checks nv vertices (x, y, z, w at xyzw + i * stride floats) and the ni indices into them;
 * returns 1 when it has a spike triangle (r filled either way). */
int tri_check_draw(const float *xyzw, size_t stride, uint32_t nv, const uint32_t *idx, uint32_t ni, TriCheckResult *r);

/* A device draw with spike triangles: the tag set before it was drawn (renderer_set_draw_tag), whether a
 * translated pipeline (--vsh-native, 1) or the interpreter (0) computed its vertices, the result and its
 * worst vertex (x, y, z, w). All 4-byte fields: the same layout in i386 and x86_64. */
typedef struct {
    uint32_t tag, native;
    TriCheckResult r;
    float worst[4];
} TriCheckHit;
#define TRI_CHECK_BATCH_HITS 32
/* Device draws checked since the batch was zeroed: every draw and hit counted, the first
 * TRI_CHECK_BATCH_HITS hits kept in detail. */
typedef struct {
    uint32_t checked, hits, n;
    uint64_t tris;
    TriCheckHit hit[TRI_CHECK_BATCH_HITS];
} TriCheckBatch;
/* tri_check_draw of one device draw into b; returns 1 when it has a spike triangle. */
int tri_check_batch_add(TriCheckBatch *b, const float *xyzw, size_t stride, uint32_t nv, const uint32_t *idx, uint32_t ni, uint32_t tag,
                        uint32_t native);
/* Adds src's counts to dst and appends its kept hits while dst has room. */
void tri_check_batch_merge(TriCheckBatch *dst, const TriCheckBatch *src);
/* The game side of --render-process helper: the helper's device checks of the frames acknowledged since the
 * last call, delivered at a frame end on the thread that makes the renderer calls (render_rec.c). NULL (the
 * default): dropped. Set by hle_d3d.c while --tri-check is on. */
extern void (*tri_check_remote)(const TriCheckBatch *b);

#endif
