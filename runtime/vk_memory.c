// The memory that the game's CPU and the GPU share: puts together what the modules know of it, for the replay and for
// the game's calls. vk_pools.c: what is behind an address. vk_mirror.c, vk_wback.c: copies in video memory, there and back.
// vk_shadow.c: copies in place of importing the game's pages. vk_landing.c: what the GPU has yet to write.
// vk_pagegen.c: what the CPU wrote.
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "gfx.h"
#include "host.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "vk.h"
#include "vk_ahead.h"
#include "vk_blocks.h"
#include "vk_bury.h"
#include "vk_exec.h"
#include "vk_landing.h"
#include "vk_mirror.h"
#include "vk_mverify.h"
#include "vk_pagegen.h"
#include "vk_pools.h"
#include "vk_room.h"
#include "vk_shadow.h"
#include "vk_upload.h"
#include "vk_wback.h"

// ---- frame ahead
// When the frame wait returns a frame early (TOTK_SYNC_AHEAD=1), what the GPU writes into the game's memory may still be on
// its way when the game reads it. vk_landing.c knows the writes, by submission and by part: the replay numbers the parts
// of a submission, unless several threads record it, and each part ends with its writes visible to the CPU.
static int parts_on, part_wrote;        // replay thread: this part counts, and writes into memory the CPU sees
static uint64_t part_now(void) { return parts_on ? vk_sync_part_seq() : 0; }
int vk_mem_parts_on(void) { return part_now() != 0; }
static void part_starts(void) { parts_on = vk_ahead_g.lag && RT_KNOB_ON(vk_ahead_g.parts), part_wrote = 0; }

static uint64_t game_waits, game_wait_ns, game_wait_most;

// The game is about to read this. If it was told that a submission is done and that submission still writes here, it has to
// wait after all. What it reads every frame it does not wait for: it gets the last frame's value, as it would on a slower
// GPU. shadow_read (vk_shadow.c) does the same for shadow storage.
static void game_reads(uint64_t addr, uint64_t size) {
    uint64_t told = nvn_sync_ahead_guard();
    if (!told) return;
    uint64_t over = vk_sync_fence_done(), now = vk_sync_issued();
    int known = land_read_known(addr, size, now);
    Landing l = {0};
    if (!known) l = land_newest(addr, addr + size, over, told + 1);
    // Noted unless a write is coming that the game was not told about: the read after that one has to be exact
    if (known || l.value || !land_newest(addr, addr + size, over, UINT64_MAX).value) land_read_note(addr, size, now);
    if (!l.value) return;
    uint64_t t0 = plat_now_ns();
    {
        NVN_BLOCKING();
        vk_sync_part_wait(l.part, l.value);
    }
    uint64_t t = plat_now_ns() - t0;
    __atomic_fetch_add(&game_waits, 1, __ATOMIC_RELAXED), __atomic_fetch_add(&game_wait_ns, t, __ATOMIC_RELAXED);
    if (t > __atomic_load_n(&game_wait_most, __ATOMIC_RELAXED)) __atomic_store_n(&game_wait_most, t, __ATOMIC_RELAXED);
}

void vk_mem_shadow_read(uint64_t addr, uint64_t size) {
    if (vk_ahead_g.reads && size) game_reads(addr, size);
    if (vk_ahead_on) vk_ahead_invalidate(addr, size);
    if (pools_shadows && size) shadow_read(addr, size);
}

void vk_mem_ahead_log(void) {
    int most;
    uint64_t joined;
    land_stats(&most, &joined);
    rt_log("mem: sync-ahead in place: the game waited for a GPU write it reads %llu times, %.1f ms in all, longest %.2f ms; pending writes at "
           "most %d, joined %llu times", (unsigned long long)game_waits, game_wait_ns / 1e6, game_wait_most / 1e6, most, (unsigned long long)joined);
    if (vk_mirror_on) mirror_ahead_log(), wb_ahead_log();
}

static void shadow_begins(Pool *p, uint64_t addr, uint64_t size, void *arg) { (void)arg, shadow_gpu_begin(p && p->shadow.buffer ? &p->shadow : NULL, addr, size); }
static void shadow_ends(Pool *p, uint64_t addr, uint64_t size, void *arg) { (void)arg, shadow_gpu_end(p && p->shadow.buffer ? &p->shadow : NULL, addr, size); }
// A write into a mirror is no write into the game's memory yet; vk_wback.c notes that one. In the submission that made the
// mirror it may be: another recording thread may have named the game's memory before there was one.
static void in_mirror(Pool *p, uint64_t addr, uint64_t size, void *arg) {
    (void)addr, (void)size;
    *(int *)arg = p && __atomic_load_n(&p->mirror.state, __ATOMIC_ACQUIRE) == MIRROR_ON &&
                  __atomic_load_n(&p->mirror.made, __ATOMIC_RELAXED) != mirror_sub;
}

