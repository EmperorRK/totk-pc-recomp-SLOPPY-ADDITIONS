// The pipeline cache's file (runtime/vk_pipecache.c) on a pretend driver whose cache can grow while it is read: what is
// loaded, what is written and when, and who waits for whom.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"
#include "vk_pipecache.h"

#define CHECK(x) ((x) ? (void)0 : (printf("line %d: %s\n", __LINE__, #x), fflush(stdout), exit(1)))
void rt_log(const char *f, ...) { (void)f; }
static int waited[64];
void vk_wait_note(int w, uint64_t ns) { (void)ns, waited[w]++; }

// ---- the driver: a cache holds a head and as many bytes as were built into it
static VkPipelineCacheHeaderVersionOne head = {.headerSize = 32, .headerVersion = VK_PIPELINE_CACHE_HEADER_VERSION_ONE, .vendorID = 5, .deviceID = 6, .pipelineCacheUUID = {7, 8}};
static size_t has;                      // bytes, 0: empty
static int live, refuse, grows, broken, creates, reads, slow;
static size_t given;
static volatile int32_t reading, building, both;
VkResult vkCreatePipelineCache(VkDevice d, const VkPipelineCacheCreateInfo *i, const VkAllocationCallbacks *a, VkPipelineCache *c) {
    (void)a, creates++;
    CHECK(d == (VkDevice)3 && !live && !i->initialDataSize == !i->pInitialData);
    if (refuse && (i->initialDataSize || refuse > 1)) return VK_ERROR_OUT_OF_HOST_MEMORY;
    if (i->initialDataSize) for (size_t n = sizeof head; n < i->initialDataSize; n++) CHECK(((const uint8_t *)i->pInitialData)[n] == (uint8_t)n);
    given = i->initialDataSize, has = given ? given : sizeof head, live = 1, *c = (VkPipelineCache)4;
    return VK_SUCCESS;
}
void vkDestroyPipelineCache(VkDevice d, VkPipelineCache c, const VkAllocationCallbacks *a) { (void)a; CHECK(d == (VkDevice)3 && c == (VkPipelineCache)4 && live), live = 0; }
VkResult vkGetPipelineCacheData(VkDevice d, VkPipelineCache c, size_t *n, void *data) {
    CHECK(d == (VkDevice)3 && c == (VkPipelineCache)4 && live);
    if (!data) return *n = has, broken ? VK_ERROR_OUT_OF_HOST_MEMORY : VK_SUCCESS;
    reads++, plat_xchg32(&reading, 1);
    if (building) plat_xchg32(&both, 1);
    if (slow) plat_sleep_ms((uint32_t)slow);
    has += (size_t)grows;
    size_t give = *n < has ? *n : has;
    for (size_t i = 0; i < give; i++) ((uint8_t *)data)[i] = i < sizeof head ? ((uint8_t *)&head)[i] : (uint8_t)i;
    plat_xchg32(&reading, 0);
    VkResult r = *n < has ? VK_INCOMPLETE : VK_SUCCESS;
    return *n = give, r;
}

static char file[600];
static VkCtx ctx;
static void reopen(int hold, int calm) { vkpc_close(), given = 99, creates = reads = 0, CHECK(vkpc_open(&ctx, file, hold, calm) == (VkPipelineCache)4); }
static int64_t filed(void) {            // the file's size; what it holds is whole
    uint64_t n = 0;
    uint8_t *d = plat_file_read(file, &n);
    for (uint64_t i = 0; i < n; i++) CHECK(d[i] == (i < sizeof head ? ((uint8_t *)&head)[i] : (uint8_t)i));
    return free(d), (int64_t)n;
}

static volatile int32_t in, go;
static void a_build(void *a) {
    (void)a;
    vkpc_enter(), plat_xchg32(&building, 1), plat_xchg32(&in, 1);
    while (!plat_add32(&go, 0)) plat_sleep_ms(1);
    CHECK(!reading || both), plat_xchg32(&building, 0), vkpc_leave();
}
static PlatThread *build(void) {
    in = go = both = 0;
    PlatThread *t = plat_thread_new(a_build, NULL, "build");
    while (!plat_add32(&in, 0)) plat_sleep_ms(1);
    return t;
}
static void built(PlatThread *t) { plat_xchg32(&go, 1), plat_thread_join(t); }
static void tick_40m(void *a) { (void)a, vkpc_tick(40 * 60000, 9); }
static void at_exit(void *a) { (void)a, vkpc_save(); }

