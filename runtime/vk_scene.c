// Shared per-frame scene tracker, Hi-Z depth pyramid, pass classifier, and Phase 1.0 audit logger.
#include "vk_scene.h"
#include "vk_color_grade.h"
#include "vk_dof.h"
#include "vk_gtao.h"
#include "vk_hwrt.h"
#include "vk_msaa.h"
#include "vk_prof.h"
#include "vk_ssrt.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "cfg.h"
#include "hiz_depth_spv.h"
#include "host.h"
#include "platform/platform.h"
#include "vk_exec.h"

#define HIZ_MAX_LEVELS 5

static struct {
    int tried, ok;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline hiz_pipe;
    VkSampler sampler;
    VkImage hiz_img;
    VmaAllocation hiz_alloc;
    VkImageView hiz_full;
    VkImageView hiz_mip[HIZ_MAX_LEVELS];
    uint32_t hiz_w, hiz_h, hiz_levels;

    // Tracked frame targets (updated in replay / scan order)
    VkExecTarget scene, albedo, normal, obj_id, depth, hw_depth, sun, sky_cube;
    VkSceneCam cam;
    uint64_t c4;
    int pending;
    int cam_done;   // this frame's camera snapshot is taken (fill_job): a second job in the frame must not shift prev_*
    int after_tonemap;
    uint32_t tm_w, tm_h;

    // One-time Phase 1.0 audit flags
    int logged_gbuf, logged_light, logged_comp, logged_tm_draw, logged_shadow, logged_sky, logged_cam;
} S;

const VkSceneCam *vk_scene_camera(void) { return &S.cam; }

int vk_scene_needs_storage(void) {
    // Always request STORAGE_BIT on full-res B10G11R11 scene targets (checked against format features
    // in vk_texture.c) so live toggling of Photo-Mode DoF, GTAO, SSR/SSGI, and HWRT works without restart.
    return 1;
}

static int vk_scene_any_fx_active(void) {
    return vk_msaa_wanted() || vk_hwrt_wanted() || vk_gtao_wanted() || vk_ssrt_wanted() || vk_dof_wanted();
}

void vk_scene_mark_tonemap_done(uint32_t w, uint32_t h) {
    S.tm_w = w;
    S.tm_h = h;
    vk_hwrt_frame_reset();
    vk_msaa_frame_end();
    __atomic_store_n(&S.after_tonemap, 1, __ATOMIC_RELEASE);
}

int vk_scene_after_tonemap(uint32_t *w, uint32_t *h) {
    if (!__atomic_load_n(&S.after_tonemap, __ATOMIC_ACQUIRE)) return 0;
    if (w) *w = S.tm_w;
    if (h) *h = S.tm_h;
    return 1;
}

static int init_hiz(VkCtx *c) {
    S.tried = 1;
    S.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    VkDescriptorSetLayoutBinding b[2] = {
        {.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT}};
    VkDescriptorSetLayoutCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                           .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                           .bindingCount = 2, .pBindings = b};
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 16};
    VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &S.dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    VkSamplerCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST,
                              .minFilter = VK_FILTER_NEAREST, .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
                              .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = (float)HIZ_MAX_LEVELS};
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                   .codeSize = sizeof hiz_depth_spv, .pCode = hiz_depth_spv};
    VkShaderModule m = VK_NULL_HANDLE;
    if (!S.push || vkCreateDescriptorSetLayout(c->device, &dci, NULL, &S.dsl) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &li, NULL, &S.layout) != VK_SUCCESS ||
        vkCreateSampler(c->device, &si, NULL, &S.sampler) != VK_SUCCESS ||
        vkCreateShaderModule(c->device, &mi, NULL, &m) != VK_SUCCESS) {
        rt_log("vk_scene: Hi-Z pipeline init failed");
        return 0;
    }
    VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                      .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
                                      .layout = S.layout};
    VkResult r = vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, NULL, &S.hiz_pipe);
    vkDestroyShaderModule(c->device, m, NULL);
    if (r != VK_SUCCESS) {
        rt_log("vk_scene: Hi-Z compute pipeline creation failed (%d)", (int)r);
        return 0;
    }
    return S.ok = 1;
}

