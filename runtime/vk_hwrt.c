// Tier 2 Experimental Hardware Ray Tracing (Milestone 6 — opt-in via TOTK_HWRT=rtao|shadows|both, restart required).
// Captures TotK's G-buffer post-VS clip-space triangles via per-draw disjoint VK_EXT_transform_feedback slices
// (zero counter-buffer hazards, zero vkCmdBindPipeline conflicts), converts them to exact view-space triangles in
// hwrt_compact.comp, builds a dynamic per-frame BLAS + 1-instance TLAS via VK_KHR_acceleration_structure, traces
// RT Sun Shadows & Hardware RTAO via VK_KHR_ray_query (hwrt_trace.comp), and applies edge-aware joint-bilateral
// denoising & multi-bounce HDR compositing onto the scene target (hwrt_denoise.comp).
#include "vk_hwrt.h"

#include <math.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "hwrt_compact_spv.h"
#include "hwrt_denoise_spv.h"
#include "hwrt_trace_spv.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "vk_exec.h"
#include "vk_rec.h"
#include "vk_scene.h"

#define HWRT_MAX_XFB_TRIS  1048576u                                  // 48 MiB XFB ring (3M vec4 verts = 1M tris)
#define HWRT_XFB_BYTES     ((VkDeviceSize)HWRT_MAX_XFB_TRIS * 48ull) // 48 bytes/tri (3 * vec4)
#define HWRT_MAX_BLAS_TRIS 786432u                                   // 768K BLAS tris (~28.3 MiB packed float3)
#define HWRT_RT_VERT_BYTES ((VkDeviceSize)HWRT_MAX_BLAS_TRIS * 36ull)// 36 bytes/tri (3 * vec3)

typedef struct {
    int mode;         // startup-constant: 0=off, 1=rtao, 2=shadows, 3=both
    float strength;   // 0..1.5 (live)
    float softness;   // 0..1.0 (live)
    int debug;        // 0..3 (live)
} HwrtSnap;

static struct {
    int mode_cached;  // -1 until queried
    unsigned seen;
    int cur;
    HwrtSnap snap[2];
    PlatMutex lock;
} P = {.mode_cached = -1, .seen = ~0u, .lock = PLAT_MUTEX_INIT};

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

static int parse_mode(const char *v) {
    if (!v) return 0;
    if (!strcmp(v, "both")) return 3;
    if (!strcmp(v, "shadows")) return 2;
    if (!strcmp(v, "rtao")) return 1;
    return 0;
}

int vk_hwrt_supported(void) {
    VkCtx *c = vk_ctx();
    return c && c->has_ray_query && c->has_accel_struct && c->has_transform_feedback && c->has_buffer_device_address;
}

static int startup_mode(void) {
    int m = __atomic_load_n(&P.mode_cached, __ATOMIC_ACQUIRE);
    if (m >= 0) return m;
    plat_mutex_lock(&P.lock);
    if (P.mode_cached < 0) {
        int want = parse_mode(cfg_value("TOTK_HWRT"));
        if (want && !vk_hwrt_supported()) {
            VkCtx *c = vk_ctx();
            rt_log("vk_hwrt: TOTK_HWRT requested but GPU lacks required extensions (rq=%d as=%d xfb=%d bda=%d); disabled",
                   c ? c->has_ray_query : 0, c ? c->has_accel_struct : 0,
                   c ? c->has_transform_feedback : 0, c ? c->has_buffer_device_address : 0);
            want = 0;
        } else if (want) {
            rt_log("vk_hwrt: Tier 2 Experimental Hardware RT armed (mode=%s, disjoint XFB + BLAS/TLAS + VK_KHR_ray_query)",
                   cfg_value("TOTK_HWRT"));
        }
        __atomic_store_n(&P.mode_cached, want, __ATOMIC_RELEASE);
    }
    m = P.mode_cached;
    plat_mutex_unlock(&P.lock);
    return m;
}

int vk_hwrt_xfb_enabled(void) { return startup_mode() != 0; }

static HwrtSnap read_snap(void) {
    int mode = startup_mode();
    unsigned v = cfg_version();
    if (__atomic_load_n(&P.seen, __ATOMIC_ACQUIRE) != v) {
        plat_mutex_lock(&P.lock);
        if (P.seen != v) {
            HwrtSnap *s = &P.snap[!P.cur];
            s->mode = mode;
            s->strength = clampf((float)cfg_double("TOTK_HWRT_STRENGTH"), 0.0f, 150.0f) / 100.0f;
            s->softness = clampf((float)cfg_double("TOTK_HWRT_SOFTNESS"), 0.0f, 100.0f) / 100.0f;
            int dbg = (int)cfg_double("TOTK_HWRT_DEBUG");
            s->debug = dbg < 0 ? 0 : dbg > 3 ? 3 : dbg;
            __atomic_store_n(&P.cur, !P.cur, __ATOMIC_RELEASE);
            __atomic_store_n(&P.seen, v, __ATOMIC_RELEASE);
        }
        plat_mutex_unlock(&P.lock);
    }
    return P.snap[__atomic_load_n(&P.cur, __ATOMIC_ACQUIRE)];
}

