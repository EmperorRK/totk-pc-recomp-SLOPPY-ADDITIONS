// runtime/vk_headroom.c with its thread against a pretended VMA: blocks with room or without, budgets, a device that comes
// and goes. Time is the test's.
#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "vk.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void failed(int line, const char *c) { printf("line %d: %s\n", line, c); fflush(stdout); _Exit(1); }
#define CHECK(c) ((c) ? (void)0 : failed(__LINE__, #c))
#define GET(x) __atomic_load_n(&(x), __ATOMIC_SEQ_CST)
#define SET(x, v) __atomic_store_n(&(x), v, __ATOMIC_SEQ_CST)
static int lines;
void rt_log(const char *f, ...) { (void)f, __atomic_add_fetch(&lines, 1, __ATOMIC_SEQ_CST); }
static uint64_t now = 1000000, host_room = UINT64_MAX;
uint64_t test_now_ns(void) { return GET(now) * 1000000; }
uint64_t vk_mem_host_room(void) { return GET(host_room); }
static const char *setting;
const char *cfg_get(const char *n) { return CHECK(!strcmp(n, "TOTK_VRAM_HEADROOM")), setting; }
int cfg_bool(const char *n) { (void)n; return atoi(setting); }
static VkCtx ctx;
VkCtx *vk_ctx(void) { return &ctx; }

// ---- VMA. Memory types: 0 the GPU's, 1 the host's, 2 both, 3 the GPU's in a small heap, 5 the PC's that the CPU
// cannot map (NVIDIA has it); pool 9 is of type 0, its pieces are of kind 4
enum { MIB = 1 << 20, KINDS = 6 };
typedef struct { int kind, in_new; } Piece;
static int room[KINDS] = {1, 1, 1, 1, 1, 1}, probes[KINDS], blocks[KINDS], held[KINDS], refuse;
static uint64_t usage, budget = 8000ull * MIB;
static const VmaDeviceMemoryCallbacks *calls;
void vmaGetHeapBudgets(VmaAllocator a, VmaBudget *b) { CHECK(a == ctx.vma); for (int i = 0; i < 2; i++) b[i].usage = GET(usage), b[i].budget = GET(budget); }
VkResult vmaAllocateMemory(VmaAllocator a, const VkMemoryRequirements *r, const VmaAllocationCreateInfo *c, VmaAllocation *out, VmaAllocationInfo *i) {
    const int type = __builtin_ctz(r->memoryTypeBits), kind = c->pool ? 4 : type;
    CHECK(a == ctx.vma && !i && r->memoryTypeBits == 1u << type && r->size == (kind == 4 ? 32 : kind == 3 ? 16 : 64) * MIB / 2 && (!c->pool || (c->pool == (VmaPool)(uintptr_t)9 && !type)));
    const int only = !!(c->flags & VMA_ALLOCATION_CREATE_NEVER_ALLOCATE_BIT);
    if (only) __atomic_add_fetch(&probes[kind], 1, __ATOMIC_SEQ_CST);
    if (!GET(room[kind]) && (only || GET(refuse))) return *out = (VmaAllocation)(uintptr_t)666, VK_ERROR_OUT_OF_DEVICE_MEMORY;
    Piece *p = malloc(sizeof *p);
    *p = (Piece){kind, !GET(room[kind])};
    if (p->in_new) SET(room[kind], 1), blocks[kind]++, calls->pfnAllocate(a, (uint32_t)type, (VkDeviceMemory)(uintptr_t)1, r->size * 2, NULL);
    __atomic_add_fetch(&held[kind], 1, __ATOMIC_SEQ_CST);
    return *out = (VmaAllocation)p, VK_SUCCESS;
}
void vmaFreeMemory(VmaAllocator a, VmaAllocation m) { CHECK(a == ctx.vma && (uintptr_t)m != 666); __atomic_sub_fetch(&held[((Piece *)m)->kind], 1, __ATOMIC_SEQ_CST), free(m); }

static void somebody_takes(uint32_t type) { calls->pfnAllocate(ctx.vma, type, (VkDeviceMemory)(uintptr_t)2, 64 * MIB, NULL); }
static void wait_for(int line, const int *what, int least) {
    for (int i = 0; i < 3000 && GET(*what) < least; i++) plat_sleep_ms(1);
    if (GET(*what) < least) printf("%d, not %d\n", GET(*what), least), failed(line, "it did not happen");
}
#define WAIT(what, least) wait_for(__LINE__, &(what), least)
static void looks(int line, uint32_t type) { const int p = GET(probes[type]); somebody_takes(type), wait_for(line, &probes[type], p + 1); vk_headroom_pool((VmaPool)(uintptr_t)9, 0, 32 * MIB); }
#define LOOK(type) looks(__LINE__, type)     // and it is over: vk_headroom_pool waits for the lock

