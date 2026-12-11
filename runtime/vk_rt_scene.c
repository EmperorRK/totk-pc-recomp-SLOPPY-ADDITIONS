// Phase 10A Hardware Ray Tracing — World-Space Static Spatial-Cell BLAS Cache & Multi-Instance World TLAS.
#include "vk_rt_scene.h"

#include <math.h>
#include <string.h>

#include "host.h"
#include "rt_cell_bake_spv.h"
#include "vk_prof.h"
#include "vk_rec.h"
#include "vk_scene.h"

#define RT_RING_SLOTS 4u

typedef struct {
    uint32_t tri_start;
    uint32_t tri_end;
    uint32_t flags;      // RT_DRAW_STATIC / RT_DRAW_CHAR / RT_DRAW_ALPHA
    uint32_t mat_id;     // the draw's RtDrawMeta record
    uint32_t stride;     // bytes per XFB vertex record (16 without UV0, 32 with)
    uint32_t uv_off;     // byte offset of the UV0 vec4 in that record (0xffffffff: none)
    uint32_t byte_off;   // where the slice's first record starts in the XFB buffer
    uint32_t pad1;
    // RT_DRAW_OWN_XFORM: rows of the 4x4 that takes this draw's clip position to camera-relative world space
    // (p = (M * clip).xyz / (M * clip).w). Written at upload from the double-precision inverse kept in RS.xform.
    float m[16];
} RtDrawSlice;

typedef struct {
    int assigned;
    int populated;
    int32_t cx, cz;
    float origin[3];
    float last_bake_fwd[3];
    uint64_t last_used_frame;
    uint64_t last_baked_frame;
    VkBuffer vert_buf, cnt_buf, blas_buf;
    VmaAllocation vert_alloc, cnt_alloc, blas_alloc;
    VkAccelerationStructureKHR blas;
    uint64_t vert_bda, blas_bda;
} RtStaticCell;

static struct {
    int ok;
    uint64_t frame;
    uint32_t baked_total;
    uint32_t n_slices;
    RtDrawSlice slices[RT_MAX_DRAW_SLICES];
    // The clip-to-world inverse of each RT_DRAW_OWN_XFORM slice, in double: the camera position is folded in only at
    // upload, when the camera the compactor's other slices use is known, so world coordinates of several kilometres
    // never pass through a float before the subtraction.
    double xform[RT_MAX_DRAW_SLICES][16];

    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl_bake;
    VkPipelineLayout l_bake;
    VkPipeline p_bake;

    // 4-slot ring host-mapped DrawSlice SSBO + TLAS instance buffer (hazard-free with sync-ahead!)
    VkBuffer slice_buf, inst_buf;
    VmaAllocation slice_alloc, inst_alloc;
    uint8_t *slice_ptr, *inst_ptr;
    uint64_t inst_bda;
    VkDeviceSize slice_stride, inst_stride;

    // Multi-instance world TLAS & descriptor set
    VkBuffer tlas_buf;
    VmaAllocation tlas_alloc;
    VkAccelerationStructureKHR tlas;
    VkDescriptorSetLayout dsl_tlas;
    VkDescriptorPool tlas_pool;
    VkDescriptorSet tlas_set;

    VkDeviceSize min_scratch;
    RtStaticCell cells[RT_STATIC_CELLS];
} RS;

static uint64_t rs_bda(VkCtx *c, VkBuffer b) {
    VkBufferDeviceAddressInfo ai = {.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .buffer = b};
    return vkGetBufferDeviceAddress(c->device, &ai);
}

static int rs_make_buf(VkCtx *c, VkDeviceSize sz, VkBufferUsageFlags usage, VmaMemoryUsage musage,
                       VmaAllocationCreateFlags flags, VkBuffer *b, VmaAllocation *a, void **mapped) {
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = sz, .usage = usage,
                             .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
    VmaAllocationCreateInfo ai = {.usage = musage, .flags = flags};
    VmaAllocationInfo info = {0};
    if (vmaCreateBuffer(c->vma, &bi, &ai, b, a, &info) != VK_SUCCESS) {
        *b = VK_NULL_HANDLE;
        return 0;
    }
    if (mapped) *mapped = info.pMappedData;
    return 1;
}

