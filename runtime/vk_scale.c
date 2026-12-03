// Sharp SSAA Downscale Filter (Catmull-Rom / Lanczos-3 with Anti-Ringing Clamp — Milestone 4B).
// Used by gfx_present.c whenever cw > to[2] || ch > to[3] (e.g., 125% / 150% / 200% Render Scale or 4K->1440p/1080p).
#include "vk_scale.h"

#include <string.h>

#include "cfg.h"
#include "downscale_lanczos_spv.h"
#include "host.h"
#include "platform/platform.h"

#define SLOTS 8

static struct {
    unsigned seen;
    int mode;   // 0=bilinear, 1=catmull_rom, 2=lanczos3
    PlatMutex lock;
} P = {.seen = ~0u, .lock = PLAT_MUTEX_INIT};

static int downscaler_mode(void) {
    unsigned v = cfg_version();
    if (__atomic_load_n(&P.seen, __ATOMIC_ACQUIRE) != v) {
        plat_mutex_lock(&P.lock);
        if (P.seen != v) {
            const char *m = cfg_value("TOTK_DOWNSCALER");
            int val = !strcmp(m, "bilinear") ? 0 : !strcmp(m, "catmull_rom") ? 1 : 2;
            __atomic_store_n(&P.mode, val, __ATOMIC_RELEASE);
            __atomic_store_n(&P.seen, v, __ATOMIC_RELEASE);
        }
        plat_mutex_unlock(&P.lock);
    }
    return __atomic_load_n(&P.mode, __ATOMIC_ACQUIRE);
}

static struct {
    PlatMutex lock;
    int tried, ok, logged;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline pipe;
    VkSampler near_samp;
    VkImage out_img;
    VmaAllocation out_alloc;
    VkImageView out_view;
    uint32_t ow, oh;
    VkImageView src_view[SLOTS];
} S = {.lock = PLAT_MUTEX_INIT};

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

static int init_scale(VkCtx *c) {
    S.tried = 1;
    S.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    VkDescriptorSetLayoutBinding b[2] = {
        {.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
    };
    VkDescriptorSetLayoutCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                           .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                           .bindingCount = 2, .pBindings = b};
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 48};
    VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                     .setLayoutCount = 1, .pSetLayouts = &S.dsl,
                                     .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    VkSamplerCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
                              .magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_NEAREST,
                              .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 0};
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                   .codeSize = sizeof downscale_lanczos_spv, .pCode = downscale_lanczos_spv};
    VkShaderModule m = VK_NULL_HANDLE;
    if (!S.push || vkCreateDescriptorSetLayout(c->device, &dci, NULL, &S.dsl) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &li, NULL, &S.layout) != VK_SUCCESS ||
        vkCreateSampler(c->device, &si, NULL, &S.near_samp) != VK_SUCCESS ||
        vkCreateShaderModule(c->device, &mi, NULL, &m) != VK_SUCCESS) {
        rt_log("vk_scale: init failed");
        return 0;
    }
    VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                      .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
                                      .layout = S.layout};
    VkResult r = vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, NULL, &S.pipe);
    vkDestroyShaderModule(c->device, m, NULL);
    if (r != VK_SUCCESS) { rt_log("vk_scale: compute pipeline failed (%d)", (int)r); return 0; }
    return S.ok = 1;
}

static void free_out(VkCtx *c) {
    if (S.out_view) vkDestroyImageView(c->device, S.out_view, NULL), S.out_view = VK_NULL_HANDLE;
    if (S.out_img) vmaDestroyImage(c->vma, S.out_img, S.out_alloc), S.out_img = VK_NULL_HANDLE;
    S.ow = S.oh = 0;
}

static int ensure_out(VkCtx *c, uint32_t w, uint32_t h) {
    if (S.out_img && S.ow == w && S.oh == h) return 1;
    vk_queue_lock();
    vkDeviceWaitIdle(c->device);
    vk_queue_unlock();
    free_out(c);
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                            .format = VK_FORMAT_R16G16B16A16_SFLOAT, .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1,
                            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ii, &ai, &S.out_img, &S.out_alloc, NULL) != VK_SUCCESS) return 0;
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = S.out_img,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R16G16B16A16_SFLOAT,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(c->device, &vi, NULL, &S.out_view) != VK_SUCCESS) { free_out(c); return 0; }
    S.ow = w, S.oh = h;
    return 1;
}

static VkFormat unorm_alias(VkFormat f) {
    if (f == VK_FORMAT_R8G8B8A8_SRGB) return VK_FORMAT_R8G8B8A8_UNORM;
    if (f == VK_FORMAT_B8G8R8A8_SRGB) return VK_FORMAT_B8G8R8A8_UNORM;
    return f;
}

