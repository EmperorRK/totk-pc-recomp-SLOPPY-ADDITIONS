// Tier 1 Screen-Space Ray Tracing: Pre-HUD HDR Hi-Z SSR + SSGI + Edge-Aware A-Trous Denoiser (Milestone 5).
// Runs in VK_JOB_SCENE_FX right after XeGTAO and before Photo-Mode Bokeh DoF, in full linear HDR space.
#include "vk_ssrt.h"

#include <math.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "ssrt_apply_spv.h"
#include "ssrt_denoise_spv.h"
#include "ssrt_ssgi_spv.h"
#include "ssrt_ssr_spv.h"
#include "vk_exec.h"
#include "vk_scene.h"

typedef struct {
    int ssr_q;         // 0=off, 1=low, 2=medium, 3=high
    float ssr_str;     // 0..1.0
    int ssgi_q;        // 0=off, 1=low, 2=medium, 3=high
    float ssgi_bounce; // 0..2.0
    int debug;         // 0=composite, 1=SSR, 2=SSGI, 3=both
} SsrtSnap;

static struct {
    unsigned seen;
    int cur;
    SsrtSnap snap[2];
    PlatMutex lock;
} P = {.seen = ~0u, .lock = PLAT_MUTEX_INIT};

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

static int parse_q(const char *q) {
    if (!strcmp(q, "high")) return 3;
    if (!strcmp(q, "medium")) return 2;
    if (!strcmp(q, "low")) return 1;
    return 0;
}

static SsrtSnap read_snap(void) {
    unsigned v = cfg_version();
    if (__atomic_load_n(&P.seen, __ATOMIC_ACQUIRE) != v) {
        plat_mutex_lock(&P.lock);
        if (P.seen != v) {
            SsrtSnap *s = &P.snap[!P.cur];
            s->ssr_q = parse_q(cfg_value("TOTK_SSR_QUALITY"));
            s->ssr_str = clampf((float)cfg_double("TOTK_SSR_STRENGTH"), 0.0f, 100.0f) / 100.0f;
            s->ssgi_q = parse_q(cfg_value("TOTK_SSGI_QUALITY"));
            s->ssgi_bounce = clampf((float)cfg_double("TOTK_SSGI_BOUNCE"), 0.0f, 200.0f) / 100.0f;
            int dbg = (int)cfg_double("TOTK_SSRT_DEBUG");
            s->debug = dbg < 0 ? 0 : dbg > 3 ? 3 : dbg;
            __atomic_store_n(&P.cur, !P.cur, __ATOMIC_RELEASE);
            __atomic_store_n(&P.seen, v, __ATOMIC_RELEASE);
        }
        plat_mutex_unlock(&P.lock);
    }
    return P.snap[__atomic_load_n(&P.cur, __ATOMIC_ACQUIRE)];
}

int vk_ssrt_wanted(void) {
    SsrtSnap s = read_snap();
    return (s.ssr_q > 0 && (s.ssr_str > 0.0f || s.debug)) ||
           (s.ssgi_q > 0 && (s.ssgi_bounce > 0.0f || s.debug));
}

static struct {
    PlatMutex lock;
    int tried, ok, logged;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl_trace, dsl_den, dsl_apply;
    VkPipelineLayout l_trace, l_den, l_apply;
    VkPipeline p_ssr, p_ssgi, p_den, p_apply;
    VkSampler lin_samp, near_samp;

    // Persistent images: full-res HDR scene copy (B10G11R11) + half-res SSR/SSGI/ping-pong (RGBA16F)
    VkImage sc_copy, ssr_a, ssr_b, gi_a, gi_b;
    VmaAllocation sc_alloc, ssr_a_alloc, ssr_b_alloc, gi_a_alloc, gi_b_alloc;
    VkImageView sc_view, ssr_a_view, ssr_b_view, gi_a_view, gi_b_view;
    uint32_t fw, fh, hw, hh;
    uint32_t frame;
} R = {.lock = PLAT_MUTEX_INIT};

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

