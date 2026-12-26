// The pipeline of a draw and the dynamic state around it. A context keeps the pipelines it found by the whole state
// they were found for; as long as neither the bound state nor what a draw adds to it moves, the next draw has the
// pipeline of the one before. A command buffer gets only what differs from what it holds.
#pragma once
#include "vk.h"
#include "vk_exec.h"

// What a draw adds to the state objects bound in VkExec.pipe. No padding: compared as bytes.
typedef struct {
    const GfxShader *vs, *fs;
    uint8_t prim, restart, feedback, minus_w;   // as in VkPipeState
    uint8_t hold_alpha;                         // target 0 keeps its alpha
    uint8_t zero[3];
} VkdDraw;

typedef struct VkDrawState VkDrawState;
VkDrawState *vkd_new(int keep);                 // 0: every state is built and looked up, 2: and the kept one compared
void vkd_forget(VkDrawState *d);                // a new command buffer, or the bound state was replaced
void vkd_forget_pipelines(VkDrawState *d);      // the VkPipeInfos are about to go

// The state of the next draw, good until the vkd_state after it. When no pipeline is known for it (vkd_known), the
// caller asks for one and gives it to vkd_found.
const VkPipeState *vkd_state(VkDrawState *d, const VkExec *ex, const VkdDraw *draw);
const VkPipeInfo *vkd_known(const VkDrawState *d);
void vkd_found(VkDrawState *d, const VkPipeInfo *info);

// Binds the pipeline known for the last vkd_state and sets what that state makes dynamic. 0: it has none.
int vkd_record(VkDrawState *d, VkExec *ex);
// The rest, as far as ex->dirty names it: viewport, scissor, depth bias, blend constants, stencil values.
void vkd_record_rest(VkDrawState *d, VkExec *ex);
void vkd_record_compute(VkDrawState *d, VkExec *ex, VkPipeline p);

const VkPipeState *vkd_recorded(const VkDrawState *d);   // by the last vkd_record in this command buffer, or NULL
uint32_t vkd_streams(const VkDrawState *d);              // the vertex bindings that state reads
VkViewport vkd_viewport(VkExec *ex);
uint64_t vkd_wrong(const VkDrawState *d);                // keep 2: kept states that were not the built one
