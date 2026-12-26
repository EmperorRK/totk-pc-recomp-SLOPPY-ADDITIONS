// The replay of a submission: its ops in order, each to the file that carries it out, and the state they set. Targets,
// passes, barriers and clears: vk_passes.c. Draws, bindings and dispatches: vk_exec_draw.c. Copies, counters, events and
// conditions: vk_exec_xfer.c. A submission spread over threads: vk_chunks.c, which plays its chunks through exec_ops too.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "nvn_tex.h"
#include "platform/platform.h"
#include "tex.h"
#include "vk_exec_int.h"
#include "vk_dlaa.h"
#include "vk_passes.h"

const uint16_t op_kinds[OP_COUNT_] = {
    [OP_DRAW] = OPK_DRAW, [OP_DRAW_IDX] = OPK_DRAW, [OP_DRAW_IDX_IND] = OPK_DRAW,
    [OP_DISPATCH] = OPK_DISPATCH | OPK_ENDS | OPK_FLUSH, [OP_DISPATCH_IND] = OPK_DISPATCH | OPK_ENDS | OPK_FLUSH,
    [OP_BIND_PROGRAM] = OPK_BIND, [OP_BIND_STATE] = OPK_BIND, [OP_BIND_VATTR] = OPK_BIND, [OP_BIND_VSTREAM] = OPK_BIND,
    [OP_BIND_VBUF] = OPK_BIND, [OP_BIND_UBO] = OPK_BIND, [OP_BIND_SSBO] = OPK_BIND, [OP_BIND_TEX] = OPK_BIND,
    [OP_BIND_SAMP] = OPK_BIND, [OP_BIND_IMG] = OPK_BIND,
    [OP_UPDATE_UB] = OPK_UPDATE | OPK_ENDS | OPK_WRITES,
    [OP_COPY_B2B] = OPK_XFER | OPK_COPY | OPK_ENDS | OPK_FLUSH | OPK_WRITES,
    [OP_COPY_T2B] = OPK_XFER | OPK_COPY | OPK_ENDS | OPK_FLUSH | OPK_WRITES,
    [OP_COPY_B2T] = OPK_XFER | OPK_COPY | OPK_ENDS | OPK_FLUSH, [OP_COPY_T2T] = OPK_XFER | OPK_COPY | OPK_ENDS | OPK_FLUSH,
    [OP_CLEAR_TEX] = OPK_XFER | OPK_COPY | OPK_ENDS | OPK_FLUSH,
    [OP_CLEAR_BUF] = OPK_XFER | OPK_ENDS | OPK_FLUSH | OPK_WRITES,
    [OP_REPORT_COUNTER] = OPK_XFER | OPK_FLUSH, [OP_RESET_COUNTER] = OPK_XFER | OPK_FLUSH, [OP_RENDER_COND] = OPK_XFER | OPK_FLUSH,
    [OP_RENDER_ENABLE] = OPK_XFER, [OP_SIGNAL_EVENT] = OPK_XFER,
    [OP_BARRIER] = OPK_ENDS,
};

// ---- the contexts

static VkExec queue;                       // the state of the game's queue; records what is not given to chunks
static _Thread_local VkExec *recording;    // the context this thread records with

uint64_t vk_exec_recording_fence(void) { return recording ? recording->fence : 0; }
uint32_t vk_exec_replay_pos(void) { return recording && recording->chunked ? recording->pos : UINT32_MAX; }
int vk_exec_part_mark(void) { return recording && !recording->chunked ? recording->part_start : 0; }

void vk_exec_contexts(void (*fn)(VkExec *ex)) {
    fn(&queue);
    chunks_contexts(fn);
}

void exec_reset(VkExec *ex) {
    memset(ex, 0, sizeof *ex);
    vk_pipe_state_defaults(&ex->pipe);
    for (int face = 0; face < 2; face++) ex->st_vmask[face] = ex->st_wmask[face] = 0xff;
    ex->depth_range[1] = 1;
    ex->bmerge = (uint8_t)vk_exec_barrier_merge_on();
    vk_exec_dirty_all(ex);
}