int vk_hwrt_wanted(void) {
    if (!vk_hwrt_xfb_enabled()) return 0;
    HwrtSnap s = read_snap();
    return s.mode != 0 && (s.strength > 0.0f || s.debug > 0);
}

static struct {
    PlatMutex lock;
    int tried, ok, logged_init, logged_world;
    int frame_started;
    VkDeviceSize xfb_cursor;
    uint32_t frame_draws;
    uint32_t frame_idx;

    PFN_vkCmdPushDescriptorSetKHR push;
    PFN_vkCmdBindTransformFeedbackBuffersEXT cmd_bind_xfb;
    PFN_vkCmdBeginTransformFeedbackEXT cmd_begin_xfb;
    PFN_vkCmdEndTransformFeedbackEXT cmd_end_xfb;

    // Pipelines & descriptor layouts
    VkDescriptorSetLayout dsl_comp, dsl_trace0, dsl_trace1, dsl_den;
    VkDescriptorPool tlas_pool;
    VkDescriptorSet tlas_set;
    VkPipelineLayout l_comp, l_trace, l_den;
    VkPipeline p_comp, p_trace, p_den;
    VkSampler lin_samp, near_samp;

    // Geometry capture & acceleration structure buffers
    VkBuffer xfb_buf, stats_buf, readback_buf, rt_vert_buf;
    VmaAllocation xfb_alloc, stats_alloc, readback_alloc, rt_vert_alloc;
    void *readback_ptr;
    uint64_t rt_vert_addr;

    VkBuffer blas_buf, tlas_buf, inst_buf, scratch_buf;
    VmaAllocation blas_alloc, tlas_alloc, inst_alloc, scratch_alloc;
    VkAccelerationStructureKHR blas, tlas;
    uint64_t blas_addr, inst_addr, scratch_addr;

    // Half-res raw RT output image (RG16F: r = sun_vis, g = rtao_vis)
    VkImage raw_img;
    VmaAllocation raw_alloc;
    VkImageView raw_view;
    uint32_t hw, hh;
} H = {.lock = PLAT_MUTEX_INIT};

static uint64_t buf_bda(VkCtx *c, VkBuffer b) {
    VkBufferDeviceAddressInfo ai = {.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .buffer = b};
    return vkGetBufferDeviceAddress(c->device, &ai);
}

static int make_buf(VkCtx *c, VkDeviceSize sz, VkBufferUsageFlags usage, VmaMemoryUsage musage,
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

static VkPipeline make_cs(VkCtx *c, VkPipelineLayout lay, const uint32_t *code, size_t bytes) {
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = bytes, .pCode = code};
    VkShaderModule m = VK_NULL_HANDLE;
    if (vkCreateShaderModule(c->device, &mi, NULL, &m) != VK_SUCCESS) return VK_NULL_HANDLE;
    VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                      .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
                                      .layout = lay};
    VkPipeline p = VK_NULL_HANDLE;
    VkResult r = vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, NULL, &p);
    vkDestroyShaderModule(c->device, m, NULL);
    return r == VK_SUCCESS ? p : VK_NULL_HANDLE;
}

static void free_raw_img(VkCtx *c) {
    if (H.raw_view) vkDestroyImageView(c->device, H.raw_view, NULL);
    if (H.raw_img) vmaDestroyImage(c->vma, H.raw_img, H.raw_alloc);
    H.raw_view = VK_NULL_HANDLE, H.raw_img = VK_NULL_HANDLE;
    H.hw = H.hh = 0;
}

static int ensure_raw_img(VkCtx *c, uint32_t w, uint32_t h) {
    uint32_t hw = (w + 1) / 2, hh = (h + 1) / 2;
    if (H.raw_img && H.hw == hw && H.hh == hh) return 1;
    vk_queue_lock();
    vkDeviceWaitIdle(c->device);
    vk_queue_unlock();
    free_raw_img(c);
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                            .format = VK_FORMAT_R16G16_SFLOAT, .extent = {hw, hh, 1}, .mipLevels = 1, .arrayLayers = 1,
                            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ii, &ai, &H.raw_img, &H.raw_alloc, NULL) != VK_SUCCESS) {
        H.raw_img = VK_NULL_HANDLE;
        return 0;
    }
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = H.raw_img,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R16G16_SFLOAT,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(c->device, &vi, NULL, &H.raw_view) != VK_SUCCESS) {
        free_raw_img(c);
        return 0;
    }
    H.hw = hw, H.hh = hh;
    return 1;
}

