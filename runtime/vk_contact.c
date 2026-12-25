// Screen-space contact shadows (TOTK_CONTACT_SHADOWS, percent strength, 0 = off). TotK fills a full-resolution
// G-buffer whose targets include a B10G11R11 scene colour, an R32F linear depth (0 at the near plane, 1 at the far
// plane) and a D32F depth
// (vk_pass.c vk_pass_gbuffer), lights it in half resolution, and then composites the lighting into that scene colour in one pass
// whose only target is the scene colour, with a D16 depth that sorts pixels into material classes (vk_pass_is_composite).
// When the pass after the composite begins, or a dispatch or copy comes first, runtime/shaders/contact_shadow.comp
// marches each pixel of a surface facing the sun (normal from the linear depth) a short way toward the sun through the
// linear depth and darkens the scene colour where the ray passes behind nearby geometry: the small shadows at feet,
// under stones and in grass that the shadow maps are too coarse for. Surfaces turned away from the sun are left alone:
// they get no direct light to take away, and the colour the composite wrote already holds their ambient light and fog.
// Transparent surfaces, the sky and post-processing come after, untouched.
//
// vk_contact_plan decides that in replay order and vk_contact_exec records it, as the first row of vk_fx_hooks
// (vk_pass.c): a chunked replay's scan plans the march (vk_chunks.c scan_effects) and the chunk that holds its op records it.
//
// Inputs from the game, read where the march is planned from the fragment stage's uniform block c4 bound in the
// composite pass (guest memory, so it may be one frame newer than the replay): the projection scales c4[7].x and
// c4[8].y, the far plane c4[14].y, and the first sun cascade's depth row c4[44].xyz, whose negated direction points from
// a view-space position toward
// the sun (the G-buffer shaders compare dot(c4[44].xyz, pos) + c4[44].w with the cascade map). The scene colour images
// get STORAGE usage when the setting is on (vk_teximage.c vkx_spec).
//
// Only sunlit pixels are darkened. The composite reads a half-resolution lighting pass (eight targets at half the scene
// size, the first RGBA8) whose first target's alpha is the sun's visibility: 1 in the sun, 0 in the shadow maps'
// shadow and everywhere underground (found by comparing frame dumps of a sunny path and a cave). The march's darkening
// is scaled by it, so a contact shadow takes away direct sunlight and leaves the ambient light and textures alone;
// darkening the whole colour turned caves flat, where nearly every ray toward the sun meets the rock overhead. A frame
// without that pass gets no contact shadows (vk_contact_exec). TOTK_CONTACT_DEBUG=2 shows the visibility in grey.
//
// Some caves get a sun visibility of 1 all the same (the Rauru Settlement Ruins well: every wall took contact shadows).
// Each frame, before the G-buffer, the game renders one face of a cube around the camera into a 64x64 depth and reduces
// it into one layer of a 16x16 R16F cube (vk_pass.c vk_pass_is_enclosure): per texel clamp((distance - 5 m) / 5 m), 0 where geometry is
// within 5 m. The march samples the upward face (layer 2) and leaves pixels alone while rock covers most of it.
// TOTK_CONTACT_DEBUG=3 shows that cover in red (magenta: no cube in the frame).
#include "vk.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "contact_shadow_spv.h"
#include "host.h"
#include "nvn_api.h"
#include "vk_exec.h"
#include "vk_pass.h"
#include "vk_prof.h"
#include "vk_scene.h"

static struct {
    unsigned seen;
    int strength;   // percent
} P = {.seen = ~0u};

static struct {
    int tried, ok, debug, logged, logged_up;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline pipe;
    VkSampler sampler;
    VkExecTarget scene, depth;         // the last G-buffer's scene colour and linear depth
    VkExecTarget normal;               // and its normal target (slot 3); no img: that pass had none
    VkExecTarget sun;                  // this frame's half-resolution lighting target (is_lighting); no img: none seen
    uint64_t sun_frame;                // gfx_counters.frames when sun was taken: it serves that frame only
    int sun_missing;                   // the last march had no sun visibility
    unsigned sun_frames, sun_lines;    // marches since the visibility was last found or lost; log lines written
    VkExecTarget encl;                 // the enclosure cube (vk_pass_is_enclosure), last seen at frame encl_frame; no img: none
    uint64_t encl_frame;
    int pending;                       // the composite into scene ran; the march waits for the next pass
    uint64_t c4;
} C;

