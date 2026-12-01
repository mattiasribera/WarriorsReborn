/* Game-independent test of the streamed wave read-ahead (src/audio_stream.h, src/xact.c): a voice
 * playing a streamed wave bank entry never reads the disk under the audio lock (a slow reader does
 * not slow audio_mix; an underrun is silence, then the right samples), produces the same samples,
 * loops, truncation and end as the synchronous reader, and can be freed while a read is in flight.
 * Voices of other sources (DirectSound buffers) and in-memory banks are unchanged.
 * Prints "ALL OK" or FAIL lines. */
#define _GNU_SOURCE
#include "../src/audio.h"
#include "../src/audio_stream.h"
#include "../src/xact.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int failures;
#define CHECK(cond, ...) do { if (cond) printf("ok   "); else { printf("FAIL "); failures++; } \
                              printf(__VA_ARGS__); printf("\n"); } while (0)

/* ---- a fake wave bank file served by the read hook ---- */
#define FILE_LEN (1u << 20)
#define DATA_OFF 1000u
static uint8_t file[FILE_LEN];
static volatile int slow_ms;          /* delay of every read */
static volatile int reads_entered, reads_left;

static void sleep_ms(int ms) { nanosleep(&(struct timespec){ms / 1000, (long)(ms % 1000) * 1000000L}, NULL); }
static double now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

static ssize_t fake_read(int fd, void *buf, size_t len, uint64_t off) {
    (void)fd;
    __atomic_add_fetch(&reads_entered, 1, __ATOMIC_SEQ_CST);
    if (slow_ms) sleep_ms(slow_ms);
    ssize_t r = 0;
    if (off < FILE_LEN) {
        size_t n = FILE_LEN - off < len ? (size_t)(FILE_LEN - off) : len;
        memcpy(buf, file + off, n);
        r = (ssize_t)n;
    }
    __atomic_add_fetch(&reads_left, 1, __ATOMIC_SEQ_CST);
    return r;
}

/* Quiet 16-bit samples (|s| <= 2048) so mixes never reach the limiter. */
static void make_file(void) {
    uint32_t s = 12345;
    for (uint32_t i = 0; i < FILE_LEN; i++) {
        s = s * 1103515245u + 12345u;
        file[i] = i & 1 ? (uint8_t)((int)(s >> 16 & 15) - 8) : (uint8_t)(s >> 16);
    }
}

static XwbBank bank(XwbEntry *e, int n) {
    XwbBank b;
    memset(&b, 0, sizeof b);
    strcpy(b.name, "test");
    b.count = n;
    b.entries = e;
    b.fd = 7;   /* any descriptor: fake_read serves the file */
    b.data_offset = DATA_OFF;
    return b;
}

/* Every frame a reader produces, in calls of the given sizes (cycled); a waiting reader waits
 * for its read-ahead before every call. Returns the frames (cap: max). */
static int drain(WaveReader *r, int16_t *out, int max, const int *sizes, int nsizes, int wait) {
    int got = 0, ch = r->e->channels;
    for (int k = 0; got < max; k++) {
        int want = sizes[k % nsizes];
        if (want > max - got) want = max - got;
        if (wait && r->stream && !astream_wait_ready(r->stream, 5000)) { printf("     (read-ahead timed out)\n"); return -1; }
        int n = wave_reader_fill(r, out + (size_t)got * ch, want);
        if (n <= 0) break;
        got += n;
    }
    return got;
}

static uint64_t underruns(void) {
    AStreamStats st;
    astream_stats(&st);
    return st.underruns;
}
static uint64_t live_streams(void) {
    AStreamStats st;
    astream_stats(&st);
    return st.live;
}

/* A DirectSound-like source: a ramp, independent of any wave bank. */
static int ramp_pos;
static int ramp_fill(void *ctx, int16_t *dst, int max) {
    (void)ctx;
    for (int i = 0; i < max; i++) dst[i] = (int16_t)((ramp_pos++ % 400) * 4 - 800);
    return max;
}
/* The synchronous reader through a voice: a fill that is not wave_reader_fill gets no read-ahead. */
static int sync_fill(void *ctx, int16_t *dst, int max) { return wave_reader_fill(ctx, dst, max); }

