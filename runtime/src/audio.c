/* Host audio output: mixer thread, backends and WAV dump (see audio.h). SDL2 is loaded with
 * dlopen like the video backend, so the build needs no audio development packages; the few
 * prototypes and constants used are declared below (values from SDL2's public headers, stable
 * across 2.x). SDL2 picks the platform's audio system at run time (PulseAudio/PipeWire/ALSA on
 * Linux, WASAPI/DirectSound on Windows). */
#define _GNU_SOURCE
#include "audio.h"
#include "audio_stream.h"
#include "diaglog.h"
#include "platform.h"
#include "resample.h"
#include "reverb.h"
#include "steam_audio.h"
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MAX_STEP 8           /* highest source/output rate ratio the FIFO is sized for */
/* One chunk at MAX_STEP, the kernel history and lookahead on both sides, the repeated first frame
 * and the silent tail after the end (resample.h). */
#define FIFO_FRAMES (AUDIO_CHUNK * MAX_STEP + 4 * RESAMPLE_MAX_REACH + 64)

/* Source frames stream through a FIFO. The resampler reads around a fractional position pos
 * (FIFO frames), which keeps hist = max_reach - 1 frames of history behind it. A new (or reset)
 * voice starts with prime = hist + delay copies of its first frame, pos = hist: the output then
 * runs delay source frames behind the source (0 for linear, RESAMPLE_SINC_DELAY for sinc), and
 * sinc asks the source for exactly the frames linear interpolation does. At the end of the source
 * the FIFO gets a tail (silence for sinc, the last frame repeated for linear, as before), and the
 * voice stops once the kernel runs past it. */
#define BIN_RING 64   /* > AUDIO_ITD_MAX + 1 */
struct AudioVoice {
    AudioVoice *next;
    int channels, playing, ended, primed, tailed;
    uint32_t rate;
    ResampleKind kind;
    AudioFill fill;
    void *ctx;
    float g[2][2], vol;
    float send;              /* reverb send (linear, absolute: not scaled by vol) */
    float pitch, pitch_target;   /* Doppler ratio, eased towards the target per chunk */
    float lp_a, lp_y[2];     /* one-pole low-pass (rear cue): y += a (x - y); a = 1 bypasses */
    int32_t tag;             /* --audio-levels: what the voice plays (voice_set_tag), -1 untagged */
    /* --audio-hrtf (audio_binaural): mono voices only; bin_cur glides to bin_tgt over a chunk */
    int bin;
    AudioBinaural bin_cur, bin_tgt;
    float bin_ring[BIN_RING];   /* the voice's mono signal, newest at bin_pos - 1 */
    int bin_pos;
    float bin_ear[2], bin_el;   /* the ears' head-shadow and the elevation shelf's one-pole states */
    SaBinaural *sa;          /* audio_set_steam_hrtf: the voice's Steam Audio binaural effect (NULL until needed) */
    uint64_t end_frame;      /* voice_end_frame: output frame at the end of the chunk it ran out in */
    double pos;              /* source position of the next output frame inside the FIFO */
    int fifo_n;              /* buffered source frames */
    int16_t fifo[FIFO_FRAMES * 2];
};

static pthread_mutex_t lock;   /* recursive: HLE code holds it across voice_* calls */
static pthread_once_t lock_once = PTHREAD_ONCE_INIT;
static AudioVoice *voices;
static pthread_t mixer;
static volatile int running;
static uint64_t mixed;
static FILE *dump;
static uint32_t dump_bytes;
static int is_open;
static float limiter_gain = 1.0f;
static ResampleKind resampler = RESAMPLE_SINC;
static int stats_on;
/* --audio-levels: per-second energy (sum of squared output samples, before the limiter) per voice
 * tag, of the reverb return and of the whole mix. */
#define LVL_TAGS 128
static int levels_on;
static struct { int32_t tag; double e; } lvl[LVL_TAGS];
static int nlvl;
static double lvl_rev, lvl_all;
static float lvl_lim = 1.0f;   /* lowest peak-limiter gain of the second */
static uint32_t lvl_frames;
static uint64_t lvl_second;
static struct { uint64_t ns, reverb_ns, chunks, voice_chunks; } mstat;   /* audio_mix cost, for --stats */
static Reverb reverb;
static int reverb_on = 1, reverb_ready;   /* --reverb / --no-reverb */
static int steam_hrtf;   /* audio_set_steam_hrtf */
_Static_assert(AUDIO_CHUNK == SA_FRAME, "Steam Audio effects run on the mixer's chunks");
#define LIMIT 32000.f   /* limiter ceiling, about -0.2 dBFS */