void exec_bound_lost(VkExec *ex) {
    ex->dirty = VK_EXEC_DIRTY_ALL;
    vk_exec_draw_new_cb(ex);
}

void exec_here(VkExec *ex) { recording = ex; }

void exec_begin(VkExec *ex, VkCommandBuffer cb, uint64_t fence) {
    ex->cb = cb, ex->fence = fence;
    ex->recorded = ex->part_start = ex->split_draws = 0;
    ex->in_pass = ex->hwrt_pass_cap = ex->hwrt_xfb_active = 0;
    ex->mark = NULL, ex->mark_passes = ex->mark_dispatches = 0;
    ex->rt_resolved = 0;         // the images may be others by now
    ex->barrier_at = -1;         // the last command buffer ended with a barrier, but this one is another's to order
    ex->nfbl = 0;                // and left every image in GENERAL
    ex->fbl_serial++;
    ex->dirty = VK_EXEC_DIRTY_ALL;
    ex->pos = 0;
    exec_here(ex);
}

// ---- commands at the place this thread records (vk_texfirst.c)

VkCommandBuffer vk_exec_inline_begin(int *reopen) {
    VkExec *ex = recording;
    *reopen = ex && ex->cb && ex->in_pass;
    if (!ex || !ex->cb) return VK_NULL_HANDLE;
    vk_exec_barrier(ex);
    return ex->cb;
}

void vk_exec_inline_end(int reopen) {
    recording->recorded++;
    if (reopen) vk_exec_pass_begin(recording);
}

typedef struct { VkBuffer buffer; VmaAllocation memory; } Passing;

static void passed(void *p) {
    Passing *b = p;
    vmaDestroyBuffer(vk_ctx()->vma, b->buffer, b->memory);
    free(b);
}

VkBuffer vk_exec_inline_buffer(VkDeviceSize size) {
    Passing b;
    VkBufferCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size,
                             .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    Passing *kept = malloc(sizeof *kept);
    if (!kept || vmaCreateBuffer(vk_ctx()->vma, &ci, &ai, &b.buffer, &b.memory, NULL) != VK_SUCCESS) {
        free(kept);
        return VK_NULL_HANDLE;
    }
    *kept = b;
    vk_completion_add_free(recording->fence, passed, kept);
    return b.buffer;
}

// ---- parts

// The Switch's GPU starts on commands as they are submitted; a Vulkan command buffer starts only when all of it is
// recorded. So a submission goes to the queue in parts, each once it holds draws_at_least draws and dispatches and took
// ns_at_least of our time, between two passes. The time is there because handing a part over costs about 40 us: a fight of
// 2,000 draws made 15 parts without it. The GPU needs only a fraction of the time we take, so it still starts early.
// A part loses what is bound, nothing else: barriers reach over all that was submitted before, layouts belong to the
// images, queries end with their pass, and only the last part signals the submission's value.
static struct { int ready, draws_at_least; uint64_t ns_at_least; } parts;
uint64_t exec_parts;

static void settings(void) {
    if (parts.ready) return;
    parts.ready = 1;
    int draws = cfg_int("TOTK_SPLIT_DRAWS"), us = cfg_int("TOTK_SPLIT_US");
    parts.draws_at_least = draws > 0 ? draws : 0;
    parts.ns_at_least = us > 0 ? 1000ull * (unsigned)us : 0;
    if (parts.draws_at_least)
        rt_log("vk: a submission goes to the GPU in parts of at least %d draws and %d us", draws, us > 0 ? us : 0);
    else
        rt_log("vk: a submission goes to the GPU as a whole");
}

// --probe-vkexec: other limits from now on (0 draws: no parts); the parts so far.
uint64_t vk_exec_split_set(int draws, int us) {
    settings();
    parts.draws_at_least = draws, parts.ns_at_least = us > 0 ? 1000ull * (unsigned)us : 0;
    return exec_parts;
}

