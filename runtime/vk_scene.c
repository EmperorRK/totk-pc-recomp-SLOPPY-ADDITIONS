// Shared per-frame scene tracker, Hi-Z depth pyramid, pass classifier, and Phase 1.0 audit logger.
#include "vk_cfx.h"
#include "vk_scene.h"
#include "vk_color_grade.h"
#include "vk_distfade.h"
#include "vk_dof.h"
#include "vk_eyelight.h"
#include "vk_gtao.h"
#include "vk_hwrt.h"
#include "vk_msaa.h"
#include "vk_particles.h"
#include "vk_prof.h"
#include "vk_pad_photo.h"
#include "vk_map_fog.h"
#include "vk_inv_bg.h"
#include "vk_rain_lens.h"
#include "vk_ssrt.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "cfg.h"
#include "hiz_depth_spv.h"
#include "host.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "vk_exec.h"
#include "vk_frame.h"
#include "vk_gamelights.h"
#include "vk_pass.h"
#include "vk_beams.h"
#include "vk_exposure.h"
#include "vk_mblur.h"
#include "vk_outline.h"
#include "scene_motion.h"
#include "true_pause.h"
#include "vk_post.h"
#include "vk_shafts.h"
#include "vk_water.h"
#include "vk_game_ao.h"
#include "vk_wet.h"
#include "vk_skycolor.h"
#include "vk_vfog.h"
#include "vk_taa.h"
#include "vk_wlight.h"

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
    int depth_new;                     // the linear depth was written for the scene being drawn (vk_scene_plan)
    int composited;                    // a composite pass ran since the last G-buffer pass
    int logged_old_depth;
    VkExecTarget amb, lamps;           // VkExecJob.amb and .lamps of this frame
    VkExecTarget fog_in, fog_t, half_depth;   // VkExecJob.fog_in, .fog_t and .half_depth of this frame
    VkExecTarget interior;             // VkExecJob.interior of this frame
    int vols;                          // the light volumes after this frame's lighting pass have begun
    int lit;                           // a lighting pass ran and its composite has not started yet
    uint64_t sky_kept;                 // the last frame sky_cube was fresh, or held by a pause that began while it was
    uint64_t sky_frame;                // the frame (gfx_counters.frames) sky_cube was last rendered in
    VkExecTarget shadow;               // the shadow cascades' depth array, and the frame it was last rendered in
    uint64_t shadow_frame;
    VkSceneCam cam;
    uint64_t c4, c9;   // the camera and light blocks of the scene's lighting passes (vk_frame.h), guest addresses
    uint64_t c13;      // the environment block of the same passes
    int pending;
    int cam_done;       // this frame's camera snapshot is taken (take_camera): a frame's second job keeps prev_*
    uint64_t late_c4;   // sun shafts or motion blur are due at this frame's bloom start: the scene's c4
                        // (vk_scene_plan); 0: not due
    float reproj[16];   // VkExecJob.reproj as the scene effects' plan worked it out, kept for the late job
    uint64_t reproj_frame;   // the frame (gfx_counters.frames) it belongs to
    int reproj_near;         // 1: the camera of the scene before was close to this one's (no cut, no warp)
    int after_tonemap;
    int world_this_frame;  // a shadow cascade past the first since the last present: a menu's character view has one shadow map alone
    int gbuf_this_frame;   // a G-buffer pass since the last present (vk_scene_plan): the world was drawn
    uint32_t tm_w, tm_h;

    // One-time Phase 1.0 audit flags
    int logged_gbuf, logged_light, logged_comp, logged_tm_draw, logged_shadow, logged_sky, logged_cam;
} S;

const VkSceneCam *vk_scene_camera(void) { return &S.cam; }

// The camera for the overlay, which is drawn by another thread: a copy taken with take_camera while it is asked for
static PlatMutex shared_lock = PLAT_MUTEX_INIT;
static VkSceneCam shared_cam;
static uint64_t shared_at, shared_asked;
static int camera_shared(void) {
    uint64_t at = __atomic_load_n(&shared_asked, __ATOMIC_RELAXED);
    return at && plat_now_ns() - at < 1000000000ull;
}

int vk_scene_camera_share(VkSceneCam *out) {
    uint64_t now = plat_now_ns();
    __atomic_store_n(&shared_asked, now, __ATOMIC_RELAXED);
    plat_mutex_lock(&shared_lock);
    int ok = shared_cam.valid && now < shared_at + 200000000ull;
    *out = shared_cam;
    plat_mutex_unlock(&shared_lock);
    return ok;
}

