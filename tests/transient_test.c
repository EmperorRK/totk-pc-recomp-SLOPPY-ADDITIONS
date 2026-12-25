// Runs runtime/vk_transient.c without a device: the Vulkan and VMA calls it makes are stand-ins here, which know which
// sets and bytes a command buffer still uses. Several threads record while another completes fences in order.
// Compile with a runtime file's flags: clang <flags> tests/transient_test.c runtime/vk_transient.c -o t && ./t

#include "vk_transient.h"
#include "vk_rec.h"
#include "host.h"
#include "platform/platform.h"
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FAIL(...) do { printf("line %d: ", __LINE__); printf(__VA_ARGS__); puts(""); fflush(stdout); _Exit(1); } while (0)
#define CHECK(c) do { if (!(c)) FAIL("%s", #c); } while (0)
#define THREADS 3
#define SUBMITS 4000

static VkCtx ctx;
VkCtx *vk_ctx(void) { return &ctx; }
void rt_log(const char *f, ...) { (void)f; }
void rt_fatal(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); puts(" (fatal)"); fflush(stdout); _Exit(2); }
static int oom_left;
int rt_oom_forced(int k) { (void)k; return __atomic_load_n(&oom_left, __ATOMIC_RELAXED) > 0 && __atomic_sub_fetch(&oom_left, 1, __ATOMIC_RELAXED) >= 0; }
static int waited;
int rt_oom_wait(const char *w, uint64_t n, int (*again)(void *), void *arg) { (void)w, (void)n; waited++; while (!again(arg)) {} return 1; }
void vk_oom_release(void) {}
void vk_mem_collect(void) {}

// Fences: a value is done once its command buffer was submitted and the fence thread got to it
typedef struct { void (*fn)(void *); void *arg; int submitted; } Fence;
static Fence fence[THREADS * SUBMITS + 2];
static uint64_t done, issued;
uint64_t vk_sync_fence_done(void) { return __atomic_load_n(&done, __ATOMIC_ACQUIRE); }
uint64_t vk_sync_issued(void) { return __atomic_load_n(&issued, __ATOMIC_ACQUIRE); }
void vk_completion_add(uint64_t v, void (*fn)(void *), void *arg) { fence[v].fn = fn, fence[v].arg = arg; }

