// Pre-HUD SMAA 1x Morphological Anti-Aliasing (Milestone 4A).
// 3-pass compute pipeline running strictly on 16F scene alias A after Stage 2 colour grading and BEFORE HUD:
//   Pass 1 (smaa_edge.comp):   perceptual edge detection with local contrast adaptation -> RG8
//   Pass 2 (smaa_weight.comp): the line behind each run or staircase, the area it cuts off -> RGBA8
//   Pass 3 (smaa_blend.comp):  subpixel bilinear neighborhood blend in linear light -> A (alpha = 1.0)
#include "vk_smaa.h"

#include <string.h>

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "smaa_blend_spv.h"
#include "smaa_edge_spv.h"
#include "smaa_weight_spv.h"
#include "vk_exec.h"
#include "vk_prof.h"

static struct {
    unsigned seen;
    int quality;   // 0=off, 1=low, 2=medium, 3=high, 4=ultra
    PlatMutex lock;
} P = {.seen = ~0u, .lock = PLAT_MUTEX_INIT};

static int smaa_quality(void) {
    unsigned v = cfg_version();
    if (__atomic_load_n(&P.seen, __ATOMIC_ACQUIRE) != v) {
        plat_mutex_lock(&P.lock);
        if (P.seen != v) {
            const char *q = cfg_value("TOTK_SMAA");
            int val = !strcmp(q, "ultra") ? 4 : !strcmp(q, "high") ? 3 :
                      !strcmp(q, "medium") ? 2 : !strcmp(q, "low") ? 1 : 0;
            __atomic_store_n(&P.quality, val, __ATOMIC_RELEASE);
            __atomic_store_n(&P.seen, v, __ATOMIC_RELEASE);
        }
        plat_mutex_unlock(&P.lock);
    }
    return __atomic_load_n(&P.quality, __ATOMIC_ACQUIRE);
}

int vk_smaa_wanted(void) { return smaa_quality() > 0; }

#define SMAA_CACHE 4

typedef struct {
    VkImage edge_img, weight_img;
    VmaAllocation edge_alloc, weight_alloc;
    VkImageView edge_view, weight_view;
    uint32_t w, h;
    uint64_t last_use;
} SmaaSlot;

static struct {
    PlatMutex lock;
    int tried, ok, logged;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl2, dsl3;
    VkPipelineLayout edge_layout, weight_layout, blend_layout;
    VkPipeline edge_pipe, weight_pipe, blend_pipe;
    VkSampler lin_samp, near_samp;
    SmaaSlot slots[SMAA_CACHE];
    uint64_t tick;
    VkImage edge_img, weight_img;
    VkImageView edge_view, weight_view;
    uint32_t w, h;
} M = {.lock = PLAT_MUTEX_INIT};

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
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &di);
}

static int make_pipe(VkCtx *c, VkPipelineLayout layout, const uint32_t *code, size_t bytes, VkPipeline *out) {
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = bytes, .pCode = code};
    VkShaderModule m = VK_NULL_HANDLE;
    if (vkCreateShaderModule(c->device, &mi, NULL, &m) != VK_SUCCESS) return 0;
    VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                      .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
                                      .layout = layout};
    VkResult r = vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, NULL, out);
    vkDestroyShaderModule(c->device, m, NULL);
    return r == VK_SUCCESS;
}