int vk_scale_downscale(VkCommandBuffer cb, int slot, VkImage src, VkFormat src_fmt,
                       uint32_t src_w, uint32_t src_h, const int src_rect[4],
                       VkImage dst, const int dst_rect[4], int is_hdr_pq) {
    int mode = downscaler_mode();
    if (mode <= 0) return 0;
    int cw = src_rect[2], ch = src_rect[3];
    int dw = dst_rect[2], dh = dst_rect[3];
    if (cw <= dw && ch <= dh) return 0;   // only runs when downscaling (SSAA / >100% scale)
    if (dw <= 0 || dh <= 0 || cw <= 0 || ch <= 0) return 0;

    VkCtx *c = vk_ctx();
    plat_mutex_lock(&S.lock);
    if (!S.tried) init_scale(c);
    if (!S.ok || !ensure_out(c, (uint32_t)dw, (uint32_t)dh)) {
        plat_mutex_unlock(&S.lock);
        return 0;
    }

    int sl = slot % SLOTS;
    if (S.src_view[sl]) vkDestroyImageView(c->device, S.src_view[sl], NULL), S.src_view[sl] = VK_NULL_HANDLE;
    // Sample sRGB 8-bit textures as UNORM so the shader performs consistent exact linear conversion for both 8-bit & 16F
    VkFormat view_fmt = is_hdr_pq ? src_fmt : unorm_alias(src_fmt);
    VkImageViewCreateInfo svi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = src,
                                 .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = view_fmt,
                                 .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(c->device, &svi, NULL, &S.src_view[sl]) != VK_SUCCESS) {
        // Fallback to exact src_fmt if image wasn't created MUTABLE_FORMAT
        svi.format = src_fmt;
        if (vkCreateImageView(c->device, &svi, NULL, &S.src_view[sl]) != VK_SUCCESS) {
            plat_mutex_unlock(&S.lock);
            return 0;
        }
    }

    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                XF = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    img_barrier(cb, src, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    img_barrier(cb, S.out_img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                ALL, 0, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

    // If hardware decoded sRGB automatically (because src_fmt stayed SRGB), skip srgb_to_lin by passing is_pq-like flag?
    // Actually if svi.format stayed SRGB, hardware reads linear directly; better: only convert when svi.format != SRGB.
    int skip_decode = (svi.format == VK_FORMAT_R8G8B8A8_SRGB || svi.format == VK_FORMAT_B8G8R8A8_SRGB);
    // Note: if skip_decode is 0 and !is_hdr_pq, shader decodes sRGB -> linear, filters, re-encodes linear -> sRGB.
    float pcv[12] = {
        (float)src_rect[0], (float)src_rect[1], (float)cw, (float)ch,
        (float)dw, (float)dh, (float)src_w, (float)src_h,
        (float)mode, (is_hdr_pq || skip_decode) ? 1.0f : 0.0f, 0.85f, 0.0f
    };
    VkDescriptorImageInfo si = {S.near_samp, S.src_view[sl], VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo di = {VK_NULL_HANDLE, S.out_view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet w[2] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &si},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &di},
    };
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, S.pipe);
    S.push(cb, VK_PIPELINE_BIND_POINT_COMPUTE, S.layout, 0, 2, w);
    vkCmdPushConstants(cb, S.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pcv, pcv);
    vkCmdDispatch(cb, ((uint32_t)dw + 7) / 8, ((uint32_t)dh + 7) / 8, 1);

    // Blit 1:1 from RGBA16F out_img into swapchain dst (handles BGRA8, RGBA8, and A2B10G10R10 automatically)
    img_barrier(cb, S.out_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, XF, VK_ACCESS_2_TRANSFER_READ_BIT);
    VkImageBlit region = {
        .srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
        .srcOffsets = {{0, 0, 0}, {dw, dh, 1}},
        .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
        .dstOffsets = {{dst_rect[0], dst_rect[1], 0}, {dst_rect[0] + dw, dst_rect[1] + dh, 1}}};
    vkCmdBlitImage(cb, S.out_img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   1, &region, VK_FILTER_NEAREST);
    img_barrier(cb, src, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                CS, 0, ALL, 0);

    if (!S.logged) {
        S.logged = 1;
        rt_log("vk_scale: sharp SSAA downscale active (%dx%d -> %dx%d, filter=%s)",
               cw, ch, dw, dh, mode == 2 ? "lanczos3" : "catmull_rom");
    }
    plat_mutex_unlock(&S.lock);
    return 1;
}

void vk_scale_release(void) {
    VkCtx *c = vk_ctx();
    if (!c || !S.tried) return;
    plat_mutex_lock(&S.lock);
    for (int i = 0; i < SLOTS; i++)
        if (S.src_view[i]) vkDestroyImageView(c->device, S.src_view[i], NULL), S.src_view[i] = VK_NULL_HANDLE;
    free_out(c);
    if (S.pipe) vkDestroyPipeline(c->device, S.pipe, NULL), S.pipe = VK_NULL_HANDLE;
    if (S.near_samp) vkDestroySampler(c->device, S.near_samp, NULL), S.near_samp = VK_NULL_HANDLE;
    if (S.layout) vkDestroyPipelineLayout(c->device, S.layout, NULL), S.layout = VK_NULL_HANDLE;
    if (S.dsl) vkDestroyDescriptorSetLayout(c->device, S.dsl, NULL), S.dsl = VK_NULL_HANDLE;
    S.tried = S.ok = S.logged = 0;
    plat_mutex_unlock(&S.lock);
}
