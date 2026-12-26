// One more frame in flight without shadow storage (vk_ahead.h): which measures are on, and what the frame wait has to wait
// for all the same.
#include "vk_ahead.h"

#include <stddef.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "nvn_api.h"
#include "vk.h"

VkAheadGuards vk_ahead_g;
int vk_ahead_on;

static uint64_t samples_by;             // the newest submission that reports samples passed
static uint64_t for_targets, for_samples;       // so often the wait was longer

void vk_ahead_init(void) {
    static const struct { const char *knob, *usual; size_t at; } guards[] = {
        {"SYNC_AHEAD_MSYNC", "1", offsetof(VkAheadGuards, msync)},     {"SYNC_AHEAD_WBMERGE", "1", offsetof(VkAheadGuards, wbmerge)},
        {"SYNC_AHEAD_DESWZ", "1", offsetof(VkAheadGuards, deswz)},     {"SYNC_AHEAD_READS", "1", offsetof(VkAheadGuards, reads)},
        {"SYNC_AHEAD_ONESHOT", "1", offsetof(VkAheadGuards, oneshot)}, {"SYNC_AHEAD_PARTS", "1", offsetof(VkAheadGuards, parts)},
        {"SYNC_AHEAD_MASK", "1", offsetof(VkAheadGuards, mask)},
        // TotK asks for samples and looks at them two updates later (1.2.1 f_70010c3298 counts a query's state up once an
        // update, and reads in the last). By then even a late wait has covered them.
        {"SYNC_AHEAD_QUERIES", "0", offsetof(VkAheadGuards, queries)}};
    const int only_check = !strcmp(cfg_value("TOTK_SYNC_AHEAD"), "check");
    vk_ahead_g = (VkAheadGuards){.lag = !only_check && !vk_mem_shadow_on() && nvn_sync_ahead_on()};
    if (vk_ahead_g.lag) {
        char off[256] = "";
        for (size_t i = 0; i < sizeof guards / sizeof *guards; i++) {
            int on = rt_knob(guards[i].knob, guards[i].usual);
            memcpy((char *)&vk_ahead_g + guards[i].at, &on, sizeof on);
            if (!on) strcat(strcat(off, off[0] ? ", TOTK_" : "; off: TOTK_"), guards[i].knob);
        }
        rt_log("sync-ahead: the game runs a frame ahead on its own memory (no shadow storage), memory %s%s", vk_mirror_on ? "mirror" : "import", off);
    }
    vk_ahead_on = only_check || (vk_ahead_g.lag && rt_knob("SYNC_AHEAD_CHECK", "0"));
    if (vk_ahead_on) vk_ahead_check_start();
}

void vk_ahead_query(uint64_t value) {
    uint64_t was = __atomic_load_n(&samples_by, __ATOMIC_RELAXED);
    while (was < value && !__atomic_compare_exchange_n(&samples_by, &was, value, 1, __ATOMIC_RELEASE, __ATOMIC_RELAXED)) {}
}

uint64_t vk_ahead_oneshot(uint64_t sure, uint64_t asked) {
    uint64_t need = 0;
    if (vk_ahead_g.queries) {
        uint64_t v = __atomic_load_n(&samples_by, __ATOMIC_ACQUIRE);
        if (v > sure && v <= asked && v > vk_sync_fence_done()) need = v, for_samples++;
    }
    if (vk_ahead_g.oneshot && need < asked) {
        uint64_t v = vk_texture_oneshot(need ? need : sure, asked);
        if (v) need = v, for_targets++;
    }
    return need;
}

void vk_ahead_log_guards(void) {
    if (!vk_ahead_g.lag) return;
    vk_mem_ahead_log();
    rt_log("sync-ahead: the frame wait lasted longer for a small target %llu times, for samples passed %llu times", (unsigned long long)for_targets,
           (unsigned long long)for_samples);
}
