/* HLE audio boundary: host replacements for the XACT engine and DirectSound entry points that
 * title code (and BINK) calls in the statically linked XACTENG/DSOUND libraries.
 *
 * Boundary (derived from disassembly of this XBE): the title
 * only calls flat stdcall wrappers (IXACTEngine_X(pThis, ...), IDirectSoundBuffer_X(pThis, ...)),
 * never object vtables, so returned objects are opaque host allocations. Argument bytes come
 * from each wrapper's own "ret N". Names ending in '?' are inferred from the wrapper's
 * arguments and internal callees, not from symbols.
 *
 * Behavior: DirectSound buffers are mixer voices (src/audio.c) whose play cursor advances as the
 * mixer consumes them; XACT wave banks (in memory or streamed from the title's file handle) and
 * the sound bank are parsed (src/xact.c), cues play their waves as voices, and the title's
 * registered notifications are queued when cues are prepared or stop. 3D sound entries are
 * attenuated by distance along their 3D record's rolloff curve and panned from their sound
 * source's position relative to the listener (DirectSound 3D model). The title's parameter
 * controls ("V" volume, "F" fade) set through Prepare/PlayEx and SetParameterControl move each
 * cue's volume along the sound bank's curves. The I3DL2 listener drives the host reverb and 3D
 * cues send to it; 3D cues also get Doppler pitch and a rear low-pass. Category volumes (the
 * title's effects and music sliders) scale the cues of their category and SetCategoryParam
 * pauses/resumes them; voices keep the console's -6 dB headroom. The player's
 * dialogue/music/effects volumes add on top. Pitch curves ("P", the title's SndSetPitchMod)
 * scale the voices' rate; cones are not applied. */
#define _GNU_SOURCE
#include "hle_audio.h"
#include "diaglog.h"
#include "audio.h"
#include "xact.h"
#include "sndpack.h"
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <strings.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "platform.h"

#define S_OK 0u
#define E_FAIL 0x80004005u
#define E_INVALIDARG 0x80070057u
#define DSBPLAY_LOOPING 1u
#define DSBSTATUS_PLAYING 1u
#define DSBSTATUS_LOOPING 4u
#define DSBLOCK_FROMWRITECURSOR 1u
#define DSBLOCK_ENTIREBUFFER 2u

/* Stack frame built by hle_entry_common (hle_thunk.S). */
typedef struct {
    uint32_t edi, esi, ebp, esp, ebx, edx, ecx, eax;
    uint32_t stub_ret, index, ret_addr;
    uint32_t args[];
} HleFrame;

enum { OBJ_ENGINE = 1, OBJ_SOUNDBANK, OBJ_WAVEBANK, OBJ_SOURCE, OBJ_CUE, OBJ_EFFECTS, OBJ_DSOUND, OBJ_DSBUFFER };
enum { CUE_PREPARED = 1, CUE_PLAYING, CUE_STOPPED };

/* One parameter control of a cue: the value the title set, an XACT ramp (value + step * rate,
 * one step per XACTEngineDoWork up to steps) and the summed output of its volume curves. */
typedef struct CueCtl {
    XsbControl c;
    float value, rate;
    uint32_t step, steps;
    int ramping;
    int32_t volume;             /* hundredths of a dB (0 until the title sets the control) */
    int32_t pitch;              /* 1/4096 octave (0 until the title sets the control) */
} CueCtl;
#define CUE_MAX_CTL 4           /* this title's sounds have 2 ("V" and "P" or "F") */

/* Opaque object handed to the title. The first 64 bytes stay zero (a stray dereference reads
 * NULL instead of host state); bookkeeping follows. Objects are never freed: the title may
 * still hold them after a Release or a stop. */
typedef struct HleObj {
    uint8_t guest_view[64];
    uint32_t magic, type, refs;
    /* DirectSound buffer */
    AudioVoice *voice;
    uint8_t *data;              /* buffer storage (own allocation or title memory via SetBufferData) */
    uint32_t bytes, cursor, play_flags, playing, frame_bytes, rate;
    uint32_t freq;              /* SetFrequency (0 = the format's rate) */
    uint64_t consumed;          /* frames the mixer read since Play or a cursor change */
    int channels, bits;
    int32_t volume;             /* hundredths of a dB */
    int32_t headroom;           /* hundredths of a dB: creation flags (0x3ac844) or SetHeadroom */
    float mix[2][2];
    float send_mix;             /* I3DL2 mix bin level (linear; DirectSound buffers and XACT sources) */
    /* XACT wave bank / sound bank */
    XwbBank wb;
    int wb_ok;
    XsbBank sb;
    int sb_ok;
    /* XACT cue */
    struct HleObj *bank, *next;
    uint32_t index, source, state, ready_pending;
    int nvoices;
    int paused;                 /* SetCategoryParam pause: paused_voices holds the voices it stopped */
    uint32_t paused_voices;
    AudioVoice *vv[XSB_MAX_WAVES];
    WaveReader *rd[XSB_MAX_WAVES];
    int chans[XSB_MAX_WAVES];
    float gain;                 /* entry volume plus parameter controls (linear) */
    int32_t entry_volume;       /* hundredths of a dB */
    int category;               /* sound entry byte +0xa */
    int sclass;                 /* HLE_AUDIO_CLASS_*: which player volume applies */
    int nctl;
    CueCtl ctl[CUE_MAX_CTL];    /* the sound's parameter controls */
    int is3d;
    float min_dist, max_dist;
    int nrolloff;               /* the 3D record's rolloff curve (0 = inverse distance) */
    float rolloff[XSB_MAX_ROLLOFF];
    /* XACT sound source */
    float pos[3], vel[3];
    int has_pos, has_vel, vel_given;   /* vel_given: the title set a nonzero velocity */
    AudioVelocity est;                 /* velocity from the position deltas */
    float occl;                        /* --audio-occlusion: smoothed wall count (0..2) */
    double occl_t;
    int occl_have;
    float geo_g, geo_lp;               /* Steam Audio: smoothed geometry occlusion gain and one-pole */
    float geo_off[3];                  /* pathing: the eased offset of where it seems to come from (audio axes) */
    double geo_t;
    int geo_have;
    /* mod music channel (hle_audio_music_*): a cue the runtime started for a mod, at mod_level */
    int mod_owned;
    float mod_level;
} HleObj;
#define HLE_MAGIC 0x4F454C48u   /* "HLEO" */


#define G(p) ((void *)(uintptr_t)(p))
#define GA(p) ((uint32_t)(uintptr_t)(p))

static pthread_mutex_t hle_lock = PTHREAD_MUTEX_INITIALIZER;
int hle_audio_log_limit = 32;
int (*hle_audio_handle_fd)(uint32_t handle);

static void xlog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void xlog(const char *fmt, ...) {
    if (hle_audio_log_limit <= 0) return;
    va_list ap;
    va_start(ap, fmt);
    pthread_mutex_lock(&hle_lock);
    printf("[xact] ");
    vprintf(fmt, ap);
    printf("\n");
    pthread_mutex_unlock(&hle_lock);
    va_end(ap);
}

static HleObj *obj_new(uint32_t type) {
    HleObj *o = calloc(1, sizeof *o);
    if (!o) return NULL;
    o->magic = HLE_MAGIC;
    o->type = type;
    o->refs = 1;
    return o;
}
static HleObj *obj_get(uint32_t p, uint32_t type) {
    HleObj *o = G(p);
    return (o && o->magic == HLE_MAGIC && o->type == type) ? o : NULL;
}
/* Writes a new object to a guest out-pointer (if any) and returns the HRESULT. */
static uint32_t obj_out(uint32_t out, uint32_t type, HleObj **made) {
    if (made) *made = NULL;
    if (!out) return S_OK;   /* optional out-parameter (e.g. PlayEx without ppCue) */
    HleObj *o = obj_new(type);
    if (!o) return 0x8007000Eu;   /* E_OUTOFMEMORY */
    *(uint32_t *)G(out) = GA(o);
    if (made) *made = o;
    return S_OK;
}
static void zero_out(uint32_t p, size_t n) { if (p) memset(G(p), 0, n); }
static uint32_t rd32g(uint32_t p, int i) { return ((const uint32_t *)G(p))[i]; }

/* ---- XACT notifications ----
 * A notification description (title code and the XBE's matcher at 0x3cef58): u16 type, u16
 * flags, sound bank, cue index (-1 = any), cue (compared only with flag 4), then context.
 * GetNotification copies 10 dwords. Types the title uses: 1 with flag 4 (registered per cue
 * after PlayEx: the cue stopped) and 3 with flags 0x8002 (registered once per sound bank,
 * logged by the title as "StreamDataAvailable"; posted when a cue is prepared). */
#define MAX_REG 256
#define MAX_QUEUE 256
typedef struct { uint32_t d[6]; } NotifyDesc;
static NotifyDesc regs[MAX_REG], queue[MAX_QUEUE];
static int nregs, nqueue;
static HleObj *cues;            /* prepared and playing cues */
static HleObj *wavebanks[512];
static int nwavebanks;
static uint32_t xact_rng = 1;
/* Listener (IXACTEngine_SetListenerPosition/Orientation): DirectSound's default pose. */
static float lis_pos[3], lis_front[3] = {0, 0, 1}, lis_top[3] = {0, 1, 0}, lis_vel[3];
static int lis_has_vel, lis_vel_given;
static AudioVelocity lis_est;

static int desc_match(const uint32_t *desc, const uint32_t *rec) {
    uint16_t dt = desc[0] & 0xFFFF, rt = rec[0] & 0xFFFF;
    if (dt != rt && dt != 0xFFFF) return 0;
    if ((desc[0] >> 16 & 7) != (rec[0] >> 16 & 0xFFF7)) return 0;
    if (desc[1] != rec[1]) return 0;
    if (desc[0] >> 16 & 4) return desc[3] == rec[3];
    return desc[2] == rec[2] || desc[2] == 0xFFFFFFFFu;
}

/* Queues a notification of the given type for every registration that matches the cue. */
static void notify(uint32_t type, HleObj *cue) {
    for (int i = 0; i < nregs; i++) {
        uint32_t *r = regs[i].d;
        if ((r[0] & 0xFFFF) != type || r[1] != GA(cue->bank)) continue;
        if (r[2] != 0xFFFFFFFFu && r[2] != cue->index) continue;
        if ((r[0] >> 16 & 4) && r[3] != GA(cue)) continue;
        if (nqueue == MAX_QUEUE) { memmove(queue, queue + 1, sizeof queue - sizeof *queue); nqueue--; }
        NotifyDesc *q = &queue[nqueue++];
        *q = regs[i];
        q->d[0] = type | (r[0] >> 16 & 7) << 16;
        q->d[2] = cue->index;
        q->d[3] = GA(cue);
        xlog("notify type %u cue %x (index %x)", type, GA(cue), cue->index);
        if (!(r[0] >> 16 & 0x8000)) { regs[i] = regs[--nregs]; i--; }   /* one-shot registration */
    }
}

/* Mix bin 10 (DSMIXBIN_I3DL2): the send to the I3DL2 reverb. The title's sources list it at 0 mB
 * with the XTLK, center and LFE bins (logged in a level 1 run). */
#define MIXBIN_I3DL2 10u
static float room_rolloff;      /* the listener's flRoomRolloffFactor */

/* ---- XACT cues ---- */
static HleObj *find_wavebank(const char *name) {
    for (int i = 0; i < nwavebanks; i++)
        if (wavebanks[i]->wb_ok && !strcasecmp(wavebanks[i]->wb.name, name)) return wavebanks[i];
    return NULL;
}

