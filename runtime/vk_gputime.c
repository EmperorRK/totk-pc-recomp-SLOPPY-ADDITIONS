#include "vk_gputime.h"

#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"

enum { PAIRS = 1024, LATEST = 64 };
enum { UNASKED, ON, NEVER };            // NEVER: this GPU cannot

typedef struct {
    int taken;                          // until the thread of the completion callbacks has read it
    VkCommandBuffer cb;
    uint64_t sent;                      // when it went to the queue; 0: not known yet
} Pair;
static Pair pair[PAIRS];
static uint32_t next;
static VkQueryPool pool;
static int state;
static double tick_ns;
static uint64_t ticks;                  // the bits that a timestamp has

// The completion thread's: a moment on both clocks, and how far the GPU was last. The GPU's clock starts over after a while,
// where a timestamp is short (36 bits of 52 ns are an hour), so a tick is only ever compared with one nearby.
static uint64_t base_tick;
static double base_ns, last_end;
static uint64_t asked;                  // when the two clocks were compared last
static int based, compared;

static PlatMutex lock = PLAT_MUTEX_INIT;
static PerfGpu sums;

static void missed(void) {
    plat_mutex_lock(&lock);
    sums.gpu_missed++;
    plat_mutex_unlock(&lock);
}

static void report(PerfGpu *g) {
    plat_mutex_lock(&lock);
    *g = sums, sums = (PerfGpu){0};
    plat_mutex_unlock(&lock);
    g->have_gpu = __atomic_load_n(&state, __ATOMIC_ACQUIRE) == ON, g->have_idle = __atomic_load_n(&compared, __ATOMIC_RELAXED);
    g->have_vram = vk_mem_vram(&g->vram_used, &g->vram_budget, &g->vram_exact);
}

void gt_wanted(VkCtx *c) {
    perf_gpu_stats = report;
    if (state != UNASKED || !perf_gpu_timing()) return;
    uint32_t n = 0, bits = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(c->phys, &n, NULL);
    VkQueueFamilyProperties *of = calloc(n + 1, sizeof *of);
    if (of) {
        vkGetPhysicalDeviceQueueFamilyProperties(c->phys, &n, of);
        if (c->gfx_family < n) bits = of[c->gfx_family].timestampValidBits;
        free(of);
    }
    tick_ns = c->props.limits.timestampPeriod;
    ticks = bits >= 64 ? UINT64_MAX : (1ull << bits) - 1;
    VkQueryPoolCreateInfo qi = {.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = 2 * PAIRS};
    int can = bits && tick_ns > 0 && vkCreateQueryPool(c->device, &qi, NULL, &pool) == VK_SUCCESS;
    if (!can) rt_log("vk: the GPU's time cannot be told: its queue has no timestamps (%u bits of %.3f ns)", bits, tick_ns);
    __atomic_store_n(&state, can ? ON : NEVER, __ATOMIC_RELEASE);
}

// ---- recording, on any thread
int vk_sync_ts_open(VkCommandBuffer cb) {
    if (__atomic_load_n(&state, __ATOMIC_ACQUIRE) != ON || !perf_gpu_timing()) return -1;
    uint32_t i = __atomic_fetch_add(&next, 1, __ATOMIC_RELAXED) % PAIRS;
    if (__atomic_exchange_n(&pair[i].taken, 1, __ATOMIC_ACQUIRE)) { missed(); return -1; }
    __atomic_store_n(&pair[i].sent, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&pair[i].cb, cb, __ATOMIC_RELEASE);
    vkCmdResetQueryPool(cb, pool, 2 * i, 2);
    vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, pool, 2 * i);
    return (int)i;
}

void gt_drop(int i) {
    if (i < 0) return;
    __atomic_store_n(&pair[i].cb, VK_NULL_HANDLE, __ATOMIC_RELAXED);
    __atomic_store_n(&pair[i].taken, 0, __ATOMIC_RELEASE);
}

void gt_sent(const VkCommandBuffer *cb, uint32_t n) {
    if (__atomic_load_n(&state, __ATOMIC_ACQUIRE) != ON) return;
    uint64_t now = plat_now_ns();
    uint32_t to = __atomic_load_n(&next, __ATOMIC_RELAXED);
    for (uint32_t k = 1; k <= LATEST; k++) {
        Pair *p = &pair[(to - k) % PAIRS];
        VkCommandBuffer of = __atomic_load_n(&p->cb, __ATOMIC_ACQUIRE);
        for (uint32_t i = 0; of && i < n; i++)
            if (cb[i] == of && !__atomic_load_n(&p->sent, __ATOMIC_RELAXED)) __atomic_store_n(&p->sent, now, __ATOMIC_RELAXED);
    }
}