static void rs_barrier(VkCommandBuffer cb, VkPipelineStageFlags2 ss, VkAccessFlags2 sa,
                       VkPipelineStageFlags2 ds, VkAccessFlags2 da) {
    VkMemoryBarrier2 mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                           .srcStageMask = ss, .srcAccessMask = sa,
                           .dstStageMask = ds, .dstAccessMask = da};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &mb};
    vkCmdPipelineBarrier2(cb, &d);
}

int vk_rt_scene_init(VkCtx *c) {
    if (!c || RS.ok) return RS.ok;
    RS.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    if (!RS.push) return 0;

    // 1. 4-slot ring host-mapped DrawSlice SSBO + TLAS instance buffer (16-byte / 256-byte aligned strides)
    RS.slice_stride = ((VkDeviceSize)RT_MAX_DRAW_SLICES * sizeof(RtDrawSlice) + 255ull) & ~255ull;
    RS.inst_stride  = ((VkDeviceSize)RT_TLAS_MAX_INST * sizeof(VkAccelerationStructureInstanceKHR) + 255ull) & ~255ull;
    void *sp = NULL, *ip = NULL;
    if (!rs_make_buf(c, RS.slice_stride * RT_RING_SLOTS,
                     VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                     VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT,
                     &RS.slice_buf, &RS.slice_alloc, &sp) ||
        !rs_make_buf(c, RS.inst_stride * RT_RING_SLOTS,
                     VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                     VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                     VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                     VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT,
                     &RS.inst_buf, &RS.inst_alloc, &ip)) {
        vk_rt_scene_release(c);
        return 0;
    }
    RS.slice_ptr = (uint8_t *)sp;
    RS.inst_ptr  = (uint8_t *)ip;
    RS.inst_bda  = rs_bda(c, RS.inst_buf);

    // 2. Query multi-instance TLAS size + single static cell BLAS size
    VkAccelerationStructureGeometryKHR tlas_g = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
        .geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR,
        .flags = VK_GEOMETRY_OPAQUE_BIT_KHR,
        .geometry.instances = {
            .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR,
            .arrayOfPointers = VK_FALSE}};
    VkAccelerationStructureBuildGeometryInfoKHR tlas_bgi = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
        .type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR,
        .flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR,
        .mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR,
        .geometryCount = 1, .pGeometries = &tlas_g};
    uint32_t max_inst = RT_TLAS_MAX_INST;
    VkAccelerationStructureBuildSizesInfoKHR tlas_sz = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    c->vkGetAccelerationStructureBuildSizesKHR(c->device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                                               &tlas_bgi, &max_inst, &tlas_sz);

    VkAccelerationStructureGeometryKHR cell_g = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
        .geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR,
        .flags = VK_GEOMETRY_OPAQUE_BIT_KHR,
        .geometry.triangles = {
            .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR,
            .vertexFormat = VK_FORMAT_R32G32B32_SFLOAT,
            .vertexStride = 12,
            .maxVertex = RT_CELL_MAX_TRIS * 3u - 1u,
            .indexType = VK_INDEX_TYPE_NONE_KHR}};
    VkAccelerationStructureBuildGeometryInfoKHR cell_bgi = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
        .type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
        .flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR,
        .mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR,
        .geometryCount = 1, .pGeometries = &cell_g};
    uint32_t max_cell_prim = RT_CELL_MAX_TRIS;
    VkAccelerationStructureBuildSizesInfoKHR cell_sz = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    c->vkGetAccelerationStructureBuildSizesKHR(c->device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                                               &cell_bgi, &max_cell_prim, &cell_sz);
    RS.min_scratch = cell_sz.buildScratchSize > tlas_sz.buildScratchSize
        ? cell_sz.buildScratchSize : tlas_sz.buildScratchSize;

    // 3. Allocate multi-instance TLAS + persistent descriptor set
    if (!rs_make_buf(c, tlas_sz.accelerationStructureSize,
                     VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                     VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, 0, &RS.tlas_buf, &RS.tlas_alloc, NULL)) {
        vk_rt_scene_release(c);
        return 0;
    }
    VkAccelerationStructureCreateInfoKHR tci = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR,
        .buffer = RS.tlas_buf, .offset = 0, .size = tlas_sz.accelerationStructureSize,
        .type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR};
    if (c->vkCreateAccelerationStructureKHR(c->device, &tci, NULL, &RS.tlas) != VK_SUCCESS) {
        vk_rt_scene_release(c);
        return 0;
    }

    VkDescriptorSetLayoutBinding b_tlas = {0, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo d_tlas = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                              .bindingCount = 1, .pBindings = &b_tlas};
    VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1};
    VkDescriptorPoolCreateInfo dpci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
                                       .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &ps};
    if (vkCreateDescriptorSetLayout(c->device, &d_tlas, NULL, &RS.dsl_tlas) != VK_SUCCESS ||
        vkCreateDescriptorPool(c->device, &dpci, NULL, &RS.tlas_pool) != VK_SUCCESS) {
        vk_rt_scene_release(c);
        return 0;
    }
    VkDescriptorSetAllocateInfo dsai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                        .descriptorPool = RS.tlas_pool, .descriptorSetCount = 1,
                                        .pSetLayouts = &RS.dsl_tlas};
    if (vkAllocateDescriptorSets(c->device, &dsai, &RS.tlas_set) != VK_SUCCESS) {
        vk_rt_scene_release(c);
        return 0;
    }
    VkWriteDescriptorSetAccelerationStructureKHR w_as = {
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
        .accelerationStructureCount = 1, .pAccelerationStructures = &RS.tlas};
    VkWriteDescriptorSet w_tlas = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .pNext = &w_as,
                                   .dstSet = RS.tlas_set, .dstBinding = 0, .descriptorCount = 1,
                                   .descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR};
    vkUpdateDescriptorSets(c->device, 1, &w_tlas, 0, NULL);

    // 4. Allocate pool of RT_STATIC_CELLS persistent world-space BLAS slots
    const VkDeviceSize cell_vert_bytes = (VkDeviceSize)RT_CELL_MAX_TRIS * 36ull;
    for (uint32_t k = 0; k < RT_STATIC_CELLS; k++) {
        RtStaticCell *cl = &RS.cells[k];
        if (!rs_make_buf(c, cell_vert_bytes,
                         VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                         VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                         VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                         VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, 0, &cl->vert_buf, &cl->vert_alloc, NULL) ||
            !rs_make_buf(c, 16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                         VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, 0, &cl->cnt_buf, &cl->cnt_alloc, NULL) ||
            !rs_make_buf(c, cell_sz.accelerationStructureSize,
                         VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                         VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, 0, &cl->blas_buf, &cl->blas_alloc, NULL)) {
            vk_rt_scene_release(c);
            return 0;
        }
        VkAccelerationStructureCreateInfoKHR bci = {
            .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR,
            .buffer = cl->blas_buf, .offset = 0, .size = cell_sz.accelerationStructureSize,
            .type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR};
        if (c->vkCreateAccelerationStructureKHR(c->device, &bci, NULL, &cl->blas) != VK_SUCCESS) {
            vk_rt_scene_release(c);
            return 0;
        }
        cl->vert_bda = rs_bda(c, cl->vert_buf);
        VkAccelerationStructureDeviceAddressInfoKHR dai = {
            .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR,
            .accelerationStructure = cl->blas};
        cl->blas_bda = c->vkGetAccelerationStructureDeviceAddressKHR(c->device, &dai);
    }

    // 5. Build rt_cell_bake.comp compute pipeline
    VkDescriptorSetLayoutBinding b_bake[4] = {
        {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutCreateInfo d_bake = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                              .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                              .bindingCount = 4, .pBindings = b_bake};
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 32};
    VkPipelineLayoutCreateInfo pl = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                     .setLayoutCount = 1, .pSetLayouts = &RS.dsl_bake,
                                     .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                   .codeSize = sizeof rt_cell_bake_spv, .pCode = rt_cell_bake_spv};
    VkShaderModule m = VK_NULL_HANDLE;
    if (vkCreateDescriptorSetLayout(c->device, &d_bake, NULL, &RS.dsl_bake) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &pl, NULL, &RS.l_bake) != VK_SUCCESS ||
        vkCreateShaderModule(c->device, &mi, NULL, &m) != VK_SUCCESS) {
        vk_rt_scene_release(c);
        return 0;
    }
    VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                      .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
                                      .layout = RS.l_bake};
    VkResult r = vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, NULL, &RS.p_bake);
    vkDestroyShaderModule(c->device, m, NULL);
    if (r != VK_SUCCESS) {
        vk_rt_scene_release(c);
        return 0;
    }

    double tot_mb = (double)RT_STATIC_CELLS * (double)(cell_vert_bytes + cell_sz.accelerationStructureSize) / 1048576.0;
    rt_log("vk_rt_scene: world-space static BLAS cache ready (%u x %.0fm cells, %u tris/cell, %.1f MiB VRAM, %u max TLAS instances)",
           RT_STATIC_CELLS, RT_CELL_SIZE, RT_CELL_MAX_TRIS, tot_mb, RT_TLAS_MAX_INST);
    return RS.ok = 1;
}

