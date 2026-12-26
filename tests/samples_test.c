// Runs runtime/vk_samples.c against a model of the query pool: several contexts count draws at the same time, the completion
// thread reads them later in order, and every report must hold the samples drawn since the last reset.
//     clang <flags of a runtime file> tests/samples_test.c runtime/vk_samples.c -o t && ./t
#include "vk_samples.h"
#include "host.h"
#include "vk.h"
#include "vk_report.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("line %d: %s\n", __LINE__, #c); fflush(stdout); _Exit(1); } } while (0)
static uint32_t seed = 9;
static uint32_t rnd(uint32_t n) { seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5; return seed % n; }

static VkCtx ctx;
VkCtx *vk_ctx(void) { return &ctx; }
void rt_fatal(const char *f, ...) { printf("fatal: %s\n", f); fflush(stdout); _Exit(2); }
void rt_log(const char *f, ...) { (void)f; }
uint64_t kern_now_ns(void) { return 0; }
void vk_wait_note(int w, uint64_t n) { (void)w, (void)n; }
void vk_device_fault_report(VkResult r) { (void)r; }

// ---- the device
enum { NQ = 1 << 14, CTX = 4 };
static struct { uint64_t v; uint8_t state, lost; } q[NQ];   // state: 0 reset, 1 runs, 2 ended
static uint32_t pool_size, used;
static int able = 1;
static int on_cb[CTX + 1];       // the query that runs in a command buffer + 1
void vkGetPhysicalDeviceFeatures2(VkPhysicalDevice p, VkPhysicalDeviceFeatures2 *f) {
    (void)p;
    ((VkPhysicalDeviceVulkan12Features *)f->pNext)->hostQueryReset = (VkBool32)able;
    f->features.occlusionQueryPrecise = 1;
}
VkResult vkCreateQueryPool(VkDevice d, const VkQueryPoolCreateInfo *c, const VkAllocationCallbacks *a, VkQueryPool *p) {
    (void)d, (void)a;
    CHECK(c->queryType == VK_QUERY_TYPE_OCCLUSION && c->queryCount <= NQ);
    pool_size = c->queryCount;
    for (uint32_t i = 0; i < pool_size; i++) q[i].state = 3;   // must be reset before the first use
    *p = (VkQueryPool)5;
    return VK_SUCCESS;
}
void vkDestroyQueryPool(VkDevice d, VkQueryPool p, const VkAllocationCallbacks *a) { (void)d, (void)a; CHECK(p == (VkQueryPool)5); }
void vkResetQueryPool(VkDevice d, VkQueryPool p, uint32_t at, uint32_t n) {
    (void)d, (void)p;
    CHECK(at + n <= pool_size);
    for (uint32_t i = at; i < at + n; i++) {
        CHECK(q[i].state != 1);
        used -= q[i].state == 2;
        q[i].state = 0;
    }
}
void vkCmdBeginQuery(VkCommandBuffer c, VkQueryPool p, uint32_t i, VkQueryControlFlags f) {
    (void)p;
    CHECK(i < pool_size && !q[i].state && f == VK_QUERY_CONTROL_PRECISE_BIT && !on_cb[(uintptr_t)c]);
    q[i].state = 1, q[i].v = 0, q[i].lost = !rnd(40), used++;
    on_cb[(uintptr_t)c] = (int)i + 1;
}
void vkCmdEndQuery(VkCommandBuffer c, VkQueryPool p, uint32_t i) {
    (void)p;
    CHECK(q[i].state == 1 && on_cb[(uintptr_t)c] == (int)i + 1);
    q[i].state = 2, on_cb[(uintptr_t)c] = 0;
}
VkResult vkGetQueryPoolResults(VkDevice d, VkQueryPool p, uint32_t at, uint32_t n, size_t size, void *out, VkDeviceSize stride, VkQueryResultFlags f) {
    (void)d, (void)p;
    CHECK(f == (VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT) && n && size >= n * stride && stride == 16);
    VkResult r = VK_SUCCESS;
    for (uint32_t i = 0; i < n; i++) {
        CHECK(q[at + i].state == 2);
        uint64_t *o = (uint64_t *)out + 2 * i;
        o[0] = q[at + i].lost ? 12345 : q[at + i].v, o[1] = !q[at + i].lost;
        if (q[at + i].lost) r = VK_NOT_READY;
    }
    return r;
}

// ---- the completion thread, and what a report must hold
typedef struct { uint64_t fence; void (*fn)(void *); void *arg; } Later;
static struct { Later l[1 << 16]; int n; } lists[CTX], queue, *to = &queue;
void vk_completion_add(uint64_t fence, void (*fn)(void *), void *arg) { CHECK(to->n < 1 << 16); to->l[to->n++] = (Later){fence, fn, arg}; }
static uint64_t want[1 << 16], reports, lost_draws;
static int nwant, at_want;
void vkr_write(uint64_t addr, uint64_t count) {
    CHECK(at_want < nwant && addr);
    if (count != want[at_want]) printf("report %d: %llu, must be %llu\n", at_want, (unsigned long long)count, (unsigned long long)want[at_want]);
    CHECK(count == want[at_want]);
    at_want++, reports++;
}