static void free_hiz(VkCtx *c) {
    if (S.hiz_full) vkDestroyImageView(c->device, S.hiz_full, NULL);
    for (int i = 0; i < HIZ_MAX_LEVELS; i++) {
        if (S.hiz_mip[i]) vkDestroyImageView(c->device, S.hiz_mip[i], NULL);
        S.hiz_mip[i] = VK_NULL_HANDLE;
    }
    if (S.hiz_img) vmaDestroyImage(c->vma, S.hiz_img, S.hiz_alloc);
    S.hiz_full = VK_NULL_HANDLE, S.hiz_img = VK_NULL_HANDLE;
    S.hiz_w = S.hiz_h = S.hiz_levels = 0;
}

static void defer_hiz(void) {
    vk_defer_view(S.hiz_full);
    for (int i = 0; i < HIZ_MAX_LEVELS; i++) {
        vk_defer_view(S.hiz_mip[i]);
        S.hiz_mip[i] = VK_NULL_HANDLE;
    }
    vk_defer_image(S.hiz_img, S.hiz_alloc);
    S.hiz_full = VK_NULL_HANDLE;
    S.hiz_img = VK_NULL_HANDLE;
    S.hiz_alloc = NULL;
    S.hiz_w = S.hiz_h = S.hiz_levels = 0;
}

static int ensure_hiz(VkCtx *c, uint32_t w, uint32_t h) {
    uint32_t hw = w > 1 ? w / 2 : 1, hh = h > 1 ? h / 2 : 1;
    if (S.hiz_img && S.hiz_w == hw && S.hiz_h == hh) return 1;
    uint32_t lv = 1, tw = hw, th = hh;
    while (lv < HIZ_MAX_LEVELS && (tw > 1 || th > 1)) {
        tw = tw > 1 ? tw / 2 : 1;
        th = th > 1 ? th / 2 : 1;
        lv++;
    }
    VkImage img = VK_NULL_HANDLE;
    VmaAllocation alloc = NULL;
    VkImageView full = VK_NULL_HANDLE;
    VkImageView mips[HIZ_MAX_LEVELS] = {0};
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                            .format = VK_FORMAT_R32_SFLOAT, .extent = {hw, hh, 1}, .mipLevels = lv, .arrayLayers = 1,
                            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ii, &ai, &img, &alloc, NULL) != VK_SUCCESS) return 0;
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R32_SFLOAT,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, lv, 0, 1}};
    if (vkCreateImageView(c->device, &vi, NULL, &full) != VK_SUCCESS) {
        vmaDestroyImage(c->vma, img, alloc);
        return 0;
    }
    for (uint32_t i = 0; i < lv; i++) {
        vi.subresourceRange.baseMipLevel = i;
        vi.subresourceRange.levelCount = 1;
        if (vkCreateImageView(c->device, &vi, NULL, &mips[i]) != VK_SUCCESS) {
            for (uint32_t j = 0; j < i; j++) vkDestroyImageView(c->device, mips[j], NULL);
            vkDestroyImageView(c->device, full, NULL);
            vmaDestroyImage(c->vma, img, alloc);
            return 0;
        }
    }
    if (S.hiz_img || S.hiz_full) defer_hiz();
    S.hiz_img = img;
    S.hiz_alloc = alloc;
    S.hiz_full = full;
    for (uint32_t i = 0; i < lv; i++) S.hiz_mip[i] = mips[i];
    S.hiz_w = hw, S.hiz_h = hh, S.hiz_levels = lv;
    return 1;
}

VkImageView vk_scene_hiz_view(uint32_t *w, uint32_t *h, uint32_t *levels) {
    if (!S.hiz_full) return VK_NULL_HANDLE;
    if (w) *w = S.hiz_w;
    if (h) *h = S.hiz_h;
    if (levels) *levels = S.hiz_levels;
    return S.hiz_full;
}

