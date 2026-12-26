// Times of the ASTC decoder on the GPU: a timestamp before and after each upload, and before and after the dispatches of
// each of its steps. The uploads finish in the order they were recorded, so theirs wait in a queue, and later uploads
// read what has arrived. Read queries are reset by the host, which needs hostQueryReset.
#include "vk_astc_time.h"

#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"

enum { PAIRS = 256, UPLOADS = 64, MOST = 12 };   // PAIRS: of queries; MOST: the largest side of a block

typedef struct {
    uint32_t first, steps;     // its pairs: one for the upload, then one for each step
    uint32_t bw, bh, w, h, regions;
    int missing;               // steps without a pair
} Upload;

static PlatMutex lock = PLAT_MUTEX_INIT;
static struct {
    int asked, on;             // on: by the setting or vk_astc_time_enable
    VkDevice dev;              // the pool's
    VkQueryPool pool;
    double us;                 // of a tick
    uint64_t mask;             // of a timestamp's valid bits
    uint32_t pair_in, pair_out, up_in, up_out;   // these only count up; the place is the rest of the division by the size
    int open, stepping;        // an upload, a step of it
    uint64_t texels[PAIRS];
    Upload up[UPLOADS];
} T;
typedef struct { uint64_t texels, steps; double us; } Total;
static Total total[MOST + 1][MOST + 1];
static struct { Upload up; uint64_t texels; double us, all; } largest;

static int make_pool(VkCtx *c) {
    VkPhysicalDeviceVulkan12Features can = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceFeatures2 ask = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &can};
    vkGetPhysicalDeviceFeatures2(c->phys, &ask);
    VkQueueFamilyProperties family[32];
    uint32_t n = 32;
    vkGetPhysicalDeviceQueueFamilyProperties(c->phys, &n, family);
    const uint32_t bits = c->gfx_family < n ? family[c->gfx_family].timestampValidBits : 0;
    const VkQueryPoolCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_TIMESTAMP,
                                      .queryCount = 2 * PAIRS};
    if (!can.hostQueryReset || !bits || vkCreateQueryPool(c->device, &ci, NULL, &T.pool) != VK_SUCCESS) return 0;
    vkResetQueryPool(c->device, T.pool, 0, 2 * PAIRS);
    T.dev = c->device;
    T.us = c->props.limits.timestampPeriod / 1e3;
    T.mask = bits >= 64 ? ~0ull : (1ull << bits) - 1;
    T.pair_in = T.pair_out = T.up_in = T.up_out = 0;
    return 1;
}

// The time between a pair's two timestamps; -1: not there yet.
static double read_pair(uint32_t pair) {
    uint64_t v[2][2];   // the value, whether it is there
    if (vkGetQueryPoolResults(T.dev, T.pool, 2 * (pair % PAIRS), 2, sizeof v, v, sizeof v[0],
                              VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT) != VK_SUCCESS || !v[0][1] || !v[1][1])
        return -1;
    return (double)((v[1][0] - v[0][0]) & T.mask) * T.us;
}

static double rate(double us, uint64_t texels) { return us * 1e6 / (double)texels; }

static void collect(VkCtx *c) {   // under the lock
    if (T.dev != c->device) return;
    while (T.up_out != T.up_in) {
        const Upload *u = &T.up[T.up_out % UPLOADS];
        const double all = read_pair(u->first);
        if (all < 0) return;    // nor anything after it, if only because it is still being recorded
        Total mine = {0};
        for (uint32_t s = 1; s <= u->steps; s++) {
            const double us = read_pair(u->first + s);
            if (us >= 0) mine.us += us, mine.texels += T.texels[(u->first + s) % PAIRS], mine.steps++;
        }
        Total *t = &total[u->bw][u->bh];
        t->us += mine.us, t->texels += mine.texels, t->steps += mine.steps;
        if (!u->missing && mine.texels > largest.texels) {
            largest.up = *u, largest.texels = mine.texels, largest.us = mine.us, largest.all = all;
            rt_log("vk: ASTC time: largest decode so far %.2f M texels (%ux%u; %u regions, the first %ux%u; %u scratch chunks): "
                   "dispatches %.0f us of GPU time (%.0f us per M texel), %.0f us with the copies", (double)mine.texels / 1e6, u->bw, u->bh,
                   u->regions, u->w, u->h, u->steps, mine.us, rate(mine.us, mine.texels), all);
        }
        for (uint32_t s = 0; s <= u->steps; s++) vkResetQueryPool(T.dev, T.pool, 2 * ((u->first + s) % PAIRS), 2);
        T.pair_out = u->first + u->steps + 1;
        T.up_out++;
    }
}

