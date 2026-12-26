// The guest's address space and the SVCs that change it (memory.h): the heap, the memory the game maps for its own heaps, moved
// thread stacks, permissions of module data, and what QueryMemory and GetInfo say about them.
//
// The list of blocks (mem_map.h) is the truth about the guest's side. mem_pages.c makes the host's pages follow it.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "layout.h"
#include "mem_map.h"
#include "mem_pages.h"
#include "platform/platform.h"

// What the kernel calls these in QueryMemory, SetMemoryPermission and SetMemoryAttribute
enum { FREE = 0, CODE = 3, CODE_DATA = 4, NORMAL = 5, STACK = 0xb, THREAD_LOCAL = 0xc, INACCESSIBLE = 0x10 };
enum { NO_ACCESS = 0, READ = 1, READ_WRITE = 3, READ_EXECUTE = 5 };
enum { MOVED = 4, PERMISSION_LOCKED = 0x10 };   // attributes: a stack's memory is elsewhere now; its permission is final
// And its results
enum { DONE = 0, NOT_ALIGNED = 0xcc01, WRONG_SIZE = 0xca01, WRONG_STATE = 0xd401, WRONG_PERMISSION = 0xd801, WRONG_REGION = 0xdc01,
       LIMIT_REACHED = 0x10801 };

#define MIB (1ull << 20)
#define GIB (1ull << 30)

static RtGuestLayout layout;
static MemMap map;
static PlatMutex map_lock = PLAT_MUTEX_INIT;   // map and the counts below; shared for reading
static uint64_t mapped_bytes;                  // of the alias region
static int modules_added;

// Owners in the map: blocks of the same kind that belong to different things stay apart. A moved stack has the address it came
// from for an owner.
enum { OF_HOST, BELOW_HEAP, OF_MAIN_THREAD, OF_HEAP, OF_ALIAS, OF_KERNEL, OF_HOST_FUNCTIONS, OF_MODULE /* and its number */ };

static int inside(uint64_t a, uint64_t n, RtRange r) { return a >= r.base && n <= r.size && a - r.base <= r.size - n; }

static void put(uint64_t at, uint64_t end, MemKind kind) {
    if (at < end && !map_set(&map, at, end, kind)) rt_fatal("memory: out of memory for the list of blocks");
}
static void put_range(RtRange r, MemKind kind) { put(r.base, r.base + r.size, kind); }

// ---------------------------------------------------------------- the layout

// The stack and heap regions share a range of 6 GiB, plus what the settings add to the heap:
//   +0 free, +256 MiB the stack region, +512 MiB free, +768 MiB the heap region
#define STACK_AT (256 * MIB)
#define HEAP_AT (768 * MIB)
#define LOW_SIZE (6 * GIB)
#define HEAP_SIZE (4 * GIB)
#define ALIAS_SIZE (64 * GIB)
#define POOL_SIZE (3285 * MIB)   // what an application gets on a Switch
static uint64_t low_size;

// Windows puts libraries, heaps and stacks at random places, new ones at every start
static void start_again(const char *what) {
    enum { MOST_STARTS = 20 };
    const char *setting = cfg_get("TOTK_REEXEC");
    int starts = setting ? atoi(setting) : 0;
    if (starts >= MOST_STARTS) rt_fatal("memory: no room for %s, also after %d new starts", what, starts);
    char text[16];
    snprintf(text, sizeof text, "%d", starts + 1);
    plat_setenv("TOTK_REEXEC", text);
    plat_reexec();
}

void mem_reserve_fixed(uint64_t base, uint64_t size, const char *what) {
    if (!plat_mem_reserve(base, size, 0)) start_again(what);
}

// The first free range of the size below the modules, at a multiple of step
static uint64_t reserve_low(uint64_t from, uint64_t size, uint64_t step, const char *what) {
    for (uint64_t at = align_up(from, step); at + size <= MOD_MAIN_BASE; at += step)
        if (plat_mem_reserve(at, size, 1)) return at;
    start_again(what);
    return 0;
}