// Match TotK's G-buffer passes: BOTH 6-slot primary opaque passes (pass 0037/0038: Link/Zelda, cliffs, terrain,
// rocks, grass — slots 0=obj_id, 1=albedo, 3=normal+smoothness, 5=scene/emissive + D32F) AND 8-slot G-buffer passes
// (pass 0045/0051/0095..0098 — adds slot 7=R32F linear depth).
static int is_gbuffer(const VkExec *ex, const VkExecTarget **scene, const VkExecTarget **depth,
                      const VkExecTarget **albedo, const VkExecTarget **normal, const VkExecTarget **obj_id) {
    *scene = *depth = *albedo = *normal = *obj_id = NULL;
    if (ex->pass_noatt || ex->pass_w < 640 || ex->depth.format != VK_FORMAT_D32_SFLOAT || ex->depth.level ||
        ex->pass_ncolor < 6)
        return 0;
    for (uint32_t i = 0; i < ex->pass_ncolor && i < 8; i++) {
        const VkExecTarget *t = &ex->color[i];
        if (!t->image || t->level || t->width != ex->pass_w || t->height != ex->pass_h) continue;
        if (i == 0 && t->format == VK_FORMAT_R8G8B8A8_UNORM) *obj_id = t;
        else if (i == 1 && t->format == VK_FORMAT_R8G8B8A8_SRGB) *albedo = t;
        else if (i == 3 && t->format == VK_FORMAT_R8G8B8A8_UNORM) *normal = t;
        else if (t->format == VK_FORMAT_B10G11R11_UFLOAT_PACK32 && !*scene) *scene = t;
        else if (t->format == VK_FORMAT_R32_SFLOAT && !*depth) *depth = t;
    }
    // Require scene B10G11R11 + either R32F linear depth (8-slot) or albedo+normal (6-slot pass 0037/0038)
    if (!*scene || (!*depth && (!*albedo || !*normal))) return 0;
    if (!S.logged_gbuf && *depth) {
        S.logged_gbuf = 1;
        char buf[384];
        int o = snprintf(buf, sizeof buf, "vk_scene: audit G-buffer %ux%u ncolor=%u depth=%d:",
                         ex->pass_w, ex->pass_h, ex->pass_ncolor, (int)ex->depth.format);
        for (uint32_t i = 0; i < ex->pass_ncolor && i < 8 && o < (int)sizeof buf - 32; i++)
            o += snprintf(buf + o, sizeof buf - (size_t)o, " [%u]=fmt:%d", i, (int)ex->color[i].format);
        rt_log("%s", buf);
    }
    return 1;
}

// Match TotK's live 6-layer sky/environment cubemap passes (e.g., 16x16x6 / 32x32x6 / 64x64x6 B10G11R11 or RGBA16F).
static int is_sky_cube(const VkExec *ex) {
    if (ex->pass_noatt || ex->pass_ncolor != 1) return 0;
    const VkExecTarget *t = &ex->color[0];
    if (!t->image || !t->img || t->level || t->width < 16 || t->width > 128 || t->width != t->height) return 0;
    if (t->img->layers != 6) return 0;
    if (t->format != VK_FORMAT_B10G11R11_UFLOAT_PACK32 && t->format != VK_FORMAT_R16G16B16A16_SFLOAT) return 0;
    return 1;
}

static int is_lighting(const VkExec *ex) {
    const VkExecTarget *t = &ex->color[0];
    int ok = S.scene.image && ex->pass_ncolor == 8 && t->image && t->img && !t->level &&
             t->format == VK_FORMAT_R8G8B8A8_UNORM && ex->pass_w * 2 == S.scene.width && ex->pass_h * 2 == S.scene.height;
    if (ok && !S.logged_light) {
        S.logged_light = 1;
        rt_log("vk_scene: audit half-res lighting pass %ux%u (8 targets, [0]=fmt:%d)", ex->pass_w, ex->pass_h, (int)t->format);
    }
    return ok;
}

static int is_composite(const VkExec *ex) {
    int ok = S.scene.image && ex->pass_ncolor >= 1 && ex->color[0].image == S.scene.image && !ex->color[0].level &&
             ex->depth.format == VK_FORMAT_D16_UNORM && ex->pass_w == S.scene.width && ex->pass_h == S.scene.height;
    if (ok && !S.logged_comp) {
        S.logged_comp = 1;
        rt_log("vk_scene: audit lighting composite %ux%u scene_fmt=%d depth_fmt=%d",
               ex->pass_w, ex->pass_h, (int)ex->color[0].format, (int)ex->depth.format);
    }
    return ok;
}

