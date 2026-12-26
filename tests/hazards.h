// Finds a barrier that is missing. A pretended GPU that runs commands in order gives the right bytes without any, so a
// test tells this file, in the order of the queue, what each command reads and writes (hz_use) and each barrier
// (hz_barrier). Two commands that touch the same bytes, one of them writing, need a barrier between them that waits for the
// first and lets the second see it. For one thread. CHECK is the test's.
#pragma once
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "vk.h"

enum { HZ_WRITE = 1,        // else it reads
       HZ_GAME = 2,         // the game's own work, which has its own barriers: never against another of these
       HZ_SAME = 4,         // atomic, or writes what another of these writes: likewise
       HZ_HOST = 8 };       // the CPU reads it later (hz_host)
typedef struct { uint64_t stages, access; } HzScope;
typedef struct { uint64_t lo, hi; HzScope by, sees[4]; int flags, nsees; } HzUse;
static HzUse *hz;
static int hz_n, hz_room;
static uint64_t hz_checked;         // pairs that needed a barrier

#define HZ_ALL VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT         // without the CPU
#define HZ_READS (VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_HOST_READ_BIT)
static int hz_stage(uint64_t mask, uint64_t s) { return mask & s || (mask & HZ_ALL && s & ~(uint64_t)VK_PIPELINE_STAGE_2_HOST_BIT) || (s & HZ_ALL && mask & ~(uint64_t)VK_PIPELINE_STAGE_2_HOST_BIT); }
static int hz_covers(uint64_t mask, uint64_t access) {
    if (mask & VK_ACCESS_2_MEMORY_READ_BIT) mask |= HZ_READS;
    if (mask & VK_ACCESS_2_MEMORY_WRITE_BIT) mask |= ~(uint64_t)HZ_READS;
    return !(access & ~mask);
}
static int hz_seen(const HzUse *u, uint64_t stage, uint64_t access) {
    for (int i = 0; i < u->nsees; i++)
        if ((u->sees[i].stages & stage || (u->sees[i].stages & HZ_ALL && stage != VK_PIPELINE_STAGE_2_HOST_BIT)) &&
            (!(u->flags & HZ_WRITE) || hz_covers(u->sees[i].access, access))) return 1;
    return 0;
}

// For what touches [lo, hi) only.
static inline void hz_barrier_on(const VkMemoryBarrier2 *b, uint64_t lo, uint64_t hi) {
    int left = 0;
    for (int i = 0; i < hz_n; i++) {
        HzUse *u = &hz[i];
        if (u->lo >= hi || lo >= u->hi) { hz[left++] = *u; continue; }
        int first = hz_stage(b->srcStageMask, u->by.stages) && (!(u->flags & HZ_WRITE) || hz_covers(b->srcAccessMask, u->by.access)), on = first;
        for (int k = 0; k < u->nsees && !on; k++) on = hz_stage(b->srcStageMask, u->sees[k].stages);
        if (on) u->sees[u->nsees < 4 ? u->nsees++ : 3] = (HzScope){b->dstStageMask, b->dstAccessMask};
        if (u->flags & HZ_HOST || !hz_seen(u, HZ_ALL, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT)) hz[left++] = *u;
    }
    hz_n = left;
}
static inline void hz_barrier(const VkMemoryBarrier2 *b) { hz_barrier_on(b, 0, UINT64_MAX); }

static inline void hz_use(const void *at, uint64_t size, uint64_t stage, uint64_t access, int flags) {
    uint64_t lo = (uintptr_t)at, hi = lo + size;
    if (!size) return;
    int known = 0;
    for (int i = 0; i < hz_n; i++) {
        const HzUse *u = &hz[i];
        known |= u->lo == lo && u->hi == hi && u->by.stages == stage && u->by.access == access && u->flags == flags && !u->nsees;
        if (u->lo >= hi || lo >= u->hi || !((u->flags | flags) & HZ_WRITE) || u->flags & flags & (HZ_GAME | HZ_SAME)) continue;
        CHECK(hz_seen(u, stage, access)), hz_checked++;
    }
    if (known) return;
    if (hz_n == hz_room) hz = realloc(hz, sizeof *hz * (size_t)(hz_room = hz_room ? hz_room * 2 : 256));
    hz[hz_n++] = (HzUse){lo, hi, {stage, access}, {{0}}, flags, 0};
}

// An image barrier that changes the layout: that writes the image, between the two halves of the barrier.
#define HZ_LAYOUT (1ull << 62)          // a stage of its own
static inline void hz_layout(const VkImageMemoryBarrier2 *b, const void *at, uint64_t size) {
    uint64_t lo = (uintptr_t)at;
    hz_barrier_on(&(VkMemoryBarrier2){.srcStageMask = b->srcStageMask, .srcAccessMask = b->srcAccessMask, .dstStageMask = HZ_LAYOUT, .dstAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT}, lo, lo + size);
    hz_use(at, size, HZ_LAYOUT, VK_ACCESS_2_MEMORY_WRITE_BIT, HZ_WRITE);
    hz_barrier_on(&(VkMemoryBarrier2){.srcStageMask = HZ_LAYOUT, .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT, .dstStageMask = b->dstStageMask, .dstAccessMask = b->dstAccessMask}, lo, lo + size);
}

// The CPU may read from here on, and the next submission begins, behind a barrier of its own.
static inline void hz_host(void) {
    for (int i = 0; i < hz_n; i++) if (hz[i].flags & HZ_HOST) CHECK(hz_seen(&hz[i], VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT)), hz_checked++;
    hz_n = 0;
}
#define HZ_COPY_FROM VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT
#define HZ_COPY_TO VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT
