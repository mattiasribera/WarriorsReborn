/* --fight-fx, the title's side (hle_fightfx.h). */
#include "hle_fightfx.h"
#include "combat_debug.h"
#include "hle_warp.h"
#include "platform.h"
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define STEP_COUNTER 0x005825fcu   /* ++ per 1/60 s step */
#define CHAR_POOL 0x004ff878u      /* humans */
#define CHAR_STRIDE 0x668u
#define CHAR_SLOTS HLE_CHAR_SLOTS
#define SITE_CONTACT 0x0014dbc0u   /* sub esp,0x34; push ebx; mov ebx,[esp+0x3c] */
#define SITE_WCONTACT 0x002a5250u  /* sub esp,0x18; push esi; mov esi,ecx */
#define SITE_DAMAGE 0x001867c0u    /* mov eax,[esp+8]; test eax,eax */

FightFxConfig hle_fightfx = FIGHT_FX_DEFAULTS;
int hle_fightfx_on;

static uint32_t rd32(uint32_t a) { uint32_t v; memcpy(&v, (const void *)(uintptr_t)a, 4); return v; }
static uint8_t rd8(uint32_t a) { return *(const uint8_t *)(uintptr_t)a; }
static void rdv(uint32_t a, float v[3]) { memcpy(v, (const void *)(uintptr_t)a, 12); }
static float rdf(uint32_t a) { float v; memcpy(&v, (const void *)(uintptr_t)a, 4); return v; }
static uint32_t step_now(void) { return rd32(STEP_COUNTER); }

static int human_index(uint32_t h) {
    if (h < CHAR_POOL || h >= CHAR_POOL + CHAR_SLOTS * CHAR_STRIDE || (h - CHAR_POOL) % CHAR_STRIDE) return -1;
    return (int)((h - CHAR_POOL) / CHAR_STRIDE);
}
static uint32_t body_of(int i) {
    const uint32_t h = CHAR_POOL + (uint32_t)i * CHAR_STRIDE, b = rd32(h + 0x170);
    return b && rd32(b + 0x34) == h ? b : 0;
}

/* The extent of a character's body part shapes (body +0x6c: every sphere and capsule on its bones,
 * whatever their flags: a knocked-down character's hurt flags may be off): bottom and top z and the
 * centre (x, y). Only shape points within EXTENT_NEAR of the character's position count (the table
 * 0x4fefe8 by the short at human +0x7a, as the hit test reads it): some parts sit at the world's
 * origin, not on the body (seen in the smoke runs: bodies "212 m tall"). 0 without any. */
#define EXTENT_NEAR 2.5f
static int extent(int i, float *bottom, float *top, float c[2]) {
    const uint32_t body = body_of(i);
    if (!body) return 0;
    float at[3];
    rdv(0x004fefe8u + 0x20u * (uint32_t)(int16_t)(rd32(CHAR_POOL + (uint32_t)i * CHAR_STRIDE + 0x7a) & 0xffff), at);
    float lo = 1e30f, hi = -1e30f, sx = 0, sy = 0;
    int n = 0;
    for (uint32_t s = rd32(body + 0x6c), guard = 0; s && guard < 64; s = rd32(s + 4), guard++) {
        float a[3], b[3], r;
        switch (rd8(s + 0x28)) {
        case 2: rdv(s + 0x30, a); memcpy(b, a, sizeof b); r = rdf(s + 0x2c); break;
        case 4: rdv(s + 0x2c, a); rdv(s + 0x3c, b); r = rdf(s + 0x4c); break;
        default: continue;
        }
        if (!(r > 0 && r < 2)) continue;
        for (int e = 0; e < 2; e++) {
            const float *p = e ? b : a;
            const float dx = p[0] - at[0], dy = p[1] - at[1], dz = p[2] - at[2];
            if (!(dx * dx + dy * dy + dz * dz < EXTENT_NEAR * EXTENT_NEAR)) continue;
            if (p[2] - r < lo) lo = p[2] - r;
            if (p[2] + r > hi) hi = p[2] + r;
            sx += p[0], sy += p[1], n++;
        }
    }
    if (!n) return 0;
    *bottom = lo, *top = hi;
    c[0] = sx / (float)n, c[1] = sy / (float)n;
    return 1;
}
int hle_fightfx_extent(int i, float *bottom, float *top, float c[2]) { return i >= 0 && i < CHAR_SLOTS && extent(i, bottom, top, c); }

