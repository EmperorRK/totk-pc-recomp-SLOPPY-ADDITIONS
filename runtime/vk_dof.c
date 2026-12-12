// Photo-Mode HDR Bokeh Depth of Field (Milestone 2).
// Copies the lit HDR scene into a persistent RGBA16F scratch image, runs shaders/photo_dof.comp with a
// Vogel disk gather (24-96 taps by blur size) weighted by HDR specular luminance, and writes back in-place to the scene target.
#include "vk_dof.h"

#include <math.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "input.h"
#include "photo_dof_spv.h"
#include "platform/platform.h"
#include "vk_exec.h"
#include "vk_prof.h"

typedef struct {
    int mode;         // 0=off, 1=freecam, 2=always
    int auto_focus;   // 1=center auto-focus, 0=manual
    float focus_dist; // metres (0.5..200)
    float aperture;   // f-stop (1.4..16)
    float max_blur;   // pixels at 1080p (4..32)
    float near_blur;  // 0..1
    float bokeh_gain; // 0..1
} DofSnap;

static struct {
    unsigned seen;
    int cur;
    DofSnap snap[2];
    PlatMutex lock;
} P = {.seen = ~0u, .lock = PLAT_MUTEX_INIT};

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

static DofSnap read_snap(void) {
    unsigned v = cfg_version();
    if (__atomic_load_n(&P.seen, __ATOMIC_ACQUIRE) != v) {
        plat_mutex_lock(&P.lock);
        if (P.seen != v) {
            DofSnap *s = &P.snap[!P.cur];
            const char *m = cfg_value("TOTK_DOF_ENABLE");
            s->mode = !strcmp(m, "always") ? 2 : !strcmp(m, "freecam") ? 1 : 0;
            s->auto_focus = strcmp(cfg_value("TOTK_DOF_FOCUS_MODE"), "manual") != 0;
            s->focus_dist = clampf((float)cfg_double("TOTK_DOF_FOCUS_DIST"), 0.5f, 200.0f);
            s->aperture = clampf((float)cfg_double("TOTK_DOF_APERTURE"), 1.4f, 16.0f);
            s->max_blur = clampf((float)cfg_double("TOTK_DOF_MAX_BLUR"), 4.0f, 32.0f);
            s->near_blur = clampf((float)cfg_double("TOTK_DOF_NEAR_BLUR"), 0.0f, 100.0f) / 100.0f;
            s->bokeh_gain = clampf((float)cfg_double("TOTK_DOF_BOKEH_GAIN"), 0.0f, 100.0f) / 100.0f;
            __atomic_store_n(&P.cur, !P.cur, __ATOMIC_RELEASE);
            __atomic_store_n(&P.seen, v, __ATOMIC_RELEASE);
        }
        plat_mutex_unlock(&P.lock);
    }
    return P.snap[__atomic_load_n(&P.cur, __ATOMIC_ACQUIRE)];
}

int vk_dof_any_enabled(void) { return read_snap().mode != 0; }

int vk_dof_wanted(void) {
    DofSnap s = read_snap();
    if (s.mode == 2) return 1;
    if (s.mode == 1) return freecam_state() != FREECAM_OFF;
    return 0;
}

static struct {
    PlatMutex lock;
    int tried, ok, logged;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline pipe;
    VkSampler lin_samp, near_samp;
    VkBuffer focus_buf;            // photo_dof.comp u_focus: the auto-focus distance carried from frame to frame
    VmaAllocation focus_alloc;
    uint64_t last_ns;              // when the pass last ran: after a pause the focus starts over instead of easing
    int last_auto;
    VkImage tmp_img;
    VmaAllocation tmp_alloc;
    VkImageView tmp_view;
    uint32_t w, h;
    uint32_t frame;
} D = {.lock = PLAT_MUTEX_INIT};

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

