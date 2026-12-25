// Runs runtime/vk_room.c against an imitated driver and machine: which GPUs count as discrete, what a driver charges for
// device memory, the budget others see, and who may still have a mirror. The last part makes mirrors on two threads
// while the machine's room is asked for: none may be forgotten.
// clang <a runtime file's flags> -Dplat_now_ns=test_now_ns tests/room_test.c runtime/vk_room.c <platform>   (time is the test's)
#include "vk_room.h"
#include "host.h"
#include "platform/platform.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CHECK(c) do { if (!(c)) { printf("line %d: %s\n", __LINE__, #c); fflush(stdout); _Exit(1); } } while (0)
#define MIB(n) ((uint64_t)(n) << 20)
static char logged[8192];
void rt_log(const char *f, ...) {
    size_t at = strlen(logged);
    va_list a;
    va_start(a, f);
    vsnprintf(logged + at, sizeof logged - at, f, a);
    va_end(a);
}
static int log_has(const char *t) { int yes = strstr(logged, t) != NULL; logged[0] = 0; return yes; }

// ---- the machine and the driver
static uint64_t commit_left, ram_left, heap_later, charged, ms;
static int asked, slow_answer;
uint64_t plat_now_ns(void) { return __atomic_load_n(&ms, __ATOMIC_SEQ_CST) * 1000000; }
void plat_mem_room(uint64_t *c, uint64_t *r) {
    asked++;
    *c = __atomic_load_n(&commit_left, __ATOMIC_SEQ_CST), *r = ram_left;
    if (slow_answer) for (volatile int i = 0; i < 3000; i++) {}
}
static uint64_t private_now = MIB(1000);
void plat_process_memory(uint64_t *r, uint64_t *p) { *r = 1, *p = private_now; }
uint64_t mem_heap_uncommitted(void) { return heap_later; }
static const char *reserve_s, *floor_s, *cap_s, *cap_frames_s;
const char *cfg_get(const char *n) {
    return !strcmp(n, "TOTK_MEM_RESERVE_MIB") ? reserve_s : !strcmp(n, "TOTK_MEM_MIRROR_FLOOR_MIB") ? floor_s
         : !strcmp(n, "TOTK_VRAM_LIMIT_MIB") ? cap_s : !strcmp(n, "TOTK_VRAM_LIMIT_FRAMES") ? cap_frames_s : NULL;
}
static VkCtx ctx;
VkCtx *vk_ctx(void) { return &ctx; }
static VmaBudget vb[VK_MAX_MEMORY_HEAPS];
void vmaGetHeapBudgets(VmaAllocator v, VmaBudget *out) { (void)v; memcpy(out, vb, sizeof vb); }
static uint64_t use[4], grant[4];
void vkGetPhysicalDeviceMemoryProperties2(VkPhysicalDevice d, VkPhysicalDeviceMemoryProperties2 *q) {
    (void)d;
    VkPhysicalDeviceMemoryBudgetPropertiesEXT *b = q->pNext;
    CHECK(b->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT);
    for (int h = 0; h < 4; h++) b->heapUsage[h] = use[h], b->heapBudget[h] = grant[h];
}
static int trials;
static VkResult trial_result;
VkResult vkAllocateMemory(VkDevice d, const VkMemoryAllocateInfo *a, const VkAllocationCallbacks *k, VkDeviceMemory *m) {
    (void)d, (void)k;
    CHECK(a->memoryTypeIndex == 1 && a->allocationSize == MIB(128));       // the type the CPU cannot see
    if (trial_result) return trial_result;
    trials++, private_now += charged, *m = (VkDeviceMemory)(uintptr_t)7;
    return VK_SUCCESS;
}
void vkFreeMemory(VkDevice d, VkDeviceMemory m, const VkAllocationCallbacks *k) { (void)d, (void)k; CHECK(m == (VkDeviceMemory)(uintptr_t)7); trials--, private_now -= charged; }