int main(void) {
    able = 0;
    CHECK(!vkq_ready() && !vkq_ready());
    vkq_shutdown();
    able = 1;
    CHECK(vkq_ready() && pool_size >= 1024);

    VkSamplesMode m = {0};
    vkq_mode_reset(&m);
    CHECK(m.on);
    vkq_mode_report(&m);
    CHECK(!m.on);                 // pauses
    vkq_mode_reset(&m);
    CHECK(m.on && !m.reported);
    vkq_mode_report(&m), vkq_mode_report(&m);
    CHECK(m.on);                  // a running total: counts on
    vkq_mode_reset(&m), vkq_mode_report(&m);
    CHECK(m.on);

    static VkSamplesRun run[CTX];
    vkq_hand_over(&run[0], 1, VKQ_ADD, 0);
    CHECK(!queue.n);              // nothing to tell
    // Submissions of up to CTX chunks, recorded in turns; what each chunk hands over is worked out in the order of the chunks.
    uint64_t total = 0, most = 0;
    for (uint64_t fence = 1; fence < 4000; fence++) {
        int stuck = fence % 500 > 400;   // the GPU is far behind: the queries run out
        static struct { int what; uint64_t sum; int missed; } part[CTX][64];
        int np[CTX] = {0}, chunks = 1 + (int)rnd(CTX), ops[CTX], left = 0;
        for (int c = 0; c < chunks; c++) left += ops[c] = 1 + (int)rnd(stuck ? 120 : 20), part[c][0].sum = 0, part[c][0].missed = 0, lists[c].n = 0;
        while (left) {
            int c = (int)rnd((uint32_t)chunks);
            if (!ops[c]) continue;
            VkCommandBuffer cb = (VkCommandBuffer)(uintptr_t)(c + 1);
            VkSamplesRun *r = &run[c];
            ops[c]--, left--;
            to = (void *)&lists[c];
            uint32_t k = rnd(12);
            if (k < 8 || !ops[c] || np[c] == 62) {       // a pass with a few draws
                int took = vkq_begin(r, cb);
                CHECK(took == (r->running != 0) && took == (on_cb[c + 1] != 0));
                if (!took) part[c][np[c]].missed = 1, lost_draws++;
                else {
                    uint64_t v = rnd(3) ? rnd(100) : 0;
                    int i = on_cb[c + 1] - 1;
                    q[i].v += v;
                    part[c][np[c]].sum += q[i].lost ? 1 : v;
                }
                CHECK(vkq_end(r, cb) == took && !r->running && !on_cb[c + 1]);
            } else {
                int what = k < 10 ? VKQ_REPORT : k < 11 ? VKQ_RESET : VKQ_ADD;
                part[c][np[c]].what = what;
                vkq_hand_over(r, fence, what, 16);
                CHECK(!r->first && !r->last && !r->missed);
                np[c]++, part[c][np[c]].sum = 0, part[c][np[c]].missed = 0;
            }
        }
        for (int c = 0; c < chunks; c++) {
            to = (void *)&lists[c];
            part[c][np[c]++].what = VKQ_ADD;
            vkq_hand_over(&run[c], fence, VKQ_ADD, 0);
            to = (void *)&queue;
            for (int i = 0; i < lists[c].n; i++) vk_completion_add(lists[c].l[i].fence, lists[c].l[i].fn, lists[c].l[i].arg);
            for (int i = 0; i < np[c]; i++) {
                if (part[c][i].what == VKQ_RESET) { total = 0; continue; }
                total += part[c][i].sum;
                if (part[c][i].missed && !total) total = 1;
                if (part[c][i].what == VKQ_REPORT) want[nwant++] = total;
            }
        }
        if (used > most) most = used;
        if (stuck) continue;
        uint64_t done = fence - rnd(3);
        int i = 0;
        for (; i < queue.n && queue.l[i].fence <= done; i++) queue.l[i].fn(queue.l[i].arg);
        memmove(queue.l, queue.l + i, sizeof *queue.l * (size_t)(queue.n - i)), queue.n -= i;
        if (nwant > 60000) memmove(want, want + at_want, sizeof *want * (size_t)(nwant - at_want)), nwant -= at_want, at_want = 0;
    }
    for (int i = 0; i < queue.n; i++) queue.l[i].fn(queue.l[i].arg);
    CHECK(at_want == nwant && !used && most > pool_size / 4 && lost_draws > 100);
    // everything came back: the pool can be handed out whole again
    VkSamplesRun r = {0};
    for (uint32_t i = 0; i < pool_size; i++) CHECK(vkq_begin(&r, (VkCommandBuffer)1) && vkq_end(&r, (VkCommandBuffer)1));
    CHECK(!vkq_begin(&r, (VkCommandBuffer)1) && r.missed && !vkq_end(&r, (VkCommandBuffer)1));
    vkq_shutdown();
    printf("ok: %llu reports, %llu draws without a query\n", (unsigned long long)reports, (unsigned long long)lost_draws);
    return 0;
}