static void cue_release_voices(HleObj *c) {
    for (int i = 0; i < c->nvoices; i++) {
        voice_free(c->vv[i]);
        free(c->rd[i]);
        c->vv[i] = NULL;
        c->rd[i] = NULL;
    }
    c->nvoices = 0;
}

static void cue_unlink(HleObj *c) {
    for (HleObj **p = &cues; *p; p = &(*p)->next)
        if (*p == c) { *p = c->next; break; }
    c->next = NULL;
}

static void cue_stop(HleObj *c) {
    if (c->state != CUE_PREPARED && c->state != CUE_PLAYING) return;
    audio_lock();
    cue_release_voices(c);
    c->state = CUE_STOPPED;
    cue_unlink(c);
    notify(1, c);
    audio_unlock();
}

/* 3D sounds: distance attenuation and stereo pan from the cue's sound source and the listener
 * (DirectSound 3D model, src/audio.c). A 3D cue without a positioned source is heard at the
 * listener. 2D cues keep the entry volume set when they were built. */
static float sfx3d_gain = 1.0f;   /* --sfx-3d-volume */

int hle_audio_parse_db(const char *s, float *db) {
    char *end;
    double v = strtod(s, &end);
    if (end == s || *end || !(v >= HLE_AUDIO_SFX3D_MIN_DB && v <= HLE_AUDIO_SFX3D_MAX_DB)) return -1;
    *db = (float)v;
    return 0;
}

void hle_audio_set_sfx_3d_volume(float db) { sfx3d_gain = powf(10.0f, db / 20.0f); }
float hle_audio_sfx_3d_gain(void) { return sfx3d_gain; }

/* Player volumes per sound class (--dialogue-volume, --music-volume, --sfx-volume; linear). */
static float class_gain[HLE_AUDIO_NCLASSES] = {1.0f, 1.0f, 1.0f};
void hle_audio_set_class_volume(int cls, float db) {
    if (cls >= 0 && cls < HLE_AUDIO_NCLASSES) class_gain[cls] = powf(10.0f, db / 20.0f);
}
/* Dialogue cues. This title gives dialogue no category of its own (speech and effects are both
 * category 0), but its sound bank sorts the cues by name, so the spoken lines are two blocks of
 * cue indices (from the name table in warriors.glr, see sndpack.h): "vags/character/voices/..."
 * (the crew's, enemies' and passers-by's lines and barks) at 0x537-0x4d62 and "vags/speeches/..."
 * (the story lines of the missions and the in-engine cutscenes) at 0x519c-0x5952. Only for the
 * USA disc's bank (23523 cues, header word +6 = 0x62d8): another bank classifies no dialogue. */
#define DLG_BANK_CUES 23523
#define DLG_BANK_CRC 0x62d8
static int dialogue_bank(const XsbBank *sb) {
    return sb->cues == DLG_BANK_CUES && sb->len > 8 && (sb->d[6] | sb->d[7] << 8) == DLG_BANK_CRC;
}
int hle_audio_cue_class(const XsbBank *sb, uint32_t index, int category) {
    if (category == 1) return HLE_AUDIO_CLASS_MUSIC;
    if (sb && dialogue_bank(sb) && ((index >= 0x537 && index <= 0x4d62) || (index >= 0x519c && index <= 0x5952)))
        return HLE_AUDIO_CLASS_DIALOGUE;
    return HLE_AUDIO_CLASS_SFX;
}

static int doppler_on = 1, rear_cue_on = 1;
double (*hle_audio_clock)(void);
void hle_audio_set_doppler(int on) { doppler_on = on != 0; }
void hle_audio_set_rear_cue(int on) { rear_cue_on = on != 0; }
static double hle_now(void) { return hle_audio_clock ? hle_audio_clock() : audio_frames_mixed() / (double)AUDIO_RATE; }
#define VEL_MAX_SPEED 100.0f   /* units/s: a faster position step is a teleport (velocity restarts at 0) */

/* The reverb send of a 3D cue (I3DL2): the cue's level times the source's I3DL2 mix bin, with
 * the listener's room rolloff as its distance law (0, the title's value: no distance
 * attenuation, so far sources sound more reverberant than near ones). 2D cues do not send. */
static int rolloff_curves = 1;   /* --no-rolloff-curves */
void hle_audio_set_rolloff_curves(int on) { rolloff_curves = on != 0; }
/* A 3D cue's distance gain: its record's rolloff curve as the Xbox applies it, or the inverse
 * distance law (rolloff 1) without one or with --no-rolloff-curves. */
static float cue_distance_gain(const HleObj *c, float d) {
    return audio_ds3d_curve_gain(d, c->min_dist, c->max_dist, c->rolloff, rolloff_curves ? c->nrolloff : 0, 1.0f);
}

/* 3D audio: binaural render, air absorption, occlusion. */
static int hrtf_on, air_on = 1, occl_on = 1;
static int (*occluder)(const float lis[3], const float src[3]);
static uint32_t dowork_n, log3d_n;   /* --audio-log [3d] samples */
void hle_audio_set_hrtf(int on) { hrtf_on = on != 0; }
void hle_audio_set_air(int on) { air_on = on != 0; }
void hle_audio_set_occlusion(int on) { occl_on = on != 0; }
void hle_audio_set_occluder(int (*walls)(const float lis[3], const float src[3])) { occluder = walls; }
/* Steam Audio: the level's geometry (src/acoustics.c) before the wall map. */
static int (*geo_occluder)(uint32_t key, const float lis[3], const float src[3], float *gain, float *lp, float pos[3]);
void (*hle_audio_listener_hook)(const float pos[3], const float front[3], const float top[3]);
void (*hle_audio_cue_hook)(uint32_t index, const float pos[3]);
void hle_audio_set_geo_occluder(int (*q)(uint32_t key, const float lis[3], const float src[3], float *gain, float *lp, float pos[3])) { geo_occluder = q; }
/* The geometry's gain and one-pole for source key at src now, and where it seems to come from (*pos),
 * eased like the wall count (the apparent position as its offset from the source). 0, or -1 when the
 * geometry has no result (the wall map then). */
static int source_geo(HleObj *src, uint32_t key, float *gain, float *lp, float pos[3]) {
    float g, a, at[3];
    memcpy(at, src->pos, sizeof at);
    if (!geo_occluder || geo_occluder(key, lis_pos, src->pos, &g, &a, at)) { src->geo_have = 0; return -1; }
    const float off[3] = {at[0] - src->pos[0], at[1] - src->pos[1], at[2] - src->pos[2]};
    const double now = hle_now(), dt = now - src->geo_t;
    if (!src->geo_have || dt < 0 || dt > 1.0) src->geo_g = g, src->geo_lp = a, memcpy(src->geo_off, off, sizeof off);
    else {
        const float k = (float)(1.0 - exp(-dt / HLE_AUDIO_OCCLUSION_TAU));
        src->geo_g += (g - src->geo_g) * k;
        src->geo_lp += (a - src->geo_lp) * k;
        for (int i = 0; i < 3; i++) src->geo_off[i] += (off[i] - src->geo_off[i]) * k;
    }
    for (int i = 0; i < 3; i++) pos[i] = src->pos[i] + src->geo_off[i];
    src->geo_t = now;
    src->geo_have = 1;
    *gain = src->geo_g;
    *lp = src->geo_lp;
    return 0;
}
/* The source's smoothed wall count towards the walls between it and the listener now. */
static float source_occlusion(HleObj *src) {
    int n = occluder(lis_pos, src->pos);
    float target = n > 2 ? 2.0f : (float)n;
    double now = hle_now(), dt = now - src->occl_t;
    if (!src->occl_have || dt < 0 || dt > 1.0) src->occl = target;   /* first query, or a long gap: at once */
    else src->occl += (target - src->occl) * (float)(1.0 - exp(-dt / HLE_AUDIO_OCCLUSION_TAU));
    src->occl_t = now;
    src->occl_have = 1;
    return src->occl;
}

static float cue_pitch_ratio(const HleObj *c);

static void cue_apply_3d(HleObj *c) {
    if (!c->is3d) return;
    HleObj *src = obj_get(c->source, OBJ_SOURCE);
    float g = c->gain * (c->sclass == HLE_AUDIO_CLASS_SFX ? sfx3d_gain : 1.0f), lr[2] = {0.70710678f, 0.70710678f};   /* centered: constant power */
    float send = g * (src ? src->send_mix : 1.0f), ratio = 1.0f, lp = 1.0f, pitch = cue_pitch_ratio(c);
    AudioBinaural bin;
    int binaural = 0;
    if (src && src->has_pos) {
        float dx = src->pos[0] - lis_pos[0], dy = src->pos[1] - lis_pos[1], dz = src->pos[2] - lis_pos[2];
        float d = sqrtf(dx * dx + dy * dy + dz * dz), at[3];   /* at: where it seems to come from (pathing) */
        memcpy(at, src->pos, sizeof at);
        g *= cue_distance_gain(c, d);
        send *= audio_ds3d_distance_gain(d, c->min_dist, c->max_dist, room_rolloff);
        /* Doppler: the title's velocities when it sets any, else the estimates from positions */
        if (doppler_on)
            ratio = audio_doppler_ratio(lis_pos, lis_vel_given ? lis_vel : lis_est.vel, src->pos, src->vel_given ? src->vel : src->est.vel,
                                        HLE_AUDIO_SPEED_OF_SOUND, HLE_AUDIO_DOPPLER_MAX);
        /* the measured HRTF carries the front/back cue itself */
        if (rear_cue_on && !(hrtf_on && audio_steam_hrtf())) lp = audio_rear_lowpass(lis_pos, lis_front, src->pos, c->min_dist);
        if (air_on) lp = audio_lowpass_min(lp, audio_air_lowpass(d, c->min_dist));
        if (occl_on && (geo_occluder || occluder) && g > 0) {
            float og = 1, olp = 1;
            if (!geo_occluder || source_geo(src, c->source, &og, &olp, at)) {
                if (occluder) audio_occlusion(source_occlusion(src), &og, &olp);
            }
            g *= og;
            lp = audio_lowpass_min(lp, olp);
        }
        audio_ds3d_pan(lis_pos, lis_front, lis_top, at, c->min_dist, lr);
        if (hrtf_on) {
            audio_binaural(lis_pos, lis_front, lis_top, at, c->min_dist, &bin);
            binaural = 1;
        }
    }
    if (hle_audio_log_limit > 0 && src && src->has_pos && dowork_n % 120 == 0 && log3d_n < 4000) {   /* --audio-log: a sample per 2 s */
        float d[3] = {src->pos[0] - lis_pos[0], src->pos[1] - lis_pos[1], src->pos[2] - lis_pos[2]}, r[3] = {
                  lis_top[1] * lis_front[2] - lis_top[2] * lis_front[1], lis_top[2] * lis_front[0] - lis_top[0] * lis_front[2],
                  lis_top[0] * lis_front[1] - lis_top[1] * lis_front[0]};
        log3d_n++;
        printf("[3d] cue %x: right %.1f up %.1f front %.1f (dist %.1f) gain %.4f L %.3f R %.3f lp %.3f walls %.2f%s", c->index,
               d[0] * r[0] + d[1] * r[1] + d[2] * r[2], d[0] * lis_top[0] + d[1] * lis_top[1] + d[2] * lis_top[2],
               d[0] * lis_front[0] + d[1] * lis_front[1] + d[2] * lis_front[2], sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]), g, lr[0], lr[1], lp,
               src->geo_have ? -src->geo_g : src->occl_have ? src->occl : 0.0f, binaural ? "" : "\n");
        if (binaural && audio_steam_hrtf()) printf(" steam-audio hrtf dir %.2f %.2f %.2f blend %.2f\n", bin.dir[0], bin.dir[1], bin.dir[2], bin.blend);
        else if (binaural) printf(" binaural gains %.3f %.3f delays %.1f %.1f shadow %.3f %.3f elev %.2f\n", bin.gain[0], bin.gain[1], bin.delay[0], bin.delay[1],
                                  bin.shadow[0], bin.shadow[1], bin.elev);
    }
    for (int i = 0; i < c->nvoices; i++) {
        if (c->chans[i] == 1) voice_set_gains(c->vv[i], (const float[2][2]){{lr[0], lr[1]}, {0, 0}});
        if (c->chans[i] == 1 && (binaural || hrtf_on)) voice_set_binaural(c->vv[i], binaural ? &bin : NULL);
        voice_set_volume(c->vv[i], g);   /* stereo waves: distance only (DS3D voices are mono) */
        voice_set_send(c->vv[i], send);
        voice_set_pitch(c->vv[i], ratio * pitch);
        voice_set_lowpass(c->vv[i], lp);
    }
}