static int init_smaa(VkCtx *c) {
    M.tried = 1;
    M.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    VkDescriptorSetLayoutBinding b2[2] = {
        {.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
    };
    VkDescriptorSetLayoutBinding b3[3] = {
        {.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 2, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
    };
    VkDescriptorSetLayoutCreateInfo d2 = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                          .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                          .bindingCount = 2, .pBindings = b2};
    VkDescriptorSetLayoutCreateInfo d3 = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                          .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                          .bindingCount = 3, .pBindings = b3};
    VkPushConstantRange pr32 = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 32};
    VkPushConstantRange pr16 = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 16};
    VkPipelineLayoutCreateInfo l_e = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &M.dsl2,
                                      .pushConstantRangeCount = 1, .pPushConstantRanges = &pr32};
    VkPipelineLayoutCreateInfo l_w = l_e;
    VkPipelineLayoutCreateInfo l_b = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &M.dsl3,
                                      .pushConstantRangeCount = 1, .pPushConstantRanges = &pr16};
    VkSamplerCreateInfo ls = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
                              .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR,
                              .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 0};
    VkSamplerCreateInfo ns = ls;
    ns.magFilter = VK_FILTER_NEAREST;
    ns.minFilter = VK_FILTER_NEAREST;
    if (!M.push || vkCreateDescriptorSetLayout(c->device, &d2, NULL, &M.dsl2) != VK_SUCCESS ||
        vkCreateDescriptorSetLayout(c->device, &d3, NULL, &M.dsl3) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &l_e, NULL, &M.edge_layout) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &l_w, NULL, &M.weight_layout) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &l_b, NULL, &M.blend_layout) != VK_SUCCESS ||
        vkCreateSampler(c->device, &ls, NULL, &M.lin_samp) != VK_SUCCESS ||
        vkCreateSampler(c->device, &ns, NULL, &M.near_samp) != VK_SUCCESS ||
        !make_pipe(c, M.edge_layout, smaa_edge_spv, sizeof smaa_edge_spv, &M.edge_pipe) ||
        !make_pipe(c, M.weight_layout, smaa_weight_spv, sizeof smaa_weight_spv, &M.weight_pipe) ||
        !make_pipe(c, M.blend_layout, smaa_blend_spv, sizeof smaa_blend_spv, &M.blend_pipe)) {
        rt_log("vk_smaa: init failed");
        return 0;
    }
    return M.ok = 1;
}

static void destroy_smaa_slot(VkCtx *c, SmaaSlot *s) {
    if (s->edge_view) vkDestroyImageView(c->device, s->edge_view, NULL);
    if (s->weight_view) vkDestroyImageView(c->device, s->weight_view, NULL);
    if (s->edge_img) vmaDestroyImage(c->vma, s->edge_img, s->edge_alloc);
    if (s->weight_img) vmaDestroyImage(c->vma, s->weight_img, s->weight_alloc);
    memset(s, 0, sizeof *s);
}

static void defer_smaa_slot(SmaaSlot *s) {
    vk_defer_view(s->edge_view);
    vk_defer_view(s->weight_view);
    vk_defer_image(s->edge_img, s->edge_alloc);
    vk_defer_image(s->weight_img, s->weight_alloc);
    memset(s, 0, sizeof *s);
}

static void free_imgs(VkCtx *c) {
    for (int i = 0; i < SMAA_CACHE; i++) destroy_smaa_slot(c, &M.slots[i]);
    M.edge_view = M.weight_view = VK_NULL_HANDLE;
    M.edge_img = M.weight_img = VK_NULL_HANDLE;
    M.w = M.h = 0;
}

static int ensure_imgs(VkCtx *c, uint32_t w, uint32_t h) {
    for (int i = 0; i < SMAA_CACHE; i++) {
        if (M.slots[i].edge_img && M.slots[i].w == w && M.slots[i].h == h) {
            M.slots[i].last_use = ++M.tick;
            M.edge_img = M.slots[i].edge_img;
            M.weight_img = M.slots[i].weight_img;
            M.edge_view = M.slots[i].edge_view;
            M.weight_view = M.slots[i].weight_view;
            M.w = w;
            M.h = h;
            return 1;
        }
    }
    int pick = -1;
    for (int i = 0; i < SMAA_CACHE; i++) {
        if (!M.slots[i].edge_img) { pick = i; break; }
        if (pick < 0 || M.slots[i].last_use < M.slots[pick].last_use) pick = i;
    }
    SmaaSlot ns = {0};
    VkImageCreateInfo ei = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                            .format = VK_FORMAT_R8G8_UNORM, .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1,
                            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT};
    VkImageCreateInfo wi = ei;
    wi.format = VK_FORMAT_R8G8B8A8_UNORM;
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ei, &ai, &ns.edge_img, &ns.edge_alloc, NULL) != VK_SUCCESS ||
        vmaCreateImage(c->vma, &wi, &ai, &ns.weight_img, &ns.weight_alloc, NULL) != VK_SUCCESS) {
        destroy_smaa_slot(c, &ns);
        return 0;
    }
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = ns.edge_img,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R8G8_UNORM,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(c->device, &vi, NULL, &ns.edge_view) != VK_SUCCESS) { destroy_smaa_slot(c, &ns); return 0; }
    vi.image = ns.weight_img;
    vi.format = VK_FORMAT_R8G8B8A8_UNORM;
    if (vkCreateImageView(c->device, &vi, NULL, &ns.weight_view) != VK_SUCCESS) { destroy_smaa_slot(c, &ns); return 0; }
    VkCommandBuffer cb = vk_upload_begin();
    img_barrier(cb, ns.edge_img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0);
    img_barrier(cb, ns.weight_img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0);
    vk_upload_end();
    if (M.slots[pick].edge_img) defer_smaa_slot(&M.slots[pick]);
    ns.w = w;
    ns.h = h;
    ns.last_use = ++M.tick;
    M.slots[pick] = ns;
    M.edge_img = ns.edge_img;
    M.weight_img = ns.weight_img;
    M.edge_view = ns.edge_view;
    M.weight_view = ns.weight_view;
    M.w = w;
    M.h = h;
    return 1;
}