void mem_init(void) {
    if (layout.pool) return;
    const RtLayoutEntry *last = &rt_layout[rt_layout_count - 1];
    uint64_t modules_end = align_up(last->base + last->size, 0x10000);
    if (modules_end > RT_KERNEL_BASE) rt_fatal("memory: the modules reach into the kernel region, to %#llx", (unsigned long long)modules_end);
    mem_reserve_fixed(MOD_MAIN_BASE, modules_end - MOD_MAIN_BASE, "the modules");
    mem_reserve_fixed(RT_KERNEL_BASE, RT_KERNEL_SIZE, "the kernel region");
    mem_reserve_fixed(RT_HOSTFN_BASE, RT_HOSTFN_SIZE, "the host functions");

    // The settings are read here: after the fixed places are taken, and before the first of these functions asks for one.
    // They have an order: res_heap_extra_bytes decides on the resolution, which the size of the texture heap depends on.
    cfg_init();
    uint64_t resolution = res_heap_extra_bytes(), grass = res_grass_heap_extra_bytes(), textures = res_tex_heap_pool_bytes();
    uint64_t actors = res_actor_heap_extra_bytes(), mods = mod_heaps_extra_bytes();
    uint64_t more_heap = textures + grass + actors + mods;
    low_size = LOW_SIZE + align_up(textures + actors, GIB);   // the rest fits into the 6 GiB

    uint64_t low = reserve_low(4 * GIB, low_size, GIB, "the stack and heap regions");
    uint64_t alias = reserve_low(low + low_size, ALIAS_SIZE, 4 * GIB, "the alias region");
    const char *pool = cfg_get("TOTK_APP_POOL");
    layout = (RtGuestLayout){
        .aslr = {low, RT_ADDRESS_LIMIT - low},
        .stack = {low + STACK_AT, 256 * MIB},
        .heap = {low + HEAP_AT, HEAP_SIZE + more_heap},
        .alias = {alias, ALIAS_SIZE},
        .kernel = {RT_KERNEL_BASE, RT_KERNEL_SIZE},
        .hostfn = {RT_HOSTFN_BASE, RT_HOSTFN_SIZE},
        .pool = pool ? strtoull(pool, NULL, 0) : POOL_SIZE + resolution + more_heap + res_coop_pool_extra_bytes(),
    };
    if (!layout.pool) rt_fatal("memory: TOTK_APP_POOL is 0");
    pages_init((RtRange){low, low_size}, layout.alias, layout.heap);

    // What is the host's looks like code to the guest, so that it does not try to put anything there
    if (!map_init(&map, RT_ADDRESS_LIMIT, (MemKind){CODE, READ_EXECUTE, 0, OF_HOST})) rt_fatal("memory: out of memory at the start");
    put(0, low, (MemKind){FREE, NO_ACCESS, 0, OF_HOST});
    put(low, layout.heap.base, (MemKind){FREE, NO_ACCESS, 0, BELOW_HEAP});
    put(layout.heap.base, low + low_size, (MemKind){FREE, NO_ACCESS, 0, OF_HEAP});
    put_range(layout.alias, (MemKind){FREE, NO_ACCESS, 0, OF_ALIAS});
    put_range(layout.kernel, (MemKind){THREAD_LOCAL, READ_WRITE, 0, OF_KERNEL});
    put_range(layout.hostfn, (MemKind){INACCESSIBLE, NO_ACCESS, 0, OF_HOST_FUNCTIONS});
}

const RtGuestLayout *mem_layout(void) { return &layout; }