/* ---- XACT parameter controls ---- */
static int xact_controls = 1;   /* --no-xact-controls */
static uint32_t ctl_sets, ctl_unmatched, ctl_global;
void hle_audio_set_xact_controls(int on) { xact_controls = on != 0; }
int hle_audio_xact_controls(void) { return xact_controls; }

/* The rate ratio of the cue's pitch controls. XACT adds the track's pitch-curve outputs to the
 * voice pitch and clamps the sum to [-32767, 8191] before the voice's SetPitch, in 1/4096 octave
 * (0x3d792d). The title sends "P" = its global pitch modifier (SndSetPitchMod, 0x2823b0 ->
 * 0x28cd0) times the sound's own factors, clamped to [0, 1], to its positioned sounds (0x6f638):
 * 0.65 while high on Flash gives -2787, x0.62. */
static float cue_pitch_ratio(const HleObj *c) {
    if (!xact_controls) return 1.0f;
    int32_t p = 0;
    for (int i = 0; i < c->nctl; i++) p += c->ctl[i].pitch;
    if (!p) return 1.0f;
    p = p > 8191 ? 8191 : p < -32767 ? -32767 : p;
    return exp2f(p / 4096.0f);
}

/* Category volumes (IXACTEngine_SetCategoryVolume, hundredths of a dB; 0xff = global). */
static int32_t cat_vol[256];

/* Entry volume plus the controls' volume curves and the category volumes (0x3d77b7,
 * xact_cue_level). The wave voice plays at that level
 * less its Xbox headroom (600 mB: XACT creates it with flags 0x400000, and no sound entry of this
 * title has the 0xb & 2 flag that sets 0, 0x3d9ce0); the reverb send follows the voice level. */
/* Mod music channel: the game cues muted while a mod's music plays (a bitmap over cue indices)
 * and their level, the main sound bank and the source the game last played a muted cue on. */
#define MUSIC_MUTE_CUES 65536
static uint8_t music_muted[MUSIC_MUTE_CUES / 8];
static float music_game_level = 1.0f;
static HleObj *music_bank;
static uint32_t music_radio_source;
static int music_is_muted(uint32_t index) { return index < MUSIC_MUTE_CUES && (music_muted[index >> 3] >> (index & 7) & 1); }

static void cue_update_gain(HleObj *c) {
    int32_t v = c->entry_volume;
    if (xact_controls)
        for (int i = 0; i < c->nctl; i++) v += c->ctl[i].volume;
    v = xact_cue_level(v, c->category, cat_vol);
    c->gain = audio_db100_to_gain(v - (audio_xbox_headroom() ? AUDIO_XBOX_HEADROOM : 0)) * class_gain[c->sclass];
    if (c->mod_owned) c->gain *= c->mod_level;
    else if (music_game_level < 1.0f && music_is_muted(c->index)) c->gain *= music_game_level;
}

/* The control's volume and pitch at its current ramp step (0x3cfd20, 0x3d8970): the outputs of
 * its curves add up per target. Every curve in this title's bank is on track 0 and every sound
 * has one track, so both apply to all of the cue's voices. */
static void ctl_eval(HleObj *c, CueCtl *k) {
    float v = (float)k->step * k->rate + k->value;
    int32_t vol = 0, pitch = 0;
    XsbCurve cv;
    for (int i = 0; i < k->c.ncurves; i++) {
        if (xsb_curve(&c->bank->sb, &k->c, i, &cv)) continue;
        if (cv.target == XSB_TARGET_VOLUME) vol += xsb_curve_eval(&cv, v);
        else if (cv.target == XSB_TARGET_PITCH) pitch += xsb_curve_eval(&cv, v);
    }
    k->volume = vol;
    k->pitch = pitch;
}

static void cue_refresh(HleObj *c) {
    cue_update_gain(c);
    if (c->is3d) cue_apply_3d(c);
    else
        for (int i = 0; i < c->nvoices; i++) {
            voice_set_volume(c->vv[i], c->gain);
            voice_set_pitch(c->vv[i], cue_pitch_ratio(c));
        }
}

/* Sets a control by name (the first of the sound's controls with that name, as 0x3d9224 matches);
 * names the sound does not have are ignored. Applied at once, also when the title asks for the
 * next DoWork (flags bit 0 clear): at most one title frame earlier than the console. */
static void cue_set_control(HleObj *c, const char *name, float value, float rate, uint32_t steps) {
    for (int i = 0; i < c->nctl; i++) {
        CueCtl *k = &c->ctl[i];
        if (strncmp(k->c.name, name, 16)) continue;
        k->value = value;
        k->rate = rate;
        k->steps = steps;
        k->step = 0;
        ctl_eval(c, k);
        k->step = 1;
        k->ramping = steps > 0;
        cue_refresh(c);
        ctl_sets++;
        xlog("cue %x index %x: control %s = %.4f -> %d (cue volume %.1f dB, pitch x%.3f)", GA(c), c->index, k->c.name, value, k->volume,
             20.0 * log10(c->gain > 1e-5f ? c->gain : 1e-5f), cue_pitch_ratio(c));
        return;
    }
    ctl_unmatched++;
}

/* XACT ramps: one step per XACTEngineDoWork (0x3d00b2), steps 1..steps after the first apply. */
static void cue_ramp(HleObj *c) {
    int changed = 0;
    for (int i = 0; i < c->nctl; i++) {
        CueCtl *k = &c->ctl[i];
        if (!k->ramping) continue;
        ctl_eval(c, k);
        if (++k->step > k->steps) k->ramping = 0;
        changed = 1;
    }
    if (changed) cue_refresh(c);
}

/* Control descriptions {count, entries} (Prepare/PlayEx desc+0xc, SetParameterControl): 0x18-byte
 * entries {u16 type, u16 flags, u16, u16 steps, f32 rate, f32 value, u32 cue, name pointer}
 * (0x6dea0, 0x3cfe65). Type 1 sets a control of one cue: the cue being prepared or played, else
 * the entry's cue handle. Type 0 ("MasterVolume", a category volume) is reported and skipped:
 * this title never sends it. A name pointer with a zero high word is a numeric id (unused). */
static void apply_controls(uint32_t pdesc, HleObj *cue) {
    if (!pdesc || !xact_controls) return;
    uint32_t n = rd32g(pdesc, 0), ents = rd32g(pdesc, 1);
    if (!ents || n > 64) return;
    audio_lock();
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t *e = G(ents + i * 0x18);
        uint16_t type, steps;
        float rate, value;
        uint32_t handle, np;
        memcpy(&type, e, 2);
        memcpy(&steps, e + 6, 2);
        memcpy(&rate, e + 8, 4);
        memcpy(&value, e + 12, 4);
        memcpy(&handle, e + 16, 4);
        memcpy(&np, e + 20, 4);
        char name[17] = {0};
        if (np >> 16)
            for (int j = 0; j < 16 && ((const char *)G(np))[j]; j++) name[j] = ((const char *)G(np))[j];
        if (!(type & 1)) {
            if (!ctl_global++) printf("[audio] XACT global parameter control '%s' (type %u) not applied\n", name, type);
            continue;
        }
        HleObj *c = cue ? cue : obj_get(handle, OBJ_CUE);
        if (!name[0] || !c || c->state == CUE_STOPPED) { ctl_unmatched++; continue; }
        cue_set_control(c, name, value, rate, steps);
    }
    audio_unlock();
}

/* True while a cue whose voices all ran out is inside the XACT stop latency
 * (HLE_AUDIO_XACT_STOP_LATENCY_MS after the last voice's end frame): it still counts as playing. */
static int cue_in_stop_latency(const HleObj *c) {
    uint64_t end = 0;
    for (int i = 0; i < c->nvoices; i++)
        if (voice_end_frame(c->vv[i]) > end) end = voice_end_frame(c->vv[i]);
    return end && audio_frames_mixed() < end + (uint64_t)HLE_AUDIO_XACT_STOP_LATENCY_MS * AUDIO_RATE / 1000;
}

/* Stops cues whose voices all reached their end once the stop latency after it passed (a cue
 * without playable waves at once); with work=1 (XACTEngineDoWork) also posts the "data
 * available" notification of newly prepared cues (asynchronous on the Xbox, so never inside
 * Prepare itself). */
static void xact_reap(int work) {
    audio_lock();
    for (HleObj *c = cues, *n; c; c = n) {
        n = c->next;
        if (work && c->ready_pending) { c->ready_pending = 0; notify(3, c); }
        if (work) cue_ramp(c);
        if (c->state != CUE_PLAYING || c->paused) continue;
        if (work) cue_apply_3d(c);   /* once per title frame: listener and sources move */
        int live = 0;
        for (int i = 0; i < c->nvoices; i++) live |= voice_playing(c->vv[i]);
        if (!live && !cue_in_stop_latency(c)) cue_stop(c);
    }
    audio_unlock();
}

/* Cue indices whose sound-pack override was already reported (first play only). */
static uint32_t sound_pack_logged_cues[256];
static int sound_pack_logged;
static int sound_pack_seen(uint32_t index) {
    for (int i = 0; i < sound_pack_logged; i++)
        if (sound_pack_logged_cues[i] == index) return 1;
    sound_pack_logged_cues[sound_pack_logged++] = index;
    return 0;
}

/* ---- I3DL2 and 3D parameter log ----
 * What the title passes to the reverb and 3D calls, printed as "[i3dl2]" lines whenever a value
 * changes (capped), so a headless run records the rooms and per-sound settings it uses. Times are
 * the mixed audio clock in seconds. */
#define I3DL2_LOG_MAX 64
static int i3dl2_lines;
static uint32_t vel_calls[2], vel_nonzero[2];   /* [0] listener, [1] sources */
static float vel_max[2];
static uint32_t srcmix_calls, orient_calls;
static void ilog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void ilog(const char *fmt, ...) {
    if (i3dl2_lines >= I3DL2_LOG_MAX) return;
    va_list ap;
    va_start(ap, fmt);
    pthread_mutex_lock(&hle_lock);
    printf("[i3dl2] t=%.2f ", audio_frames_mixed() / (double)AUDIO_RATE);
    vprintf(fmt, ap);
    printf("%s\n", ++i3dl2_lines == I3DL2_LOG_MAX ? " (further [i3dl2] lines not logged)" : "");
    pthread_mutex_unlock(&hle_lock);
    va_end(ap);
}

/* Each distinct 3D record once: u16 cone angles, s16 cone outside volume, min/max distance and
 * the floats/words after them (raw hex, as the record's tail is not decoded). */