static int init_ssrt(VkCtx *c) {
    R.tried = 1;
    R.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    VkDescriptorSetLayoutBinding bt[4] = {
        {.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 2, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 3, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
    };
    VkDescriptorSetLayoutBinding bd[3] = {
        {.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 2, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
    };
    VkDescriptorSetLayoutBinding ba[5] = {
        {.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 2, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 3, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 4, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
    };
    VkDescriptorSetLayoutCreateInfo dt = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR, .bindingCount = 4, .pBindings = bt};
    VkDescriptorSetLayoutCreateInfo dd = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR, .bindingCount = 3, .pBindings = bd};
    VkDescriptorSetLayoutCreateInfo da = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR, .bindingCount = 5, .pBindings = ba};

    VkPushConstantRange pr48 = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 48};
    VkPushConstantRange pr32 = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 32};
    VkPipelineLayoutCreateInfo lt = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &R.dsl_trace, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr48};
    VkPipelineLayoutCreateInfo ld = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &R.dsl_den, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr32};
    VkPipelineLayoutCreateInfo la = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &R.dsl_apply, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr32};

    VkSamplerCreateInfo ns = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_NEAREST,
                              .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 8.0f};
    VkSamplerCreateInfo ls = ns;
    ls.magFilter = VK_FILTER_LINEAR;
    ls.minFilter = VK_FILTER_LINEAR;
    ls.maxLod = 0.0f;

    if (!R.push || vkCreateDescriptorSetLayout(c->device, &dt, NULL, &R.dsl_trace) != VK_SUCCESS ||
        vkCreateDescriptorSetLayout(c->device, &dd, NULL, &R.dsl_den) != VK_SUCCESS ||
        vkCreateDescriptorSetLayout(c->device, &da, NULL, &R.dsl_apply) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &lt, NULL, &R.l_trace) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &ld, NULL, &R.l_den) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &la, NULL, &R.l_apply) != VK_SUCCESS ||
        vkCreateSampler(c->device, &ns, NULL, &R.near_samp) != VK_SUCCESS ||
        vkCreateSampler(c->device, &ls, NULL, &R.lin_samp) != VK_SUCCESS ||
        !make_pipe(c, R.l_trace, ssrt_ssr_spv, sizeof ssrt_ssr_spv, &R.p_ssr) ||
        !make_pipe(c, R.l_trace, ssrt_ssgi_spv, sizeof ssrt_ssgi_spv, &R.p_ssgi) ||
        !make_pipe(c, R.l_den, ssrt_denoise_spv, sizeof ssrt_denoise_spv, &R.p_den) ||
        !make_pipe(c, R.l_apply, ssrt_apply_spv, sizeof ssrt_apply_spv, &R.p_apply)) {
        rt_log("vk_ssrt: init failed");
        return 0;
    }
    return R.ok = 1;
}

static void free_imgs(VkCtx *c) {
    VkImageView *vs[5] = {&R.sc_view, &R.ssr_a_view, &R.ssr_b_view, &R.gi_a_view, &R.gi_b_view};
    VkImage *is[5] = {&R.sc_copy, &R.ssr_a, &R.ssr_b, &R.gi_a, &R.gi_b};
    VmaAllocation *as[5] = {&R.sc_alloc, &R.ssr_a_alloc, &R.ssr_b_alloc, &R.gi_a_alloc, &R.gi_b_alloc};
    for (int i = 0; i < 5; i++) {
        if (*vs[i]) vkDestroyImageView(c->device, *vs[i], NULL), *vs[i] = VK_NULL_HANDLE;
        if (*is[i]) vmaDestroyImage(c->vma, *is[i], *as[i]), *is[i] = VK_NULL_HANDLE;
    }
    R.fw = R.fh = R.hw = R.hh = 0;
}

static int make_img2d(VkCtx *c, uint32_t w, uint32_t h, VkFormat fmt, VkImageUsageFlags usage,
                      VkImage *img, VmaAllocation *alloc, VkImageView *view) {
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                            .format = fmt, .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1,
                            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = usage};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ii, &ai, img, alloc, NULL) != VK_SUCCESS) return 0;
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = *img,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = fmt,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    return vkCreateImageView(c->device, &vi, NULL, view) == VK_SUCCESS;
}

