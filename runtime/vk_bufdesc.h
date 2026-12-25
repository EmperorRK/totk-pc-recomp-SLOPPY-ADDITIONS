// The descriptor of a uniform or storage buffer a shader binds, from what the game bound.
#pragma once
#include "gfx.h"
#include "nvn_rec.h"
#include "vk.h"
#include "vk_exec.h"

// What one recording context keeps between bindings. Used by its thread alone.
typedef struct VkbfTable VkbfTable;
VkbfTable *vkbf_new(void);
void vkbf_forget(VkbfTable *t);                 // a new command buffer
void vkbf_flush_counts(VkbfTable *t);           // into the summaries all contexts share

// What the driver's constants say of the draw or dispatch being bound.
void vkbf_call(VkbfTable *t, const uint32_t dispatch[3], uint32_t base_instance);      // dispatch NULL: a draw

// Where the shader of the dispatch bound last reads its size, for one only the GPU knows; 0: nowhere. Nothing else will use
// that place. Call it before the binding too, so that nothing earlier does.
int vkbf_take_groups(VkbfTable *t, VkBuffer *buf, VkDeviceSize *off);

// Always a buffer. *lasting 0: made for this one draw. slot: the N of cbuf cN, so c0 is the driver's, c1 the compiler's,
// and the game's own blocks start at 3.
VkDescriptorBufferInfo vkbf_uniform(VkbfTable *t, VkExec *ex, int stage, int slot, int *lasting);
VkDescriptorBufferInfo vkbf_storage(VkbfTable *t, VkExec *ex, int stage, const GfxShaderRes *r, int written, int *lasting);
void vkbf_bound(VkbfTable *t, VkExec *ex, const p_bind_buf *b);     // every OP_BIND_UBO, in order

typedef struct { uint64_t uniform_max, uniform_align, storage_max, storage_align; } VkbfLimits;
const VkbfLimits *vkbf_limits(void);

// Also here: vk_c0_fill and vk_exec_draw_writes (vk_exec.h).
