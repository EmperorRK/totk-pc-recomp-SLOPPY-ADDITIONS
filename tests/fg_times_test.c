// runtime/fg_times.c against a pretended GPU clock: which frames count, what the averages and the shares are.
#include "cfg.h"
#include "fg_times.h"
#include "host.h"
#include "vk.h"
#include "vk_fg.h"
#include "vk_rec.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void failed(int line, const char *c) { printf("line %d: %s\n", line, c); fflush(stdout); _Exit(1); }
#define CHECK(c) ((c) ? (void)0 : failed(__LINE__, #c))
static char logged[2][400];
static int lines, none, no_pool;
void rt_log(const char *f, ...) {
    va_list v;
    va_start(v, f), vsnprintf(logged[lines++ & 1], sizeof logged[0], f, v), va_end(v);
}
int rt_knob(const char *n, const char *d) { return CHECK(!strcmp(n, "FG_TIMES") && atoi(d) == 1), !none; }
static VkCtx ctx;
VkCtx *vk_ctx(void) { return &ctx; }

enum { ALL = 8 * FG_T_N };
static uint64_t at[ALL], tick = 1000;
static int there[ALL], pools, reads;
VKAPI_ATTR VkResult VKAPI_CALL vkCreateQueryPool(VkDevice d, const VkQueryPoolCreateInfo *i, const VkAllocationCallbacks *a, VkQueryPool *o) {
    (void)d, (void)a;
    CHECK(i->queryType == VK_QUERY_TYPE_TIMESTAMP && i->queryCount == ALL);
    if (no_pool) return *o = (VkQueryPool)(uintptr_t)666, VK_ERROR_OUT_OF_HOST_MEMORY;
    return pools++, *o = (VkQueryPool)(uintptr_t)7, VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyQueryPool(VkDevice d, VkQueryPool p, const VkAllocationCallbacks *a) { (void)d, (void)a; CHECK(p == (VkQueryPool)(uintptr_t)7), pools--; }
void rc_vkCmdResetQueryPool(VkCommandBuffer cb, VkQueryPool p, uint32_t first, uint32_t n) {
    CHECK(cb && p && n == FG_T_N && first % n == 0 && first + n <= ALL);
    memset(there + first, 0, n * sizeof *there);
}
void rc_vkCmdWriteTimestamp2(VkCommandBuffer cb, VkPipelineStageFlags2 s, VkQueryPool p, uint32_t q) {
    CHECK(cb && p && q < ALL && !there[q] && s == VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT);
    there[q] = 1, at[q] = tick;
}
VKAPI_ATTR VkResult VKAPI_CALL vkGetQueryPoolResults(VkDevice d, VkQueryPool p, uint32_t first, uint32_t n, size_t size, void *o, VkDeviceSize step, VkQueryResultFlags f) {
    (void)d;
    CHECK(p && n == FG_T_N && size == n * 8 && step == 8 && f == VK_QUERY_RESULT_64_BIT);
    for (uint32_t i = 0; i < n; i++) {
        CHECK(there[first + i]);        // Vulkan has no answer for a mark that was not made
        ((uint64_t *)o)[i] = at[first + i];
    }
    return reads++, VK_SUCCESS;
}

#define CB ((VkCommandBuffer)(uintptr_t)1)
static void frame(int marks, uint64_t us) {   // step i takes i + 1 thousand ticks of 10 ns
    for (int i = 0; i < marks; i++) tick += i & 1 ? 1000 * (uint64_t)(i / 2 + 1) : 50, vk_fg_mark(CB, i);
    if (us) vk_fg_cpu(us * 600), vk_fg_cpu(us * 400);
    fg_times_frame();
}
#define SAYS(n, text) CHECK(strstr(logged[(n) & 1], text))

int main(int argc, char **argv) {
    ctx.props.limits.timestampPeriod = 10;
    if (argc > 1) {                     // without a pool: nothing on the GPU, the rest is there
        if (!strcmp(argv[1], "off")) none = 1; else no_pool = 1;
        for (int i = 0; i < 20; i++) frame(FG_T_N, 100);
        fg_times_log(1);
        CHECK(lines == 1 && !pools && !reads);
        SAYS(0, "20 frames");
        fg_times_release();
        return puts("ok"), 0;
    }
    fg_times_log(1);
    CHECK(!lines);                      // nothing to say
    for (int i = 0; i < 8; i++) frame(i == 5 ? 6 : FG_T_N, 0);
    CHECK(!reads);
    for (int i = 0; i < 8; i++) frame(i & 1 ? 0 : FG_T_N, 0);   // each other frame has no marks at all: it takes no place in the ring
    CHECK(reads == 4);                  // eight later
    for (int i = 0; i < 4; i++) frame(FG_T_N, 0);
    CHECK(reads == 7);                  // the one with six marks is not asked for
    fg_times_log(0);
    CHECK(lines == 1);                  // no recording times were told
    SAYS(0, "motion 0.010 ms");
    SAYS(0, "AMD's preparation 0.020 ms");
    SAYS(0, "picture before the HUD 0.030 ms");
    SAYS(0, "optical flow and the frame 0.040 ms");
    SAYS(0, "(7 frames)");
    lines = 0, fg_times_log(0);
    CHECK(!lines);

    for (int i = 0; i < 98; i++) frame(0, i < 49 ? 130 : 50);
    frame(0, 1010), frame(0, 30000);
    fg_times_log(0);
    CHECK(lines == 1);
    SAYS(0, "last frames");
    SAYS(0, "half of the frames within 0.14 ms");   // 130 us is in the step up to 140
    SAYS(0, "99 of 100 within 1.02 ms");
    SAYS(0, "longest 30.00 ms");
    SAYS(0, "(100 frames)");
    frame(0, 30000), frame(0, 25000);
    lines = 0, fg_times_log(0);
    SAYS(0, "half of the frames within 30.00 ms");  // longer than the steps go: the longest
    lines = 0, fg_times_log(1);
    CHECK(lines == 2);
    SAYS(0, "(7 frames)");
    SAYS(1, "over the run");
    SAYS(1, "(102 frames)");
    lines = 0, fg_times_log(1);
    CHECK(lines == 2);                  // telling it does not forget the run
    for (int i = 0; i < 20; i++) frame(i == 9 ? 3 : FG_T_N, 0);   // a frame with less than the one eight before it had
    fg_times_release();
    CHECK(!pools);
    frame(FG_T_N, 0);
    CHECK(pools == 1);
    puts("ok");
}
