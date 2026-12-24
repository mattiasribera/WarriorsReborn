/* --lamp-lights options, halo sprites, clustering, tracking and falloff (lamp_lights.h). */
#include "lamp_lights.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

static int parse_float(const char *v, float lo, float hi, float *out) {
    char *end;
    if (!v || !*v) return -1;
    float f = (float)strtod(v, &end);
    if (*end || !(f >= lo && f <= hi)) return -1;   /* NaN fails the range check */
    *out = f;
    return 0;
}

int lamp_lights_arg(LampLightsConfig *c, const char *opt, const char *val) {
    if (!strcmp(opt, "--lamp-lights") || !strcmp(opt, "--no-lamp-lights")) {
        c->on = opt[2] == 'l';
        return 1;
    }
    if (!strcmp(opt, "--lamp-lights-strength")) return parse_float(val, LAMP_STRENGTH_MIN, LAMP_STRENGTH_MAX, &c->strength) ? -1 : 2;
    if (!strcmp(opt, "--light-walls")) {
        if (!val || (strcmp(val, "0") && strcmp(val, "1"))) return -1;
        c->walls = val[0] == '1';
        return 2;
    }
    if (!strcmp(opt, "--lamp-flicker") || !strcmp(opt, "--no-lamp-flicker")) {
        c->flicker = opt[2] == 'l';
        return 1;
    }
    return 0;
}

int lamp_view_to_world(const float view[16], float out[3][4]) {
    /* view = A w + t with A[c][k] = view[4k + c], t = view[12..14]: w = A^-1 (view - t). */
    double a[3][3], inv[3][3];
    for (int c = 0; c < 3; c++)
        for (int k = 0; k < 3; k++) a[c][k] = view[4 * k + c];
    const double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                       a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
    if (!(fabs(det) > 1e-12)) return -1;   /* NaN fails too */
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) {
            /* the cofactor of a[c][r] over the determinant (the adjugate's entry r, c) */
            const int r0 = (c + 1) % 3, r1 = (c + 2) % 3, c0 = (r + 1) % 3, c1 = (r + 2) % 3;
            inv[r][c] = (a[r0][c0] * a[r1][c1] - a[r0][c1] * a[r1][c0]) / det;
        }
    for (int r = 0; r < 3; r++) {
        double t = 0;
        for (int k = 0; k < 3; k++) {
            out[r][k] = (float)inv[r][k];
            t += inv[r][k] * view[12 + k];
        }
        out[r][3] = (float)-t;
    }
    return 0;
}

int lamp_sprite_quad(const float (*world)[3], const uint32_t *argb, int nv, LampSprite *out) {
    if (nv < 3 || nv > 6) return -1;
    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f}, sum[3] = {0, 0, 0}, col[4] = {0, 0, 0, 0};
    for (int i = 0; i < nv; i++) {
        for (int a = 0; a < 3; a++) {
            const float p = world[i][a];
            sum[a] += p;
            lo[a] = p < lo[a] ? p : lo[a];
            hi[a] = p > hi[a] ? p : hi[a];
        }
        const uint32_t c = argb[i];
        col[0] += (c >> 16 & 255) / 255.0f;
        col[1] += (c >> 8 & 255) / 255.0f;
        col[2] += (c & 255) / 255.0f;
        col[3] += (c >> 24) / 255.0f;
    }
    float size = 0;
    for (int a = 0; a < 3; a++) size = hi[a] - lo[a] > size ? hi[a] - lo[a] : size;
    for (int a = 0; a < 4; a++) col[a] /= (float)nv;
    const float peak = fmaxf(col[0], fmaxf(col[1], col[2])), weight = col[3] * peak;
    if (!(size >= LAMP_MIN_SIZE) || !(weight >= LAMP_MIN_WEIGHT) || !(peak >= LAMP_MIN_PEAK)) return -1;
    for (int a = 0; a < 3; a++) {
        out->pos[a] = sum[a] / (float)nv;
        out->rgb[a] = col[a];
    }
    out->size = size;
    out->weight = weight;
    return 0;
}