int vk_contact_strength(void) {
    unsigned v = cfg_version();   // live: read again when a setting changed (the scan asks at every pass)
    if (__atomic_load_n(&P.seen, __ATOMIC_ACQUIRE) != v) {
        int s = cfg_int("TOTK_CONTACT_SHADOWS");
        __atomic_store_n(&P.strength, s < 0 ? 0 : s > 100 ? 100 : s, __ATOMIC_RELAXED);
        __atomic_store_n(&P.seen, v, __ATOMIC_RELEASE);
    }
    return __atomic_load_n(&P.strength, __ATOMIC_RELAXED);
}

static int init(VkCtx *c) {
    C.tried = 1;
    const char *e = cfg_get("TOTK_CONTACT_DEBUG");   // 1: the contact shadow factor in grey, 2: the sun visibility,
                                                      // 3: the overhead cover
    C.debug = e ? atoi(e) : 0;
    C.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    VkDescriptorSetLayoutBinding b[5] = {
        {.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 2, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 3, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 4, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT}};
    VkDescriptorSetLayoutCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                           .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                           .bindingCount = 5, .pBindings = b};
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 80};
    VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &C.dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    VkSamplerCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST,
                              .minFilter = VK_FILTER_NEAREST, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 0};
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                   .codeSize = sizeof contact_shadow_spv, .pCode = contact_shadow_spv};
    VkShaderModule m = VK_NULL_HANDLE;
    if (!C.push || vkCreateDescriptorSetLayout(c->device, &dci, NULL, &C.dsl) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &li, NULL, &C.layout) != VK_SUCCESS ||
        vkCreateSampler(c->device, &si, NULL, &C.sampler) != VK_SUCCESS ||
        vkCreateShaderModule(c->device, &mi, NULL, &m) != VK_SUCCESS) {
        rt_log("vk: contact shadows off: their pipeline could not be created");
        return 0;
    }
    VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                      .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
                                      .layout = C.layout};
    VkResult r = vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, NULL, &C.pipe);
    vkDestroyShaderModule(c->device, m, NULL);
    if (r != VK_SUCCESS) {
        rt_log("vk: contact shadows off: their pipeline could not be created");
        return 0;
    }
    rt_log("vk: contact shadows on, strength %d%%%s", vk_contact_strength(),
           C.debug == 3 ? " (debug view: overhead cover)" : C.debug == 2 ? " (debug view: sun visibility)" : C.debug ? " (debug view)" : "");
    return C.ok = 1;
}

// A G-buffer pass (vk_pass_gbuffer) with a B10G11R11 scene colour the march can write and an R32F linear depth.
static int is_gbuffer(const VkExec *ex, const VkExecTarget **scene, const VkExecTarget **depth,
                      const VkExecTarget **normal) {
    VkPassGbuf g;
    vk_pass_gbuffer(ex, &g);
    *scene = g.scene, *depth = g.lin_depth, *normal = g.normal;
    return *scene && *depth && (*scene)->img && ((*scene)->img->usage & VK_IMAGE_USAGE_STORAGE_BIT);
}

static void mem_barrier(VkCommandBuffer cb) {
    VkMemoryBarrier2 mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                           .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                           .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT,
                           .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                           .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &mb};
    vkCmdPipelineBarrier2(cb, &d);
}

// The lighting pass and the composite of the remembered scene colour (vk_pass.c).
static int is_lighting(const VkExec *ex) { return vk_pass_is_lighting(ex, &C.scene); }
static int is_composite(const VkExec *ex) { return vk_pass_is_composite(ex, &C.scene); }

// The frames presented so far. The replay and the plan run in the order of the game's submissions and presents (the
// replay thread handles a present after the submissions queued before it), so the value names the frame being replayed.
static uint64_t frame_now(void) {
    return __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
}