static void log_3d_record(const XsbSound *s) {
    static uint32_t seen[64];
    static int nseen;
    for (int i = 0; i < nseen; i++)
        if (seen[i] == (uint32_t)s->rec3d_index) return;
    if (nseen < 64) seen[nseen++] = (uint32_t)s->rec3d_index;
    else return;
    char hex[0x28 * 3 + 1];
    for (int i = 0; i < 0x28; i += 4)
        snprintf(hex + i / 4 * 9, 10, "%08x ", (unsigned)(s->rec3d[i] | s->rec3d[i + 1] << 8 | s->rec3d[i + 2] << 16 |
                                                        (uint32_t)s->rec3d[i + 3] << 24));
    ilog("3d record %d (entry %d): min %.2f max %.2f raw %s", s->rec3d_index, s->entry, s->min_dist, s->max_dist, hex);
}

/* Builds the voices of a cue (stopped). Unknown cues and missing wave banks give a silent cue
 * that ends at once, so the title still sees it play and stop. */
static void cue_build(HleObj *c) {
    HleObj *sbo = c->bank;
    XsbSound s;
    if (!sbo || !sbo->sb_ok || xsb_cue_sound(&sbo->sb, c->index, &xact_rng, &s)) {
        xlog("cue %x: index %x not in the sound bank", GA(c), c->index);
        return;
    }
    c->entry_volume = s.volume;
    c->category = s.category;
    c->sclass = hle_audio_cue_class(&sbo->sb, c->index, s.category);
    int first;
    c->nctl = xsb_sound_controls(&sbo->sb, s.entry, &first);
    if (c->nctl > CUE_MAX_CTL) c->nctl = CUE_MAX_CTL;
    for (int i = 0; i < c->nctl; i++) xsb_control(&sbo->sb, first + i, &c->ctl[i].c);
    cue_update_gain(c);
    c->is3d = s.is3d;
    if (s.is3d) log_3d_record(&s);
    c->min_dist = s.min_dist;
    c->max_dist = s.max_dist;
    c->nrolloff = s.nrolloff;
    memcpy(c->rolloff, s.rolloff, sizeof c->rolloff);
    for (int i = 0; i < s.nwaves; i++) {
        char name[17];
        xsb_bank_name(&sbo->sb, s.w[i].bank, name);
        const XwbBank *wb;
        const char *pack_file;
        const XwbEntry *e = sndpack_find(name, s.w[i].wave, &wb, &pack_file);   /* NULL without --sound-pack */
        if (e) {
            if (sound_pack_logged < 256 && !sound_pack_seen(c->index))
                printf("[audio] sound pack: cue index %x (%s/%d) plays %s\n", c->index, name, s.w[i].wave, pack_file);
        } else {
            HleObj *wbo = find_wavebank(name);
            if (!wbo || s.w[i].wave >= wbo->wb.count) {
                xlog("cue index %x: wave %d of bank %s not available", c->index, s.w[i].wave, name);
                continue;
            }
            wb = &wbo->wb;
            e = &wbo->wb.entries[s.w[i].wave];
        }
        WaveReader *r = malloc(sizeof *r);
        if (!r || e->codec < 0 || e->codec > XWB_XADPCM) { free(r); continue; }
        wave_reader_init(r, wb, e, s.w[i].loops);
        AudioVoice *v = voice_new(e->channels, e->rate, wave_reader_fill, r);
        if (!v) { free(r); continue; }
        voice_set_volume(v, c->gain);
        voice_set_tag(v, (int32_t)c->index);
        c->chans[c->nvoices] = e->channels;
        c->vv[c->nvoices] = v;
        c->rd[c->nvoices++] = r;
        xlog("cue index %x: entry %d wave %s/%d %s %dch %u Hz %u bytes loops %d vol %d%s", c->index, s.entry, name,
             s.w[i].wave, e->codec == XWB_XADPCM ? "adpcm" : "pcm", e->channels, e->rate, e->length, s.w[i].loops, s.volume,
             s.is3d ? " 3D" : "");
    }
}

static HleObj *cue_new(HleObj *bank, uint32_t index, uint32_t source) {
    HleObj *c = obj_new(OBJ_CUE);
    if (!c) return NULL;
    c->bank = bank;
    c->index = index;
    c->source = source;
    c->state = CUE_PREPARED;
    audio_lock();
    cue_build(c);
    c->next = cues;
    cues = c;
    audio_unlock();
    return c;
}

static void cue_play(HleObj *c) {
    audio_lock();
    if (!c->mod_owned && c->source && music_is_muted(c->index)) music_radio_source = c->source;
    c->state = CUE_PLAYING;
    c->paused = 0;              /* playing a cue paused while prepared starts it */
    c->paused_voices = 0;
    cue_apply_3d(c);
    if (c->is3d && hle_audio_cue_hook) {   /* --broken-glass: where a bottle breaks */
        const HleObj *src = obj_get(c->source, OBJ_SOURCE);
        if (src && src->has_pos) hle_audio_cue_hook(c->index, src->pos);
    }
    if (c->is3d && hle_audio_log_limit > 0) {
        HleObj *src = obj_get(c->source, OBJ_SOURCE);
        float d = -1;
        if (src && src->has_pos) {
            float dx = src->pos[0] - lis_pos[0], dy = src->pos[1] - lis_pos[1], dz = src->pos[2] - lis_pos[2];
            d = sqrtf(dx * dx + dy * dy + dz * dz);
        }
        xlog("play cue %x index %x 3D: source %x %s distance %.2f (min %.1f max %.1f) gain %.1f dB", GA(c), c->index, c->source,
             !src ? "none" : src->has_pos ? "positioned" : "unpositioned", d, c->min_dist, c->max_dist,
             20.0 * log10(c->gain > 1e-5f ? c->gain : 1e-5f) +
                 (d > 0 ? 20.0 * log10(fmaxf(cue_distance_gain(c, d), 1e-5f)) : 0.0));
    } else if (hle_audio_log_limit > 0)
        xlog("play cue %x index %x 2D: gain %.1f dB", GA(c), c->index, 20.0 * log10(c->gain > 1e-5f ? c->gain : 1e-5f));
    for (int i = 0; i < c->nvoices; i++) voice_play(c->vv[i], 1);
    audio_unlock();
}

/* ---- XACT entry points ---- */
/* (eng, category, volume): the title's sliders set category 0 (effects) and 1 (music) to -6400
 * at their minimum and 0 otherwise. Clamped to [-10000, 0]; prepared and playing cues of the
 * category (every cue for the global category 0xff) take the new level at once, as 0x3cf388
 * updates them. */
static uint32_t xact_set_category_volume(const uint32_t *a) {
    uint32_t cat = a[1] & 0xFFFF;
    int32_t v = (int32_t)a[2];
    if (cat > 0xff) return S_OK;
    v = v > 0 ? 0 : v < -10000 ? -10000 : v;
    audio_lock();
    cat_vol[cat] = v;
    for (HleObj *c = cues; c; c = c->next)
        if (cat == 0xff || c->category == (int)cat) cue_refresh(c);
    audio_unlock();
    xlog("category %u volume %d", cat, v);
    return S_OK;
}
static uint32_t xact_set_control(const uint32_t *a) { apply_controls(a[1], NULL); return S_OK; }   /* (eng, pDesc) */

/* Pauses (on) or resumes a prepared or playing cue: its voices hold their position. Only the
 * voices still sounding when it was paused start again. */
static void cue_pause(HleObj *c, int on) {
    if (on == c->paused) return;
    c->paused = on;
    if (on) {
        c->paused_voices = 0;
        for (int i = 0; i < c->nvoices; i++)
            if (voice_playing(c->vv[i])) { c->paused_voices |= 1u << i; voice_play(c->vv[i], 0); }
    } else {
        for (int i = 0; i < c->nvoices; i++)
            if (c->paused_voices >> i & 1) voice_play(c->vv[i], 1);
        c->paused_voices = 0;
    }
}
/* SetCategoryParam?(eng, category, param) (0x3cf4ff -> 0x3d8780 per cue of the category, 0xff =
 * all): a nonzero param pauses the category's cues, 0 resumes them (XACT checks param == 1 for
 * the pause state, 0 for the resume branch). The title pauses and resumes every category (0xff)
 * around loading and its pause screen (SoundPauseSound, 0x259b0). Cues prepared later are not
 * paused, as on the console. */
static uint32_t pause_calls;
static uint32_t xact_set_category_param(const uint32_t *a) {
    uint32_t cat = a[1] & 0xFFFF;
    int on = a[2] != 0, n = 0;
    audio_lock();
    for (HleObj *c = cues; c; c = c->next)
        if (cat == 0xff || c->category == (int)cat) { cue_pause(c, on); n++; }
    audio_unlock();
    pause_calls++;
    xlog("category %u %s: %d cues", cat, on ? "paused" : "resumed", n);
    return S_OK;
}
static __thread uint32_t cur_caller;   /* return address of the HLE call being handled ([hle-missing]) */
static uint32_t ok(const uint32_t *a) { (void)a; return S_OK; }
static uint32_t xact_engine_create(const uint32_t *a) { return obj_out(a[1], OBJ_ENGINE, NULL); }   /* (pParams, ppEngine) */
static uint32_t xact_do_work(const uint32_t *a) {
    (void)a;
    dowork_n++;
    xact_reap(1);
    if (hle_audio_listener_hook) hle_audio_listener_hook(lis_pos, lis_front, lis_top);   /* --audio-reverb-geo */
    if (hle_audio_music_tick) hle_audio_music_tick();   /* mod music fades (src/hle_modmenu.c) */
    return S_OK;
}
/* (eng): the listener and source poses the title set with DS3D_DEFERRED take effect at the next
 * XACTEngineDoWork (once per title frame), which the title calls right after this, so nothing is
 * left to do here. */
static uint32_t xact_commit(const uint32_t *a) { (void)a; return S_OK; }

/* (eng, pv, size, ppBank): the sound bank stays in title memory while registered. */
static uint32_t xact_create_bank(const uint32_t *a) {
    HleObj *o;
    uint32_t r = obj_out(a[3], OBJ_SOUNDBANK, &o);
    char err[96];
    if (o && a[1]) {
        o->sb_ok = !xsb_parse(G(a[1]), a[2], &o->sb, err, sizeof err);
        if (o->sb_ok && !music_bank) music_bank = o;
        if (o->sb_ok) xlog("sound bank %x: %d cues, %d entries, %d wave bank names", GA(o), o->sb.cues, o->sb.entries, o->sb.banks);
        else printf("[audio] sound bank at %08x: %s\n", a[1], err);
        if (o->sb_ok && sndpack_active()) printf("[audio] sound pack: %d waves of this sound bank replaced\n", sndpack_bind(&o->sb));
    }
    return r;
}

static void add_wavebank(HleObj *o) {
    if (nwavebanks < (int)(sizeof wavebanks / sizeof *wavebanks)) wavebanks[nwavebanks++] = o;
    xlog("wave bank %x: %s, %d entries, %s", GA(o), o->wb.name, o->wb.count, o->wb.fd >= 0 ? "streamed" : "in memory");
}

/* (eng, pv, size, ppWB): in-memory wave bank. */
static uint32_t xact_register_wb(const uint32_t *a) {
    HleObj *o;
    uint32_t r = obj_out(a[3], OBJ_WAVEBANK, &o);
    char err[96];
    if (o && a[1]) {
        audio_lock();
        o->wb_ok = !xwb_parse(G(a[1]), a[2], &o->wb, NULL, err, sizeof err);
        if (o->wb_ok) { o->wb.mem = (const uint8_t *)G(a[1]) + rd32g(a[1], 8); add_wavebank(o); }
        else printf("[audio] wave bank at %08x: %s\n", a[1], err);
        audio_unlock();
    }
    return r;
}