// The modules come after mem_init, all at once. Every SVC has them entered first. With the lock.
static void add_modules(void) {
    if (modules_added || !ldr_count()) return;
    for (int i = 0; i < ldr_count(); i++) {
        const RtLoaded *m = ldr_module(i);
        uint64_t constants = m->base + align_up(m->text_end, PAGE), data = m->base + m->data_off, owner = OF_MODULE + (uint64_t)i;
        put(m->base, constants, (MemKind){CODE, READ_EXECUTE, 0, owner});
        put(constants, data, (MemKind){CODE, READ, 0, owner});
        put(data, m->base + m->size, (MemKind){CODE_DATA, READ_WRITE, 0, owner});
    }
    __atomic_store_n(&modules_added, 1, __ATOMIC_RELEASE);
}

static void lock_map(void) {
    plat_mutex_lock(&map_lock);
    add_modules();
}

static uint64_t image_bytes(void) {
    uint64_t sum = 0;
    for (int i = 0; i < ldr_count(); i++) sum += ldr_module(i)->size;
    return align_up(sum, PAGE);
}

// ---------------------------------------------------------------- the pool

// The game makes its heap as large as the pool allows: all of it but its own image and 1 GiB and a bit. With ZGW on 1.2.1 at
// 3840x2160 it starts with a heap of 3008 MiB. From 3016 MiB on it dies while it loads the material shaders, since ZGW then
// picks a layout with larger heaps (mode 1), on top of ours. In mode 0, and without ZGW, heaps up to 5236 MiB were fine. So
// the pool is held down on 1.2.1, unless the port knows how to keep every plugin of the build in mode 0. What the larger heaps
// need then comes out of the part of the heap that nothing has a name for.
#define LARGEST_HEAP (3008 * MIB)
#define NOT_IN_HEAP 0x4355c000ull   // pool - image - heap, the same at two pool sizes

// Once, when the game first asks for the pool or a heap. With the lock.
static void hold_pool_down(void) {
    static int decided;
    if (decided || !ldr_count()) return;
    decided = 1;
    if (rt_game_version != 121 || cfg_get("TOTK_APP_POOL")) return;
    uint64_t most = image_bytes() + LARGEST_HEAP + NOT_IN_HEAP;
    if (plugins_heap_known()) {
        rt_log("memory: the pool stays at %#llx, as no plugin of this build can change the layout of the game's heap",
               (unsigned long long)layout.pool);
    } else if (layout.pool > most) {
        rt_log("memory: the pool is %#llx instead of %#llx, for a heap of %llu MiB, the largest one the game starts with",
               (unsigned long long)most, (unsigned long long)layout.pool, LARGEST_HEAP / MIB);
        layout.pool = most;
    }
}

int mem_info(uint32_t id, uint64_t *out) {
    switch (id) {
    case 2: *out = layout.alias.base; return 1;
    case 3: *out = layout.alias.size; return 1;
    case 4: *out = layout.heap.base; return 1;
    case 5: *out = layout.heap.size; return 1;
    case 12: *out = layout.aslr.base; return 1;
    case 13: *out = layout.aslr.size; return 1;
    case 14: *out = layout.stack.base; return 1;
    case 15: *out = layout.stack.size; return 1;
    case 6: case 21:   // memory in all, and without what the kernel uses for it
        lock_map();
        hold_pool_down();
        // Not what co-op adds: the game would make its heap larger by it, and too large. The game can still map it.
        *out = layout.pool - res_coop_pool_extra_bytes();
        plat_mutex_unlock(&map_lock);
        return 1;
    case 7: case 22:   // of that in use
        plat_mutex_lock_shared(&map_lock);
        *out = image_bytes() + pages_heap_size() + mapped_bytes;
        plat_mutex_unlock_shared(&map_lock);
        return 1;
    case 16: *out = 32 * MIB; return 1;                // for the kernel's own lists about this memory
    case 17: *out = 16 * MIB + 96 * 1024; return 1;    // used of those
    case 28: *out = 0; return 1;                       // what the alias region has beyond its size
    default: return 0;
    }
}

// ---------------------------------------------------------------- SetHeapSize

