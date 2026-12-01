/* See outlog.h. Portable so tee_test and outlog_test can check it on Linux.
 *
 * Locks: ring_mx guards the ring and the mode (held only for memcpy); io_mx serializes every OS
 * write and owns the batch buffer. Order is always io_mx, then ring_mx. Producers in async mode
 * take ring_mx only; the writer thread and the drains (flush, exit, panic) pop under ring_mx and
 * write under io_mx, so the bytes reach each handle in the order the producers queued them.
 * A thread re-entering outlog from a signal handler writes directly (see `inside`). */
#define OUTLOG_IMPL
#include "outlog.h"
/* -include outlog.h may have defined the redirecting macros before OUTLOG_IMPL: drop them. */
#undef printf
#undef fprintf
#undef vprintf
#undef vfprintf
#undef perror
#undef puts
#undef _exit
#undef fflush
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum { W_LOG = 0, W_OUT = 1, W_ERR = 2 };
enum { MODE_UNSET = 0, MODE_SYNC = 1, MODE_ASYNC = 2 };
#define RING_DEFAULT (1u << 20)
#define SEG_MAX 256          /* stream runs per writer batch */
#define EXIT_WAIT_MS 2000    /* exit paths: longest wait for a lock another thread may never release */
#define PANIC_WAIT_MS 500

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
static HANDLE log_h = INVALID_HANDLE_VALUE;
static CRITICAL_SECTION ring_mx, io_mx;
static CONDITION_VARIABLE ring_cv;
static INIT_ONCE prims_once = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK prims_init(PINIT_ONCE o, PVOID p, PVOID *c) {
    (void)o; (void)p; (void)c;
    InitializeCriticalSection(&ring_mx);
    InitializeCriticalSection(&io_mx);
    InitializeConditionVariable(&ring_cv);
    return TRUE;
}
static void prims(void) { InitOnceExecuteOnce(&prims_once, prims_init, NULL, NULL); }
static void ring_lock(void) { prims(); EnterCriticalSection(&ring_mx); }
static void ring_unlock(void) { LeaveCriticalSection(&ring_mx); }
static int ring_trylock(void) { prims(); return TryEnterCriticalSection(&ring_mx); }
static void io_lock(void) { prims(); EnterCriticalSection(&io_mx); }
static void io_unlock(void) { LeaveCriticalSection(&io_mx); }
static int io_trylock(void) { prims(); return TryEnterCriticalSection(&io_mx); }
static void ring_wait(void) { SleepConditionVariableCS(&ring_cv, &ring_mx, INFINITE); }
static void ring_signal(void) { WakeConditionVariable(&ring_cv); }
static void sleep_ms(int ms) { Sleep((DWORD)ms); }
static int env_sync(void) {
    char b[16];
    DWORD n = GetEnvironmentVariableA("XBRUN_LOG_SYNC", b, sizeof b);
    return n > 0 && n < sizeof b && strcmp(b, "0") != 0;
}
static void os_write(int which, const char *buf, size_t n) {
    HANDLE h = which == W_LOG ? log_h : GetStdHandle(which == W_ERR ? STD_ERROR_HANDLE : STD_OUTPUT_HANDLE);
    DWORD w;
    if (h && h != INVALID_HANDLE_VALUE) WriteFile(h, buf, (DWORD)n, &w, NULL);
}
int outlog_open(const char *path, int append) {
    log_h = CreateFileA(path, append ? FILE_APPEND_DATA : GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                        append ? OPEN_ALWAYS : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    return log_h == INVALID_HANDLE_VALUE ? -1 : 0;
}
static void writer_loop(void);
static DWORD WINAPI writer_main(LPVOID p) { (void)p; writer_loop(); return 0; }
static int start_writer(void) {
    HANDLE h = CreateThread(NULL, 64 * 1024, writer_main, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if (!h) return -1;
    CloseHandle(h);
    return 0;
}
#else
#include <fcntl.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>
static int log_fd = -1;
static pthread_mutex_t ring_mx = PTHREAD_MUTEX_INITIALIZER, io_mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t ring_cv = PTHREAD_COND_INITIALIZER;
static void ring_lock(void) { pthread_mutex_lock(&ring_mx); }
static void ring_unlock(void) { pthread_mutex_unlock(&ring_mx); }
static int ring_trylock(void) { return pthread_mutex_trylock(&ring_mx) == 0; }
static void io_lock(void) { pthread_mutex_lock(&io_mx); }
static void io_unlock(void) { pthread_mutex_unlock(&io_mx); }
static int io_trylock(void) { return pthread_mutex_trylock(&io_mx) == 0; }
static void ring_wait(void) { pthread_cond_wait(&ring_cv, &ring_mx); }
static void ring_signal(void) { pthread_cond_signal(&ring_cv); }
static void sleep_ms(int ms) {
    struct timespec t = {ms / 1000, (long)(ms % 1000) * 1000000L};
    nanosleep(&t, NULL);
}
static int env_sync(void) {
    const char *v = getenv("XBRUN_LOG_SYNC");
    return v && *v && strcmp(v, "0") != 0;
}
static void os_write(int which, const char *buf, size_t n) {
    int fd = which == W_LOG ? log_fd : which;
    while (fd >= 0 && n) {
        ssize_t w = write(fd, buf, n);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) break;
        buf += w;
        n -= (size_t)w;
    }
}
int outlog_open(const char *path, int append) {
    log_fd = open(path, O_WRONLY | O_CREAT | (append ? O_APPEND : O_TRUNC), 0644);
    return log_fd < 0 ? -1 : 0;
}
static void writer_loop(void);
static void *writer_main(void *p) { (void)p; writer_loop(); return NULL; }
static int start_writer(void) {
    pthread_t t;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&a, 64 * 1024);
    int r = pthread_create(&t, &a, writer_main, NULL);
    pthread_attr_destroy(&a);
    return r ? -1 : 0;
}
#endif

