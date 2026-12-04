// Phase 10A Hardware Ray Tracing — World-Space Static Spatial-Cell BLAS Cache & Multi-Instance World TLAS.
// Manages persistent 64m x 64m world-space static cell BLASes (surviving TotK frustum culling behind the camera),
// per-frame DrawSlice SSBO classification (static vs dynamic/skinned draws), and multi-instance world TLAS builds.
#pragma once
#include <stdint.h>
#include "vk.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct VkSceneCam VkSceneCam;

#define RT_MAX_DRAW_SLICES 4096u
#define RT_STATIC_CELLS    16u
#define RT_CELL_SIZE       64.0f
#define RT_CELL_MAX_TRIS   65536u
#define RT_TLAS_MAX_INST   (1u + RT_STATIC_CELLS)

#define RT_DRAW_STATIC     1u
#define RT_DRAW_CHAR       2u
#define RT_DRAW_ALPHA      4u

int  vk_rt_scene_init(VkCtx *c);
void vk_rt_scene_release(VkCtx *c);
void vk_rt_scene_frame_begin(void);
// One per transform-feedback slice: which triangles a draw streamed, its rt flags, material id (the draw's index in the
// frame's RtDrawMeta table), and the stride / UV offset of its XFB record (32 with UV0, 16 with clip_pos alone).
void vk_rt_scene_record_draw(uint32_t tri_start, uint32_t tri_end, uint32_t flags, uint32_t mat_id, uint32_t stride,
                             uint32_t uv_off);
void vk_rt_scene_upload_slices(VkCtx *c, VkBuffer *buf_out, VkDeviceSize *off_out, VkDeviceSize *size_out, uint32_t *count_out);
void vk_rt_scene_update_and_build(VkCommandBuffer cb, const VkSceneCam *cam,
                                  VkBuffer dyn_vert_buf, VkBuffer tri_meta_buf, uint32_t dyn_tris,
                                  uint64_t dyn_blas_bda, uint64_t scratch_bda,
                                  int static_cache_on, uint32_t *active_cells_out, uint32_t *baked_cells_out);
VkDescriptorSet vk_rt_scene_tlas_set(void);
VkDescriptorSetLayout vk_rt_scene_tlas_dsl(void);
VkDeviceSize vk_rt_scene_min_scratch(void);

#ifdef __cplusplus
}
#endif