// A pool: 256 sets, 40 of the layout in use here at most, each naming the fence that uses it
typedef struct { int n; uint64_t user, resets; } FakePool;
static int pools_live, blocks_live, pools_peak;
VkResult vkCreateDescriptorPool(VkDevice d, const VkDescriptorPoolCreateInfo *c, const VkAllocationCallbacks *a, VkDescriptorPool *p) {
    (void)d, (void)a; CHECK(c->maxSets == 256);
    *p = (VkDescriptorPool)calloc(1, sizeof(FakePool));
    int n = __atomic_add_fetch(&pools_live, 1, __ATOMIC_RELAXED); if (n > pools_peak) pools_peak = n;
    return VK_SUCCESS;
}
void vkDestroyDescriptorPool(VkDevice d, VkDescriptorPool p, const VkAllocationCallbacks *a) {
    (void)d, (void)a; CHECK(((FakePool *)p)->n == 0); free((void *)p); __atomic_sub_fetch(&pools_live, 1, __ATOMIC_RELAXED);
}
VkResult vkResetDescriptorPool(VkDevice d, VkDescriptorPool p, VkDescriptorPoolResetFlags f) {
    (void)d, (void)f; FakePool *k = (FakePool *)p; uint64_t h;
    CHECK(k->user <= vk_sync_fence_done());                             // never under a command buffer that still runs
    CHECK(vkt_pool_open((uint64_t)(uintptr_t)p, 0, &h) == 1 && !h);     // nobody holds it any more when the reset begins
    k->n = 0, k->user = 0, k->resets++;
    return VK_SUCCESS;
}
static _Thread_local uint64_t recording;
static uint64_t sets_made;
VkResult vkAllocateDescriptorSets(VkDevice d, const VkDescriptorSetAllocateInfo *a, VkDescriptorSet *s) {
    (void)d; FakePool *k = (FakePool *)a->descriptorPool;
    CHECK(!k->user || k->user == recording);                            // one command buffer per pool
    if (k->n + (int)a->descriptorSetCount > 40) return VK_ERROR_OUT_OF_POOL_MEMORY;
    k->user = recording;
    for (uint32_t i = 0; i < a->descriptorSetCount; i++)
        s[i] = (VkDescriptorSet)(uintptr_t)(((uintptr_t)a->pSetLayouts[i] << 32) + __atomic_add_fetch(&sets_made, 1, __ATOMIC_RELAXED));
    k->n += (int)a->descriptorSetCount;
    return VK_SUCCESS;
}
VkResult vmaCreateBuffer(VmaAllocator v, const VkBufferCreateInfo *b, const VmaAllocationCreateInfo *a, VkBuffer *buf, VmaAllocation *m, VmaAllocationInfo *i) {
    (void)v; CHECK(a->requiredFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    uint8_t *p = calloc(1, b->size); *buf = (VkBuffer)p, *m = (VmaAllocation)p, i->pMappedData = p;
    __atomic_add_fetch(&blocks_live, 1, __ATOMIC_RELAXED);
    return VK_SUCCESS;
}
void vmaDestroyBuffer(VmaAllocator v, VkBuffer b, VmaAllocation m) { (void)v, (void)m; free((void *)b); __atomic_sub_fetch(&blocks_live, 1, __ATOMIC_RELAXED); }

static uint64_t pending, written, wanted;
void vk_mem_gpu_pending(uint64_t a, uint64_t n) { __atomic_add_fetch(&pending, a ^ n, __ATOMIC_RELAXED); }
void vk_gpu_written(uint64_t a, uint64_t n) { __atomic_add_fetch(&written, a ^ n, __ATOMIC_RELAXED); }
int g_rec_check;
void rec_check_handle(int k, uint64_t h, int n, uint64_t f, uint64_t g) { (void)k, (void)h, (void)n, (void)f, (void)g; }

typedef struct { uint8_t *p; uint32_t n; uint8_t v; } Piece;
typedef struct { Piece p[40]; int n; } Pieces;
static Pieces *used;   // per fence: what the command buffer put into scratch memory, unchanged until the fence is done

static void *record(void *arg) {
    uint64_t x = 0x9E3779B97F4A7C15ull * (uint64_t)((uintptr_t)arg + 1);
    #define RND(n) (x ^= x << 13, x ^= x >> 7, x ^= x << 17, (uint32_t)(x >> 24) % (n))
    for (int s = 0; s < SUBMITS; s++) {
        uint64_t f = recording = __atomic_add_fetch(&issued, 1, __ATOMIC_ACQ_REL), h;
        while (f > vk_sync_fence_done() + 12) plat_sleep_ns(1000);
        VkTransient *t = vkt_open(f);
        CHECK(vkt_fence(t) == f && vkt_serial(t));
        Pieces *u = &used[f];
        for (int i = (int)RND(40); i-- > 0;) {
            uint32_t n = 1 + (RND(30) ? RND(70000) : RND(6u << 20));
            VkBuffer b; VkDeviceSize o;
            uint8_t *p = vkt_alloc(t, n, &b, &o);
            CHECK(o % 256 == 0 && p == (uint8_t *)b + o);
            u->p[u->n] = (Piece){p, n, (uint8_t)RND(256)};
            p[0] = p[n / 2] = p[n - 1] = u->p[u->n++].v;
        }
        VkDescriptorSet mine[200]; int nm = 0;
        for (int i = (int)RND(200); i-- > 0;) {
            uint32_t kinds = RND(4) ? 5 : 40, l = 1 + RND(kinds);   // some of the 40 share a slot
            VkDescriptorPool pool;
            mine[nm] = vkt_set(t, (VkDescriptorSetLayout)(uintptr_t)(l * 16), (int)RND(2), &pool);
            CHECK((uintptr_t)mine[nm] >> 32 == l * 16);                 // of the layout asked for
            for (int k = 0; k < nm; k++) CHECK(mine[k] != mine[nm]);    // and never the same one twice
            nm++;
            CHECK(((FakePool *)pool)->user == f && vkt_pool_open((uint64_t)(uintptr_t)pool, vkt_serial(t), &h) == 1);
        }
        uint8_t seen[100][4] = {0};
        for (int i = (int)RND(150); i-- > 0;) {
            uint32_t k = RND(100), n = 1 + RND(3);
            uint64_t a = 0x1000 + 64ull * k;
            if (!seen[k][n]++) __atomic_add_fetch(&wanted, a ^ n, __ATOMIC_RELAXED);
            vkt_written(t, a, n);
        }
        __atomic_store_n(&fence[f].submitted, 1, __ATOMIC_RELEASE);
    }
    return 0;
}

static void *complete(void *arg) {
    (void)arg;
    for (uint64_t f = 1; f <= THREADS * SUBMITS; f++) {
        while (!__atomic_load_n(&fence[f].submitted, __ATOMIC_ACQUIRE)) plat_sleep_ns(1000);
        for (int i = 0; i < used[f].n; i++) { Piece *p = &used[f].p[i]; CHECK(p->p[0] == p->v && p->p[p->n / 2] == p->v && p->p[p->n - 1] == p->v); }
        __atomic_store_n(&done, f, __ATOMIC_RELEASE);
        fence[f].fn(fence[f].arg);
    }
    return 0;
}

int main(void) {
    used = calloc(THREADS * SUBMITS + 2, sizeof *used);
    oom_left = 2;
    pthread_t t[THREADS], c;
    pthread_create(&c, 0, complete, 0);
    for (uintptr_t i = 0; i < THREADS; i++) pthread_create(&t[i], 0, record, (void *)i);
    for (int i = 0; i < THREADS; i++) pthread_join(t[i], 0);
    pthread_join(c, 0);
    uint64_t batches, taken, reset, h;
    vkt_counts(&batches, &taken, &reset);
    CHECK(taken == reset && taken > SUBMITS && batches && waited);
    CHECK(pending == wanted && written == wanted);                      // each range of a command buffer once, both times
    CHECK(blocks_live <= 16);
    CHECK(vkt_pool_open(12345, 1, &h) == -1);
    vkt_report();
    vkt_shutdown();
    CHECK(!pools_live && !blocks_live);
    printf("ok: %d command buffers, %llu sets, %llu pools taken (%d made), %llu batches\n", THREADS * SUBMITS,
           (unsigned long long)sets_made, (unsigned long long)taken, pools_peak, (unsigned long long)batches);
    return 0;
}