static int init_hwrt(VkCtx *c) {
    H.tried = 1;
    if (!vk_hwrt_supported()) return 0;

    H.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    H.cmd_bind_xfb = (PFN_vkCmdBindTransformFeedbackBuffersEXT)vkGetDeviceProcAddr(c->device, "vkCmdBindTransformFeedbackBuffersEXT");
    H.cmd_begin_xfb = (PFN_vkCmdBeginTransformFeedbackEXT)vkGetDeviceProcAddr(c->device, "vkCmdBeginTransformFeedbackEXT");
    H.cmd_end_xfb = (PFN_vkCmdEndTransformFeedbackEXT)vkGetDeviceProcAddr(c->device, "vkCmdEndTransformFeedbackEXT");
    if (!H.push || !H.cmd_bind_xfb || !H.cmd_begin_xfb || !H.cmd_end_xfb) {
        rt_log("vk_hwrt: missing XFB or push descriptor entry points");
        return 0;
    }

    // 1. Allocate disjoint XFB capture buffer, valid-triangle stats buffer, host readback, and RT vertex buffer
    if (!make_buf(c, HWRT_XFB_BYTES,
                  VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_BUFFER_BIT_EXT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                  VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                  VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, 0, &H.xfb_buf, &H.xfb_alloc, NULL) ||
        !make_buf(c, 16,
                  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                  VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, 0, &H.stats_buf, &H.stats_alloc, NULL) ||
        !make_buf(c, 16,
                  VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                  VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                  VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT,
                  &H.readback_buf, &H.readback_alloc, &H.readback_ptr) ||
        !make_buf(c, HWRT_RT_VERT_BYTES,
                  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                  VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                  VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, 0, &H.rt_vert_buf, &H.rt_vert_alloc, NULL)) {
        rt_log("vk_hwrt: failed to allocate XFB/RT vertex buffers");
        return 0;
    }
    if (H.readback_ptr) memset(H.readback_ptr, 0, 16);
    H.rt_vert_addr = buf_bda(c, H.rt_vert_buf);

    // 2. Query BLAS & TLAS build sizes and create persistent BLAS, TLAS, instance buffer, and aligned scratch buffer
    VkAccelerationStructureGeometryKHR blas_geom = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
        .geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR,
        .flags = VK_GEOMETRY_OPAQUE_BIT_KHR,
        .geometry.triangles = {
            .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR,
            .vertexFormat = VK_FORMAT_R32G32B32_SFLOAT,
            .vertexData.deviceAddress = H.rt_vert_addr,
            .vertexStride = 12,
            .maxVertex = HWRT_MAX_BLAS_TRIS * 3u - 1u,
            .indexType = VK_INDEX_TYPE_NONE_KHR}};
    VkAccelerationStructureBuildGeometryInfoKHR blas_bgi = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
        .type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
        .flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR,
        .mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR,
        .geometryCount = 1,
        .pGeometries = &blas_geom};
    uint32_t max_blas_prim = HWRT_MAX_BLAS_TRIS;
    VkAccelerationStructureBuildSizesInfoKHR blas_sz = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    c->vkGetAccelerationStructureBuildSizesKHR(c->device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                                               &blas_bgi, &max_blas_prim, &blas_sz);

    VkAccelerationStructureGeometryKHR tlas_geom = {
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
        .geometryCount = 1,
        .pGeometries = &tlas_geom};
    uint32_t max_tlas_prim = 1;
    VkAccelerationStructureBuildSizesInfoKHR tlas_sz = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    c->vkGetAccelerationStructureBuildSizesKHR(c->device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                                               &tlas_bgi, &max_tlas_prim, &tlas_sz);

    uint64_t align = c->rt_scratch_align ? (uint64_t)c->rt_scratch_align : 256ull;
    VkDeviceSize scratch_need = blas_sz.buildScratchSize > tlas_sz.buildScratchSize
        ? blas_sz.buildScratchSize : tlas_sz.buildScratchSize;
    if (scratch_need < 4096) scratch_need = 4096;

    void *inst_ptr = NULL;
    if (!make_buf(c, blas_sz.accelerationStructureSize,
                  VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                  VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, 0, &H.blas_buf, &H.blas_alloc, NULL) ||
        !make_buf(c, tlas_sz.accelerationStructureSize,
                  VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                  VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, 0, &H.tlas_buf, &H.tlas_alloc, NULL) ||
        !make_buf(c, sizeof(VkAccelerationStructureInstanceKHR),
                  VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                  VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                  VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                  VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT,
                  &H.inst_buf, &H.inst_alloc, &inst_ptr) ||
        !make_buf(c, scratch_need + align,
                  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                  VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, 0, &H.scratch_buf, &H.scratch_alloc, NULL)) {
        rt_log("vk_hwrt: failed to allocate BLAS/TLAS/scratch buffers");
        return 0;
    }

    VkAccelerationStructureCreateInfoKHR asci = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR,
        .buffer = H.blas_buf, .offset = 0, .size = blas_sz.accelerationStructureSize,
        .type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR};
    if (c->vkCreateAccelerationStructureKHR(c->device, &asci, NULL, &H.blas) != VK_SUCCESS) {
        rt_log("vk_hwrt: vkCreateAccelerationStructureKHR(BLAS) failed");
        return 0;
    }
    asci.buffer = H.tlas_buf;
    asci.size = tlas_sz.accelerationStructureSize;
    asci.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    if (c->vkCreateAccelerationStructureKHR(c->device, &asci, NULL, &H.tlas) != VK_SUCCESS) {
        rt_log("vk_hwrt: vkCreateAccelerationStructureKHR(TLAS) failed");
        return 0;
    }

    VkAccelerationStructureDeviceAddressInfoKHR asdai = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR,
        .accelerationStructure = H.blas};
    H.blas_addr = c->vkGetAccelerationStructureDeviceAddressKHR(c->device, &asdai);
    H.inst_addr = buf_bda(c, H.inst_buf);
    H.scratch_addr = (buf_bda(c, H.scratch_buf) + align - 1ull) & ~(align - 1ull);

    VkAccelerationStructureInstanceKHR inst;
    memset(&inst, 0, sizeof inst);
    inst.transform.matrix[0][0] = 1.0f;
    inst.transform.matrix[1][1] = 1.0f;
    inst.transform.matrix[2][2] = 1.0f;
    inst.mask = 0xFF;
    inst.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR | VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR;
    inst.accelerationStructureReference = H.blas_addr;
    memcpy(inst_ptr, &inst, sizeof inst);
    vmaFlushAllocation(c->vma, H.inst_alloc, 0, sizeof inst);

    // 3. Descriptor set layouts, static TLAS descriptor set, pipeline layouts, samplers, and compute pipelines
    VkDescriptorSetLayoutBinding b_comp[3] = {
        {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutBinding b_tr0[2] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutBinding b_tr1[1] = {
        {0, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutBinding b_den[5] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};

    VkDescriptorSetLayoutCreateInfo d_comp = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                              .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                              .bindingCount = 3, .pBindings = b_comp};
    VkDescriptorSetLayoutCreateInfo d_tr0 = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                             .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                             .bindingCount = 2, .pBindings = b_tr0};
    VkDescriptorSetLayoutCreateInfo d_tr1 = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                             .bindingCount = 1, .pBindings = b_tr1};
    VkDescriptorSetLayoutCreateInfo d_den = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                             .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                             .bindingCount = 5, .pBindings = b_den};

    VkSamplerCreateInfo sl = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
                              .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR,
                              .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
                              .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
    VkSamplerCreateInfo sn = sl;
    sn.magFilter = sn.minFilter = VK_FILTER_NEAREST;

    if (vkCreateDescriptorSetLayout(c->device, &d_comp, NULL, &H.dsl_comp) != VK_SUCCESS ||
        vkCreateDescriptorSetLayout(c->device, &d_tr0, NULL, &H.dsl_trace0) != VK_SUCCESS ||
        vkCreateDescriptorSetLayout(c->device, &d_tr1, NULL, &H.dsl_trace1) != VK_SUCCESS ||
        vkCreateDescriptorSetLayout(c->device, &d_den, NULL, &H.dsl_den) != VK_SUCCESS ||
        vkCreateSampler(c->device, &sl, NULL, &H.lin_samp) != VK_SUCCESS ||
        vkCreateSampler(c->device, &sn, NULL, &H.near_samp) != VK_SUCCESS) {
        rt_log("vk_hwrt: descriptor/sampler init failed");
        return 0;
    }

    VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1};
    VkDescriptorPoolCreateInfo dpci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
                                       .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &ps};
    if (vkCreateDescriptorPool(c->device, &dpci, NULL, &H.tlas_pool) != VK_SUCCESS) return 0;
    VkDescriptorSetAllocateInfo dsai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                        .descriptorPool = H.tlas_pool, .descriptorSetCount = 1,
                                        .pSetLayouts = &H.dsl_trace1};
    if (vkAllocateDescriptorSets(c->device, &dsai, &H.tlas_set) != VK_SUCCESS) return 0;
    VkWriteDescriptorSetAccelerationStructureKHR w_as = {
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
        .accelerationStructureCount = 1, .pAccelerationStructures = &H.tlas};
    VkWriteDescriptorSet w_tlas = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .pNext = &w_as,
                                   .dstSet = H.tlas_set, .dstBinding = 0, .descriptorCount = 1,
                                   .descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR};
    vkUpdateDescriptorSets(c->device, 1, &w_tlas, 0, NULL);

    VkPushConstantRange pr_comp = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 32};
    VkPushConstantRange pr_tr   = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 64};
    VkPushConstantRange pr_den  = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 48};
    VkDescriptorSetLayout tr_sets[2] = {H.dsl_trace0, H.dsl_trace1};
    VkPipelineLayoutCreateInfo lc = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &H.dsl_comp, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr_comp};
    VkPipelineLayoutCreateInfo lt = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 2,
                                     .pSetLayouts = tr_sets, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr_tr};
    VkPipelineLayoutCreateInfo ld = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &H.dsl_den, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr_den};
    if (vkCreatePipelineLayout(c->device, &lc, NULL, &H.l_comp) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &lt, NULL, &H.l_trace) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &ld, NULL, &H.l_den) != VK_SUCCESS) {
        rt_log("vk_hwrt: pipeline layout init failed");
        return 0;
    }

    H.p_comp  = make_cs(c, H.l_comp,  hwrt_compact_spv, sizeof hwrt_compact_spv);
    H.p_trace = make_cs(c, H.l_trace, hwrt_trace_spv,   sizeof hwrt_trace_spv);
    H.p_den   = make_cs(c, H.l_den,   hwrt_denoise_spv, sizeof hwrt_denoise_spv);
    if (!H.p_comp || !H.p_trace || !H.p_den) {
        rt_log("vk_hwrt: compute pipeline creation failed (comp=%p trace=%p den=%p)",
               (void *)H.p_comp, (void *)H.p_trace, (void *)H.p_den);
        return 0;
    }

    rt_log("vk_hwrt: initialized BLAS (%.1f MiB) + TLAS (%.1f KiB) + scratch (%.1f MiB) + XFB (%.1f MiB)",
           blas_sz.accelerationStructureSize / 1048576.0, tlas_sz.accelerationStructureSize / 1024.0,
           (scratch_need + align) / 1048576.0, HWRT_XFB_BYTES / 1048576.0);
    return H.ok = 1;
}

