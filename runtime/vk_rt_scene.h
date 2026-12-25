// Hardware ray tracing: the static cell cache (scenery the camera has seen stays traceable behind it), the table of
// captured draws the compactor reads, and the world TLAS. vk_rt_scene.c describes the cache.
#pragma once
#include <stdint.h>
#include "vk.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct VkSceneCam VkSceneCam;

#define RT_MAX_DRAW_SLICES 16384u
// Nine cells surround the camera; the rest keep the columns just left, for a camera that turns back.
#define RT_STATIC_CELLS    12u
#define RT_STATIC_CELLS_MIN 9u   // on a graphics card short of memory: only those around the camera
#define RT_CELL_SIZE       64.0f
#define RT_CELL_MAX_TRIS   131072u
#define RT_TLAS_MAX_INST   (1u + RT_STATIC_CELLS)

#define RT_DRAW_STATIC     1u
#define RT_DRAW_CHAR       2u
#define RT_DRAW_ALPHA      4u
// The slice carries its own clip-to-world transform (a shadow cascade draw); without it the compactor unprojects with
// the main camera, which is only right for draws of the camera's own passes.
#define RT_DRAW_OWN_XFORM  8u
// The draw's position reads none of the per-object blocks (bones c5, c6, place c7): terrain, or the grass and flowers
// that grow on it. The compactor marks the small thin triangles of such a draw as ground cover (TriMeta bit 5), which
// casts no ray-traced shadow and no occlusion: blades shading each other streaked the grass dark and, since they sway,
// made it flicker.
#define RT_DRAW_GROUND     16u

int  vk_rt_scene_init(VkCtx *c, uint32_t cells);   // cells: RT_STATIC_CELLS_MIN to RT_STATIC_CELLS
void vk_rt_scene_release(VkCtx *c);
void vk_rt_scene_frame_begin(void);
// One per transform-feedback slice: which triangles a draw streamed (numbered across the frame), where its records start
// in the XFB buffer, its rt flags, material id (the draw's index in the frame's RtDrawMeta table), and the stride / UV
// offset of its XFB record (32 with UV0, 16 with clip_pos alone).
// clip_to_world: NULL for a draw of the camera's passes, else the row-major inverse of the draw's own view-projection
// (16 doubles). Returns 0 when the slice table is full and the draw must not be captured.
int vk_rt_scene_record_draw(uint32_t tri_start, uint32_t tri_end, uint32_t byte_off, uint32_t flags, uint32_t mat_id,
                            uint32_t stride, uint32_t uv_off, const double *clip_to_world);
void vk_rt_scene_upload_slices(VkCtx *c, const VkSceneCam *cam, VkBuffer *buf_out, VkDeviceSize *off_out,
                               VkDeviceSize *size_out, uint32_t *count_out);
// This frame's triangles as the compactor wrote them (hwrt_compact.comp), for the static cell bake.
typedef struct {
    VkBuffer verts;      // 9 floats per triangle, camera-relative world space
    VkBuffer meta;       // one uint per triangle
    VkBuffer uv;         // one vec4 per vertex, xy = UV0
    uint32_t tris;
    uint32_t mat_base;   // the first of this frame's RtDrawMeta records (vk_rt_mat.h); the caller has flushed them
} RtLiveTris;

// Bakes one static cell when one is due and static_cache_on, then builds the TLAS of the live BLAS and the cells in
// range.
void vk_rt_scene_update_and_build(VkCommandBuffer cb, const VkSceneCam *cam, const RtLiveTris *live,
                                  uint64_t dyn_blas_bda, uint64_t scratch_bda,
                                  int static_cache_on, uint32_t *active_cells_out, uint32_t *baked_cells_out);
// For the log, of the cells in this frame's TLAS: their number, the triangles they hold, the most one of them asked
// for at its last bake (above RT_CELL_MAX_TRIS it lost some) and how many triangles those bakes dropped for want of room.
void vk_rt_scene_cache_stats(uint32_t *cells, uint32_t *tris, uint32_t *fullest, uint32_t *dropped);
VkDescriptorSet vk_rt_scene_tlas_set(void);
VkDescriptorSetLayout vk_rt_scene_tlas_dsl(void);
VkDeviceSize vk_rt_scene_min_scratch(void);

#ifdef __cplusplus
}
#endif