uint32_t mem_set_heap_size(uint64_t size, uint64_t *addr) {
    lock_map();
    hold_pool_down();
    uint64_t base = layout.heap.base, before = pages_heap_size(), image = image_bytes();
    const char *refused = size > layout.heap.size ? "more than the heap region" : size % (2 * MIB) ? "no multiple of 2 MiB" :
                          size + image > layout.pool ? "more than the pool has left" : NULL;
    if (size < before)   // memory that a stack was moved away from has to stay
        MEM_BLOCKS(&map, b, base + size, base + before) if (b.kind.attr == MOVED) refused = "a stack is in the way";
    // In the log each time: a refusal ends the game's start, and this shows how large its heap is
    rt_log("memory: SetHeapSize %#llx (%llu MiB): heap region %#llx, pool %#llx, image %#llx, alias in use %#llx%s%s",
           (unsigned long long)size, (unsigned long long)(size / MIB), (unsigned long long)layout.heap.size, (unsigned long long)layout.pool,
           (unsigned long long)image, (unsigned long long)mapped_bytes, refused ? " - refused, " : "", refused ? refused : "");
    if (!refused) {
        pages_resize_heap(size);
        put(base + before, base + size, (MemKind){NORMAL, READ_WRITE, 0, OF_HEAP});
        put(base + size, base + before, (MemKind){FREE, NO_ACCESS, 0, OF_HEAP});
    }
    plat_mutex_unlock(&map_lock);
    if (refused) return WRONG_STATE;
    if (addr) *addr = base;
    return DONE;
}

// ---------------------------------------------------------------- MapPhysicalMemory, UnmapPhysicalMemory

// The game's heaps grow by mapping ranges again of which they have a part already. The kernel then maps what is missing and
// does not touch the rest.
uint32_t mem_map_physical(uint64_t a, uint64_t n) {
    if (!n || (a | n) % PAGE) return NOT_ALIGNED;
    if (!inside(a, n, layout.alias)) return WRONG_REGION;
    lock_map();
    uint64_t missing = 0;
    MEM_BLOCKS(&map, b, a, a + n) if (b.kind.state == FREE) missing += b.end - b.at;
    int fits = missing + mapped_bytes + pages_heap_size() + image_bytes() <= layout.pool;
    if (fits) {
        MEM_BLOCKS(&map, b, a, a + n) {
            if (b.kind.state != FREE) continue;
            pages_commit(b.at, b.end - b.at, "memory the game maps");
            put(b.at, b.end, (MemKind){NORMAL, READ_WRITE, 0, OF_ALIAS});
        }
        mapped_bytes += missing;
    } else {   // the game can deal with it, but it should not happen
        rt_log("memory: MapPhysicalMemory %#llx+%#llx: only %#llx of the pool left", (unsigned long long)a, (unsigned long long)n,
               (unsigned long long)(layout.pool - mapped_bytes - pages_heap_size() - image_bytes()));
    }
    plat_mutex_unlock(&map_lock);
    return fits ? DONE : LIMIT_REACHED;
}

uint32_t mem_unmap_physical(uint64_t a, uint64_t n) {
    if (!n || (a | n) % PAGE) return NOT_ALIGNED;
    if (!inside(a, n, layout.alias)) return WRONG_REGION;
    lock_map();
    int moved = 0;
    MEM_BLOCKS(&map, b, a, a + n) moved |= b.kind.attr == MOVED;
    if (!moved)
        MEM_BLOCKS(&map, b, a, a + n) {
            if (b.kind.state != NORMAL) continue;
            pages_decommit(b.at, b.end - b.at, "memory the game maps");
            put(b.at, b.end, (MemKind){FREE, NO_ACCESS, 0, OF_ALIAS});
            mapped_bytes -= b.end - b.at;
        }
    plat_mutex_unlock(&map_lock);
    if (moved) rt_log("memory: UnmapPhysicalMemory %#llx+%#llx: a stack is in the way", (unsigned long long)a, (unsigned long long)n);
    return moved ? WRONG_REGION : DONE;
}