// A card of its own memory, some of which the CPU sees; the last heap is the machine's.
static void card(uint64_t own) {
    memset(&ctx, 0, sizeof ctx);
    ctx.vma = (VmaAllocator)(uintptr_t)1, ctx.vma_block = MIB(256), ctx.has_memory_budget = 1;
    ctx.mem_props = (VkPhysicalDeviceMemoryProperties){.memoryHeapCount = 3, .memoryTypeCount = 3,
        .memoryHeaps = {{MIB(256), VK_MEMORY_HEAP_DEVICE_LOCAL_BIT}, {MIB(16384), 0}, {own, VK_MEMORY_HEAP_DEVICE_LOCAL_BIT}},
        .memoryTypes = {{VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, 0},
                        {VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 2}, {VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, 1}}};
    memset(use, 0, sizeof use), memset(vb, 0, sizeof vb);
    grant[0] = MIB(256), grant[1] = MIB(16384), grant[2] = own;
}
static int setup(int type) {
    VkPhysicalDeviceProperties p = {.deviceType = (VkPhysicalDeviceType)type};
    logged[0] = 0;
    return room_setup(&p, &ctx.mem_props);
}
static uint64_t later(void) { ms += 250; return vk_mem_host_room(); }      // a new answer from the machine

static void classes(void) {
    card(MIB(8192));
    CHECK(setup(VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) == 1 && !vk_mem_uma() && log_has("class discrete"));
    CHECK(setup(VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) == 0 && vk_mem_uma() && log_has("class uma (integrated gpu"));
    CHECK(setup(VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU) == 0 && vk_mem_uma());
    card(MIB(1024));
    CHECK(setup(VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) == 1);
    card(MIB(1023));
    CHECK(setup(VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) == 0 && vk_mem_uma() && log_has("no device-local heap of 1 GiB"));
    card(MIB(8192));
    ctx.mem_props.memoryHeaps[1].flags = VK_MEMORY_HEAP_DEVICE_LOCAL_BIT;
    CHECK(setup(VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) == 0 && log_has("every heap is device-local"));
}

static void machine(void) {
    card(MIB(8192));
    commit_left = MIB(9000), ram_left = MIB(4000);
    setup(VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU);
    CHECK(later() == UINT64_MAX);                                   // not measured: not counted
    charged = MIB(63), vk_mem_host_probe();
    CHECK(later() == UINT64_MAX && trials == 0 && log_has("not counted"));
    vk_mem_host_probe();
    CHECK(!log_has("mem:"));                                        // once
    setup(VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU), charged = MIB(64), vk_mem_host_probe();
    CHECK(trials == 0 && !vk_mem_uma() && later() == MIB(9000 - 1536));    // the RAM does not count here
    heap_later = MIB(1000);
    CHECK(later() == MIB(8000 - 1536));
    heap_later = MIB(9001);
    CHECK(later() == 0);
    heap_later = 0, commit_left = MIB(1000);
    CHECK(later() == 0);
    setup(VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU), trial_result = VK_ERROR_OUT_OF_DEVICE_MEMORY, vk_mem_host_probe();
    CHECK(later() == UINT64_MAX && log_has("not measured"));
    trial_result = VK_SUCCESS, commit_left = UINT64_MAX;            // Linux
    setup(VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU), charged = MIB(128), vk_mem_host_probe();
    CHECK(later() == UINT64_MAX && !log_has("against system memory"));    // not even tried
    commit_left = MIB(9000), reserve_s = "100";
    setup(VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU), vk_mem_host_probe();
    CHECK(vk_mem_uma() && later() == MIB(3900));
    ram_left = MIB(9500);
    CHECK(later() == MIB(8900));
    commit_left = UINT64_MAX;                                       // Linux, integrated
    heap_later = MIB(500);
    CHECK(later() == MIB(9400));
    ram_left = UINT64_MAX;                                          // a machine that says nothing
    CHECK(later() == UINT64_MAX);
    ram_left = MIB(9500), heap_later = 0, commit_left = MIB(9000);
    // One answer serves a while, less what was made since.
    asked = 0, later(), commit_left = MIB(5000), ms += 249;
    CHECK(vk_mem_host_room() == MIB(8900) && asked == 1);
    room_took(MIB(300)), room_took(MIB(200));
    CHECK(vk_mem_host_room() == MIB(8400) && asked == 1);
    room_took(MIB(10000));
    CHECK(vk_mem_host_room() == 0);
    ms += 1;
    CHECK(vk_mem_host_room() == MIB(4900) && asked == 2);
    reserve_s = NULL;
}