void vk_rt_scene_release(VkCtx *c) {
    if (!c) return;
    if (RS.p_bake) vkDestroyPipeline(c->device, RS.p_bake, NULL);
    if (RS.l_bake) vkDestroyPipelineLayout(c->device, RS.l_bake, NULL);
    if (RS.dsl_bake) vkDestroyDescriptorSetLayout(c->device, RS.dsl_bake, NULL);
    if (RS.tlas_pool) vkDestroyDescriptorPool(c->device, RS.tlas_pool, NULL);
    if (RS.dsl_tlas) vkDestroyDescriptorSetLayout(c->device, RS.dsl_tlas, NULL);
    if (RS.tlas && c->vkDestroyAccelerationStructureKHR) c->vkDestroyAccelerationStructureKHR(c->device, RS.tlas, NULL);
    if (RS.tlas_buf) vmaDestroyBuffer(c->vma, RS.tlas_buf, RS.tlas_alloc);
    if (RS.inst_buf) vmaDestroyBuffer(c->vma, RS.inst_buf, RS.inst_alloc);
    if (RS.slice_buf) vmaDestroyBuffer(c->vma, RS.slice_buf, RS.slice_alloc);
    for (uint32_t k = 0; k < RT_STATIC_CELLS; k++) {
        RtStaticCell *cl = &RS.cells[k];
        if (cl->blas && c->vkDestroyAccelerationStructureKHR) c->vkDestroyAccelerationStructureKHR(c->device, cl->blas, NULL);
        if (cl->blas_buf) vmaDestroyBuffer(c->vma, cl->blas_buf, cl->blas_alloc);
        if (cl->cnt_buf) vmaDestroyBuffer(c->vma, cl->cnt_buf, cl->cnt_alloc);
        if (cl->vert_buf) vmaDestroyBuffer(c->vma, cl->vert_buf, cl->vert_alloc);
    }
    memset(&RS, 0, sizeof RS);
}

