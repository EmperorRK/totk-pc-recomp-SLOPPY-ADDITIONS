#include "vk_drawstate.h"
#include <stdlib.h>
#include <string.h>
#include "host.h"
#include "memx.h"
#include "nvn_hmap.h"
#include "vk_dlaa.h"
#include "vk_rec.h"

enum { ENTRIES = 1024 };

typedef struct {
    const VkPipeInfo *info;     // NULL: free
    VkPipeState s;
    VkVtxIn *input;             // the vertex input made from s, once it was recorded
} Entry;

struct VkDrawState {
    int keep;
    // the last vkd_state
    VkdDraw draw;
    uint64_t gen;               // VkExec.pipe_gen then
    int fresh;                  // gen says something
    Entry *at;                  // the entry that has its state, NULL while none does
    Entry *place;               // where vkd_found puts it
    VkPipeState next;           // the state itself, while no entry has it
    // the command buffer
    VkPipeline bound[2];        // graphics, compute
    const Entry *recorded;
    int dynamic;                // it holds the dynamic state the last vkd_record left
    uint32_t streams;
    int bias;                   // what vk_pipeline_volume_bias said for the depth bias recorded
    uint64_t wrong;
    Entry entry[ENTRIES];
};

VkDrawState *vkd_new(int keep) {
    VkDrawState *d = calloc(1, sizeof *d);
    if (!d) rt_fatal("vk: out of memory (draw state)");
    d->keep = keep;
    return d;
}

void vkd_forget(VkDrawState *d) {
    d->fresh = 0;
    d->bound[0] = d->bound[1] = VK_NULL_HANDLE;
    d->recorded = NULL, d->dynamic = 0;
}

void vkd_forget_pipelines(VkDrawState *d) {
    vkd_forget(d);
    for (int i = 0; i < ENTRIES; i++) free(d->entry[i].input), d->entry[i].input = NULL, d->entry[i].info = NULL;
    d->at = d->place = NULL;
}

static void build(VkPipeState *s, const VkExec *ex, const VkdDraw *w) {
    MX_CPY(s, &ex->pipe, sizeof *s);
    s->vs = w->vs, s->fs = w->fs;
    s->prim = w->prim, s->prim_restart = w->restart;
    s->feedback = w->feedback;
    s->depth_minus_w = w->minus_w;
    s->y_flip = 1;
    if (w->hold_alpha) s->chmask.mask &= ~8u;
}

const VkPipeState *vkd_state(VkDrawState *d, const VkExec *ex, const VkdDraw *draw) {
    int same = d->keep && d->fresh && d->at && d->gen == ex->pipe_gen && MX_EQ(&d->draw, draw, sizeof *draw);
    if (same && d->keep == 1) return &d->at->s;
    build(&d->next, ex, draw);
    if (same && memcmp(&d->next, &d->at->s, sizeof d->next) && d->wrong++ < 8)
        rt_log("vk: draw state check: program %llu: the kept state is another", (unsigned long long)ex->prog_serial);
    d->draw = *draw, d->gen = ex->pipe_gen, d->fresh = 1;
    if (d->at && MX_EQ(&d->at->s, &d->next, sizeof d->next)) return &d->at->s;   // changed back and forth
    d->place = &d->entry[nvn_hm_hash(&d->next, sizeof d->next) % ENTRIES];
    d->at = d->place->info && MX_EQ(&d->place->s, &d->next, sizeof d->next) ? d->place : NULL;
    return d->at ? &d->at->s : &d->next;
}

const VkPipeInfo *vkd_known(const VkDrawState *d) { return d->at ? d->at->info : NULL; }

void vkd_found(VkDrawState *d, const VkPipeInfo *info) {
    if (d->at) return;
    Entry *e = d->place;
    if (d->recorded == e) d->recorded = NULL;   // the command buffer still holds it, but nothing says any more what that is
    free(e->input);
    e->input = NULL, e->info = info;
    MX_CPY(&e->s, &d->next, sizeof e->s);
    d->at = e;
}

static int bind(VkDrawState *d, VkExec *ex, int compute, VkPipeline p) {
    if (d->bound[compute] == p) return 0;
    vkCmdBindPipeline(ex->cb, compute ? VK_PIPELINE_BIND_POINT_COMPUTE : VK_PIPELINE_BIND_POINT_GRAPHICS, p);
    d->bound[compute] = p;
    ex->recorded++;
    return 1;
}