static void budget(void) {
    uint64_t u, b;
    int exact;
    card(MIB(8192));
    setup(VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU);                    // costs the machine nothing
    use[0] = MIB(10), use[1] = MIB(5000), use[2] = MIB(3000), grant[2] = MIB(7000);
    CHECK(vk_mem_vram(&u, &b, &exact) && u == MIB(3010) && b == MIB(7256) && exact == 1);
    ctx.has_memory_budget = 0;
    vb[0].statistics.blockBytes = MIB(20), vb[1].statistics.blockBytes = MIB(999), vb[2].statistics.blockBytes = MIB(2000);
    CHECK(vk_mem_vram(&u, &b, &exact) && u == MIB(2020) && b == MIB(8448) && exact == 0);
    ctx.has_memory_budget = 1;
    cap_s = "4000", cap_frames_s = "50", setup(VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU);
    room_frame(49);
    CHECK(vk_mem_vram(&u, &b, &exact) && b == MIB(4000));
    room_frame(50);
    CHECK(vk_mem_vram(&u, &b, &exact) && b == MIB(7256));
    cap_frames_s = NULL, setup(VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU);
    CHECK(vk_mem_vram(&u, &b, &exact) && b == MIB(4000));
    cap_s = "8000", setup(VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU);
    CHECK(vk_mem_vram(&u, &b, &exact) && b == MIB(7256));            // a limit above the budget is none
    cap_s = NULL, ram_left = commit_left = MIB(1536 + 1000);
    setup(VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU), later();         // the machine is the closer limit
    CHECK(vk_mem_vram(&u, &b, &exact) && u == MIB(3010) && b == MIB(4010) && log_has("system memory limits"));
    commit_left = 0, later();
    CHECK(vk_mem_vram(&u, &b, &exact) && b == u && !log_has("system memory limits"));
    use[0] = use[2] = 0;
    CHECK(vk_mem_vram(&u, &b, &exact) && u == 0 && b == 1);
    commit_left = MIB(90000), ram_left = MIB(90000), later(), use[2] = MIB(9000);
    CHECK(vk_mem_vram(&u, &b, &exact) && u == MIB(9000) && b == MIB(7256));
    memset(grant, 0, sizeof grant);
    CHECK(!vk_mem_vram(&u, &b, &exact));
}