int vk_scene_needs_storage(void) {
    // Always request STORAGE_BIT on full-res B10G11R11 scene targets (checked against format features
    // in vk_texture.c) so live toggling of Photo-Mode DoF, GTAO, SSR/SSGI, and HWRT works without restart.
    return 1;
}

static int vk_scene_any_fx_active(void);   // any row of stages (below) on
static int vk_scene_any_late_active(void); // any row of late (below) on

void vk_scene_mark_tonemap_done(uint32_t w, uint32_t h) {
    S.tm_w = w;
    S.tm_h = h;
    if (vk_scene_world_tonemap(w, h)) vk_hwrt_world_frame_end();
    vk_hwrt_frame_reset(w, h);
    vk_msaa_frame_end();
    __atomic_store_n(&S.after_tonemap, 1, __ATOMIC_RELEASE);
}

// The game's menus tonemap too (the inventory a 1920x1080 picture and its item previews at about 216x216) in frames
// that draw no world.
int vk_scene_world_tonemap(uint32_t w, uint32_t h) {
    return __atomic_load_n(&S.gbuf_this_frame, __ATOMIC_ACQUIRE) && w && w == S.scene.width && h == S.scene.height;
}

// Where the game's tonemap also scales the scene to the output (1.4.3 with DLSS below native, vk_dlaa.c), its target has
// the output's size.
int vk_scene_world_picture(uint32_t w, uint32_t h) {
    unsigned out[2], scene[2];
    res_sizes(out, scene);
    return vk_scene_world_tonemap(w, h) ||
           (__atomic_load_n(&S.gbuf_this_frame, __ATOMIC_ACQUIRE) && w && w == out[0] && h == out[1]);
}

int vk_scene_linear_depth(VkExecTarget *depth, float *znear, float *zfar) {
    if (!S.cam.valid || !S.depth.tex) return 0;
    *depth = S.depth;
    // the plan may have kept it a submission ago: the image the texture has now
    if (!(depth->img = vk_texture_get(depth->tex))) return 0;
    depth->image = depth->img->image;
    *znear = vk_depth_near(S.cam.znear), *zfar = S.cam.zfar;
    return 1;
}

void vk_scene_present(void) {
    __atomic_store_n(&S.gbuf_this_frame, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&S.world_this_frame, 0, __ATOMIC_RELEASE);
}

// The depth of a menu's character view, as its tonemap to w x h draws: the inventory's Link or item, over the world the menu
// froze. 0 in a frame that draws the world. Its G-buffer does not tell the two apart (1.4.3 gives its inventory the linear
// depth and the eight-slot pass too); its shadows do.
int vk_scene_figure_depth(uint32_t w, uint32_t h, VkExecTarget *depth) {
    if (!vk_scene_world_tonemap(w, h) || __atomic_load_n(&S.world_this_frame, __ATOMIC_ACQUIRE) || !S.hw_depth.tex) return 0;
    *depth = S.hw_depth;
    if (!(depth->img = vk_texture_get(depth->tex)) || depth->width != w || depth->height != h) return 0;
    depth->image = depth->img->image;
    return 1;
}

// Why vk_scene_figure_depth said no, for the log
void vk_scene_figure_why(uint32_t w, uint32_t h, char *out, size_t n) {
    snprintf(out, n, "tonemap %ux%u, scene %ux%u, depth %ux%u format %d, G-buffer this frame %d, world this frame %d", w, h,
             S.scene.width, S.scene.height, S.hw_depth.width, S.hw_depth.height, (int)S.hw_depth.format,
             __atomic_load_n(&S.gbuf_this_frame, __ATOMIC_ACQUIRE), __atomic_load_n(&S.world_this_frame, __ATOMIC_ACQUIRE));
}