int vk_contact_plan(const VkExec *ex, int pass, VkExecJob *j) {
    int strength = vk_contact_strength();
    if (!strength) {
        // Off: nothing is tracked. What was remembered goes too, or switching the setting back on in the middle of a
        // frame would march on images the game may have freed since.
        C.pending = 0, C.c4 = 0;
        C.scene = C.depth = C.normal = C.sun = C.encl = (VkExecTarget){0};
        return 0;
    }
    if (pass) {
        const VkExecTarget *scene, *depth, *normal;
        // The camera block: c4 of the fragment stage, 0x940 bytes. The composite binds it only after its pass begins, so
        // the newest one seen at any pass start serves.
        const p_bind_buf *b = &ex->ubo[1][1];
        if (b->addr && b->size == 0x940) C.c4 = b->addr;
        if (is_gbuffer(ex, &scene, &depth, &normal)) {
            C.pending = 0;
            // A later G-buffer pass into the same scene colour and depth continues this frame's scene after its
            // lighting pass (the cooking scene draws one): keep the sun visibility, or the frame's march finds none.
            // The march takes it (below), so the next frame's first G-buffer pass starts without one. A frame whose
            // march did not run leaves it behind: the frame stamp drops it, because its texture record and pin may be
            // freed once the submissions of that frame are done (vk_texture.c tex_drop, nvn_pins_sweep).
            int same = C.sun.img && C.sun_frame == frame_now() && C.scene.image == scene->image &&
                       C.depth.image == depth->image;
            C.scene = *scene, C.depth = *depth;
            C.normal = normal ? *normal : (VkExecTarget){0};   // never another pass's: an eight-slot pass may have none
            if (!same) C.sun = (VkExecTarget){0};
            return 0;
        }
        if (vk_pass_is_enclosure(ex)) {
            C.encl = ex->color[0];   // a frame may hold more than one G-buffer pass: kept by frame, not reset there
            C.encl_frame = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
            return 0;
        }
        if (is_lighting(ex)) {
            C.sun = ex->color[0], C.sun_frame = frame_now();
            return 0;
        }
        if (is_composite(ex)) {
            C.pending = C.c4 != 0;
            return 0;
        }
    }
    if (!C.pending) return 0;
    C.pending = 0;
    // This frame's lighting target, or none: one from an earlier frame may be freed already
    VkExecTarget sun = C.sun_frame == frame_now() ? C.sun : (VkExecTarget){0};
    C.sun = (VkExecTarget){0};
    const float *u = (const float *)(uintptr_t)C.c4;
    float lx = -u[44 * 4 + 0], ly = -u[44 * 4 + 1], lz = -u[44 * 4 + 2], ll = sqrtf(lx * lx + ly * ly + lz * lz);
    float px = u[7 * 4 + 0], py = u[8 * 4 + 1], zfar = u[14 * 4 + 1];
    if (!(ll > 1e-6f) || !(px > 0) || !(py > 0) || !(zfar > 1)) return 0;
    float w = (float)C.scene.width, h = (float)C.scene.height;
    uint64_t fr = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    *j = (VkExecJob){.scene = C.scene, .depth = C.depth, .sun = sun, .normal = C.normal,
                     // The game renders one face per frame but skips some frames (about one in nine in the
                     // Rauru well): a cube from up to 30 frames back serves, or the march flickered on and off.
                     .encl = fr - C.encl_frame <= 30 ? C.encl : (VkExecTarget){0},
                     .pc = {px, py, zfar, (float)strength / 100.0f,
                            lx / ll, ly / ll, lz / ll, 0.6f,
                            w, h, 1.0f / w, 1.0f / h,
                            u[14 * 4 + 0], 0, 0, 0}};   // the near plane, for vk_contact_exec
    return 1;
}