static void mem_barrier(VkCommandBuffer cb, VkPipelineStageFlags2 ss, VkAccessFlags2 sa,
                        VkPipelineStageFlags2 ds, VkAccessFlags2 da) {
    VkMemoryBarrier2 mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                           .srcStageMask = ss, .srcAccessMask = sa,
                           .dstStageMask = ds, .dstAccessMask = da};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &mb};
    vkCmdPipelineBarrier2(cb, &d);
}

static void img_barrier(VkCommandBuffer cb, VkImage img, VkImageLayout old_l, VkImageLayout new_l,
                        VkPipelineStageFlags2 ss, VkAccessFlags2 sa, VkPipelineStageFlags2 ds, VkAccessFlags2 da) {
    VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                               .srcStageMask = ss, .srcAccessMask = sa,
                               .dstStageMask = ds, .dstAccessMask = da,
                               .oldLayout = old_l, .newLayout = new_l,
                               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .image = img,
                               .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &d);
}

static uint64_t tri_upper_bound(int prim, uint32_t count, uint32_t inst) {
    if (!inst) inst = 1;
    switch (prim) {
    case NVN_DRAW_PRIMITIVE_TRIANGLES:
        return (uint64_t)(count / 3u) * inst;
    case NVN_DRAW_PRIMITIVE_TRIANGLE_STRIP:
    case NVN_DRAW_PRIMITIVE_TRIANGLE_FAN:
    case NVN_DRAW_PRIMITIVE_QUAD_STRIP:
    case NVN_DRAW_PRIMITIVE_POLYGON:
        return count >= 3u ? (uint64_t)(count - 2u) * inst : 0ull;
    case NVN_DRAW_PRIMITIVE_QUADS:
        return (uint64_t)(count / 4u) * 2ull * inst;
    default:
        return 0ull;
    }
}

