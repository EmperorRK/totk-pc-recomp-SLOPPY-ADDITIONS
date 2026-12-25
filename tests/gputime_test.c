// Runs runtime/vk_gputime.c with made-up clocks and a made-up GPU: parts of random length with random pauses, on timestamps
// that start over every few seconds. What it reports is compared with what the GPU did.
// clang <a runtime file's flags> tests/gputime_test.c runtime/vk_gputime.c <platform>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"
#include "vk.h"
#include "vk_gputime.h"
#undef vkCmdResetQueryPool
#undef vkCmdWriteTimestamp

#define CHECK(x) do { if (!(x)) { printf("%s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)
static uint32_t seed = 4711;
static uint32_t rnd(uint32_t n) { seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5; return seed % n; }

static uint64_t now = 5000000000ull;    // our clock, in ns
static int bits = 30, want = 1, no_pool, no_clock, logs, pools;
static double drift;                    // the GPU's clock runs so much faster
static const double period = 2.5;
uint64_t plat_now_ns(void) { return now; }
uint64_t plat_counter_hz(void) { return 10000000; }
static uint64_t tick_at(double ns) { return (uint64_t)(ns * (1 + drift) / period + 12345678901.0) & ((1ull << bits) - 1); }

static VkCtx ctx;
VkCtx *vk_ctx(void) { return &ctx; }
int perf_gpu_timing(void) { return want; }
void (*perf_gpu_stats)(PerfGpu *);
static uint64_t busy_told;
void perf_gpu_busy(uint64_t ns) { busy_told += ns; }
int vk_mem_vram(uint64_t *u, uint64_t *b, int *e) { *u = 1, *b = 2, *e = 1; return 1; }
void rt_log(const char *f, ...) { (void)f; logs++; }
void rt_fatal(const char *f, ...) { printf("fatal: %s\n", f); exit(1); }
void vkGetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice d, uint32_t *n, VkQueueFamilyProperties *q) {
    (void)d;
    if (q) q[0].timestampValidBits = 7, q[1].timestampValidBits = (uint32_t)bits;
    *n = 2;
}
static uint64_t at[4096];
static int written[4096];
VkResult vkCreateQueryPool(VkDevice d, const VkQueryPoolCreateInfo *i, const VkAllocationCallbacks *a, VkQueryPool *p) {
    (void)d, (void)a;
    CHECK(i->queryType == VK_QUERY_TYPE_TIMESTAMP && i->queryCount <= 4096);
    if (no_pool) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    *p = (VkQueryPool)1, pools++;
    return VK_SUCCESS;
}
void vkDestroyQueryPool(VkDevice d, VkQueryPool p, const VkAllocationCallbacks *a) { (void)d, (void)a; CHECK(p); pools--; }
static VkResult clocks(VkDevice d, uint32_t n, const VkCalibratedTimestampInfoKHR *i, uint64_t *v, uint64_t *off) {
    (void)d;
    CHECK(n == 2 && i[0].timeDomain == VK_TIME_DOMAIN_DEVICE_KHR);
    if (no_clock) return VK_ERROR_UNKNOWN;
    v[0] = tick_at((double)(now / 100 * 100)) | (bits < 40 ? 7ull << 40 : 0), v[1] = now / 100, *off = 0;
    return VK_SUCCESS;
}
static const char *asked;
PFN_vkVoidFunction vkGetDeviceProcAddr(VkDevice d, const char *n) { (void)d; asked = n; return (PFN_vkVoidFunction)clocks; }

