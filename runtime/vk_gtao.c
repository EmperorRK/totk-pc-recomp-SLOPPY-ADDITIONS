// Full-Resolution XeGTAO Screen-Space Ambient Occlusion (Milestone 3).
// Runs in VK_JOB_SCENE_FX right after lighting composite (pre-tonemap linear HDR) using the shared
// 5-level Hi-Z depth pyramid (vk_scene.c) + R32F linear depth + optional half-res sun visibility.
#include "vk_gtao.h"

#include <math.h>
#include <string.h>

#include "cfg.h"
#include "gtao_denoise_spv.h"
#include "gtao_main_spv.h"
#include "host.h"
#include "platform/platform.h"
#include "vk_exec.h"
#include "vk_scene.h"

typedef struct {
    int quality;      // 0=off, 1=low, 2=medium, 3=high, 4=ultra
    float strength;   // 0..2.0
    float radius;     // 0.2..3.0 m
    int debug;        // 0 or 1
} GtaoSnap;

static struct {
    unsigned seen;
    int cur;
    GtaoSnap snap[2];
    PlatMutex lock;
} P = {.seen = ~0u, .lock = PLAT_MUTEX_INIT};

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

static GtaoSnap read_snap(void) {
    unsigned v = cfg_version();
    if (__atomic_load_n(&P.seen, __ATOMIC_ACQUIRE) != v) {
        plat_mutex_lock(&P.lock);
        if (P.seen != v) {
            GtaoSnap *s = &P.snap[!P.cur];
            const char *q = cfg_value("TOTK_GTAO_QUALITY");
            s->quality = !strcmp(q, "ultra") ? 4 : !strcmp(q, "high") ? 3 :
                         !strcmp(q, "medium") ? 2 : !strcmp(q, "low") ? 1 : 0;
            s->strength = clampf((float)cfg_double("TOTK_GTAO_STRENGTH"), 0.0f, 200.0f) / 100.0f;
            s->radius = clampf((float)cfg_double("TOTK_GTAO_RADIUS"), 0.2f, 4.0f);
            s->debug = cfg_bool("TOTK_GTAO_DEBUG");
            __atomic_store_n(&P.cur, !P.cur, __ATOMIC_RELEASE);
            __atomic_store_n(&P.seen, v, __ATOMIC_RELEASE);
        }
        plat_mutex_unlock(&P.lock);
    }
    return P.snap[__atomic_load_n(&P.cur, __ATOMIC_ACQUIRE)];
}

int vk_gtao_wanted(void) {
    GtaoSnap s = read_snap();
    return s.quality > 0 && (s.strength > 0.0f || s.debug);
}

static struct {
    PlatMutex lock;
    int tried, ok, logged;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout main_layout, den_layout;
    VkPipeline main_pipe, den_pipe;
    VkSampler near_samp, lin_samp;
    VkImage ao_img;
    VmaAllocation ao_alloc;
    VkImageView ao_view;
    uint32_t w, h;
} G = {.lock = PLAT_MUTEX_INIT};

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

static int init_gtao(VkCtx *c) {
    G.tried = 1;
    G.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    VkDescriptorSetLayoutBinding b[6] = {
        {.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 2, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 3, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 4, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 5, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
    };
    VkDescriptorSetLayoutCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                           .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                           .bindingCount = 6, .pBindings = b};
    VkPushConstantRange pr_main = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 64};
    VkPushConstantRange pr_den  = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 48};
    VkPipelineLayoutCreateInfo l_main = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &G.dsl,
                                         .pushConstantRangeCount = 1, .pPushConstantRanges = &pr_main};
    VkPipelineLayoutCreateInfo l_den  = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &G.dsl,
                                         .pushConstantRangeCount = 1, .pPushConstantRanges = &pr_den};
    VkSamplerCreateInfo ns = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
                              .magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_NEAREST,
                              .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
                              .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 8.0f};
    VkSamplerCreateInfo ls = ns;
    ls.magFilter = VK_FILTER_LINEAR;
    ls.minFilter = VK_FILTER_LINEAR;
    ls.maxLod = 0.0f;
    if (!G.push || vkCreateDescriptorSetLayout(c->device, &dci, NULL, &G.dsl) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &l_main, NULL, &G.main_layout) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &l_den, NULL, &G.den_layout) != VK_SUCCESS ||
        vkCreateSampler(c->device, &ns, NULL, &G.near_samp) != VK_SUCCESS ||
        vkCreateSampler(c->device, &ls, NULL, &G.lin_samp) != VK_SUCCESS ||
        !make_pipe(c, G.main_layout, gtao_main_spv, sizeof gtao_main_spv, &G.main_pipe) ||
        !make_pipe(c, G.den_layout, gtao_denoise_spv, sizeof gtao_denoise_spv, &G.den_pipe)) {
        rt_log("vk_gtao: init failed");
        return 0;
    }
    return G.ok = 1;
}

static void free_ao(VkCtx *c) {
    if (G.ao_view) vkDestroyImageView(c->device, G.ao_view, NULL), G.ao_view = VK_NULL_HANDLE;
    if (G.ao_img) vmaDestroyImage(c->vma, G.ao_img, G.ao_alloc), G.ao_img = VK_NULL_HANDLE;
    G.w = G.h = 0;
}

