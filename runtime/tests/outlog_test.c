/* Game-independent test of the asynchronous log sink (src/platform/outlog.c), built with
 * outlog.h force-included as xbrun and xbrun-core.dll are. Each case runs in a forked child (the
 * sink is process state) and reports through a pipe:
 *   - with a slow sink, printf returns at once and the sink gets every byte, in order;
 *   - a full ring drops lines (never blocks) and later writes one "[log] N lines dropped" line;
 *   - exit() and _exit() write the queued tail; outlog_panic() (crash paths) drains and turns
 *     every later write synchronous;
 *   - XBRUN_LOG_SYNC=1 keeps the previous direct behaviour (the write happens inside printf). */
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int failures;
/* The parent prints with stdio directly ((printf) skips the outlog macro): outlog stays
 * unconfigured in the parent, so every forked child configures its own. */
#define CHECK(cond, ...) do { if (cond) (printf)("ok   "); else { (printf)("FAIL "); failures++; } \
                              (printf)(__VA_ARGS__); (printf)("\n"); } while (0)

static double now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

/* ---- the sink a child installs: appends to per-stream buffers, optionally slow or gated ---- */
static char got[3][1 << 16];
static size_t got_n[3];
static volatile int sink_delay_ms;
static volatile int sink_gate;   /* 1: the sink waits until it is 0 */
static volatile int sink_calls_in_producer;
static pthread_t producer;
static void test_sink(int which, const char *buf, size_t n) {
    while (sink_gate) usleep(1000);
    if (sink_delay_ms) usleep(sink_delay_ms * 1000);
    if (pthread_equal(pthread_self(), producer)) sink_calls_in_producer++;
    if (got_n[which] + n < sizeof got[which]) memcpy(got[which] + got_n[which], buf, n), got_n[which] += n;
}

