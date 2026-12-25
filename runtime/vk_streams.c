#include "vk_streams.h"
#include <stdlib.h>
#include <string.h>
#include "host.h"
#include "vk_rec.h"
#include "vk_views.h"

struct VkStreams {
    int keep, open;             // open: the command buffer has all of them bound
    VkStreamSet s;
    int cls[VST_N];             // for the traffic census
    void *pool[VST_N];
    uint32_t fresh, lent;       // fresh: s is what the stream's range gives
    uint64_t gen;               // vk_mem_gen fresh holds for
    uint64_t wrong;
};

VkStreams *vst_new(int keep) {
    VkStreams *v = calloc(1, sizeof *v);
    if (!v) rt_fatal("vk: out of memory (vertex streams)");
    v->keep = keep;
    return v;
}

void vst_forget(VkStreams *v) { v->open = 0, v->fresh = v->lent = 0; }
const VkStreamSet *vst_bound(const VkStreams *v) { return &v->s; }
uint32_t vst_lent(const VkStreams *v) { return v->lent; }
uint64_t vst_wrong(const VkStreams *v) { return v->wrong; }

// 1 when that changed what the stream has
static int put(VkStreams *v, int i, VkBuffer buffer, VkDeviceSize offset, VkDeviceSize size) {
    int same = v->s.buffer[i] == buffer && v->s.offset[i] == offset && v->s.size[i] == size;
    v->s.buffer[i] = buffer, v->s.offset[i] = offset, v->s.size[i] = size;
    return !same;
}

static int look(VkStreams *v, const VkExec *ex, int i) {
    const NVNbufferRange *r = i < VK_PIPE_ZERO_BINDING ? &ex->vbuf[i] : NULL;
    VkMemSpan sp;
    v->cls[i] = 0, v->pool[i] = NULL;
    if (!r || !r->address || !vk_mem_resolve(r->address, 1, &sp)) return put(v, i, vkv_nothing.buf, 0, VKV_ZEROS);
    VkDeviceSize size = r->size && r->size < sp.avail ? r->size : sp.avail;
    VK_MEM_USE(sp, size);
    VK_AHEAD_READ(sp, r->address, size, VK_MUSE_VB);
    v->cls[i] = sp.cls, v->pool[i] = sp.pool;
    return put(v, i, sp.buffer, sp.offset, size);
}

void vst_bind(VkStreams *v, VkExec *ex, uint32_t reads) {
    int fixed = !vk_pipeline_vertex_input_dynamic();    // then strides come with the buffers
    uint64_t gen = vk_mem_gen();                        // before any lookup
    uint32_t changed = 0;
    v->lent = 0;
    if (!v->open) {     // every binding a pipeline may name needs a buffer
        for (int i = 0; i < VST_N; i++) put(v, i, vkv_nothing.buf, 0, VKV_ZEROS), v->cls[i] = 0, v->pool[i] = NULL, v->s.stride[i] = 0;
        changed = VK_PIPE_ALL_BINDINGS, v->open = 1, v->fresh = 0;
    }
    if (gen != v->gen || !v->keep) v->fresh = 0;
    v->gen = gen, v->fresh &= ~ex->dirt.vbuf;
    uint32_t kept = v->keep == 2 ? reads & v->fresh : 0;
    for (uint32_t m = (reads & ~v->fresh) | kept; m; m &= m - 1) {
        int i = __builtin_ctz(m);
        if (!look(v, ex, i)) continue;
        changed |= 1u << i;
        if (kept >> i & 1 && vk_mem_gen() == gen && v->wrong++ < 8)
            rt_log("vk: vertex stream check: program %llu: the kept buffer of stream %d is another", (unsigned long long)ex->prog_serial, i);
    }
    v->fresh |= reads;
    if (fixed)
        for (uint32_t m = reads & 0xffff; m; m &= m - 1) {
            int i = __builtin_ctz(m);
            VkDeviceSize stride = ex->pipe.vstream[i].stride;
            if (v->s.stride[i] != stride) v->s.stride[i] = stride, changed |= 1u << i;
        }
    if (!changed) return;
    // One command from the first to the last changed stream; those between get what they have
    uint32_t lo = (uint32_t)__builtin_ctz(changed), n = 32 - (uint32_t)__builtin_clz(changed) - lo;
    vkCmdBindVertexBuffers2(ex->cb, lo, n, &v->s.buffer[lo], &v->s.offset[lo], &v->s.size[lo], fixed ? &v->s.stride[lo] : NULL);
    ex->recorded++;
    for (uint32_t i = lo; i < lo + n; i++) {
        if (v->cls[i]) vk_mem_count(v->cls[i], VK_MUSE_VB, v->s.size[i]);
        if (v->pool[i] && vk_mem_census_on) vk_mem_bound_note(v->pool[i]);
    }
}

void vst_lend(VkStreams *v, VkExec *ex, int i, VkBuffer buffer, VkDeviceSize offset, VkDeviceSize size) {
    put(v, i, buffer, offset, size);
    v->cls[i] = VK_MCLS_SCRATCH, v->pool[i] = NULL;
    v->fresh &= ~(1u << i), v->lent |= 1u << i;
    int fixed = !vk_pipeline_vertex_input_dynamic();
    vkCmdBindVertexBuffers2(ex->cb, (uint32_t)i, 1, &v->s.buffer[i], &v->s.offset[i], &v->s.size[i], fixed ? &v->s.stride[i] : NULL);
    ex->recorded++;
}
