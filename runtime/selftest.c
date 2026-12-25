// --selftest: the modules in guest memory, the table that finds the function for an address, calls into functions of ours, and
// the memory calls of the kernel. Without game files, so tools/build_game.py runs it on every build.
#include "selftest.h"
#include <stdio.h>
#include <string.h>
#include "host.h"
#include "layout.h"
#include "platform/platform.h"

#ifndef RT_CPU_LEVEL
#define RT_CPU_LEVEL 3      // tools/build_game.py --cpu
#endif
typedef unsigned long long U;
enum { MODULES = 16 };

static int wrong;
#define CHECK(ok, ...) ((ok) ? (void)0 : (void)(wrong++, printf("  FAIL: " __VA_ARGS__), putchar('\n')))
static const char *since(int before) { return wrong > before ? "FAIL" : "ok"; }

static void processor(void) {
    __builtin_cpu_init();
#if RT_CPU_LEVEL >= 3
    int has = __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma") && __builtin_cpu_supports("bmi2");
    const char *level = "x86-64-v3 (AVX2, FMA, BMI2)";
#else
    int has = __builtin_cpu_supports("sse4.2") && __builtin_cpu_supports("popcnt");
    const char *level = "x86-64-v2 (SSE4.2, POPCNT)";
#endif
    printf("cpu: %s %s\n", level, has ? "present" : "MISSING");
    CHECK(has, "this build needs a processor with %s", level);
}

// ---- where things lie
static void layout(void) {
    uint64_t behind = 0, end;
    const char *before = "the start of memory";
    printf("layout: %d modules\n", rt_layout_count);
    for (const RtLayoutEntry *l = rt_layout; l < rt_layout + rt_layout_count; l++) {
        printf("  %-8s base %#llx  size %#10llx  end %#llx\n", l->name, (U)l->base, (U)l->size, (U)(l->base + l->size));
        CHECK(l->size, "%s is empty", l->name);
        CHECK(!(l->base & 0xffff), "%s does not begin at a multiple of 64 KiB", l->name);
        CHECK(l->base >= behind, "%s begins inside %s", l->name, before);
        CHECK(l->base + l->size <= RT_KERNEL_BASE, "%s reaches into the kernel's memory", l->name);
        CHECK(plat_mem_state(l->base, l->base + 1, &end) == PLAT_MEM_RESERVED, "%s lies where nothing was set aside", l->name);
        behind = l->base + l->size, before = l->name;
    }
    const RtGuestLayout *g = mem_layout();
    printf("guest memory: aslr %#llx+%#llx stack %#llx heap %#llx alias %#llx+%#llx kernel %#llx host functions %#llx\n", (U)g->aslr.base, (U)g->aslr.size,
           (U)g->stack.base, (U)g->heap.base, (U)g->alias.base, (U)g->alias.size, (U)g->kernel.base, (U)g->hostfn.base);
    CHECK(g->heap.base + g->heap.size <= g->alias.base && g->alias.base + g->alias.size <= rt_layout[0].base, "heap, alias region and modules overlap");
}

// ---- the table of functions: an address where one begins leads to it, every other to nothing
static void functions(const RtModule *mods, int n) {
    U all = 0;
    for (const RtModule *m = mods; m < mods + n; m++) {
        const RtLayoutEntry *l = rt_layout, *none = rt_layout + rt_layout_count;
        while (l < none && strcmp(l->name, m->name)) l++;
        CHECK(l < none && l->base == m->base && l->size == m->size, "%s is linked for another place than the layout's", m->name);
        U lost = 0, extra = rt_dispatch_lookup(m->base - 4) != NULL;
        for (uint64_t k = 0; k < m->count; k++) {
            uint64_t a = m->addrs[k];
            if (rt_dispatch_lookup(a) != (const void *)m->fns[k] && lost++ < 5) printf("  FAIL: %s: function %llu at %#llx is not found\n", m->name, (U)k, (U)a);
            int next = k + 1 < m->count && m->addrs[k + 1] == a + 4;
            extra += rt_dispatch_lookup(a + 2) || (!next && rt_dispatch_lookup(a + 4));
        }
        wrong += lost != 0;
        CHECK(!extra, "%s: %llu addresses where no function begins lead to one", m->name, extra);
        printf("  %-8s %8llu functions, first %#llx, last %#llx: %s\n", m->name, (U)m->count, m->count ? (U)m->addrs[0] : 0, m->count ? (U)m->addrs[m->count - 1] : 0, lost || extra ? "FAIL" : "ok");
        all += m->count;
    }
    printf("  total    %8llu functions\n", all);
    if (!all) return;
    uint64_t t = plat_now_ns();
    uintptr_t sum = 0;
    for (const RtModule *m = mods; m < mods + n; m++) for (uint64_t k = 0; k < m->count; k++) sum += (uintptr_t)rt_dispatch_lookup(m->addrs[k]);
    __asm__ volatile("" : : "r"(sum));          // or the compiler leaves the loop out
    printf("lookup: %.1f ns per function start (address order)\n", (double)(plat_now_ns() - t) / (double)all);
}

static int answers;
static void answer(Cpu *c) { answers++, c->x[0] *= 6; }

static void own_functions(uint64_t at) {
    Cpu *c = plat_aligned_alloc(sizeof *c, 64);
    memset(c, 0, sizeof *c);
    rt_fpcr_threshold(c);
    CHECK(rt_dispatch_lookup(at) && rt_call(c, at, 1, (uint64_t)7) == 42 && answers == 1 && !c->x[30], "a call of a function of ours goes wrong");
    CHECK(!rt_dispatch_lookup(at + 16), "an address leads to a function of ours that is not there");
    CHECK(rt_dispatch_lookup(RT_RET_HOST), "the way back from rt_call is missing");
    plat_aligned_free(c);
}

