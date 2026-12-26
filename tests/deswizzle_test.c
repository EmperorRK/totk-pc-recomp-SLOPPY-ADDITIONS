// Test of runtime/vk_deswizzle.c (and the pipelines of vk_own.c) on a pretended GPU: which textures the GPU takes, that no
// dispatch reads or writes outside its buffers or leaves a segment out, and that a refusal of the driver leaves nothing.
//   deswizzle_test [random <seed>] [trace]
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "vk.h"
#ifdef DESWIZZLE_SRC   // another file in place of runtime/vk_deswizzle.c
#include DESWIZZLE_SRC
#endif

#define CHECK(c, ...) ((c) ? (void)0 : wrong(__LINE__, __VA_ARGS__))
static char said[1 << 14];
static size_t said_n;
static uint32_t seed = 1;
static uint32_t rnd(uint32_t n) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % n; }
static _Noreturn void wrong(int line, const char *f, ...) {
    va_list a;
    va_start(a, f);
    printf("line %d: ", line), vprintf(f, a), printf("\n%s", said);
    va_end(a);
    exit(1);
}
void rt_log(const char *f, ...) {
    va_list a;
    va_start(a, f);
    if (said_n > sizeof said - 2048) said_n = 0;
    said_n += (size_t)vsnprintf(said + said_n, 1024, f, a);
    va_end(a);
    said[said_n++] = '\n', said[said_n] = 0;
}
static VkCtx ctx;
static int no_ctx, locks;
VkCtx *vk_ctx(void) { return no_ctx ? NULL : &ctx; }
void plat_mutex_lock(PlatMutex *m) { (void)m, CHECK(!locks++, "a lock inside a lock"); }
void plat_mutex_unlock(PlatMutex *m) { (void)m, locks--; }
void plat_mutex_lock_shared(PlatMutex *m) { plat_mutex_lock(m); }
void plat_mutex_unlock_shared(PlatMutex *m) { plat_mutex_unlock(m); }
static const char *setting;
const char *cfg_get(const char *n) { CHECK(!strcmp(n, "TOTK_DESWIZZLE"), "asked for %s", n); return setting; }
#include "fake_vulkan.h"

static const VkDeswzRegion *now;
static void fake_dispatched(uint32_t x, uint32_t y, uint32_t z) {   // checked against the region it stands for
    const VkPhysicalDeviceLimits *l = &ctx.props.limits;
    CHECK(x && y && z == 1 && x <= l->maxComputeWorkGroupCount[0] && y <= l->maxComputeWorkGroupCount[1], "%u x %u groups", x, y);
    const uint64_t lanes = (uint64_t)x * y * 64;
    CHECK(lanes >= now->segs && lanes - (uint64_t)x * 64 < now->segs, "%u x %u groups for %u segments", x, y, now->segs);
    CHECK(pushed[2] == now->segs && pushed[3] == now->pitch16 && pushed[4] == now->rows && pushed[5] == now->slices && pushed[6] == now->th && pushed[7] == now->td && pushed[8] == now->gobs_x && pushed[9] == now->blocks_y && pushed[10] == x, "parameters");
    CHECK(pushed[1] == now->dst / 16, "destination");
    now++;
}
static void device(int n) {
    vk_deswz_release();
    CHECK(!fake_live, "%d things are left", fake_live);
    memset(&ctx, 0, sizeof ctx);
    ctx.device = (VkDevice)(uintptr_t)(0x1000 + n);
    VkPhysicalDeviceLimits *l = &ctx.props.limits;
    l->minStorageBufferOffsetAlignment = 1u << rnd(9), l->maxStorageBufferRange = rnd(3) ? UINT32_MAX : 1u << 27;
    l->maxComputeWorkGroupCount[0] = rnd(3) ? 65535 : UINT32_MAX, l->maxComputeWorkGroupCount[1] = 65535;
    setting = NULL, fake_fail = fake_step = fake_no_push = 0;
}
static int record(VkDeviceSize at, VkDeviceSize size, VkDeviceSize out, const VkDeswzRegion *r, int n) {
    now = r, noted_n = 0, noted[0] = 0;
    const int ok = vk_deswz_record((VkCommandBuffer)8, (VkBuffer)(uintptr_t)1, at, size, (VkBuffer)(uintptr_t)2, out, r, n);
    CHECK(ok ? now == r + n : !noted_n, "%d of %d regions", (int)(now - r), n);
    if (!ok) return 0;
    const VkDeviceSize align = ctx.props.limits.minStorageBufferOffsetAlignment;
    unsigned long long from, range, from2, range2;
    const char *a = strstr(noted, "arg 0 buffer 1 "), *b = strstr(noted, "arg 1 buffer 2 ");
    CHECK(a && b && sscanf(a + 15, "%llu+%llu", &from, &range) == 2 && sscanf(b + 15, "%llu+%llu", &from2, &range2) == 2, "buffers");
    CHECK(from % align == 0 && from + range == at + size && from <= at && range <= ctx.props.limits.maxStorageBufferRange && !from2 && range2 == out, "ranges %llu+%llu for %llu+%llu", from, range, (unsigned long long)at, (unsigned long long)size);
    CHECK(from + 16ull * pushed[0] == at + r[n - 1].src, "the last region starts at segment %u of what is bound", pushed[0]);
    return 1;
}
static const VkDeswzRegion plain = {.src = 0, .dst = 0, .segs = 512, .pitch16 = 32, .rows = 16, .slices = 1, .th = 1, .gobs_x = 8, .blocks_y = 1};