// ---------------------------------------------------------------- MapMemory, UnmapMemory

// The SDK moves the memory of a thread's stack into the stack region, and back when the thread is gone. The kernel maps the
// same memory at another address. Here the contents are copied, which nobody can tell, since the old place has no access.
static int is_all(uint64_t a, uint64_t n, uint8_t state) {
    int all = 1;
    MEM_BLOCKS(&map, b, a, a + n) all &= b.kind.state == state && !b.kind.attr;
    return all;
}

static uint32_t check_move(uint64_t to, uint64_t from, uint64_t n) {
    if (!n || (to | from | n) % PAGE) return NOT_ALIGNED;
    if (!inside(to, n, layout.stack)) return WRONG_REGION;
    if (!inside(from, n, layout.alias) && !inside(from, n, (RtRange){layout.heap.base, pages_heap_size()})) return WRONG_REGION;
    return DONE;
}

static void *host(uint64_t a) { return (void *)(uintptr_t)a; }

// The kernel makes the main thread's stack itself, at a place the SDK then avoids
void mem_main_stack(uint64_t at, uint64_t n) {
    lock_map();
    pages_commit(at, n, "the main thread's stack");
    put(at, at + n, (MemKind){STACK, READ_WRITE, 0, OF_MAIN_THREAD});
    plat_mutex_unlock(&map_lock);
}

static int main_stack_in(uint64_t a, uint64_t n) {
    if (!n || a + n < a || a + n > RT_ADDRESS_LIMIT) return 0;
    MEM_BLOCKS(&map, b, a, a + n) if (b.kind.state == STACK && b.kind.owner == OF_MAIN_THREAD) return 1;
    return 0;
}

uint32_t mem_map(uint64_t to, uint64_t from, uint64_t n) {
    lock_map();
    uint32_t result = main_stack_in(to, n) ? WRONG_STATE : check_move(to, from, n);
    if (!result && (!is_all(to, n, FREE) || !is_all(from, n, NORMAL))) result = WRONG_REGION;
    if (!result) {
        pages_commit(to, n, "a stack");
        memcpy(host(to), host(from), n);
        pages_protect(from, n, PLAT_PROT_NONE, "the memory of a stack");
        uint64_t owner = map_find(&map, from).kind.owner;
        put(to, to + n, (MemKind){STACK, READ_WRITE, 0, from});
        put(from, from + n, (MemKind){NORMAL, NO_ACCESS, MOVED, owner << 40 | to});   // both ways to find the other
    }
    plat_mutex_unlock(&map_lock);
    return result;
}

uint32_t mem_unmap(uint64_t to, uint64_t from, uint64_t n) {
    lock_map();
    uint32_t result = check_move(to, from, n);
    if (!result) {
        MemBlock stack = map_find(&map, to);
        if (stack.at != to || stack.end != to + n || stack.kind.state != STACK || stack.kind.owner != from) result = WRONG_STATE;
    }
    if (!result) {
        pages_protect(from, n, PLAT_PROT_RW, "the memory of a stack");
        memcpy(host(from), host(to), n);
        pages_decommit(to, n, "a stack");
        put(to, to + n, (MemKind){FREE, NO_ACCESS, 0, BELOW_HEAP});
        put(from, from + n, (MemKind){NORMAL, READ_WRITE, 0, map_find(&map, from).kind.owner >> 40});
    }
    plat_mutex_unlock(&map_lock);
    return result;
}

// ---------------------------------------------------------------- SetMemoryPermission, SetMemoryAttribute

int mem_plugin_writes;

static int is_module_data(uint64_t a, uint64_t n) {
    for (int i = 0; i < ldr_count(); i++) {
        const RtLoaded *m = ldr_module(i);
        if (inside(a, n, (RtRange){m->base + m->data_off, m->size - m->data_off})) return 1;
    }
    return 0;
}