void vk_hwrt_frame_reset(void) {
    H.frame_started = 0;
}

int vk_hwrt_pass_prepare(VkExec *ex) {
    if (!vk_hwrt_xfb_enabled() || !ex || ex->chunked) return 0;
    if (vk_scene_classify_pass(ex) != SCENE_PASS_GBUF) return 0;
    VkCtx *c = vk_ctx();
    if (!c) return 0;
    if (!H.tried) {
        plat_mutex_lock(&H.lock);
        if (!H.tried) init_hwrt(c);
        plat_mutex_unlock(&H.lock);
    }
    if (!H.ok) return 0;
    if (!H.frame_started) {
        // First G-buffer pass of the frame (outside render pass): zero XFB capture buffer & stats
        VkProfSpan p_clr = vk_prof_begin(ex->cb, PROF_RT_XFB_CLEAR);
        mem_barrier(ex->cb,
                    VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                    VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                    VK_ACCESS_2_TRANSFER_WRITE_BIT);
        vkCmdFillBuffer(ex->cb, H.xfb_buf, 0, HWRT_XFB_BYTES, 0);
        vkCmdFillBuffer(ex->cb, H.stats_buf, 0, 16, 0);
        mem_barrier(ex->cb,
                    VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                    VK_ACCESS_2_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_TRANSFORM_FEEDBACK_BIT_EXT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                    VK_ACCESS_2_TRANSFORM_FEEDBACK_WRITE_BIT_EXT |
                    VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        vk_prof_end(ex->cb, &p_clr, 0);
        ex->recorded += 4;
        H.xfb_cursor = 0;
        H.frame_draws = 0;
        H.frame_started = 1;
    }
    return 1;
}

void vk_hwrt_draw_begin(VkExec *ex, int prim, uint32_t count, uint32_t instances) {
    if (!ex || !ex->hwrt_pass_cap || !H.ok) return;
    uint64_t tris = tri_upper_bound(prim, count, instances);
    if (!tris) return;
    // Cap any single giant instanced draw slice so one foliage batch never exhausts the whole frame budget
    if (tris > 131072ull) tris = 131072ull;
    VkDeviceSize rem = HWRT_XFB_BYTES > H.xfb_cursor ? ((HWRT_XFB_BYTES - H.xfb_cursor) / 48ull) * 48ull : 0;
    if (rem < 48ull) return;
    VkDeviceSize bytes = (VkDeviceSize)tris * 48ull;
    if (bytes > rem) bytes = rem;
    VkDeviceSize off = H.xfb_cursor;
    if (rec_owns(ex->cb)) rec_drain();
    H.cmd_bind_xfb(ex->cb, 0, 1, &H.xfb_buf, &off, &bytes);
    H.cmd_begin_xfb(ex->cb, 0, 0, NULL, NULL);
    ex->hwrt_xfb_active = 1;
    H.xfb_cursor += bytes;
    H.frame_draws++;
    ex->recorded += 2;
}

void vk_hwrt_draw_end(VkExec *ex) {
    if (!ex || !ex->hwrt_xfb_active || !H.ok) return;
    if (rec_owns(ex->cb)) rec_drain();
    H.cmd_end_xfb(ex->cb, 0, 0, NULL, NULL);
    ex->hwrt_xfb_active = 0;
    ex->recorded++;
}

void vk_hwrt_pass_end(VkExec *ex) {
    if (!ex) return;
    vk_hwrt_draw_end(ex);
    ex->hwrt_pass_cap = 0;
}

void vk_hwrt_exec(VkExec *ex, const VkExecJob *j) {
    if (!vk_hwrt_xfb_enabled() || !j || !j->scene.img || !j->depth.img) return;
    HwrtSnap s = read_snap();
    if (!s.mode || (s.strength <= 0.0f && s.debug == 0)) {
        H.frame_started = 0;
        return;
    }
    VkCtx *c = vk_ctx();
    if (!c) return;
    if (!H.tried) {
        plat_mutex_lock(&H.lock);
        if (!H.tried) init_hwrt(c);
        plat_mutex_unlock(&H.lock);
    }
    if (!H.ok || !H.frame_started) return;
    H.frame_started = 0;

    uint32_t raw_tris = (uint32_t)(H.xfb_cursor / 48ull);
    if (raw_tris > HWRT_MAX_XFB_TRIS) raw_tris = HWRT_MAX_XFB_TRIS;
    if (!raw_tris) return;
    uint32_t build_tris = raw_tris > HWRT_MAX_BLAS_TRIS ? HWRT_MAX_BLAS_TRIS : raw_tris;

    uint32_t W = j->scene.width, Hh = j->scene.height;
    if (!ensure_raw_img(c, W, Hh)) return;

    VkImageView scene_view = vk_exec_target_view(j->scene.img, j->scene.format, VK_IMAGE_VIEW_TYPE_2D,
                                                 VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    VkImageView depth_view = vk_exec_target_view(j->depth.img, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D,
                                                 VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    if (!scene_view || !depth_view) return;
    VkImageView sun_view = j->sun.img ? vk_exec_target_view(j->sun.img, j->sun.format, VK_IMAGE_VIEW_TYPE_2D,
                                                            VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0) : VK_NULL_HANDLE;
    VkImageView alb_view = j->albedo.img ? vk_exec_target_view(j->albedo.img, j->albedo.format, VK_IMAGE_VIEW_TYPE_2D,
                                                               VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0) : VK_NULL_HANDLE;

    uint32_t prev_valid = 0;
    if (H.readback_ptr) {
        vmaInvalidateAllocation(c->vma, H.readback_alloc, 0, 4);
        memcpy(&prev_valid, H.readback_ptr, 4);
    }
    if (!H.logged_init || (!H.logged_world && prev_valid > 10000u)) {
        if (prev_valid > 10000u) H.logged_world = 1;
        H.logged_init = 1;
        rt_log("vk_hwrt: Tier 2 Hardware RT active (%ux%u, mode=%d, str=%d%%, soft=%d%%, draws=%u, xfb_slots=%u, blas_tris=%u, prev_valid=%u)",
               W, Hh, s.mode, (int)(s.strength * 100.0f + 0.5f), (int)(s.softness * 100.0f + 0.5f),
               H.frame_draws, raw_tris, build_tris, prev_valid);
    }

    VkCommandBuffer cb = ex->cb;
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    const VkPipelineStageFlags2 ASB = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;

    // 1. Pass 1: Compact & unproject XFB clip-space triangles into view-space float3 BLAS buffer
    VkProfSpan p_comp = vk_prof_begin(cb, PROF_RT_COMPACT);
    mem_barrier(cb,
                VK_PIPELINE_STAGE_2_TRANSFORM_FEEDBACK_BIT_EXT | VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                VK_ACCESS_2_TRANSFORM_FEEDBACK_WRITE_BIT_EXT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                CS,
                VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.p_comp);
    VkDescriptorBufferInfo bi_comp[3] = {
        {H.xfb_buf, 0, HWRT_XFB_BYTES},
        {H.stats_buf, 0, 16},
        {H.rt_vert_buf, 0, (VkDeviceSize)build_tris * 36ull}};
    VkWriteDescriptorSet w_comp[3] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bi_comp[0]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bi_comp[1]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 2, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bi_comp[2]}};
    rec_push(H.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.l_comp, 0, 3, w_comp);
    float comp_pc[8] = {
        j->pc[0], j->pc[1], j->pc[2], (float)raw_tris,
        (float)build_tris, 160.0f, 140.0f, 0.0f};
    vkCmdPushConstants(cb, H.l_comp, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof comp_pc, comp_pc);
    vkCmdDispatch(cb, (build_tris + 127u) / 128u, 1, 1);
    vk_prof_end(cb, &p_comp, H.frame_draws);

    // 2. Copy valid triangle count to host readback (non-stalling telemetry) + build dynamic BLAS & TLAS
    mem_barrier(cb, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                ASB | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR |
                VK_ACCESS_2_TRANSFER_READ_BIT);
    VkBufferCopy bc = {0, 0, 4};
    vkCmdCopyBuffer(cb, H.stats_buf, H.readback_buf, 1, &bc);
    VkProfSpan p_blas = vk_prof_begin(cb, PROF_RT_BLAS);
    if (rec_owns(cb)) rec_drain();

    VkAccelerationStructureGeometryKHR blas_geom = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
        .geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR,
        .flags = VK_GEOMETRY_OPAQUE_BIT_KHR,
        .geometry.triangles = {
            .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR,
            .vertexFormat = VK_FORMAT_R32G32B32_SFLOAT,
            .vertexData.deviceAddress = H.rt_vert_addr,
            .vertexStride = 12,
            .maxVertex = build_tris * 3u - 1u,
            .indexType = VK_INDEX_TYPE_NONE_KHR}};
    VkAccelerationStructureBuildGeometryInfoKHR blas_bgi = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
        .type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
        .flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR,
        .mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR,
        .dstAccelerationStructure = H.blas,
        .geometryCount = 1,
        .pGeometries = &blas_geom,
        .scratchData.deviceAddress = H.scratch_addr};
    VkAccelerationStructureBuildRangeInfoKHR blas_rng = {.primitiveCount = build_tris};
    const VkAccelerationStructureBuildRangeInfoKHR *p_blas_rng = &blas_rng;
    c->vkCmdBuildAccelerationStructuresKHR(cb, 1, &blas_bgi, &p_blas_rng);
    vk_prof_end(cb, &p_blas, build_tris);

    mem_barrier(cb, ASB, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                ASB, VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR);
    VkProfSpan p_tlas = vk_prof_begin(cb, PROF_RT_TLAS);
    if (rec_owns(cb)) rec_drain();

    VkAccelerationStructureGeometryKHR tlas_geom = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
        .geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR,
        .flags = VK_GEOMETRY_OPAQUE_BIT_KHR,
        .geometry.instances = {
            .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR,
            .arrayOfPointers = VK_FALSE,
            .data.deviceAddress = H.inst_addr}};
    VkAccelerationStructureBuildGeometryInfoKHR tlas_bgi = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
        .type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR,
        .flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR,
        .mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR,
        .dstAccelerationStructure = H.tlas,
        .geometryCount = 1,
        .pGeometries = &tlas_geom,
        .scratchData.deviceAddress = H.scratch_addr};
    VkAccelerationStructureBuildRangeInfoKHR tlas_rng = {.primitiveCount = 1};
    const VkAccelerationStructureBuildRangeInfoKHR *p_tlas_rng = &tlas_rng;
    c->vkCmdBuildAccelerationStructuresKHR(cb, 1, &tlas_bgi, &p_tlas_rng);
    vk_prof_end(cb, &p_tlas, 1);

    // 3. Pass 2: Hardware rayQueryEXT trace at half resolution (RT Sun Shadows + Hardware RTAO)
    mem_barrier(cb, ASB, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                CS, VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
    img_barrier(cb, H.raw_img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

    VkProfSpan p_tr = vk_prof_begin(cb, PROF_RT_SHADOW_AO);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.p_trace);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.l_trace, 1, 1, &H.tlas_set, 0, NULL);
    VkDescriptorImageInfo ii_tr[2] = {
        {H.near_samp, depth_view, VK_IMAGE_LAYOUT_GENERAL},
        {VK_NULL_HANDLE, H.raw_view, VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet w_tr[2] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii_tr[0]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &ii_tr[1]}};
    rec_push(H.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.l_trace, 0, 2, w_tr);
    float cone_tan = 0.006f + s.softness * 0.052f;
    float tr_pc[16] = {
        j->pc[0], j->pc[1], j->pc[2], (float)s.mode,
        j->pc[4], j->pc[5], j->pc[6], cone_tan,
        (float)H.hw, (float)H.hh, (float)W, (float)Hh,
        2.2f, 120.0f, (float)(H.frame_idx & 63u), 0.0f};
    H.frame_idx++;
    vkCmdPushConstants(cb, H.l_trace, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof tr_pc, tr_pc);
    vkCmdDispatch(cb, (H.hw + 7u) / 8u, (H.hh + 7u) / 8u, 1);
    vk_prof_end(cb, &p_tr, 1);

    // 4. Pass 3: Joint-bilateral 5x5 denoise & HDR scene composite
    img_barrier(cb, H.raw_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

    VkProfSpan p_den = vk_prof_begin(cb, PROF_RT_DENOISE);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.p_den);
    VkDescriptorImageInfo ii_den[5] = {
        {H.near_samp, H.raw_view, VK_IMAGE_LAYOUT_GENERAL},
        {H.near_samp, depth_view, VK_IMAGE_LAYOUT_GENERAL},
        {H.lin_samp, sun_view ? sun_view : depth_view, VK_IMAGE_LAYOUT_GENERAL},
        {H.near_samp, alb_view ? alb_view : depth_view, VK_IMAGE_LAYOUT_GENERAL},
        {VK_NULL_HANDLE, scene_view, VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet w_den[5] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii_den[0]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii_den[1]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 2, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii_den[2]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 3, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii_den[3]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 4, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &ii_den[4]}};
    rec_push(H.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.l_den, 0, 5, w_den);
    float den_pc[12] = {
        (float)W, (float)Hh, (float)H.hw, (float)H.hh,
        (float)s.mode, s.strength, j->pc[2], (float)s.debug,
        sun_view ? 1.0f : 0.0f, alb_view ? 1.0f : 0.0f, 0.0f, 0.0f};
    vkCmdPushConstants(cb, H.l_den, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof den_pc, den_pc);
    vkCmdDispatch(cb, (W + 7u) / 8u, (Hh + 7u) / 8u, 1);
    vk_prof_end(cb, &p_den, 1);

    img_barrier(cb, j->scene.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    ex->recorded += 24;
}