static int ensure_imgs(VkCtx *c, uint32_t fw, uint32_t fh) {
    if (R.sc_copy && R.fw == fw && R.fh == fh) return 1;
    vk_queue_lock();
    vkDeviceWaitIdle(c->device);
    vk_queue_unlock();
    free_imgs(c);
    uint32_t hw = fw > 1 ? fw / 2 : 1, hh = fh > 1 ? fh / 2 : 1;
    VkImageUsageFlags u_half = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    if (!make_img2d(c, fw, fh, VK_FORMAT_B10G11R11_UFLOAT_PACK32, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                    &R.sc_copy, &R.sc_alloc, &R.sc_view) ||
        !make_img2d(c, hw, hh, VK_FORMAT_R16G16B16A16_SFLOAT, u_half, &R.ssr_a, &R.ssr_a_alloc, &R.ssr_a_view) ||
        !make_img2d(c, hw, hh, VK_FORMAT_R16G16B16A16_SFLOAT, u_half, &R.ssr_b, &R.ssr_b_alloc, &R.ssr_b_view) ||
        !make_img2d(c, hw, hh, VK_FORMAT_R16G16B16A16_SFLOAT, u_half, &R.gi_a, &R.gi_a_alloc, &R.gi_a_view) ||
        !make_img2d(c, hw, hh, VK_FORMAT_R16G16B16A16_SFLOAT, u_half, &R.gi_b, &R.gi_b_alloc, &R.gi_b_view)) {
        free_imgs(c);
        return 0;
    }
    VkCommandBuffer cb = vk_upload_begin();
    VkImage all[5] = {R.sc_copy, R.ssr_a, R.ssr_b, R.gi_a, R.gi_b};
    for (int i = 0; i < 5; i++)
        img_barrier(cb, all[i], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                    VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0);
    vk_upload_end();
    R.fw = fw, R.fh = fh, R.hw = hw, R.hh = hh;
    return 1;
}