// A command buffer is a number. The pairs of the ones that are open:
typedef struct { uint32_t reset, start, end; int done; } Cb;
static Cb cbs[64];
static Cb *of(VkCommandBuffer cb) { return &cbs[(uintptr_t)cb - 1]; }
void rc_vkCmdResetQueryPool(VkCommandBuffer cb, VkQueryPool p, uint32_t q, uint32_t n) { CHECK(p && n == 2); of(cb)->reset = q, written[q] = written[q + 1] = 0; }
void rc_vkCmdWriteTimestamp(VkCommandBuffer cb, VkPipelineStageFlagBits s, VkQueryPool p, uint32_t q) {
    CHECK(p);
    if (s == VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT) { CHECK(q == of(cb)->reset); of(cb)->start = q; }
    else { CHECK(s == VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT && q == of(cb)->start + 1); of(cb)->end = q; }
}
VkResult vkGetQueryPoolResults(VkDevice d, VkQueryPool p, uint32_t q, uint32_t n, size_t size, void *to, VkDeviceSize step, VkQueryResultFlags f) {
    (void)d, (void)p;
    CHECK(n == 2 && size == 16 && step == 8 && f == VK_QUERY_RESULT_64_BIT);
    if (!written[q] || !written[q + 1]) return VK_NOT_READY;
    ((uint64_t *)to)[0] = at[q] | (bits < 40 ? 5ull << 40 : 0), ((uint64_t *)to)[1] = at[q + 1];
    return VK_SUCCESS;
}
static struct { void (*fn)(void *); void *arg; } todo[4096];
static int ntodo;
void vk_completion_add(uint64_t value, void (*fn)(void *), void *arg) { CHECK(value == 42); todo[ntodo].fn = fn, todo[ntodo++].arg = arg; }
static void complete(void) { for (int i = 0; i < ntodo; i++) todo[i].fn(todo[i].arg); ntodo = 0; }

static double busy, idle, starved, queued, most, last;
static uint64_t gaps, parts;
static int near(double a, uint64_t b, double by) { return fabs(a - (double)b) <= by; }

static void compare(int compared, double by) {
    PerfGpu g;
    perf_gpu_stats(&g);
    CHECK(g.have_gpu && g.have_vram && g.vram_budget == 2 && g.have_idle == compared);
    if (g.gpu_parts != parts || !near(busy, g.gpu_ns, by) || (compared && (!near(idle, g.idle_ns, by) || !near(starved, g.starved_ns, by) || !near(queued, g.queued_ns, by))))
        printf("parts %llu/%llu busy %llu/%.0f idle %llu/%.0f starved %llu/%.0f queued %llu/%.0f\n", (unsigned long long)g.gpu_parts, (unsigned long long)parts, (unsigned long long)g.gpu_ns, busy,
               (unsigned long long)g.idle_ns, idle, (unsigned long long)g.starved_ns, starved, (unsigned long long)g.queued_ns, queued);
    CHECK(g.gpu_parts == parts && !g.gpu_missed && near(busy, g.gpu_ns, by) && busy_told == g.gpu_ns);
    if (compared) {
        CHECK(near(idle, g.idle_ns, by) && near(starved, g.starved_ns, by) && near(queued, g.queued_ns, by) && near(most, g.max_gap_ns, drift > 0 ? 12000 : 100));
        CHECK(g.idle_gaps + 2 >= gaps && g.idle_gaps <= gaps + 2);
        CHECK(fabs((double)vk_gpu_last_end_ns() - last) < (drift > 0 ? 12000 : 20));
    } else CHECK(!g.idle_ns && !g.starved_ns && !vk_gpu_last_end_ns());
    busy = idle = starved = queued = most = 0, gaps = parts = busy_told = 0;
}

