// Hardware Vulkan MSAA (2x / 4x / 8x) for TotK's deferred + forward hybrid renderer.
// Layer A: N-sample MSAA G-buffer pass (SCENE_PASS_GBUF) -> msaa_gbuf_resolve.frag (depth-cluster smart resolve
//          + exact hardware subpixel coverage mask in RG16F). Reversed-Z D32F resolved via MAX_BIT / SAMPLE_ZERO_BIT.
// Layer C: msaa_lit_edge.comp in vk_scene_exec right after SCENE_PASS_COMPOSITE -> blends only true MSAA silhouette
//          pixels with exact hardware coverage (fg_samples / N) using Karis tone-weighted HDR mixing.
// Layer B: N-sample MSAA forward 3D passes onto S.scene + D32F -> msaa_expand.frag expands lit 1x S.scene into
//          N-sample S.scene_ms, retains N-sample D32F_ms for true subpixel depth testing, and msaa_scene_resolve.frag
//          performs Karis luminance-weighted HDR resolve back to 1x S.scene before bloom/tonemap/feedback loops.
#include "vk_msaa.h"

#include <string.h>

#include "cfg.h"
#include "host.h"
#include "msaa_expand_spv.h"
#include "msaa_fs_spv.h"
#include "msaa_gbuf_resolve_spv.h"
#include "msaa_lit_edge_spv.h"
#include "msaa_scene_resolve_spv.h"
#include "platform/platform.h"
#include "vk_exec.h"
#include "vk_rec.h"
#include "vk_scene.h"

// Fixed 5 G-buffer colour target slots we intercept: [0] normal, [1] albedo, [3] material, [5] scene, [7] linear depth.
static const int GBUF_SLOTS[5] = {0, 1, 3, 5, 7};
static const VkFormat GBUF_FMTS[5] = {
    VK_FORMAT_R8G8B8A8_UNORM,
    VK_FORMAT_R8G8B8A8_SRGB,
    VK_FORMAT_R8G8B8A8_UNORM,
    VK_FORMAT_B10G11R11_UFLOAT_PACK32,
    VK_FORMAT_R32_SFLOAT,
};

typedef struct {
    int samples;        // 1 (off), 2, 4, or 8
    int sample_shading; // 0 = standard, 1 = supersample
    int debug;          // 0 = normal, 1 = silhouette coverage visualization
} MsaaSnap;

static struct {
    unsigned seen;
    int cur;
    MsaaSnap snap[2];
    PlatMutex lock;
} P = {.seen = ~0u, .lock = PLAT_MUTEX_INIT};

int vk_msaa_max_samples(void) {
    VkCtx *c = vk_ctx();
    if (!c) return 1;
    if (c->msaa_mask & VK_SAMPLE_COUNT_8_BIT) return 8;
    if (c->msaa_mask & VK_SAMPLE_COUNT_4_BIT) return 4;
    if (c->msaa_mask & VK_SAMPLE_COUNT_2_BIT) return 2;
    return 1;
}

int vk_msaa_upscaler_blocked(void) {
    const char *u = cfg_scene_upscaler();
    return u && strcmp(u, "off") != 0;
}

static int clamp_samples(int want) {
    VkCtx *c = vk_ctx();
    if (!c || want <= 1) return 1;
    if (want >= 8 && (c->msaa_mask & VK_SAMPLE_COUNT_8_BIT)) return 8;
    if (want >= 4 && (c->msaa_mask & VK_SAMPLE_COUNT_4_BIT)) return 4;
    if (want >= 2 && (c->msaa_mask & VK_SAMPLE_COUNT_2_BIT)) return 2;
    return 1;
}

static MsaaSnap read_snap(void) {
    VkCtx *c = vk_ctx();
    if (!c) return (MsaaSnap){1, 0, 0};
    unsigned v = cfg_version();
    if (__atomic_load_n(&P.seen, __ATOMIC_ACQUIRE) != v) {
        plat_mutex_lock(&P.lock);
        if (P.seen != v) {
            MsaaSnap *s = &P.snap[!P.cur];
            const char *mv = cfg_value("TOTK_MSAA");
            int want = 1;
            if (!strcmp(mv, "8x")) want = 8;
            else if (!strcmp(mv, "4x")) want = 4;
            else if (!strcmp(mv, "2x")) want = 2;
            s->samples = vk_msaa_upscaler_blocked() ? 1 : clamp_samples(want);
            s->sample_shading = (s->samples > 1 && c->has_sample_shading &&
                                 !strcmp(cfg_value("TOTK_MSAA_SHADING"), "supersample")) ? 1 : 0;
            s->debug = cfg_bool("TOTK_MSAA_DEBUG") ? 1 : 0;
            __atomic_store_n(&P.cur, !P.cur, __ATOMIC_RELEASE);
            __atomic_store_n(&P.seen, v, __ATOMIC_RELEASE);
        }
        plat_mutex_unlock(&P.lock);
    }
    return P.snap[__atomic_load_n(&P.cur, __ATOMIC_ACQUIRE)];
}

int vk_msaa_samples(void) { return read_snap().samples; }
int vk_msaa_sample_shading(void) { return read_snap().sample_shading; }
int vk_msaa_wanted(void) { return read_snap().samples > 1; }

// Pending clear tracker keyed by 1x VkImage (captured outside render pass so MSAA targets clear via LOAD_OP_CLEAR).
#define CLEAR_CAP 12
typedef struct { VkImage img; VkClearColorValue cv; int valid; } ColorClearEnt;

static struct {
    PlatMutex lock;
    int tried, ok;
    int logged_samples, logged_ss;
    PFN_vkCmdPushDescriptorSetKHR push;

    // Layouts, samplers, and sample-count-independent pipelines
    VkDescriptorSetLayout dsl_gbuf, dsl_1tex, dsl_edge;
    VkPipelineLayout l_gbuf, l_1tex, l_edge;
    VkPipeline p_gbuf_res;    // 6-MRT resolve -> 1x G-buffer + RG16F edge_meta
    VkPipeline p_gbuf_res_nolin; // 6-MRT resolve with slot 4 = UNDEFINED (before pass 0045 attaches R32F)
    VkPipeline p_scene_res;   // 1-RT Karis HDR resolve -> 1x B10G11R11 scene
    VkPipeline p_edge;        // compute: Layer C deferred silhouette coverage blend
    VkPipeline p_expand;      // 1-RT fullscreen expand -> N-sample fwd_scene_ms (rebuilt when samples changes)
    VkPipeline p_expand_r32;  // 1-RT fullscreen expand -> N-sample gbuf_ms[4] R32F linear depth
    int expand_samples;
    VkSampler near_samp;

