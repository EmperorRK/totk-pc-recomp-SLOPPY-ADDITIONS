#include "vk_ubupdate.h"
#include <stdlib.h>
#include <string.h>
#include "coop_core.h"
#include "host.h"
#include "memx.h"
#include "vk_transient.h"
#include "vk_uboverlay.h"

// The game changes small uniform blocks between draws, some 200 times in a submission. A copy into the real buffer needs
// a barrier and so ends the render pass. Instead the new bytes only go to scratch memory. Draws recorded later bind them
// there, draws recorded earlier still read the old ones in the real buffer, and all copies are recorded together in
// front of the next full barrier (vk_passes.c calls vk_exec_ub_flush). Whatever else on the GPU reads the real buffer is
// behind such a barrier. vk_uboverlay.c keeps the books.
//
// That does not work where something else on the GPU wrote the same bytes in this submission: those writes and this one
// keep their order only as commands. Such an update is copied at once (ubo_fits).

static struct {
    uint64_t fence;             // the submission all of this is about
    UboOverlay late;            // which bytes are not in the real buffer yet
    VkExecUpd *list;            // every update of it, in order
    uint32_t n, room;
    uint64_t lo, hi;            // all of them lie in here
} now;

static struct { uint64_t updates, put_off, in_pass, flushes, copies, early, bound, merged, again, mixed; } counts;

static int mode = -1;           // TOTK_UB_OVERLAY; -1: no update yet

static int puts_off(const VkExec *ex) {
    static int between = -1;    // TOTK_UB_OVERLAY_OUT: also outside a pass
    if (mode < 0) mode = rt_knob("UB_OVERLAY", "1"), between = rt_knob("UB_OVERLAY_OUT", "1");
    return RT_KNOB_ON(mode) && (ex->in_pass || RT_KNOB_ON(between));
}

static int current(const VkExec *ex) { return !ex->chunked && now.fence == ex->fence; }

static void open_submission(const VkExec *ex) {
    if (current(ex)) return;
    if (now.late.npending) rt_log("vk: %u uniform updates of submission %llu were never copied", now.late.npending, (unsigned long long)now.fence);
    ubo_reset(&now.late);
    now.fence = ex->fence, now.n = 0, now.lo = UINT64_MAX, now.hi = 0;
}

uint64_t vkub_gen(void) { return now.late.gen; }

// ---- what the updates of the submission hold

static void note(VkExec *ex, const p_update_ub *u) {
    if (ex->chunked) { ex->upd_n++; return; }       // the scan has listed it
    if (now.n == now.room) {
        now.room = now.room ? now.room * 2 : 1024;
        now.list = realloc(now.list, now.room * sizeof *now.list);
        if (!now.list) rt_fatal("vk: out of memory (uniform updates)");
    }
    now.list[now.n++] = (VkExecUpd){u->dst, u->dst + u->size, u->data};     // the bytes stay in the game's command buffer
    if (u->dst < now.lo) now.lo = u->dst;
    if (u->dst + u->size > now.hi) now.hi = u->dst + u->size;
}

int vk_exec_upd_read(const VkExec *ex, uint64_t addr, void *out, size_t n) {
    const VkExecUpd *list = ex->chunked ? ex->upd : now.list;
    uint32_t i = ex->chunked ? ex->upd_n : now.n;
    if (!ex->chunked && (!current(ex) || addr >= now.hi || addr + n <= now.lo)) return 0;
    while (i--) {
        const VkExecUpd *u = &list[i];
        if (addr >= u->hi || addr + n <= u->lo) continue;
        if (addr < u->lo || addr + n > u->hi) return 0;     // only a part of it
        memcpy(out, u->data + (addr - u->lo), n);
        return 1;
    }
    return 0;
}

// ---- the real buffers

static void copy(void *arg, void *src, uint64_t from, void *dst, uint64_t to, uint64_t size) {
    VkExec *ex = arg;
    vkCmdCopyBuffer(ex->cb, (VkBuffer)src, (VkBuffer)dst, 1, &(VkBufferCopy){from, to, size});
    ex->recorded++;
}

int vk_exec_ub_pending(const VkExec *ex) { return current(ex) && now.late.npending; }

// The copies do not overlap, so they need nothing between them; the caller's full barrier follows.
void vk_exec_ub_flush(VkExec *ex) {
    if (!vk_exec_ub_pending(ex)) return;
    const VkMemoryBarrier2 readers = {      // draws recorded earlier still read the old bytes
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
        .srcAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT, .dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT};
    vkCmdPipelineBarrier2(ex->cb, &(VkDependencyInfo){.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &readers});
    ex->recorded++;
    counts.copies += ubo_flush(&now.late, copy, ex), counts.flushes++;
}

void vk_exec_ub_foreign(VkExec *ex, uint64_t addr, uint64_t n) {
    if (mode <= 0 || !n || ex->chunked) return;
    open_submission(ex);
    ubo_foreign(&now.late, addr, addr + n);
}

void vkub_before_write(VkExec *ex, uint64_t addr, uint64_t n) {
    if (!vk_exec_ub_pending(ex) || !ubo_pending_hits(&now.late, addr, addr + n)) return;
    int in_pass = ex->in_pass;
    vk_exec_barrier(ex);        // with the copies in front of it
    if (in_pass) vk_exec_pass_begin(ex);
    counts.early++;
}