static void mirrors(void) {
    Room r = {.used = MIB(6900), .budget = MIB(8000), .holes = 0, .system = UINT64_MAX, .block = MIB(256)};
    char why[256];
    card(MIB(8192)), setup(VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU);   // floor 512
    CHECK(room_judge(&r, MIB(100), 0) == ROOM_NEW && room_judge(&r, MIB(100) + 1, 0) == ROOM_NO_VRAM);
    CHECK(room_judge(&r, MIB(40), MIB(60)) == ROOM_NEW && room_judge(&r, MIB(41), MIB(60)) == ROOM_NO_VRAM);
    r.used = MIB(7500), r.holes = MIB(700);
    CHECK(room_judge(&r, MIB(200), 0) == ROOM_HOLES && room_judge(&r, MIB(200) + 1, 0) == ROOM_NO_VRAM);
    CHECK(room_judge(&r, MIB(100), MIB(101)) == ROOM_NO_VRAM);
    room_reason(&r, ROOM_NO_VRAM, MIB(200), why, sizeof why);
    CHECK(strstr(why, "7500 of 8000 MiB in use, 700 MiB of it free") && !strstr(why, "piece"));
    room_reason(&r, ROOM_HOLES, MIB(200), why, sizeof why);
    CHECK(strstr(why, "not in one piece"));
    r.budget = 0;
    CHECK(room_judge(&r, MIB(20000), 0) == ROOM_NEW);               // unknown: nothing refused for it
    r.system = MIB(512 + 256);
    CHECK(room_judge(&r, 1, 0) == ROOM_NEW && room_judge(&r, MIB(256), 0) == ROOM_NEW);
    CHECK(room_judge(&r, MIB(257), 0) == ROOM_NO_SYSTEM && room_judge(&r, 1, 1) == ROOM_NO_SYSTEM);
    r.system--;
    CHECK(room_judge(&r, 1, 0) == ROOM_NO_SYSTEM);
    room_reason(&r, ROOM_NO_SYSTEM, MIB(3), why, sizeof why);
    CHECK(strstr(why, "3.0 MiB mirror does not fit the system memory left (768 MiB, floor 512 MiB)"));
    floor_s = "9999", setup(VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU);  // never above the reserve
    r.system = MIB(1536 + 256);
    CHECK(room_judge(&r, 1, 0) == ROOM_NEW);
    floor_s = "100", setup(VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU);
    CHECK(room_judge(&r, 1, 0) == ROOM_NEW);
    r.system--;
    CHECK(room_judge(&r, 1, 0) == ROOM_NO_SYSTEM);
    floor_s = NULL;
    // What a look finds.
    card(MIB(8192));
    use[0] = MIB(10), use[2] = MIB(3000);
    vb[0].statistics = (VmaStatistics){1, 2, MIB(8), MIB(4)}, vb[1].statistics = (VmaStatistics){9, 9, MIB(900), 0};
    vb[2].statistics = (VmaStatistics){10, 20, MIB(2500), MIB(2000)};
    ram_left = commit_left = MIB(5000), later(), room_took(MIB(7));
    room_look(&r);
    CHECK(r.used == MIB(3010) && r.budget == MIB(8448) && r.holes == MIB(504) && r.block == MIB(256) && r.system == MIB(4993));
    VmaStatistics s;
    room_blocks(&s);
    CHECK(s.blockCount == 11 && s.allocationCount == 22 && s.blockBytes == MIB(2508) && s.allocationBytes == MIB(2004));
    use[0] = use[2] = MIB(100);
    room_look(&r);
    CHECK(r.holes == MIB(200));                                     // never more than is in use
}

// Two threads take memory: first the machine has less, then it is reported. Whatever is asked meanwhile, the room given
// may never be more than the machine really had left at the start of the question.
static volatile int32_t stop;
static void taker(void *a) {
    (void)a;
    for (int i = 0; !stop; i++) {
        __atomic_sub_fetch(&commit_left, 1, __ATOMIC_SEQ_CST);
        room_took(1);
        if (i % 64 == 0) __atomic_add_fetch(&ms, 250, __ATOMIC_SEQ_CST);
    }
}
static void together(void) {
    reserve_s = "0", ram_left = UINT64_MAX, commit_left = MIB(1000), slow_answer = 1;
    setup(VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU), later();
    PlatThread *t[2];
    for (int i = 0; i < 2; i++) CHECK((t[i] = plat_thread_new(taker, NULL, "taker")) != NULL);
    uint64_t asked_n = 0;
    clock_t end = clock() + 2 * CLOCKS_PER_SEC;
    while (clock() < end) {
        // Memory taken but not reported yet is at most one byte a thread.
        uint64_t had = __atomic_load_n(&commit_left, __ATOMIC_SEQ_CST), told = vk_mem_host_room();
        CHECK(told <= had + 2);
        asked_n++;
    }
    stop = 1;
    for (int i = 0; i < 2; i++) plat_thread_join(t[i]);
    CHECK(later() == commit_left && asked_n > 1000);
}

int main(void) {
    classes(), machine(), budget(), mirrors(), together();
    puts("ok");
    return 0;
}