static void cases(void) {
    no_ctx = 1;
    CHECK(vk_deswz_mode() == VK_DESWZ_CPU && !vk_deswz_fits(0, 8192, &plain, 1, 8192), "without a device");
    no_ctx = 0;
    static const struct { const char *said; int gpu, told; } who[] = {{NULL, 1, 0}, {"", 1, 0}, {"auto", 1, 0}, {"gpu", 1, 0}, {"1", 1, 0}, {"cpu", 0, 0}, {"0", 0, 0}, {"yes", 1, 1}};
    for (int i = 0; i < 8; i++) {
        device(i), setting = who[i].said, said_n = 0, said[0] = 0;
        CHECK(vk_deswz_mode() == (who[i].gpu ? VK_DESWZ_GPU : VK_DESWZ_CPU) && record(0, 8192, 8192, &plain, 1) == who[i].gpu, "TOTK_DESWIZZLE=%s", setting ? setting : "");
        CHECK((strstr(said, "is not auto") != NULL) == who[i].told && strstr(said, who[i].gpu ? "on the GPU where" : "on the CPU"), "what the log says");
    }
    for (int i = 1; i < 6; i++) {
        device(10 + i), fake_fail = i;
        CHECK(vk_deswz_mode() == (i > 4 ? VK_DESWZ_GPU : VK_DESWZ_CPU) && record(0, 8192, 8192, &plain, 1) == (i > 4) && (i > 4 || !fake_live), "failure %d", i);
    }
    device(20), fake_no_push = 1;
    CHECK(vk_deswz_mode() == VK_DESWZ_CPU, "no push descriptors");
    ctx.device = (VkDevice)(uintptr_t)0x2000, fake_no_push = 0;
    CHECK(vk_deswz_mode() == VK_DESWZ_GPU, "the next device decides for itself");
    // One thing wrong at a time.
    ctx.props.limits = (VkPhysicalDeviceLimits){.minStorageBufferOffsetAlignment = 256, .maxStorageBufferRange = 1u << 30, .maxComputeWorkGroupCount = {65535, 3}};
    static const struct { VkDeviceSize at, size, out; VkDeswzRegion r; int ok; } edge[] = {
        {240, 8192, 8192, {0, 0, 512, 32, 16, 1, 1, 0, 8, 1}, 1}, {8, 8192, 8192, {0, 0, 512, 32, 16, 1, 1, 0, 8, 1}, 0},
        {0, 8208, 8192, {16, 0, 512, 32, 16, 1, 1, 0, 8, 1}, 1}, {0, 8192, 8192, {16, 0, 512, 32, 16, 1, 1, 0, 8, 1}, 0}, {0, 9000, 8192, {8, 0, 512, 32, 16, 1, 1, 0, 8, 1}, 0},
        {0, 8192, 8208, {0, 16, 512, 32, 16, 1, 1, 0, 8, 1}, 1}, {0, 8192, 8192, {0, 16, 512, 32, 16, 1, 1, 0, 8, 1}, 0}, {0, 8192, 9000, {0, 8, 512, 32, 16, 1, 1, 0, 8, 1}, 0},
        {0, 8192, 8191, {0, 0, 512, 32, 16, 1, 1, 0, 8, 1}, 0}, {0, 8192, 8192, {0, 0, 0, 32, 16, 1, 1, 0, 8, 1}, 0},
        {0, 1u << 30, 8192, {0, 0, 512, 32, 16, 1, 1, 0, 8, 1}, 1}, {240, 1u << 30, 8192, {0, 0, 512, 32, 16, 1, 1, 0, 8, 1}, 0}, {0, 8192, (1u << 30) + 16, {0, 0, 512, 32, 16, 1, 1, 0, 8, 1}, 0},
        {0, 1u << 30, 8192, {0, 0, 65535 * 64 * 3, 32, 16, 1, 1, 0, 8, 1}, 1}, {0, 1u << 30, 8192, {0, 0, 65535 * 64 * 3 + 1, 32, 16, 1, 1, 0, 8, 1}, 0},
        {0, 8192, 8192, {0, 0, 512, 1u << 31, 1u << 31, 1u << 31, 1, 0, 8, 1}, 0}};
    for (int i = 0; i < (int)(sizeof edge / sizeof *edge); i++) CHECK(record(edge[i].at, edge[i].size, edge[i].out, &edge[i].r, 1) == edge[i].ok, "edge %d", i);
    CHECK(!vk_deswz_fits(0, 8192, &plain, 0, 8192), "no regions");
    device(30);
}