static void part_due(VkExec *ex) {
    if (ex->in_pass || (parts.ns_at_least && kern_now_ns() - ex->part_t0 < parts.ns_at_least)) return;   // asked again soon
    ex->split_draws = 0;
    if (ex->recorded == ex->part_start) return;
    // What the GPU writes in a part counts as written at its end (vk_mem_mirror_part_end). Uniform updates still kept back
    // are written now: in the next part they would come after the merge into guest memory that closes their ranges, and
    // after the signal those who read them wait for.
    if (vk_mem_parts_on() && vk_exec_ub_pending(ex)) vk_exec_barrier(ex);
    ex->recorded += vk_mem_mirror_part_end(ex->cb, ex->fence);
    ex->cb = vk_sync_split();
    exec_bound_lost(ex);
    ex->part_start = ex->recorded, ex->part_t0 = kern_now_ns();
    exec_parts++;
}

// ---- ops

#define CHANGE(field, value) do { uint8_t v_ = (value); if (field != v_) field = v_, ex->pipe_gen++; } while (0)

int exec_state_op(VkExec *ex, uint32_t op, const void *payload) {
    switch (op) {
    case OP_VIEWPORTS: {
        const p_viewports *p = payload;
        int from = p->first > 0 ? p->first : 0, to = p->first + p->n < 16 ? p->first + p->n : 16;
        if (from < to) memcpy(ex->vp[from], p->v[from - p->first], sizeof ex->vp[0] * (size_t)(to - from));
        ex->has_vp = 1, ex->dirty |= VK_EXEC_DIRTY_VIEWPORT;
        return 1;
    }
    case OP_DEPTH_RANGE: {
        const p_depth_range *p = payload;
        ex->depth_range[0] = p->n, ex->depth_range[1] = p->f;
        ex->dirty |= VK_EXEC_DIRTY_VIEWPORT;
        return 1;
    }
    case OP_SCISSOR: {
        const p_scissor *p = payload;
        ex->scissor = *p;
        ex->has_scissor = 1, ex->dirty |= VK_EXEC_DIRTY_SCISSOR;
        return 1;
    }
    case OP_STENCIL: {   // one of the three values, for the front (bit 0), the back (bit 1) or both
        const p_stencil *p = payload;
        uint32_t *of = p->which == 0 ? ex->st_vmask : p->which == 1 ? ex->st_wmask : ex->st_ref;
        uint32_t to = (uint32_t)(p->which == 0 ? p->value_mask : p->which == 1 ? p->mask : p->ref);
        if (p->face & 1) of[0] = to;
        if (p->face & 2) of[1] = to;
        ex->dirty |= VK_EXEC_DIRTY_STENCIL;
        return 1;
    }
    case OP_POLY_OFFSET: {
        const p_poly_offset *p = payload;
        ex->poly_offset = *p, ex->dirty |= VK_EXEC_DIRTY_DEPTH_BIAS;
        return 1;
    }
    case OP_BLEND_COLOR: {
        const p_blend_color *p = payload;
        memcpy(ex->blend_color, p->rgba, sizeof ex->blend_color), ex->dirty |= VK_EXEC_DIRTY_BLEND_CONST;
        return 1;
    }
    case OP_PRIM_RESTART: {
        const p_prim_restart *p = payload;
        ex->prim_restart = *p;
        return 1;
    }
    case OP_DEPTH_CLAMP: CHANGE(ex->pipe.depth_clamp, ((const p_flag *)payload)->value != 0); return 1;
    case OP_RASTER_DISCARD: CHANGE(ex->pipe.raster_discard, ((const p_flag *)payload)->value != 0); return 1;
    case OP_COPY_STRIDE: ex->copy_stride = ((const p_copy_stride *)payload)->stride; return 1;
    case OP_SET_SAMP_POOL: ex->samp_pool = ((const p_set_pool *)payload)->pool; return 1;
    case OP_SET_TEX_POOL:   // every handle may name another texture now
        ex->tex_pool = ((const p_set_pool *)payload)->pool;
        ex->tex_serial++, ex->fs_tex_serial++;
        return 1;
    case OP_FENCE_SYNC: return 1;   // signalled when the submission is done (nvn_sync.c)
    default: return 0;
    }
}