void vk_hwrt_release(void) {
    VkCtx *c = vk_ctx();
    if (!c || !H.tried) return;
    free_raw_img(c);
    if (H.p_comp) vkDestroyPipeline(c->device, H.p_comp, NULL);
    if (H.p_trace) vkDestroyPipeline(c->device, H.p_trace, NULL);
    if (H.p_den) vkDestroyPipeline(c->device, H.p_den, NULL);
    if (H.l_comp) vkDestroyPipelineLayout(c->device, H.l_comp, NULL);
    if (H.l_trace) vkDestroyPipelineLayout(c->device, H.l_trace, NULL);
    if (H.l_den) vkDestroyPipelineLayout(c->device, H.l_den, NULL);
    if (H.tlas_pool) vkDestroyDescriptorPool(c->device, H.tlas_pool, NULL);
    if (H.dsl_comp) vkDestroyDescriptorSetLayout(c->device, H.dsl_comp, NULL);
    if (H.dsl_trace0) vkDestroyDescriptorSetLayout(c->device, H.dsl_trace0, NULL);
    if (H.dsl_trace1) vkDestroyDescriptorSetLayout(c->device, H.dsl_trace1, NULL);
    if (H.dsl_den) vkDestroyDescriptorSetLayout(c->device, H.dsl_den, NULL);
    if (H.lin_samp) vkDestroySampler(c->device, H.lin_samp, NULL);
    if (H.near_samp) vkDestroySampler(c->device, H.near_samp, NULL);
    if (H.tlas && c->vkDestroyAccelerationStructureKHR) c->vkDestroyAccelerationStructureKHR(c->device, H.tlas, NULL);
    if (H.blas && c->vkDestroyAccelerationStructureKHR) c->vkDestroyAccelerationStructureKHR(c->device, H.blas, NULL);
    if (H.scratch_buf) vmaDestroyBuffer(c->vma, H.scratch_buf, H.scratch_alloc);
    if (H.inst_buf) vmaDestroyBuffer(c->vma, H.inst_buf, H.inst_alloc);
    if (H.tlas_buf) vmaDestroyBuffer(c->vma, H.tlas_buf, H.tlas_alloc);
    if (H.blas_buf) vmaDestroyBuffer(c->vma, H.blas_buf, H.blas_alloc);
    if (H.rt_vert_buf) vmaDestroyBuffer(c->vma, H.rt_vert_buf, H.rt_vert_alloc);
    if (H.readback_buf) vmaDestroyBuffer(c->vma, H.readback_buf, H.readback_alloc);
    if (H.stats_buf) vmaDestroyBuffer(c->vma, H.stats_buf, H.stats_alloc);
    if (H.xfb_buf) vmaDestroyBuffer(c->vma, H.xfb_buf, H.xfb_alloc);
    memset(&H, 0, sizeof H);
    H.lock = (PlatMutex)PLAT_MUTEX_INIT;
}