    // Resolution & sample-count-dependent images
    uint32_t w, h;
    int samples;
    int img_init;             // 0 until first UNDEFINED -> GENERAL transition
    VkImage gbuf_ms[5];       // [0] norm, [1] alb, [2] mat(slot3), [3] scene(slot5), [4] lin_depth(slot7)
    VmaAllocation gbuf_alloc[5];
    VkImageView gbuf_view[5];
    VkImage d32_ms;           // N-sample D32_SFLOAT depth shared across G-buffer (Layer A) and Forward 3D (Layer B)
    VmaAllocation d32_alloc;
    VkImageView d32_view;
    VkImage fwd_ms;           // N-sample B10G11R11 forward scene target (Layer B)
    VmaAllocation fwd_alloc;
    VkImageView fwd_view;
    VkImage edge_img;         // 1x RG16F: r = fg_coverage, g = bg_depth
    VmaAllocation edge_alloc;
    VkImageView edge_view;
    VkImage lit_copy;         // 1x B10G11R11 snapshot of lit scene for Layer C 3x3 neighbour reads
    VmaAllocation lit_alloc;
    VkImageView lit_view;

    // Per-frame state (main replay thread; chunked replay pauses while MSAA is active)
    VkExecTarget gbuf_1x[5];  // 1x targets for the 5 G-buffer slots ([4] NULL until GBUF8)
    VkExecTarget d32_1x;      // 1x D32F depth target
    VkExecTarget r32_1x;      // 1x R32F linear depth written by pass 0044 (LINDEPTH)
    VkExecTarget scene_1x;    // 1x B10G11R11 lit scene target
    int gbuf_dirty;           // 1 while MSAA G-buffer holds unresolved writes
    int gbuf_started;         // 1 once G-buffer MSAA companions have been cleared/drawn this frame
    int r32_needs_expand;     // 1 after 1x LINDEPTH pass ran, pending expand into N-sample gbuf_ms[4]
    int edge_valid;           // 1 after Layer A resolved G-buffer and wrote edge_img
    int lit_edge_done;        // 1 after Layer C finished (enables Layer B forward MSAA)
    int fwd_dirty;            // 1 while fwd_ms holds unresolved forward writes
    int fwd_expanded;         // 1 while fwd_ms is initialized with lit scene

    ColorClearEnt cclears[CLEAR_CAP];
    VkImage dclear_img;
    VkClearDepthStencilValue dclear_val;
    int dclear_valid;
} M = {.lock = PLAT_MUTEX_INIT};

static void img_bar(VkCommandBuffer cb, VkImage img, VkImageAspectFlags asp, VkImageLayout old_l, VkImageLayout new_l,
                    VkPipelineStageFlags2 ss, VkAccessFlags2 sa, VkPipelineStageFlags2 ds, VkAccessFlags2 da) {
    VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                               .srcStageMask = ss, .srcAccessMask = sa,
                               .dstStageMask = ds, .dstAccessMask = da,
                               .oldLayout = old_l, .newLayout = new_l,
                               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .image = img,
                               .subresourceRange = {asp, 0, 1, 0, 1}};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &d);
}

static VkPipeline make_fs_pipe(VkCtx *c, VkPipelineLayout lay, const uint32_t *fcode, size_t fbytes,
                               uint32_t n_color, const VkFormat *fmts, int samples) {
    VkShaderModuleCreateInfo vmi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                    .codeSize = sizeof msaa_fs_spv, .pCode = msaa_fs_spv};
    VkShaderModuleCreateInfo fmi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                    .codeSize = fbytes, .pCode = fcode};
    VkShaderModule vm = VK_NULL_HANDLE, fm = VK_NULL_HANDLE;
    if (vkCreateShaderModule(c->device, &vmi, NULL, &vm) != VK_SUCCESS ||
        vkCreateShaderModule(c->device, &fmi, NULL, &fm) != VK_SUCCESS) {
        if (vm) vkDestroyShaderModule(c->device, vm, NULL);
        if (fm) vkDestroyShaderModule(c->device, fm, NULL);
        return VK_NULL_HANDLE;
    }
    VkPipelineShaderStageCreateInfo st[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT,
         .module = vm, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
         .module = fm, .pName = "main"}};
    VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
                                                 .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkPipelineViewportStateCreateInfo vp = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
                                                 .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
                                                 .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1.0f};
    VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                                               .rasterizationSamples = (VkSampleCountFlagBits)samples};
    VkPipelineColorBlendAttachmentState cba[8];
    memset(cba, 0, sizeof cba);
    for (uint32_t i = 0; i < n_color; i++) cba[i].colorWriteMask = 0xf;
    VkPipelineColorBlendStateCreateInfo cb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
                                              .attachmentCount = n_color, .pAttachments = cba};
    VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT_WITH_COUNT, VK_DYNAMIC_STATE_SCISSOR_WITH_COUNT};
    VkPipelineDynamicStateCreateInfo dy = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
                                           .dynamicStateCount = 2, .pDynamicStates = dyn};
    VkPipelineRenderingCreateInfo ri = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
                                        .colorAttachmentCount = n_color, .pColorAttachmentFormats = fmts};
    VkGraphicsPipelineCreateInfo gi = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &ri,
                                       .stageCount = 2, .pStages = st, .pVertexInputState = &vi,
                                       .pInputAssemblyState = &ia, .pViewportState = &vp, .pRasterizationState = &rs,
                                       .pMultisampleState = &ms, .pColorBlendState = &cb, .pDynamicState = &dy,
                                       .layout = lay};
    VkPipeline p = VK_NULL_HANDLE;
    VkResult r = vkCreateGraphicsPipelines(c->device, VK_NULL_HANDLE, 1, &gi, NULL, &p);
    vkDestroyShaderModule(c->device, vm, NULL);
    vkDestroyShaderModule(c->device, fm, NULL);
    return r == VK_SUCCESS ? p : VK_NULL_HANDLE;
}