void vk_rt_scene_frame_begin(void) {
    RS.n_slices = 0;
}

int vk_rt_scene_record_draw(uint32_t tri_start, uint32_t tri_end, uint32_t byte_off, uint32_t flags, uint32_t mat_id,
                            uint32_t stride, uint32_t uv_off, const double *clip_to_world) {
    if (tri_end <= tri_start) return 0;
    if (RS.n_slices >= RT_MAX_DRAW_SLICES) return 0;
    if (clip_to_world) flags |= RT_DRAW_OWN_XFORM;
    else flags &= ~RT_DRAW_OWN_XFORM;
    // Merge adjacent slices with identical layout, flags, mat_id and transform to keep the binary search tiny
    if (RS.n_slices > 0) {
        RtDrawSlice *prev = &RS.slices[RS.n_slices - 1];
        if (prev->tri_end == tri_start &&
            prev->byte_off + (prev->tri_end - prev->tri_start) * 3u * prev->stride == byte_off &&
            prev->flags == flags && prev->mat_id == mat_id && prev->stride == stride &&
            prev->uv_off == uv_off &&
            (!clip_to_world || !memcmp(RS.xform[RS.n_slices - 1], clip_to_world, sizeof RS.xform[0]))) {
            prev->tri_end = tri_end;
            return 1;
        }
    }
    RS.slices[RS.n_slices] = (RtDrawSlice){tri_start, tri_end, flags, mat_id, stride, uv_off, byte_off, 0, {0}};
    if (clip_to_world) memcpy(RS.xform[RS.n_slices], clip_to_world, sizeof RS.xform[0]);
    RS.n_slices++;
    return 1;
}