/* (eng, pParams{hFile, dwOffset, dwPacketSize...}, ppWB): streamed from the title's file
 * handle; the host reads it with its own descriptor (dup), so closing the handle after
 * UnRegisterWaveBank does not disturb a voice still being reaped. */
static uint32_t xact_register_swb(const uint32_t *a) {
    HleObj *o;
    uint32_t r = obj_out(a[2], OBJ_WAVEBANK, &o);
    char err[96];
    if (o && a[1]) {
        int fd = hle_audio_handle_fd ? hle_audio_handle_fd(rd32g(a[1], 0)) : -1;
        int own = fd >= 0 ? dup(fd) : -1;
        audio_lock();
        o->wb_ok = own >= 0 && !xwb_open_stream(own, rd32g(a[1], 1), &o->wb, err, sizeof err);
        if (o->wb_ok) add_wavebank(o);
        else {
            printf("[audio] streamed wave bank (handle %x): %s\n", rd32g(a[1], 0), own < 0 ? "no host file" : err);
            if (own >= 0) close(own);
        }
        audio_unlock();
    }
    return r;
}

static uint32_t xact_unregister_wb(const uint32_t *a) {   /* (eng, pWB) */
    HleObj *o = obj_get(a[1], OBJ_WAVEBANK);
    if (!o || !o->wb_ok) return S_OK;
    audio_lock();
    for (HleObj *c = cues, *n; c; c = n) {   /* stop cues still reading from this bank */
        n = c->next;
        for (int i = 0; i < c->nvoices; i++)
            if (c->rd[i] && c->rd[i]->wb == &o->wb) { cue_stop(c); break; }
    }
    for (int i = 0; i < nwavebanks; i++)
        if (wavebanks[i] == o) { wavebanks[i] = wavebanks[--nwavebanks]; break; }
    o->wb_ok = 0;
    if (o->wb.fd >= 0) close(o->wb.fd);
    xwb_free(&o->wb);
    audio_unlock();
    return S_OK;
}

static uint32_t xact_create_source(const uint32_t *a) {   /* (eng, flags, ppSrc) */
    HleObj *o;
    uint32_t r = obj_out(a[2], OBJ_SOURCE, &o);
    if (o) o->send_mix = 1.0f;   /* a 3D voice's default mix bins include I3DL2 at 0 mB */
    return r;
}

/* Prepare?(bank, pParams{dwFlags, dwCueIndex, pSoundSource, ...}, ppCue) */
static uint32_t xact_prepare(const uint32_t *a) {
    HleObj *bank = obj_get(a[0], OBJ_SOUNDBANK);
    if (!a[1]) return E_INVALIDARG;
    HleObj *c = cue_new(bank, rd32g(a[1], 1), rd32g(a[1], 2));
    if (!c) return 0x8007000Eu;
    apply_controls(rd32g(a[1], 3), c);   /* the description's initial control values */
    if (a[2]) *(uint32_t *)G(a[2]) = GA(c);
    c->ready_pending = 1;
    return S_OK;
}

/* PlayEx(bank, pParams{dwFlags, dwCueIndex, pSoundSource, ...}, ppCue): flag 4 plays the cue
 * prepared in *ppCue (XACT_CSoundBank_Play at 0x3d16c9) on pSoundSource. The title prepares
 * with no source and polls the source's GetStatus afterwards: a cue left without its source read
 * as idle, so the title stopped every prepared cue (voices, crew commands, most effects) within
 * a frame. */
static uint32_t xact_play(const uint32_t *a) {
    HleObj *bank = obj_get(a[0], OBJ_SOUNDBANK);
    if (!a[1]) return E_INVALIDARG;
    uint32_t flags = rd32g(a[1], 0);
    HleObj *c = (flags & 4) && a[2] ? obj_get(*(uint32_t *)G(a[2]), OBJ_CUE) : NULL;
    if (c && c->state == CUE_STOPPED) c = NULL;
    if (!c) {
        c = cue_new(bank, rd32g(a[1], 1), rd32g(a[1], 2));
        if (!c) return 0x8007000Eu;
    } else if (rd32g(a[1], 2)) {   /* the title prepares with no source and names it here */
        c->source = rd32g(a[1], 2);
    }
    apply_controls(rd32g(a[1], 3), c);
    cue_play(c);
    if (a[2]) *(uint32_t *)G(a[2]) = GA(c);
    xact_reap(0);   /* a cue without playable waves stops at once */
    return S_OK;
}

/* Stop?(bank, dwCueIndex (-1 = all), dwFlags, pCue) */
static uint32_t xact_stop(const uint32_t *a) {
    HleObj *bank = obj_get(a[0], OBJ_SOUNDBANK), *cue = obj_get(a[3], OBJ_CUE);
    audio_lock();
    if (cue) cue_stop(cue);
    else if (bank)
        for (HleObj *c = cues, *n; c; c = n) {
            n = c->next;
            if (c->bank == bank && (a[1] == 0xFFFFFFFFu || c->index == a[1])) cue_stop(c);
        }
    audio_unlock();
    return S_OK;
}

static uint32_t xact_register_notification(const uint32_t *a) {   /* (eng, pDesc) */
    if (!a[1]) return E_INVALIDARG;
    audio_lock();
    if (nregs < MAX_REG) memcpy(regs[nregs++].d, G(a[1]), sizeof regs[0].d);
    audio_unlock();
    return S_OK;
}
static uint32_t xact_unregister_notification(const uint32_t *a) {   /* (eng, pDesc): the registered description */
    if (!a[1]) return E_INVALIDARG;
    audio_lock();
    for (int i = 0; i < nregs; i++)
        if (!memcmp(G(a[1]), regs[i].d, 16)) { regs[i] = regs[--nregs]; i--; }
    audio_unlock();
    return S_OK;
}
static uint32_t xact_flush_notification(const uint32_t *a) {   /* (eng, pDesc) */
    if (!a[1]) return E_INVALIDARG;
    audio_lock();
    for (int i = 0; i < nqueue; i++)
        if (desc_match(G(a[1]), queue[i].d)) { memmove(queue + i, queue + i + 1, (nqueue - i - 1) * sizeof *queue); nqueue--; i--; }
    audio_unlock();
    return S_OK;
}
/* (eng, pDesc, pNotification): E_FAIL when nothing matching is queued; the title treats only
 * 0 as "notification received". */
static uint32_t xact_get_notification(const uint32_t *a) {
    if (!a[1]) return E_FAIL;
    xact_reap(0);
    uint32_t r = E_FAIL;
    audio_lock();
    for (int i = 0; i < nqueue; i++)
        if (desc_match(G(a[1]), queue[i].d)) {
            if (a[2]) { memset(G(a[2]), 0, 40); memcpy(G(a[2]), queue[i].d, sizeof queue[i].d); }
            memmove(queue + i, queue + i + 1, (nqueue - i - 1) * sizeof *queue);
            nqueue--;
            r = S_OK;
            break;
        }
    audio_unlock();
    return r;
}
/* (eng, pOut): internal code fills DSCAPS at +0x40, output levels and 3 bytes at +0x54. */
static uint32_t xact_get_levels(const uint32_t *a) { zero_out(a[1], 0x58); return S_OK; }
/* (bank, index, pProps): the 0x64-byte block of the XBE's own code (0x3d12a7, see
 * xsb_cue_props): the title queries it before preparing and while playing each cue; it used to
 * get zeros (duration, loop count, 3D flag and parameters). */
static uint32_t wave_ms(void *ctx, int bank, int wave) {
    char name[17];
    xsb_bank_name(ctx, bank, name);
    uint32_t ms = sndpack_ms(name, wave);   /* the override's length, XSB_NO_MS without one */
    if (ms != XSB_NO_MS) return ms;
    HleObj *wbo = find_wavebank(name);
    return wbo && wave >= 0 && wave < wbo->wb.count ? xwb_entry_ms(&wbo->wb.entries[wave]) : XSB_NO_MS;
}
static uint32_t xact_cue_props(const uint32_t *a) {
    HleObj *bank = obj_get(a[0], OBJ_SOUNDBANK);
    if (!a[2]) return S_OK;
    uint32_t props[25];
    audio_lock();
    if (!bank || !bank->sb_ok || xsb_cue_props(&bank->sb, a[1], wave_ms, &bank->sb, props)) memset(props, 0, sizeof props);
    audio_unlock();
    memcpy(G(a[2]), props, sizeof props);   /* zero-filled for an unknown bank or cue */
    return S_OK;
}
/* (src, pdwStatus): bit 0 = a cue is playing on the source; the title polls it to free voices. */
static uint32_t xact_source_status(const uint32_t *a) {
    uint32_t st = 0;
    xact_reap(0);
    audio_lock();
    for (HleObj *c = cues; c; c = c->next)
        if (c->state == CUE_PLAYING && c->source && c->source == a[0]) st = 1;
    audio_unlock();
    if (a[1]) *(uint32_t *)G(a[1]) = st;
    return S_OK;
}
static uint32_t xact_source_stop(const uint32_t *a) {   /* (src) */
    audio_lock();
    for (HleObj *c = cues, *n; c; c = n) {
        n = c->next;
        if (c->source && c->source == a[0]) cue_stop(c);
    }
    audio_unlock();
    return S_OK;
}
/* Listener and source poses: float arguments, then dwApply (the title passes 1 =
 * DS3D_DEFERRED and calls CommitDeferredSettings every frame; the values are applied to the
 * playing cues at the next XACTEngineDoWork, i.e. once per title frame either way). */
static void get_vec(const uint32_t *a, float v[3]) { memcpy(v, a, 3 * sizeof(float)); }
static int lis_have;   /* the title set a listener position (hle_audio_listener_get) */
int hle_audio_listener_get(float pos[3], float front[3], float top[3]) {
    audio_lock();
    memcpy(pos, lis_pos, 12), memcpy(front, lis_front, 12), memcpy(top, lis_top, 12);
    const int have = lis_have;
    audio_unlock();
    return have;
}
static uint32_t xact_listener_pos(const uint32_t *a) {   /* (eng, x, y, z, apply) */
    audio_lock();
    get_vec(a + 1, lis_pos);
    lis_have = 1;
    audio_velocity_update(&lis_est, lis_pos, hle_now(), VEL_MAX_SPEED);
    audio_unlock();
    return S_OK;
}
static uint32_t xact_listener_orient(const uint32_t *a) {   /* (eng, xFront, yFront, zFront, xTop, yTop, zTop, apply) */
    audio_lock();
    get_vec(a + 1, lis_front);
    get_vec(a + 4, lis_top);
    audio_unlock();
    return S_OK;
}
static uint32_t xact_source_pos(const uint32_t *a) {   /* (src, x, y, z, apply) */
    HleObj *s = obj_get(a[0], OBJ_SOURCE);
    if (!s) return S_OK;
    audio_lock();
    get_vec(a + 1, s->pos);
    s->has_pos = 1;
    audio_velocity_update(&s->est, s->pos, hle_now(), VEL_MAX_SPEED);
    audio_unlock();
    return S_OK;
}
static void note_velocity(int which, const float v[3]) {
    float m = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    vel_calls[which]++;
    if (m > 0) {
        if (vel_nonzero[which]++ < 4) ilog("%s velocity (%.3f, %.3f, %.3f)", which ? "source" : "listener", v[0], v[1], v[2]);
        if (m > vel_max[which]) vel_max[which] = m;
    }
}
static uint32_t xact_listener_vel(const uint32_t *a) {   /* (eng, x, y, z, apply) */
    audio_lock();
    get_vec(a + 1, lis_vel);
    lis_has_vel = 1;
    if (lis_vel[0] != 0 || lis_vel[1] != 0 || lis_vel[2] != 0) lis_vel_given = 1;
    note_velocity(0, lis_vel);
    audio_unlock();
    return S_OK;
}
static uint32_t xact_source_vel(const uint32_t *a) {   /* (src, x, y, z, apply) */
    HleObj *s = obj_get(a[0], OBJ_SOURCE);
    if (!s) return S_OK;
    audio_lock();
    get_vec(a + 1, s->vel);
    s->has_vel = 1;
    if (s->vel[0] != 0 || s->vel[1] != 0 || s->vel[2] != 0) s->vel_given = 1;
    note_velocity(1, s->vel);
    audio_unlock();
    return S_OK;
}
static uint32_t xact_source_orient(const uint32_t *a) { (void)a; orient_calls++; return S_OK; }   /* (src, x, y, z, apply) */