void vk_contact_exec(VkExec *ex, const VkExecJob *j) {
    if (!C.tried) init(vk_ctx());
    if (!C.ok) return;
    VkImageView in = vk_exec_target_view(j->depth.img, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT,
                                         0, 0, 1, 0);
    VkImageView out = vk_exec_target_view(j->scene.img, VK_FORMAT_B10G11R11_UFLOAT_PACK32, VK_IMAGE_VIEW_TYPE_2D,
                                          VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    if (!in || !out) return;
    VkImageView sun = j->sun.img ? vk_exec_target_view(j->sun.img, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_VIEW_TYPE_2D,
                                                       VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0)
                                 : VK_NULL_HANDLE;
    // No sun visibility this frame: no contact shadows. Darkening every pixel instead made rooms and caves dark, where
    // every march toward the sun meets the roof or rock, and the march's streaks drew thin dark lines on the walls. The
    // log says when the visibility goes missing and when it comes back.
    if ((sun != VK_NULL_HANDLE) == C.sun_missing) {
        if (C.sun_lines < 200) {
            C.sun_lines++;
            if (sun)
                rt_log("vk: contact shadows: sun visibility back after %u frames", C.sun_frames);
            else
                rt_log("vk: contact shadows: no sun visibility after %u frames, contact shadows off until it returns",
                       C.sun_frames);
        }
        C.sun_missing = !sun, C.sun_frames = 0;
    }
    C.sun_frames++;
    if (!sun) return;
    VkImageView up = j->encl.img ? vk_exec_target_view(j->encl.img, VK_FORMAT_R16_SFLOAT, VK_IMAGE_VIEW_TYPE_2D,
                                                       VK_IMAGE_ASPECT_COLOR_BIT, 0, 2, 1, 0)   // layer 2: +Y, up
                                 : VK_NULL_HANDLE;
    // A full barrier that also takes the images in the feedback layout back to GENERAL (vk_passes.c vk_exec_barrier): the
    // G-buffer's linear depth and scene colour are such images once a draw sampled them in their own pass, and the march
    // binds them in GENERAL. A memory barrier alone left them in ATTACHMENT_FEEDBACK_LOOP_OPTIMAL_EXT.
    vk_exec_barrier(ex);
    VkCommandBuffer cb = ex->cb;
    float pcv[20] = {0};
    memcpy(pcv, j->pc, sizeof j->pc);
    pcv[16] = vk_depth_near(j->pc[12]);
    pcv[12] = (float)C.debug;
    pcv[13] = 1.0f;   // a sun visibility view (the shader scales the darkening by it)
    pcv[14] = up ? 1.0f : 0.0f;
    VkImageView nv = vk_scene_normal_view(&j->normal, &j->scene);   // the shading normal, when the frame has one
    pcv[15] = nv ? 1.0f : 0.0f;
    if (!C.logged) {
        C.logged = 1;
        rt_log("vk: contact shadows on a %ux%u scene, sun toward %.3f %.3f %.3f (view space), far %g; "
               "sunlit pixels only", j->scene.width, j->scene.height, pcv[4], pcv[5], pcv[6], pcv[2]);
    }
    if (up && !C.logged_up) {
        C.logged_up = 1;
        rt_log("vk: contact shadows: the game's enclosure cube found; none under rock overhead");
    }
    VkDescriptorImageInfo ii = {C.sampler, in, VK_IMAGE_LAYOUT_GENERAL}, oi = {VK_NULL_HANDLE, out, VK_IMAGE_LAYOUT_GENERAL},
                          si = {C.sampler, sun, VK_IMAGE_LAYOUT_GENERAL},
                          ui = {C.sampler, up ? up : in, VK_IMAGE_LAYOUT_GENERAL},     // not read without an up view
                          ni = {C.sampler, nv ? nv : in, VK_IMAGE_LAYOUT_GENERAL};     // nor this one without a normal
    VkWriteDescriptorSet w[5] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &oi},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 2, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &si},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 3, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ui},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 4, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ni}};
    VkProfSpan span = vk_prof_begin(cb, PROF_CONTACT);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, C.pipe);
    rec_push(C.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, C.layout, 0, 5, w);
    vkCmdPushConstants(cb, C.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pcv, pcv);
    vkCmdDispatch(cb, (j->scene.width + 7) / 8, (j->scene.height + 7) / 8, 1);
    vk_prof_end(cb, &span, 1);
    vk_texture_storage_written(j->scene.img);   // the march wrote the scene colour: a fence write-back snapshot made before is stale
    mem_barrier(cb);   // and what follows sees the darkened colour
    ex->recorded += 6;
    vk_exec_draw_new_cb(ex);   // the game's bound compute pipeline and descriptors were replaced: bind them again
}

// The sequential replay's hooks; a chunk leaves the marches to the scan.
void vk_contact_release(void) {
    VkCtx *c = vk_ctx();
    if (!c || !C.tried) return;
    if (C.pipe) vkDestroyPipeline(c->device, C.pipe, NULL);
    if (C.sampler) vkDestroySampler(c->device, C.sampler, NULL);
    if (C.layout) vkDestroyPipelineLayout(c->device, C.layout, NULL);
    if (C.dsl) vkDestroyDescriptorSetLayout(c->device, C.dsl, NULL);
    memset(&C, 0, sizeof C);
}