static void play(VkExec *ex, uint32_t op, const void *payload) {
    uint32_t kind = op_kinds[op];
    if (kind & (OPK_BIND | OPK_DRAW | OPK_DISPATCH | OPK_UPDATE)) {
        ex->fr.draws_seen += (kind & OPK_DRAW) != 0, ex->fr.dispatches += (kind & OPK_DISPATCH) != 0;
        ex->split_draws += (kind & (OPK_DRAW | OPK_DISPATCH)) != 0;
        vk_exec_op_draw(ex, op, payload);
        return;
    }
    if (kind & OPK_XFER) {
        ex->fr.copies += kind & OPK_COPY && op != OP_CLEAR_TEX;
        if (vk_dump_armed && kind & OPK_COPY) vk_dump_copy(ex, op, payload);
        vk_exec_op_xfer(ex, op, payload);
        return;
    }
    switch (op) {
    case OP_SET_RT: {
        int open = ex->in_pass;
        if (!memcmp(&ex->rt, payload, sizeof ex->rt)) return;   // the pass goes on
        vk_exec_pass_end(ex);                                   // with the targets it had
        passes_set(ex, payload);
        ex->fr.pass_end_rt += open != 0;
        return;
    }
    case OP_BARRIER: passes_barrier(ex, ((const p_barrier *)payload)->bits); return;
    case OP_CLEAR_COLOR: passes_clear_color(ex, payload); return;
    case OP_CLEAR_DS: passes_clear_depth(ex, payload); return;
    default:
        if (!exec_state_op(ex, op, payload)) rt_fatal("vk: the replay does not know op %s", nvn_op_name(op));
    }
}

void exec_ops(VkExec *ex, OpCursor *c, uint32_t end) {
    const op_hdr *h;
    while (ex->pos != end && (h = ops_next(c))) {
        if (ex->chunked) {
            while (ex->job_i < ex->njobs && ex->jobs[ex->job_i].pos == ex->pos) chunks_run_planned(ex, h);
            // How many ops before now may have written uniforms: the snapshot's copies from before those are stale.
            ex->drop_n += (op_kinds[h->op] & OPK_WRITES) != 0;
            if (ex->wpos_i < ex->wpos_end && ex->wpos[ex->wpos_i] == ex->pos + 1) ex->drop_n++, ex->wpos_i++;
        }
        ex->pos++;
        play(ex, h->op, nvn_op_payload(h));
        if (parts.draws_at_least && ex->split_draws >= parts.draws_at_least && !ex->chunked) part_due(ex);
    }
}

// ---- a submission

static void summary(uint64_t *submissions) {   // TOTK_TRACE=perf
    vk_exec_ub_perf();
    if (*submissions < 240) return;
    rt_log("perf: replay command buffer parts per submission %.2f", 1 + (double)exec_parts / (double)*submissions);
    chunks_summary(*submissions);
    *submissions = exec_parts = 0;
}

int vk_exec_record(VkCommandBuffer cb, const uint64_t *handles, int n, uint64_t fence) {
    static int opened;
    static uint64_t submissions;
    VkExec *ex = &queue;
    nvn_inject_replay();
    uint64_t since = kern_now_ns();
    vk_exec_drawcut_begin();
    if (!opened) {
        opened = 1;
        settings(), passes_open();
        exec_reset(ex);
        vk_dump_init();
    }
    for (int i = 0; i < n; i++)
        if (!handles[i]) rt_fatal("vk: recording %d of %d of a submission is null", i, n);
    // The targets stay set from one submission to the next and are compared by address (passes_set).
    const tex_t *keep[9] = {[8] = ex->rt.depth};
    memcpy(keep, ex->rt.color, sizeof ex->rt.color);
    nvn_pins_sweep(nvn_submit_count(), keep, 9);

    exec_begin(ex, cb, fence);
    ex->part_t0 = kern_now_ns();
    ex->fr.submits++;
    if (n > 0 && !chunks_record(ex, handles, n, since)) {
        vk_mem_mirror_begin();
        vk_usnap_begin(handles, n, fence);
        OpCursor c = ops_of(handles, n);
        exec_ops(ex, &c, UINT32_MAX);
    }
    vk_exec_pass_end(ex);
    if (vk_dlaa_fg_on) vk_dlaa_sub_end(ex);   // frame generation, behind all of the submission's parts
    exec_here(NULL);
    if (ex->recorded) vk_exec_barrier(ex);    // in front of the next submission
    vk_exec_draw_flush(ex);
    if (n > 0) {
        ex->recorded += vk_mem_mirror_end(ex->cb, fence);   // what the GPU wrote into mirrors goes to guest memory
        vk_usnap_end(fence);
        submissions++;
    }
    ex->cb = VK_NULL_HANDLE;
    exec_counted(ex);
    if (n > 0 && rt_trace & RT_TRACE_PERF) summary(&submissions);
    return ex->recorded;   // the last part has the barrier at least
}