/* (src, pMixBins{dwCount, pPairs{dwMixBin, lVolume}}): each distinct pair list once. */
static uint32_t xact_source_mixbins(const uint32_t *a) {
    srcmix_calls++;
    uint32_t n = a[1] ? rd32g(a[1], 0) : 0, pairs = n ? rd32g(a[1], 1) : 0;
    if (!pairs || n > 32) return S_OK;
    static uint32_t seen[32];
    static int nseen;
    uint32_t h = 2166136261u;
    char buf[256];
    int len = 0;
    HleObj *s = obj_get(a[0], OBJ_SOURCE);
    for (uint32_t i = 0; i < n; i++) {
        uint32_t bin = rd32g(pairs, 2 * i), vol = rd32g(pairs, 2 * i + 1);
        if (bin == MIXBIN_I3DL2 && s) { audio_lock(); s->send_mix = audio_db100_to_gain((int32_t)vol); audio_unlock(); }
        h = (h ^ bin) * 16777619u;
        h = (h ^ vol) * 16777619u;
        if (len < (int)sizeof buf - 24) len += snprintf(buf + len, sizeof buf - len, " %u:%d", bin, (int32_t)vol);
    }
    for (int i = 0; i < nseen; i++)
        if (seen[i] == h) return S_OK;
    if (nseen < 32) seen[nseen++] = h;
    ilog("source %x mix bins (bin:mB)%s", a[0], buf);
    return S_OK;
}

/* DSI3DL2LISTENER (12 dwords): lRoom, lRoomHF (mB), flRoomRolloffFactor, flDecayTime (s),
 * flDecayHFRatio, lReflections (mB), flReflectionsDelay (s), lReverb (mB), flReverbDelay (s),
 * flDiffusion, flDensity (percent), flHFReference (Hz). (eng, pListener, dwApply) */
static uint32_t i3dl2_last[12];
static int i3dl2_set;
static uint32_t xact_i3dl2_listener(const uint32_t *a) {
    if (!a[1]) return S_OK;
    uint32_t v[12];
    memcpy(v, G(a[1]), sizeof v);
    if (i3dl2_set && !memcmp(v, i3dl2_last, sizeof v)) return S_OK;
    memcpy(i3dl2_last, v, sizeof v);
    i3dl2_set = 1;
    float f[12];
    memcpy(f, v, sizeof f);
    ReverbI3dl2 p = {(int32_t)v[0], (int32_t)v[1], f[2], f[3], f[4], (int32_t)v[5], f[6], (int32_t)v[7], f[8], f[9], f[10], f[11]};
    audio_lock();
    room_rolloff = p.room_rolloff > 0 && p.room_rolloff <= 10 ? p.room_rolloff : 0;
    audio_set_i3dl2(&p);
    audio_unlock();
    ilog("listener room %d roomHF %d rolloff %.2f decay %.2f s HFratio %.2f reflections %d (delay %.3f s) reverb %d "
         "(delay %.3f s) diffusion %.1f density %.1f HFref %.0f Hz (apply %u)",
         (int32_t)v[0], (int32_t)v[1], f[2], f[3], f[4], (int32_t)v[5], f[6], (int32_t)v[7], f[8], f[9], f[10], f[11], a[2]);
    return S_OK;
}

/* (pszImageName or image pointer, pImageLoc, dwFlags, ppImageDesc): the DSP image the title
 * downloads; the bytes are not run (the host mixer implements the I3DL2 reverb itself). */
static uint32_t xaudio_effects_image(const uint32_t *a) {
    char name[33] = {0};
    if (a[0] >> 16)
        for (int i = 0; i < 32 && ((const char *)G(a[0]))[i] >= 0x20 && ((const char *)G(a[0]))[i] < 0x7f; i++)
            name[i] = ((const char *)G(a[0]))[i];
    ilog("effects image %x '%s' loc %x flags %x", a[0], name, a[1], a[2]);
    return obj_out(a[3], OBJ_EFFECTS, NULL);
}

/* ---- DirectSound ----
 * Buffers are mixer voices that read the buffer memory at a play cursor the mixer advances, so
 * GetCurrentPosition follows what was actually mixed, less the output lead still queued for the
 * device (BINK streams its movie audio this way). */
static uint32_t ds_create(const uint32_t *a) { return obj_out(a[1], OBJ_DSOUND, NULL); }   /* (pGuid, ppDS, pUnkOuter) */
static uint32_t ds_release(const uint32_t *a) {
    HleObj *o = G(a[0]);
    if (!o || o->magic != HLE_MAGIC) return 0;
    if (o->refs && !--o->refs && o->voice) voice_play(o->voice, 0);
    return o->refs;
}

/* Mixer source: frames at the play cursor; a one-shot buffer ends at its last byte. */
static int dsb_fill(void *ctx, int16_t *dst, int max) {
    HleObj *b = ctx;
    uint32_t fb = b->frame_bytes, end = fb ? b->bytes / fb * fb : 0;
    int done = 0;
    if (!b->data || !end) return 0;
    while (done < max) {
        if (b->cursor >= end) {
            if (!(b->play_flags & DSBPLAY_LOOPING)) break;
            b->cursor = 0;
        }
        uint32_t n = (end - b->cursor) / fb;
        if (n > (uint32_t)(max - done)) n = (uint32_t)(max - done);
        const uint8_t *p = b->data + b->cursor;
        for (uint32_t i = 0; i < n * b->channels; i++)
            dst[done * b->channels + i] = b->bits == 16 ? (int16_t)(p[2 * i] | p[2 * i + 1] << 8) : (int16_t)((p[i] - 128) << 8);
        b->cursor += n * fb;
        b->consumed += n;
        done += (int)n;
    }
    return done;
}

/* The buffer's level: its volume less its headroom (0x3a8457), linear; it scales every mix bin. */
static float dsb_gain(const HleObj *b) {
    return audio_db100_to_gain(b->volume - (audio_xbox_headroom() ? b->headroom : 0));
}
static void dsb_apply_volume(HleObj *b) {
    voice_set_volume(b->voice, dsb_gain(b));
    voice_set_send(b->voice, b->send_mix * dsb_gain(b));
}

/* Xbox mix bins: 0 front left, 1 front right, 2 center, 4/5 back left/right. */
static int dsb_send_logged;
static void dsb_set_mixbins(HleObj *b, uint32_t pmixbins) {
    float g[2][2] = {{0}}, send = 0;
    uint32_t n = pmixbins ? rd32g(pmixbins, 0) : 0, pairs = n ? rd32g(pmixbins, 1) : 0;
    if (!n || !pairs) return;
    for (uint32_t i = 0; i < n && i < 8; i++) {
        uint32_t bin = rd32g(pairs, 2 * i);
        float v = audio_db100_to_gain((int32_t)rd32g(pairs, 2 * i + 1));
        int src = b->channels == 2 ? (int)(i % 2) : 0;
        if (bin == 0 || bin == 4) g[src][0] += v;
        else if (bin == 1 || bin == 5) g[src][1] += v;
        else if (bin == 2) { g[src][0] += v * 0.7071f; g[src][1] += v * 0.7071f; }
        else if (bin == MIXBIN_I3DL2) send = v;
    }
    memcpy(b->mix, g, sizeof g);
    b->send_mix = send;
    if (send > 0 && !dsb_send_logged++) ilog("DirectSound buffer %x sends to I3DL2 (mix bin 10 at %.3f)", GA(b), send);
    if (b->voice) { voice_set_gains(b->voice, b->mix); voice_set_send(b->voice, send * dsb_gain(b)); }
}

/* (pDS, pDSBufferDesc{dwSize, dwFlags, dwBufferBytes, lpwfxFormat, lpMixBins, ...}, ppBuffer, pUnkOuter) */
static uint32_t ds_create_buffer(const uint32_t *a) {
    if (!a[2]) return E_INVALIDARG;
    HleObj *b;
    uint32_t r = obj_out(a[2], OBJ_DSBUFFER, &b);
    if (!b) return r;
    uint32_t tag = 1, mixbins = 0;
    b->headroom = audio_ds_default_headroom(a[1] ? rd32g(a[1], 1) : 0);
    b->channels = 2;
    b->bits = 16;
    b->rate = 48000;
    if (a[1]) {
        b->bytes = rd32g(a[1], 2);
        uint32_t wfx = rd32g(a[1], 3);
        mixbins = rd32g(a[1], 4);
        if (wfx) {
            const uint8_t *w = G(wfx);
            tag = w[0] | w[1] << 8;
            b->channels = w[2] | w[3] << 8;
            b->rate = rd32g(wfx, 1);
            b->bits = w[14] | w[15] << 8;
        }
        if (b->bytes) b->data = calloc(1, b->bytes);
    }
    if (tag != 1 || b->channels < 1 || b->channels > 2 || (b->bits != 8 && b->bits != 16)) {
        printf("[audio] DirectSound buffer format tag %u, %d channels, %d bits not supported (silent)\n", tag, b->channels, b->bits);
        DLOG_MISSING("IDirectSound_CreateSoundBuffer: unsupported format (silent)", cur_caller);
        b->frame_bytes = 0;
    } else b->frame_bytes = (uint32_t)b->channels * b->bits / 8;
    if (b->channels < 1 || b->channels > 2) b->channels = 2;
    xlog("DirectSound buffer %x: tag %u, %d ch, %u Hz, %d bits, %u bytes", GA(b), tag, b->channels, b->rate, b->bits, b->bytes);
    b->voice = voice_new(b->channels, b->rate, dsb_fill, b);
    if (b->voice) {
        voice_set_tag(b->voice, HLE_AUDIO_TAG_DSOUND);
        if (b->channels == 2) { b->mix[0][0] = 1; b->mix[1][1] = 1; }
        else { b->mix[0][0] = 1; b->mix[0][1] = 1; }
        dsb_set_mixbins(b, mixbins);
        dsb_apply_volume(b);
    }
    return r;
}
/* The play cursor; a one-shot buffer the mixer finished reads as stopped at 0. */
static uint32_t buf_pos(HleObj *b) {
    if (b->playing && b->voice && !voice_playing(b->voice)) { b->playing = 0; b->cursor = 0; }
    return b->cursor;
}
/* The play cursor heard now (GetCurrentPosition): the mixer's read position held back by the
 * frames still queued for the device (--audio-lead-ms), at the buffer's rate, so BINK's
 * audio clock and lip-sync follow what is audible. Never further back than what was read since
 * Play or a cursor change. */