static int is_shadow_cascade(const VkExec *ex) {
    int ok = !ex->pass_noatt && ex->pass_ncolor == 0 && ex->depth.image &&
             ex->depth.format == VK_FORMAT_D16_UNORM && ex->pass_w >= 256 && ex->pass_w == ex->pass_h;
    if (ok && !S.logged_shadow) {
        S.logged_shadow = 1;
        rt_log("vk_scene: audit shadow cascade pass %ux%u layers=%u depth_fmt=%d",
               ex->pass_w, ex->pass_h, ex->pass_layers, (int)ex->depth.format);
    }
    return ok;
}

VkScenePassKind vk_scene_classify_pass(const VkExec *ex) {
    const VkExecTarget *sc, *dp, *al, *nm, *oid;
    if (is_gbuffer(ex, &sc, &dp, &al, &nm, &oid)) return SCENE_PASS_GBUF;
    if (is_shadow_cascade(ex)) return SCENE_PASS_SHADOW;
    if (is_lighting(ex)) return SCENE_PASS_LIGHTING;
    if (is_composite(ex)) return SCENE_PASS_COMPOSITE;
    return SCENE_PASS_OTHER;
}

static int fill_job(VkExecJob *j);

int vk_scene_plan(const VkExec *ex, int pass, VkExecJob *j) {
    if (pass) {
        const VkExecTarget *sc, *dp, *al, *nm, *oid;
        const p_bind_buf *b = &ex->ubo[1][1];
        if (!b->addr || b->size != 0x940) b = &ex->ubo[0][1];
        if (b->addr && b->size == 0x940) S.c4 = b->addr;
        if (is_sky_cube(ex)) {
            S.sky_cube = ex->color[0];
            if (!S.logged_sky) {
                S.logged_sky = 1;
                rt_log("vk_scene: captured live sky cubemap (%ux%ux6 fmt=%d)",
                       S.sky_cube.width, S.sky_cube.height, (int)S.sky_cube.format);
            }
            return 0;
        }
        if (is_gbuffer(ex, &sc, &dp, &al, &nm, &oid)) {
            vk_color_alias_begin_frame();
            __atomic_store_n(&S.after_tonemap, 0, __ATOMIC_RELEASE);
            S.pending = 0;
            S.scene = *sc;
            S.hw_depth = ex->depth;
            if (dp) S.depth = *dp;
            if (al) S.albedo = *al;
            if (nm) S.normal = *nm;
            if (oid) S.obj_id = *oid;
            S.sun = (VkExecTarget){0};
            S.cam_done = 0;
            return 0;
        }
        // Catch standalone full-res R32F linearize pass right after 6-slot G-buffer pass 0037
        if (S.scene.image && ex->pass_ncolor == 1 && !ex->depth.image && ex->color[0].image &&
            ex->color[0].format == VK_FORMAT_R32_SFLOAT && ex->color[0].width == S.scene.width &&
            ex->color[0].height == S.scene.height && !ex->color[0].level) {
            S.depth = ex->color[0];
            return 0;
        }
        is_shadow_cascade(ex);
        if (is_lighting(ex)) {
            S.sun = ex->color[0];
            return 0;
        }
        if (is_composite(ex)) {
            S.pending = (S.c4 != 0 && S.depth.image != VK_NULL_HANDLE && vk_scene_any_fx_active());
            // Hardware RT shadows in the sunlight term (hwrt_sunlight): traced now, between the half-res lighting pass and
            // the composite that reads its sun visibility; pc[12] marks this job (vk_scene_exec). The effects after the
            // composite still run from the pending job.
            if (S.pending && S.sun.image && vk_hwrt_sunlight_wanted() && fill_job(j)) {
                j->pc[12] = 1.0f;
                return 1;
            }
            return 0;
        }
    }
    if (!S.pending) return 0;
    S.pending = 0;
    int ok = fill_job(j);
    S.cam_done = 0;   // the frame's last job: the next one takes a new camera even if no G-buffer pass is recognised
    return ok;
}

