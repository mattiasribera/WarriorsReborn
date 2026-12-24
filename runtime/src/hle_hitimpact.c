/* --hit-impact, the title's side (hle_hitimpact.h). */
#include "hle_hitimpact.h"
#include "cam_fx.h"
#include "hle_warp.h"
#include "platform.h"
#include <pthread.h>
#include <stdio.h>
#include <string.h>

#define STEP_COUNTER 0x005825fcu   /* ++ per 1/60 s step */

static pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;
static HitImpact pulse;
static float shake_scale = 1.0f;
static uint32_t n_level[3];

static uint32_t rd32(uint32_t a) { uint32_t v; memcpy(&v, (const void *)(uintptr_t)a, 4); return v; }

/* The title's thread, before the shake entry's first instruction: esp -> the return address, then this
 * call's arguments (who, level, flag). */
static void on_shake(WarpFrame *f) {
    const uint32_t ret = rd32(f->esp);
    if (ret != HITIMPACT_HIT_RETURN && ret != HITIMPACT_HURT_RETURN) return;   /* footfalls, landings: not a blow */
    const int level = (int)rd32(f->esp + 8);
    if (level < 1 || level > 3) return;
    pthread_mutex_lock(&mx);
    hit_impact_event(&pulse, level, rd32(STEP_COUNTER));
    n_level[level - 1]++;
    pthread_mutex_unlock(&mx);
}

int hle_hitimpact_install(int on, float camera_shake) {
    if (!on) return 0;
    static const uint8_t expect[HITIMPACT_SITE_LEN] = {0x56, 0x57, 0x8b, 0x7c, 0x24, 0x0c};
    if (memcmp((const void *)(uintptr_t)HITIMPACT_SITE, expect, sizeof expect)) {
        printf("[hit-impact] off: the title's bytes at %08x differ\n", HITIMPACT_SITE);
        return 0;
    }
    uint8_t *stub = plat_alloc_exec(WARP_STUB_MAX);
    if (!stub) return 0;
    warp_build_watch_stub(stub, (uint32_t)(uintptr_t)on_shake, expect, HITIMPACT_SITE_LEN, HITIMPACT_SITE + HITIMPACT_SITE_LEN);
    warp_write_jmp((uint8_t *)(uintptr_t)HITIMPACT_SITE, HITIMPACT_SITE, (uint32_t)(uintptr_t)stub, HITIMPACT_SITE_LEN);
    shake_scale = camera_shake;
    printf("[hit-impact] on: colour split and image jolt on strong blows (jolt x%.2f, --camera-shake)\n",
           camera_shake < 0 ? 0.0 : camera_shake > 1 ? 1.0 : (double)camera_shake);
    return 1;
}

void hle_hitimpact_frame(float *ca, float shake[2]) {
    pthread_mutex_lock(&mx);
    const HitImpact h = pulse;
    pthread_mutex_unlock(&mx);
    hit_impact_eval(&h, rd32(STEP_COUNTER), shake_scale, ca, shake);
}

void hle_hitimpact_stats(uint32_t out[3]) {
    pthread_mutex_lock(&mx);
    memcpy(out, n_level, sizeof n_level);
    pthread_mutex_unlock(&mx);
}