int main(void) {
    const char *tmp = getenv("TEMP") ? getenv("TEMP") : "/tmp";
    snprintf(file, sizeof file, "%s/pipecache-test-%u.bin", tmp, plat_thread_id());
    ctx.device = (VkDevice)3, ctx.props.vendorID = 5, ctx.props.deviceID = 6, ctx.props.pipelineCacheUUID[0] = 7, ctx.props.pipelineCacheUUID[1] = 8;
    plat_file_delete(file);

    // written when it has grown, and only then; read back
    reopen(1, 1);
    CHECK(!given && creates == 1);
    has = 5000, vkpc_save();
    CHECK(filed() == 5000 && reads == 1);
    vkpc_save(), CHECK(reads == 1);
    has = 5001, vkpc_save(), CHECK(filed() == 5001 && reads == 2);
    reopen(1, 1), CHECK(given == 5001);
    vkpc_save(), CHECK(!reads);
    // another device's, driver's or version's, a stump, and one that the driver refuses
    for (int i = 0; i < 5; i++) {
        VkPipelineCacheHeaderVersionOne keep = head;
        if (i == 0) ctx.props.vendorID++;
        if (i == 1) ctx.props.deviceID++;
        if (i == 2) ctx.props.pipelineCacheUUID[15]++;
        if (i == 3) head.headerVersion = 2, has = 6000, vkpc_save(), head = keep;
        if (i == 4) plat_file_truncate(file, 20);
        reopen(1, 1), CHECK(!given && creates == 1);
        has = 5000, vkpc_save(), CHECK(filed() == 5000);
        ctx.props.vendorID = 5, ctx.props.deviceID = 6, ctx.props.pipelineCacheUUID[15] = 0;
    }
    vkpc_close(), refuse = 1, creates = 0, CHECK(vkpc_open(&ctx, file, 1, 1) && creates == 2 && !given);
    has = 4000, vkpc_save(), CHECK(filed() == 4000);
    vkpc_close(), refuse = 2, CHECK(!vkpc_open(&ctx, file, 1, 1)), vkpc_save(), vkpc_tick(0, 0), vkpc_tick(99999999, 5), refuse = 0;
    // no file wanted, and none that can be written: tried again the next time
    char keep[600];
    strcpy(keep, file), *file = 0, reopen(1, 1), has = 9000, vkpc_save(), CHECK(!reads);
    snprintf(file, sizeof file, "%s/none/at/all.bin", keep), reopen(1, 1), has = 9000, vkpc_save(), vkpc_save(), CHECK(reads == 2), strcpy(file, keep);
    reopen(1, 1), broken = 1, has = 9000, vkpc_save(), CHECK(!reads && filed() == 4000), broken = 0;

    // one that grows while it is read: a little is allowed for, more is tried again, and nothing cut short is written
    reopen(0, 0);
    vkpc_tick(0, 0), has = 16000, grows = 900, vkpc_tick(20000, 1), CHECK(reads == 1 && filed() == 16900);
    grows = 1100, has = 17000, vkpc_tick(40000, 2), CHECK(reads == 3 && filed() == 19200);    // 17000 and a 16th are too small, 18100 and a 16th are not
    grows = 100000, has++, vkpc_tick(60000, 3), CHECK(reads == 7 && filed() == 19200), grows = 0;

    // when: 20 s after the last one, if anything was built since
    reopen(0, 0), vkpc_tick(1000, 5);
    for (int s = 2; s <= 100; s++) {
        has += 10;
        int before = reads;
        vkpc_tick((uint64_t)s * 1000, s < 50 ? 6 : 7);
        CHECK(reads - before == (s == 21 || s == 50));
    }
    // calm: after 30 minutes and 3 quiet seconds, or 32 minutes
    for (int busy = 0; busy < 3; busy++) {            // 0: a while into the half hour, 1: always, 2: at the beginning only
        reopen(0, 1), has = 30000 + (size_t)busy * 1000000;
        uint64_t n = 0, start = 77777, at = 0;
        for (uint64_t t = 0; t < 2000000; t += 500) {
            if (busy == 2 ? t < 1000 : t < 1810000 || busy) n++;
            has++;
            int before = reads;
            vkpc_tick(start + t, n);
            if (reads != before) CHECK(!at), at = t;
        }
        CHECK(at == (busy == 2 ? 1800000 : busy ? 1920000 : 1812500));
    }

    // builds and copies. At exit it waits for the build, and later builds for the copy
    reopen(0, 1), has = 3000000;
    PlatThread *b = build(), *s = plat_thread_new(at_exit, NULL, "save");
    plat_sleep_ms(30), CHECK(!reads), slow = 60, built(b);
    while (!plat_add32(&reading, 0)) plat_sleep_ms(1);
    int w = waited[VKW_PBUILD];
    vkpc_enter(), CHECK(!reading && waited[VKW_PBUILD] == w + 1), vkpc_leave(), plat_thread_join(s), slow = 0;
    CHECK(reads == 1 && !both && filed() == 3000000 && waited[VKW_PCOPY]);
    // a running one that does not hold back goes on beside the build
    reopen(0, 1), has = 3000001, vkpc_tick(0, 0), b = build(), tick_40m(NULL), CHECK(reads == 1 && both), built(b);
    // one that does gives up after a while, never in the way of other builds, and is back 20 s later
    reopen(1, 1), has = 3000002, vkpc_tick(0, 0), b = build(), s = plat_thread_new(tick_40m, NULL, "save");
    for (int i = 0; i < 100; i++) {
        uint64_t t = plat_now_ns();
        vkpc_enter(), vkpc_leave(), CHECK(plat_now_ns() - t < 1000000000), plat_sleep_ms(1);
    }
    plat_thread_join(s), CHECK(!reads && !both), built(b);
    vkpc_tick(40 * 60000 + 19999, 9), CHECK(!reads);
    vkpc_tick(40 * 60000 + 20000, 9), CHECK(reads == 1 && filed() == 3000002);

    vkpc_close(), CHECK(!live), vkpc_save(), vkpc_close();
    plat_file_delete(file);
    printf("ok\n");
    return 0;
}