// ---- reading, on the completion thread, in the order of the submissions
static double ns_of(uint64_t tick) {
    uint64_t on = (tick - base_tick) & ticks;
    return on > ticks / 2 ? base_ns - (double)((base_tick - tick) & ticks) * tick_ns : base_ns + (double)on * tick_ns;
}

// Every quarter of a second, as the two clocks drift apart.
static void compare_clocks(VkCtx *c) {
    static PFN_vkGetCalibratedTimestampsKHR ask;
    uint64_t now = plat_now_ns(), at[2], within;
    if (!c->has_calibrated || (compared && now - asked < 250000000)) return;
#ifdef _WIN32
    const VkTimeDomainKHR ours = VK_TIME_DOMAIN_QUERY_PERFORMANCE_COUNTER_KHR;          // the clock of plat_now_ns
#else
    const VkTimeDomainKHR ours = VK_TIME_DOMAIN_CLOCK_MONOTONIC_KHR;
#endif
    VkCalibratedTimestampInfoKHR of[2] = {{.sType = VK_STRUCTURE_TYPE_CALIBRATED_TIMESTAMP_INFO_KHR, .timeDomain = VK_TIME_DOMAIN_DEVICE_KHR},
                                          {.sType = VK_STRUCTURE_TYPE_CALIBRATED_TIMESTAMP_INFO_KHR, .timeDomain = ours}};
    ask = (PFN_vkGetCalibratedTimestampsKHR)vkGetDeviceProcAddr(c->device, c->has_calibrated == 2 ? "vkGetCalibratedTimestampsKHR" : "vkGetCalibratedTimestampsEXT");
    if (!ask || ask(c->device, 2, of, at, &within) != VK_SUCCESS) {
        if (compared) return;
        rt_log("vk: the GPU's clock cannot be compared with ours: no telling what the GPU idles for");
        c->has_calibrated = 0;
        return;
    }
    if (!compared) last_end = 0;        // that was on a clock of its own
    base_tick = at[0], base_ns = (double)at[1] * 1e9 / (double)plat_counter_hz(), asked = now, based = 1;
    __atomic_store_n(&compared, 1, __ATOMIC_RELAXED);
}

static void part_over(uint64_t first, uint64_t last, uint64_t sent) {
    if (!based) base_tick = first, based = 1;           // without a comparison any start will do
    double start = ns_of(first), end = ns_of(last), busy = end - (start > last_end || last_end == 0 ? start : last_end);
    if (end < start) { missed(); return; }
    plat_mutex_lock(&lock);
    sums.gpu_parts++;
    if (busy > 0) sums.gpu_ns += (uint64_t)busy;
    if (compared) {
        double gap = start - last_end, late = (double)sent - last_end;
        if (last_end > 0 && gap > 0) {
            sums.idle_ns += (uint64_t)gap;
            if (sent && late > 0) sums.starved_ns += (uint64_t)(late < gap ? late : gap);        // there was nothing to do yet
            sums.idle_gaps += gap > 500000;
            if (gap > (double)sums.max_gap_ns) sums.max_gap_ns = (uint64_t)gap;
        }
        if (sent && start > (double)sent) sums.queued_ns += (uint64_t)(start - (double)sent);
    }
    plat_mutex_unlock(&lock);
    if (busy > 0) perf_gpu_busy((uint64_t)busy);
    if (end > last_end) last_end = end;
    base_tick = last, base_ns = end;
}

static void read_pair(void *arg) {
    uint32_t i = (uint32_t)(uintptr_t)arg;
    VkCtx *c = vk_ctx();
    uint64_t at[2];
    if (vkGetQueryPoolResults(c->device, pool, 2 * i, 2, sizeof at, at, sizeof *at, VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
        compare_clocks(c);
        part_over(at[0], at[1], __atomic_load_n(&pair[i].sent, __ATOMIC_RELAXED));
    } else missed();
    gt_drop((int)i);
}

void vk_sync_ts_close(VkCommandBuffer cb, int i, uint64_t value) {
    if (i < 0) return;
    vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool, 2 * (uint32_t)i + 1);
    vk_completion_add(value, read_pair, (void *)(uintptr_t)i);
}

uint64_t vk_gpu_last_end_ns(void) { return compared ? (uint64_t)last_end : 0; }

void gt_stop(VkCtx *c) {
    perf_gpu_stats = NULL;
    if (state == ON) vkDestroyQueryPool(c->device, pool, NULL);
    pool = VK_NULL_HANDLE, state = UNASKED;
    memset(pair, 0, sizeof pair);
    last_end = base_ns = 0, based = compared = 0;
}