/* ---- events (title threads) -> queue -> frame (render thread) ---- */

enum { EV_HIT, EV_WHIT, EV_BLOOD };
typedef struct { uint8_t kind; float p[3], ground; int amount; } Event;
#define QUEUE 64
static pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;
static Event queue[QUEUE];
static int queued;
static struct { float p[3]; uint32_t step; } last[CHAR_SLOTS];   /* each character's last contact */
static uint32_t n_hits, n_bleeds, n_falls;

static void push(const Event *e) {
    pthread_mutex_lock(&mx);
    if (queued < QUEUE) queue[queued++] = *e;   /* a burst beyond it in one frame is dropped */
    pthread_mutex_unlock(&mx);
}

static void contact(uint32_t c, int weapon) {
    if (!c || !rd32(c + 4) || !rd32(c + 0x34)) return;
    const int j = human_index(rd32(c + 0x30));
    if (j < 0) return;
    Event e = {weapon ? EV_WHIT : EV_HIT, {0, 0, 0}, 0, 0};
    rdv(c + 0x6c, e.p);
    pthread_mutex_lock(&mx);
    memcpy(last[j].p, e.p, sizeof e.p);
    last[j].step = step_now() | 1u;   /* 0: none */
    n_hits++;
    pthread_mutex_unlock(&mx);
    push(&e);
}

static void damage(uint32_t target, int amount) {
    const int j = human_index(target);
    if (j < 0 || amount <= 0) return;
    Event e = {EV_BLOOD, {0, 0, 0}, 0, amount};
    pthread_mutex_lock(&mx);
    const int near = last[j].step && (step_now() | 1u) - last[j].step <= FIGHTFX_BLOOD_STEPS;
    if (near) memcpy(e.p, last[j].p, sizeof e.p), n_bleeds++;
    pthread_mutex_unlock(&mx);
    float top, c[2];
    if (!near || !extent(j, &e.ground, &top, c)) return;
    push(&e);
}

static void on_contact(WarpFrame *f) { contact(rd32(f->esp + 4), 0); }
static void on_wcontact(WarpFrame *f) { contact(rd32(f->esp + 4), 1); }
static void on_damage(WarpFrame *f) { damage(rd32(f->esp + 4), (int)rd32(f->esp + 8)); }
/* With --combat-debug its handlers own the entries and pass the events on. */
static void cb_contact(uint32_t c, int weapon) { contact(c, weapon); }
static void cb_damage(uint32_t target, int amount) { damage(target, amount); }

static int hook(uint32_t site, int len, const uint8_t *expect, void (*fn)(WarpFrame *)) {
    if (memcmp((const void *)(uintptr_t)site, expect, (size_t)len)) return 0;
    uint8_t *stub = plat_alloc_exec(WARP_STUB_MAX);
    if (!stub) return 0;
    warp_build_watch_stub(stub, (uint32_t)(uintptr_t)fn, (const uint8_t *)(uintptr_t)site, len, site + (uint32_t)len);
    warp_write_jmp((uint8_t *)(uintptr_t)site, site, (uint32_t)(uintptr_t)stub, len);
    return 1;
}

static FightFx fx;

