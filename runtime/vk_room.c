// Memory left for the GPU (vk_room.h).
//
// Two things run out. Video memory: the driver gives this process a budget, and beyond it moves things to system memory
// behind our back. And the machine's own memory, wherever device memory is taken out of it: always on an integrated GPU,
// and on Windows with drivers that charge every device-local allocation to the process as commit (AMD's do, byte for
// byte). A PC with 16 GB then reaches its commit limit while gigabytes of video memory are free, and the driver dies inside
// some call (#285). Whether a discrete GPU's driver does so is not known by its maker: it is tried once.
//
// Who may take how much of the machine's memory:
// - comforts (blocks made ahead, textures no longer used) stop at the reserve;
// - mirrors go on below it, down to the floor. A pool without one is read over PCIe by every draw: 131 of them
//   made a frame 126 ms long on a laptop RTX 4060 (#1525). On an integrated GPU a mirror gains nothing, so the floor is the
//   reserve;
// - textures and the rest are never refused.
#include "vk_room.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"

#define MIB(x) ((double)(x) / 1048576.0)
enum { COSTS_NOTHING, COSTS_COMMIT, COSTS_RAM, NOT_TRIED };
static int cost;                        // what device memory takes from the machine
static uint64_t reserve, mirror_floor;
static uint64_t cap, cap_frames;        // TOTK_VRAM_LIMIT_MIB, TOTK_VRAM_LIMIT_FRAMES
static uint64_t frame_now;

static uint64_t mib_setting(const char *name, uint64_t normal) {
    const char *s = cfg_get(name);
    return (s && *s ? strtoull(s, NULL, 10) : normal) << 20;
}

// ---- the machine
// Asking costs a system call, so an answer serves a quarter of a second. A load makes dozens of mirrors in that time: what
// was made since the question was put (taken, a sum that only grows) comes off the answer. Read before the question, it may
// count an allocation twice, never miss one.
enum { ANSWER_MS = 250 };
static PlatMutex ask_lock = PLAT_MUTEX_INIT;
static uint64_t answer, answer_ms, answer_taken;    // ask_lock
static int answered;                                // ask_lock
static uint64_t taken;

void room_took(uint64_t bytes) { __atomic_add_fetch(&taken, bytes, __ATOMIC_RELAXED); }

static uint64_t machine_left(void) {
    if (cost != COSTS_COMMIT && cost != COSTS_RAM) return UINT64_MAX;
    plat_mutex_lock(&ask_lock);
    uint64_t now = plat_now_ms();
    if (!answered || now - answer_ms >= ANSWER_MS) {
        uint64_t before = __atomic_load_n(&taken, __ATOMIC_RELAXED), commit, ram;
        plat_mem_room(&commit, &ram);
        if (commit != UINT64_MAX) {
            uint64_t heap = mem_heap_uncommitted();     // the game was promised all of its heap, and commits it as it goes
            commit = commit > heap ? commit - heap : 0;
        }
        answer = cost == COSTS_RAM && ram < commit ? ram : commit;
        answer_taken = before, answer_ms = now, answered = 1;
    }
    uint64_t left = answer, since = __atomic_load_n(&taken, __ATOMIC_RELAXED) - answer_taken;
    plat_mutex_unlock(&ask_lock);
    return left == UINT64_MAX ? left : left > since ? left - since : 0;
}

uint64_t vk_mem_host_room(void) {
    uint64_t left = machine_left();
    return left == UINT64_MAX ? left : left > reserve ? left - reserve : 0;
}

int vk_mem_uma(void) { return cost == COSTS_RAM; }

// One allocation, and what the process is charged for it. Half of its size is the line: other threads allocate too.
// A driver that charges at the first use only would pass for one that charges nothing.
void vk_mem_host_probe(void) {
    enum { TRIAL = 128 << 20 };
    VkCtx *c = vk_ctx();
    if (!c || cost != NOT_TRIED) return;
    cost = COSTS_NOTHING;
    uint64_t commit, ram, resident, before, after;
    plat_mem_room(&commit, &ram);
    if (commit == UINT64_MAX) return;                   // Linux promises more than it has: there is no limit to reach
    uint32_t type = 0;
    const VkMemoryPropertyFlags local = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, both = local | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
    while (type < c->mem_props.memoryTypeCount && (c->mem_props.memoryTypes[type].propertyFlags & both) != local) type++;
    plat_process_memory(&resident, &before);
    VkMemoryAllocateInfo want = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = TRIAL, .memoryTypeIndex = type};
    VkDeviceMemory trial;
    if (type == c->mem_props.memoryTypeCount || !before || vkAllocateMemory(c->device, &want, NULL, &trial) != VK_SUCCESS) {
        rt_log("mem: device memory against system memory: not measured (no device-local type or allocation failed): not counted");
        return;
    }
    plat_process_memory(&resident, &after);
    vkFreeMemory(c->device, trial, NULL);
    double charged = (double)after - (double)before;
    if (charged >= TRIAL / 2) cost = COSTS_COMMIT;
    rt_log("mem: device memory against system memory: %s (a %.0f MiB device-local allocation took %.0f MiB of process commit), "
           "reserve %.0f MiB (TOTK_MEM_RESERVE_MIB), pool mirrors down to %.0f MiB (TOTK_MEM_MIRROR_FLOOR_MIB)",
           cost == COSTS_COMMIT ? "commit" : "not counted", MIB(TRIAL), MIB(charged), MIB(reserve), MIB(mirror_floor));
}