// The images at the scene's old size. A submitted command buffer may still read them, so they go once the GPU is past it
// (vk_memory.c vk_defer_image). The dynamic resolution changes the size in play; waiting for the GPU there is a hitch.
static void defer_ao(void) {
    vk_defer_view(G.ao_view), G.ao_view = VK_NULL_HANDLE;
    vk_defer_image(G.ao_img, G.ao_alloc), G.ao_img = VK_NULL_HANDLE;
    G.w = G.h = 0;
}

static int ensure_ao(VkCtx *c, uint32_t w, uint32_t h) {
    if (G.ao_img && G.w == w && G.h == h) return 1;
    defer_ao();
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                            .format = VK_FORMAT_R16G16_SFLOAT, .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1,
                            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ii, &ai, &G.ao_img, &G.ao_alloc, NULL) != VK_SUCCESS) return 0;
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = G.ao_img,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R16G16_SFLOAT,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(c->device, &vi, NULL, &G.ao_view) != VK_SUCCESS) { free_ao(c); return 0; }
    VkCommandBuffer cb = vk_upload_begin();
    img_barrier(cb, G.ao_img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0);
    vk_upload_end();
    G.w = w, G.h = h;
    return 1;
}

void vk_gtao_exec(VkExec *ex, const VkExecJob *j) {
    if (!ex || !j || !vk_gtao_wanted()) return;
    if (!j->scene.img || !j->depth.img || !(j->scene.img->usage & VK_IMAGE_USAGE_STORAGE_BIT)) return;
    float px = j->pc[0], py = j->pc[1], zfar = j->pc[2];
    if (!(px > 0.0f) || !(py > 0.0f) || !(zfar > 1.0f)) return;

    VkCtx *c = vk_ctx();
    plat_mutex_lock(&G.lock);
    if (!G.tried) init_gtao(c);
    if (!G.ok || !ensure_ao(c, j->scene.width, j->scene.height)) {
        plat_mutex_unlock(&G.lock);
        return;
    }

    VkImageView depth_v = vk_exec_target_view(j->depth.img, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D,
                                              VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    VkImageView scene_v = vk_exec_target_view(j->scene.img, VK_FORMAT_B10G11R11_UFLOAT_PACK32, VK_IMAGE_VIEW_TYPE_2D,
                                              VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    VkImageView hiz_v = vk_scene_hiz_view(NULL, NULL, NULL);
    VkImageView sun_v = j->sun.img ? vk_exec_target_view(j->sun.img, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_VIEW_TYPE_2D,
                                                         VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0)
                                   : VK_NULL_HANDLE;
    if (!depth_v || !scene_v) { plat_mutex_unlock(&G.lock); return; }
    // The fog the composite put on the scene colour, which the occlusion leaves alone (gtao_denoise.comp)
    VkImageView fog_in_v = VK_NULL_HANDLE, fog_t_v = VK_NULL_HANDLE, half_depth_v = VK_NULL_HANDLE;
    if (j->fog_in.img && j->fog_t.img && j->half_depth.img) {
        fog_in_v = vk_exec_target_view(j->fog_in.img, VK_FORMAT_B10G11R11_UFLOAT_PACK32, VK_IMAGE_VIEW_TYPE_2D,
                                       VK_IMAGE_ASPECT_COLOR_BIT, 0, j->fog_in.base_layer, 1, 0);
        fog_t_v = vk_exec_target_view(j->fog_t.img, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_VIEW_TYPE_2D,
                                      VK_IMAGE_ASPECT_COLOR_BIT, 0, j->fog_t.base_layer, 1, 0);
        half_depth_v = vk_exec_target_view(j->half_depth.img, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D,
                                           VK_IMAGE_ASPECT_COLOR_BIT, 0, j->half_depth.base_layer, 1, 0);
    }
    int fog = fog_in_v && fog_t_v && half_depth_v;
    // TOTK_GTAO_FOG_AB=1 with TOTK_AB: the B blocks darken the fog too, as before issue #393, to compare in one run
    // (the fog changes from one start to the next)
    static int fog_ab = -1;
    if (fog_ab < 0) {
        const char *e = cfg_get("TOTK_GTAO_FOG_AB");
        fog_ab = e && *e == '1';
    }
    if (fog_ab && rt_ab()) fog = 0;
    static int fog_was = -1;
    if (fog_ab && fog != fog_was) fog_was = fog, rt_log("vk_gtao: A/B: fog %s", fog ? "kept" : "darkened (old)");
    VkImageView normal_v = vk_scene_normal_view(&j->normal, &j->scene);   // the shading normal, when the frame has one

    GtaoSnap s = read_snap();
    static const float q_slices[5] = {0, 2, 2, 3, 4};
    static const float q_steps[5]  = {0, 2, 3, 4, 5};
    VkCommandBuffer cb = ex->cb;
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

    // 1. Pass 1: gtao_main.comp -> G.ao_img (RG16F)
    VkProfSpan p_gt = vk_prof_begin(cb, PROF_GTAO_TRACE);
    img_barrier(cb, G.ao_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                ALL, 0, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    float znear = vk_depth_near(j->fr.znear);
    float pc_main[16] = {
        px, py, zfar, s.radius,
        (float)j->scene.width, (float)j->scene.height, 1.0f / (float)j->scene.width, 1.0f / (float)j->scene.height,
        q_slices[s.quality], q_steps[s.quality], 1.50f, normal_v ? 1.0f : 0.0f,
        znear, 0.0f, 0.0f, 0.0f
    };
    VkDescriptorImageInfo d0 = {G.near_samp, depth_v, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo d1 = {G.near_samp, hiz_v ? hiz_v : depth_v, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo d2 = {VK_NULL_HANDLE, G.ao_view, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo d3 = {G.near_samp, normal_v ? normal_v : depth_v, VK_IMAGE_LAYOUT_GENERAL};   // not read without one
    VkWriteDescriptorSet w1[4] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &d0},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &d1},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &d2},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 3, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &d3},
    };
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.main_pipe);
    rec_push(G.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.main_layout, 0, 4, w1);
    vkCmdPushConstants(cb, G.main_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc_main, pc_main);
    vkCmdDispatch(cb, (j->scene.width + 7) / 8, (j->scene.height + 7) / 8, 1);
    vk_prof_end(cb, &p_gt, 1);

    // 2. Barrier ao_img (storage write -> sampled read), then Pass 2: gtao_denoise.comp -> j->scene in-place
    img_barrier(cb, G.ao_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    VkProfSpan p_gd = vk_prof_begin(cb, PROF_GTAO_DENOISE);
    float pc_den[12] = {
        (float)j->scene.width, (float)j->scene.height, 1.0f / (float)j->scene.width, 1.0f / (float)j->scene.height,
        s.strength, zfar, sun_v ? 1.0f : 0.0f, s.debug ? 1.0f : 0.0f,
        znear, fog ? 1.0f : 0.0f, 0.0f, 0.0f
    };
    VkDescriptorImageInfo e0 = {G.near_samp, G.ao_view, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo e1 = {G.lin_samp, sun_v ? sun_v : depth_v, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo e2 = {VK_NULL_HANDLE, scene_v, VK_IMAGE_LAYOUT_GENERAL};
    // Not read without the fog's targets: the depth stands in for them
    VkDescriptorImageInfo e3 = {G.near_samp, fog ? fog_in_v : depth_v, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo e4 = {G.near_samp, fog ? fog_t_v : depth_v, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo e5 = {G.near_samp, fog ? half_depth_v : depth_v, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet w2[6] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &e0},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &e1},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &e2},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 3, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &e3},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 4, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &e4},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 5, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &e5},
    };
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.den_pipe);
    rec_push(G.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.den_layout, 0, 6, w2);
    vkCmdPushConstants(cb, G.den_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc_den, pc_den);
    vkCmdDispatch(cb, (j->scene.width + 7) / 8, (j->scene.height + 7) / 8, 1);
    vk_prof_end(cb, &p_gd, 1);

    vk_texture_storage_written(j->scene.img);
    img_barrier(cb, j->scene.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, ALL, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    ex->recorded += 12;
    if (!G.logged) {
        G.logged = 1;
        static const char *const qn[5] = {"off", "low", "medium", "high", "ultra"};
        rt_log("vk_gtao: full-res XeGTAO active (%ux%u, quality=%s, strength=%.0f%%, radius=%.2fm, fog %s%s)",
               j->scene.width, j->scene.height, qn[s.quality], s.strength * 100.0f, s.radius,
               fog ? "kept" : "targets missing", s.debug ? ", DEBUG" : "");
    }
    plat_mutex_unlock(&G.lock);
}