// Folds the camera into an RT_DRAW_OWN_XFORM slice: rows 0..2 of the clip-to-world inverse less cam times row 3, so
// that (M * clip).xyz / (M * clip).w is the world position minus cam, the space every other slice's triangles are in.
static void fold_camera(RtDrawSlice *s, const double *inv, const float cam[3]) {
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < 4; k++) s->m[r * 4 + k] = (float)(inv[r * 4 + k] - (double)cam[r] * inv[12 + k]);
    for (int k = 0; k < 4; k++) s->m[12 + k] = (float)inv[12 + k];
}

void vk_rt_scene_upload_slices(VkCtx *c, const VkSceneCam *cam, VkBuffer *buf_out, VkDeviceSize *off_out,
                               VkDeviceSize *size_out, uint32_t *count_out) {
    uint32_t ring = (uint32_t)(RS.frame % RT_RING_SLOTS);
    VkDeviceSize off = (VkDeviceSize)ring * RS.slice_stride;
    uint32_t cnt = RS.n_slices;
    for (uint32_t i = 0; i < cnt; i++)
        if (RS.slices[i].flags & RT_DRAW_OWN_XFORM) fold_camera(&RS.slices[i], RS.xform[i], cam->cam_world);
    VkDeviceSize bytes = cnt > 0 ? (VkDeviceSize)cnt * sizeof(RtDrawSlice) : sizeof(RtDrawSlice);
    if (cnt > 0) {
        memcpy(RS.slice_ptr + off, RS.slices, (size_t)bytes);
    } else {
        memset(RS.slice_ptr + off, 0, (size_t)bytes);
    }
    vmaFlushAllocation(c->vma, RS.slice_alloc, off, bytes);
    *buf_out = RS.slice_buf;
    *off_out = off;
    *size_out = bytes;
    *count_out = cnt;
}

static int find_cell_slot(int32_t cx, int32_t cz) {
    for (uint32_t k = 0; k < RT_STATIC_CELLS; k++)
        if (RS.cells[k].assigned && RS.cells[k].cx == cx && RS.cells[k].cz == cz) return (int)k;
    return -1;
}

static int claim_cell_slot(int32_t pcx, int32_t pcz, uint64_t frame) {
    for (uint32_t k = 0; k < RT_STATIC_CELLS; k++)
        if (!RS.cells[k].assigned) return (int)k;
    // Evict farthest LRU cell that wasn't referenced in the last 4 frames
    int best = -1;
    double best_score = -1.0;
    for (uint32_t k = 0; k < RT_STATIC_CELLS; k++) {
        const RtStaticCell *cl = &RS.cells[k];
        if (frame >= cl->last_used_frame && (frame - cl->last_used_frame) < 4ull) continue;
        double dx = (double)(cl->cx - pcx), dz = (double)(cl->cz - pcz);
        double dist2 = dx * dx + dz * dz;
        double age = (double)(frame - cl->last_used_frame);
        double sc = dist2 * 100.0 + age;
        if (sc > best_score) best_score = sc, best = (int)k;
    }
    return best;
}