int hle_fightfx_install(void) {
    if (!hle_fightfx.on) return 0;
    ffx_reset(&fx, 0x5eed1234u);
    if (combat_debug_on) {
        combat_debug_contact_cb = cb_contact;
        combat_debug_damage_cb = cb_damage;
    } else {
        static const uint8_t cont[] = {0x83, 0xec, 0x34, 0x53, 0x8b, 0x5c, 0x24, 0x3c};
        static const uint8_t wcont[] = {0x83, 0xec, 0x18, 0x56, 0x8b, 0xf1};
        static const uint8_t dmg[] = {0x8b, 0x44, 0x24, 0x08, 0x85, 0xc0};
        const struct { uint32_t site; int len; const uint8_t *expect; void (*fn)(WarpFrame *); } sites[] = {
            {SITE_CONTACT, 8, cont, on_contact}, {SITE_WCONTACT, 6, wcont, on_wcontact}, {SITE_DAMAGE, 6, dmg, on_damage}};
        for (size_t k = 0; k < sizeof sites / sizeof sites[0]; k++)
            if (memcmp((const void *)(uintptr_t)sites[k].site, sites[k].expect, (size_t)sites[k].len)) {
                printf("[fight-fx] off: the title's bytes at %08x differ\n", sites[k].site);
                return 0;
            }
        for (size_t k = 0; k < sizeof sites / sizeof sites[0]; k++) hook(sites[k].site, sites[k].len, sites[k].expect, sites[k].fn);
    }
    hle_fightfx_on = 1;
    printf("[fight-fx] on: hit sparks, dust when someone falls, HD blood (pools of %d/%d/%d/%d particles)\n", FFX_SPARKS, FFX_DROPS,
           FFX_SPLATS, FFX_DUST);
    return 1;
}

static FfxFall falls[CHAR_SLOTS];
static float h_lo = 1e9f, h_hi;   /* the lowest and highest body heights seen since the last stats */
static uint32_t frame_step;
static double frame_ms_sum;
static uint32_t frame_n;

static double now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec * 1e-6;
}

int hle_fightfx_frame(FfxDraw *out, int max, int *n_alpha) {
    *n_alpha = 0;
    if (!hle_fightfx_on) return 0;
    const double t0 = now_ms();
    const uint32_t now = step_now(), steps = now - frame_step;
    if (!frame_step || steps > 600) {   /* the first frame, a level load or a long gap: start over */
        ffx_reset(&fx, fx.rng);
        memset(falls, 0, sizeof falls);
    }
    Event ev[QUEUE];
    pthread_mutex_lock(&mx);
    const int ne = queued;
    memcpy(ev, queue, (size_t)ne * sizeof *ev);
    queued = 0;
    pthread_mutex_unlock(&mx);
    for (int k = 0; k < ne; k++) {
        if (ev[k].kind == EV_BLOOD) ffx_blood(&fx, ev[k].p, ev[k].ground, ev[k].amount);
        else ffx_hit(&fx, ev[k].p, ev[k].kind == EV_WHIT);
    }
    if (frame_step && steps && steps <= 600) {
        for (int i = 0; i < CHAR_SLOTS; i++) {
            float bottom, top, c[2];
            if (!extent(i, &bottom, &top, c)) {
                falls[i].valid = 0;
                continue;
            }
            if (top - bottom < h_lo) h_lo = top - bottom;
            if (top - bottom > h_hi) h_hi = top - bottom;
            if (ffx_fall_update(&falls[i], top - bottom, now)) {
                const float p[3] = {c[0], c[1], bottom};
                ffx_dust(&fx, p);
                n_falls++;
            }
        }
        ffx_step(&fx, (float)steps / 60.0f);
    }
    frame_step = now ? now : 1;
    const int n = ffx_snapshot(&fx, out, max, n_alpha);
    frame_ms_sum += now_ms() - t0;
    frame_n++;
    return n;
}

void hle_fightfx_stats(uint32_t *hits, uint32_t *bleeds, uint32_t *falls_out, double *frame_ms, float heights[2]) {
    pthread_mutex_lock(&mx);
    *hits = n_hits, *bleeds = n_bleeds;
    pthread_mutex_unlock(&mx);
    *falls_out = n_falls;
    *frame_ms = frame_n ? frame_ms_sum / frame_n : 0;
    frame_ms_sum = 0, frame_n = 0;
    heights[0] = h_lo < 1e8f ? h_lo : 0, heights[1] = h_hi;
    h_lo = 1e9f, h_hi = 0;
}