/* Locks taken on the exit and crash paths: another thread may have died holding them (Windows
 * ends the other threads before a DLL's atexit handlers run). Gives up after ms; -1 waits. */
static int lock_within(int (*try_fn)(void), void (*lock_fn)(void), int ms) {
    if (ms < 0) { lock_fn(); return 1; }
    for (int waited = 0;; waited++) {
        if (try_fn()) return 1;
        if (waited >= ms) return 0;
        sleep_ms(1);
    }
}

/* ---- state (ring_mx) ---- */
static volatile int mode;            /* MODE_*; read without the lock as a hint, decided under it */
static int cfg_async = -1;
static size_t cfg_ring;
static void (*sink)(int which, const char *buf, size_t n);
static char *ring;
static size_t cap;
static uint64_t head, tail;          /* bytes queued / taken, monotonic; ring index = value % cap */
static uint32_t dropped;             /* lines dropped since the last summary */

/* ---- batch (io_mx): payloads in order, split into runs per stream ---- */
typedef struct { int which; size_t off, n; } Seg;
typedef struct { char *buf; Seg segs[SEG_MAX]; } Batch;
static Batch batch;       /* owned by whoever holds io_mx */
static Batch spare;       /* a drain that could not get io_mx (its holder is stuck or dead) */
static volatile int spare_busy;
/* Set while this thread is inside outlog (holds or waits for ring_mx / io_mx): a signal handler
 * that logs on the same thread (the watchdog's SIGUSR1 sample, a fault) then writes directly
 * instead of deadlocking on the non-recursive locks. */
static __thread int inside;

static void emit(int which, const char *buf, size_t n) {
    if (sink) sink(which, buf, n);
    else os_write(which, buf, n);
}

