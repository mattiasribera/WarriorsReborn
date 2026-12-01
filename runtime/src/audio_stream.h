/* Read-ahead for streamed wave bank entries: keeps disk I/O out of the audio lock.
 *
 * A streamed XACT wave (a WaveReader over a file-backed wave bank, src/xact.h) used to read its
 * bytes with plat_pread from the mixer, which runs under audio_lock: any disk latency froze every
 * guest XACT/DirectSound call waiting for that lock. Now a voice's reader owns an AStream: one host
 * I/O thread (started on the first stream, never holding audio_lock) reads the entry ahead into a
 * small per-stream cache of fixed grains, following the reader's own path (linear to the end of the
 * pass, then back to the loop start while repeats remain). The mixer only copies cached bytes; a
 * grain that is not loaded yet is an underrun: the reader outputs silence for that call (counted)
 * and never waits for the disk.
 *
 * Memory per stream: at most ASTREAM_SLOTS grains of ASTREAM_GRAIN bytes (fewer for short entries).
 * Lock order: audio_lock, then the stream lock; the I/O thread takes only the stream lock and
 * reads without it into a slot it marked loading. */
#ifndef AUDIO_STREAM_H
#define AUDIO_STREAM_H
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define ASTREAM_GRAIN 4608   /* 72 * 64: whole ADPCM blocks of 1 or 2 channels, the WaveReader io size */
/* 147 KB per stream: about 0.77 s of 16-bit stereo 48 kHz PCM, 2.7 s of stereo 48 kHz ADPCM. */
#define ASTREAM_SLOTS 32

/* Positional read used by every wave bank read (synchronous and read-ahead): plat_pread unless a
 * test installs its own (NULL restores plat_pread). */
typedef ssize_t (*AStreamReadFn)(int fd, void *buf, size_t len, uint64_t off);
void astream_set_read_fn(AStreamReadFn fn);
ssize_t astream_pread(int fd, void *buf, size_t len, uint64_t off);

typedef struct AStream AStream;
/* A stream over length bytes of fd starting at file offset base. Starts the I/O thread on first
 * use; NULL when it cannot (the caller keeps reading synchronously). Reading starts at once from
 * byte 0 (play once) until astream_plan says otherwise. */
AStream *astream_open(int fd, uint64_t base, uint32_t length);
/* Detaches the stream: freed now, or by the I/O thread once its read in flight completes (the
 * caller may free whatever owned the stream right away). NULL is ignored. */
void astream_close(AStream *s);

/* Where the reader is and how it will move (the WaveReader's rules): bytes are consumed from pos up
 * to the end of the pass, (loop_length && loops ? loop_start + loop_length : length) rounded down to
 * unit, then from (loop_length ? loop_start : 0) rounded down to unit while loops != 0 (a positive
 * count decrements on every wrap, -1 repeats forever). The read-ahead follows that path. */
typedef struct {
    uint32_t pos, unit, loop_start, loop_length;
    int loops;
} AStreamPlan;
void astream_plan(AStream *s, const AStreamPlan *p);
/* Grains (byte index / ASTREAM_GRAIN) the plan will read next, in order, without repeats, at most
 * max. Pure; exposed for tests. */
int astream_wanted(const AStreamPlan *p, uint32_t length, uint32_t *grains, int max);

/* Copies bytes [pos, pos + n) of the entry (n <= ASTREAM_GRAIN) into dst without waiting for I/O.
 * Returns 1 when copied, 0 when not loaded yet (the I/O thread is woken), -1 when the file has no
 * such bytes (past the entry, a short read or a read error: the old synchronous end of the wave). */
int astream_read(AStream *s, uint32_t pos, uint32_t n, uint8_t *dst);
/* Tests: waits until every grain of the current plan is loaded (1) or timeout_ms passed (0). */
int astream_wait_ready(AStream *s, int timeout_ms);

/* Stops the I/O thread (audio_close). Streams stay valid; reads only miss until a new stream
 * restarts the thread. */
void astream_shutdown(void);

/* Counters since start: streams opened and still live, reads, bytes, the slowest read, reads over
 * 50 ms, and the underruns readers reported (calls that output silence) with their frames. */
typedef struct {
    uint64_t opened, live, reads, bytes, slow_reads, underruns, underrun_frames;
    double max_read_ms;
} AStreamStats;
void astream_stats(AStreamStats *st);
void astream_note_underrun(int frames);
#endif