// ---- the device
static int is_local(const VkCtx *c, uint32_t heap) { return (c->mem_props.memoryHeaps[heap].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0; }

void room_blocks(VmaStatistics *s) {
    VkCtx *c = vk_ctx();
    memset(s, 0, sizeof *s);
    if (!c || !c->vma) return;
    VmaBudget of[VK_MAX_MEMORY_HEAPS];
    vmaGetHeapBudgets(c->vma, of);
    for (uint32_t h = 0; h < c->mem_props.memoryHeapCount; h++) {
        if (!is_local(c, h)) continue;
        const VmaStatistics *a = &of[h].statistics;
        s->blockCount += a->blockCount, s->blockBytes += a->blockBytes;
        s->allocationCount += a->allocationCount, s->allocationBytes += a->allocationBytes;
    }
}

// Use and budget over the device-local heaps. The driver's own numbers count the whole process; without them there are VMA's
// blocks and the size of the heaps. 0: neither is known.
static int device_use(uint64_t *used, uint64_t *budget, int *exact) {
    VkCtx *c = vk_ctx();
    *used = *budget = 0, *exact = 0;
    if (!c) return 0;
    VkPhysicalDeviceMemoryBudgetPropertiesEXT told = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT};
    if (c->has_memory_budget) {
        VkPhysicalDeviceMemoryProperties2 q = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2, .pNext = &told};
        vkGetPhysicalDeviceMemoryProperties2(c->phys, &q);
        *exact = 1;
    } else {
        VmaStatistics s;
        room_blocks(&s);
        *used = s.blockBytes;
    }
    for (uint32_t h = 0; h < c->mem_props.memoryHeapCount; h++) {
        if (!is_local(c, h)) continue;
        *used += told.heapUsage[h];
        *budget += *exact ? told.heapBudget[h] : c->mem_props.memoryHeaps[h].size;
    }
    // For the paths that only a full card takes: a large card plays a small one, for good or for the first frames.
    int capped = cap && (!cap_frames || __atomic_load_n(&frame_now, __ATOMIC_RELAXED) < cap_frames);
    if (capped && *budget > cap) *budget = cap;
    return *budget != 0;
}

void room_frame(uint64_t frame) { __atomic_store_n(&frame_now, frame, __ATOMIC_RELAXED); }

// Whoever looks at the budget to make room looks at a machine short of memory with the same eyes: where that is the closer
// limit, it is the budget.
int vk_mem_vram(uint64_t *used, uint64_t *budget, int *exact) {
    if (!device_use(used, budget, exact)) return 0;
    uint64_t left = vk_mem_host_room();
    if (*used >= *budget || left >= *budget - *used) return 1;
    *budget = *used + left ? *used + left : 1;          // never 0, which is "unknown"
    static volatile int32_t told;
    if (!plat_xchg32(&told, 1))
        rt_log("mem: system memory limits the device-local budget: %.0f MiB in use, %.0f MiB more beyond a reserve of %.0f MiB "
               "(logged once)", MIB(*used), MIB(left), MIB(reserve));
    return 1;
}

// ---- mirrors
void room_look(Room *r) {
    int exact;
    VmaStatistics s;
    *r = (Room){.system = machine_left(), .block = vk_ctx()->vma_block};
    if (!device_use(&r->used, &r->budget, &exact)) return;
    room_blocks(&s);
    if (s.blockBytes > s.allocationBytes) r->holes = s.blockBytes - s.allocationBytes;
    if (r->holes > r->used) r->holes = r->used;
}

// An eighth of the budget stays free, for textures and render targets. The driver counts VMA's blocks whole, holes and all:
// by its count a full card has no room for a mirror of a few KiB while there are hundreds of MiB inside the blocks. What
// goes into a hole takes nothing new, so there the eighth is measured against what the allocations hold.
// The machine is asked for a whole block, since that is what a mirror costs when it needs a new one.
int room_judge(const Room *r, uint64_t n, uint64_t promised) {
    uint64_t want = r->used + promised + n + r->budget / 8;
    int fits = !r->budget || want <= r->budget ? ROOM_NEW : ROOM_HOLES;
    if (fits == ROOM_HOLES && want - r->holes > r->budget) return ROOM_NO_VRAM;
    if (r->system != UINT64_MAX && r->system < mirror_floor + promised + (n > r->block ? n : r->block)) return ROOM_NO_SYSTEM;
    return fits;
}