uint32_t mem_set_permission(uint64_t a, uint64_t n, uint32_t perm) {
    if (a % PAGE) return NOT_ALIGNED;
    if (!n || n % PAGE) return WRONG_SIZE;
    if (perm != NO_ACCESS && perm != READ && perm != READ_WRITE) return WRONG_PERMISSION;
    lock_map();
    int open = is_module_data(a, n);
    if (open) MEM_BLOCKS(&map, b, a, a + n) open &= !(b.kind.attr & PERMISSION_LOCKED);
    // The SDK makes the pointer tables of each module read-only at its start. A mod may write to them later all the same
    // (Zonai Fieldworks does, #1451), and the loaders such mods are made for let it. So with a plugin they stay writable here,
    // and only the guest is told that they are not.
    int stays = perm == READ && mem_plugin_writes;
    if (open) {
        pages_protect(a, n, perm == READ_WRITE || stays ? PLAT_PROT_RW : perm == READ ? PLAT_PROT_READ : PLAT_PROT_NONE, "module data");
        put(a, a + n, (MemKind){CODE_DATA, (uint8_t)perm, 0, map_find(&map, a).kind.owner});
    }
    plat_mutex_unlock(&map_lock);
    if (!open) return WRONG_STATE;
    char where[128];
    rt_log("memory: %s, size %#llx: permission %u%s", ldr_describe(a, where, sizeof where), (unsigned long long)n, perm,
           stays ? ", but still writable for the plugins" : "");
    return DONE;
}

// Only to make a permission final, which is all the SDK does with it
uint32_t mem_set_attribute(uint64_t a, uint64_t n, uint32_t mask, uint32_t value) {
    if (a % PAGE) return NOT_ALIGNED;
    if (!n || n % PAGE) return WRONG_SIZE;
    if (mask != PERMISSION_LOCKED || value != PERMISSION_LOCKED) return WRONG_PERMISSION;
    lock_map();
    int data = is_module_data(a, n);
    if (data)
        MEM_BLOCKS(&map, b, a, a + n) {
            b.kind.attr |= PERMISSION_LOCKED;
            put(b.at, b.end, b.kind);
        }
    plat_mutex_unlock(&map_lock);
    return data ? DONE : WRONG_STATE;
}

// ---------------------------------------------------------------- what is where

void (*mem_query_hook)(uint64_t a, RtMemoryInfo *r);

uint32_t mem_query(uint64_t a, RtMemoryInfo *out) {
    RtMemoryInfo r = {.base = RT_ADDRESS_LIMIT, .size = 0 - RT_ADDRESS_LIMIT, .state = INACCESSIBLE};   // beyond all addresses
    if (!__atomic_load_n(&modules_added, __ATOMIC_ACQUIRE)) {
        lock_map();
        plat_mutex_unlock(&map_lock);
    }
    plat_mutex_lock_shared(&map_lock);
    if (a < RT_ADDRESS_LIMIT) {
        MemBlock b = map_find(&map, a);
        r = (RtMemoryInfo){.base = b.at, .size = b.end - b.at, .state = b.kind.state, .attr = b.kind.attr, .perm = b.kind.perm};
    }
    plat_mutex_unlock_shared(&map_lock);
    if (mem_query_hook) mem_query_hook(a, &r);
    if (out) *out = r;
    return DONE;
}

// Those who look into the game's objects check every pointer before they follow it, some dozens at a time. Asking the system
// takes 10 us and more, but objects are in the heap and in modules, and those are always readable. (Not a stack's memory while
// the stack is elsewhere; no object is there.)
int mem_guest_readable(uint64_t a, uint64_t n) {
    if (a + n < a) return 0;
    if (inside(a, n, (RtRange){layout.heap.base, pages_heap_size()})) return 1;
    for (int i = 0; i < ldr_count(); i++)
        if (inside(a, n, (RtRange){ldr_module(i)->base, ldr_module(i)->size})) return 1;
    return plat_mem_readable(a, n);
}