void vk_mem_gpu_pending(uint64_t addr, uint64_t size) {
    if (vk_ahead_on) vk_ahead_gpu_write(addr, size, AHW_WRITE, 0);
    if (!size) return;
    if (vk_ahead_g.lag) {
        uint64_t value = vk_exec_recording_fence(), part = value ? part_now() : 0;
        int mirrored = 0;
        if (part) part_wrote = 1;
        if (wb_masks()) pool_at(addr, size, in_mirror, &mirrored);
        land_put(addr, addr + size, value ? value : vk_sync_issued() + 1, part, !mirrored);
    }
    if (pools_shadows) pool_at(addr, size, shadow_begins, NULL);
}

void vk_gpu_written(uint64_t addr, uint64_t size) {
    if (pools_shadows && size) pool_at(addr, size, shadow_ends, NULL);
    vk_guest_written(addr, size);
}

// ---- mirrors (vk_mirror.h, vk_wback.h)
int vk_mirror_on;
static int verify_on;
int vk_mem_mirror_on(void) { return vk_mirror_on; }

// TOTK_MEMORY: import leaves the pools where they are, right for a GPU without memory of its own.
static void memory_mode(int discrete, int host_import) {
    static const char *const names[] = {"import", "mirror", "verify"};
    const char *s = cfg_value("TOTK_MEMORY");
    int mode = discrete, chosen = 0;
    for (int i = 0; i < 3; i++) if (!strcmp(s, names[i])) mode = i, chosen = 1;
    if (!chosen && strcmp(s, "auto")) rt_log("mem: TOTK_MEMORY=%s is not import, mirror, verify or auto: auto", s);
    vk_mirror_on = mode > 0, verify_on = mode == 2;
    rt_log("mem: mode %s (%s%s): %s", names[mode], chosen ? "TOTK_MEMORY=" : "auto, ", chosen ? names[mode] : discrete ? "discrete gpu" : "uma",
           mode ? "pools used as buffers get a device-local mirror" : "every CPU-visible pool is imported host memory");
    if (!mode && discrete)
        rt_log("mem: warning: import on a discrete GPU: the GPU reads the game's pools over PCIe on every draw, far slower than mirror (the "
               "auto default on a discrete GPU); use memory = auto unless testing");
    if (mode) mirror_setup();
    // 60 submissions without a write: with 300, 100 of the 257 MiB that were asked about in a fight's frame lay still.
    const char *idle = cfg_get("TOTK_FREEZE_IDLE");
    int set = idle && *idle;
    pg_init(set ? atoi(idle) : 60, set);
    pools_setup(shadow_setup(host_import));
    vk_ahead_init();
}

void vk_mem_use(VkMemSpan *sp, uint64_t n) {
    Mirror *m = &((Pool *)sp->pool)->mirror;
    if (mirror_use(m, sp->offset, n, 1)) sp->buffer = m->buffer;
}
void vk_mem_pick(VkMemSpan *sp, uint64_t n) {
    Mirror *m = &((Pool *)sp->pool)->mirror;
    if (mirror_use(m, sp->offset, n, 0)) sp->buffer = m->buffer;
}

static void gpu_wrote(const VkMemSpan *sp, uint64_t size, int shader) {
    Pool *p = sp->pool;
    if (!p || !size) return;
    if (!p->shadow.buffer) {                // the game's own pages: they must stay writable until the GPU is done
        uint64_t value = vk_exec_recording_fence(), lo = p->mem.lo + sp->offset;
        pg_gpu_writes(lo, lo + size, value ? value : vk_sync_issued() + 1);
    }
    if (p->mirror.state == MIRROR_ON && sp->buffer == p->mirror.buffer) wb_note(&p->mirror, sp->offset, size, shader);
}
void vk_mem_gpu_wrote(const VkMemSpan *sp, uint64_t size) { gpu_wrote(sp, size, 0); }
void vk_mem_gpu_wrote_shader(const VkMemSpan *sp, uint64_t size) { gpu_wrote(sp, size, 1); }

typedef struct { const pool_t *key; uint64_t lo, hi; } Flush;
static void flushed(Pool *p, uint64_t addr, uint64_t size, void *arg) {
    const Flush *f = arg;
    (void)addr, (void)size;
    if (p && p->key == f->key) mirror_flushed(&p->mirror, f->lo, f->hi);
}
void nvn_pool_flushed(const pool_t *key, uint64_t off, uint64_t size) {
    uint64_t lo = (uintptr_t)key->mem;
    if (vk_mirror_on && size && lo) pool_at(lo, 0, flushed, &(Flush){key, lo + off, lo + off + size});
}