// A scene-effects job from the camera block of the frame (S.c4). The world-space camera (S.cam) moves on once per frame,
// at the first job, so its previous-frame copy stays last frame's when the frame has two jobs.
static int fill_job(VkExecJob *j) {
    const float *u = (const float *)(uintptr_t)S.c4;
    if (!u || !mem_guest_readable(S.c4, 0x940)) return 0;
    float lx = -u[44 * 4 + 0], ly = -u[44 * 4 + 1], lz = -u[44 * 4 + 2];
    float ll = sqrtf(lx * lx + ly * ly + lz * lz);
    float px = u[7 * 4 + 0], py = u[8 * 4 + 1], znear = u[14 * 4 + 0], zfar = u[14 * 4 + 1];
    if (!(px > 0) || !(py > 0) || !(zfar > 1)) return 0;
    if (!(ll > 1e-6f)) lx = 0, ly = 1, lz = 0, ll = 1;
    float sv[3] = {lx / ll, ly / ll, lz / ll};

    // Update world-space camera snapshot (c4 rows 0..2 = View 3x4, rows 3..6 = VP 4x4, rows 7..10 = Proj 4x4)
    if (!S.cam_done) {
        S.cam_done = 1;
        if (S.cam.valid) {
            memcpy(S.cam.prev_vp, S.cam.vp, sizeof S.cam.prev_vp);
            memcpy(S.cam.prev_cam_world, S.cam.cam_world, sizeof S.cam.prev_cam_world);
            S.cam.prev_valid = 1;
        }
        memcpy(S.cam.view, u + 0, 12 * sizeof(float));
        memcpy(S.cam.vp,   u + 12, 16 * sizeof(float));
        memcpy(S.cam.proj, u + 28, 16 * sizeof(float));
        // Exact camera world position: cam_world = -R^T * t
        S.cam.cam_world[0] = -(u[0] * u[3] + u[4] * u[7] + u[8]  * u[11]);
        S.cam.cam_world[1] = -(u[1] * u[3] + u[5] * u[7] + u[9]  * u[11]);
        S.cam.cam_world[2] = -(u[2] * u[3] + u[6] * u[7] + u[10] * u[11]);
        // World forward = R^T * (0, 0, -1) = -row2(R)
        S.cam.cam_fwd[0] = -u[8];
        S.cam.cam_fwd[1] = -u[9];
        S.cam.cam_fwd[2] = -u[10];
        // World-space sun direction = R^T * sun_view
        S.cam.sun_view[0] = sv[0]; S.cam.sun_view[1] = sv[1]; S.cam.sun_view[2] = sv[2];
        float swx = u[0] * sv[0] + u[4] * sv[1] + u[8]  * sv[2];
        float swy = u[1] * sv[0] + u[5] * sv[1] + u[9]  * sv[2];
        float swz = u[2] * sv[0] + u[6] * sv[1] + u[10] * sv[2];
        float swl = sqrtf(swx * swx + swy * swy + swz * swz);
        if (swl > 1e-6f) swx /= swl, swy /= swl, swz /= swl;
        S.cam.sun_world[0] = swx; S.cam.sun_world[1] = swy; S.cam.sun_world[2] = swz;
        S.cam.px = px; S.cam.py = py; S.cam.znear = znear > 0.001f ? znear : 0.1f; S.cam.zfar = zfar;
        S.cam.valid = 1;
        if (!S.logged_cam && fabsf(S.cam.cam_world[0]) + fabsf(S.cam.cam_world[2]) > 1.0f) {
            S.logged_cam = 1;
            rt_log("vk_scene: world camera locked (pos=%.1f %.1f %.1f, fwd=%.2f %.2f %.2f, sun_w=%.2f %.2f %.2f)",
                   S.cam.cam_world[0], S.cam.cam_world[1], S.cam.cam_world[2],
                   S.cam.cam_fwd[0], S.cam.cam_fwd[1], S.cam.cam_fwd[2],
                   S.cam.sun_world[0], S.cam.sun_world[1], S.cam.sun_world[2]);
        }
    }

    float w = (float)S.scene.width, h = (float)S.scene.height;
    memset(j, 0, sizeof *j);
    j->kind = VK_JOB_SCENE_FX;
    j->scene = S.scene;
    j->depth = S.depth;
    j->hw_depth = S.hw_depth;
    j->sun = S.sun;
    j->albedo = S.albedo;
    j->normal = S.normal;
    j->obj_id = S.obj_id;
    j->sky_cube = S.sky_cube;
    j->pc[0] = px;      j->pc[1] = py;      j->pc[2] = zfar;   j->pc[3] = 0.0f;
    j->pc[4] = sv[0];   j->pc[5] = sv[1];   j->pc[6] = sv[2];  j->pc[7] = 0.0f;
    j->pc[8] = w;       j->pc[9] = h;       j->pc[10] = 1.0f / w; j->pc[11] = 1.0f / h;
    return 1;
}

