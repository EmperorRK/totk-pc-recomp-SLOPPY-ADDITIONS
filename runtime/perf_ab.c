// Comparing two ways of doing something within one run (host.h rt_ab, rt_knob, RT_KNOB_ON), and a switch that is
// only there to be compared.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "perf_frame.h"
#include "platform/platform.h"

// ---- the A and B blocks
static int64_t block_us;       // 0: TOTK_AB is not set
static const char *order;      // which side each of four blocks is

static void blocks_read(void *unused) {
    (void)unused;
    const char *length = cfg_get("TOTK_AB"), *turn = cfg_get("TOTK_AB_ORDER");
    order = turn && !strcmp(turn, "baab") ? "baab" : "abba";
    block_us = length ? (int64_t)(atof(length) * 1e6) : 0;
    if (block_us) rt_log("perf: A/B blocks of %.1f s of world clock, order %s", block_us / 1e6, order);
}

int rt_ab(void) {
    static PlatOnce once = PLAT_ONCE_INIT;
    plat_once(&once, blocks_read, NULL);
    if (block_us <= 0) return 0;
    int64_t world = frame_step_world_us();   // negative before the world clock starts: A
    return world >= 0 && order[world / block_us % 4] == 'b';
}

int rt_knob(const char *name, const char *def) {
    char key[64];
    snprintf(key, sizeof key, "TOTK_%s", name);
    const char *v = cfg_get(key);
    if (!v || !*v) v = def;
    if (!strcmp(v, "ab")) return 2;
    return strcmp(v, "0") != 0;
}

// ---- TOTK_ONE_PER_CORE: the process keeps one logical processor of each core, so that two busy threads never share
// one. Off by default; Savage Wind Recomp measured +4 to 10% with it on an 8-core CPU.
void perf_one_per_core(void) {
    static int mode = -1, narrow;
    static uint64_t all, firsts;
    if (mode < 0) {
        mode = rt_knob("ONE_PER_CORE", "0");
        if (mode) {
            int cores = plat_cpu_cores(&all, &firsts);
            if (!firsts || firsts == all) mode = 0;   // unknown, or one thread per core already
            else rt_log("cpu: %d cores, %d logical processors: one per core%s", cores, __builtin_popcountll(all),
                        mode == 2 ? " in the B blocks" : "");
        }
    }
    int want = RT_KNOB_ON(mode);
    if (want == narrow) return;
    narrow = want;
    plat_process_affinity(want ? firsts : all);
}