void vk_mem_mirror_begin(void) {
    part_starts();
    if (vk_mirror_on) wb_begin(), mirror_begin();
    else if (vk_ahead_on) mirror_changed();     // TOTK_SYNC_AHEAD=check notes a binding when the replay looks it up: again in each
    pg_submission();
}

// Between two parts, on the replay thread: seal, then vk_sync.c brings the shadows up to date, then the copies.
static int up_sealed, back_sealed;
void vk_mem_mirror_seal(void) { if (vk_mirror_on) back_sealed = wb_seal(), up_sealed = mirror_seal(); }
int vk_mem_mirror_pending(void) { return up_sealed || back_sealed; }

static void stages(VkCommandBuffer cb, VkPipelineStageFlags2 after, VkAccessFlags2 written, VkPipelineStageFlags2 before, VkAccessFlags2 used) {
    VkMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = after, .srcAccessMask = written, .dstStageMask = before,
                          .dstAccessMask = used};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &d);
}

void vk_mem_mirror_prologue(VkCommandBuffer cb, uint64_t value) {
    if (!vk_mem_mirror_pending()) return;
    const VkPipelineStageFlags2 all = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, copy = VK_PIPELINE_STAGE_2_COPY_BIT,
                                work = copy | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;   // copies past a mask are compute work
    const VkAccessFlags2 rw = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    stages(cb, all, VK_ACCESS_2_MEMORY_WRITE_BIT, work, rw);
    if (up_sealed) mirror_copies(cb, value);
    if (up_sealed && back_sealed) stages(cb, work, VK_ACCESS_2_MEMORY_WRITE_BIT, copy, VK_ACCESS_2_TRANSFER_READ_BIT);
    if (back_sealed) wb_keep(cb);
    stages(cb, work, VK_ACCESS_2_MEMORY_WRITE_BIT, all, rw);    // a mask's slot is emptied behind this, too
    up_sealed = back_sealed = 0;
}

int vk_mem_mirror_part_end(VkCommandBuffer cb, uint64_t value) {
    uint64_t part = part_now();
    int commands = part && vk_mirror_on ? wb_part(cb, value, part) : 0;
    if (part && part_wrote && !commands) {      // straight into the game's memory
        stages(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
        commands = 1;
    }
    part_starts();
    return commands;
}

int vk_mem_mirror_end(VkCommandBuffer cb, uint64_t value) {
    if (!vk_mirror_on) return 0;
    int commands = wb_end(cb, value, part_now());
    return commands + (verify_on ? mverify_record(cb, value) : 0);
}

void vk_mem_verify_log(void) { if (verify_on) verify_on = 0, mverify_log(); }

// --probe-vkexec
uint64_t vk_mem_mirror_uploaded(void) { return mirror_copied(); }
int vk_mem_mirror_lazy(void) { return vk_mirror_on && mirror_lazy(); }
int vk_mem_mirror_probe(uint64_t addr, uint64_t n) {
    VkMemSpan sp;
    if (!vk_mirror_on || !vk_mem_resolve(addr, 1, &sp) || !sp.pool) return 0;
    mirror_begin();
    vk_mem_use(&sp, n ? n : sp.avail);
    return ((Pool *)sp.pool)->mirror.state == MIRROR_ON;
}
int vk_mem_mirror_retry_probe(uint64_t addr, int stage) {
    VkMemSpan sp;
    if (!vk_mirror_on || !vk_mem_resolve(addr, 1, &sp) || !sp.pool) return 0;
    Mirror *m = &((Pool *)sp.pool)->mirror;
    return stage ? mirror_probe_retry(m) * 2 : mirror_probe_refuse(m);
}

// ---- start and end
void vk_mem_class_log(const VkPhysicalDeviceProperties *p, const VkPhysicalDeviceMemoryProperties *m, int host_import) {
    memory_mode(room_setup(p, m), host_import);
}

void vk_mem_shutdown(void) {
    VkCtx *c = vk_ctx();
    if (!c) return;
    vk_upload_flush(1);
    vk_queue_lock();
    vkDeviceWaitIdle(c->device);
    vk_queue_unlock();
    // From here on nothing is in use. What lies in a pool or a block goes before it
    vk_texture_shutdown();
    bury_shutdown(), upload_shutdown(), shadow_shutdown(), blocks_shutdown();
    pools_shutdown(c);
    mirror_shutdown(), wb_shutdown(c);
    pg_shutdown(), land_reset();
}
