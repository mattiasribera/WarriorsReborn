/* Read-ahead for streamed wave bank entries (see audio_stream.h). */
#define _GNU_SOURCE
#include "audio_stream.h"
#include "platform.h"
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { SLOT_EMPTY, SLOT_LOADING, SLOT_READY };
typedef struct {
    int state;
    uint32_t grain;
    uint32_t got;            /* bytes the read returned (READY) */
} Slot;

struct AStream {
    AStream *next;
    int fd;
    uint64_t base;
    uint32_t length;
    AStreamPlan plan;
    int nslots;
    int dead;                /* closed while a read was in flight: the I/O thread frees it */
    int inflight;
    Slot slot[ASTREAM_SLOTS];
    uint8_t *data;           /* nslots * ASTREAM_GRAIN */
};

static pthread_mutex_t st_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t st_wake = PTHREAD_COND_INITIALIZER;
static AStream *streams;
static pthread_t io_thread;
static int io_started, io_quit;
static AStreamStats stats;
static AStreamReadFn read_fn;

void astream_set_read_fn(AStreamReadFn fn) { read_fn = fn; }
ssize_t astream_pread(int fd, void *buf, size_t len, uint64_t off) {
    AStreamReadFn fn = read_fn;
    return fn ? fn(fd, buf, len, off) : plat_pread(fd, buf, len, off);
}

static uint64_t now_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
}

int astream_wanted(const AStreamPlan *p, uint32_t length, uint32_t *grains, int max) {
    uint32_t unit = p->unit ? p->unit : 1, pos = p->pos;
    uint32_t start = (p->loop_length ? p->loop_start : 0) / unit * unit;
    int loops = p->loops, n = 0;
    /* The current pass, the next one and (for a counted loop) the final pass to the entry's end:
     * further repeats read the same grains again. */
    for (int pass = 0; pass < 3 && n < max; pass++) {
        uint64_t end = (p->loop_length && loops ? (uint64_t)p->loop_start + p->loop_length : length) / unit * unit;
        if (end > length) end = length;   /* the reader ends there (no bytes past the entry) */
        for (uint64_t b = pos; b < end && n < max;) {
            uint32_t g = (uint32_t)(b / ASTREAM_GRAIN);
            int seen = 0;
            for (int i = 0; i < n && !seen; i++) seen = grains[i] == g;
            if (!seen) grains[n++] = g;
            b = (uint64_t)(g + 1) * ASTREAM_GRAIN;
        }
        if (!loops) break;
        if (loops > 0) loops--;
        pos = start;
    }
    return n;
}

static Slot *find_slot(AStream *s, uint32_t g, int state) {
    for (int i = 0; i < s->nslots; i++)
        if (s->slot[i].state == state && s->slot[i].grain == g) return &s->slot[i];
    return NULL;
}

/* Index in the plan of the first grain neither loaded nor loading (-1: the plan is covered). */
static int first_missing(AStream *s, uint32_t *g, int *n) {
    *n = astream_wanted(&s->plan, s->length, g, s->nslots);
    for (int i = 0; i < *n; i++)
        if (!find_slot(s, g[i], SLOT_READY) && !find_slot(s, g[i], SLOT_LOADING)) return i;
    return -1;
}

static void unlink_free(AStream *s) {
    for (AStream **p = &streams; *p; p = &(*p)->next)
        if (*p == s) { *p = s->next; break; }
    stats.live--;
    free(s->data);
    free(s);
}

/* The I/O thread: loads the most urgent missing grain of any stream (the one nearest its reader),
 * without the lock while reading. */
static void *io_main(void *arg) {
    (void)arg;
    uint32_t g[ASTREAM_SLOTS];
    pthread_mutex_lock(&st_lock);
    while (!io_quit) {
        AStream *best = NULL;
        uint32_t grain = 0;
        int rank = ASTREAM_SLOTS;
        for (AStream *s = streams; s; s = s->next) {
            int n, i = s->dead ? -1 : first_missing(s, g, &n);
            if (i >= 0 && i < rank) { rank = i; best = s; grain = g[i]; }
        }
        if (!best) { pthread_cond_wait(&st_wake, &st_lock); continue; }
        /* A slot whose grain the plan no longer wants (there is one: the plan holds at most nslots
         * grains, one of them missing). */
        int n = astream_wanted(&best->plan, best->length, g, best->nslots), k = -1;
        for (int i = 0; i < best->nslots && k < 0; i++) {
            Slot *sl = &best->slot[i];
            int wanted = 0;
            if (sl->state == SLOT_READY)
                for (int j = 0; j < n && !wanted; j++) wanted = g[j] == sl->grain;
            if (sl->state == SLOT_EMPTY || (sl->state == SLOT_READY && !wanted)) k = i;
        }
        if (k < 0) { pthread_cond_wait(&st_wake, &st_lock); continue; }   /* cannot happen; never spin */
        Slot *sl = &best->slot[k];
        sl->state = SLOT_LOADING;
        sl->grain = grain;
        best->inflight = 1;
        uint64_t off = (uint64_t)grain * ASTREAM_GRAIN;
        size_t len = best->length - off < ASTREAM_GRAIN ? (size_t)(best->length - off) : ASTREAM_GRAIN;
        uint8_t *dst = best->data + (size_t)k * ASTREAM_GRAIN;
        int fd = best->fd;
        uint64_t at = best->base + off;
        pthread_mutex_unlock(&st_lock);
        uint64_t t0 = now_ns();
        ssize_t got = astream_pread(fd, dst, len, at);
        double ms = (now_ns() - t0) / 1e6;
        pthread_mutex_lock(&st_lock);
        stats.reads++;
        if (got > 0) stats.bytes += (uint64_t)got;
        if (ms > stats.max_read_ms) stats.max_read_ms = ms;
        if (ms > 50) stats.slow_reads++;
        best->inflight = 0;
        sl->got = got > 0 ? (uint32_t)got : 0;
        sl->state = SLOT_READY;
        if (best->dead) unlink_free(best);
    }
    pthread_mutex_unlock(&st_lock);
    return NULL;
}