static void lock_init(void) {
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&lock, &a);
    pthread_mutexattr_destroy(&a);
}
void audio_lock(void) { pthread_once(&lock_once, lock_init); pthread_mutex_lock(&lock); }
void audio_unlock(void) { pthread_mutex_unlock(&lock); }
int audio_is_open(void) { return is_open; }
void audio_set_resampler(int kind) { resampler = kind == RESAMPLE_LINEAR ? RESAMPLE_LINEAR : RESAMPLE_SINC; }
const char *audio_resampler_name(void) { return resample_name(resampler); }
void audio_set_stats(int on) { stats_on = on; }
void audio_set_levels(int on) { levels_on = on != 0; }
static void lvl_add(int32_t tag, double e) {
    for (int i = 0; i < nlvl; i++)
        if (lvl[i].tag == tag) { lvl[i].e += e; return; }
    if (nlvl < LVL_TAGS) lvl[nlvl++] = (typeof(lvl[0])){tag, e};
}
static double lvl_db(double e, uint32_t frames) {
    return e > 0 && frames ? 10.0 * log10(e / (2.0 * frames)) - 20.0 * log10(32768.0) : -120.0;
}
/* One "[levels]" line per second of mixed audio: tags in order of first sound. */
static void lvl_flush(void) {
    char buf[2048];
    int len = snprintf(buf, sizeof buf, "[levels] t=%llu all %.1f rev %.1f lim %.1f", (unsigned long long)lvl_second,
                       lvl_db(lvl_all, lvl_frames), lvl_db(lvl_rev, lvl_frames), 20.0 * log10(lvl_lim > 1e-6f ? lvl_lim : 1e-6f));
    for (int i = 0; i < nlvl && len < (int)sizeof buf - 24; i++)
        len += snprintf(buf + len, sizeof buf - len, " %x:%.1f", (unsigned)lvl[i].tag, lvl_db(lvl[i].e, lvl_frames));
    printf("%s\n", buf);
    fflush(stdout);
    nlvl = 0;
    lvl_rev = lvl_all = 0;
    lvl_lim = 1.0f;
    lvl_frames = 0;
    lvl_second++;
}
static void reverb_ensure(void) { if (!reverb_ready) { reverb_init(&reverb); reverb_ready = 1; } }
void audio_set_reverb(int on) { audio_lock(); reverb_on = on != 0; audio_unlock(); }
int audio_reverb_enabled(void) { return reverb_on; }
/* the title's parameters, and --audio-reverb-geo's decay and HF ratio over them */
static ReverbI3dl2 title_i3dl2;
static int title_i3dl2_set, geo_on;
static float geo_decay, geo_hf;
static void reverb_apply(void) {
    ReverbI3dl2 p = title_i3dl2_set ? title_i3dl2 : reverb.p;
    if (geo_on) p.decay_time = geo_decay, p.decay_hf_ratio = geo_hf;
    reverb_set_i3dl2(&reverb, &p);
}
void audio_set_i3dl2(const ReverbI3dl2 *p) {
    audio_lock();
    reverb_ensure();
    title_i3dl2 = *p;
    title_i3dl2_set = 1;
    reverb_apply();
    audio_unlock();
}
void audio_get_i3dl2(ReverbI3dl2 *p) {
    audio_lock();
    reverb_ensure();
    *p = title_i3dl2_set ? title_i3dl2 : reverb.p;
    audio_unlock();
}
void audio_set_reverb_geo(int on, float decay, float hf_ratio) {
    audio_lock();
    reverb_ensure();
    const int was = geo_on;
    geo_on = on && decay > 0 && hf_ratio > 0;
    geo_decay = decay, geo_hf = hf_ratio;
    if (geo_on || was) reverb_apply();
    audio_unlock();
}
static int xbox_headroom = 1;   /* --no-xbox-headroom */
void audio_set_xbox_headroom(int on) { xbox_headroom = on != 0; }
int audio_xbox_headroom(void) { return xbox_headroom; }
int32_t audio_ds_default_headroom(uint32_t flags) { return flags & 0x182000u || flags & 0x200010u ? 0 : AUDIO_XBOX_HEADROOM; }
uint64_t audio_frames_mixed(void) { return __atomic_load_n(&mixed, __ATOMIC_SEQ_CST); }

float audio_db100_to_gain(int32_t db100) {
    if (db100 >= 0) return 1.0f;
    if (db100 <= -10000) return 0.0f;
    return powf(10.0f, (float)db100 / 2000.0f);
}

/* ---- DirectSound 3D ----
 * Distance model as documented for DirectSound 3D (IDirectSound3DBuffer::SetMinDistance /
 * SetMaxDistance, IDirectSound3DListener::SetRolloffFactor): the level halves per doubling of
 * the distance beyond the minimum distance (rolloff 1), and stays constant beyond the maximum. */
float audio_ds3d_distance_gain(float dist, float min_dist, float max_dist, float rolloff) {
    if (!(min_dist > 0) || !(rolloff > 0) || !(dist > min_dist)) return 1.0f;
    if (max_dist > min_dist && dist > max_dist) dist = max_dist;
    return min_dist / (min_dist + rolloff * (dist - min_dist));
}

float audio_ds3d_curve_gain(float dist, float min_dist, float max_dist, const float *curve, int n, float rolloff) {
    if (!curve || n <= 0 || !(max_dist > min_dist)) return audio_ds3d_distance_gain(dist, min_dist, max_dist, rolloff);
    if (!(dist > min_dist)) return 1.0f;
    if (dist > max_dist) dist = max_dist;
    float seg = (max_dist - min_dist) / (float)n, pos = (dist - min_dist) / seg;
    int i = (int)pos;
    if (i >= n) i = n - 1;
    float a = i ? curve[i - 1] : 1.0f, b = curve[i];
    return a + (b - a) * (pos - (float)i);
}

/* Constant-power pan: L = sqrt((1 - p) / 2), R = sqrt((1 + p) / 2), so L^2 + R^2 = 1 at every
 * position and a centered source is 0.707 (-3 dB) per ear. */
#define PAN_DEPTH 0.8f   /* hardest pan (source fully to one side): about -9.5 dB on the far ear */
void audio_ds3d_pan(const float pos[3], const float front[3], const float top[3], const float src[3], float min_dist,
                    float lr[2]) {
    float d[3] = {src[0] - pos[0], src[1] - pos[1], src[2] - pos[2]};
    float right[3] = {top[1] * front[2] - top[2] * front[1], top[2] * front[0] - top[0] * front[2],
                      top[0] * front[1] - top[1] * front[0]};
    float dl = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    float rl = sqrtf(right[0] * right[0] + right[1] * right[1] + right[2] * right[2]);
    lr[0] = lr[1] = 0.70710678f;
    if (!(dl > 1e-6f) || !(rl > 1e-6f)) return;
    float x = (d[0] * right[0] + d[1] * right[1] + d[2] * right[2]) / (dl * rl);   /* -1 left .. 1 right */
    if (min_dist > 0 && dl < min_dist) x *= dl / min_dist;
    float p = fmaxf(-1.0f, fminf(1.0f, x)) * PAN_DEPTH;
    lr[0] = sqrtf(0.5f * (1.0f - p));
    lr[1] = sqrtf(0.5f * (1.0f + p));
}

