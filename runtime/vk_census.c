// The log's lines about memory: which pools the game has, what the machine and the driver have given, and how much the GPU
// was made to read of which kind of memory.
#include <stdio.h>
#include <string.h>

#include "host.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "vk.h"
#include "vk_bury.h"
#include "vk_mirror.h"
#include "vk_pagegen.h"
#include "vk_pools.h"
#include "vk_room.h"
#include "vk_shadow.h"

#define MIB(x) ((double)(x) / 1048576.0)
#define U(x) ((unsigned long long)(x))

// ---- traffic
// The replay counts about ten times a draw, one thread at a time: no locked additions. One that meets a reset is lost.
// Other threads that record have a table of their own, added at the end of their part.
int vk_mem_counting = 1;
static int64_t traffic[VK_MCLS_N][VK_MUSE_N];
static _Thread_local int64_t (*own)[VK_MUSE_N];

void vk_mem_count_add(int cls, int use, uint64_t bytes) {
    if (cls < 0 || cls >= VK_MCLS_N || use < 0 || use >= VK_MUSE_N) return;
    if (own) { own[cls][use] += (int64_t)bytes; return; }
    int64_t *t = &traffic[cls][use];
    __atomic_store_n(t, __atomic_load_n(t, __ATOMIC_RELAXED) + (int64_t)bytes, __ATOMIC_RELAXED);
}
void vk_mem_count_local(int64_t (*acc)[VK_MUSE_N]) { own = acc; }
void vk_mem_count_flush(int64_t (*acc)[VK_MUSE_N]) {
    for (int i = 0; i < VK_MCLS_N * VK_MUSE_N; i++)
        if (acc[0][i]) __atomic_fetch_add(&traffic[0][i], acc[0][i], __ATOMIC_RELAXED), acc[0][i] = 0;
}

static void traffic_log(uint64_t frames) {
    static const char *const from[VK_MCLS_N] = {NULL, "host CPU_NO_ACCESS", "host CPU_UNCACHED", "host CPU_CACHED", "device", "scratch"};
    if (!vk_mem_counting) rt_log("mem: traffic not counted (TOTK_DRAWCUT on; =0 counts it)");
    else rt_log("mem: traffic per frame over %llu frames, MiB (bound ranges, not bytes read): class: vertex index uniform storage indirect copy-src "
                "gpu-write cpu-read", U(frames));
    for (int c = 0; c < VK_MCLS_N; c++) {
        char line[160];
        size_t at = 0;
        for (int u = 0; u < VK_MUSE_N; u++)
            at += (size_t)snprintf(line + at, sizeof line - at, " %.2f", MIB(__atomic_exchange_n(&traffic[c][u], 0, __ATOMIC_RELAXED)) / (double)frames);
        if (vk_mem_counting && from[c]) rt_log("mem:   %s:%s", from[c], line);
    }
}

// ---- pools
typedef struct { int kind; uint32_t flags; uint64_t n, bytes; } Group;
typedef struct { Group g[64]; int n; uint64_t count[POOL_KINDS], bytes[POOL_KINDS]; } Groups;

static void into_group(Pool *p, uint64_t addr, uint64_t size, void *arg) {
    Groups *all = arg;
    (void)addr;
    all->count[p->kind]++, all->bytes[p->kind] += size;
    int i = 0;
    while (i < all->n && (all->g[i].kind != p->kind || all->g[i].flags != p->flags)) i++;
    if (i == 64) return;
    if (i == all->n) all->g[all->n++] = (Group){p->kind, p->flags, 0, 0};
    all->g[i].n++, all->g[i].bytes += size;
}

static void pools_log(uint64_t frame) {
    static const char *const kinds[POOL_KINDS] = {"import", "physical", "virtual"};
    static const char *const names[] = {"CPU_NO_ACCESS", "CPU_UNCACHED", "CPU_CACHED", "GPU_NO_ACCESS", "GPU_UNCACHED", "GPU_CACHED", "SHADER_CODE",
                                        "COMPRESSIBLE", "PHYSICAL", "VIRTUAL"};
    Groups all = {0};
    pools_each(into_group, &all);
    rt_log("mem: census at frame %llu: import %llu pools %.1f MiB (%d without a GPU buffer), physical %llu pools %.1f MiB, virtual %llu pools %.1f MiB "
           "of address space", U(frame), U(all.count[POOL_CPU]), MIB(all.bytes[POOL_CPU]), pools_not_imported(), U(all.count[POOL_PHYSICAL]),
           MIB(all.bytes[POOL_PHYSICAL]), U(all.count[POOL_VIRTUAL]), MIB(all.bytes[POOL_VIRTUAL]));
    for (int i = 0; i < all.n; i++) {
        const Group *g = &all.g[i];
        char text[160] = "";
        size_t at = 0;
        for (size_t k = 0; k < sizeof names / sizeof *names; k++)
            if (g->flags >> k & 1) at += (size_t)snprintf(text + at, sizeof text - at, "%s%s", at ? "|" : "", names[k]);
        rt_log("mem:   %s %#x %s: %llu pools, %.1f MiB", kinds[g->kind], g->flags, at ? text : "none", U(g->n), MIB(g->bytes));
    }
}