static void ring_copy_in(const void *src, size_t n) {
    size_t at = (size_t)(head % cap), first = cap - at < n ? cap - at : n;
    memcpy(ring + at, src, first);
    memcpy(ring, (const char *)src + first, n - first);
    head += n;
}
static void ring_copy_out(void *dst, size_t n) {
    size_t at = (size_t)(tail % cap), first = cap - at < n ? cap - at : n;
    memcpy(dst, ring + at, first);
    memcpy((char *)dst + first, ring, n - first);
    tail += n;
}
static size_t ring_free(void) { return cap - (size_t)(head - tail); }
/* A record: 4-byte header (length << 1 | to_stderr), then the bytes. */
static int ring_put(int to_stderr, const char *buf, size_t n) {
    if (n > 0x7fffffffu || ring_free() < 4 + n) return 0;
    uint32_t h = (uint32_t)n << 1 | (to_stderr ? 1u : 0u);
    ring_copy_in(&h, 4);
    ring_copy_in(buf, n);
    return 1;
}
static size_t summary_line(char *b, size_t size, uint32_t n) {
    int k = snprintf(b, size, "[log] %u lines dropped (the log could not keep up)\n", (unsigned)n);
    return k > 0 ? (size_t)k : 0;
}
/* Producer (ring_mx held): a pending summary goes first, only when it and the line both fit. */
static void enqueue(int to_stderr, const char *buf, size_t n) {
    if (dropped) {
        char s[96];
        size_t sn = summary_line(s, sizeof s, dropped);
        if (ring_free() < 8 + sn + n) { dropped++; return; }
        ring_put(0, s, sn);
        dropped = 0;
    }
    if (!ring_put(to_stderr, buf, n)) dropped++;
}

/* Moves queued records into the batch (ring_mx and io_mx held); returns the payload bytes. */
static size_t pop_batch(Batch *b, int *nsegs) {
    Seg *segs = b->segs;
    size_t total = 0;
    int ns = 0;
    while (head != tail) {
        uint32_t h;
        size_t at = (size_t)(tail % cap), first = cap - at < 4 ? cap - at : 4;
        memcpy(&h, ring + at, first);
        memcpy((char *)&h + first, ring, 4 - first);
        int which = h & 1 ? W_ERR : W_OUT;
        size_t n = h >> 1;
        int join = ns && segs[ns - 1].which == which;
        if (!join && ns == SEG_MAX) break;
        tail += 4;
        ring_copy_out(b->buf + total, n);
        if (join) segs[ns - 1].n += n;
        else segs[ns].which = which, segs[ns].off = total, segs[ns].n = n, ns++;
        total += n;
    }
    *nsegs = ns;
    return total;
}
/* io_mx held: each stream run to its handle, then the whole batch to the log file. */
static void write_batch(const Batch *b, size_t total, int ns) {
    for (int i = 0; i < ns; i++) emit(b->segs[i].which, b->buf + b->segs[i].off, b->segs[i].n);
    if (total) emit(W_LOG, b->buf, total);
}

static void writer_loop(void) {
    inside = 1;   /* this thread only ever runs inside outlog */
    for (;;) {
        ring_lock();
        while (head == tail) ring_wait();
        ring_unlock();
        io_lock();
        ring_lock();
        int ns;
        size_t total = pop_batch(&batch, &ns);
        ring_unlock();
        write_batch(&batch, total, ns);
        io_unlock();
    }
}

/* Writes everything queued on the calling thread, then a pending drop summary. ms bounds the
 * lock waits (exit and crash paths). Without io_mx (its holder stuck in a write, or dead) it
 * still writes, from the spare batch so the holder's batch is never touched: lines it holds
 * come out after these. Called inside outlog on this thread (a signal handler): no waiting,
 * this thread may hold the locks itself. */
static void drain(int ms) {
    if (!ring) return;
    const int was_inside = inside;
    if (was_inside) ms = 0;
    inside = 1;
    int have_io = lock_within(io_trylock, io_lock, ms);
    Batch *b = &batch;
    if (!have_io) {
        if (!spare.buf || __atomic_exchange_n(&spare_busy, 1, __ATOMIC_ACQUIRE)) { inside = was_inside; return; }
        b = &spare;
    }
    for (;;) {
        if (!lock_within(ring_trylock, ring_lock, ms)) break;
        int ns;
        size_t total = pop_batch(b, &ns);
        uint32_t d = head == tail ? dropped : 0;
        if (d) dropped = 0;
        ring_unlock();
        if (!total && !d) break;
        write_batch(b, total, ns);
        if (d) {
            char s[96];
            size_t sn = summary_line(s, sizeof s, d);
            emit(W_OUT, s, sn);
            emit(W_LOG, s, sn);
        }
    }
    if (have_io) io_unlock();
    else __atomic_store_n(&spare_busy, 0, __ATOMIC_RELEASE);
    inside = was_inside;
}

static void at_exit_drain(void) { drain(EXIT_WAIT_MS); }