static float dist2(const float a[3], const float b[3]) {
    const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return x * x + y * y + z * z;
}

uint32_t lamp_cluster(LampSprite *s, uint32_t n) {
    /* Repeated pairwise merging until no pair is close: the result does not depend on which pair
     * of one lamp's quads is merged first. */
    int merged = 1;
    while (merged && n > 1) {
        merged = 0;
        for (uint32_t i = 0; i < n && !merged; i++)
            for (uint32_t j = i + 1; j < n && !merged; j++) {
                const float r = LAMP_MERGE * fmaxf(s[i].size, s[j].size);
                if (dist2(s[i].pos, s[j].pos) > r * r) continue;
                const float wi = s[i].weight, wj = s[j].weight, w = wi + wj;
                for (int a = 0; a < 3; a++) {
                    s[i].pos[a] = (s[i].pos[a] * wi + s[j].pos[a] * wj) / w;
                    s[i].rgb[a] = (s[i].rgb[a] * wi + s[j].rgb[a] * wj) / w;
                }
                s[i].weight = w;
                s[i].size = fmaxf(s[i].size, s[j].size);
                s[j] = s[--n];
                merged = 1;
            }
    }
    return n;
}

float lamp_radius(float size) {
    const float r = LAMP_RADIUS_SCALE * size;
    return r < LAMP_RADIUS_MIN ? LAMP_RADIUS_MIN : r > LAMP_RADIUS_MAX ? LAMP_RADIUS_MAX : r;
}

void lamp_tracker_reset(LampTracker *k) {
    memset(k, 0, sizeof *k);
    k->next_id = 1;
}

static float priority(const LampTrack *t, const float eye[3]) {
    const float r = lamp_radius(t->size);
    return t->weight * t->level * r * r / (dist2(t->pos, eye) + r * r) * (t->shown ? LAMP_KEEP : 1.0f);
}

uint32_t lamp_track_update(LampTracker *k, const LampSprite *s, uint32_t n, const float eye[3], LampLight *out, uint32_t cap,
                           int (*in_view)(const float pos[3], void *ctx), void *ctx) {
    const uint32_t old = k->n;
    for (uint32_t i = 0; i < old; i++) k->t[i].matched = 0;
    /* Each sprite to the nearest unmatched old track within its match distance; sprites are taken
     * by weight (the brightest first), so a faint neighbour does not steal a lamp's track. */
    static uint8_t used[LAMP_TRACK_MAX];
    uint8_t taken[1024];
    const uint32_t ns = n < sizeof taken ? n : (uint32_t)sizeof taken;
    memset(taken, 0, ns);
    memset(used, 0, sizeof used);
    for (uint32_t step = 0; step < ns; step++) {
        uint32_t best = ns;
        for (uint32_t j = 0; j < ns; j++)
            if (!taken[j] && (best == ns || s[j].weight > s[best].weight)) best = j;
        taken[best] = 1;
        const LampSprite *sp = &s[best];
        const float m = fmaxf(LAMP_MATCH_MIN, 0.5f * lamp_radius(sp->size));
        uint32_t ti = old;
        float bd = m * m;
        for (uint32_t i = 0; i < old; i++) {
            if (k->t[i].matched) continue;
            const float d = dist2(k->t[i].pos, sp->pos);
            if (d <= bd) {
                bd = d;
                ti = i;
            }
        }
        if (ti < old) {   /* ease towards the sprite: halos jitter, flicker and change size a little */
            LampTrack *t = &k->t[ti];
            for (int a = 0; a < 3; a++) {
                t->pos[a] += 0.25f * (sp->pos[a] - t->pos[a]);
                t->rgb[a] += 0.25f * (sp->rgb[a] - t->rgb[a]);
            }
            t->size += 0.25f * (sp->size - t->size);
            t->weight += 0.25f * (sp->weight - t->weight);
            t->level = fminf(1.0f, t->level + LAMP_FADE);
            t->matched = 1;
            t->held = 0;
        } else if (k->n < LAMP_TRACK_MAX) {   /* a new light, faded in from 0 */
            LampTrack *t = &k->t[k->n++];
            memset(t, 0, sizeof *t);
            memcpy(t->pos, sp->pos, sizeof t->pos);
            memcpy(t->rgb, sp->rgb, sizeof t->rgb);
            t->size = sp->size;
            t->weight = sp->weight;
            t->id = k->next_id++;
            t->matched = 1;
        }
    }
    /* Unmatched old tracks fade (unless held out of view); those at 0 are dropped (new tracks start
     * at 0 and stay). */
    uint32_t w = 0;
    for (uint32_t i = 0; i < k->n; i++) {
        LampTrack *t = &k->t[i];
        if (i < old && !t->matched && in_view && t->held < LAMP_HOLD && !in_view(t->pos, ctx)) {
            t->held++;
        } else if (i < old && !t->matched) {
            t->level -= LAMP_FADE;
            if (t->level <= 1e-4f) continue;
        }
        k->t[w++] = *t;
    }
    k->n = w;
    /* The cap: highest priority first (selection, cap is small). */
    if (cap > LAMP_MAX_LIGHTS) cap = LAMP_MAX_LIGHTS;
    float pr[LAMP_TRACK_MAX];
    for (uint32_t i = 0; i < k->n; i++) {
        pr[i] = k->t[i].level > 0 ? priority(&k->t[i], eye) : -1;
        used[i] = 0;
    }
    uint32_t no = 0;
    while (no < cap) {
        uint32_t best = k->n;
        for (uint32_t i = 0; i < k->n; i++)
            if (!used[i] && pr[i] > 0 && (best == k->n || pr[i] > pr[best])) best = i;
        if (best == k->n) break;
        used[best] = 1;
        const LampTrack *t = &k->t[best];
        LampLight *l = &out[no++];
        memcpy(l->pos, t->pos, sizeof l->pos);
        memcpy(l->rgb, t->rgb, sizeof l->rgb);
        l->radius = lamp_radius(t->size);
        l->intensity = fminf(t->weight, 1.0f) * t->level;   /* merged quads rank higher, not brighter */
        l->id = t->id;
    }
    for (uint32_t i = 0; i < k->n; i++) k->t[i].shown = used[i];
    return no;
}