static uint32_t buf_play_pos(HleObj *b) {
    uint32_t p = buf_pos(b), q = audio_output_queued_frames();
    if (!b->playing || !q) return p;
    uint64_t lag = (uint64_t)q * (b->freq ? b->freq : b->rate) / AUDIO_RATE;
    return audio_cursor_behind(p, b->bytes, b->frame_bytes, (uint32_t)lag, b->consumed, b->play_flags & DSBPLAY_LOOPING);
}
static uint32_t dsb_play(const uint32_t *a) {   /* (pBuf, dwReserved1, dwReserved2, dwFlags) */
    HleObj *b = obj_get(a[0], OBJ_DSBUFFER);
    if (!b || !b->voice) return S_OK;
    audio_lock();
    if (!b->playing) b->consumed = 0;
    b->play_flags = a[3];
    b->playing = 1;
    voice_play(b->voice, 1);
    audio_unlock();
    return S_OK;
}
static uint32_t dsb_stop(const uint32_t *a) {
    HleObj *b = obj_get(a[0], OBJ_DSBUFFER);
    if (!b || !b->voice) return S_OK;
    audio_lock();
    buf_pos(b);
    b->playing = 0;
    voice_play(b->voice, 0);
    audio_unlock();
    return S_OK;
}
static uint32_t dsb_status(const uint32_t *a) {   /* (pBuf, pdwStatus) */
    HleObj *b = obj_get(a[0], OBJ_DSBUFFER);
    uint32_t st = 0;
    if (b) {
        audio_lock();
        buf_pos(b);
        if (b->playing) st = DSBSTATUS_PLAYING | (b->play_flags & DSBPLAY_LOOPING ? DSBSTATUS_LOOPING : 0);
        audio_unlock();
    }
    if (a[1]) *(uint32_t *)G(a[1]) = st;
    return S_OK;
}
static uint32_t dsb_get_pos(const uint32_t *a) {   /* (pBuf, pdwPlay, pdwWrite) */
    HleObj *b = obj_get(a[0], OBJ_DSBUFFER);
    uint32_t p = 0, w = 0;
    if (b) {
        audio_lock();
        w = b->bytes ? (buf_pos(b) + 1024) % b->bytes : 0;   /* ahead of what the mixer already read */
        p = buf_play_pos(b);
        audio_unlock();
    }
    if (a[1]) *(uint32_t *)G(a[1]) = p;
    if (a[2]) *(uint32_t *)G(a[2]) = w;
    return S_OK;
}
static uint32_t dsb_set_pos(const uint32_t *a) {   /* (pBuf, dwPlayCursor) */
    HleObj *b = obj_get(a[0], OBJ_DSBUFFER);
    if (!b) return S_OK;
    audio_lock();
    b->cursor = b->bytes && b->frame_bytes ? a[1] % b->bytes / b->frame_bytes * b->frame_bytes : 0;
    b->consumed = 0;
    if (b->voice) voice_reset(b->voice);
    audio_unlock();
    return S_OK;
}
/* (pBuf, dwOffset, dwBytes, ppv1, pdw1, ppv2, pdw2, dwFlags) */
static uint32_t dsb_lock(const uint32_t *a) {
    HleObj *b = obj_get(a[0], OBJ_DSBUFFER);
    uint32_t *pv1 = G(a[3]), *pn1 = G(a[4]), *pv2 = G(a[5]), *pn2 = G(a[6]);
    if (pv2) *pv2 = 0;
    if (pn2) *pn2 = 0;
    if (!b || !b->data || !b->bytes || !pv1 || !pn1) return E_INVALIDARG;
    audio_lock();
    uint32_t off = a[7] & DSBLOCK_FROMWRITECURSOR ? (buf_pos(b) + 1024) % b->bytes : a[1] % b->bytes;
    audio_unlock();
    uint32_t len = a[7] & DSBLOCK_ENTIREBUFFER ? b->bytes : (a[2] < b->bytes ? a[2] : b->bytes);
    if (a[7] & DSBLOCK_ENTIREBUFFER) off = 0;
    uint32_t first = off + len > b->bytes ? b->bytes - off : len;
    *pv1 = GA(b->data + off);
    *pn1 = first;
    if (first < len && pv2 && pn2) { *pv2 = GA(b->data); *pn2 = len - first; }
    return S_OK;
}
/* (pBuf, pv1, n1, pv2, n2): Lock hands out the buffer memory itself and the mixer reads it as it
 * plays, so there is nothing to copy (the console's own wrapper is `xor eax,eax; ret 0x14` too). */
static uint32_t dsb_unlock(const uint32_t *a) { (void)a; return S_OK; }
static uint32_t dsb_set_data(const uint32_t *a) {   /* (pBuf, pvBufferData, dwBufferBytes): caller-owned memory */
    HleObj *b = obj_get(a[0], OBJ_DSBUFFER);
    if (!b) return S_OK;
    audio_lock();
    b->data = G(a[1]);
    b->bytes = a[1] ? a[2] : 0;
    b->cursor = 0;
    b->consumed = 0;
    if (b->voice) voice_reset(b->voice);
    audio_unlock();
    return S_OK;
}
static uint32_t dsb_set_volume(const uint32_t *a) {   /* (pBuf, lVolume in hundredths of a dB) */
    HleObj *b = obj_get(a[0], OBJ_DSBUFFER);
    if (b && b->voice) {
        b->volume = (int32_t)a[1];
        dsb_apply_volume(b);
    }
    return S_OK;
}
static uint32_t dsb_set_headroom(const uint32_t *a) {   /* (pBuf, dwHeadroom in hundredths of a dB) */
    HleObj *b = obj_get(a[0], OBJ_DSBUFFER);
    if (b && b->voice) {
        b->headroom = a[1] > 10000 ? 10000 : (int32_t)a[1];
        dsb_apply_volume(b);
    }
    return S_OK;
}
static uint32_t dsb_set_frequency(const uint32_t *a) {   /* (pBuf, dwFrequency; 0 = the format's rate) */
    HleObj *b = obj_get(a[0], OBJ_DSBUFFER);
    if (b && b->voice) {
        audio_lock();
        b->freq = a[1];
        voice_set_rate(b->voice, a[1] ? a[1] : b->rate);
        audio_unlock();
    }
    return S_OK;
}
static uint32_t dsb_set_mixbins_entry(const uint32_t *a) {   /* (pBuf, pMixBins) */
    HleObj *b = obj_get(a[0], OBJ_DSBUFFER);
    if (b && b->voice) dsb_set_mixbins(b, a[1]);
    return S_OK;
}

typedef uint32_t (*HleFn)(const uint32_t *a);
typedef struct {
    const char *name;   /* symbol suffix after LIB__ when XbSymbolDatabase knows it */
    const char *lib;
    uint32_t addr;
    int argbytes;       /* from the wrapper's own "ret N" (0 = plain ret, no arguments) */
    HleFn fn;
    uint8_t sig[HLE_SIG_LEN];
    uint32_t calls;
} HleEntry;

#define X(name, addr, n, fn, ...) {name, "XACTENG", addr, n, fn, {__VA_ARGS__}, 0}
#define D(name, addr, n, fn, ...) {name, "DSOUND", addr, n, fn, {__VA_ARGS__}, 0}
static HleEntry entries[] = {
    X("XACTEngineCreate", 0x3d01ec, 8, xact_engine_create, 0x53, 0x56, 0x33, 0xf6, 0xe8),
    X("XACTEngineDoWork", 0x3d01ba, 0, xact_do_work, 0x56, 0x57, 0xe8, 0x88, 0xd8),
    X("XACTSetFileIoCallbacks?", 0x3cf9a0, 4, ok, 0xe8, 0xa4, 0xe0, 0xff, 0xff),
    X("IXACTEngine_CreateSoundSource", 0x3cdb32, 12, xact_create_source, 0x56, 0x57, 0xe8, 0x10, 0xff),
    X("IXACTEngine_CreateSoundBank", 0x3cdb71, 16, xact_create_bank, 0x56, 0x57, 0xe8, 0xd1, 0xfe),
    X("IXACTEngine_RegisterWaveBank", 0x3cdbb4, 16, xact_register_wb, 0x56, 0x57, 0xe8, 0x8e, 0xfe),
    X("IXACTEngine_RegisterStreamedWaveBank", 0x3cdbf7, 12, xact_register_swb, 0x56, 0x57, 0xe8, 0x4b, 0xfe),
    X("IXACTEngine_UnRegisterWaveBank", 0x3cdc36, 8, xact_unregister_wb, 0x56, 0x57, 0xe8, 0x0c, 0xfe),
    X("IXACTEngine_SetCategoryVolume?", 0x3cdc71, 12, xact_set_category_volume, 0x56, 0x57, 0xe8, 0xd1, 0xfd),
    X("IXACTEngine_SetI3DL2Listener?", 0x3cdcb0, 12, xact_i3dl2_listener, 0x8b, 0x44, 0x24, 0x04, 0xff),
    X("IXACTEngine_SetListenerOrientation?", 0x3cdcd0, 32, xact_listener_orient, 0x55, 0x8b, 0xec, 0x56, 0x57),
    X("IXACTEngine_SetListenerPosition?", 0x3cdd39, 20, xact_listener_pos, 0x55, 0x8b, 0xec, 0x56, 0x57),
    X("IXACTEngine_SetListenerVelocity?", 0x3cdd8d, 20, xact_listener_vel, 0x55, 0x8b, 0xec, 0xff, 0x75),
    X("IXACTEngine_SetCategoryParam?", 0x3cddde, 12, xact_set_category_param, 0x56, 0x57, 0xe8, 0x64, 0xfc),
    X("IXACTEngine_RegisterNotification", 0x3cde1e, 8, xact_register_notification, 0x56, 0x57, 0xe8, 0x24, 0xfc),
    X("IXACTEngine_UnRegisterNotification?", 0x3cde59, 8, xact_unregister_notification, 0x56, 0x57, 0xe8, 0xe9, 0xfb),
    X("IXACTEngine_GetNotification", 0x3cde94, 12, xact_get_notification, 0x56, 0x57, 0xe8, 0xae, 0xfb),
    X("IXACTEngine_FlushNotification?", 0x3cded3, 8, xact_flush_notification, 0x56, 0x57, 0xe8, 0x6f, 0xfb),
    X("IXACTEngine_GetOutputLevels?", 0x3cdf90, 8, xact_get_levels, 0x56, 0x57, 0xe8, 0xb2, 0xfa),
    X("IXACTEngine_CommitDeferredSettings?", 0x3ce00b, 4, xact_commit, 0x8b, 0x44, 0x24, 0x04, 0x8b),
    X("IXACTEngine_EnableHeadphones?", 0x3ce023, 8, ok, 0x8b, 0x44, 0x24, 0x04, 0xff),
    X("IXACTEngine_SetParameterControl?", 0x3ce0ab, 8, xact_set_control, 0x56, 0x57, 0xe8, 0x97, 0xf9),
    X("IXACTSoundBank_Prepare?", 0x3ce171, 12, xact_prepare, 0x56, 0x57, 0xe8, 0xd1, 0xf8),
    X("IXACTSoundBank_PlayEx", 0x3ce1a4, 12, xact_play, 0x56, 0x57, 0xe8, 0x9e, 0xf8),
    X("IXACTSoundBank_Stop?", 0x3ce1d7, 16, xact_stop, 0x56, 0x57, 0xe8, 0x6b, 0xf8),
    X("IXACTSoundBank_GetSoundCueProperties?", 0x3ce278, 12, xact_cue_props, 0x56, 0x57, 0xe8, 0xca, 0xf7),
    X("IXACTSoundSource_SetPosition?", 0x3ce323, 20, xact_source_pos, 0x55, 0x8b, 0xec, 0xff, 0x75),
    X("IXACTSoundSource_SetOrientation?", 0x3ce34c, 20, xact_source_orient, 0x55, 0x8b, 0xec, 0xff, 0x75),
    X("IXACTSoundSource_SetVelocity?", 0x3ce37a, 20, xact_source_vel, 0x55, 0x8b, 0xec, 0xff, 0x75),
    X("IXACTSoundSource_SetMixBinVolumes?", 0x3ce3a3, 8, xact_source_mixbins, 0xe9, 0xf1, 0x48, 0x00, 0x00),
    X("IXACTSoundSource_Stop?", 0x3ce3b7, 4, xact_source_stop, 0xe9, 0x11, 0x47, 0x00, 0x00),
    X("IXACTSoundSource_GetStatus?", 0x3ce3c1, 8, xact_source_status, 0xe9, 0x3c, 0x47, 0x00, 0x00),
    D("DirectSoundUseFullHRTF", 0x3a7a66, 0, ok, 0x56, 0xe8, 0x04, 0xfe, 0xff),
    D("XAudioDownloadEffectsImage", 0x3aa13f, 16, xaudio_effects_image, 0x55, 0x8b, 0xec, 0x83, 0xec),
    D("DirectSoundCreate", 0x3ad4eb, 12, ds_create, 0x55, 0x8b, 0xec, 0x51, 0x56),
    D("IDirectSound_Release", 0x3a79de, 4, ds_release, 0x8b, 0x44, 0x24, 0x04, 0x8d),
    D("IDirectSound_CreateSoundBuffer", 0x3ad19d, 16, ds_create_buffer, 0xff, 0x74, 0x24, 0x10, 0x8b),
    D("IDirectSoundBuffer_Release", 0x3a7a14, 4, ds_release, 0x8b, 0x44, 0x24, 0x04, 0x8d),
    D("IDirectSoundBuffer_Unlock", 0x3a79f4, 20, dsb_unlock, 0x33, 0xc0, 0xc2, 0x14, 0x00),
    D("IDirectSoundBuffer_SetVolume", 0x3a9ddc, 8, dsb_set_volume, 0x8b, 0x44, 0x24, 0x04, 0xff),
    D("IDirectSoundBuffer_SetHeadroom", 0x3a9e68, 8, dsb_set_headroom, 0x8b, 0x44, 0x24, 0x04, 0xff),
    D("IDirectSoundBuffer_SetMixBinVolumes_8", 0x3a9e84, 8, dsb_set_mixbins_entry, 0x8b, 0x44, 0x24, 0x04, 0xff),
    D("IDirectSoundBuffer_Play", 0x3a9ea0, 16, dsb_play, 0xff, 0x74, 0x24, 0x10, 0x8b),
    D("IDirectSoundBuffer_Stop", 0x3a9ee8, 4, dsb_stop, 0x8b, 0x44, 0x24, 0x04, 0x8b),
    D("IDirectSoundBuffer_GetStatus", 0x3a9f84, 8, dsb_status, 0x8b, 0x44, 0x24, 0x04, 0xff),
    D("IDirectSoundBuffer_GetCurrentPosition", 0x3a9fa0, 12, dsb_get_pos, 0x8b, 0x44, 0x24, 0x04, 0xff),
    D("IDirectSoundBuffer_SetCurrentPosition", 0x3a9fc0, 8, dsb_set_pos, 0x8b, 0x44, 0x24, 0x04, 0xff),
    D("IDirectSoundBuffer_Lock", 0x3a9fdc, 32, dsb_lock, 0x55, 0x8b, 0xec, 0xff, 0x75),
    D("IDirectSoundBuffer_SetFrequency", 0x3abca2, 8, dsb_set_frequency, 0x8b, 0x44, 0x24, 0x04, 0xff),
    D("IDirectSoundBuffer_SetMixBins", 0x3abcda, 8, dsb_set_mixbins_entry, 0x8b, 0x44, 0x24, 0x04, 0xff),
    D("IDirectSoundBuffer_SetBufferData", 0x3ac6ba, 12, dsb_set_data, 0x8b, 0x44, 0x24, 0x04, 0xff),
};
#define NENTRIES ((int)(sizeof entries / sizeof *entries))