static int pick_cell_to_bake(const VkSceneCam *cam, uint64_t frame, int32_t *out_cx, int32_t *out_cz, int *need_clear) {
    int32_t pcx = (int32_t)floorf(cam->cam_world[0] / RT_CELL_SIZE);
    int32_t pcz = (int32_t)floorf(cam->cam_world[2] / RT_CELL_SIZE);
    float fx = cam->cam_fwd[0], fz = cam->cam_fwd[2];
    float fl = sqrtf(fx * fx + fz * fz);
    if (fl > 1e-4f) fx /= fl, fz /= fl;
    else fx = 0.0f, fz = -1.0f;

    int best_slot = -1;
    int32_t best_cx = 0, best_cz = 0;
    int best_clr = 0;
    int best_prio = 0;

    for (int32_t dz = -1; dz <= 1; dz++) {
        for (int32_t dx = -1; dx <= 1; dx++) {
            int32_t cx = pcx + dx, cz = pcz + dz;
            float ox = ((float)cx + 0.5f) * RT_CELL_SIZE;
            float oz = ((float)cz + 0.5f) * RT_CELL_SIZE;
            float vx = ox - cam->cam_world[0], vz = oz - cam->cam_world[2];
            float vl = sqrtf(vx * vx + vz * vz);
            int inside = (dx == 0 && dz == 0);
            float facing = vl > 1.0f ? (vx * fx + vz * fz) / vl : 1.0f;
            if (!inside && facing < 0.15f) continue;

            int slot = find_cell_slot(cx, cz);
            if (slot < 0) {
                int prio = inside ? 2000 : (int)(1000.0f + facing * 500.0f);
                if (prio > best_prio) {
                    int free_slot = claim_cell_slot(pcx, pcz, frame);
                    if (free_slot >= 0) {
                        best_prio = prio;
                        best_slot = free_slot;
                        best_cx = cx; best_cz = cz;
                        best_clr = 1;
                    }
                }
            } else {
                const RtStaticCell *cl = &RS.cells[slot];
                uint64_t since = frame - cl->last_baked_frame;
                float fdot = cl->last_bake_fwd[0] * cam->cam_fwd[0] +
                             cl->last_bake_fwd[1] * cam->cam_fwd[1] +
                             cl->last_bake_fwd[2] * cam->cam_fwd[2];
                // Refresh cell when camera rotates > ~20 deg or periodically when in view (progressive 360 fill)
                int want_ref = (!cl->populated) || (since >= 12ull && fdot < 0.94f) || (since >= 120ull);
                if (want_ref) {
                    int prio = (!cl->populated ? 1500 : (inside ? 500 : 250)) + (int)(facing * 100.0f);
                    if (prio > best_prio) {
                        best_prio = prio;
                        best_slot = slot;
                        best_cx = cx; best_cz = cz;
                        best_clr = 0;
                    }
                }
            }
        }
    }
    *out_cx = best_cx;
    *out_cz = best_cz;
    *need_clear = best_clr;
    return best_slot;
}