static VkPipeline make_cs_pipe(VkCtx *c, VkPipelineLayout lay, const uint32_t *code, size_t bytes) {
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

static int init_pipes(VkCtx *c) {
    M.tried = 1;
    M.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    if (!M.push) return 0;

    VkDescriptorSetLayoutBinding b_gbuf[6];
    for (int i = 0; i < 6; i++)
        b_gbuf[i] = (VkDescriptorSetLayoutBinding){(uint32_t)i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                                                   VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
    VkDescriptorSetLayoutBinding b_1tex[1] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL}};
    VkDescriptorSetLayoutBinding b_edge[4] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};

    VkDescriptorSetLayoutCreateInfo d_gb = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                            .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                            .bindingCount = 6, .pBindings = b_gbuf};
    VkDescriptorSetLayoutCreateInfo d_1t = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                            .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                            .bindingCount = 1, .pBindings = b_1tex};
    VkDescriptorSetLayoutCreateInfo d_ed = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                            .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                            .bindingCount = 4, .pBindings = b_edge};

    VkSamplerCreateInfo sn = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
                              .magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_NEAREST,
                              .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
                              .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
    if (vkCreateDescriptorSetLayout(c->device, &d_gb, NULL, &M.dsl_gbuf) != VK_SUCCESS ||
        vkCreateDescriptorSetLayout(c->device, &d_1t, NULL, &M.dsl_1tex) != VK_SUCCESS ||
        vkCreateDescriptorSetLayout(c->device, &d_ed, NULL, &M.dsl_edge) != VK_SUCCESS ||
        vkCreateSampler(c->device, &sn, NULL, &M.near_samp) != VK_SUCCESS) {
        rt_log("vk_msaa: descriptor/sampler init failed");
        return 0;
    }

    VkPushConstantRange pr_f = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16};
    VkPushConstantRange pr_c = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 16};
    VkPipelineLayoutCreateInfo lg = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &M.dsl_gbuf, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr_f};
    VkPipelineLayoutCreateInfo l1 = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &M.dsl_1tex, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr_f};
    VkPipelineLayoutCreateInfo le = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &M.dsl_edge, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr_c};
    if (vkCreatePipelineLayout(c->device, &lg, NULL, &M.l_gbuf) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &l1, NULL, &M.l_1tex) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &le, NULL, &M.l_edge) != VK_SUCCESS) {
        rt_log("vk_msaa: pipeline layout init failed");
        return 0;
    }

    VkFormat gbuf_out_fmts[6] = {
        GBUF_FMTS[0], GBUF_FMTS[1], GBUF_FMTS[2], GBUF_FMTS[3], GBUF_FMTS[4], VK_FORMAT_R16G16_SFLOAT};
    VkFormat gbuf_out_fmts_nolin[6] = {
        GBUF_FMTS[0], GBUF_FMTS[1], GBUF_FMTS[2], GBUF_FMTS[3], VK_FORMAT_UNDEFINED, VK_FORMAT_R16G16_SFLOAT};
    VkFormat sc_fmt = VK_FORMAT_B10G11R11_UFLOAT_PACK32;
    M.p_gbuf_res       = make_fs_pipe(c, M.l_gbuf, msaa_gbuf_resolve_spv, sizeof msaa_gbuf_resolve_spv, 6, gbuf_out_fmts, 1);
    M.p_gbuf_res_nolin = make_fs_pipe(c, M.l_gbuf, msaa_gbuf_resolve_spv, sizeof msaa_gbuf_resolve_spv, 6, gbuf_out_fmts_nolin, 1);
    M.p_scene_res      = make_fs_pipe(c, M.l_1tex, msaa_scene_resolve_spv, sizeof msaa_scene_resolve_spv, 1, &sc_fmt, 1);
    M.p_edge           = make_cs_pipe(c, M.l_edge, msaa_lit_edge_spv, sizeof msaa_lit_edge_spv);
    if (!M.p_gbuf_res || !M.p_gbuf_res_nolin || !M.p_scene_res || !M.p_edge) {
        rt_log("vk_msaa: pipeline creation failed (gbuf=%p nolin=%p scene=%p edge=%p)",
               (void *)M.p_gbuf_res, (void *)M.p_gbuf_res_nolin, (void *)M.p_scene_res, (void *)M.p_edge);
        return 0;
    }
    return M.ok = 1;
}

static int make_img2d(VkCtx *c, uint32_t w, uint32_t h, VkFormat fmt, int samples, VkImageUsageFlags usage,
                      VkImageAspectFlags asp, VkImage *img, VmaAllocation *alloc, VkImageView *view) {
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                            .format = fmt, .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1,
                            .samples = (VkSampleCountFlagBits)samples, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = usage};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ii, &ai, img, alloc, NULL) != VK_SUCCESS) {
        *img = VK_NULL_HANDLE;
        return 0;
    }
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = *img,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = fmt,
                                .subresourceRange = {asp, 0, 1, 0, 1}};
    if (vkCreateImageView(c->device, &vi, NULL, view) != VK_SUCCESS) {
        vmaDestroyImage(c->vma, *img, *alloc);
        *img = VK_NULL_HANDLE;
        *view = VK_NULL_HANDLE;
        return 0;
    }
    return 1;
}

static void free_imgs(VkCtx *c) {
    for (int i = 0; i < 5; i++) {
        if (M.gbuf_view[i]) vkDestroyImageView(c->device, M.gbuf_view[i], NULL);
        if (M.gbuf_ms[i]) vmaDestroyImage(c->vma, M.gbuf_ms[i], M.gbuf_alloc[i]);
        M.gbuf_view[i] = VK_NULL_HANDLE, M.gbuf_ms[i] = VK_NULL_HANDLE;
    }
    if (M.d32_view) vkDestroyImageView(c->device, M.d32_view, NULL);
    if (M.d32_ms) vmaDestroyImage(c->vma, M.d32_ms, M.d32_alloc);
    if (M.fwd_view) vkDestroyImageView(c->device, M.fwd_view, NULL);
    if (M.fwd_ms) vmaDestroyImage(c->vma, M.fwd_ms, M.fwd_alloc);
    if (M.edge_view) vkDestroyImageView(c->device, M.edge_view, NULL);
    if (M.edge_img) vmaDestroyImage(c->vma, M.edge_img, M.edge_alloc);
    if (M.lit_view) vkDestroyImageView(c->device, M.lit_view, NULL);
    if (M.lit_copy) vmaDestroyImage(c->vma, M.lit_copy, M.lit_alloc);
    M.d32_view = M.fwd_view = M.edge_view = M.lit_view = VK_NULL_HANDLE;
    M.d32_ms = M.fwd_ms = M.edge_img = M.lit_copy = VK_NULL_HANDLE;
    M.w = M.h = 0;
    M.samples = 0;
    M.img_init = 0;
    M.gbuf_dirty = M.gbuf_started = M.r32_needs_expand = M.edge_valid = M.lit_edge_done = M.fwd_dirty = M.fwd_expanded = 0;
}