// The tonemap mark's draw hook (vk_pass.c): the game's tonemap draw ends the scene (vk_scene_mark_tonemap_done).
int vk_scene_tonemap_draw(VkExec *ex, VkFxDraw *d) {
    if (!d->has_fs || !d->fs) return 0;
    vk_scene_audit_tonemap_draw(ex, d->fs);
    if (gfx_shader_is_tonemap(d->fs) && ex->pass_ncolor >= 1 && ex->color[0].img)
        vk_scene_mark_tonemap_done(ex->color[0].width, ex->color[0].height);
    return 0;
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

// TotK's G-buffer passes (vk_pass_gbuffer): both six-slot primary opaque passes (Link and Zelda, cliffs, terrain,
// rocks, grass: slots 0 object id, 1 albedo, 3 normal and smoothness, a B10G11R11 scene colour, D32F) and eight-slot
// passes, which add an R32F linear depth. The scene colour and either the linear depth or albedo and normal.
static int is_gbuffer(const VkExec *ex, VkPassGbuf *g) {
    if (ex->pass_ncolor < 6 || !vk_pass_gbuffer(ex, g)) return 0;
    if (!g->scene || (!g->lin_depth && (!g->albedo || !g->normal))) return 0;
    if (!S.logged_gbuf && g->lin_depth) {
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

static int is_lighting(const VkExec *ex) {
    int ok = vk_pass_is_lighting(ex, &S.scene);
    if (ok && !S.logged_light) {
        S.logged_light = 1;
        rt_log("vk_scene: audit half-res lighting pass %ux%u (8 targets, fmt %d %d %d %d %d %d %d %d)", ex->pass_w,
               ex->pass_h, (int)ex->color[0].format, (int)ex->color[1].format, (int)ex->color[2].format,
               (int)ex->color[3].format, (int)ex->color[4].format, (int)ex->color[5].format,
               (int)ex->color[6].format, (int)ex->color[7].format);
    }
    return ok;
}

static int is_composite(const VkExec *ex) {
    int ok = vk_pass_is_composite(ex, &S.scene);
    if (ok && !S.logged_comp) {
        S.logged_comp = 1;
        rt_log("vk_scene: audit lighting composite %ux%u scene_fmt=%d depth_fmt=%d",
               ex->pass_w, ex->pass_h, (int)ex->color[0].format, (int)ex->depth.format);
    }
    return ok;
}

static int is_shadow_cascade(const VkExec *ex) {
    int ok = vk_pass_is_shadow_cascade(ex);
    if (ok && !S.logged_shadow) {
        S.logged_shadow = 1;
        rt_log("vk_scene: audit shadow cascade pass %ux%u layers=%u depth_fmt=%d",
               ex->pass_w, ex->pass_h, ex->pass_layers, (int)ex->depth.format);
    }
    return ok;
}

VkScenePassKind vk_scene_classify_pass(const VkExec *ex) {
    VkPassGbuf g;
    if (is_gbuffer(ex, &g)) return SCENE_PASS_GBUF;
    if (is_shadow_cascade(ex)) return SCENE_PASS_SHADOW;
    if (is_lighting(ex)) return SCENE_PASS_LIGHTING;
    if (is_composite(ex)) return SCENE_PASS_COMPOSITE;
    return SCENE_PASS_OTHER;
}

static int fill_job(VkExecJob *j);

// The game's environment cube for a job. The game renders it again every few frames while the world moves and not at all in
// a pause, in which the free camera can still fly. One last rendered more than a few frames ago may be freed by now (a
// loading screen), so in a pause it is held only while its texture still names the image seen before the pause.
static void give_cube(VkExecJob *j, uint64_t now, int hold) {
    if (!S.sky_cube.img) return;
    if (now - S.sky_frame <= 3) {
        j->sky_cube = S.sky_cube;
        S.sky_kept = now;
    } else if (now - S.sky_kept <= 3 && true_pause_active()) {
        const VkTexImage *cube = vk_texture_get(S.sky_cube.tex);
        if (!cube || cube->image != S.sky_cube.image) return;
        S.sky_kept = now;
        if (hold) j->sky_held = S.sky_cube, j->sky_held.img = cube;
    }
}

int vk_scene_plan(const VkExec *ex, int pass, VkExecJob *j) {
    if (pass) {
        VkPassGbuf g;
        const p_bind_buf *b = &ex->ubo[1][1];
        if (!b->addr || b->size != 0x940) b = &ex->ubo[0][1];
        if (b->addr && b->size == VK_C4_BYTES) S.c4 = b->addr;
        const p_bind_buf *l = &ex->ubo[1][6];
        if (l->addr && l->size == VK_C9_BYTES) S.c9 = l->addr;
        const p_bind_buf *e = &ex->ubo[1][10];
        if (e->addr && e->size == vk_frame_env_bytes()) S.c13 = e->addr;
        if (vk_pass_is_sky_cube(ex)) {
            // The environment cube: each frame the game filters two faces of a 64x64 cube with a mip chain from its
            // probe of the surroundings (terrain, walls and sky around the camera; all six faces are new every three
            // frames). The other cubes it renders are not this one (vk_pass.c vk_pass_is_sky_cube).
            S.sky_cube = ex->color[0];
            S.sky_frame = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
            if (!S.logged_sky) {
                S.logged_sky = 1;
                rt_log("vk_scene: the game's environment cube found (%ux%ux6, %u levels, fmt=%d)", S.sky_cube.width,
                       S.sky_cube.height, S.sky_cube.img->levels, (int)S.sky_cube.format);
            }
            return 0;
        }
        if (is_gbuffer(ex, &g)) {
            int due = vk_exec_alias_due(ex);   // a new scene: the colour grade's stand-in for the last one ends
            if (due) {
                memset(j, 0, sizeof *j);
                j->kind = VK_JOB_COLOR_ALIAS_RESET;
            }
            __atomic_store_n(&S.after_tonemap, 0, __ATOMIC_RELEASE);
            S.pending = 0;
            S.late_c4 = 0;
            S.scene = *g.scene;
            __atomic_store_n(&S.gbuf_this_frame, 1, __ATOMIC_RELEASE);
            S.hw_depth = ex->depth;
            // The first G-buffer pass after a composite starts another scene, which has no linear depth yet
            if (S.composited) S.composited = S.depth_new = 0;
            if (g.lin_depth) {
                S.depth = *g.lin_depth, S.depth_new = 1;
                vk_hwrt_note_depth(ex->pass_w, ex->pass_h, (uint64_t)(uintptr_t)S.depth.image);
            }
            if (g.albedo) S.albedo = *g.albedo;
            // An eight-slot G-buffer pass can omit slot 3. Never reuse another pass's material.
            S.normal = g.normal ? *g.normal : (VkExecTarget){0};
            if (g.obj_id) S.obj_id = *g.obj_id;
            S.sun = S.amb = S.fog_in = S.fog_t = S.half_depth = (VkExecTarget){0};
            // The game can draw more of the G-buffer after its lighting pass and then light again (two lighting
            // passes in a frame; seen with the free camera inside a house). The lamp image and the interior mask
            // are drawn once, before the first lighting pass, and stay those of the frame.
            if (!S.lit) S.lamps = S.interior = (VkExecTarget){0};
            S.cam_done = 0;
            return due;
        }
        // The standalone full-size R32F linearise pass right after a six-slot G-buffer pass
        if (vk_pass_is_linear_depth(ex, &S.scene)) {
            S.depth = ex->color[0];
            S.depth_new = 1;
            vk_hwrt_note_depth(ex->pass_w, ex->pass_h, (uint64_t)(uintptr_t)S.depth.image);
            return 0;
        }
        if (is_shadow_cascade(ex)) {   // four passes a frame, a layer of one image each
            if (ex->depth.base_layer) __atomic_store_n(&S.world_this_frame, 1, __ATOMIC_RELEASE);
            S.shadow = ex->depth;
            S.shadow_frame = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
        }
        if (vk_pass_is_lamp_light(ex, &S.scene)) {
            S.lamps = ex->color[1];
            return 0;
        }
        // Before the lighting pass only: other passes of this shape follow it
        if (!S.lit && vk_pass_is_interior_mask(ex, &S.scene)) {
            S.interior = ex->color[0];
            return 0;
        }
        if (is_lighting(ex)) {
            S.lit = 1;
            S.vols = 0;
            S.sun = ex->color[0];
            // Layer 0 of the third target: the ambient light and the game's own lights (hwrt_skylight.frag)
            const VkExecTarget *a = &ex->color[2];
            S.amb = a->image && a->img && !a->level && a->format == VK_FORMAT_B10G11R11_UFLOAT_PACK32 ? *a
                                                                                                    : (VkExecTarget){0};
            // The fog of the composite (read from a frame dump, 2026-12-25: the composite's textures 0x2a, 0x2c
            // and 0x12 are these targets): it writes surface light * fog_t.a + fog_in, the same as cel_off.glsl
            // main. Ambient occlusion keeps the fog's own light with them (gtao_denoise.comp).
            const VkExecTarget *fi = &ex->color[1], *ft = &ex->color[4], *hd = &ex->color[7];
            int fog_ok = fi->image && fi->img && !fi->level && fi->format == VK_FORMAT_B10G11R11_UFLOAT_PACK32 &&
                         ft->image && ft->img && !ft->level && ft->format == VK_FORMAT_R8G8B8A8_UNORM &&
                         hd->image && hd->img && !hd->level && hd->format == VK_FORMAT_R32_SFLOAT;
            S.fog_in = fog_ok ? *fi : (VkExecTarget){0};
            S.fog_t = fog_ok ? *ft : (VkExecTarget){0};
            S.half_depth = fog_ok ? *hd : (VkExecTarget){0};
            return 0;
        }
        // The lights near the camera are blended straight into the ambient target after the lighting pass. What they
        // add is told apart from the rest by a copy made before the first of them (hwrt_added.comp).
        if (S.lit && !S.vols && vk_pass_is_light_volumes(ex, &S.amb)) {
            S.vols = 1;
            if (!vk_hwrt_lamps_wanted()) return 0;
            memset(j, 0, sizeof *j);
            j->kind = VK_JOB_SCENE_LAMPS;
            j->scene = S.scene;
            j->depth = S.depth;
            j->amb = S.amb;
            return 1;
        }
        if (is_composite(ex)) {
            S.lit = 0;
            // The effects read the linear depth, so it must be this scene's. The inventory draws its character into
            // the world's scene image, at the same size, with six-slot G-buffer passes alone and no linear depth,
            // then lights and composites it, every menu frame, over the world frame the menu froze. The depth kept
            // here is still that frame's: ambient occlusion multiplied the frozen frame's occlusion into the image
            // once per menu frame, darkening and banding the backdrop around the player (issue #388). A world frame
            // writes its linear depth before its first composite pass. More composite passes can follow without a
            // G-buffer pass in between (13 in a frame at night in Hateno Village, with many lamps); they belong to
            // the same scene and keep its depth, or the last of them would turn the frame's effects off.
            int own_depth = S.depth.image != VK_NULL_HANDLE && S.depth_new;
            if (!own_depth && S.depth.image && !S.logged_old_depth) {
                S.logged_old_depth = 1;
                rt_log("vk_scene: a %ux%u scene without a linear depth of its own (a menu's character view): no scene "
                       "effects on it", S.scene.width, S.scene.height);
            }
            S.composited = 1;
            // Motion blur, the enemy health display and the depth effects need the camera the plan below keeps, so they ask for that plan too
            S.pending = (S.c4 != 0 && own_depth &&
                         (vk_scene_any_fx_active() || vk_mblur_wanted() || camera_shared() ||
                          vk_post_depth_wanted()));
            S.late_c4 = own_depth && vk_scene_any_late_active() ? S.c4 : 0;
            // Ray-traced sun shadows in the sunlight term and sky visibility in the ambient light (vk_hwrt.c
            // vk_hwrt_sunlight): traced now, between the half-size lighting pass and this composite, which reads
            // what that pass wrote. The effects after the composite still run from the pending job.
            if (S.pending && S.sun.image && vk_hwrt_sunlight_wanted() && fill_job(j)) {
                j->kind = VK_JOB_SCENE_SUN;
                // The lamps' draws lie behind: they come after the lighting pass
                j->gamelights = vk_hwrt_game_lights_wanted() ? (uint8_t)vk_gamelights_plan(&j->fr, 1) : 0;
                return 1;
            }
            return 0;
        }
        // The sun shafts and the motion blur wait for the sky, the clouds and the transparents the game draws after
        // the composite: they run where its bloom chain starts, with the camera of the composite (a later pass may
        // bind another c4).
        if (S.late_c4 && !S.pending && vk_pass_is_bloom_start(ex, S.scene.width)) {
            uint64_t c4 = S.late_c4;
            S.late_c4 = 0;
            VkFrame fr;
            if (!vk_frame_read(c4, S.c9, &fr)) return 0;
            memset(j, 0, sizeof *j);
            j->kind = VK_JOB_SCENE_LATE;
            j->fr = fr;
            j->scene = S.scene;
            j->depth = S.depth;
            j->obj_id = S.obj_id;
            j->gamelights = (uint8_t)vk_gamelights_plan(&fr, 0);
            // This frame's shadow cascades and the environment cube
            uint64_t now = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
            if (S.shadow.img && S.shadow_frame == now) j->shadow = S.shadow;
            give_cube(j, now, vk_vfog_wanted());
            // The motion blur's line: this scene's reprojection, when the scene before it was seen from nearby
            if (S.reproj_near && S.reproj_frame == __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED)) {
                memcpy(j->reproj, S.reproj, sizeof j->reproj);
                j->reproj_ok = 1;
            }
            j->interior = S.interior;
            vk_particles_plan(j);
            return 1;
        }
    }
    if (!S.pending) return 0;
    S.pending = 0;
    int ok = fill_job(j);
    S.cam_done = 0;   // the frame's last job: the next one takes a new camera even without a G-buffer pass
    return ok && vk_scene_any_fx_active();   // asked for by the motion blur or the depth effects alone: the camera is kept, no job is due
}

// The frame's camera, taken once a frame at its first job, so that the copy of the frame before stays that frame's
// when a frame has two jobs (the sunlight job before the composite and the effects after it).
static void take_camera(const VkFrame *fr) {
    // The camera snapshot the ray tracing and the history effects read (vk_scene_camera)
    if (S.cam.valid) {
        memcpy(S.cam.prev_vp, S.cam.vp, sizeof S.cam.prev_vp);
        memcpy(S.cam.prev_cam_world, S.cam.cam_world, sizeof S.cam.prev_cam_world);
        S.cam.prev_valid = 1;
    }
    memcpy(S.cam.view, fr->view, sizeof S.cam.view);
    memcpy(S.cam.vp, fr->view_proj, sizeof S.cam.vp);
    memcpy(S.cam.proj, fr->proj, sizeof S.cam.proj);
    memcpy(S.cam.cam_world, fr->cam_world, sizeof S.cam.cam_world);
    memcpy(S.cam.cam_fwd, fr->cam_fwd, sizeof S.cam.cam_fwd);
    memcpy(S.cam.sun_view, fr->sun_view, sizeof S.cam.sun_view);
    memcpy(S.cam.sun_world, fr->sun_world, sizeof S.cam.sun_world);
    S.cam.px = fr->px; S.cam.py = fr->py; S.cam.znear = fr->znear; S.cam.zfar = fr->zfar;
    S.cam.valid = 1;
    if (camera_shared()) {
        plat_mutex_lock(&shared_lock);
        shared_cam = S.cam, shared_at = plat_now_ns();
        plat_mutex_unlock(&shared_lock);
    }
    if (!S.logged_cam && fabsf(S.cam.cam_world[0]) + fabsf(S.cam.cam_world[2]) > 1.0f) {
        S.logged_cam = 1;
        rt_log("vk_scene: world camera locked (pos=%.1f %.1f %.1f, fwd=%.2f %.2f %.2f, sun_w=%.2f %.2f %.2f)",
               S.cam.cam_world[0], S.cam.cam_world[1], S.cam.cam_world[2],
               S.cam.cam_fwd[0], S.cam.cam_fwd[1], S.cam.cam_fwd[2],
               S.cam.sun_world[0], S.cam.sun_world[1], S.cam.sun_world[2]);
        if (fr->light_ok)
            rt_log("vk_scene: the light block gives the sun's light as %.2f %.2f %.2f", fr->sun_color[0],
                   fr->sun_color[1], fr->sun_color[2]);
        else
            rt_log("vk_scene: no light block bound at the lighting passes (fragment slot 6, %#x bytes)", VK_C9_BYTES);
    }
}

// A scene-effects job from the camera block of the frame (S.c4) and the targets seen so far. 0 when the block
// cannot be read.
static int fill_job(VkExecJob *j) {
    VkFrame fr;
    if (!vk_frame_read(S.c4, S.c9, &fr)) return 0;
    vk_frame_read_env(S.c13, &fr);
    const float *sv = fr.sun_view;
    float px = fr.px, py = fr.py, zfar = fr.zfar;
    if (!S.cam_done) S.cam_done = 1, take_camera(&fr);

    float w = (float)S.scene.width, h = (float)S.scene.height;
    memset(j, 0, sizeof *j);
    j->kind = VK_JOB_SCENE_FX;
    j->fr = fr;
    j->scene = S.scene;
    j->depth = S.depth;
    j->hw_depth = S.hw_depth;
    j->sun = S.sun;
    j->amb = S.amb;
    j->fog_in = S.fog_in;
    j->fog_t = S.fog_t;
    j->half_depth = S.half_depth;
    j->lamps = S.lamps;
    j->interior = S.interior;
    // This frame's shadow cascades, for the probes' rays (vk_hwrt.c probes_frame)
    if (S.shadow.img && S.shadow_frame == __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED)) j->shadow = S.shadow;
    j->albedo = S.albedo;
    j->normal = S.normal;
    j->obj_id = S.obj_id;
    give_cube(j, __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED), vk_wet_wanted());
    memcpy(j->view, S.cam.view, sizeof j->view);
    j->pc[0] = px;      j->pc[1] = py;      j->pc[2] = zfar;   j->pc[3] = 0.0f;
    j->pc[4] = sv[0];   j->pc[5] = sv[1];   j->pc[6] = sv[2];  j->pc[7] = 0.0f;
    j->pc[8] = w;       j->pc[9] = h;       j->pc[10] = 1.0f / w; j->pc[11] = 1.0f / h;
    // For the effects that keep a history (vk_ssrt.c): a view-space position of this scene in the clip space of the
    // scene before it, prev_vp * inverse(view). The view is a rotation R and a translation t (rows 0..2 of c4), so its
    // inverse is R^T and the camera's world position.
    if (S.cam.prev_valid) {
        const float *v = S.cam.view, *p = S.cam.prev_vp;
        float inv[16] = {v[0], v[4], v[8], S.cam.cam_world[0],
                         v[1], v[5], v[9], S.cam.cam_world[1],
                         v[2], v[6], v[10], S.cam.cam_world[2],
                         0, 0, 0, 1};
        for (int r = 0; r < 4; r++)
            for (int c = 0; c < 4; c++)
                j->reproj[r * 4 + c] = p[r * 4] * inv[c] + p[r * 4 + 1] * inv[4 + c] + p[r * 4 + 2] * inv[8 + c] +
                                       p[r * 4 + 3] * inv[12 + c];
        j->reproj_ok = 1;
        // Kept for the late job (motion blur). A camera that jumped is no motion to blur along: more than 4 m
        // between two scenes, or the point straight ahead further than a quarter of the picture from the middle of
        // the previous one (behind that camera included).
        const float *r = j->reproj, *cw = S.cam.cam_world, *pw = S.cam.prev_cam_world;
        float fx = -100.0f * r[2] + r[3], fy = -100.0f * r[6] + r[7], fw = -100.0f * r[14] + r[15];
        float dx = cw[0] - pw[0], dy = cw[1] - pw[1], dz = cw[2] - pw[2];
        memcpy(S.reproj, r, sizeof S.reproj);
        S.reproj_frame = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
        S.reproj_near = fw > 0.05f && fabsf(fx) < 0.5f * fw && fabsf(fy) < 0.5f * fw &&
                        dx * dx + dy * dy + dz * dz < 16.0f;
    }
    return 1;
}