static int init_dof(VkCtx *c) {
    D.tried = 1;
    D.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    VkDescriptorSetLayoutBinding b[4] = {
        {.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 2, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 3, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
    };
    VkDescriptorSetLayoutCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                           .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                           .bindingCount = 4, .pBindings = b};
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 48};
    VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                     .setLayoutCount = 1, .pSetLayouts = &D.dsl,
                                     .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    VkSamplerCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
                              .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR,
                              .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 0};
    VkSamplerCreateInfo ni = si;
    ni.magFilter = VK_FILTER_NEAREST;
    ni.minFilter = VK_FILTER_NEAREST;
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                   .codeSize = sizeof photo_dof_spv, .pCode = photo_dof_spv};
    VkShaderModule m = VK_NULL_HANDLE;
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 2 * sizeof(float),
                             .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT};
    VmaAllocationCreateInfo bai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (!D.push || vmaCreateBuffer(c->vma, &bi, &bai, &D.focus_buf, &D.focus_alloc, NULL) != VK_SUCCESS || vkCreateDescriptorSetLayout(c->device, &dci, NULL, &D.dsl) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &li, NULL, &D.layout) != VK_SUCCESS ||
        vkCreateSampler(c->device, &si, NULL, &D.lin_samp) != VK_SUCCESS ||
        vkCreateSampler(c->device, &ni, NULL, &D.near_samp) != VK_SUCCESS ||
        vkCreateShaderModule(c->device, &mi, NULL, &m) != VK_SUCCESS) {
        rt_log("vk_dof: init failed");
        return 0;
    }
    VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                      .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
                                      .layout = D.layout};
    VkResult r = vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, NULL, &D.pipe);
    vkDestroyShaderModule(c->device, m, NULL);
    if (r != VK_SUCCESS) { rt_log("vk_dof: compute pipeline failed (%d)", (int)r); return 0; }
    return D.ok = 1;
}

static void free_tmp(VkCtx *c) {
    if (D.tmp_view) vkDestroyImageView(c->device, D.tmp_view, NULL), D.tmp_view = VK_NULL_HANDLE;
    if (D.tmp_img) vmaDestroyImage(c->vma, D.tmp_img, D.tmp_alloc), D.tmp_img = VK_NULL_HANDLE;
    D.w = D.h = 0;
}

static int ensure_tmp(VkCtx *c, uint32_t w, uint32_t h) {
    if (D.tmp_img && D.w == w && D.h == h) return 1;
    vk_queue_lock();
    vkDeviceWaitIdle(c->device);
    vk_queue_unlock();
    free_tmp(c);
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                            .format = VK_FORMAT_B10G11R11_UFLOAT_PACK32, .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1,
                            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ii, &ai, &D.tmp_img, &D.tmp_alloc, NULL) != VK_SUCCESS) return 0;
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = D.tmp_img,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_B10G11R11_UFLOAT_PACK32,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(c->device, &vi, NULL, &D.tmp_view) != VK_SUCCESS) { free_tmp(c); return 0; }
    VkCommandBuffer cb = vk_upload_begin();
    img_barrier(cb, D.tmp_img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0);
    vk_upload_end();
    D.w = w, D.h = h;
    return 1;
}