static int ensure_imgs(VkCtx *c, uint32_t w, uint32_t h, int samples) {
    if (M.gbuf_ms[0] && M.w == w && M.h == h && M.samples == samples && M.p_expand && M.p_expand_r32 &&
        M.expand_samples == samples)
        return 1;
    vk_queue_lock();
    vkDeviceWaitIdle(c->device);
    vk_queue_unlock();
    free_imgs(c);
    if (M.p_expand) { vkDestroyPipeline(c->device, M.p_expand, NULL); M.p_expand = VK_NULL_HANDLE; }
    if (M.p_expand_r32) { vkDestroyPipeline(c->device, M.p_expand_r32, NULL); M.p_expand_r32 = VK_NULL_HANDLE; }
    M.expand_samples = 0;

    VkFormat sc_fmt = VK_FORMAT_B10G11R11_UFLOAT_PACK32;
    VkFormat r32_fmt = VK_FORMAT_R32_SFLOAT;
    M.p_expand = make_fs_pipe(c, M.l_1tex, msaa_expand_spv, sizeof msaa_expand_spv, 1, &sc_fmt, samples);
    M.p_expand_r32 = make_fs_pipe(c, M.l_1tex, msaa_expand_spv, sizeof msaa_expand_spv, 1, &r32_fmt, samples);
    if (!M.p_expand || !M.p_expand_r32) {
        rt_log("vk_msaa: failed to build %dx expand pipelines", samples);
        return 0;
    }
    M.expand_samples = samples;

    for (int i = 0; i < 5; i++) {
        if (!make_img2d(c, w, h, GBUF_FMTS[i], samples,
                        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                        VK_IMAGE_ASPECT_COLOR_BIT, &M.gbuf_ms[i], &M.gbuf_alloc[i], &M.gbuf_view[i])) {
            free_imgs(c);
            return 0;
        }
    }
    if (!make_img2d(c, w, h, VK_FORMAT_D32_SFLOAT, samples,
                    VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                    VK_IMAGE_ASPECT_DEPTH_BIT, &M.d32_ms, &M.d32_alloc, &M.d32_view) ||
        !make_img2d(c, w, h, VK_FORMAT_B10G11R11_UFLOAT_PACK32, samples,
                    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                    VK_IMAGE_ASPECT_COLOR_BIT, &M.fwd_ms, &M.fwd_alloc, &M.fwd_view) ||
        !make_img2d(c, w, h, VK_FORMAT_R16G16_SFLOAT, 1,
                    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                    VK_IMAGE_ASPECT_COLOR_BIT, &M.edge_img, &M.edge_alloc, &M.edge_view) ||
        !make_img2d(c, w, h, VK_FORMAT_B10G11R11_UFLOAT_PACK32, 1,
                    VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                    VK_IMAGE_ASPECT_COLOR_BIT, &M.lit_copy, &M.lit_alloc, &M.lit_view)) {
        free_imgs(c);
        return 0;
    }
    M.w = w, M.h = h, M.samples = samples, M.img_init = 0;
    rt_log("vk_msaa: allocated %dx hardware MSAA targets (%ux%u, G-buffer 5+D32F + Forward S.scene)", samples, w, h);
    return 1;
}