VkImageView vk_scene_normal_view(const VkExecTarget *n, const VkExecTarget *scene) {
    if (!n->img || n->format != VK_FORMAT_R8G8B8A8_UNORM || n->width != scene->width || n->height != scene->height ||
        n->samples != 1 || n->layers != 1 || n->is3d || n->blocks || !(n->img->usage & VK_IMAGE_USAGE_SAMPLED_BIT))
        return VK_NULL_HANDLE;
    return vk_exec_target_view(n->img, n->format, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT, n->level,
                               n->base_layer, 1, 0);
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

// The scene-stage effects, recorded in this order after the lighting composite on the linear HDR scene colour, before
// the game's transparents and tonemap. Each exec returns at once when its setting is off. hiz: it reads the Hi-Z depth
// pyramid, built once before the first of them that is on.
static const struct {
    const char *name;
    void (*exec)(VkExec *ex, const VkExecJob *j);
    int (*wanted)(void);
    uint8_t hiz;
} stages[] = {
    {"MSAA edge resolve", vk_msaa_lit_edge_exec, vk_msaa_wanted, 0},   // deferred silhouette coverage resolve
    {"hardware ray tracing", vk_hwrt_exec, vk_hwrt_wanted, 0},         // sun shadows and RTAO
    {"ambient occlusion", vk_gtao_exec, vk_gtao_wanted, 1},            // XeGTAO
    {"placed lights", vk_wlight_exec, vk_wlight_wanted, 0},            // the player's point lights
    {"eye light", vk_eyelight_exec, vk_eyelight_wanted, 0},            // characters' catchlights and iris floor
    {"screen-space reflections", vk_ssrt_exec, vk_ssrt_wanted, 1},     // Hi-Z SSR and SSGI
    {"wet surfaces", vk_wet_exec, vk_wet_wanted, 0},                   // rain on ground, stone and grass, puddles
    {"distance fade-in", vk_distfade_exec, vk_distfade_wanted, 0},     // smooth fade-in for newly appearing distant scenery
    {"outlines", vk_outline_exec, vk_outline_wanted, 0},               // around enemies and things to pick up
    {"depth of field", vk_dof_exec, vk_dof_wanted, 0},                 // photo-mode bokeh
};

// The late effects, recorded in this order where the game's bloom chain starts: the scene colour then holds the sky,
// the water and the transparents too. Light in the air comes first, so that the motion blur smears it with the rest.
static const struct {
    const char *name;
    void (*exec)(VkExec *ex, const VkExecJob *j);
    int (*wanted)(void);
} late[] = {
    {"volumetric fog", vk_vfog_exec, vk_vfog_wanted},    // fog the light shines into
    {"particles", vk_particles_exec, vk_particles_wanted},   // fireflies, leaves, snow, drips, placed emitters
    {"adaptive exposure", vk_exposure_exec, vk_exposure_wanted},   // the scene's brightness, before light is added
    {"light beams", vk_beams_exec, vk_beams_wanted},     // sunlit air from the shadow maps
    {"sun rays", vk_shafts_exec, vk_shafts_wanted},      // shafts from the sky on screen
    {"motion blur", vk_mblur_exec, vk_mblur_wanted},     // camera motion blur
};

static int vk_scene_any_late_active(void) {
    for (size_t i = 0; i < sizeof late / sizeof late[0]; i++)
        if (late[i].wanted()) return 1;
    return 0;
}

static int vk_scene_any_fx_active(void) {
    for (size_t i = 0; i < sizeof stages / sizeof stages[0]; i++)
        if (stages[i].wanted()) return 1;
    return 0;
}

void vk_scene_exec(VkExec *ex, const VkExecJob *j) {
    if (j && j->kind == VK_JOB_COLOR_ALIAS_RESET) {
        vk_color_alias_begin_frame();
        return;
    }
    if (j && j->kind == VK_JOB_SCENE_LATE) {
        vk_exec_barrier(ex);
        for (size_t i = 0; i < sizeof late / sizeof late[0]; i++) late[i].exec(ex, j);
        vk_exec_draw_new_cb(ex);
        return;
    }
    if (j && j->kind == VK_JOB_SCENE_SUN) {   // before the lighting composite: the trace and the sunlight term only
        vk_exec_barrier(ex);
        vk_hwrt_sunlight(ex, j);
        vk_exec_draw_new_cb(ex);
        return;
    }
    if (j && j->kind == VK_JOB_SCENE_LAMPS) {
        vk_exec_barrier(ex);
        vk_hwrt_lamps_begin(ex, j);
        vk_exec_draw_new_cb(ex);
        return;
    }
    if (!j || j->kind != VK_JOB_SCENE_FX) return;
    vk_exec_barrier(ex);
    int need_hiz = 0;
    for (size_t i = 0; i < sizeof stages / sizeof stages[0]; i++) need_hiz |= stages[i].hiz && stages[i].wanted();
    if (need_hiz) build_hiz(ex, &j->depth);
    for (size_t i = 0; i < sizeof stages / sizeof stages[0]; i++) stages[i].exec(ex, j);
    vk_exec_draw_new_cb(ex);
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
    vk_shafts_release();
    vk_mblur_release();
    vk_exposure_release();
    vk_post_release();
    scene_motion_release();
    vk_taa_release();
    vk_cfx_release();
    vk_beams_release();
    vk_water_release();
    vk_wet_release();
    vk_game_ao_release();
    vk_vfog_release();
    vk_skycolor_release();
    vk_particles_release();
    vk_rain_lens_release();
    vk_map_fog_release();
    vk_inv_bg_release();
    vk_pad_photo_release();
    vk_wlight_release();
    vk_eyelight_release();
    vk_distfade_release();
    vk_outline_release();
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