static void device(void) {
    ctx.vma = (VmaAllocator)(uintptr_t)5, ctx.vma_block = 64 * MIB;
    ctx.mem_props.memoryTypeCount = 6, ctx.mem_props.memoryHeapCount = 2;
    ctx.mem_props.memoryHeaps[0].size = 16000ull * MIB, ctx.mem_props.memoryHeaps[1].size = 128 * MIB;
    const VkMemoryPropertyFlags gpu = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
    const VkMemoryPropertyFlags f[6] = {gpu, host, gpu | host, gpu, host, 0};
    for (int i = 0; i < 6; i++) ctx.mem_props.memoryTypes[i] = (VkMemoryType){f[i], i == 3};
}

int main(int argc, char **argv) {
    device();
    if (argc > 1) {
        setting = "0";
        CHECK(!vk_headroom_callbacks());
        vk_headroom_start(), vk_headroom_pool((VmaPool)(uintptr_t)9, 0, 32 * MIB), vk_headroom_release(), vk_headroom_stop();
        return puts("ok"), 0;
    }
    setting = "1", CHECK(vk_headroom_callbacks()), setting = NULL;
    calls = vk_headroom_callbacks();
    vk_headroom_pool((VmaPool)(uintptr_t)9, 0, 32 * MIB), vk_headroom_release(), vk_headroom_stop();   // it does not run: nothing
    now += 100000;
    vk_headroom_start(), vk_headroom_start();
    plat_sleep_ms(600);
    CHECK(!probes[0] && !probes[1]);                // nobody has memory yet
    // Room: only a question
    LOOK(0);
    CHECK(!blocks[0] && !held[0] && lines == 0);
    // None: the next block, and half of it held
    SET(room[0], 0), LOOK(0), WAIT(held[0], 1);
    CHECK(blocks[0] == 1);
    LOOK(0), CHECK(held[0] == 1 && blocks[0] == 1);
    SET(room[0], 0), LOOK(0), CHECK(blocks[0] == 2 && held[0] == 1);          // the one before went
    // The same without anybody taking memory: the block fills up with small things
    SET(room[0], 0);
    const int p = GET(probes[0]);
    WAIT(probes[0], p + 1), vk_headroom_pool(NULL, 0, 0), CHECK(blocks[0] == 3 && held[0] == 1);
    // Host memory and what the CPU can map: never
    SET(room[1], 0), SET(room[2], 0), SET(room[5], 0), somebody_takes(1), somebody_takes(2), somebody_takes(5), LOOK(0);
    CHECK(!probes[1] && !probes[2] && !probes[5] && !probes[3]);   // nor a type nobody took any of
    // A small heap has blocks of an eighth of it
    SET(room[3], 0), LOOK(3), CHECK(blocks[3] == 1 && held[3] == 1);
    // The pool of the textures, and it goes
    SET(room[4], 0), vk_headroom_pool((VmaPool)(uintptr_t)9, 0, 32 * MIB), WAIT(held[4], 1);
    vk_headroom_pool(NULL, 0, 0), CHECK(!held[4] && blocks[4] == 1);
    const int q = GET(probes[4]);
    somebody_takes(0), plat_sleep_ms(30), CHECK(probes[4] == q);
    // Short of memory: what is held goes, and there is nothing new
    SET(usage, 6800ull * MIB - 128 * MIB), LOOK(0), CHECK(held[0] == 1);
#define NONE() (somebody_takes(0), plat_sleep_ms(60), GET(held[0]) == 0)
#define AGAIN() (SET(room[0], 0), LOOK(0), GET(held[0]) == 1)
    SET(usage, 6800ull * MIB - 127 * MIB), CHECK(NONE() && held[3] == 1);     // the small ones still fit
    SET(usage, 0), CHECK(AGAIN());
    SET(host_room, 4 * 64 * MIB - 1), CHECK(NONE()), SET(host_room, UINT64_MAX), CHECK(AGAIN());
    SET(budget, 0), CHECK(NONE()), SET(budget, 8000ull * MIB), CHECK(AGAIN());
    // The driver has none
    SET(refuse, 1), SET(room[0], 0), LOOK(0), CHECK(held[0] == 1), SET(refuse, 0);
    // An allocation failed somewhere: at once, and for 30 seconds
    somebody_takes(3), plat_sleep_ms(30), SET(room[0], 0), vk_headroom_release();
    CHECK(!held[0] && !held[3]);
    const int b = blocks[0];
    now += 29999, somebody_takes(0), plat_sleep_ms(60), CHECK(blocks[0] == b && !held[0]);
    now += 1, LOOK(0), CHECK(held[0] == 1 && blocks[0] == b + 1);
    // The end, and another device
    SET(room[4], 0), somebody_takes(0), WAIT(held[4], 1);
    vk_headroom_stop();
    for (int i = 0; i < KINDS; i++) CHECK(!held[i]);
    vk_headroom_stop();
    const int before = probes[0];
    vk_headroom_start(), plat_sleep_ms(600), CHECK(probes[0] == before);
    const int r = probes[4];
    SET(room[0], 0), somebody_takes(0), WAIT(held[0], 1), plat_sleep_ms(30), CHECK(probes[4] == r);    // the pool is not there any more
    vk_headroom_stop(), CHECK(!held[0]);
    puts("ok");
    return 0;
}