static void init_img_layouts(VkCommandBuffer cb) {
    if (M.img_init) return;
    const VkPipelineStageFlags2 ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    for (int i = 0; i < 5; i++)
        img_bar(cb, M.gbuf_ms[i], VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                ALL, 0, ALL, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    img_bar(cb, M.d32_ms, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
            ALL, 0, ALL, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    img_bar(cb, M.fwd_ms, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
            ALL, 0, ALL, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    img_bar(cb, M.edge_img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
            ALL, 0, ALL, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    img_bar(cb, M.lit_copy, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
            ALL, 0, ALL, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    M.img_init = 1;
}

void vk_msaa_capture_clear_color(const VkExecTarget *t, const VkClearColorValue *cv) {
    if (!t || !t->image || t->width < 640 || t->level != 0 || vk_msaa_samples() <= 1) return;
    int slot = -1;
    for (int i = 0; i < CLEAR_CAP; i++) {
        if (M.cclears[i].valid && M.cclears[i].img == t->image) { slot = i; break; }
        if (!M.cclears[i].valid && slot < 0) slot = i;
    }
    if (slot < 0) slot = 0;
    M.cclears[slot] = (ColorClearEnt){t->image, *cv, 1};
}

void vk_msaa_capture_clear_ds(const VkExecTarget *t, const VkClearDepthStencilValue *dsv) {
    if (!t || !t->image || t->format != VK_FORMAT_D32_SFLOAT || t->width < 640 || t->level != 0 || vk_msaa_samples() <= 1)
        return;
    M.dclear_img = t->image;
    M.dclear_val = *dsv;
    M.dclear_valid = 1;
}

static int take_color_clear(VkImage img, VkClearColorValue *out) {
    for (int i = 0; i < CLEAR_CAP; i++) {
        if (M.cclears[i].valid && M.cclears[i].img == img) {
            *out = M.cclears[i].cv;
            M.cclears[i].valid = 0;
            return 1;
        }
    }
    return 0;
}

enum {
    MSAA_NONE = 0,
    MSAA_GBUF6,     // primary opaque G-buffer (pass 0037/0038: slots 0,1,3,5 + D32F; no R32F linear depth yet)
    MSAA_GBUF8,     // secondary opaque G-buffer (pass 0045/0051/0095..0098: slots 0,1,3,5,7 + D32F)
    MSAA_DECAL,     // deferred decal pass (pass 0054: slots 0=albedo, 1=material + D32F)
    MSAA_LINDEPTH,  // 1x depth linearization pass (pass 0044: slot 0=R32F + D32F; stays 1x, triggers R32F expand)
    MSAA_FWD,       // forward 3D pass on S.scene + D32F (pass 0120/0127: Layer B)
};

// Classify every 3D pass in TotK's deferred + forward render graph
static int classify_pass(const VkExec *ex) {
    if (ex->pass_noatt || ex->pass_w < 640 || ex->pass_layers != 1) return MSAA_NONE;
    if (!ex->depth.image || ex->depth.format != VK_FORMAT_D32_SFLOAT || ex->depth.level != 0) return MSAA_NONE;

    // 1. G-buffer passes (6-slot primary or 8-slot secondary with R32F linear depth in slot 7)
    if (ex->pass_ncolor >= 6 && !ex->color[2].image && !ex->color[4].image && !ex->color[6].image) {
        int ok4 = 1;
        for (int i = 0; i < 4; i++) {
            const VkExecTarget *t = &ex->color[GBUF_SLOTS[i]];
            if (!t->image || !t->img || t->level != 0 || t->format != GBUF_FMTS[i] ||
                t->width != ex->pass_w || t->height != ex->pass_h) {
                ok4 = 0;
                break;
            }
        }
        if (ok4) {
            if (ex->pass_ncolor >= 8 && ex->color[7].image) {
                const VkExecTarget *t7 = &ex->color[7];
                if (t7->img && t7->level == 0 && t7->format == VK_FORMAT_R32_SFLOAT &&
                    t7->width == ex->pass_w && t7->height == ex->pass_h)
                    return MSAA_GBUF8;
                return MSAA_NONE;
            }
            return MSAA_GBUF6;
        }
    }

    // 2. Depth linearization pass (pass 0044: writes 1x R32F from resolved 1x D32F)
    if (M.gbuf_started && ex->pass_ncolor == 1 && ex->pass_w == M.w && ex->pass_h == M.h &&
        ex->depth.image == M.d32_1x.image && ex->color[0].image && ex->color[0].img &&
        ex->color[0].level == 0 && ex->color[0].format == VK_FORMAT_R32_SFLOAT)
        return MSAA_LINDEPTH;

    // 3. Deferred decal pass (pass 0054: writes albedo + material while sampling 1x G-buffer/D32F)
    if (M.gbuf_started && ex->pass_ncolor == 2 && ex->pass_w == M.w && ex->pass_h == M.h &&
        ex->depth.image == M.d32_1x.image &&
        ex->color[0].image == M.gbuf_1x[1].image && ex->color[0].level == 0 &&
        ex->color[1].image == M.gbuf_1x[2].image && ex->color[1].level == 0)
        return MSAA_DECAL;

    // 4. Forward 3D passes on S.scene + D32F (after Layer C lighting composite, before tonemap)
    if (M.lit_edge_done && !vk_scene_after_tonemap(NULL, NULL) && ex->pass_ncolor == 1 &&
        ex->pass_w == M.w && ex->pass_h == M.h && M.scene_1x.image && M.d32_1x.image &&
        ex->color[0].image == M.scene_1x.image && ex->color[0].level == 0 &&
        ex->depth.image == M.d32_1x.image)
        return MSAA_FWD;

    return MSAA_NONE;
}

static void resolve_gbuf_now(VkExec *ex) {
    if (!M.gbuf_dirty || !M.ok || !M.gbuf_ms[0]) return;
    M.gbuf_dirty = 0;

    int has_lin = (M.gbuf_1x[4].img != NULL);
    VkImageView out_v[6];
    for (int i = 0; i < 4; i++) {
        if (!M.gbuf_1x[i].img) return;
        out_v[i] = vk_exec_target_view(M.gbuf_1x[i].img, GBUF_FMTS[i], VK_IMAGE_VIEW_TYPE_2D,
                                       VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
        if (!out_v[i]) return;
    }
    if (has_lin) {
        out_v[4] = vk_exec_target_view(M.gbuf_1x[4].img, GBUF_FMTS[4], VK_IMAGE_VIEW_TYPE_2D,
                                       VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
        if (!out_v[4]) has_lin = 0;
    }
    if (!has_lin) out_v[4] = VK_NULL_HANDLE;
    out_v[5] = M.edge_view;

    VkCommandBuffer cb = ex->cb;
    VkProfSpan p_res = vk_prof_begin(cb, PROF_MSAA_GBUF_RES);
    const VkPipelineStageFlags2 CA = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    const VkPipelineStageFlags2 DS = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    const VkPipelineStageFlags2 FS = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    for (int i = 0; i < 5; i++)
        img_bar(cb, M.gbuf_ms[i], VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                CA, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, FS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    img_bar(cb, M.d32_ms, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
            DS, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, FS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

    VkRenderingAttachmentInfo ca[6];
    for (int i = 0; i < 6; i++) {
        ca[i] = (VkRenderingAttachmentInfo){
            .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
            .imageView = out_v[i],
            .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
            .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .storeOp = out_v[i] ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE};
    }
    VkRenderingInfo ri = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
                          .renderArea = {{0, 0}, {M.w, M.h}}, .layerCount = 1,
                          .colorAttachmentCount = 6, .pColorAttachments = ca};
    vkCmdBeginRendering(cb, &ri);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, has_lin ? M.p_gbuf_res : M.p_gbuf_res_nolin);
    VkViewport vp = {0.0f, 0.0f, (float)M.w, (float)M.h, 0.0f, 1.0f};
    VkRect2D sc = {{0, 0}, {M.w, M.h}};
    vkCmdSetViewportWithCount(cb, 1, &vp);
    vkCmdSetScissorWithCount(cb, 1, &sc);

    VkDescriptorImageInfo ii[6];
    VkWriteDescriptorSet w[6];
    for (int i = 0; i < 5; i++)
        ii[i] = (VkDescriptorImageInfo){M.near_samp, M.gbuf_view[i], VK_IMAGE_LAYOUT_GENERAL};
    ii[5] = (VkDescriptorImageInfo){M.near_samp, M.d32_view, VK_IMAGE_LAYOUT_GENERAL};
    for (int i = 0; i < 6; i++)
        w[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = (uint32_t)i,
                                      .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                      .pImageInfo = &ii[i]};
    rec_push(M.push, cb, VK_PIPELINE_BIND_POINT_GRAPHICS, M.l_gbuf, 0, 6, w);
    int32_t pc[4] = {M.samples, has_lin, 0, 0};
    vkCmdPushConstants(cb, M.l_gbuf, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, pc);
    vkCmdDraw(cb, 3, 1, 0, 0);
    vkCmdEndRendering(cb);

    for (int i = 0; i < 5; i++)
        if (M.gbuf_1x[i].image)
            img_bar(cb, M.gbuf_1x[i].image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                    CA, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    img_bar(cb, M.edge_img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
            CA, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    vk_prof_end(cb, &p_res, 1);

    M.edge_valid = 1;
    ex->recorded += 20;
    ex->dirty = VK_EXEC_DIRTY_ALL;
    vk_exec_draw_new_cb(ex);
}

static void expand_r32_now(VkExec *ex, const VkExecTarget *r32_1x) {
    if (!M.ok || !M.p_expand_r32 || !M.gbuf_ms[4] || !r32_1x || !r32_1x->img) return;
    VkImageView src_v = vk_exec_target_view(r32_1x->img, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D,
                                            VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    if (!src_v) return;
    VkCommandBuffer cb = ex->cb;
    VkProfSpan p_er = vk_prof_begin(cb, PROF_MSAA_EXPAND_R32);
    img_bar(cb, r32_1x->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

    VkRenderingAttachmentInfo ca = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
                                    .imageView = M.gbuf_view[4], .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
                                    .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
    VkRenderingInfo ri = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
                          .renderArea = {{0, 0}, {M.w, M.h}}, .layerCount = 1,
                          .colorAttachmentCount = 1, .pColorAttachments = &ca};
    vkCmdBeginRendering(cb, &ri);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, M.p_expand_r32);
    VkViewport vp = {0.0f, 0.0f, (float)M.w, (float)M.h, 0.0f, 1.0f};
    VkRect2D sc = {{0, 0}, {M.w, M.h}};
    vkCmdSetViewportWithCount(cb, 1, &vp);
    vkCmdSetScissorWithCount(cb, 1, &sc);
    VkDescriptorImageInfo ii = {M.near_samp, src_v, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet w = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1,
                              .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii};
    rec_push(M.push, cb, VK_PIPELINE_BIND_POINT_GRAPHICS, M.l_1tex, 0, 1, &w);
    vkCmdDraw(cb, 3, 1, 0, 0);
    vkCmdEndRendering(cb);

    img_bar(cb, M.gbuf_ms[4], VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    vk_prof_end(cb, &p_er, 1);
    ex->recorded += 10;
    ex->dirty = VK_EXEC_DIRTY_ALL;
    vk_exec_draw_new_cb(ex);
}

static void expand_fwd_now(VkExec *ex, const VkExecTarget *scene_1x) {
    if (!M.ok || !M.p_expand || !M.fwd_ms || !scene_1x->img) return;
    VkImageView src_v = vk_exec_target_view(scene_1x->img, VK_FORMAT_B10G11R11_UFLOAT_PACK32, VK_IMAGE_VIEW_TYPE_2D,
                                            VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    if (!src_v) return;
    VkCommandBuffer cb = ex->cb;
    VkProfSpan p_ef = vk_prof_begin(cb, PROF_MSAA_FWD_EXP);
    img_bar(cb, scene_1x->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

    VkRenderingAttachmentInfo ca = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
                                    .imageView = M.fwd_view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
                                    .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
    VkRenderingInfo ri = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
                          .renderArea = {{0, 0}, {M.w, M.h}}, .layerCount = 1,
                          .colorAttachmentCount = 1, .pColorAttachments = &ca};
    vkCmdBeginRendering(cb, &ri);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, M.p_expand);
    VkViewport vp = {0.0f, 0.0f, (float)M.w, (float)M.h, 0.0f, 1.0f};
    VkRect2D sc = {{0, 0}, {M.w, M.h}};
    vkCmdSetViewportWithCount(cb, 1, &vp);
    vkCmdSetScissorWithCount(cb, 1, &sc);
    VkDescriptorImageInfo ii = {M.near_samp, src_v, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet w = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1,
                              .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii};
    rec_push(M.push, cb, VK_PIPELINE_BIND_POINT_GRAPHICS, M.l_1tex, 0, 1, &w);
    vkCmdDraw(cb, 3, 1, 0, 0);
    vkCmdEndRendering(cb);

    img_bar(cb, M.fwd_ms, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    vk_prof_end(cb, &p_ef, 1);
    M.fwd_expanded = 1;
    M.fwd_dirty = 1;
    ex->recorded += 10;
    ex->dirty = VK_EXEC_DIRTY_ALL;
    vk_exec_draw_new_cb(ex);
}

static void resolve_fwd_now(VkExec *ex) {
    if (!M.fwd_dirty || !M.ok || !M.fwd_ms || !M.scene_1x.img) return;
    M.fwd_dirty = 0;
    M.fwd_expanded = 0;

    VkImageView dst_v = vk_exec_target_view(M.scene_1x.img, VK_FORMAT_B10G11R11_UFLOAT_PACK32, VK_IMAGE_VIEW_TYPE_2D,
                                            VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    if (!dst_v) return;
    VkCommandBuffer cb = ex->cb;
    VkProfSpan p_fr = vk_prof_begin(cb, PROF_MSAA_FWD_RES);
    const VkPipelineStageFlags2 CA = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    img_bar(cb, M.fwd_ms, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
            CA, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

    VkRenderingAttachmentInfo ca = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
                                    .imageView = dst_v, .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
                                    .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
    VkRenderingInfo ri = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
                          .renderArea = {{0, 0}, {M.w, M.h}}, .layerCount = 1,
                          .colorAttachmentCount = 1, .pColorAttachments = &ca};
    vkCmdBeginRendering(cb, &ri);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, M.p_scene_res);
    VkViewport vp = {0.0f, 0.0f, (float)M.w, (float)M.h, 0.0f, 1.0f};
    VkRect2D sc = {{0, 0}, {M.w, M.h}};
    vkCmdSetViewportWithCount(cb, 1, &vp);
    vkCmdSetScissorWithCount(cb, 1, &sc);
    VkDescriptorImageInfo ii = {M.near_samp, M.fwd_view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet w = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1,
                              .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii};
    rec_push(M.push, cb, VK_PIPELINE_BIND_POINT_GRAPHICS, M.l_1tex, 0, 1, &w);
    int32_t pc[4] = {M.samples, 0, 0, 0};
    vkCmdPushConstants(cb, M.l_1tex, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, pc);
    vkCmdDraw(cb, 3, 1, 0, 0);
    vkCmdEndRendering(cb);

    img_bar(cb, M.scene_1x.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
            CA, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    vk_prof_end(cb, &p_fr, 1);
    ex->recorded += 11;
    ex->dirty = VK_EXEC_DIRTY_ALL;
    vk_exec_draw_new_cb(ex);
}

void vk_msaa_flush(VkExec *ex) {
    if (!ex || ex->chunked || ex->in_pass) return;
    if (M.gbuf_dirty) resolve_gbuf_now(ex);
    if (M.fwd_dirty) resolve_fwd_now(ex);
}

void vk_msaa_frame_end(void) {
    M.gbuf_started = 0;
    M.r32_needs_expand = 0;
    M.gbuf_1x[4] = (VkExecTarget){0};
    M.edge_valid = 0;
    M.lit_edge_done = 0;
    M.fwd_expanded = 0;
    M.fwd_dirty = 0;
}

int vk_msaa_will_attach(const VkExec *ex) {
    if (!ex || ex->chunked) return 0;
    MsaaSnap s = read_snap();
    if (s.samples <= 1) return 0;
    int k = classify_pass(ex);
    return k == MSAA_GBUF6 || k == MSAA_GBUF8 || k == MSAA_DECAL || k == MSAA_FWD;
}

void vk_msaa_pre_pass(VkExec *ex) {
    if (!ex || ex->chunked || ex->in_pass) return;
    MsaaSnap s = read_snap();
    int k = s.samples > 1 ? classify_pass(ex) : MSAA_NONE;
    if (k == MSAA_LINDEPTH) {
        // pass 0044 reads already-resolved 1x D32F and writes 1x R32F linear depth; keep MSAA G-buffer intact!
        M.r32_1x = ex->color[0];
        M.r32_needs_expand = 1;
        if (M.fwd_dirty) resolve_fwd_now(ex);
        return;
    }
    // Decals sample 1x normal/albedo/material while drawing into MSAA companions, so flush dirty G-buffer first.
    if (M.gbuf_dirty && k != MSAA_GBUF6 && k != MSAA_GBUF8) resolve_gbuf_now(ex);
    if (M.fwd_dirty && k != MSAA_FWD) resolve_fwd_now(ex);
}

int vk_msaa_attach(VkExec *ex, VkRenderingAttachmentInfo ca[8], VkRenderingAttachmentInfo *da) {
    if (!ex || ex->chunked) return 0;
    MsaaSnap s = read_snap();
    int k = s.samples > 1 ? classify_pass(ex) : MSAA_NONE;
    if (k == MSAA_LINDEPTH) {
        M.r32_1x = ex->color[0];
        M.r32_needs_expand = 1;
        if (M.fwd_dirty) resolve_fwd_now(ex);
        k = MSAA_NONE;
    } else {
        if (M.gbuf_dirty && k != MSAA_GBUF6 && k != MSAA_GBUF8) resolve_gbuf_now(ex);
        if (M.fwd_dirty && k != MSAA_FWD) resolve_fwd_now(ex);
    }

    if (k == MSAA_NONE) {
        if (ex->pass_samples != 1 || ex->pipe.samples != 1 || ex->pipe.sample_shading != 0) {
            ex->pass_samples = 1;
            ex->pipe.samples = 1;
            ex->pipe.sample_shading = 0;
            ex->pipe_gen++;
        }
        return 0;
    }

    VkCtx *c = vk_ctx();
    if (!c) return 0;
    if (!M.tried) {
        plat_mutex_lock(&M.lock);
        if (!M.tried) init_pipes(c);
        plat_mutex_unlock(&M.lock);
    }
    if (!M.ok || !ensure_imgs(c, ex->pass_w, ex->pass_h, s.samples)) return 0;
    init_img_layouts(ex->cb);

    if (M.logged_samples != s.samples || M.logged_ss != s.sample_shading) {
        M.logged_samples = s.samples;
        M.logged_ss = s.sample_shading;
        rt_log("vk_msaa: Hardware %dx MSAA active (%ux%u, shading=%s, depth_resolve=%s)",
               s.samples, ex->pass_w, ex->pass_h, s.sample_shading ? "supersample" : "standard",
               c->has_depth_resolve_min ? "MIN_BIT" : "SAMPLE_ZERO_BIT");
    }

    VkResolveModeFlagBits d_res_mode = c->has_depth_resolve_min ? VK_RESOLVE_MODE_MIN_BIT : VK_RESOLVE_MODE_SAMPLE_ZERO_BIT;

    if (k == MSAA_GBUF6 || k == MSAA_GBUF8) {
        int new_frame = !M.gbuf_started || (M.dclear_valid && M.dclear_img == ex->depth.image);
        if (new_frame) {
            M.gbuf_1x[4] = (VkExecTarget){0};
            M.r32_needs_expand = 0;
        }
        int expanded_r32 = 0;
        if (k == MSAA_GBUF8 && M.r32_needs_expand) {
            expand_r32_now(ex, &ex->color[7]);
            M.r32_needs_expand = 0;
            expanded_r32 = 1;
            VkClearColorValue dummy_cv;
            take_color_clear(ex->color[7].image, &dummy_cv); // pass 0044 already overwrote R32F
        }
        M.gbuf_started = 1;
        M.gbuf_dirty = 1;
        M.edge_valid = 0;
        M.lit_edge_done = 0;
        M.fwd_expanded = 0;
        M.fwd_dirty = 0;
        M.d32_1x = ex->depth;

        int n_gbuf = (k == MSAA_GBUF8) ? 5 : 4;
        for (int i = 0; i < n_gbuf; i++) {
            int slot = GBUF_SLOTS[i];
            M.gbuf_1x[i] = ex->color[slot];
            ca[slot].imageView = M.gbuf_view[i];
            ca[slot].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
            VkClearColorValue cv;
            if (i == 4 && expanded_r32) {
                ca[slot].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            } else if (take_color_clear(ex->color[slot].image, &cv)) {
                ca[slot].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
                ca[slot].clearValue.color = cv;
            } else if (new_frame) {
                ca[slot].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
                memset(&ca[slot].clearValue.color, 0, sizeof ca[slot].clearValue.color);
            } else {
                ca[slot].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            }
            ca[slot].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        }
        // Hardware D32F depth resolves straight into TotK's 1x D32F on pass end (standard-Z MIN = closest foreground)
        VkImageView d1x_view = da->imageView;
        da->imageView = M.d32_view;
        da->imageLayout = VK_IMAGE_LAYOUT_GENERAL;
        if (M.dclear_valid && M.dclear_img == ex->depth.image) {
            da->loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            da->clearValue.depthStencil = M.dclear_val;
            M.dclear_valid = 0;
        } else if (new_frame) {
            da->loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            da->clearValue.depthStencil = (VkClearDepthStencilValue){1.0f, 0};
        } else {
            da->loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        }
        da->storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        da->resolveMode = d_res_mode;
        da->resolveImageView = d1x_view;
        da->resolveImageLayout = VK_IMAGE_LAYOUT_GENERAL;
    } else if (k == MSAA_DECAL) {
        // Deferred decals (pass 0054): write albedo (slot 0 -> gbuf_ms[1]) and material (slot 1 -> gbuf_ms[2])
        // with N-sample depth testing against M.d32_ms, while sampling resolved 1x G-buffer/D32F cleanly.
        M.gbuf_dirty = 1;
        ca[0].imageView = M.gbuf_view[1];
        ca[0].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
        ca[0].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        ca[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        ca[1].imageView = M.gbuf_view[2];
        ca[1].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
        ca[1].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        ca[1].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        da->imageView = M.d32_view;
        da->imageLayout = VK_IMAGE_LAYOUT_GENERAL;
        da->loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        da->storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        da->resolveMode = VK_RESOLVE_MODE_NONE;
        da->resolveImageView = VK_NULL_HANDLE;
    } else {
        // Layer B: Forward 3D pass on S.scene + D32F (retaining N-sample D32F_ms from G-buffer!)
        if (!M.fwd_expanded) expand_fwd_now(ex, &ex->color[0]);
        M.fwd_dirty = 1;
        ca[0].imageView = M.fwd_view;
        ca[0].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
        ca[0].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        ca[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;

        VkImageView d1x_view = da->imageView;
        da->imageView = M.d32_view;
        da->imageLayout = VK_IMAGE_LAYOUT_GENERAL;
        da->loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        da->storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        // Skip hardware resolve onto 1x D32F during forward passes if 1x D32F may be sampled (soft particles/water)
        if (!ex->depth.img || !ex->depth.img->fb_learned) {
            da->resolveMode = d_res_mode;
            da->resolveImageView = d1x_view;
            da->resolveImageLayout = VK_IMAGE_LAYOUT_GENERAL;
        }
    }

    if (ex->pass_samples != (uint32_t)s.samples || ex->pipe.samples != (uint8_t)s.samples ||
        ex->pipe.sample_shading != (uint8_t)s.sample_shading) {
        ex->pass_samples = (uint32_t)s.samples;
        ex->pipe.samples = (uint8_t)s.samples;
        ex->pipe.sample_shading = (uint8_t)s.sample_shading;
        ex->pipe_gen++;
    }
    return 1;
}

void vk_msaa_lit_edge_exec(VkExec *ex, const VkExecJob *j) {
    if (!ex || !j || !j->scene.img || !j->depth.img) return;
    MsaaSnap s = read_snap();
    if (s.samples <= 1 || !M.ok || !M.edge_valid || !M.lit_copy) return;
    if (j->scene.width != M.w || j->scene.height != M.h) return;

    VkImageView scene_v = vk_exec_target_view(j->scene.img, j->scene.format, VK_IMAGE_VIEW_TYPE_2D,
                                              VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    VkImageView depth_v = vk_exec_target_view(j->depth.img, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D,
                                              VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    if (!scene_v || !depth_v) return;

    VkCommandBuffer cb = ex->cb;
    VkProfSpan p_le = vk_prof_begin(cb, PROF_MSAA_LIT_EDGE);
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    const VkPipelineStageFlags2 TF = VK_PIPELINE_STAGE_2_TRANSFER_BIT;

    // 1. Copy current 1x lit scene into M.lit_copy so 3x3 silhouette neighbor reads have zero write hazards
    img_bar(cb, j->scene.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, TF, VK_ACCESS_2_TRANSFER_READ_BIT);
    img_bar(cb, M.lit_copy, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0, TF, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkImageCopy ic = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                      .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                      .extent = {M.w, M.h, 1}};
    vkCmdCopyImage(cb, j->scene.image, VK_IMAGE_LAYOUT_GENERAL, M.lit_copy, VK_IMAGE_LAYOUT_GENERAL, 1, &ic);
    img_bar(cb, M.lit_copy, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
            TF, VK_ACCESS_2_TRANSFER_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

    // 2. Dispatch Layer C exact subpixel hardware coverage blend on silhouette pixels
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, M.p_edge);
    VkDescriptorImageInfo ii[4] = {
        {M.near_samp, M.lit_view, VK_IMAGE_LAYOUT_GENERAL},
        {M.near_samp, depth_v, VK_IMAGE_LAYOUT_GENERAL},
        {M.near_samp, M.edge_view, VK_IMAGE_LAYOUT_GENERAL},
        {VK_NULL_HANDLE, scene_v, VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet w[4] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii[0]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii[1]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 2, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii[2]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 3, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &ii[3]}};
    rec_push(M.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, M.l_edge, 0, 4, w);
    int32_t pc[4] = {(int32_t)M.w, (int32_t)M.h, s.debug, 0};
    vkCmdPushConstants(cb, M.l_edge, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
    vkCmdDispatch(cb, (M.w + 7u) / 8u, (M.h + 7u) / 8u, 1);

    img_bar(cb, j->scene.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
            CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    vk_prof_end(cb, &p_le, 1);

    M.scene_1x = j->scene;
    M.lit_edge_done = 1;
    ex->recorded += 10;
}

void vk_msaa_release(void) {
    VkCtx *c = vk_ctx();
    if (!c || !M.tried) return;
    free_imgs(c);
    if (M.p_expand) vkDestroyPipeline(c->device, M.p_expand, NULL);
    if (M.p_expand_r32) vkDestroyPipeline(c->device, M.p_expand_r32, NULL);
    if (M.p_gbuf_res) vkDestroyPipeline(c->device, M.p_gbuf_res, NULL);
    if (M.p_gbuf_res_nolin) vkDestroyPipeline(c->device, M.p_gbuf_res_nolin, NULL);
    if (M.p_scene_res) vkDestroyPipeline(c->device, M.p_scene_res, NULL);
    if (M.p_edge) vkDestroyPipeline(c->device, M.p_edge, NULL);
    if (M.l_gbuf) vkDestroyPipelineLayout(c->device, M.l_gbuf, NULL);
    if (M.l_1tex) vkDestroyPipelineLayout(c->device, M.l_1tex, NULL);
    if (M.l_edge) vkDestroyPipelineLayout(c->device, M.l_edge, NULL);
    if (M.dsl_gbuf) vkDestroyDescriptorSetLayout(c->device, M.dsl_gbuf, NULL);
    if (M.dsl_1tex) vkDestroyDescriptorSetLayout(c->device, M.dsl_1tex, NULL);
    if (M.dsl_edge) vkDestroyDescriptorSetLayout(c->device, M.dsl_edge, NULL);
    if (M.near_samp) vkDestroySampler(c->device, M.near_samp, NULL);
    memset(&M, 0, sizeof M);
    M.lock = (PlatMutex)PLAT_MUTEX_INIT;
}