static void run_atrous(VkCommandBuffer cb, VkImage src_img, VkImageView src_v,
                       VkImage dst_img, VkImageView dst_v, VkImageView depth_v,
                       float step_sz, float zfar, float is_ssr) {
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    img_barrier(cb, src_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    img_barrier(cb, dst_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                ALL, 0, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    float pc[8] = {(float)R.hw, (float)R.hh, (float)R.fw, (float)R.fh, step_sz, zfar, is_ssr > 0.5f ? 0.025f : 0.04f, is_ssr};
    VkDescriptorImageInfo d0 = {R.near_samp, src_v, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo d1 = {R.near_samp, depth_v, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo d2 = {VK_NULL_HANDLE, dst_v, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet w[3] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &d0},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &d1},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &d2},
    };
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.p_den);
    rec_push(R.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.l_den, 0, 3, w);
    vkCmdPushConstants(cb, R.l_den, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
    vkCmdDispatch(cb, (R.hw + 7) / 8, (R.hh + 7) / 8, 1);
}

void vk_ssrt_exec(VkExec *ex, const VkExecJob *j) {
    if (!ex || !j || !vk_ssrt_wanted()) return;
    if (!j->scene.img || !j->depth.img || !(j->scene.img->usage & VK_IMAGE_USAGE_STORAGE_BIT)) return;
    float px = j->pc[0], py = j->pc[1], zfar = j->pc[2];
    if (!(px > 0.0f) || !(py > 0.0f) || !(zfar > 1.0f)) return;

    VkCtx *c = vk_ctx();
    plat_mutex_lock(&R.lock);
    if (!R.tried) init_ssrt(c);
    if (!R.ok || !ensure_imgs(c, j->scene.width, j->scene.height)) {
        plat_mutex_unlock(&R.lock);
        return;
    }

    VkImageView depth_v = vk_exec_target_view(j->depth.img, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D,
                                              VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    VkImageView scene_v = vk_exec_target_view(j->scene.img, VK_FORMAT_B10G11R11_UFLOAT_PACK32, VK_IMAGE_VIEW_TYPE_2D,
                                              VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    VkImageView alb_v = j->albedo.img ? vk_exec_target_view(j->albedo.img, j->albedo.format, VK_IMAGE_VIEW_TYPE_2D,
                                                            VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0)
                                      : VK_NULL_HANDLE;
    VkImageView hiz_v = vk_scene_hiz_view(NULL, NULL, NULL);
    if (!depth_v || !scene_v) { plat_mutex_unlock(&R.lock); return; }

    SsrtSnap s = read_snap();
    int do_ssr = s.ssr_q > 0 && (s.ssr_str > 0.0f || s.debug == 1 || s.debug == 3);
    int do_gi  = s.ssgi_q > 0 && (s.ssgi_bounce > 0.0f || s.debug == 2 || s.debug == 3);
    if (!do_ssr && !do_gi) { plat_mutex_unlock(&R.lock); return; }

    VkCommandBuffer cb = ex->cb;
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                XF = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    uint32_t hgx = (R.hw + 7) / 8, hgy = (R.hh + 7) / 8;
    uint32_t fgx = (R.fw + 7) / 8, fgy = (R.fh + 7) / 8;

    // 1. Copy current lit HDR scene -> R.sc_copy so rays sample clean radiance
    img_barrier(cb, j->scene.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, XF, VK_ACCESS_2_TRANSFER_READ_BIT);
    img_barrier(cb, R.sc_copy, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                ALL, 0, XF, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkImageCopy cp = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                      .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                      .extent = {R.fw, R.fh, 1}};
    vkCmdCopyImage(cb, j->scene.image, VK_IMAGE_LAYOUT_GENERAL, R.sc_copy, VK_IMAGE_LAYOUT_GENERAL, 1, &cp);
    img_barrier(cb, R.sc_copy, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                XF, VK_ACCESS_2_TRANSFER_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

    uint32_t fr = R.frame++;

    // 2. Pass 1: Hi-Z SSR -> ssr_a, then 2x A-Trous denoise (ssr_a -> ssr_b -> ssr_a)
    if (do_ssr) {
        VkProfSpan p_ssr = vk_prof_begin(cb, PROF_SSRT_SSR);
        static const float ssr_steps[4] = {0, 24.0f, 40.0f, 64.0f};
        img_barrier(cb, R.ssr_a, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                    ALL, 0, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        float pc[12] = {px, py, zfar, s.ssr_str,
                        (float)R.hw, (float)R.hh, 1.0f / (float)R.hw, 1.0f / (float)R.hh,
                        ssr_steps[s.ssr_q], (float)R.fw, (float)R.fh, (float)(fr & 63)};
        VkDescriptorImageInfo d0 = {R.lin_samp, R.sc_view, VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo d1 = {R.near_samp, depth_v, VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo d2 = {R.near_samp, hiz_v ? hiz_v : depth_v, VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo d3 = {VK_NULL_HANDLE, R.ssr_a_view, VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet w[4] = {
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &d0},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &d1},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &d2},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 3, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &d3},
        };
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.p_ssr);
        rec_push(R.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.l_trace, 0, 4, w);
        vkCmdPushConstants(cb, R.l_trace, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
        vkCmdDispatch(cb, hgx, hgy, 1);
        vk_prof_end(cb, &p_ssr, 1);

        VkProfSpan p_sd = vk_prof_begin(cb, PROF_SSRT_DENOISE);
        run_atrous(cb, R.ssr_a, R.ssr_a_view, R.ssr_b, R.ssr_b_view, depth_v, 1.0f, zfar, 1.0f);
        run_atrous(cb, R.ssr_b, R.ssr_b_view, R.ssr_a, R.ssr_a_view, depth_v, 2.0f, zfar, 1.0f);
        vk_prof_end(cb, &p_sd, 2);
        img_barrier(cb, R.ssr_a, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                    CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }

    // 3. Pass 2: SSGI -> gi_a, then 3x A-Trous denoise (gi_a -> gi_b -> gi_a -> gi_b)
    VkImageView gi_final_v = R.gi_a_view;
    if (do_gi) {
        VkProfSpan p_gi = vk_prof_begin(cb, PROF_SSRT_SSGI);
        static const float gi_rays[4]  = {0, 2.0f, 4.0f, 6.0f};
        static const float gi_steps[4] = {0, 10.0f, 14.0f, 18.0f};
        img_barrier(cb, R.gi_a, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                    ALL, 0, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        float pc[12] = {px, py, zfar, s.ssgi_bounce,
                        (float)R.hw, (float)R.hh, 1.0f / (float)R.hw, 1.0f / (float)R.hh,
                        gi_rays[s.ssgi_q], gi_steps[s.ssgi_q], (float)R.fw, (float)R.fh};
        VkDescriptorImageInfo d0 = {R.lin_samp, R.sc_view, VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo d1 = {R.near_samp, depth_v, VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo d2 = {R.near_samp, hiz_v ? hiz_v : depth_v, VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo d3 = {VK_NULL_HANDLE, R.gi_a_view, VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet w[4] = {
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &d0},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &d1},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &d2},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 3, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &d3},
        };
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.p_ssgi);
        rec_push(R.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.l_trace, 0, 4, w);
        vkCmdPushConstants(cb, R.l_trace, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
        vkCmdDispatch(cb, hgx, hgy, 1);
        vk_prof_end(cb, &p_gi, 1);

        VkProfSpan p_gd = vk_prof_begin(cb, PROF_SSRT_DENOISE);
        run_atrous(cb, R.gi_a, R.gi_a_view, R.gi_b, R.gi_b_view, depth_v, 1.0f, zfar, 0.0f);
        run_atrous(cb, R.gi_b, R.gi_b_view, R.gi_a, R.gi_a_view, depth_v, 2.0f, zfar, 0.0f);
        run_atrous(cb, R.gi_a, R.gi_a_view, R.gi_b, R.gi_b_view, depth_v, 4.0f, zfar, 0.0f);
        vk_prof_end(cb, &p_gd, 3);
        img_barrier(cb, R.gi_b, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                    CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        gi_final_v = R.gi_b_view;
    }

    // 4. Pass 4: Full-res joint-bilateral upsample & energy-conserving HDR composite onto j->scene
    img_barrier(cb, j->scene.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                XF, VK_ACCESS_2_TRANSFER_READ_BIT, CS, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    VkProfSpan p_ap = vk_prof_begin(cb, PROF_SSRT_APPLY);
    float pc_a[8] = {(float)R.fw, (float)R.fh, (float)R.hw, (float)R.hh,
                     do_ssr ? 1.0f : 0.0f, do_gi ? s.ssgi_bounce : 0.0f, zfar, (float)s.debug};
    VkDescriptorImageInfo a0 = {R.near_samp, R.ssr_a_view, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo a1 = {R.near_samp, gi_final_v, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo a2 = {R.near_samp, depth_v, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo a3 = {R.near_samp, alb_v ? alb_v : R.sc_view, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo a4 = {VK_NULL_HANDLE, scene_v, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet wa[5] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &a0},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &a1},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &a2},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 3, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &a3},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 4, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &a4},
    };
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.p_apply);
    rec_push(R.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.l_apply, 0, 5, wa);
    vkCmdPushConstants(cb, R.l_apply, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc_a, pc_a);
    vkCmdDispatch(cb, fgx, fgy, 1);
    vk_prof_end(cb, &p_ap, 1);

    vk_texture_storage_written(j->scene.img);
    img_barrier(cb, j->scene.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, ALL, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    ex->recorded += 28;
    if (!R.logged) {
        R.logged = 1;
        static const char *const qn[4] = {"off", "low", "medium", "high"};
        rt_log("vk_ssrt: Tier 1 Screen-Space RT active (%ux%u half-res trace %ux%u: SSR=%s %.0f%%, SSGI=%s %.0f%%%s)",
               R.fw, R.fh, R.hw, R.hh, qn[s.ssr_q], s.ssr_str * 100.0f, qn[s.ssgi_q], s.ssgi_bounce * 100.0f,
               s.debug ? ", DEBUG" : "");
    }
    plat_mutex_unlock(&R.lock);
}

void vk_ssrt_release(void) {
    VkCtx *c = vk_ctx();
    if (!c || !R.tried) return;
    plat_mutex_lock(&R.lock);
    free_imgs(c);
    if (R.p_ssr) vkDestroyPipeline(c->device, R.p_ssr, NULL), R.p_ssr = VK_NULL_HANDLE;
    if (R.p_ssgi) vkDestroyPipeline(c->device, R.p_ssgi, NULL), R.p_ssgi = VK_NULL_HANDLE;
    if (R.p_den) vkDestroyPipeline(c->device, R.p_den, NULL), R.p_den = VK_NULL_HANDLE;
    if (R.p_apply) vkDestroyPipeline(c->device, R.p_apply, NULL), R.p_apply = VK_NULL_HANDLE;
    if (R.lin_samp) vkDestroySampler(c->device, R.lin_samp, NULL), R.lin_samp = VK_NULL_HANDLE;
    if (R.near_samp) vkDestroySampler(c->device, R.near_samp, NULL), R.near_samp = VK_NULL_HANDLE;
    if (R.l_trace) vkDestroyPipelineLayout(c->device, R.l_trace, NULL), R.l_trace = VK_NULL_HANDLE;
    if (R.l_den) vkDestroyPipelineLayout(c->device, R.l_den, NULL), R.l_den = VK_NULL_HANDLE;
    if (R.l_apply) vkDestroyPipelineLayout(c->device, R.l_apply, NULL), R.l_apply = VK_NULL_HANDLE;
    if (R.dsl_trace) vkDestroyDescriptorSetLayout(c->device, R.dsl_trace, NULL), R.dsl_trace = VK_NULL_HANDLE;
    if (R.dsl_den) vkDestroyDescriptorSetLayout(c->device, R.dsl_den, NULL), R.dsl_den = VK_NULL_HANDLE;
    if (R.dsl_apply) vkDestroyDescriptorSetLayout(c->device, R.dsl_apply, NULL), R.dsl_apply = VK_NULL_HANDLE;
    R.tried = R.ok = R.logged = 0;
    plat_mutex_unlock(&R.lock);
}
