// Phase 10B Hardware Ray Tracing — Bindless Material Heap & Per-Draw Material Table.
// See vk_rt_mat.c. The trace shader reads the heap (set 2, binding 0) and RtDrawMeta (set 2, binding 1) to perform the
// barycentric alpha cutout of alpha-tested geometry; the host fills one RtDrawMeta record per G-buffer draw.
#pragma once
#include <stdint.h>
#include "vk.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RT_MAT_SLOTS     4096u
#define RT_MAT_META_RING 4u        // frames in flight the material table must survive, as the slice/instance rings do
#define RT_MAT_META_MAX  16384u    // draws per frame (one record each)

// One per G-buffer draw, indexed by the material id the compactor stores for the draw's triangles.
typedef struct {
    uint32_t tex_slot;   // bindless heap slot of the draw's alpha texture (dummy when none)
    uint32_t flags;      // bit 0: the fragment shader can discard (OpKill / OpDemoteToHelperInvocation)
    float    alpha_cut;  // alpha below this is transparent (0..1)
    uint32_t pad;
} RtDrawMeta;

#define RT_MAT_META_ALPHA 1u

int  vk_rt_mat_init(VkCtx *c);
void vk_rt_mat_release(VkCtx *c);
VkDescriptorSetLayout vk_rt_mat_dsl(void);
VkDescriptorSet vk_rt_mat_set(void);
int  vk_rt_mat_slot(VkImageView view);                      // -1 when the heap is full or not ready
void vk_rt_mat_view_gone(VkImageView view);                 // the view is being released (vk_exec_image_gone)
void vk_rt_mat_dummy_prime(VkCommandBuffer cb);            // first trace dispatch: make the dummy sampleable
uint8_t *vk_rt_mat_meta_ptr(uint32_t ring);                 // one frame's RT_MAT_META_MAX records
void vk_rt_mat_meta_flush(uint32_t ring);                   // before the trace dispatch
uint32_t vk_rt_mat_used(void);

#ifdef __cplusplus
}
#endif