/* First write (ring_mx held): async unless configured or XBRUN_LOG_SYNC says otherwise; sync
 * when the ring or the thread cannot be had. */
static void init_locked(void) {
    int want = cfg_async >= 0 ? cfg_async : !env_sync();
    if (want) {
        cap = cfg_ring ? cfg_ring : RING_DEFAULT;
        ring = malloc(cap);
        batch.buf = malloc(cap);
        spare.buf = malloc(cap);
        if (ring && batch.buf && spare.buf && !start_writer()) {
            atexit(at_exit_drain);
            mode = MODE_ASYNC;
            return;
        }
        free(ring);
        free(batch.buf);
        free(spare.buf);
        ring = batch.buf = spare.buf = NULL;
    }
    mode = MODE_SYNC;
}
static int mode_now(void) {
    int m = mode;
    if (m != MODE_UNSET) return m;
    ring_lock();
    if (mode == MODE_UNSET) init_locked();
    m = mode;
    ring_unlock();
    return m;
}

int outlog_configure(int async, size_t ring_bytes, void (*sink_fn)(int which, const char *buf, size_t n)) {
    ring_lock();
    int ok = mode == MODE_UNSET;
    if (ok) {
        cfg_async = async;
        cfg_ring = ring_bytes;
        sink = sink_fn;
    }
    ring_unlock();
    return ok ? 0 : -1;
}
int outlog_is_async(void) { return mode_now() == MODE_ASYNC; }

void outlog_write(int to_stderr, const char *buf, size_t n) {
    if (inside) {   /* re-entered from a signal handler on this thread: direct, no locks */
        emit(to_stderr ? W_ERR : W_OUT, buf, n);
        emit(W_LOG, buf, n);
        return;
    }
    inside = 1;
    if (mode_now() == MODE_ASYNC) {
        ring_lock();
        if (mode == MODE_ASYNC) {
            enqueue(to_stderr, buf, n);
            ring_signal();
            ring_unlock();
            inside = 0;
            return;
        }
        ring_unlock();
    }
    io_lock();
    emit(to_stderr ? W_ERR : W_OUT, buf, n);
    emit(W_LOG, buf, n);
    io_unlock();
    inside = 0;
}

void outlog_flush(void) { drain(-1); }

void outlog_panic(void) {
    if (mode != MODE_ASYNC) return;
    drain(PANIC_WAIT_MS);
    int locked = lock_within(ring_trylock, ring_lock, inside ? 0 : PANIC_WAIT_MS);
    mode = MODE_SYNC;
    if (locked) ring_unlock();
    drain(PANIC_WAIT_MS);   /* lines queued between the first drain and the switch */
}

void outlog_exit(int code) {
    drain(EXIT_WAIT_MS);
    _exit(code);
}

int outlog_vfprintf(FILE *s, const char *fmt, va_list ap) {
    if (s != stdout && s != stderr) return vfprintf(s, fmt, ap);
    char small[2048], *buf = small;
    va_list ap2;
    va_copy(ap2, ap);
    int n = vsnprintf(small, sizeof small, fmt, ap);
    if (n >= (int)sizeof small && (buf = malloc((size_t)n + 1))) vsnprintf(buf, (size_t)n + 1, fmt, ap2);
    va_end(ap2);
    if (!buf) buf = small, n = sizeof small - 1;
    if (n > 0) outlog_write(s == stderr, buf, (size_t)n);
    if (buf != small) free(buf);
    return n;
}

int outlog_fprintf(FILE *s, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = outlog_vfprintf(s, fmt, ap);
    va_end(ap);
    return n;
}

int outlog_printf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = outlog_vfprintf(stdout, fmt, ap);
    va_end(ap);
    return n;
}

int outlog_puts(const char *s) {
    int n = outlog_printf("%s\n", s);
    return n < 0 ? EOF : n;
}

int outlog_fflush(FILE *s) {
#ifndef _WIN32
    if (s && (s == stdout || s == stderr)) return 0;
#endif
    return fflush(s);
}

void outlog_perror(const char *s) {
    const char *e = strerror(errno);
    outlog_fprintf(stderr, "%s%s%s\n", s && *s ? s : "", s && *s ? ": " : "", e);
}