void vkub_update(VkExec *ex, const p_update_ub *u) {
    uint64_t end = u->dst + u->size;
    VkMemSpan real;
    if (!u->size) return;
    if (!vk_mem_resolve(u->dst, u->size, &real)) {
        static int32_t said;
        if (!__atomic_exchange_n(&said, 1, __ATOMIC_RELAXED)) rt_log("vk: an update of a uniform block at %#llx, which is no GPU memory, is dropped (logged once)", (unsigned long long)u->dst);
        return;
    }
    int later = 0;
    if (!ex->chunked) {
        open_submission(ex);
        later = puts_off(ex) && ubo_fits(&now.late, u->dst, end);
        if (!later && mode) ubo_retire(&now.late, u->dst, end);
        counts.updates++, counts.put_off += (uint64_t)later, counts.in_pass += !later && ex->in_pass;
    }
    if (!later) vk_exec_barrier(ex);        // the draws before it are done with the old bytes
    VkTransient *mem = vk_exec_transient(ex);
    VkBuffer from;
    VkDeviceSize at;
    MX_CPY(vkt_alloc(mem, u->size, &from, &at), u->data, u->size);
    VK_MEM_PICK(real, u->size);
    VK_AHEAD_READ(real, u->dst, u->size, VK_MUSE_GPU_WRITE);
    if (later) ubo_put(&now.late, u->dst, end, (void *)from, at, (void *)real.buffer, real.offset);
    else copy(ex, (void *)from, at, (void *)real.buffer, real.offset, u->size);
    vk_mem_gpu_wrote(&real, u->size);
    if (!ex->chunked) vk_usnap_drop(u->dst, u->size);       // for a chunk the scan did
    vk_mem_count(real.cls, VK_MUSE_GPU_WRITE, u->size);
    vkt_written(mem, u->dst, u->size);
    note(ex, u);
}

// ---- bindings

// A block of which an update changed a part is put together in scratch memory. The translator declares every block as
// 64 KiB, so that is a large copy, and the next bindings mostly want the same: the other stage of a draw, the next draw.
// A copy stays good while no newer update touches the range (newest names one for good, so it is also of this submission)
// and the rest of the bytes come from the same place (vk_usnap_gen, vk_mem_gen).
typedef struct { uint64_t addr, n, newest, snapshot, map; VkBuffer buf; VkDeviceSize off; } Merged;

static void put_together(uint64_t addr, uint64_t n, uint8_t *to) {
    VkMemSpan span;
    const uint8_t *before = vk_usnap_bytes(addr, n);        // as of the submit
    if (!before && vk_mem_resolve(addr, n, &span)) before = (const uint8_t *)(uintptr_t)addr;
    if (before) MX_CPY(to, before, n);
    else memset(to, 0, n);
    for (const VkExecUpd *u = now.list; u < now.list + now.n; u++) {
        uint64_t lo = u->lo > addr ? u->lo : addr, hi = u->hi < addr + n ? u->hi : addr + n;
        if (lo < hi) memcpy(to + (lo - addr), u->data + (lo - u->lo), hi - lo);
    }
}

int vkub_bind(VkExec *ex, uint64_t addr, uint64_t n, uint64_t align, VkDescriptorBufferInfo *out) {
    static Merged made[256];
    if (mode <= 0 || !current(ex)) return 0;
    uint64_t newest, at;
    void *src;
    UboHit hit = ubo_lookup(&now.late, addr, addr + n, align, &newest, &src, &at);
    if (hit == UBO_MISS) return 0;
    counts.bound++;
    if (hit == UBO_DIRECT) return *out = (VkDescriptorBufferInfo){(VkBuffer)src, at, n}, 1;
    counts.merged++, counts.mixed += (uint64_t)!!ubo_foreign_hits(&now.late, addr, addr + n);
    Merged want = {addr, n, newest, vk_usnap_gen(), vk_mem_gen(), VK_NULL_HANDLE, 0};
    Merged *m = &made[(addr ^ n << 20) * 0xd6e8feb86659fd93ull >> 56];
    if (memcmp(m, &want, offsetof(Merged, buf))) {
        put_together(addr, n, vkt_alloc(vk_exec_transient(ex), n, &want.buf, &want.off));
        *m = want;
    } else {
        counts.again++;
    }
    *out = (VkDescriptorBufferInfo){m->buf, m->off, n};
    return 1;
}

// TOTK_TRACE=perf, called once per submission.
void vk_exec_ub_perf(void) {
    enum { EVERY = 600 };
    static unsigned n;
    if (mode <= 0 || ++n % EVERY) return;
#define EACH(x) ((double)counts.x / EVERY)
    rt_log("perf: a submission's uniform updates: %.1f, %.1f put off, %.1f that ended a pass; %.1f copies in %.2f flushes, %.2f of "
           "them early for a shader's write; bindings of them %.1f, %.1f put together (%.1f again as before, %.1f over other GPU "
           "writes)", EACH(updates), EACH(put_off), EACH(in_pass), EACH(copies), EACH(flushes), EACH(early), EACH(bound),
           EACH(merged), EACH(again), EACH(mixed));
#undef EACH
    memset(&counts, 0, sizeof counts);
}