/* ---- Doppler and the front/back cue ---- */
static float dot3(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

float audio_doppler_ratio(const float lis_pos[3], const float lis_vel[3], const float src_pos[3], const float src_vel[3],
                          float c, float max_ratio) {
    float u[3] = {lis_pos[0] - src_pos[0], lis_pos[1] - src_pos[1], lis_pos[2] - src_pos[2]}, d = sqrtf(dot3(u, u));
    if (!(d > 1e-4f) || !(c > 0)) return 1.0f;
    for (int i = 0; i < 3; i++) u[i] /= d;
    float lim = 0.5f * c, vl = dot3(lis_vel, u), vs = dot3(src_vel, u);
    vl = fmaxf(-lim, fminf(lim, vl));
    vs = fmaxf(-lim, fminf(lim, vs));
    float r = (c - vl) / (c - vs);
    if (!(max_ratio >= 1)) max_ratio = 1;
    return isfinite(r) ? fmaxf(1.0f / max_ratio, fminf(max_ratio, r)) : 1.0f;
}

#define VEL_TAU 0.1      /* smoothing time constant, s */
#define VEL_MIN_DT 1e-3  /* updates closer than this are folded into the next */
#define VEL_MAX_DT 0.5   /* a longer gap restarts the estimate */
void audio_velocity_update(AudioVelocity *e, const float pos[3], double t, float max_speed) {
    if (!e->have) {
        memcpy(e->pos, pos, sizeof e->pos);
        memset(e->vel, 0, sizeof e->vel);
        e->t = t;
        e->have = 1;
        return;
    }
    double dt = t - e->t;
    if (dt >= 0 && dt < VEL_MIN_DT) return;
    float raw[3];
    for (int i = 0; i < 3; i++) raw[i] = (float)((pos[i] - e->pos[i]) / dt);
    memcpy(e->pos, pos, sizeof e->pos);
    e->t = t;
    if (!(dt > 0) || dt > VEL_MAX_DT || !(sqrtf(dot3(raw, raw)) <= max_speed)) { memset(e->vel, 0, sizeof e->vel); return; }
    float a = (float)(1 - exp(-dt / VEL_TAU));
    for (int i = 0; i < 3; i++) e->vel[i] += a * (raw[i] - e->vel[i]);
}

float audio_rear_lowpass(const float pos[3], const float front[3], const float src[3], float min_dist) {
    float d[3] = {src[0] - pos[0], src[1] - pos[1], src[2] - pos[2]}, dl = sqrtf(dot3(d, d)), fl = sqrtf(dot3(front, front));
    if (!(dl > 1e-6f) || !(fl > 1e-6f)) return 1.0f;
    float f = dot3(d, front) / (dl * fl);   /* 1 ahead .. -1 behind */
    if (min_dist > 0 && dl < min_dist) f *= dl / min_dist;
    if (!(f < 0)) return 1.0f;
    const float a5k = 1.0f - expf(-2.0f * 3.14159265f * 5000.0f / AUDIO_RATE);
    return 1.0f + fmaxf(f, -1.0f) * (1.0f - a5k);
}

/* ---- 3D audio: air absorption, occlusion, binaural ---- */
static float one_pole(float fc) { return 1.0f - expf(-2.0f * 3.14159265f * fc / AUDIO_RATE); }

float audio_air_lowpass(float dist, float min_dist) {
    if (!(dist > min_dist) || !isfinite(dist)) return 1.0f;
    const float x = (dist - (min_dist > 0 ? min_dist : 0)) / AUDIO_AIR_DIST, k = x / (1.0f + x);
    return 1.0f - k * (1.0f - one_pole(2000.0f));
}

void audio_occlusion(float o, float *gain, float *lp) {
    if (!(o > 0)) { *gain = 1.0f; *lp = 1.0f; return; }
    const float a1 = one_pole(1200.0f), a2 = one_pole(650.0f);
    if (o <= 1) {
        *gain = 1.0f - 0.5f * o;
        *lp = 1.0f - (1.0f - a1) * o;
    } else {
        const float t = o < 2 ? o - 1 : 1;
        *gain = 0.5f + (1.0f / 3 - 0.5f) * t;
        *lp = a1 + (a2 - a1) * t;
    }
}

float audio_lowpass_min(float a, float b) { return a < b ? a : b; }

#define HEAD_RADIUS 0.0875f   /* m */
#define SOUND_SPEED 343.0f    /* m/s */
#define BIN_ILD 0.3f          /* broadband level difference: near/far sqrt((1 +- 0.3)/2), about 2.7 dB at the side */
#define BIN_SHADOW_HZ 1800.0f /* far-ear one-pole cutoff of a source fully to one side */
#define BIN_ELEV 0.3f         /* highs above 6 kHz x(1 + 0.3 elev): +2.3 dB above, -3.1 dB below */
#define BIN_ELEV_HZ 6000.0f
void audio_binaural(const float pos[3], const float front[3], const float top[3], const float src[3], float min_dist,
                    AudioBinaural *out) {
    *out = (AudioBinaural){{0.70710678f, 0.70710678f}, {0, 0}, {1, 1}, 0, {0, 0, -1}, 0};
    float d[3] = {src[0] - pos[0], src[1] - pos[1], src[2] - pos[2]};
    float right[3] = {top[1] * front[2] - top[2] * front[1], top[2] * front[0] - top[0] * front[2], top[0] * front[1] - top[1] * front[0]};
    const float dl = sqrtf(dot3(d, d)), rl = sqrtf(dot3(right, right)), ul = sqrtf(dot3(top, top));
    if (!(dl > 1e-6f) || !(rl > 1e-6f) || !(ul > 1e-6f)) return;
    float x = dot3(d, right) / (dl * rl), y = dot3(d, top) / (dl * ul);   /* -1 left .. 1 right; -1 below .. 1 above */
    if (min_dist > 0 && dl < min_dist) { x *= dl / min_dist; y *= dl / min_dist; }
    x = fmaxf(-1.0f, fminf(1.0f, x));
    y = fmaxf(-1.0f, fminf(1.0f, y));
    const float ax = fabsf(x), th = asinf(ax);
    const int near_ear = x > 0, far_ear = !near_ear;
    out->delay[far_ear] = fminf(AUDIO_ITD_MAX, HEAD_RADIUS / SOUND_SPEED * (th + sinf(th)) * AUDIO_RATE);
    out->gain[near_ear] = sqrtf(0.5f * (1.0f + BIN_ILD * ax));
    out->gain[far_ear] = sqrtf(0.5f * (1.0f - BIN_ILD * ax));
    out->shadow[far_ear] = 1.0f - (1.0f - one_pole(BIN_SHADOW_HZ)) * ax;
    out->elev = y;
    sa_listener_dir(pos, front, top, src, out->dir);
    out->blend = min_dist > 0 && dl < min_dist ? dl / min_dist : 1.0f;
}

/* ---- voices ---- */
static AudioFill hook_fill;
static void (*hook_attach)(void *ctx), (*hook_release)(void *ctx);
void audio_set_fill_hooks(AudioFill fill, void (*attach)(void *ctx), void (*release)(void *ctx)) {
    audio_lock();
    hook_fill = fill;
    hook_attach = attach;
    hook_release = release;
    audio_unlock();
}

static void voice_restart(AudioVoice *v) {
    if (v->sa) sa_binaural_reset(v->sa);
    v->fifo_n = 0;
    v->primed = v->tailed = v->ended = 0;
    v->pos = resample_max_reach(v->kind) - 1;
}

AudioVoice *voice_new(int channels, uint32_t rate, AudioFill fill, void *ctx) {
    AudioVoice *v = calloc(1, sizeof *v);
    if (!v) return NULL;
    v->channels = channels == 2 ? 2 : 1;
    v->rate = rate ? rate : AUDIO_RATE;
    v->fill = fill;
    v->ctx = ctx;
    v->vol = 1.0f;
    v->pitch = v->pitch_target = 1.0f;
    v->lp_a = 1.0f;
    v->tag = -1;
    v->kind = resampler;
    v->pos = resample_max_reach(v->kind) - 1;
    if (v->channels == 2) { v->g[0][0] = 1; v->g[1][1] = 1; }
    else { v->g[0][0] = 1; v->g[0][1] = 1; }
    audio_lock();
    if (fill && fill == hook_fill && hook_attach) hook_attach(ctx);
    v->next = voices;
    voices = v;
    audio_unlock();
    return v;
}
void voice_free(AudioVoice *v) {
    if (!v) return;
    audio_lock();
    for (AudioVoice **p = &voices; *p; p = &(*p)->next)
        if (*p == v) { *p = v->next; break; }
    sa_binaural_free(v->sa);
    if (v->fill && v->fill == hook_fill && hook_release) hook_release(v->ctx);
    audio_unlock();
    free(v);
}
void voice_play(AudioVoice *v, int on) {
    audio_lock();
    v->playing = on;
    v->end_frame = 0;
    if (on && v->ended) voice_restart(v);   /* the FIFO only holds the tail of the finished sound */
    audio_unlock();
}
int voice_playing(const AudioVoice *v) { return v->playing; }
uint64_t voice_end_frame(const AudioVoice *v) { return v->end_frame; }
void voice_set_rate(AudioVoice *v, uint32_t rate) { audio_lock(); if (rate) v->rate = rate; audio_unlock(); }
void voice_set_gains(AudioVoice *v, const float g[2][2]) { audio_lock(); memcpy(v->g, g, sizeof v->g); audio_unlock(); }
void voice_set_volume(AudioVoice *v, float gain) { audio_lock(); v->vol = gain; audio_unlock(); }
void voice_reset(AudioVoice *v) { audio_lock(); voice_restart(v); audio_unlock(); }
void voice_set_send(AudioVoice *v, float gain) { audio_lock(); v->send = gain; audio_unlock(); }
void voice_set_pitch(AudioVoice *v, float ratio) {
    if (!(ratio > 0)) ratio = 1.0f;
    audio_lock();
    v->pitch_target = ratio;
    if (!v->playing) v->pitch = ratio;   /* a voice starts at its ratio, no glide */
    audio_unlock();
}
float voice_pitch(const AudioVoice *v) { return v->pitch_target; }
void voice_set_tag(AudioVoice *v, int32_t tag) { audio_lock(); v->tag = tag; audio_unlock(); }
void voice_set_binaural(AudioVoice *v, const AudioBinaural *b) {
    audio_lock();
    if (!b) v->bin = 0;
    else {
        v->bin_tgt = *b;
        for (int e = 0; e < 2; e++) v->bin_tgt.delay[e] = fmaxf(0.0f, fminf(AUDIO_ITD_MAX, b->delay[e]));
        if (!v->bin) {   /* a fresh render: no glide, empty history */
            v->bin_cur = v->bin_tgt;
            memset(v->bin_ring, 0, sizeof v->bin_ring);
            v->bin_pos = 0;
            v->bin_ear[0] = v->bin_ear[1] = v->bin_el = 0;
            v->bin = 1;
            if (steam_hrtf && v->channels == 1) {
                if (!v->sa) v->sa = sa_binaural_new();
                else sa_binaural_reset(v->sa);
            }
        }
    }
    audio_unlock();
}
void voice_set_lowpass(AudioVoice *v, float a) { audio_lock(); v->lp_a = a > 0 && a < 1 ? a : 1.0f; audio_unlock(); }

/* --audio-hrtf: the mono samples s through the binaural render into acc (gains, delays and the ears'
 * one-poles glide linearly from bin_cur to bin_tgt over the m frames). Returns the added energy. */
static double mix_binaural(AudioVoice *v, const float *s, float *acc, int m) {
    const AudioBinaural *a = &v->bin_cur, *b = &v->bin_tgt;
    const float ael = 1.0f - expf(-2.0f * 3.14159265f * BIN_ELEV_HZ / AUDIO_RATE);
    double e = 0;
    for (int k = 0; k < m; k++) {
        const float t = (float)(k + 1) / m;
        float x = s[k];
        v->bin_el += ael * (x - v->bin_el);
        const float elev = a->elev + (b->elev - a->elev) * t;
        x += BIN_ELEV * elev * (x - v->bin_el);
        v->bin_ring[v->bin_pos] = x;
        float o[2];
        for (int ear = 0; ear < 2; ear++) {
            const float dly = a->delay[ear] + (b->delay[ear] - a->delay[ear]) * t;
            const int di = (int)dly;
            const float fr = dly - (float)di;
            const float s0 = v->bin_ring[(v->bin_pos - di) & (BIN_RING - 1)], s1 = v->bin_ring[(v->bin_pos - di - 1) & (BIN_RING - 1)];
            const float sh = a->shadow[ear] + (b->shadow[ear] - a->shadow[ear]) * t;
            v->bin_ear[ear] += sh * (s0 + (s1 - s0) * fr - v->bin_ear[ear]);
            o[ear] = v->bin_ear[ear] * (a->gain[ear] + (b->gain[ear] - a->gain[ear]) * t) * v->vol;
        }
        v->bin_pos = (v->bin_pos + 1) & (BIN_RING - 1);
        acc[k * 2] += o[0];
        acc[k * 2 + 1] += o[1];
        e += (double)o[0] * o[0] + (double)o[1] * o[1];
    }
    v->bin_cur = v->bin_tgt;
    v->bin_ear[0] = (v->bin_ear[0] + 1e-20f) - 1e-20f;
    v->bin_ear[1] = (v->bin_ear[1] + 1e-20f) - 1e-20f;
    v->bin_el = (v->bin_el + 1e-20f) - 1e-20f;
    return e;
}

void audio_set_steam_hrtf(int on) { audio_lock(); steam_hrtf = on && sa_ok(); audio_unlock(); }
int audio_steam_hrtf(void) { return steam_hrtf; }

/* audio_set_steam_hrtf: the mono samples s through the voice's Steam Audio binaural effect into acc
 * (one SA_FRAME block; a short last block is padded with silence). The effect crossfades its HRTF
 * from the previous block's direction itself. Returns the added energy. */
/* The CIPIC HRTF is louder than the constant-power pan (about +1 dB broadband ahead, +3 dB at
 * 300 Hz, measured with audio3d_test and a synthetic demo): -1.5 dB keeps the mix's balance. */
#define SA_HRTF_LEVEL 0.84f
static double mix_steam(AudioVoice *v, const float *s, float *acc, int m) {
    float in[SA_FRAME], l[SA_FRAME], r[SA_FRAME];
    memcpy(in, s, (size_t)m * sizeof *in);
    if (m < SA_FRAME) memset(in + m, 0, (size_t)(SA_FRAME - m) * sizeof *in);
    sa_binaural_apply(v->sa, v->bin_tgt.dir, v->bin_tgt.blend, in, l, r);
    double e = 0;
    for (int k = 0; k < m; k++) {
        const float ol = l[k] * v->vol * SA_HRTF_LEVEL, orr = r[k] * v->vol * SA_HRTF_LEVEL;
        acc[k * 2] += ol;
        acc[k * 2 + 1] += orr;
        e += (double)ol * ol + (double)orr * orr;
    }
    v->bin_cur = v->bin_tgt;
    return e;
}

/* Per-chunk easing of the Doppler ratio (5 ms chunks: about 20 ms to settle on a new target). */
#define PITCH_EASE 0.25f
static void mix_voice(AudioVoice *v, float *acc, float *send, int n) {
    v->pitch += (v->pitch_target - v->pitch) * PITCH_EASE;
    double step = (double)v->rate * v->pitch / AUDIO_RATE;
    if (step > MAX_STEP) step = MAX_STEP;
    int ch = v->channels, hist = resample_max_reach(v->kind) - 1, reach = resample_reach(v->kind, step);
    int prime = hist + (v->kind == RESAMPLE_SINC ? RESAMPLE_SINC_DELAY : 0);
    if (!v->primed) v->fifo_n = prime;
    int need = (int)floor(v->pos + (n - 1) * step) + reach + 1;
    while (!v->ended && v->fifo_n < need) {
        int got = v->fill(v->ctx, v->fifo + v->fifo_n * ch, need - v->fifo_n);
        if (got <= 0) { v->ended = 1; break; }
        if (!v->primed) {   /* history before the first frame: that frame repeated (no ramp-in) */
            for (int i = 0; i < prime; i++) memcpy(v->fifo + i * ch, v->fifo + prime * ch, ch * sizeof(int16_t));
            v->primed = 1;
        }
        v->fifo_n += got;
    }
    if (!v->primed) { v->fifo_n = 0; v->playing = 0; return; }   /* the source had no frames */
    if (v->ended && !v->tailed) {
        /* sinc: the delay plus the kernel's ringing after the last frame; linear: one frame */
        int tail = v->kind == RESAMPLE_SINC ? RESAMPLE_SINC_DELAY + 2 * reach + 1 : 1, last = v->fifo_n - 1;
        for (int i = 0; i < tail; i++, v->fifo_n++)
            if (v->kind == RESAMPLE_SINC) memset(v->fifo + v->fifo_n * ch, 0, ch * sizeof(int16_t));
            else memcpy(v->fifo + v->fifo_n * ch, v->fifo + last * ch, ch * sizeof(int16_t));
        v->tailed = 1;
    }
    int m = n;   /* output frames whose kernel lies inside the FIFO (all of them until the end) */
    while (m > 0 && (int)floor(v->pos + (m - 1) * step) + reach >= v->fifo_n) m--;
    float s[AUDIO_CHUNK * 2], g[2][2];
    if (m) resample_block(v->kind, v->fifo, ch, v->pos, step, s, m);
    for (int c = 0; c < 2; c++) for (int o = 0; o < 2; o++) g[c][o] = v->g[c][o] * v->vol;
    if (v->lp_a < 1.0f)
        for (int c = 0; c < ch; c++) {
            float y = v->lp_y[c], a = v->lp_a;
            for (int k = 0; k < m; k++) s[k * ch + c] = y += a * (s[k * ch + c] - y);
            v->lp_y[c] = (y + 1e-20f) - 1e-20f;
        }
    double e = 0;
    if (v->bin && ch == 1) e = steam_hrtf && v->sa ? mix_steam(v, s, acc, m) : mix_binaural(v, s, acc, m);
    else for (int k = 0; k < m; k++) {
        float l = 0, r = 0;
        for (int c = 0; c < ch; c++) {
            l += s[k * ch + c] * g[c][0];
            r += s[k * ch + c] * g[c][1];
        }
        acc[k * 2] += l;
        acc[k * 2 + 1] += r;
        e += (double)l * l + (double)r * r;
    }
    if (levels_on) lvl_add(v->tag, e);
    if (send && v->send > 0) {
        float sg = v->send / ch;
        for (int k = 0; k < m; k++)
            for (int c = 0; c < ch; c++) send[k] += s[k * ch + c] * sg;
    }
    if (m < n) { v->playing = 0; v->fifo_n = 0; return; }   /* ran past the tail: the sound ended */
    v->pos += n * step;
    int drop = (int)floor(v->pos) - hist;
    if (drop > v->fifo_n) drop = v->fifo_n;
    if (drop > 0) {
        memmove(v->fifo, v->fifo + drop * ch, (size_t)(v->fifo_n - drop) * ch * sizeof(int16_t));
        v->fifo_n -= drop;
        v->pos -= drop;
    }
}

static uint64_t ts_ns(const struct timespec *a, const struct timespec *b) {
    return (uint64_t)((b->tv_sec - a->tv_sec) * 1000000000ll + (b->tv_nsec - a->tv_nsec));
}

void audio_mix(int16_t *out, int n) {
    float acc[AUDIO_CHUNK * 2], send[AUDIO_CHUNK];
    reverb_ensure();
    int wet = reverb_on && reverb_active(&reverb);
    for (int done = 0; done < n;) {
        int m = n - done < AUDIO_CHUNK ? n - done : AUDIO_CHUNK;
        memset(acc, 0, sizeof acc);
        memset(send, 0, sizeof send);
        struct timespec t0, t1, t2;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        for (AudioVoice *v = voices; v; v = v->next)
            if (v->playing) {
                mix_voice(v, acc, wet ? send : NULL, m);
                mstat.voice_chunks++;
                if (!v->playing) v->end_frame = audio_frames_mixed() + (uint64_t)done + (uint64_t)m;   /* ran out in this chunk */
            }
        clock_gettime(CLOCK_MONOTONIC, &t1);
        if (wet && levels_on) {
            float dry[AUDIO_CHUNK * 2];
            memcpy(dry, acc, (size_t)m * 2 * sizeof(float));
            reverb_process(&reverb, send, acc, m);
            for (int i = 0; i < m * 2; i++) lvl_rev += (double)(acc[i] - dry[i]) * (acc[i] - dry[i]);
        } else if (wet) reverb_process(&reverb, send, acc, m);   /* the tail keeps ringing with no voice playing */
        clock_gettime(CLOCK_MONOTONIC, &t2);
        mstat.ns += ts_ns(&t0, &t2);
        mstat.reverb_ns += ts_ns(&t1, &t2);
        mstat.chunks++;
        /* Peak limiter: when the chunk would clip, the gain drops at once to fit it, and it
         * recovers towards unity over about half a second; the gain ramps across the chunk. */
        float peak = 0, g0 = limiter_gain;
        for (int i = 0; i < m * 2; i++) peak = fmaxf(peak, fabsf(acc[i]));
        float g1 = g0 + (1.0f - g0) * 0.01f;
        if (peak * g1 > LIMIT) g1 = LIMIT / peak;
        if (peak * g0 > LIMIT) g0 = g1;
        for (int i = 0; i < m * 2; i++) {
            float s = acc[i] * (g0 + (g1 - g0) * (float)(i / 2 + 1) / m);
            out[done * 2 + i] = (int16_t)(s > 32767.f ? 32767 : s < -32768.f ? -32768 : lrintf(s));
        }
        limiter_gain = g1;
        done += m;
        if (levels_on) {
            for (int i = 0; i < m * 2; i++) lvl_all += (double)acc[i] * acc[i];
            if (fminf(g0, g1) < lvl_lim) lvl_lim = fminf(g0, g1);
            if ((lvl_frames += (uint32_t)m) >= AUDIO_RATE) lvl_flush();
        }
    }
}

/* ---- Xbox ADPCM ---- */
static const int16_t ima_steps[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97,
    107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
    876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871,
    5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623,
    27086, 29794, 32767};
static const int8_t ima_index[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};

/* Layout (vgmstream src/coding/ima_decoder.c, decode_xbox_ima): per channel a 4-byte header
 * (s16 sample, u8 step index, u8 reserved) whose sample is output 0, then 32 data bytes per
 * channel in 4-byte words interleaved across channels, low nibble first; the 64th nibble is
 * not decoded (64 samples per block). */
void xadpcm_decode_block(const uint8_t *in, int channels, int16_t *out) {
    for (int c = 0; c < channels; c++) {
        const uint8_t *h = in + 4 * c;
        int hist = (int16_t)(h[0] | h[1] << 8), idx = h[2] > 88 ? 88 : h[2];
        out[c] = (int16_t)hist;
        for (int i = 1; i < XADPCM_BLOCK_SAMPLES; i++) {
            int j = i - 1;
            uint8_t byte = in[4 * channels + 4 * channels * (j / 8) + 4 * c + (j % 8) / 2];
            int nib = (byte >> ((j & 1) * 4)) & 0xF, step = ima_steps[idx], d = step >> 3;
            if (nib & 1) d += step >> 2;
            if (nib & 2) d += step >> 1;
            if (nib & 4) d += step;
            if (nib & 8) d = -d;
            hist += d;
            hist = hist > 32767 ? 32767 : hist < -32768 ? -32768 : hist;
            idx += ima_index[nib];
            idx = idx < 0 ? 0 : idx > 88 ? 88 : idx;
            out[i * channels + c] = (int16_t)hist;
        }
    }
}

/* ---- WAV ---- */
static void put32(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
int wav_write_header(void *file, int channels, uint32_t rate) {
    uint8_t h[44];
    memcpy(h, "RIFF\0\0\0\0WAVEfmt ", 16);
    put32(h + 16, 16);
    put32(h + 20, 1 | (uint32_t)channels << 16);      /* PCM, channels */
    put32(h + 24, rate);
    put32(h + 28, rate * channels * 2);
    put32(h + 32, (uint32_t)channels * 2 | 16u << 16);   /* block align, bits */
    memcpy(h + 36, "data\0\0\0\0", 8);
    return fwrite(h, 1, 44, file) == 44 ? 0 : -1;
}
void wav_finish(void *file, uint32_t data_bytes) {
    uint8_t b[4];
    long end = ftell(file);
    put32(b, data_bytes + 36);
    fseek(file, 4, SEEK_SET);
    fwrite(b, 1, 4, file);
    put32(b, data_bytes);
    fseek(file, 40, SEEK_SET);
    fwrite(b, 1, 4, file);
    fseek(file, end, SEEK_SET);
    fflush(file);
}

/* ---- backends ---- */
#define SDL_INIT_AUDIO 0x10u
#define AUDIO_S16LSB 0x8010
typedef struct {
    int freq;
    uint16_t format;
    uint8_t channels, silence;
    uint16_t samples, padding;
    uint32_t size;
    void *callback, *userdata;
} SDL_AudioSpec;
static struct {
    void *lib;
    uint32_t dev;
    int (*InitSubSystem)(uint32_t);
    void (*QuitSubSystem)(uint32_t);
    const char *(*GetError)(void);
    uint32_t (*OpenAudioDevice)(const char *, int, const SDL_AudioSpec *, SDL_AudioSpec *, int);
    void (*PauseAudioDevice)(uint32_t, int);
    int (*QueueAudio)(uint32_t, const void *, uint32_t);
    uint32_t (*GetQueuedAudioSize)(uint32_t);
    void (*CloseAudioDevice)(uint32_t);
    const char *(*GetCurrentAudioDriver)(void);
} sdl;

/* ---- output lead (audio.h) ---- */
static int lead_ms = AUDIO_LEAD_DEFAULT_MS;
static uint32_t lead_frames;           /* effective lead of the open device (0 = host-clocked queue) */
static uint32_t dev_period;            /* the device's period in frames */
static uint32_t out_queued;            /* frames queued on the device after the mixer's last write */
void audio_set_lead_ms(int ms) { lead_ms = ms < 0 ? 0 : ms > AUDIO_LEAD_MAX_MS ? AUDIO_LEAD_MAX_MS : ms; }
int audio_lead_ms(void) { return lead_ms; }
uint32_t audio_output_queued_frames(void) { return __atomic_load_n(&out_queued, __ATOMIC_RELAXED); }

uint32_t audio_lead_period(int ms) {
    uint32_t half = (uint32_t)(ms > 0 ? ms : 0) * (AUDIO_RATE / 1000) / 2, p = 1024;
    while (p > 256 && p > half) p >>= 1;
    return p;
}
uint32_t audio_lead_frames(int ms, uint32_t period) {
    if (ms <= 0) return 0;
    uint32_t f = (uint32_t)ms * (AUDIO_RATE / 1000);
    return f < 2 * period ? 2 * period : f;
}

#define LEAD_STALL_NS 250000000ull
void audio_lead_init(AudioLead *l, uint32_t lead_frames, uint32_t period) {
    memset(l, 0, sizeof *l);
    l->lead = lead_frames;
    uint64_t four = 4ull * period * 1000000000ull / AUDIO_RATE;
    l->stall_ns = four > LEAD_STALL_NS ? four : LEAD_STALL_NS;
}

AudioLeadPlan audio_lead_plan(AudioLead *l, uint32_t queued, uint64_t now_ns) {
    AudioLeadPlan p = {0, 0, 0};
    if (queued > l->sent) queued = (uint32_t)l->sent;
    uint64_t pos = l->sent - queued;   /* frames the device consumed */
    if (!l->started || pos != l->alive_pos) { l->alive_pos = pos; l->alive_ns = now_ns; l->host = 0; }
    p.underrun = l->started && queued == 0;
    if (queued < l->lead) {   /* prefill, top-up, refill after an underrun: up to the lead */
        p.chunks = (int)((l->lead - queued + AUDIO_CHUNK - 1) / AUDIO_CHUNK);
        p.send = 1;
        l->sent += (uint64_t)p.chunks * AUDIO_CHUNK;
    } else if (l->started && now_ns - l->alive_ns > l->stall_ns) {
        /* stalled device: the host clock from its last position, one lead ahead, at most 1 s per
         * call; measured against what was queued plus what this stall already mixed (frames mixed
         * host-only in earlier stalls never reached the device and do not count) */
        uint64_t due = l->alive_pos + (now_ns - l->alive_ns) * AUDIO_RATE / 1000000000ull + l->lead, have = l->sent + l->host;
        uint64_t n = due > have ? (due - have) / AUDIO_CHUNK : 0;
        p.chunks = (int)(n > AUDIO_RATE / AUDIO_CHUNK ? AUDIO_RATE / AUDIO_CHUNK : n);
        l->host += (uint64_t)p.chunks * AUDIO_CHUNK;
    }
    l->started = l->sent > 0;
    return p;
}

uint32_t audio_cursor_behind(uint32_t cursor, uint32_t bytes, uint32_t frame_bytes, uint32_t lag, uint64_t consumed, int looping) {
    uint32_t end = frame_bytes ? bytes / frame_bytes * frame_bytes : 0;
    if (!end) return 0;
    if (lag > consumed) lag = (uint32_t)consumed;
    uint64_t back = (uint64_t)lag * frame_bytes;
    if (!looping) return back >= cursor ? 0 : cursor - (uint32_t)back;
    back %= end;
    return (uint32_t)(((uint64_t)cursor % end + end - back) % end);
}

static int sdl_open(void) {
    sdl.lib = plat_dlopen(PLAT_LIB_SDL2);
    if (!sdl.lib) { printf("[audio] cannot load SDL2: %s\n", plat_dlerror()); return -1; }
#define SYM(f) if (!(*(void **)&sdl.f = plat_dlsym(sdl.lib, "SDL_" #f))) { printf("[audio] SDL_%s missing\n", #f); return -1; }
    SYM(InitSubSystem) SYM(QuitSubSystem) SYM(GetError) SYM(OpenAudioDevice) SYM(PauseAudioDevice) SYM(QueueAudio)
    SYM(GetQueuedAudioSize) SYM(CloseAudioDevice) SYM(GetCurrentAudioDriver)
#undef SYM
    if (sdl.InitSubSystem(SDL_INIT_AUDIO)) { printf("[audio] SDL audio init: %s\n", sdl.GetError()); return -1; }
    uint16_t period = lead_ms ? (uint16_t)audio_lead_period(lead_ms) : 1024;
    SDL_AudioSpec want = {AUDIO_RATE, AUDIO_S16LSB, 2, 0, period, 0, 0, NULL, NULL}, have;
    sdl.dev = sdl.OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (!sdl.dev) { printf("[audio] no audio device: %s\n", sdl.GetError()); sdl.QuitSubSystem(SDL_INIT_AUDIO); return -1; }
    printf("[audio] SDL2 device open (driver %s, 48000 Hz stereo)\n", sdl.GetCurrentAudioDriver());
    /* SDL may hand out a different period than requested: the lead stays at least two of them */
    dev_period = have.samples ? have.samples : period;
    lead_frames = audio_lead_frames(lead_ms, dev_period);
    if (lead_frames)
        printf("[audio] output lead %.1f ms (%u frames, device period %u frames)\n", lead_frames * 1000.0 / AUDIO_RATE,
               lead_frames, have.samples);
    else printf("[audio] output lead off (host-clocked queue)\n");
    /* Unpaused after the lead is known: the mixer's first loop prefills the queue. */
    sdl.PauseAudioDevice(sdl.dev, 0);
    return 0;
}

/* --audio-lead-ms 0 (the host-clocked queue): keeps the device queue between one and
 * MAX_QUEUE_MS: the mixer runs on the host clock, so a device clock that runs slow would
 * otherwise let the queue (and the latency) grow. With a lead the device paces the mixer and
 * nothing is dropped (mixer_main). */
#define MAX_QUEUE_MS 150
/* An empty device queue when the next chunk arrives (after the first one) means the device ran
 * out of samples: an underrun ([audio] lines, diaglog.h). */
static int sdl_started;
static void sdl_write(const int16_t *pcm, int frames) {
    if (!sdl.dev) return;
    uint32_t queued = sdl.GetQueuedAudioSize(sdl.dev);
    if (queued > (uint32_t)AUDIO_RATE * 4 * MAX_QUEUE_MS / 1000) return;
    if (!queued && sdl_started) dlog_audio_underrun();
    sdl_started = 1;
    sdl.QueueAudio(sdl.dev, pcm, (uint32_t)frames * 4);
}

/* ---- mixer thread ---- */
/* The streamed waves' read-ahead (audio_stream.h): reads off the audio lock and the underruns the
 * voices met (each one a call that output silence instead of waiting for the disk). */
static void stream_report(const char *prefix) {
    AStreamStats st;
    astream_stats(&st);
    if (!st.opened) return;
    printf("%s streams: %llu opened, %llu live, %llu reads (%.1f MB, slowest %.1f ms, %llu over 50 ms), "
           "%llu underruns (%llu frames)\n", prefix, (unsigned long long)st.opened, (unsigned long long)st.live,
           (unsigned long long)st.reads, st.bytes / 1048576.0, st.max_read_ms, (unsigned long long)st.slow_reads,
           (unsigned long long)st.underruns, (unsigned long long)st.underrun_frames);
}

static uint64_t now_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
}

/* One chunk into the dump and, when queue is set, onto the device (no checks: the lead path). */
static void mix_chunk(int16_t *pcm, int queue) {
    audio_lock();
    audio_mix(pcm, AUDIO_CHUNK);
    audio_unlock();
    __atomic_add_fetch(&mixed, AUDIO_CHUNK, __ATOMIC_SEQ_CST);
    if (queue) sdl.QueueAudio(sdl.dev, pcm, AUDIO_CHUNK * 4);
    if (dump && fwrite(pcm, 4, AUDIO_CHUNK, dump) == AUDIO_CHUNK) dump_bytes += AUDIO_CHUNK * 4;
}

static void *mixer_main(void *arg) {
    (void)arg;
    uint64_t t0 = now_ns(), last_patch = 0;
    int16_t pcm[AUDIO_CHUNK * 2];
    AudioLead lead;
    audio_lead_init(&lead, lead_frames, dev_period);
    while (running) {
        if (sdl.dev && lead_frames) {   /* the device queue paces the mix (audio.h) */
            uint32_t queued = sdl.GetQueuedAudioSize(sdl.dev) / 4;
            AudioLeadPlan p = audio_lead_plan(&lead, queued, now_ns());
            if (p.underrun) dlog_audio_underrun();
            for (int i = 0; i < p.chunks; i++) mix_chunk(pcm, p.send);
            __atomic_store_n(&out_queued, queued + (p.send ? (uint32_t)p.chunks * AUDIO_CHUNK : 0), __ATOMIC_RELAXED);
        } else {
            uint64_t due = (now_ns() - t0) * AUDIO_RATE / 1000000000ull;
            if (due > mixed + AUDIO_RATE) mixed = due - AUDIO_RATE;   /* after a long host stall keep at most 1 s */
            while (mixed + AUDIO_CHUNK <= due) {
                audio_lock();
                audio_mix(pcm, AUDIO_CHUNK);
                audio_unlock();
                __atomic_add_fetch(&mixed, AUDIO_CHUNK, __ATOMIC_SEQ_CST);
                sdl_write(pcm, AUDIO_CHUNK);
                if (dump && fwrite(pcm, 4, AUDIO_CHUNK, dump) == AUDIO_CHUNK) dump_bytes += AUDIO_CHUNK * 4;
            }
        }
        if (dump && mixed - last_patch >= AUDIO_RATE) { wav_finish(dump, dump_bytes); last_patch = mixed; }
        if (stats_on && mstat.chunks >= 5 * AUDIO_RATE / AUDIO_CHUNK) {
            audio_lock();
            double us = mstat.ns / 1e3, rus = mstat.reverb_ns / 1e3, ch = (double)mstat.chunks, vc = (double)mstat.voice_chunks;
            int wet = reverb_on && reverb_active(&reverb);
            memset(&mstat, 0, sizeof mstat);
            audio_unlock();
            double vus = us - rus;   /* voices only */
            /* A chunk is AUDIO_CHUNK frames = 5 ms of audio, so us per chunk / 50 = % of a core. */
            printf("[stats] audio mixer (%s): %.1f us per 5 ms chunk (%.2f%% of a core), %.1f voices playing, "
                   "%.2f us per voice per chunk (%.3f%% of a core per voice); reverb %s: %.1f us per chunk (%.2f%% of a core)\n",
                   resample_name(resampler), us / ch, us / ch / 50, vc / ch, vc ? vus / vc : 0, vc ? vus / vc / 50 : 0,
                   !reverb_on ? "off" : wet ? "on" : "idle", rus / ch, rus / ch / 50);
            stream_report("[stats] audio");
        }
        nanosleep(&(struct timespec){0, 2 * 1000 * 1000}, NULL);
    }
    return NULL;
}

const char *audio_open(const char *pref, const char *dump_path) {
    if (is_open) return sdl.dev ? "sdl" : "null";
    if (dump_path) {
        dump = fopen(dump_path, "wb");
        if (!dump || wav_write_header(dump, 2, AUDIO_RATE)) { perror(dump_path); if (dump) fclose(dump); dump = NULL; }
        else printf("[audio] dumping the mix to %s\n", dump_path);
    }
    const char *name = "null";
    if (pref && !strcmp(pref, "sdl")) {
        if (!sdl_open()) name = "sdl";
        else printf("[audio] falling back to the null backend (no sound output)\n");
    }
    running = 1;
    int err = pthread_create(&mixer, NULL, mixer_main, NULL);
    if (err) {
        running = 0;
        printf("[audio] cannot start the mixer thread: %s\n", strerror(err));
        plat_report_memory("mixer thread creation failed");
    }
    is_open = 1;
    atexit(audio_close);
    return name;
}

void audio_close(void) {
    if (!is_open) return;
    is_open = 0;
    if (running) { running = 0; pthread_join(mixer, NULL); }
    stream_report("[audio]");
    astream_shutdown();
    if (dump) {
        wav_finish(dump, dump_bytes);
        fclose(dump);
        dump = NULL;
        printf("[audio] dump: %u frames (%.1f s)\n", dump_bytes / 4, dump_bytes / 4.0 / AUDIO_RATE);
    }
    if (sdl.dev) { sdl.CloseAudioDevice(sdl.dev); sdl.dev = 0; }
}