/* Output chunks of a voice until it stops (or n chunks); playing[k] = voice_playing after chunk k. */
static int mix_voice_out(AudioVoice *v, WaveReader *r, int16_t *out, int *playing, int n) {
    int k;
    for (k = 0; k < n; k++) {
        if (r && r->stream && !astream_wait_ready(r->stream, 5000)) return -1;
        audio_lock();
        audio_mix(out + (size_t)k * AUDIO_CHUNK * 2, AUDIO_CHUNK);
        audio_unlock();
        playing[k] = voice_playing(v);
        if (!playing[k]) { k++; break; }
    }
    return k;
}

static void test_ramp_voice_unchanged(int registered, int16_t *ref) {
    ramp_pos = 0;
    AStreamStats a, b;
    astream_stats(&a);
    AudioVoice *v = voice_new(1, AUDIO_RATE, ramp_fill, NULL);
    voice_play(v, 1);
    int16_t out[AUDIO_CHUNK * 2 * 8];
    for (int k = 0; k < 8; k++) {
        audio_lock();
        audio_mix(out + k * AUDIO_CHUNK * 2, AUDIO_CHUNK);
        audio_unlock();
    }
    voice_free(v);
    astream_stats(&b);
    if (!registered) memcpy(ref, out, sizeof out);
    else {
        CHECK(!memcmp(ref, out, sizeof out), "DirectSound-like voice: same output with the wave reader hooks registered");
        CHECK(b.opened == a.opened, "DirectSound-like voice: no read-ahead stream opened");
    }
}