void vk_smaa_exec(VkExec *ex, VkImage scene_img, VkImageView scene_view,
                  VkImage scratch_img, VkImageView scratch_view, uint32_t w, uint32_t h) {
    int q = smaa_quality();
    if (!ex || q <= 0 || !scene_img || !scene_view || !scratch_img || !scratch_view) return;
    VkCtx *c = vk_ctx();
    plat_mutex_lock(&M.lock);
    if (!M.tried) init_smaa(c);
    if (!M.ok || !ensure_imgs(c, w, h)) {
        plat_mutex_unlock(&M.lock);
        return;
    }

    VkCommandBuffer cb = ex->cb;
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                XF = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    uint32_t gx = (w + 7) / 8, gy = (h + 7) / 8;

    // 0. Copy A -> C (scratch) so Pass 1 & Pass 3 read C cleanly while Pass 3 writes back to A
    img_barrier(cb, scene_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, XF, VK_ACCESS_2_TRANSFER_READ_BIT);
    img_barrier(cb, scratch_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                ALL, 0, XF, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkImageCopy cp = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                      .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                      .extent = {w, h, 1}};
    vkCmdCopyImage(cb, scene_img, VK_IMAGE_LAYOUT_GENERAL, scratch_img, VK_IMAGE_LAYOUT_GENERAL, 1, &cp);
    img_barrier(cb, scratch_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                XF, VK_ACCESS_2_TRANSFER_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    img_barrier(cb, M.edge_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                ALL, 0, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

    // Quality preset parameters (Low / Medium / High / Ultra)
    static const float q_thresh[5] = {0, 0.14f, 0.09f, 0.065f, 0.045f};
    static const float q_steps[5]  = {0, 4.0f,  8.0f,  16.0f,  32.0f};
    static const float q_diag[5]   = {0, 0.0f,  0.0f,  16.0f,  32.0f};   // edges each way: two to a pixel of slope

    // 1. Pass 1: Edge detection (C -> edge_img)
    VkProfSpan p_e = vk_prof_begin(cb, PROF_SMAA_EDGE);
    float pc_e[8] = {(float)w, (float)h, 1.0f / (float)w, 1.0f / (float)h, q_thresh[q], 2.0f, 0.0f, 0.0f};
    VkDescriptorImageInfo e0 = {M.near_samp, scratch_view, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo e1 = {VK_NULL_HANDLE, M.edge_view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet we[2] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &e0},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &e1},
    };
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, M.edge_pipe);
    rec_push(M.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, M.edge_layout, 0, 2, we);
    vkCmdPushConstants(cb, M.edge_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc_e, pc_e);
    vkCmdDispatch(cb, gx, gy, 1);
    vk_prof_end(cb, &p_e, 1);

    // 2. Pass 2: Blending weights (edge_img -> weight_img)
    img_barrier(cb, M.edge_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    img_barrier(cb, M.weight_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                ALL, 0, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    VkProfSpan p_w = vk_prof_begin(cb, PROF_SMAA_WEIGHT);
    float pc_w[8] = {(float)w, (float)h, 1.0f / (float)w, 1.0f / (float)h, q_steps[q], q_diag[q], 0.25f, 0.0f};
    VkDescriptorImageInfo w0 = {M.near_samp, M.edge_view, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo w1 = {VK_NULL_HANDLE, M.weight_view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet ww[2] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &w0},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &w1},
    };
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, M.weight_pipe);
    rec_push(M.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, M.weight_layout, 0, 2, ww);
    vkCmdPushConstants(cb, M.weight_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc_w, pc_w);
    vkCmdDispatch(cb, gx, gy, 1);
    vk_prof_end(cb, &p_w, 1);

    // 3. Pass 3: Neighborhood blend (C + weight_img -> A)
    img_barrier(cb, M.weight_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    img_barrier(cb, scene_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                XF, VK_ACCESS_2_TRANSFER_READ_BIT, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    VkProfSpan p_b = vk_prof_begin(cb, PROF_SMAA_BLEND);
    float pc_b[4] = {(float)w, (float)h, 1.0f / (float)w, 1.0f / (float)h};
    VkDescriptorImageInfo b0 = {M.lin_samp, scratch_view, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo b1 = {M.near_samp, M.weight_view, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo b2 = {VK_NULL_HANDLE, scene_view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet wb[3] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &b0},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &b1},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &b2},
    };
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, M.blend_pipe);
    rec_push(M.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, M.blend_layout, 0, 3, wb);
    vkCmdPushConstants(cb, M.blend_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc_b, pc_b);
    vkCmdDispatch(cb, gx, gy, 1);
    vk_prof_end(cb, &p_b, 1);

    img_barrier(cb, scene_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, ALL,
                VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    ex->recorded += 16;
    if (!M.logged) {
        M.logged = 1;
        static const char *const qn[5] = {"off", "low", "medium", "high", "ultra"};
        rt_log("vk_smaa: pre-HUD SMAA 1x active (%ux%u, preset=%s)", w, h, qn[q]);
    }
    plat_mutex_unlock(&M.lock);
}

void vk_smaa_release(void) {
    VkCtx *c = vk_ctx();
    if (!c || !M.tried) return;
    plat_mutex_lock(&M.lock);
    free_imgs(c);
    if (M.edge_pipe) vkDestroyPipeline(c->device, M.edge_pipe, NULL), M.edge_pipe = VK_NULL_HANDLE;
    if (M.weight_pipe) vkDestroyPipeline(c->device, M.weight_pipe, NULL), M.weight_pipe = VK_NULL_HANDLE;
    if (M.blend_pipe) vkDestroyPipeline(c->device, M.blend_pipe, NULL), M.blend_pipe = VK_NULL_HANDLE;
    if (M.lin_samp) vkDestroySampler(c->device, M.lin_samp, NULL), M.lin_samp = VK_NULL_HANDLE;
    if (M.near_samp) vkDestroySampler(c->device, M.near_samp, NULL), M.near_samp = VK_NULL_HANDLE;
    if (M.edge_layout) vkDestroyPipelineLayout(c->device, M.edge_layout, NULL), M.edge_layout = VK_NULL_HANDLE;
    if (M.weight_layout) vkDestroyPipelineLayout(c->device, M.weight_layout, NULL), M.weight_layout = VK_NULL_HANDLE;
    if (M.blend_layout) vkDestroyPipelineLayout(c->device, M.blend_layout, NULL), M.blend_layout = VK_NULL_HANDLE;
    if (M.dsl2) vkDestroyDescriptorSetLayout(c->device, M.dsl2, NULL), M.dsl2 = VK_NULL_HANDLE;
    if (M.dsl3) vkDestroyDescriptorSetLayout(c->device, M.dsl3, NULL), M.dsl3 = VK_NULL_HANDLE;
    M.tried = M.ok = M.logged = 0;
    plat_mutex_unlock(&M.lock);
}