void vkd_record_compute(VkDrawState *d, VkExec *ex, VkPipeline p) { bind(d, ex, 1, p); }

int vkd_record(VkDrawState *d, VkExec *ex) {
    Entry *e = d->at;
    // read again for every draw: an optimised build takes the place of the first one
    VkPipeline p = e ? __atomic_load_n(&e->info->pipeline, __ATOMIC_ACQUIRE) : VK_NULL_HANDLE;
    if (!p) return 0;
    bind(d, ex, 0, p);
    if (d->recorded == e) return 1;
    // All pipelines declare the same dynamic state, so binding one leaves it as it was
    uint32_t commands;
    d->streams = vk_pipeline_set_dynamic_delta(ex->cb, &e->s, d->dynamic, &e->input, &commands);
    d->recorded = e, d->dynamic = 1;
    ex->recorded += commands != 0;
    int bias = vk_pipeline_volume_bias(&e->s);
    if (bias != d->bias) d->bias = bias, ex->dirty |= VK_EXEC_DIRTY_DEPTH_BIAS;
    return 1;
}

const VkPipeState *vkd_recorded(const VkDrawState *d) { return d->recorded ? &d->recorded->s : NULL; }
uint32_t vkd_streams(const VkDrawState *d) { return d->streams; }
uint64_t vkd_wrong(const VkDrawState *d) { return d->wrong; }

// NVN's window origin is the upper left with y up, so the viewport is turned over by a negative height.
VkViewport vkd_viewport(VkExec *ex) {
    float r[4] = {0, 0, (float)ex->pass_w, (float)ex->pass_h};
    if (ex->has_vp)
        for (int i = 0; i < 4; i++) r[i] = ex->vp[0][i] * (ex->pass_scale > 1 ? (float)ex->pass_scale : 1.0f);
    if (r[2] < 1) r[2] = 1;
    if (r[3] < 1) r[3] = 1;
    VkViewport v = {.x = r[0], .y = r[1] + r[3], .width = r[2], .height = -r[3],
                    .minDepth = ex->depth_range[0], .maxDepth = ex->depth_range[1]};
    vk_dlaa_viewport(ex, &v);   // the jitter
    return v;
}

void vkd_record_rest(VkDrawState *d, VkExec *ex) {
    uint32_t due = ex->dirty, n = 0;
    VkCommandBuffer cb = ex->cb;
    if (!due) return;
    ex->dirty = 0;
    if (due & VK_EXEC_DIRTY_VIEWPORT) {
        VkViewport v = vkd_viewport(ex);
        vkCmdSetViewportWithCount(cb, 1, &v), n++;
    }
    if (due & VK_EXEC_DIRTY_SCISSOR) {
        VkRect2D r = vk_exec_scissor(ex);
        vkCmdSetScissorWithCount(cb, 1, &r), n++;
    }
    if (due & VK_EXEC_DIRTY_DEPTH_BIAS) {
        const p_poly_offset *o = &ex->poly_offset;
        float k = (float)d->bias;
        if (d->bias) vkCmdSetDepthBias(cb, k * VOLUME_BIAS_UNITS, 0, k * VOLUME_BIAS_SLOPE);
        else vkCmdSetDepthBias(cb, o->units, o->clamp, o->factor);
        n++;
    }
    if (due & VK_EXEC_DIRTY_BLEND_CONST) vkCmdSetBlendConstants(cb, ex->blend_color), n++;
    if (due & VK_EXEC_DIRTY_STENCIL) {
        static const VkStencilFaceFlags face[2] = {VK_STENCIL_FACE_FRONT_BIT, VK_STENCIL_FACE_BACK_BIT};
        for (int f = 0; f < 2; f++) {
            vkCmdSetStencilReference(cb, face[f], ex->st_ref[f]);
            vkCmdSetStencilCompareMask(cb, face[f], ex->st_vmask[f]);
            vkCmdSetStencilWriteMask(cb, face[f], ex->st_wmask[f]);
            n += 3;
        }
    }
    ex->recorded += n;
}
