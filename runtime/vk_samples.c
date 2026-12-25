// Counts samples with occlusion queries: see vk_samples.h.
//
// Queries come in runs of RUN neighbours. A context takes a run when it needs a query, whichever thread it records on, and
// chains its runs; the completion thread reads a run with one call, resets it from the CPU (hostQueryReset) and gives it
// back. So the replay records no reset commands and no two threads share a run.
//
// When a count cannot be had it must err towards "visible", or the game drops something that is in sight: a draw without a
// query (all runs taken) and a query without a result after its fence count as one sample.
#include "vk_samples.h"

#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"
#include "vk.h"
#include "vk_report.h"

enum { RUN = 8, RUNS = 512 };
typedef struct { uint16_t next; uint8_t used; } Run;   // next: + 1, 0 none

static Run runs[RUNS];
static uint16_t free_runs;            // + 1
static PlatMutex free_lock = PLAT_MUTEX_INIT;
static VkQueryPool pool;
static VkQueryControlFlags exact;
static enum { UNKNOWN, YES, NO } state;   // the first reset or report asks, on the thread that replays or scans
static uint64_t count;                // completion thread: samples since the last reset

int vkq_ready(void) {
    if (state != UNKNOWN) return state == YES;
    state = NO;
    VkCtx *c = vk_ctx();
    // vk_device.c turns on whatever the device has
    VkPhysicalDeviceVulkan12Features f12 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceFeatures2 f = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &f12};
    vkGetPhysicalDeviceFeatures2(c->phys, &f);
    VkQueryPoolCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_OCCLUSION, .queryCount = RUN * RUNS};
    if (!f12.hostQueryReset || vkCreateQueryPool(c->device, &ci, NULL, &pool) != VK_SUCCESS) {
        rt_log("vk: samples-passed counters report 0: %s", f12.hostQueryReset ? "no query pool" : "the device lacks hostQueryReset");
        return 0;
    }
    vkResetQueryPool(c->device, pool, 0, RUN * RUNS);
    exact = f.features.occlusionQueryPrecise ? VK_QUERY_CONTROL_PRECISE_BIT : 0;
    for (int i = 0; i < RUNS; i++) runs[i] = (Run){.next = (uint16_t)(i + 1 < RUNS ? i + 2 : 0)};
    free_runs = 1;
    state = YES;
    return 1;
}

void vkq_mode_reset(VkSamplesMode *m) { m->on = 1, m->reported = 0; }

// Counting pauses until the next reset, so that only the test shapes cost queries and not every pass of the frame. A game that
// reads a running total shows itself by a second report without a reset; that one report lacks the draws in between.
void vkq_mode_report(VkSamplesMode *m) {
    if (m->reported && !m->always) {
        static volatile int32_t told;
        m->always = 1;
        if (!__atomic_exchange_n(&told, 1, __ATOMIC_RELAXED)) rt_log("vk: samples passed were reported twice without a reset: every draw counts from now on");
    }
    m->reported = 1;
    m->on = m->always;
}

int vkq_begin(VkSamplesRun *r, VkCommandBuffer cb) {
    if (!r->last || runs[r->last - 1].used == RUN) {
        plat_mutex_lock(&free_lock);
        uint16_t got = free_runs;
        if (got) free_runs = runs[got - 1].next;
        plat_mutex_unlock(&free_lock);
        if (!got) {
            static volatile int32_t told;
            if (!r->missed && !__atomic_exchange_n(&told, 1, __ATOMIC_RELAXED)) rt_log("vk: all occlusion queries are in use: draws count as visible");
            r->missed = 1;
            return 0;
        }
        runs[got - 1] = (Run){0};
        if (r->last) runs[r->last - 1].next = got; else r->first = got;
        r->last = got;
    }
    uint32_t query = (uint32_t)(r->last - 1) * RUN + runs[r->last - 1].used++;
    vkCmdBeginQuery(cb, pool, query, exact);
    r->running = (uint16_t)(query + 1);
    return 1;
}

int vkq_end(VkSamplesRun *r, VkCommandBuffer cb) {
    if (!r->running) return 0;
    vkCmdEndQuery(cb, pool, r->running - 1u);
    r->running = 0;
    return 1;
}

typedef struct { uint64_t addr; int what; VkSamplesRun r; } Part;

static uint64_t read_run(uint32_t i) {
    struct { uint64_t samples, there; } got[RUN] = {0};
    VkDevice dev = vk_ctx()->device;
    uint32_t n = runs[i].used, at = i * RUN;
    // no VK_QUERY_RESULT_WAIT_BIT: what is missing behind its fence never comes, and this thread runs everything the game waits for
    VkResult e = vkGetQueryPoolResults(dev, pool, at, n, sizeof got, got, sizeof got[0], VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    if (e != VK_SUCCESS && e != VK_NOT_READY) {
        vk_device_fault_report(e);
        rt_fatal("vk: reading occlusion queries failed (%d)", (int)e);
    }
    vkResetQueryPool(dev, pool, at, n);
    uint64_t sum = 0;
    for (uint32_t k = 0; k < n; k++) sum += got[k].there ? got[k].samples : 1;
    return sum;
}

static void part_done(void *arg) {
    Part *p = arg;
    if (p->what == VKQ_RESET) count = 0;
    uint64_t t = kern_now_ns(), sum = 0;
    for (uint32_t i = p->r.first; i; i = runs[i - 1].next) sum += read_run(i - 1);
    if (p->r.first) {
        plat_mutex_lock(&free_lock);
        runs[p->r.last - 1].next = free_runs;
        free_runs = p->r.first;
        plat_mutex_unlock(&free_lock);
        vk_wait_note(VKW_OQ_READ, kern_now_ns() - t);
    }
    if (p->what != VKQ_RESET) {
        count += sum;
        if (p->r.missed && !count) count = 1;
    }
    if (p->what == VKQ_REPORT && p->addr) {
        t = kern_now_ns();
        vkr_write(p->addr, count);
        vk_wait_note(VKW_OQ_WRITE, kern_now_ns() - t);
    }
    free(p);
}

void vkq_hand_over(VkSamplesRun *r, uint64_t fence, int what, uint64_t addr) {
    if (what == VKQ_ADD && !r->first && !r->missed) return;
    Part *p = malloc(sizeof *p);
    if (!p) rt_fatal("vk: out of memory");
    *p = (Part){addr, what, *r};
    *r = (VkSamplesRun){0};
    vk_completion_add(fence, part_done, p);
}

void vkq_shutdown(void) {
    if (state == YES) vkDestroyQueryPool(vk_ctx()->device, pool, NULL);
    pool = VK_NULL_HANDLE, state = UNKNOWN, count = 0;
}