int main(int n, char **v) {
    const int trace = !strcmp(v[n - 1], "trace");
    ctx.device = (VkDevice)(uintptr_t)0x100;
    if (n < 3 || strcmp(v[1], "random")) { cases(); return 0; }
    seed = (uint32_t)atoi(v[2]) * 2654435761u;
    for (int d = 0; d < 20; d++) {
        device(100 + d);
        for (int t = 0; t < 20; t++) {
            VkDeswzRegion r[8];
            const int k = 1 + (int)rnd(8);
            VkDeviceSize in = 0, out = 0;
            for (int i = 0; i < k; i++) {
                const uint32_t th = rnd(6), td = rnd(3), gx = 1 + rnd(rnd(4) ? 40 : 400), by = 1 + rnd(20), slices = 1 + rnd(1u << td);
                r[i] = (VkDeswzRegion){.src = in, .dst = out, .segs = (gx * by * 32) << (th + td), .pitch16 = 1 + rnd(gx * 4), .rows = 1 + rnd((by * 8) << th), .slices = slices, .th = th, .td = td, .gobs_x = gx, .blocks_y = by};
                if (rnd(6) == 0) r[i].segs -= rnd(r[i].segs);
                in += (VkDeviceSize)r[i].segs * 16 + 16 * rnd(3), out += (VkDeviceSize)r[i].pitch16 * r[i].rows * slices * 16;
            }
            const VkDeviceSize at = rnd(8) ? 16 * rnd(1000) : rnd(16000);
            if (rnd(20) == 0) in -= 48;
            if (rnd(20) == 0) out -= 16;
            const int fits = vk_deswz_fits(at, in, r, k, out), ok = record(at, in, out, r, k);
            CHECK(!ok || fits, "recorded what does not fit");
            if (trace) printf("%d %d\n%s", fits, ok, ok ? noted : "");
        }
    }
    device(200);
    if (trace) printf("%s", said);
    return 0;
}