void room_reason(const Room *r, int verdict, uint64_t n, char *text, size_t size) {
    if (verdict == ROOM_NO_SYSTEM)
        snprintf(text, size, "its %.1f MiB mirror does not fit the system memory left (%.0f MiB, floor %.0f MiB)", MIB(n),
                 MIB(r->system), MIB(mirror_floor));
    else
        snprintf(text, size, "its %.1f MiB mirror does not fit the VRAM budget (%.0f of %.0f MiB in use, %.0f MiB of it free inside "
                 "VMA's blocks%s)", MIB(n), MIB(r->used), MIB(r->budget), MIB(r->holes),
                 verdict == ROOM_HOLES ? ", but not in one piece" : "");
}

// ---- which kind of GPU
static size_t add_flags(char *line, size_t at, size_t size, uint32_t flags, const char *const *names, int n) {
    for (int i = 0; i < n && at < size; i++)
        if (flags >> i & 1) at += (size_t)snprintf(line + at, size - at, " %s", names[i]);
    return at;
}

static void log_memory(const VkPhysicalDeviceMemoryProperties *m) {
    static const char *const heap_is[] = {"DEVICE_LOCAL", "MULTI_INSTANCE"};
    static const char *const type_is[] = {"DEVICE_LOCAL", "HOST_VISIBLE", "HOST_COHERENT", "HOST_CACHED", "LAZY"};
    char line[2048];
    size_t at = 0;
    for (uint32_t h = 0; h < m->memoryHeapCount && at < sizeof line; h++) {
        at += (size_t)snprintf(line + at, sizeof line - at, "; heap %u %.0f MiB flags %#x", h, MIB(m->memoryHeaps[h].size),
                               m->memoryHeaps[h].flags);
        at = add_flags(line, at, sizeof line, m->memoryHeaps[h].flags, heap_is, 2);
    }
    rt_log("mem: heaps%s", at ? line : "; none");
    at = 0;
    for (uint32_t i = 0; i < m->memoryTypeCount && at < sizeof line; i++) {
        at += (size_t)snprintf(line + at, sizeof line - at, "; %u heap %u flags %#x", i, m->memoryTypes[i].heapIndex,
                               m->memoryTypes[i].propertyFlags);
        at = add_flags(line, at, sizeof line, m->memoryTypes[i].propertyFlags, type_is, 5);
    }
    rt_log("mem: types%s", at ? line : "; none");
}

// Discrete is a GPU that says so and has at least 1 GiB to itself beside memory it shares with the CPU. Everything else
// reads the game's memory where it lies.
int room_setup(const VkPhysicalDeviceProperties *p, const VkPhysicalDeviceMemoryProperties *m) {
    int own = 0, shared = 0;
    for (uint32_t h = 0; h < m->memoryHeapCount; h++) {
        int local = (m->memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0;
        own |= local && m->memoryHeaps[h].size >= 1ull << 30;
        shared |= !local;
    }
    const char *not = p->deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? "integrated gpu"
                    : p->deviceType != VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU   ? "not a discrete gpu"
                    : !own    ? "no device-local heap of 1 GiB or more"
                    : !shared ? "every heap is device-local" : NULL;
    cost = not ? COSTS_RAM : NOT_TRIED;
    reserve = mib_setting("TOTK_MEM_RESERVE_MIB", 1536);        // for Windows, other programs and our own heap
    mirror_floor = mib_setting("TOTK_MEM_MIRROR_FLOOR_MIB", 512);
    if (not || mirror_floor > reserve) mirror_floor = reserve;
    rt_log("mem: class %s (%s; device type %d, %s)", not ? "uma" : "discrete", not ? not : "device-local heap separate from host memory",
           (int)p->deviceType, p->deviceName);
    log_memory(m);
    if (not)
        rt_log("mem: device memory against system memory: commit and physical memory (uma), reserve %.0f MiB (TOTK_MEM_RESERVE_MIB)",
               MIB(reserve));
    cap = mib_setting("TOTK_VRAM_LIMIT_MIB", 0);
    const char *frames = cfg_get("TOTK_VRAM_LIMIT_FRAMES");
    cap_frames = frames && *frames ? strtoull(frames, NULL, 10) : 0;
    if (cap)
        rt_log("mem: device-local budget limited to %.0f MiB (TOTK_VRAM_LIMIT_MIB)%s", MIB(cap),
               cap_frames ? " for the first frames (TOTK_VRAM_LIMIT_FRAMES)" : "");
    return !not;
}