int main(void) {
    make_file();
    astream_set_read_fn(fake_read);
    setvbuf(stdout, NULL, _IOLBF, 0);

    /* 1. A voice of another source, before and after any wave reader registered its hooks. */
    static int16_t ramp_ref[AUDIO_CHUNK * 2 * 8];
    test_ramp_voice_unchanged(0, ramp_ref);
    {
        XwbEntry e = {XWB_PCM, 1, 16, AUDIO_RATE, 0, 64, 0, 0};
        XwbBank b = bank(&e, 1);
        WaveReader r;
        wave_reader_init(&r, &b, &e, 0);   /* registers the hooks */
    }
    test_ramp_voice_unchanged(1, ramp_ref);

    /* 2. The read-ahead plan follows the reader: to the loop end, back to the loop start. */
    {
        uint32_t g[ASTREAM_SLOTS];
        AStreamPlan p = {ASTREAM_GRAIN * 3 + 10, 4, ASTREAM_GRAIN * 1 + 8, ASTREAM_GRAIN * 3 - 8, -1};
        int n = astream_wanted(&p, ASTREAM_GRAIN * 10, g, ASTREAM_SLOTS);
        CHECK(n == 3 && g[0] == 3 && g[1] == 1 && g[2] == 2, "plan: pos in the last loop grain wraps to the loop start (%d grains: %u %u %u)",
              n, n > 0 ? g[0] : 99, n > 1 ? g[1] : 99, n > 2 ? g[2] : 99);
        p.loops = 0;
        n = astream_wanted(&p, ASTREAM_GRAIN * 10, g, ASTREAM_SLOTS);
        CHECK(n == 7 && g[0] == 3 && g[6] == 9, "plan: no repeats left reads on to the entry's end (%d grains)", n);
        p.pos = 0;
        n = astream_wanted(&p, ASTREAM_GRAIN * 100, g, ASTREAM_SLOTS);
        CHECK(n == ASTREAM_SLOTS && g[ASTREAM_SLOTS - 1] == ASTREAM_SLOTS - 1, "plan: capped at the stream's slots");
    }

    /* 3. Same frames as the synchronous reader: codecs, offsets, loop points, truncation. */
    {
        XwbEntry es[] = {
            /* PCM16 stereo, longer than the read-ahead window, unaligned loop over grain edges, 2 repeats */
            {XWB_PCM, 2, 16, 44100, 333, 300000, 123457, 50001},
            /* ADPCM stereo, loop start inside a block, loop forever */
            {XWB_XADPCM, 2, 0, 22050, 4000, 72 * 3000, 72 * 100 + 10, 72 * 500},
            /* PCM8 mono, no loop region */
            {XWB_PCM, 1, 8, 22050, 77, 10001, 0, 0},
            /* ADPCM mono, loop region shorter than a grain, 3 repeats */
            {XWB_XADPCM, 1, 0, 32000, 999, 36 * 700, 36 * 600, 36 * 40},
            /* truncated: the entry runs past the end of the file */
            {XWB_PCM, 2, 16, 48000, FILE_LEN - DATA_OFF - 20000, 60000, 0, 0},
            {XWB_XADPCM, 2, 0, 48000, FILE_LEN - DATA_OFF - 72 * 100 - 30, 72 * 400, 0, 0},
        };
        int loops[] = {2, -1, 0, 3, 0, 0};
        const char *what[] = {"pcm16 stereo, loops 2", "adpcm stereo, loop forever", "pcm8 mono", "adpcm mono, short loop x3",
                              "pcm16 truncated by the file", "adpcm truncated by the file"};
        int sizes[] = {97, 240, 1000, 1, 513};
        enum { CAP = 400000 };
        int16_t *a = malloc(CAP * 2 * sizeof *a), *bb = malloc(CAP * 2 * sizeof *bb);
        XwbBank b = bank(es, 6);
        for (int i = 0; i < 6; i++) {
            WaveReader ra, rb;
            wave_reader_init(&ra, &b, &es[i], loops[i]);
            wave_reader_init(&rb, &b, &es[i], loops[i]);
            wave_reader_attach(&rb);
            uint64_t u0 = underruns();
            int na = drain(&ra, a, CAP, sizes, 5, 0), nb = drain(&rb, bb, CAP, sizes, 5, 1);
            CHECK(rb.stream != NULL, "%s: the attached reader reads ahead", what[i]);
            CHECK(na > 0 && na == nb && !memcmp(a, bb, (size_t)na * es[i].channels * sizeof *a) && underruns() == u0,
                  "%s: %d frames, read-ahead gives the same %d frames, no underrun", what[i], na, nb);
            wave_reader_release(&rb);
            CHECK(rb.stream == NULL, "%s: release drops the stream", what[i]);
        }
        /* independent oracle for the synchronous reader: PCM16 frames are the file's bytes */
        WaveReader r;
        wave_reader_init(&r, &b, &es[0], 0);
        int n = drain(&r, a, CAP, sizes, 5, 0), same = n == 300000 / 4;
        for (int k = 0; k < n * 2 && same; k++)
            same = a[k] == (int16_t)(file[DATA_OFF + 333 + 2 * k] | file[DATA_OFF + 334 + 2 * k] << 8);
        CHECK(same, "synchronous reader (no voice): PCM16 frames are the file's bytes (%d frames)", n);
        free(a);
        free(bb);
    }

    /* 4. A slow disk never slows the mixer: silence on the underrun, then the right samples. */
    {
        XwbEntry e = {XWB_PCM, 2, 16, AUDIO_RATE, 4096, 200000, 0, 0};
        XwbBank b = bank(&e, 1);
        WaveReader ref, r;
        int16_t want[240 * 2], got[240 * 2];
        wave_reader_init(&ref, &b, &e, 0);
        wave_reader_fill(&ref, want, 240);
        slow_ms = 40;
        wave_reader_init(&r, &b, &e, 0);
        wave_reader_attach(&r);
        uint64_t u0 = underruns();
        memset(got, 0x55, sizeof got);
        double t0 = now_ms();
        int n = wave_reader_fill(&r, got, 240);
        double dt = now_ms() - t0;
        int zero = 1;
        for (int k = 0; k < 480; k++) zero &= got[k] == 0;
        CHECK(n == 240 && zero && dt < 2.0 && underruns() == u0 + 1,
              "slow disk: the reader returns 240 silent frames in %.3f ms and counts an underrun", dt);
        CHECK(astream_wait_ready(r.stream, 5000), "slow disk: the read-ahead arrives");
        n = wave_reader_fill(&r, got, 240);
        CHECK(n == 240 && !memcmp(got, want, sizeof want), "slow disk: then the reader resumes at the first frame");
        wave_reader_release(&r);

        /* through a voice and the mixer, under the audio lock */
        WaveReader *rv = malloc(sizeof *rv);
        wave_reader_init(rv, &b, &e, 0);
        AudioVoice *v = voice_new(2, AUDIO_RATE, wave_reader_fill, rv);
        CHECK(rv->stream != NULL, "voice_new starts the read-ahead of a streamed wave");
        voice_play(v, 1);
        int16_t out[AUDIO_CHUNK * 2];
        double worst = 0;
        int silent = 1;
        for (int k = 0; k < 4; k++) {
            audio_lock();
            t0 = now_ms();
            audio_mix(out, AUDIO_CHUNK);
            dt = now_ms() - t0;
            audio_unlock();
            if (dt > worst) worst = dt;
            for (int j = 0; j < AUDIO_CHUNK * 2; j++) silent &= out[j] == 0;
        }
        CHECK(worst < 2.0 && silent, "slow disk: audio_mix under the lock takes at most %.3f ms and outputs silence", worst);
        CHECK(voice_playing(v), "slow disk: the voice keeps playing through the underrun");
        astream_wait_ready(rv->stream, 5000);
        audio_lock();
        audio_mix(out, AUDIO_CHUNK);
        audio_unlock();
        int loud = 0;
        for (int j = 0; j < AUDIO_CHUNK * 2; j++) loud |= out[j] != 0;
        CHECK(loud, "slow disk: the voice sounds once its data arrived");

        /* 5. Freeing the voice and its reader while a read is in flight. */
        uint64_t live0 = live_streams();
        AStreamPlan far = {150000, 4, 0, 0, 0};
        int entered = reads_entered;
        astream_plan(rv->stream, &far);   /* new grains to read: a read starts */
        double tw = now_ms();
        while (reads_entered == entered && now_ms() - tw < 2000) sleep_ms(1);
        int inflight = reads_entered != reads_left;
        t0 = now_ms();
        voice_free(v);
        memset(rv, 0xAA, sizeof *rv);
        free(rv);
        dt = now_ms() - t0;
        CHECK(inflight && dt < 5.0, "voice_free with a read in flight returns in %.3f ms", dt);
        tw = now_ms();
        while (live_streams() >= live0 && now_ms() - tw < 2000) sleep_ms(1);
        CHECK(live_streams() == live0 - 1, "the stream is freed once its read completes");
        slow_ms = 0;
    }

    /* 6. End of the sound: same output and same final chunk as the synchronous reader. */
    {
        XwbEntry e = {XWB_PCM, 2, 16, 44100, 64, 9000 * 4, 2000 * 4, 3000 * 4};
        XwbBank b = bank(&e, 1);
        enum { N = 200 };
        static int16_t oa[N * AUDIO_CHUNK * 2], ob[N * AUDIO_CHUNK * 2];
        int pa[N], pb[N];
        WaveReader *ra = malloc(sizeof *ra), *rb = malloc(sizeof *rb);
        wave_reader_init(ra, &b, &e, 1);
        AudioVoice *va = voice_new(2, e.rate, sync_fill, ra);
        CHECK(ra->stream == NULL, "a voice with another fill does not read ahead");
        voice_play(va, 1);
        int ka = mix_voice_out(va, NULL, oa, pa, N);
        voice_free(va);
        wave_reader_init(rb, &b, &e, 1);
        AudioVoice *vb = voice_new(2, e.rate, wave_reader_fill, rb);
        voice_play(vb, 1);
        int kb = mix_voice_out(vb, rb, ob, pb, N);
        voice_free(vb);
        CHECK(ka > 0 && ka < N && ka == kb && !memcmp(oa, ob, (size_t)ka * AUDIO_CHUNK * 4),
              "looped stream: same %d output chunks and the voice ends in the same chunk (%d)", ka, kb);
        free(ra);
        free(rb);

        /* in-memory bank: no read-ahead, same output as the synchronous path */
        XwbBank m = bank(&e, 1);
        m.mem = file + DATA_OFF;
        m.fd = -1;
        ra = malloc(sizeof *ra);
        rb = malloc(sizeof *rb);
        wave_reader_init(ra, &m, &e, 1);
        wave_reader_init(rb, &m, &e, 1);
        va = voice_new(2, e.rate, sync_fill, ra);
        voice_play(va, 1);
        ka = mix_voice_out(va, NULL, oa, pa, N);
        voice_free(va);
        vb = voice_new(2, e.rate, wave_reader_fill, rb);
        CHECK(rb->stream == NULL, "in-memory bank: no read-ahead stream");
        voice_play(vb, 1);
        kb = mix_voice_out(vb, NULL, ob, pb, N);
        voice_free(vb);
        CHECK(ka > 0 && ka == kb && !memcmp(oa, ob, (size_t)ka * AUDIO_CHUNK * 4), "in-memory bank: same output and end (%d chunks)", ka);
        free(ra);
        free(rb);
    }

    astream_shutdown();
    AStreamStats st;
    astream_stats(&st);
    CHECK(st.live == 0, "no stream left after the voices were freed (%llu)", (unsigned long long)st.live);
    printf(failures ? "%d FAILED\n" : "ALL OK\n", failures);
    return failures ? 1 : 0;
}