// Some 20 s of random work: `together` command buffers a submission
static void play(int compared, double by) {
    double gpu = (double)now;           // the GPU is free from here on
    last = 0;
    for (int round = 0; round < 6; round++) {
        for (int s = 0; s < 400; s++) {
            VkCommandBuffer cb[4];
            int pair[4], n = 1 + (int)rnd(4);
            for (int i = 0; i < n; i++) cb[i] = (VkCommandBuffer)(uintptr_t)(1 + (s * 4 + i) % 8), pair[i] = vk_sync_ts_open(cb[i]);
            for (int i = 0; i < n; i++) CHECK(pair[i] >= 0);
            int empty = !rnd(5) ? (int)rnd((uint32_t)n) : -1;
            now += rnd(2000000);
            for (int i = 0; i < n; i++) if (i == empty) gt_drop(pair[i]); else vk_sync_ts_close(cb[i], pair[i], 42);
            now += rnd(3) ? rnd(100000) : rnd(9000000);
            double sent = (double)now;
            if (empty < 0) gt_sent(cb, (uint32_t)n);
            else for (int i = 0; i < n; i++) if (i != empty) gt_sent(&cb[i], 1);
            now += 100, gt_sent(cb, 0);
            for (int i = 0; i < n; i++) {
                if (i == empty) continue;
                double start = (gpu > sent ? gpu : sent) + rnd(3000), end = start + 1000 + rnd(3000000);
                if (last > 0 && !rnd(6) && last - 4000 > sent) start = last - 4000, end = start + 1000 + rnd(10000);       // two at a time
                Cb *b = of(cb[i]);
                at[b->start] = tick_at(start), at[b->end] = tick_at(end), written[b->start] = written[b->end] = 1;
                parts++;
                double from = start > last ? start : last;
                if (end > from) busy += end - from;
                if (last > 0 && start > last) {
                    double gap = start - last, late = sent - last;
                    idle += gap, starved += late <= 0 ? 0 : late < gap ? late : gap, gaps += gap > 500000;
                    if (gap > most) most = gap;
                }
                if (start > sent) queued += start - sent;
                if (end > last) last = end;
                if (end > gpu) gpu = end;
            }
            if ((double)now < gpu) now = (uint64_t)gpu + rnd(5000);
            if (rnd(4)) complete();
            if (ntodo > 100) complete();
        }
        complete();
        compare(compared, by);
    }
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    ctx.gfx_family = 1, ctx.props.limits.timestampPeriod = (float)period, ctx.has_calibrated = 2;
    want = 0, gt_wanted(&ctx);
    CHECK(!pools && vk_sync_ts_open((VkCommandBuffer)1) == -1);
    want = 1;
    CHECK(vk_sync_ts_open((VkCommandBuffer)1) == -1);
    vk_sync_ts_close((VkCommandBuffer)1, -1, 42), gt_drop(-1);
    gt_wanted(&ctx), gt_wanted(&ctx);
    CHECK(pools == 1 && !logs);
    play(1, 4000);
    CHECK(!strcmp(asked, "vkGetCalibratedTimestampsKHR"));
    want = 0;
    CHECK(vk_sync_ts_open((VkCommandBuffer)1) == -1);
    want = 1;
    gt_stop(&ctx);
    CHECK(!pools && !perf_gpu_stats);

    // The clocks drift apart; a new device, the old extension
    drift = 0.00004, ctx.has_calibrated = 1, gt_wanted(&ctx), play(1, 10e6);
    CHECK(!strcmp(asked, "vkGetCalibratedTimestampsEXT"));
    gt_stop(&ctx), drift = 0;
    // No comparing: only how long it works
    no_clock = 1, gt_wanted(&ctx), play(0, 4000);
    CHECK(logs == 1 && !ctx.has_calibrated);
    gt_stop(&ctx);

    // More at once than there are pairs, and results that are missing
    PerfGpu g;
    gt_wanted(&ctx);
    int got = 0;
    for (int i = 0; i < 1100; i++) {
        int p = vk_sync_ts_open((VkCommandBuffer)1);
        got += p >= 0;
        if (p >= 0) vk_sync_ts_close((VkCommandBuffer)1, p, 42);
    }
    CHECK(got == 1024);
    complete(), perf_gpu_stats(&g);
    CHECK(!g.gpu_parts && g.gpu_missed == 1100 && vk_sync_ts_open((VkCommandBuffer)1) >= 0);
    gt_stop(&ctx);
    no_pool = 1, logs = 0, gt_wanted(&ctx), gt_wanted(&ctx);
    perf_gpu_stats(&g);
    CHECK(logs == 1 && !g.have_gpu && g.have_vram && vk_sync_ts_open((VkCommandBuffer)1) == -1);
    gt_stop(&ctx), no_pool = 0, bits = 0, gt_wanted(&ctx);
    CHECK(logs == 2 && !pools);
    puts("gputime_test: ok");
    return 0;
}