/* Child result: the child writes its verdict text to fd 3 (a pipe the parent reads). */
static int res_fd = -1;
static void report(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void report(const char *fmt, ...) {
    char b[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (n > 0 && write(res_fd, b, (size_t)n) < 0) _exit(9);
}

typedef void (*CaseFn)(void);
/* Runs fn in a child with stdout/stderr on a temp file; returns the child's report and the file's text. */
static char case_report[4096], case_out[1 << 16];
static int run_case(CaseFn fn, const char *env_sync) {
    char path[] = "/tmp/outlog_test_XXXXXX";
    int fd = mkstemp(path);
    int pp[2];
    if (fd < 0 || pipe(pp)) { perror("setup"); exit(2); }
    (fflush)(stdout);   /* the parent's stdio text, before the child inherits the buffer */
    pid_t pid = fork();
    if (pid == 0) {
        close(pp[0]);
        res_fd = pp[1];
        dup2(fd, 1);
        dup2(fd, 2);
        if (env_sync) setenv("XBRUN_LOG_SYNC", env_sync, 1);
        producer = pthread_self();
        fn();
        exit(0);
    }
    close(pp[1]);
    size_t n = 0;
    ssize_t r;
    while (n < sizeof case_report - 1 && (r = read(pp[0], case_report + n, sizeof case_report - 1 - n)) > 0) n += (size_t)r;
    case_report[n] = 0;
    close(pp[0]);
    int st = 0;
    waitpid(pid, &st, 0);
    lseek(fd, 0, SEEK_SET);
    n = 0;
    while (n < sizeof case_out - 1 && (r = read(fd, case_out + n, sizeof case_out - 1 - n)) > 0) n += (size_t)r;
    case_out[n] = 0;
    close(fd);
    unlink(path);
    return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
}

/* The 100 numbered lines the cases print, concatenated. */
static void expected_lines(char *dst, size_t cap, int count, const char *tag) {
    size_t n = 0;
    for (int i = 0; i < count && n < cap; i++) n += (size_t)snprintf(dst + n, cap - n, "%s line %03d payload\n", tag, i);
}

/* 1: slow sink. 100 printf calls must each return quickly although every sink call sleeps 20 ms. */
static void case_slow_sink(void) {
    if (outlog_configure(1, 0, test_sink)) { report("configure failed\n"); return; }
    sink_delay_ms = 20;
    double worst = 0;
    for (int i = 0; i < 100; i++) {
        double t = now_ms();
        printf("out line %03d payload\n", i);
        double d = now_ms() - t;
        if (d > worst) worst = d;
    }
    int in_producer = sink_calls_in_producer;
    outlog_flush();
    char want[8192];
    expected_lines(want, sizeof want, 100, "out");
    report("worst_ms=%.2f\nstdout_ok=%d\nlog_ok=%d\nin_producer_before_flush=%d\n", worst,
           got_n[1] == strlen(want) && !memcmp(got[1], want, got_n[1]), got_n[0] == strlen(want) && !memcmp(got[0], want, got_n[0]),
           in_producer);
}

/* 2: mixed stdout/stderr keep their relative order in the log and land on their own stream. */
static void case_mixed_order(void) {
    outlog_configure(1, 0, test_sink);
    sink_delay_ms = 1;
    for (int i = 0; i < 60; i++) {
        if (i % 3 == 2) fprintf(stderr, "err %d\n", i);
        else printf("out %d\n", i);
    }
    outlog_flush();
    char log[4096], out[4096], err[4096];
    size_t l = 0, o = 0, e = 0;
    for (int i = 0; i < 60; i++) {
        char line[32];
        int k = snprintf(line, sizeof line, i % 3 == 2 ? "err %d\n" : "out %d\n", i);
        memcpy(log + l, line, (size_t)k), l += (size_t)k;
        if (i % 3 == 2) memcpy(err + e, line, (size_t)k), e += (size_t)k;
        else memcpy(out + o, line, (size_t)k), o += (size_t)k;
    }
    report("log_ok=%d\nout_ok=%d\nerr_ok=%d\n", got_n[0] == l && !memcmp(got[0], log, l), got_n[1] == o && !memcmp(got[1], out, o),
           got_n[2] == e && !memcmp(got[2], err, e));
}

/* 3: a full ring drops whole lines without blocking, then one summary line precedes the next line. */
static void case_ring_full(void) {
    outlog_configure(1, 256, test_sink);
    sink_gate = 1;   /* the writer thread stalls on its first batch: the ring fills */
    double worst = 0;
    for (int i = 0; i < 50; i++) {
        double t = now_ms();
        printf("full line %03d payload\n", i);   /* 23 bytes + 4 header */
        double d = now_ms() - t;
        if (d > worst) worst = d;
    }
    sink_gate = 0;
    outlog_flush();
    printf("after the burst\n");
    outlog_flush();
    /* Walk the output: kept lines in order; every gap of dropped lines is announced by exactly
     * one summary with its size, right before the next line that made it (or "after the burst").
     * The writer may take part of the burst before it stalls, so there can be more than one gap. */
    int kept = 0, summaries = 0, exact = 1, ordered = 1, next = 0, after_ok = 0;
    unsigned pending = 0, dropped_total = 0;
    const char *p = got[1];
    const char *end = got[1] + got_n[1];
    while (p < end) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        if (!nl) break;
        int idx;
        unsigned d;
        if (sscanf(p, "full line %d payload", &idx) == 1) {
            kept++;
            if (idx != next + (int)pending) ordered = 0;
            next = idx + 1;
            pending = 0;
        } else if (sscanf(p, "[log] %u lines dropped", &d) == 1) {
            if (pending) exact = 0;   /* two summaries for one gap */
            summaries++, pending = d, dropped_total += d;
        } else if (!strncmp(p, "after the burst", 15)) {
            after_ok = next + (int)pending == 50 && nl + 1 == end;
        }
        p = nl + 1;
    }
    report("worst_ms=%.2f\nkept=%d\nsummaries=%d\ndropped_ok=%d\nordered=%d\nsummary_before_after=%d\nsome_dropped=%d\n", worst, kept,
           summaries, exact && (int)dropped_total == 50 - kept, ordered, after_ok, kept < 50);
}

/* 4: exit() with lines still queued behind a slow real write: the tail reaches the file. */
static void case_exit_flush(void) {
    outlog_configure(1, 0, NULL);   /* the real fds (the case's temp file) */
    for (int i = 0; i < 100; i++) printf("exit line %03d payload\n", i);
    exit(0);
}
static void case_underscore_exit_flush(void) {
    outlog_configure(1, 0, NULL);
    for (int i = 0; i < 100; i++) printf("_exit line %03d payload\n", i);
    _exit(0);   /* outlog.h routes it through outlog_exit */
}

/* 4b: fflush(stdout) while another FILE is open (glibc 2.41+ then holds a heap address in
 * stdout's read pointer in this 2.34-ABI build, and its sync seeks the fd by it) must not move
 * the log's file offset: no hole in the file. */
static void case_fflush_after_fopen(void) {
    outlog_configure(1, 0, NULL);
    printf("before fopen\n");
    outlog_flush();
    FILE *f = fopen("/dev/null", "r");
    fflush(stdout);
    if (f) fclose(f);
    printf("after fflush\n");
    exit(0);
}

/* 5: crash path: outlog_panic drains what is queued and every later write is synchronous. */
static void case_panic(void) {
    outlog_configure(1, 0, test_sink);
    sink_delay_ms = 5;
    for (int i = 0; i < 20; i++) printf("pre line %03d payload\n", i);
    outlog_panic();
    size_t before = got_n[1];
    int calls = sink_calls_in_producer;
    printf("crash line\n");
    int sync_after = sink_calls_in_producer > calls && got_n[1] > before;
    char want[4096];
    expected_lines(want, sizeof want, 20, "pre");
    strcat(want, "crash line\n");
    report("drained_in_order=%d\nsync_after=%d\n", got_n[1] == strlen(want) && !memcmp(got[1], want, got_n[1]), sync_after);
}

/* 5b: the writer is stuck inside a slow write (holding io_mx and its batch) when a crash path
 * drains: the drain times out on io_mx and must use its own buffer, so every line comes out
 * exactly once (the stuck write's line last). */
static pthread_mutex_t stuck_mx = PTHREAD_MUTEX_INITIALIZER;
static char stuck_got[256];
static size_t stuck_n;
static int stuck_first = 1;
static void stuck_sink(int which, const char *buf, size_t n) {
    if (which != 1) return;
    if (__atomic_exchange_n(&stuck_first, 0, __ATOMIC_ACQ_REL)) usleep(1500 * 1000);   /* > the 500 ms panic waits */
    pthread_mutex_lock(&stuck_mx);
    if (stuck_n + n < sizeof stuck_got) memcpy(stuck_got + stuck_n, buf, n), stuck_n += n;
    pthread_mutex_unlock(&stuck_mx);
}
static int count_of(const char *hay, const char *needle) {
    int c = 0;
    for (const char *p = hay; (p = strstr(p, needle)); p++) c++;
    return c;
}
static void case_stuck_writer_panic(void) {
    outlog_configure(1, 0, stuck_sink);
    printf("AAAA-line-1\n");
    usleep(100 * 1000);   /* the writer is now inside the slow write of line 1 */
    printf("BBBB-line-2\n");
    outlog_panic();
    usleep(2000 * 1000);  /* the stuck write finishes */
    pthread_mutex_lock(&stuck_mx);
    stuck_got[stuck_n] = 0;
    report("a_once=%d\nb_once=%d\nbytes_ok=%d\n", count_of(stuck_got, "AAAA-line-1\n") == 1, count_of(stuck_got, "BBBB-line-2\n") == 1,
           stuck_n == 24);
    pthread_mutex_unlock(&stuck_mx);
}

/* 5c: a signal handler that logs on a thread interrupted inside outlog (the watchdog's SIGUSR1
 * sample) must not deadlock on the non-recursive locks. */
static volatile int handler_done;
static void quiet_sink(int which, const char *buf, size_t n) { (void)which; (void)buf; (void)n; }
static void sample_handler(int sig) {
    (void)sig;
    printf("--- sample ---\n");
    handler_done = 1;
}
static void *spam(void *a) {
    (void)a;
    for (;;) printf("x\n");
    return NULL;
}
static void case_signal_reentry(void) {
    outlog_configure(1, 0, quiet_sink);
    signal(SIGUSR1, sample_handler);
    pthread_t t;
    pthread_create(&t, NULL, spam, NULL);
    for (int i = 0; i < 2000; i++) {
        handler_done = 0;
        pthread_kill(t, SIGUSR1);
        for (int w = 0; w < 5000 && !handler_done; w++) usleep(100);
        if (!handler_done) { report("deadlock_free=0\nat=%d\n", i); (_exit)(0); }
    }
    report("deadlock_free=1\n");
    (_exit)(0);   /* the spam thread never ends */
}

/* 6: XBRUN_LOG_SYNC=1: the previous behaviour, each write done inside printf on the caller's thread. */
static void case_sync_env(void) {
    outlog_configure(-1, 0, test_sink);   /* mode from the environment */
    printf("sync line A\n");
    int a = sink_calls_in_producer;
    size_t n = got_n[1];
    printf("sync line B\n");
    report("written_in_call=%d\nbytes_ok=%d\nmode_sync=%d\n", a == 2 && sink_calls_in_producer == 4,
           n == 12 && got_n[1] == 24 && !memcmp(got[1], "sync line A\nsync line B\n", 24) && !memcmp(got[0], got[1], 24), !outlog_is_async());
}
/* The default (no XBRUN_LOG_SYNC) is asynchronous. */
static void case_default_async(void) {
    outlog_configure(-1, 0, test_sink);
    printf("x\n");
    report("mode_async=%d\n", outlog_is_async());
}

static int field(const char *name) {
    const char *p = strstr(case_report, name);
    return p ? atoi(p + strlen(name) + 1) : -1;
}
static double fieldf(const char *name) {
    const char *p = strstr(case_report, name);
    return p ? atof(p + strlen(name) + 1) : 1e9;
}

int main(void) {
    int st;

    st = run_case(case_slow_sink, NULL);
    CHECK(st == 0, "slow sink: child exited %d", st);
    CHECK(fieldf("worst_ms") < 10.0, "slow sink: slowest printf %.2f ms (< 10 ms while each sink call sleeps 20 ms)", fieldf("worst_ms"));
    CHECK(field("in_producer_before_flush") == 0, "slow sink: no sink call on the producer thread before the flush");
    CHECK(field("stdout_ok") == 1, "slow sink: stdout bytes exact and in order after the drain");
    CHECK(field("log_ok") == 1, "slow sink: log bytes exact and in order after the drain");

    st = run_case(case_mixed_order, NULL);
    CHECK(st == 0 && field("log_ok") == 1, "mixed streams: log holds stdout and stderr lines in call order");
    CHECK(field("out_ok") == 1 && field("err_ok") == 1, "mixed streams: each line on its own stream");

    st = run_case(case_ring_full, NULL);
    CHECK(st == 0, "ring full: child exited %d", st);
    CHECK(fieldf("worst_ms") < 10.0, "ring full: slowest printf %.2f ms while the writer is stalled", fieldf("worst_ms"));
    CHECK(field("some_dropped") == 1 && field("kept") > 0, "ring full: kept %d of 50, the rest dropped", field("kept"));
    CHECK(field("summaries") >= 1 && field("dropped_ok") == 1, "ring full: one \"[log] N lines dropped\" line per gap (%d), N totals the dropped lines", field("summaries"));
    CHECK(field("ordered") == 1 && field("summary_before_after") == 1, "ring full: kept lines in order, each gap's summary right before the next line kept");

    char want[8192];
    st = run_case(case_exit_flush, NULL);
    expected_lines(want, sizeof want, 100, "exit");
    CHECK(st == 0 && !strcmp(case_out, want), "exit(): all 100 queued lines in the file, in order");
    st = run_case(case_underscore_exit_flush, NULL);
    expected_lines(want, sizeof want, 100, "_exit");
    CHECK(st == 0 && !strcmp(case_out, want), "_exit(): all 100 queued lines in the file, in order");

    st = run_case(case_fflush_after_fopen, NULL);
    CHECK(st == 0 && !strcmp(case_out, "before fopen\nafter fflush\n"), "fflush(stdout) with another FILE open: the file is exactly the two lines (no seek, no hole)");

    st = run_case(case_stuck_writer_panic, NULL);
    CHECK(st == 0 && field("a_once") == 1 && field("b_once") == 1 && field("bytes_ok") == 1,
          "panic while the writer is stuck in a write: each line exactly once (own buffer, not the writer's)");
    st = run_case(case_signal_reentry, NULL);
    CHECK(st == 0 && field("deadlock_free") == 1, "a signal handler logging on a thread inside outlog: no deadlock in 2000 tries");

    st = run_case(case_panic, NULL);
    CHECK(st == 0 && field("drained_in_order") == 1, "panic: queued lines drained before the crash line, in order");
    CHECK(field("sync_after") == 1, "panic: later writes happen inside the call");

    st = run_case(case_sync_env, "1");
    CHECK(st == 0 && field("written_in_call") == 1, "XBRUN_LOG_SYNC=1: stdout and log written inside printf on the caller's thread");
    CHECK(field("bytes_ok") == 1 && field("mode_sync") == 1, "XBRUN_LOG_SYNC=1: bytes exact, mode synchronous");
    st = run_case(case_default_async, NULL);
    CHECK(st == 0 && field("mode_async") == 1, "default: asynchronous");
    st = run_case(case_default_async, "0");
    CHECK(st == 0 && field("mode_async") == 1, "XBRUN_LOG_SYNC=0: asynchronous");

    (printf)("%s: %d failure(s)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