int hle_audio_entry_count(void) { return NENTRIES; }
uint32_t hle_audio_entry_addr(int i) { return entries[i].addr; }
int hle_audio_entry_argbytes(int i) { return entries[i].argbytes; }
const char *hle_audio_entry_name(int i) { return entries[i].name; }
const uint8_t *hle_audio_entry_sig(int i) { return entries[i].sig; }

void hle_audio_dispatch(HleFrame *f) {
    HleEntry *e = &entries[f->index];
    cur_caller = f->ret_addr;
    uint32_t r = e->fn(f->args);
    f->eax = r;
    uint32_t n = __atomic_add_fetch(&e->calls, 1, __ATOMIC_SEQ_CST);
    if (n == 1 && e->fn == ok) dlog_missing_first(e->name, f->ret_addr, &e->calls);   /* accepted, not emulated */
    if ((int)n > hle_audio_log_limit) return;
    char buf[160];
    int len = 0;
    for (int i = 0; i < e->argbytes / 4 && len < (int)sizeof buf - 12; i++)
        len += snprintf(buf + len, sizeof buf - len, "%s%x", i ? ", " : "", f->args[i]);
    buf[len] = 0;
    pthread_mutex_lock(&hle_lock);
    printf("[hle] %s(%s) -> %x [from %08x]%s\n", e->name, buf, r, f->ret_addr,
           (int)n == hle_audio_log_limit ? " (further calls not logged)" : "");
    fflush(stdout);
    pthread_mutex_unlock(&hle_lock);
}

extern void hle_entry_common(void);

int hle_audio_install(HleLookup lookup) {
    uint8_t *stubs = plat_alloc_exec(NENTRIES * 16);
    if (!stubs) return 0;
    int patched = 0;
    for (int i = 0; i < NENTRIES; i++) {
        HleEntry *e = &entries[i];
        uint8_t *p = G(e->addr);
        char sym[96];
        snprintf(sym, sizeof sym, "%s__%s", e->lib, e->name);
        uint32_t s = lookup && !strchr(e->name, '?') ? lookup(sym) : 0;
        if (s && s != e->addr) {
            printf("[hle] skip %s: symbol at %08x, table expects %08x\n", e->name, s, e->addr);
            continue;
        }
        if (memcmp(p, e->sig, HLE_SIG_LEN)) {
            printf("[hle] skip %s at %08x: code does not match the expected entry bytes\n", e->name, e->addr);
            continue;
        }
        /* Stub: push i; call hle_entry_common; add esp,4; ret argbytes */
        uint8_t *st = stubs + i * 16;
        st[0] = 0x68; memcpy(st + 1, &i, 4);
        int32_t rel = (int32_t)((uintptr_t)hle_entry_common - (uintptr_t)(st + 10));
        st[5] = 0xE8; memcpy(st + 6, &rel, 4);
        st[10] = 0x83; st[11] = 0xC4; st[12] = 0x04;
        st[13] = 0xC2; st[14] = e->argbytes & 0xFF; st[15] = e->argbytes >> 8;
        rel = (int32_t)((uintptr_t)st - (uintptr_t)(p + 5));
        p[0] = 0xE9; memcpy(p + 1, &rel, 4);
        patched++;
    }
    printf("[hle] audio: %d of %d XACT/DirectSound entry points replaced\n", patched, NENTRIES);
    return patched;
}

void hle_audio_summary(void) {
    uint32_t total = 0;
    char buf[2048];
    int len = 0;
    for (int i = 0; i < NENTRIES; i++) {
        uint32_t c = __atomic_load_n(&entries[i].calls, __ATOMIC_SEQ_CST);
        total += c;
        if (c && len < (int)sizeof buf - 80) len += snprintf(buf + len, sizeof buf - len, " %s=%u", entries[i].name, c);
    }
    buf[len] = 0;
    printf("[hle] audio calls: %u total;%s\n", total, buf);
    printf("[hle] xact controls: %s, %u set, %u unmatched, %u global; %u category pauses/resumes\n", xact_controls ? "on" : "off",
           ctl_sets, ctl_unmatched, ctl_global, pause_calls);
}

void hle_audio_i3dl2_summary(void) {
    printf("[i3dl2] summary: listener %s; velocity calls listener %u (%u nonzero, max %.2f), sources %u (%u nonzero, max "
           "%.2f); source orientation calls %u, source mix-bin calls %u\n",
           i3dl2_set ? "set" : "never set", vel_calls[0], vel_nonzero[0], vel_max[0], vel_calls[1], vel_nonzero[1], vel_max[1],
           orient_calls, srcmix_calls);
}

/* ---- Mod music channel (hle_audio.h, src/hle_modmenu.c) ---- */
void (*hle_audio_music_tick)(void);
#define MUSIC_SLOTS 8
static HleObj *music_slot[MUSIC_SLOTS];

int hle_audio_music_valid(uint32_t cue) {
    return music_bank && music_bank->sb_ok && cue < (uint32_t)music_bank->sb.cues;
}

int hle_audio_music_start(uint32_t cue, int loop, int on_radio, float level) {
    if (!hle_audio_music_valid(cue)) return 0;
    int id = 0;
    for (int i = 0; i < MUSIC_SLOTS && !id; i++)
        if (!music_slot[i]) id = i + 1;
    if (!id) return 0;
    HleObj *c = obj_new(OBJ_CUE);
    if (!c) return 0;
    c->bank = music_bank;
    c->index = cue;
    c->source = on_radio ? music_radio_source : 0;   /* on the game's radio: heard where it stands */
    c->state = CUE_PREPARED;
    c->mod_owned = 1;
    c->mod_level = level;
    audio_lock();
    cue_build(c);
    for (int i = 0; i < c->nvoices; i++)
        if (loop) c->rd[i]->loops = -1;
    c->next = cues;
    cues = c;
    audio_unlock();
    if (on_radio && c->source) cue_set_control(c, "V", 0.72f, 0, 0);   /* the level the game plays its radio songs at */
    cue_refresh(c);
    music_slot[id - 1] = c;
    cue_play(c);
    xlog("mod music %d: cue index %x %s%s level %.2f", id, cue, loop ? "looping" : "once", c->source ? " on the radio's source" : "", level);
    return id;
}

static HleObj *music_get(int id) { return id >= 1 && id <= MUSIC_SLOTS ? music_slot[id - 1] : NULL; }

void hle_audio_music_level(int id, float level) {
    HleObj *c = music_get(id);
    if (!c || c->mod_level == level) return;
    audio_lock();
    c->mod_level = level;
    if (c->state == CUE_PLAYING) cue_refresh(c);
    audio_unlock();
}

int hle_audio_music_alive(int id) {
    HleObj *c = music_get(id);
    return c && c->state == CUE_PLAYING;
}

void hle_audio_music_stop(int id) {
    HleObj *c = music_get(id);
    if (!c) return;
    music_slot[id - 1] = NULL;
    cue_stop(c);
    xlog("mod music %d: stopped (cue index %x)", id, c->index);
}

void hle_audio_music_mute_set(const uint32_t *cue, int n) {
    audio_lock();
    music_radio_source = 0;   /* a new set (a new level): the radio is found again from its next song */
    memset(music_muted, 0, sizeof music_muted);
    for (int i = 0; i < n; i++)
        if (cue[i] < MUSIC_MUTE_CUES) music_muted[cue[i] >> 3] |= (uint8_t)(1u << (cue[i] & 7));
    audio_unlock();
}

void hle_audio_music_game_level(float level) {
    if (level == music_game_level) return;
    audio_lock();
    music_game_level = level;
    for (HleObj *c = cues; c; c = c->next)
        if (!c->mod_owned && music_is_muted(c->index) && c->state == CUE_PLAYING) cue_refresh(c);
    audio_unlock();
}