static void stamp(VkCommandBuffer cb, uint32_t pair, uint32_t end) {
    vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, T.pool, 2 * (pair % PAIRS) + end);
}

void astc_time_open(VkCommandBuffer cb, uint32_t bw, uint32_t bh, const VkAstcRegion *rg, int regions) {
    VkCtx *c = vk_ctx();
    plat_mutex_lock(&lock);
    if (!T.asked) {
        const char *said = cfg_get("TOTK_ASTC_TIME");   // not one of the settings with a default (cfg.c)
        T.asked = 1, T.on = said && *said && *said != '0';
    }
    if (T.on && T.dev != c->device && !make_pool(c)) {
        T.on = 0;
        rt_log("vk: TOTK_ASTC_TIME: no hostQueryReset or no timestamps on the queue; ASTC decodes not timed");
    }
    if (T.on) {
        collect(c);
        if (T.up_in - T.up_out < UPLOADS && T.pair_in - T.pair_out < PAIRS) {
            T.up[T.up_in++ % UPLOADS] = (Upload){.first = T.pair_in, .bw = bw, .bh = bh, .w = rg->w, .h = rg->h, .regions = (uint32_t)regions};
            stamp(cb, T.pair_in++, 0);
            T.open = 1;
        }
    }
    plat_mutex_unlock(&lock);
}

void astc_time_step(VkCommandBuffer cb, uint64_t texels) {
    plat_mutex_lock(&lock);
    if (T.open) {
        Upload *u = &T.up[(T.up_in - 1) % UPLOADS];
        if (T.pair_in - T.pair_out < PAIRS) {
            T.texels[T.pair_in % PAIRS] = texels;
            stamp(cb, T.pair_in++, 0);
            u->steps++;
            T.stepping = 1;
        } else u->missing = 1;
    }
    plat_mutex_unlock(&lock);
}

void astc_time_step_end(VkCommandBuffer cb) {
    plat_mutex_lock(&lock);
    if (T.stepping) stamp(cb, T.pair_in - 1, 1);
    T.stepping = 0;
    plat_mutex_unlock(&lock);
}

void astc_time_close(VkCommandBuffer cb) {
    plat_mutex_lock(&lock);
    if (T.open) stamp(cb, T.up[(T.up_in - 1) % UPLOADS].first, 1);
    T.open = 0;
    plat_mutex_unlock(&lock);
}

void vk_astc_time_enable(int on) {
    plat_mutex_lock(&lock);
    T.asked = 1, T.on = on;
    plat_mutex_unlock(&lock);
}

int vk_astc_time_get(uint32_t bw, uint32_t bh, uint64_t *texels, uint64_t *calls, double *us) {
    VkCtx *c = vk_ctx();
    if (!c || bw > MOST || bh > MOST) return 0;
    plat_mutex_lock(&lock);
    collect(c);
    const Total *t = &total[bw][bh];
    *texels = t->texels, *calls = t->steps, *us = t->us;
    plat_mutex_unlock(&lock);
    return 1;
}

void vk_astc_time_summary(void) {
    VkCtx *c = vk_ctx();
    if (!c) return;
    plat_mutex_lock(&lock);
    if (T.on) {
        collect(c);
        for (int w = 0; w <= MOST; w++)
            for (int h = 0; h <= MOST; h++) {
                const Total *t = &total[w][h];
                if (t->steps)
                    rt_log("vk: ASTC time: %dx%d: %llu dispatch batches, %.2f M texels, %.0f us GPU (%.0f us per M texel)", w, h,
                           (unsigned long long)t->steps, (double)t->texels / 1e6, t->us, rate(t->us, t->texels));
            }
        if (largest.texels)
            rt_log("vk: ASTC time: largest decode %.2f M texels (%ux%u): dispatches %.0f us GPU, %.0f us with the copies",
                   (double)largest.texels / 1e6, largest.up.bw, largest.up.bh, largest.us, largest.all);
    }
    plat_mutex_unlock(&lock);
}

void astc_time_release(void) {
    VkCtx *c = vk_ctx();
    plat_mutex_lock(&lock);
    if (c && T.dev == c->device && T.pool) vkDestroyQueryPool(T.dev, T.pool, NULL);
    T.dev = VK_NULL_HANDLE, T.pool = VK_NULL_HANDLE;
    T.open = T.stepping = 0;
    plat_mutex_unlock(&lock);
}