// ---- counts of a frame (TOTK_TRACE=gfx)

VkExecFrame vk_exec_frame;

void exec_counted(VkExec *ex) {
    uint64_t *sum = (uint64_t *)&vk_exec_frame, *own = (uint64_t *)&ex->fr;
    for (size_t i = 0; i < sizeof ex->fr / sizeof *own; i++) sum[i] += own[i];
    memset(&ex->fr, 0, sizeof ex->fr);
}

// The textures the frame wrote, by their storage.
#define WRITTEN 64
static struct { const uint8_t *mem; uint32_t w, h, format, times; } written[WRITTEN];
static int nwritten;
static PlatMutex written_lock = PLAT_MUTEX_INIT;

void vk_exec_frame_written(const tex_t *t) {
    if (!t || !(rt_trace & RT_TRACE_GFX)) return;
    plat_mutex_lock(&written_lock);
    int i = 0;
    while (i < nwritten && written[i].mem != t->mem) i++;
    if (i == nwritten && i < WRITTEN) {
        nwritten++;
        written[i].mem = t->mem, written[i].times = 0;
        written[i].w = t->d.width, written[i].h = t->d.height, written[i].format = (uint32_t)t->d.format;
    }
    if (i < WRITTEN) written[i].times++;
    plat_mutex_unlock(&written_lock);
}

void vk_exec_frame_log(const tex_t *shown, uint64_t frame) {
    if (!(rt_trace & RT_TRACE_GFX)) return;
    char list[1024] = "";
    size_t at = 0;
    int hit = 0;
    plat_mutex_lock(&written_lock);
    for (int i = 0; i < nwritten; i++) {
        hit |= shown && written[i].mem == shown->mem;
        if (at < sizeof list)
            at += (size_t)snprintf(list + at, sizeof list - at, " %p:%ux%u/%#x*%u", (const void *)written[i].mem, written[i].w,
                                   written[i].h, written[i].format, written[i].times);
    }
    nwritten = 0;
    plat_mutex_unlock(&written_lock);

#define N(field) (unsigned long long)f.field
    VkExecFrame f = vk_exec_frame;
    memset(&vk_exec_frame, 0, sizeof vk_exec_frame);
    rt_log("frame %llu: submits %llu passes %llu draws %llu/%llu clears %llu copies %llu dispatches %llu",
           (unsigned long long)frame, N(submits), N(passes), N(draws), N(draws_seen), N(clears), N(copies), N(dispatches));
    rt_log("frame %llu: passes ended by targets %llu, by barriers %llu (merged %llu, undone %llu, for unwritten colour %llu, depth "
           "%llu; bits %llu/%llu/%llu/%llu/%llu/%llu/%llu/%llu); feedback: draws %llu barriers %llu restarts %llu layouts %llu "
           "splits %llu", (unsigned long long)frame, N(pass_end_rt), N(pass_end_barrier), N(barrier_merged), N(barrier_undone),
           N(undone_color), N(undone_depth), N(barrier_bit[0]), N(barrier_bit[1]), N(barrier_bit[2]), N(barrier_bit[3]),
           N(barrier_bit[4]), N(barrier_bit[5]), N(barrier_bit[6]), N(barrier_bit[7]), N(fb_draws), N(fb_barriers),
           N(fb_restarts), N(fb_layouts), N(fb_splits));
    if (shown)
        rt_log("frame %llu: shows %p %ux%u/%#x, %s; written:%s", (unsigned long long)frame, (const void *)shown->mem,
               shown->d.width, shown->d.height, (uint32_t)shown->d.format, hit ? "drawn this frame" : "not drawn this frame", list);
#undef N
}