void vk_rt_scene_update_and_build(VkCommandBuffer cb, const VkSceneCam *cam,
                                  VkBuffer dyn_vert_buf, VkBuffer tri_meta_buf, uint32_t dyn_tris,
                                  uint64_t dyn_blas_bda, uint64_t scratch_bda,
                                  int static_cache_on, uint32_t *active_cells_out, uint32_t *baked_cells_out) {
    VkCtx *c = vk_ctx();
    if (!c || !RS.ok || !cam) return;
    RS.frame++;
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    const VkPipelineStageFlags2 ASB = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;

    // 1. Amortized static world-space cell bake (at most 1 cell/frame, only when camera sees unbaked/rotated cell)
    if (static_cache_on && cam->valid && dyn_tris > 0 && dyn_vert_buf && tri_meta_buf) {
        int32_t cx = 0, cz = 0;
        int need_clear = 0;
        int slot = pick_cell_to_bake(cam, RS.frame, &cx, &cz, &need_clear);
        if (slot >= 0) {
            RtStaticCell *cl = &RS.cells[slot];
            if (need_clear) {
                cl->assigned = 1;
                cl->populated = 0;
                cl->cx = cx;
                cl->cz = cz;
                cl->origin[0] = ((float)cx + 0.5f) * RT_CELL_SIZE;
                cl->origin[1] = floorf(cam->cam_world[1] / 32.0f) * 32.0f;
                cl->origin[2] = ((float)cz + 0.5f) * RT_CELL_SIZE;
            }
            // Wait for any previous frame's TLAS reads before updating this cell's vertices & BLAS
            rs_barrier(cb, CS | ASB, VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_SHADER_READ_BIT,
                       CS, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

            vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, RS.p_bake);
            VkDescriptorBufferInfo bi[4] = {
                {dyn_vert_buf, 0, (VkDeviceSize)dyn_tris * 36ull},
                {tri_meta_buf, 0, (VkDeviceSize)dyn_tris * 4ull},
                {cl->cnt_buf, 0, 16},
                {cl->vert_buf, 0, (VkDeviceSize)RT_CELL_MAX_TRIS * 36ull}};
            VkWriteDescriptorSet w[4];
            for (int i = 0; i < 4; i++)
                w[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                                              .dstBinding = (uint32_t)i, .descriptorCount = 1,
                                              .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                              .pBufferInfo = &bi[i]};
            rec_push(RS.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, RS.l_bake, 0, 4, w);

            float pc[8] = {
                cam->cam_world[0] - cl->origin[0],
                cam->cam_world[1] - cl->origin[1],
                cam->cam_world[2] - cl->origin[2],
                (float)dyn_tris,
                RT_CELL_SIZE * 0.5f,
                (float)RT_CELL_MAX_TRIS,
                1.0f,
                180.0f};
            if (need_clear) {
                vkCmdPushConstants(cb, RS.l_bake, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
                vkCmdDispatch(cb, (RT_CELL_MAX_TRIS + 127u) / 128u, 1, 1);
                rs_barrier(cb, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                           CS, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
            }
            pc[6] = 0.0f;
            vkCmdPushConstants(cb, RS.l_bake, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
            vkCmdDispatch(cb, (dyn_tris + 127u) / 128u, 1, 1);

            rs_barrier(cb, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                       ASB, VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR |
                            VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR);
            if (rec_owns(cb)) rec_drain();

            VkAccelerationStructureGeometryKHR g = {
                .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
                .geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR,
                .flags = VK_GEOMETRY_OPAQUE_BIT_KHR,
                .geometry.triangles = {
                    .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR,
                    .vertexFormat = VK_FORMAT_R32G32B32_SFLOAT,
                    .vertexData.deviceAddress = cl->vert_bda,
                    .vertexStride = 12,
                    .maxVertex = RT_CELL_MAX_TRIS * 3u - 1u,
                    .indexType = VK_INDEX_TYPE_NONE_KHR}};
            VkAccelerationStructureBuildGeometryInfoKHR bgi = {
                .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
                .type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
                .flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR,
                .mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR,
                .dstAccelerationStructure = cl->blas,
                .geometryCount = 1, .pGeometries = &g,
                .scratchData.deviceAddress = scratch_bda};
            VkAccelerationStructureBuildRangeInfoKHR rng = {.primitiveCount = RT_CELL_MAX_TRIS};
            const VkAccelerationStructureBuildRangeInfoKHR *prng = &rng;
            c->vkCmdBuildAccelerationStructuresKHR(cb, 1, &bgi, &prng);

            cl->populated = 1;
            cl->last_baked_frame = RS.frame;
            cl->last_used_frame = RS.frame;
            memcpy(cl->last_bake_fwd, cam->cam_fwd, sizeof cl->last_bake_fwd);
            RS.baked_total++;
        }
    }

    // 2. Populate 4-slot ring TLAS instance array (Instance 0 = live frame, Instances 1..M = nearby static cells)
    uint32_t ring = (uint32_t)(RS.frame % RT_RING_SLOTS);
    VkDeviceSize inst_off = (VkDeviceSize)ring * RS.inst_stride;
    VkAccelerationStructureInstanceKHR *insts = (VkAccelerationStructureInstanceKHR *)(RS.inst_ptr + inst_off);
    uint32_t n_inst = 0;

    VkAccelerationStructureInstanceKHR live;
    memset(&live, 0, sizeof live);
    live.transform.matrix[0][0] = 1.0f;
    live.transform.matrix[1][1] = 1.0f;
    live.transform.matrix[2][2] = 1.0f;
    live.instanceCustomIndex = 0;
    live.mask = 0x01;
    // Phase 10B: no FORCE_OPAQUE on the live instance: its BLAS geometry is not opaque either, so the trace shader sees
    // candidates and applies the alpha cutout. The static-cell instances below keep both bits and stay opaque.
    live.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
    live.accelerationStructureReference = dyn_blas_bda;
    insts[n_inst++] = live;

    uint32_t active_cells = 0;
    if (static_cache_on && cam->valid) {
        for (uint32_t k = 0; k < RT_STATIC_CELLS && n_inst < RT_TLAS_MAX_INST; k++) {
            RtStaticCell *cl = &RS.cells[k];
            if (!cl->populated) continue;
            float dx = cl->origin[0] - cam->cam_world[0];
            float dy = cl->origin[1] - cam->cam_world[1];
            float dz = cl->origin[2] - cam->cam_world[2];
            if (fabsf(dx) > 224.0f || fabsf(dz) > 224.0f || fabsf(dy) > 320.0f) continue;

            VkAccelerationStructureInstanceKHR ci;
            memset(&ci, 0, sizeof ci);
            ci.transform.matrix[0][0] = 1.0f; ci.transform.matrix[0][3] = dx;
            ci.transform.matrix[1][1] = 1.0f; ci.transform.matrix[1][3] = dy;
            ci.transform.matrix[2][2] = 1.0f; ci.transform.matrix[2][3] = dz;
            ci.instanceCustomIndex = 1u + k;
            ci.mask = 0x02;
            ci.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR | VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR;
            ci.accelerationStructureReference = cl->blas_bda;
            insts[n_inst++] = ci;
            cl->last_used_frame = RS.frame;
            active_cells++;
        }
    }
    vmaFlushAllocation(c->vma, RS.inst_alloc, inst_off, (VkDeviceSize)n_inst * sizeof(VkAccelerationStructureInstanceKHR));

    // 3. Build multi-instance world TLAS
    rs_barrier(cb, ASB, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
               ASB, VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR);
    VkProfSpan p_tlas = vk_prof_begin(cb, PROF_RT_TLAS);
    if (rec_owns(cb)) rec_drain();

    VkAccelerationStructureGeometryKHR tg = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
        .geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR,
        .flags = VK_GEOMETRY_OPAQUE_BIT_KHR,
        .geometry.instances = {
            .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR,
            .arrayOfPointers = VK_FALSE,
            .data.deviceAddress = RS.inst_bda + inst_off}};
    VkAccelerationStructureBuildGeometryInfoKHR tbgi = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
        .type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR,
        .flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR,
        .mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR,
        .dstAccelerationStructure = RS.tlas,
        .geometryCount = 1, .pGeometries = &tg,
        .scratchData.deviceAddress = scratch_bda};
    VkAccelerationStructureBuildRangeInfoKHR trng = {.primitiveCount = n_inst};
    const VkAccelerationStructureBuildRangeInfoKHR *ptrng = &trng;
    c->vkCmdBuildAccelerationStructuresKHR(cb, 1, &tbgi, &ptrng);
    vk_prof_end(cb, &p_tlas, n_inst);

    if (active_cells_out) *active_cells_out = active_cells;
    if (baked_cells_out) *baked_cells_out = RS.baked_total;
}

VkDescriptorSet vk_rt_scene_tlas_set(void) { return RS.tlas_set; }
VkDescriptorSetLayout vk_rt_scene_tlas_dsl(void) { return RS.dsl_tlas; }
VkDeviceSize vk_rt_scene_min_scratch(void) { return RS.min_scratch; }
