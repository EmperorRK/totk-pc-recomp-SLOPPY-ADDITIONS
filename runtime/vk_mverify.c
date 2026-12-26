// TOTK_MEMORY=verify: are the mirrors (vk_mirror.h) what the game's memory says? Every submission also copies 4 MiB of them,
// another part each time, into memory the CPU can see, and once it is over they are compared.
#include "vk_mverify.h"

#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"
#include "vk_pagegen.h"

enum { BYTES = 4 << 20, RUNS = BYTES >> GRAIN_BITS, TELL = 16 };
typedef struct { uint64_t sub; int n; VkBuffer buffer; VmaAllocation alloc; const uint8_t *copy; MirrorRun r[RUNS]; } Check;

static uint64_t compared, skipped, wrong;       // pages, the whole run; the completion thread's

// A later submission has written into the pool's memory since: the copy is older than that.
static int overtaken(const Check *c, const Mirror *m) { return __atomic_load_n(&m->written, __ATOMIC_RELAXED) > c->sub; }

static void compare(void *arg) {
    Check *c = arg;
    const uint8_t *copy = c->copy;
    for (int i = 0; i < c->n; copy += c->r[i++].size) {
        const Mirror *m = c->r[i].m;
        for (uint64_t at = 0; at < c->r[i].size; at += PG_PAGE_SIZE) {
            uint64_t addr = m->lo + c->r[i].off + at;
            const uint8_t *is = copy + at, *should = (const uint8_t *)(uintptr_t)addr;
            if (overtaken(c, m)) { skipped++; continue; }
            if (!memcmp(is, should, PG_PAGE_SIZE)) { compared++; continue; }
            // Asked after the comparison, for what was written during it as well
            if (pg_page_written(addr, (uint32_t)c->r[i].past) || overtaken(c, m)) { skipped++; continue; }
            compared++;
            if (wrong++ >= TELL) continue;
            int from = 0, to = (int)PG_PAGE_SIZE - 1;
            while (from < to && is[from] == should[from]) from++;
            while (to > from && is[to] == should[to]) to--;
            rt_log("mem: verify mismatch: pool %#llx+%#llx offset %#llx: bytes %#x..%#x of the page differ, mirror %02x guest %02x at the "
                   "first (submission %llu)", (unsigned long long)m->lo, (unsigned long long)(m->hi - m->lo), (unsigned long long)(addr - m->lo),
                   from, to, is[from], should[from], (unsigned long long)c->sub);
        }
    }
    vmaDestroyBuffer(vk_ctx()->vma, c->buffer, c->alloc);
    free(c);
}

int mverify_record(VkCommandBuffer cb, uint64_t value) {
    static uint64_t next;
    Check *c = calloc(1, sizeof *c);
    if (!c) rt_fatal("vk: out of memory for a check of the mirrors");
    c->n = mirror_pick(&next, c->r, RUNS, BYTES), c->sub = mirror_sub;
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = RUNS << GRAIN_BITS, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST, .requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                  .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VmaAllocationInfo info;
    if (!c->n || vmaCreateBuffer(vk_ctx()->vma, &bi, &ai, &c->buffer, &c->alloc, &info) != VK_SUCCESS) { free(c); return 0; }
    c->copy = info.pMappedData;
    VkMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                          .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT, .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT, .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &d);
    uint64_t at = 0;
    for (int i = 0; i < c->n; at += c->r[i++].size) {
        VkBufferCopy r = {c->r[i].off, at, c->r[i].size};
        vkCmdCopyBuffer(cb, c->r[i].m->buffer, c->buffer, 1, &r);
    }
    b.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT, b.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    b.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT, b.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
    vkCmdPipelineBarrier2(cb, &d);
    vk_completion_add(value, compare, c);
    return c->n + 2;
}

void mverify_log(void) {
    rt_log("mem: verify over the run: pages compared %llu, skipped %llu (written since), mismatches %llu", (unsigned long long)compared,
           (unsigned long long)skipped, (unsigned long long)wrong);
}