float lamp_falloff(float d, float r) {
    if (!(r > 0)) return 0;
    const float x = d / r;
    if (x >= 1) return 0;
    const float x2 = x * x, a = 1 - x2;
    return a * a / (1 + LAMP_FALLOFF_K * x2);
}

/* ---- --lamp-flicker ---- */
static uint32_t mix32(uint32_t h) {
    h ^= h >> 16;
    h *= 0x7FEB352Du;
    h ^= h >> 15;
    h *= 0x846CA68Bu;
    h ^= h >> 16;
    return h;
}
/* A number in [0, 1) from the seed, a slot k and a channel. */
static float roll(uint32_t seed, int64_t k, uint32_t ch) {
    const uint32_t h = mix32(seed ^ mix32((uint32_t)k ^ mix32((uint32_t)(k >> 32) + 0x9E3779B9u * (ch + 1))));
    return (h >> 8) / 16777216.0f;
}

uint32_t lamp_flicker_seed(const float pos[3]) {
    uint32_t h = 0x2545F491u;
    for (int a = 0; a < 3; a++) h = mix32(h ^ (uint32_t)(int32_t)floorf(pos[a] / LAMP_FLICKER_CELL) * 0x9E3779B1u);
    return h;
}

int lamp_flicker_chosen(uint32_t seed) { return mix32(seed ^ 0xA5A5F00Du) % LAMP_FLICKER_ONE_IN == 0; }

/* A dip over u in [0, 1]: a quick fall (the first 30%), a slower recovery; 0 outside. */
static float dip(float u) {
    if (!(u > 0 && u < 1)) return 0;
    const float x = u < 0.3f ? u / 0.3f : 1 - (u - 0.3f) / 0.7f;
    return x * x * (3 - 2 * x);
}