// ---- memory, as the game asks the kernel for it
enum { FREE = 0, MAPPED_HEAP = 5, MODULE = 3, STACK = 0xB, RESERVED = 0x10, LIMIT_REACHED = 0x10801 };
enum { NOTHING = 0, READ_WRITE = 3, ANY = 99 };
static int region(uint64_t at, uint64_t base, uint64_t size, uint32_t state, uint32_t may) {        // size 0: any
    RtMemoryInfo q;
    mem_query(at, &q);
    return q.base == base && (!size || q.size == size) && q.state == state && (may == ANY || q.perm == may);
}

static void memory(void) {
    enum { K = 1 << 10, M = 1 << 20 };
    const RtGuestLayout *g = mem_layout();
    int before = wrong;
    uint64_t heap = 0, used = 0;
    CHECK(!mem_set_heap_size(4 * M, &heap) && heap == g->heap.base, "SetHeapSize 4 MiB");
    memset((void *)(uintptr_t)heap, 0xAB, 4 * M);
    CHECK(region(heap + 4 * K, heap, 4 * M, MAPPED_HEAP, READ_WRITE), "QueryMemory on the heap");
    CHECK(mem_set_heap_size(3 * M, &heap), "SetHeapSize takes a size that is no multiple of 2 MiB");

    const uint64_t a = g->alias.base + M, wide = a - 16 * K, stack = g->stack.base + M;
    CHECK(!mem_map_physical(a, 64 * K), "MapPhysicalMemory");
    ST64(a + 32 * K, 0x1234);
    CHECK(!mem_map_physical(wide, 128 * K) && LD64(a + 32 * K) == 0x1234, "MapPhysicalMemory around what is mapped loses its contents");
    CHECK(region(a, wide, 128 * K, MAPPED_HEAP, READ_WRITE), "QueryMemory on physical memory");
    mem_info(7, &used);
    CHECK(used == 4 * M + 128 * K, "GetInfo 7, the memory in use, says %#llx", (U)used);

    ST64(a + 8, 0x99);
    CHECK(!mem_map(stack, a, 16 * K) && LD64(stack + 8) == 0x99, "MapMemory does not bring the contents along");
    ST64(stack + 16, 0x5678);
    CHECK(region(stack, stack, 16 * K, STACK, READ_WRITE), "QueryMemory on a stack");
    CHECK(region(a, a, 0, MAPPED_HEAP, NOTHING), "QueryMemory on what a stack was made of");
    CHECK(mem_unmap_physical(a, 16 * K), "UnmapPhysicalMemory takes a stack's memory away");
    CHECK(!mem_unmap(stack, a, 16 * K) && LD64(a + 16) == 0x5678, "UnmapMemory does not bring the contents back");

    CHECK(!mem_unmap_physical(wide, 128 * K) && region(a, g->alias.base, g->alias.size, FREE, NOTHING), "UnmapPhysicalMemory");
    CHECK(!mem_map_physical(a, 4 * K) && !LD64(a + 16) && !mem_unmap_physical(a, 4 * K), "memory mapped again is not empty");
    // The pool's size depends on settings (TOTK_APP_POOL, TOTK_TEX_HEAP_EXTRA_MB)
    CHECK(mem_map_physical(a, (g->pool + M) & ~(uint64_t)(M - 1)) == LIMIT_REACHED, "MapPhysicalMemory gives more than there is");
    CHECK(region(RT_HOSTFN_BASE + 0x40, RT_HOSTFN_BASE, 0, RESERVED, ANY), "QueryMemory on the functions of ours");
    const uint64_t behind = g->alias.base + g->alias.size;
    CHECK(region(behind + 4 * K, behind, 0, MODULE, ANY), "QueryMemory behind the alias region");
    CHECK(!mem_set_heap_size(0, &heap), "SetHeapSize 0");
    printf("memory: heap, physical memory, stack move, QueryMemory, GetInfo: %s\n", since(before));
}

static void kernel_memory(void) {
    void *a = mem_kernel_alloc(0x200, 16), *b = mem_kernel_alloc(0x2000, 0x1000);
    CHECK((uintptr_t)a - RT_KERNEL_BASE < RT_KERNEL_SIZE && (uintptr_t)a % 16 == 0 && (uintptr_t)b % 0x1000 == 0 && a != b, "the kernel's own memory");
    mem_kernel_free(a, 0x200);
    CHECK(mem_kernel_alloc(0x200, 16) == a, "freed memory of the kernel is not used again");
}

int selftest(void) {
    static RtModule mods[MODULES];
    int n = rt_linked_modules(mods, MODULES);
    float used, total, ours;
    processor();
    layout();
    uint64_t at = hostfn_register("<selftest>", answer), t = plat_now_ns();
    hostfn_seal();
    RtDispatchStats s = rt_dispatch_stats();
    printf("dispatch: %d modules linked, table covers %#llx-%#llx: %llu slots, %.1f MiB reserved, built in %.0f ms\n", n, (U)s.lo, (U)s.hi, (U)s.slots,
           (double)s.table_bytes / (1 << 20), (double)(plat_now_ns() - t) / 1e6);
    CHECK(s.functions, "no functions are linked");
    functions(mods, n);
    own_functions(at);
    kernel_memory();
    memory();
    plat_mem_info(&used, &total, &ours);
    if (ours >= 0) printf("process: working set %.0f MiB\n", ours);
    printf("selftest: %s (%d failures)\n", wrong ? "FAILED" : "passed", wrong);
    return wrong != 0;
}
