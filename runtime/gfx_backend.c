// Which back end the NVN front end drives, and the counts of the run.
#include <string.h>

#include "gfx.h"
#include "host.h"
#include "nvn_api.h"

const GfxBackend *gfx_backend(void) {
    static int choice;   // 0 not made yet; every thread that makes it makes the same
    int c = __atomic_load_n(&choice, __ATOMIC_RELAXED);
    if (!c) {
        const char *gpu = rt_config()->gpu;
        c = gpu && strcmp(gpu, "null") == 0 ? 1 : 2;
        __atomic_store_n(&choice, c, __ATOMIC_RELAXED);
    }
    return c == 1 ? &gfx_null_backend : &gfx_vulkan_backend;
}

GfxStats gfx_counters;

GfxStats gfx_stats(void) {
    GfxStats now;
    // nothing but 64-bit counts, each added to by any thread
    _Static_assert(sizeof now % sizeof(uint64_t) == 0, "GfxStats holds something other than counts");
    for (size_t i = 0; i < sizeof now / sizeof(uint64_t); i++)
        ((uint64_t *)&now)[i] = __atomic_load_n((uint64_t *)&gfx_counters + i, __ATOMIC_RELAXED);
    return now;
}