AStream *astream_open(int fd, uint64_t base, uint32_t length) {
    AStream *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    uint32_t grains = (uint32_t)(((uint64_t)length + ASTREAM_GRAIN - 1) / ASTREAM_GRAIN);
    s->nslots = grains < ASTREAM_SLOTS ? (int)(grains ? grains : 1) : ASTREAM_SLOTS;
    s->data = malloc((size_t)s->nslots * ASTREAM_GRAIN);
    if (!s->data) { free(s); return NULL; }
    s->fd = fd;
    s->base = base;
    s->length = length;
    s->plan = (AStreamPlan){0, 1, 0, 0, 0};
    pthread_mutex_lock(&st_lock);
    if (!io_started) {
        io_quit = 0;
        if (pthread_create(&io_thread, NULL, io_main, NULL)) {
            pthread_mutex_unlock(&st_lock);
            free(s->data);
            free(s);
            return NULL;
        }
        io_started = 1;
    }
    s->next = streams;
    streams = s;
    stats.opened++;
    stats.live++;
    pthread_cond_signal(&st_wake);
    pthread_mutex_unlock(&st_lock);
    return s;
}

void astream_close(AStream *s) {
    if (!s) return;
    pthread_mutex_lock(&st_lock);
    if (s->inflight) s->dead = 1;
    else unlink_free(s);
    pthread_mutex_unlock(&st_lock);
}

void astream_plan(AStream *s, const AStreamPlan *p) {
    pthread_mutex_lock(&st_lock);
    int moved = memcmp(&s->plan, p, sizeof *p) != 0;
    s->plan = *p;
    if (moved) pthread_cond_signal(&st_wake);
    pthread_mutex_unlock(&st_lock);
}

int astream_read(AStream *s, uint32_t pos, uint32_t n, uint8_t *dst) {
    if ((uint64_t)pos + n > s->length) return -1;
    if (!n) return 1;
    int r = 1;
    pthread_mutex_lock(&st_lock);
    for (uint32_t at = pos, end = pos + n; at < end && r == 1;) {
        uint32_t g = at / ASTREAM_GRAIN, g0 = g * ASTREAM_GRAIN, gend = g0 + ASTREAM_GRAIN < end ? g0 + ASTREAM_GRAIN : end;
        Slot *sl = find_slot(s, g, SLOT_READY);
        if (!sl) { r = 0; break; }
        if (gend - g0 > sl->got) { r = -1; break; }   /* the file ended (or failed) inside these bytes */
        memcpy(dst + (at - pos), s->data + (size_t)(sl - s->slot) * ASTREAM_GRAIN + (at - g0), gend - at);
        at = gend;
    }
    if (!r) pthread_cond_signal(&st_wake);
    pthread_mutex_unlock(&st_lock);
    return r;
}

int astream_wait_ready(AStream *s, int timeout_ms) {
    uint32_t g[ASTREAM_SLOTS];
    uint64_t until = now_ns() + (uint64_t)timeout_ms * 1000000ull;
    for (;;) {
        pthread_mutex_lock(&st_lock);
        int n, busy = first_missing(s, g, &n) >= 0;
        for (int i = 0; i < n && !busy; i++) busy = !find_slot(s, g[i], SLOT_READY);
        pthread_mutex_unlock(&st_lock);
        if (!busy) return 1;
        if (now_ns() > until) return 0;
        nanosleep(&(struct timespec){0, 200 * 1000}, NULL);
    }
}

void astream_shutdown(void) {
    pthread_mutex_lock(&st_lock);
    int started = io_started;
    io_quit = 1;
    pthread_cond_broadcast(&st_wake);
    pthread_mutex_unlock(&st_lock);
    if (started) pthread_join(io_thread, NULL);
    pthread_mutex_lock(&st_lock);
    io_started = 0;
    for (AStream *s = streams, *n; s; s = n) {   /* closed during the last read: nobody else frees them */
        n = s->next;
        s->inflight = 0;
        if (s->dead) unlink_free(s);
    }
    pthread_mutex_unlock(&st_lock);
}

void astream_stats(AStreamStats *st) {
    pthread_mutex_lock(&st_lock);
    *st = stats;
    pthread_mutex_unlock(&st_lock);
}

void astream_note_underrun(int frames) {
    pthread_mutex_lock(&st_lock);
    stats.underruns++;
    stats.underrun_frames += frames > 0 ? (uint64_t)frames : 0;
    pthread_mutex_unlock(&st_lock);
}