static void hiz_barrier(VkCommandBuffer cb, VkImage img, VkImageLayout old_l, VkImageLayout new_l,
                        uint32_t mip, uint32_t count, VkPipelineStageFlags2 ss, VkAccessFlags2 sa,
                        VkPipelineStageFlags2 ds, VkAccessFlags2 da) {
    VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                               .srcStageMask = ss, .srcAccessMask = sa,
                               .dstStageMask = ds, .dstAccessMask = da,
                               .oldLayout = old_l, .newLayout = new_l,
                               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .image = img,
                               .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, mip, count, 0, 1}};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1,
                          .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &d);
}

static void build_hiz(VkExec *ex, const VkExecTarget *depth) {
    VkCtx *c = vk_ctx();
    if (!S.tried) init_hiz(c);
    if (!S.ok || !depth->img || !ensure_hiz(c, depth->width, depth->height)) return;
    VkImageView src0 = vk_exec_target_view(depth->img, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D,
                                           VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    if (!src0) return;
    VkCommandBuffer cb = ex->cb;
    VkProfSpan p_hiz = vk_prof_begin(cb, PROF_SCENE_HIZ);
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    hiz_barrier(cb, S.hiz_img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0, S.hiz_levels,
                ALL, 0, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, S.hiz_pipe);
    uint32_t sw = depth->width, sh = depth->height;
    for (uint32_t lv = 0; lv < S.hiz_levels; lv++) {
        uint32_t dw = sw > 1 ? sw / 2 : 1, dh = sh > 1 ? sh / 2 : 1;
        VkDescriptorImageInfo si = {S.sampler, lv == 0 ? src0 : S.hiz_mip[lv - 1], VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo di = {VK_NULL_HANDLE, S.hiz_mip[lv], VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet w[2] = {
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1,
             .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &si},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1,
             .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &di}};
        rec_push(S.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, S.layout, 0, 2, w);
        int32_t pc[4] = {(int32_t)sw, (int32_t)sh, (int32_t)dw, (int32_t)dh};
        vkCmdPushConstants(cb, S.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
        vkCmdDispatch(cb, (dw + 7) / 8, (dh + 7) / 8, 1);
        hiz_barrier(cb, S.hiz_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, lv, 1,
                    CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        sw = dw, sh = dh;
    }
    vk_prof_end(cb, &p_hiz, S.hiz_levels);
    ex->recorded += (int)(S.hiz_levels * 4 + 2);
}

void vk_scene_exec(VkExec *ex, const VkExecJob *j) {
    if (!j || j->kind != VK_JOB_SCENE_FX) return;
    vk_exec_barrier(ex);
    if (j->pc[12] > 0.5f) {   // before the lighting composite: only the RT shadows' trace into the sunlight term
        vk_hwrt_sunlight(ex, j);
        vk_exec_draw_new_cb(ex);
        return;
    }
    int need_hiz = vk_gtao_wanted() || vk_ssrt_wanted();
    if (need_hiz) build_hiz(ex, &j->depth);
    // Scene-stage compute passes (in order, pre-tonemap linear HDR):
    //   0. Hardware MSAA Layer C deferred silhouette coverage resolve (Phase 7)
    //   1. Tier 2 Experimental HWRT Sun Shadows & Hardware RTAO (Milestone 6)
    //   2. XeGTAO (Milestone 3)
    //   3. Tier 1 Hi-Z SSR + SSGI (Milestone 5)
    //   4. Photo-Mode Bokeh DoF (Milestone 2)
    vk_msaa_lit_edge_exec(ex, j);
    vk_hwrt_exec(ex, j);
    vk_gtao_exec(ex, j);
    vk_ssrt_exec(ex, j);
    vk_dof_exec(ex, j);
    vk_exec_draw_new_cb(ex);
}

void vk_scene_pass_begin(VkExec *ex) {
    VkExecJob j;
    if (!ex->chunked && vk_scene_plan(ex, 1, &j)) vk_scene_exec(ex, &j);
}

void vk_scene_flush(VkExec *ex) {
    vk_msaa_flush(ex);
    VkExecJob j;
    if (!ex->chunked && S.pending && vk_scene_plan(ex, 0, &j)) vk_scene_exec(ex, &j);
}

// ---- Phase 1.0 Audit (read-only diagnostics for Colour Grading Plan C)

enum { SPV_OP_NAME = 5, SPV_OP_TYPE_FLOAT = 22, SPV_OP_CONSTANT = 43 };
static int spv_name_is(const uint32_t *a, uint32_t len, const char *s) {
    size_t n = strlen(s);
    return (len - 2) * 4 >= n + 1 && !memcmp(a + 1, s, n + 1);
}

void vk_scene_audit_shader(const uint32_t *w, uint64_t n, int *is_tonemap_out) {
    if (is_tonemap_out) *is_tonemap_out = 0;
    if (!w || n < 5) return;
    static const float want[4] = {0.298900008f, -1.44269502f, 0.666666687f, 10000.0f};
    static const char *const names[5] = {"support_buffer", "fp_t_tcb_8", "fp_t_tcb_A", "fp_c1", "fp_c3"};
    uint32_t f32 = 0, c_found = 0, n_found = 0;
    for (uint64_t i = 5; i < n;) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
        if (!len || i + len > n) return;
        const uint32_t *a = w + i + 1;
        if (op == SPV_OP_TYPE_FLOAT && len == 3 && a[1] == 32) f32 = a[0];
        else if (op == SPV_OP_CONSTANT && len == 4 && f32 && a[0] == f32) {
            float f;
            memcpy(&f, &a[2], 4);
            for (int k = 0; k < 4; k++) if (f == want[k]) c_found |= 1u << k;
        } else if (op == SPV_OP_NAME && len >= 3) {
            for (int k = 0; k < 5; k++) if (spv_name_is(a, len, names[k])) n_found |= 1u << k;
        }
        i += len;
    }
    if (c_found == 15 && n_found == 31) {
        if (is_tonemap_out) *is_tonemap_out = 1;
        static volatile int32_t tm_matches;
        int32_t cnt = plat_inc32(&tm_matches);
        if (cnt <= 4) rt_log("vk_scene: audit tonemap shader matched in SDR/HDR (#%d)", cnt);
    }
}

void vk_scene_audit_tonemap_draw(const VkExec *ex, const GfxShader *fs) {
    if (!fs || S.logged_tm_draw || !gfx_shader_is_tonemap(fs)) return;
    S.logged_tm_draw = 1;
    const VkExecTarget *t = &ex->color[0];
    rt_log("vk_scene: audit tonemap draw -> target %ux%u fmt=%d nvn_fmt=%#x ncolor=%u depth_fmt=%d",
           t->width, t->height, (int)t->format, (unsigned)t->nvn_format, ex->pass_ncolor, (int)ex->depth.format);
}

void vk_scene_audit_swapchain_formats(const VkSurfaceFormatKHR *fmts, uint32_t n) {
    static int logged;
    if (logged) return;
    logged = 1;
    int has_10bit_sdr = 0, has_hdr10 = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (fmts[i].format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 &&
            fmts[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) has_10bit_sdr = 1;
        if (fmts[i].format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 &&
            fmts[i].colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT) has_hdr10 = 1;
    }
    rt_log("vk_scene: audit swapchain surface (%u formats): 10bit_sdr(A2B10G10R10+SRGB)=%d hdr10=%d",
           n, has_10bit_sdr, has_hdr10);
}

void vk_scene_release(void) {
    vk_prof_release();
    vk_msaa_release();
    vk_hwrt_release();
    vk_ssrt_release();
    vk_gtao_release();
    vk_dof_release();
    VkCtx *c = vk_ctx();
    if (!c || !S.tried) return;
    free_hiz(c);
    if (S.hiz_pipe) vkDestroyPipeline(c->device, S.hiz_pipe, NULL);
    if (S.sampler) vkDestroySampler(c->device, S.sampler, NULL);
    if (S.layout) vkDestroyPipelineLayout(c->device, S.layout, NULL);
    if (S.dsl) vkDestroyDescriptorSetLayout(c->device, S.dsl, NULL);
    memset(&S, 0, sizeof S);
}