#define FLICKER_STUTTER_P 0.02f   /* per slot: about once every 75 s */
#define FLICKER_DIP_P 0.17f       /* per slot: about once every 8-9 s */
float lamp_flicker(uint32_t seed, double t) {
    if (!lamp_flicker_chosen(seed)) return 1.0f;
    /* the hum: smooth value noise at 5 knots a second */
    const double x = t * 5.0, xf = floor(x);
    const int64_t xk = (int64_t)xf;
    const float u = (float)(x - xf), su = u * u * (3 - 2 * u);
    const float a = roll(seed, xk, 0), b = roll(seed, xk + 1, 0);
    float f = 1.0f - LAMP_FLICKER_HUM * (a + (b - a) * su);
    /* the slot's event */
    const double sf = floor(t / LAMP_FLICKER_SLOT_S);
    const int64_t k = (int64_t)sf;
    const float in = (float)(t - sf * LAMP_FLICKER_SLOT_S);   /* seconds into the slot */
    const float r = roll(seed, k, 1);
    float d = 0;
    if (r < FLICKER_STUTTER_P) {   /* the dying lamp: LAMP_FLICKER_STUTTER_DIPS deep dips, a gap apart */
        const float len = 0.15f, gap = LAMP_FLICKER_STUTTER_GAP_MS / 1000.0f;
        for (int i = 0; i < LAMP_FLICKER_STUTTER_DIPS; i++) {
            const float depth = 0.55f + 0.15f * roll(seed, k, 10 + i);
            d = fmaxf(d, depth * dip((in - 0.1f - i * gap) / len));
        }
    } else if (r < FLICKER_STUTTER_P + FLICKER_DIP_P) {   /* a brief dip somewhere in the slot */
        const float len = (0.1f + 0.15f * roll(seed, k, 2)) * (LAMP_FLICKER_DIP_MS / 250.0f);
        const float at = roll(seed, k, 3) * ((float)LAMP_FLICKER_SLOT_S - len);
        const float depth = 0.25f + 0.4f * roll(seed, k, 4);
        d = depth * dip((in - at) / len);
    }
    f *= 1.0f - d;
    return f < LAMP_FLICKER_MIN ? LAMP_FLICKER_MIN : f;
}

void lamp_flicker_reset(LampFlicker *f) { memset(f, 0, sizeof *f); }

static uint32_t flicker_seed_of(LampFlicker *f, const LampLight *l) {
    for (uint32_t i = 0; i < f->nids; i++)
        if (f->ids[i].id == l->id) return f->ids[i].seed;
    const uint32_t seed = lamp_flicker_seed(l->pos);
    uint32_t at = f->nids < LAMP_TRACK_MAX ? f->nids++ : f->next;
    if (f->nids == LAMP_TRACK_MAX && at == f->next) f->next = (f->next + 1) % LAMP_TRACK_MAX;
    f->ids[at].id = l->id;
    f->ids[at].seed = seed;
    return seed;
}

void lamp_flicker_update(LampFlicker *f, const LampLight *l, uint32_t n) {
    f->n = 0;
    for (uint32_t i = 0; i < n && f->n < LAMP_MAX_LIGHTS; i++) {
        const uint32_t seed = flicker_seed_of(f, &l[i]);
        if (!lamp_flicker_chosen(seed)) continue;
        LampFlickerSpot *s = &f->s[f->n++];
        memcpy(s->pos, l[i].pos, sizeof s->pos);
        s->reach = fmaxf(LAMP_MATCH_MIN, 0.5f * l[i].radius);
        s->seed = seed;
    }
}

float lamp_flicker_at(const LampFlicker *f, const float pos[3], double t) {
    int best = -1;
    float bd = 0;
    for (uint32_t i = 0; i < f->n; i++) {
        const float d = dist2(f->s[i].pos, pos);
        if (d <= f->s[i].reach * f->s[i].reach && (best < 0 || d < bd)) best = (int)i, bd = d;
    }
    return best < 0 ? 1.0f : lamp_flicker(f->s[best].seed, t);
}

void lamp_flicker_apply(const LampFlicker *f, LampLight *l, uint32_t n, double t) {
    for (uint32_t i = 0; f->n && i < n; i++) l[i].intensity *= lamp_flicker_at(f, l[i].pos, t);
}