// ---- the machine and the driver
static void machine_log(uint64_t frame) {
    // A crash report tells the memory in use as well: far more there than here means that it grew while playing
    double ours, used, limit;
    char text[64] = "not counted";
    uint64_t room = vk_mem_host_room();
    plat_commit_info(&ours, &used, &limit);
    if (room != UINT64_MAX) snprintf(text, sizeof text, "%.0f MiB", MIB(room));
    rt_log("mem: commit at frame %llu: this process %.0f MB, the system %.0f of %.0f MB; room for device memory %s", U(frame), ours, used, limit, text);
    heap_meter_log(frame);
    if (frame == 600) heap_meter_tree(0);
    if (mem_heap_lazy()) {
        uint64_t faults, ns, have, whole;
        mem_heap_lazy_stats(&faults, &ns, &have, &whole);
        rt_log("mem: heap at frame %llu: %llu of %llu MiB committed, %llu first-use faults, %.1f ms in all", U(frame), U(have >> 20), U(whole >> 20), U(faults),
               (double)ns / 1e6);
    }
    VkCtx *c = vk_ctx();
    if (!c || !c->vma) return;
    // What the driver counts beyond VMA's blocks is its own: pipelines, command buffers, descriptor pools
    VmaBudget b[VK_MAX_MEMORY_HEAPS];
    vmaGetHeapBudgets(c->vma, b);
    for (uint32_t h = 0; h < c->mem_props.memoryHeapCount; h++) {
        const VmaStatistics *s = &b[h].statistics;
        rt_log("mem: heap %u (flags %#x) at frame %llu: vma %u blocks %.0f MiB, %u allocations %.0f MiB; driver usage %.0f of %.0f MiB", h,
               c->mem_props.memoryHeaps[h].flags, U(frame), s->blockCount, MIB(s->blockBytes), s->allocationCount, MIB(s->allocationBytes), MIB(b[h].usage),
               MIB(b[h].budget));
    }
}

// What holds video memory: to see what grows in a long session.
static void vram_log(uint64_t frame) {
    if (!vk_ctx()) return;
    VmaStatistics held;
    VkTexCensus t;
    uint64_t mirrors, bytes;
    room_blocks(&held), vk_texture_census(&t), mirror_count(&mirrors, &bytes);
    rt_log("mem: vram frame %llu: vma %u blocks %.0f MiB, %u allocations %.0f MiB; textures live %llu (own memory %llu, %.0f MiB), released %llu "
           "(own memory %llu, %.0f MiB); mirrors %llu %.0f MiB; releases pending %d", U(frame), held.blockCount, MIB(held.blockBytes), held.allocationCount,
           MIB(held.allocationBytes), U(t.live), U(t.own_live), MIB(t.bytes_live), U(t.released), U(t.own_released), MIB(t.bytes_released), U(mirrors),
           MIB(bytes), bury_count());
    vk_texture_released_log(frame);
}

static void watch_log(uint64_t frame) {
    static uint64_t last;
    double f = frame > last ? (double)(frame - last) : 1.0;
    PgStats w;
    uint64_t frozen, freezes, by_write, by_other;
    last = frame;
    pg_stats(&w), mem_freeze_stats(&frozen, &freezes, &by_write, &by_other);
    if (rt_trace & RT_TRACE_PERF)
        rt_log("mem: write-watch frame %llu: per frame, every consumer: %.1f queries over %.1f MiB, %.3f ms (%.1f found %.0f written pages, %.3f ms); frozen "
               "%.0f MiB; since the last line: freezes %llu, thaws by a write %llu, by a file read or mapping change %llu, refused %llu", U(frame), w.asked / f,
               MIB(w.bytes) / f, w.ns / f / 1e6, w.dirty_asked / f, w.pages / f, w.dirty_ns / f / 1e6, frozen * 2.0, U(freezes), U(by_write), U(by_other),
               U(w.refused));
    if (w.kept || w.thawed)
        rt_log("mem: frame %llu: regions the GPU writes, since the last line: %llu kept from freezing, %llu frozen ones thawed", U(frame), U(w.kept), U(w.thawed));
}

// Every frame. The long lines come at frame 600, for slow machines whose runs end soon, and at 1800, when the game is in
// the world; with TOTK_TRACE=perf again and again. Traffic is counted from frame 1200 on, when loading is over.
void vk_mem_census(uint64_t frame) {
    static uint64_t since;
    int perf = (rt_trace & RT_TRACE_PERF) != 0;
    mirror_frame(frame), room_frame(frame), heap_meter_frame();
    if (perf && frame % 600 == 0) vram_log(frame);
    if (frame == 600 || frame == 1800 || (perf && frame % 60 == 0)) {
        watch_log(frame);
        if (vk_mirror_on) mirror_log(frame);
        shadow_log(frame);
    }
    if (frame == 1200) {
        for (int i = 0; i < VK_MCLS_N * VK_MUSE_N; i++) __atomic_store_n(&traffic[0][i], 0, __ATOMIC_RELAXED);
        since = frame;
    }
    if (frame == 600 || frame == 1800 || (perf && frame && frame % 1800 == 0)) {
        pools_log(frame), machine_log(frame);
        traffic_log(frame - since);
        since = frame;
    }
}