void vk_dof_exec(VkExec *ex, const VkExecJob *j) {
    if (!ex || !j || !vk_dof_wanted()) return;
    if (!j->scene.img || !j->depth.img || !(j->scene.img->usage & VK_IMAGE_USAGE_STORAGE_BIT)) return;
    float zfar = j->pc[2];
    if (!(zfar > 1.0f)) return;

    VkCtx *c = vk_ctx();
    plat_mutex_lock(&D.lock);
    if (!D.tried) init_dof(c);
    if (!D.ok || !ensure_tmp(c, j->scene.width, j->scene.height)) {
        plat_mutex_unlock(&D.lock);
        return;
    }

    VkImageView depth_v = vk_exec_target_view(j->depth.img, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D,
                                              VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    VkImageView scene_v = vk_exec_target_view(j->scene.img, VK_FORMAT_B10G11R11_UFLOAT_PACK32, VK_IMAGE_VIEW_TYPE_2D,
                                              VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    if (!depth_v || !scene_v) { plat_mutex_unlock(&D.lock); return; }

    DofSnap s = read_snap();
    VkCommandBuffer cb = ex->cb;
    VkProfSpan p_dof = vk_prof_begin(cb, PROF_DOF_BOKEH);
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                XF = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

    // 1. Copy scene -> tmp_img (both B10G11R11, 1:1 GPU copy)
    img_barrier(cb, j->scene.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, XF, VK_ACCESS_2_TRANSFER_READ_BIT);
    img_barrier(cb, D.tmp_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                ALL, 0, XF, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkImageCopy cp = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                      .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                      .extent = {j->scene.width, j->scene.height, 1}};
    vkCmdCopyImage(cb, j->scene.image, VK_IMAGE_LAYOUT_GENERAL, D.tmp_img, VK_IMAGE_LAYOUT_GENERAL, 1, &cp);
    img_barrier(cb, D.tmp_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                XF, VK_ACCESS_2_TRANSFER_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    img_barrier(cb, j->scene.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                XF, VK_ACCESS_2_TRANSFER_READ_BIT, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

    // 2. Dispatch photo_dof.comp. The auto-focus distance lives in focus_buf, read from one slot and written to the
    // other, alternating each run; it starts over (no easing) on the first run, after switching auto-focus on, and
    // after a pause of more than half a second (DoF switched off, or the free camera left and entered again).
    uint64_t now = plat_now_ns();
    int reset = !D.last_ns || now - D.last_ns > 500000000ull || (s.auto_focus && !D.last_auto);
    D.last_ns = now;
    D.last_auto = s.auto_focus;
    uint32_t slot = D.frame++ & 1;
    float scale_1080 = (float)j->scene.height / 1080.0f;
    float pcv[12] = {
        zfar, s.focus_dist, s.aperture, s.max_blur * scale_1080,
        s.near_blur, s.bokeh_gain, (float)j->scene.width, (float)j->scene.height,
        1.0f / (float)j->scene.width, 1.0f / (float)j->scene.height,
        (float)slot, (float)((s.auto_focus ? 1 : 0) | (reset ? 2 : 0))
    };
    VkDescriptorImageInfo si = {D.lin_samp, D.tmp_view, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo di = {D.near_samp, depth_v, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo oi = {VK_NULL_HANDLE, scene_v, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorBufferInfo fi = {D.focus_buf, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet w[4] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &si},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &di},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &oi},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 3, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &fi},
    };
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, D.pipe);
    rec_push(D.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, D.layout, 0, 4, w);
    vkCmdPushConstants(cb, D.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pcv, pcv);
    vkCmdDispatch(cb, (j->scene.width + 7) / 8, (j->scene.height + 7) / 8, 1);
    vk_texture_storage_written(j->scene.img);
    // the focus written this run is read by the next one
    VkMemoryBarrier2 fb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = CS,
                           .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, .dstStageMask = CS,
                           .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT};
    VkDependencyInfo fdi = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &fb};
    vkCmdPipelineBarrier2(cb, &fdi);
    img_barrier(cb, j->scene.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, ALL, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    vk_prof_end(cb, &p_dof, 1);
    ex->recorded += 10;
    if (!D.logged) {
        D.logged = 1;
        rt_log("vk_dof: photo-mode bokeh DoF active (%ux%u, %s, f/%.1f)", j->scene.width, j->scene.height,
               s.auto_focus ? "auto-focus" : "manual", s.aperture);
    }
    plat_mutex_unlock(&D.lock);
}

void vk_dof_release(void) {
    VkCtx *c = vk_ctx();
    if (!c || !D.tried) return;
    plat_mutex_lock(&D.lock);
    free_tmp(c);
    if (D.focus_buf) vmaDestroyBuffer(c->vma, D.focus_buf, D.focus_alloc), D.focus_buf = VK_NULL_HANDLE;
    D.last_ns = 0;
    if (D.pipe) vkDestroyPipeline(c->device, D.pipe, NULL), D.pipe = VK_NULL_HANDLE;
    if (D.lin_samp) vkDestroySampler(c->device, D.lin_samp, NULL), D.lin_samp = VK_NULL_HANDLE;
    if (D.near_samp) vkDestroySampler(c->device, D.near_samp, NULL), D.near_samp = VK_NULL_HANDLE;
    if (D.layout) vkDestroyPipelineLayout(c->device, D.layout, NULL), D.layout = VK_NULL_HANDLE;
    if (D.dsl) vkDestroyDescriptorSetLayout(c->device, D.dsl, NULL), D.dsl = VK_NULL_HANDLE;
    D.tried = D.ok = D.logged = 0;
    plat_mutex_unlock(&D.lock);
}