void vk_gtao_release(void) {
    VkCtx *c = vk_ctx();
    if (!c || !G.tried) return;
    plat_mutex_lock(&G.lock);
    free_ao(c);
    if (G.main_pipe) vkDestroyPipeline(c->device, G.main_pipe, NULL), G.main_pipe = VK_NULL_HANDLE;
    if (G.den_pipe) vkDestroyPipeline(c->device, G.den_pipe, NULL), G.den_pipe = VK_NULL_HANDLE;
    if (G.near_samp) vkDestroySampler(c->device, G.near_samp, NULL), G.near_samp = VK_NULL_HANDLE;
    if (G.lin_samp) vkDestroySampler(c->device, G.lin_samp, NULL), G.lin_samp = VK_NULL_HANDLE;
    if (G.main_layout) vkDestroyPipelineLayout(c->device, G.main_layout, NULL), G.main_layout = VK_NULL_HANDLE;
    if (G.den_layout) vkDestroyPipelineLayout(c->device, G.den_layout, NULL), G.den_layout = VK_NULL_HANDLE;
    if (G.dsl) vkDestroyDescriptorSetLayout(c->device, G.dsl, NULL), G.dsl = VK_NULL_HANDLE;
    G.tried = G.ok = G.logged = 0;
    plat_mutex_unlock(&G.lock);
}
