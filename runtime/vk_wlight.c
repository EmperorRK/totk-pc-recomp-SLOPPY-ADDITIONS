// Placed lights (TOTK_WORLD_LIGHTS, on by default; nothing runs until a light is placed): up to four point lights the
// player sets down in the world with a key (TOTK_WORLD_LIGHT_KEY, TOTK_WORLD_LIGHT_PAD). A light stays where it was
// placed: it keeps its world position while the player and the camera move, and it is written to world-lights.txt
// beside the executable, so it is there again after a restart.
//
// One press sets a light LIGHT_HEIGHT metres above the player's feet, with the colour, brightness, reach and shadow
// choice the settings hold at that moment (each light keeps its own). A press while standing within PICK_RANGE of a
// light takes that one away instead. With four placed, a new one replaces the oldest. While the free camera is on
// (freecam.c), the camera stands in for the player: the light goes where the camera is, so it can be put anywhere
// the camera can fly.
//
// The pass (wlight.comp) is a row of the scene stage (vk_scene.c stages[]), after the ambient occlusion and before the
// reflections, so the occlusion does not darken a light's own patch and reflections show the lit scene. It adds each
// light to the lit scene colour, shaded by the G-buffer's albedo, normal and material bits, with contact shadows
// marched through the depth on screen. What it cannot do: light the water's surface and other things the game draws
// after the scene stage, and stop at a wall the screen does not show (the reach is the only limit there).
//
// With hardware ray tracing on (vk_hwrt.c, TOTK_HWRT_LIGHTS) a light that casts shadows gets real ones as well: the
// trace sends rays from each surface point to the light and leaves what arrives in a half-size image, a channel a
// light, which the pass filters and multiplies in. Those shadows reach as far as the light does and come from the
// geometry the rays hold, in the picture or not.
#include "vk_wlight.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "input.h"
#include "platform/platform.h"
#include "ui_text.h"
#include "vk.h"
#include "vk_exec.h"
#include "vk_frame.h"
#include "vk_hwrt.h"
#include "vk_prof.h"
#include "vk_scene.h"
#include "wlight_spv.h"

enum { MAX_LIGHTS = 4, UBO_SLOTS = 8, UBO_STRIDE = 256 };
#define LIGHT_HEIGHT 2.5f   // above the player's feet (m): clear of the head, so the player is lit from above
#define PICK_RANGE 2.5f     // a press with the placing point this near a light takes that light away (m)
#define SEE_RANGE 400.0f    // a light further from the camera than this is left out (m)
// A light's strength at 100 % brightness, in the scene colour's units (the sun's is about 10 by day): with
// wlight.comp's falloff the ground under a light placed above the player comes out about as bright as in sunlight
#define WL_GAIN 24.0f

typedef struct {
    float pos[3];           // world, the light itself
    float reach, bright;    // m; percent
    uint8_t used, color, shadows;
    uint32_t serial;        // order of placing: the lowest is the oldest
} WLight;

static const struct { const char *name; float rgb[3]; } colors[] = {
    {"warm", {1.0f, 0.78f, 0.52f}},  {"white", {1.0f, 1.0f, 1.0f}},   {"cool", {0.62f, 0.80f, 1.0f}},
    {"red", {1.0f, 0.18f, 0.12f}},   {"green", {0.25f, 1.0f, 0.35f}}, {"blue", {0.20f, 0.42f, 1.0f}},
    {"purple", {0.75f, 0.35f, 1.0f}},
};
enum { NCOLORS = sizeof colors / sizeof colors[0] };

static struct {
    PlatMutex lock;         // the lights; taken by the input thread (hotkey), the menu and the recording thread
    WLight l[MAX_LIGHTS];
    uint32_t serial;
    int loaded, count;      // count: atomic, for vk_wlight_wanted
} L = {.lock = PLAT_MUTEX_INIT};

static struct {
    unsigned seen;
    int on, debug;
} P = {.seen = ~0u};

static void read_cfg(void) {
    unsigned v = cfg_version();
    if (__atomic_load_n(&P.seen, __ATOMIC_ACQUIRE) == v) return;
    __atomic_store_n(&P.on, cfg_bool("TOTK_WORLD_LIGHTS"), __ATOMIC_RELAXED);
    __atomic_store_n(&P.debug, cfg_int("TOTK_WORLD_LIGHTS_DEBUG"), __ATOMIC_RELAXED);
    __atomic_store_n(&P.seen, v, __ATOMIC_RELEASE);
}

// ---- the list and its file

static int file_path(char *out, size_t cap) {
    if (!plat_exe_path(out, cap)) return 0;
    char *cut = plat_last_sep(out);
    if (!cut) cut = strrchr(out, '/');
    if (!cut || (size_t)(cut - out) + 20 >= cap) return 0;
    strcpy(cut + 1, "world-lights.txt");
    return 1;
}

static void recount(void) {   // under lock
    int n = 0;
    for (int i = 0; i < MAX_LIGHTS; i++) n += L.l[i].used;
    __atomic_store_n(&L.count, n, __ATOMIC_RELEASE);
}

static void save(void) {   // under lock
    char path[1024];
    if (!file_path(path, sizeof path)) return;
    FILE *f = fopen(path, "w");
    if (!f) {
        rt_log("placed lights: %s could not be written; the lights last until the game closes", path);
        return;
    }
    fputs("# Placed lights (the Lighting tab): x y z reach_m brightness_percent colour shadows, one light a line\n", f);
    for (uint32_t s = 0; s <= L.serial; s++)   // oldest first, so the order of placing survives
        for (int i = 0; i < MAX_LIGHTS; i++)
            if (L.l[i].used && L.l[i].serial == s)
                fprintf(f, "%.3f %.3f %.3f %.1f %.0f %s %d\n", (double)L.l[i].pos[0], (double)L.l[i].pos[1],
                        (double)L.l[i].pos[2], (double)L.l[i].reach, (double)L.l[i].bright, colors[L.l[i].color].name,
                        L.l[i].shadows);
    fclose(f);
}

static void load(void) {   // under lock, once
    if (L.loaded) return;
    L.loaded = 1;
    char path[1024], line[256], name[32];
    if (!file_path(path, sizeof path)) return;
    FILE *f = fopen(path, "r");
    if (!f) return;
    int n = 0;
    while (n < MAX_LIGHTS && fgets(line, sizeof line, f)) {
        WLight w = {0};
        int sh = 1;
        if (line[0] == '#' || sscanf(line, "%f %f %f %f %f %31s %d", &w.pos[0], &w.pos[1], &w.pos[2], &w.reach,
                                     &w.bright, name, &sh) < 6)
            continue;
        for (int c = 0; c < NCOLORS; c++)
            if (!strcmp(name, colors[c].name)) w.color = (uint8_t)c;
        w.reach = fminf(fmaxf(w.reach, 2.0f), 30.0f), w.bright = fminf(fmaxf(w.bright, 10.0f), 400.0f);
        w.shadows = sh != 0, w.used = 1, w.serial = ++L.serial;
        L.l[n++] = w;
    }
    fclose(f);
    recount();
    if (n) rt_log("placed lights: %d read from %s", n, path);
}

int vk_wlight_count(void) {
    plat_mutex_lock(&L.lock);
    load();
    plat_mutex_unlock(&L.lock);
    return __atomic_load_n(&L.count, __ATOMIC_ACQUIRE);
}

int vk_wlight_wanted(void) {
    read_cfg();
    if (!__atomic_load_n(&P.on, __ATOMIC_RELAXED)) return 0;
    if (!__atomic_load_n(&L.loaded, __ATOMIC_ACQUIRE)) vk_wlight_count();
    return __atomic_load_n(&L.count, __ATOMIC_ACQUIRE) > 0;
}

void vk_wlight_clear(void) {
    plat_mutex_lock(&L.lock);
    load();
    memset(L.l, 0, sizeof L.l);
    recount();
    save();
    plat_mutex_unlock(&L.lock);
    rt_log("placed lights: all taken away");
}

void vk_wlight_hotkey(void) {
    read_cfg();
    if (!__atomic_load_n(&P.on, __ATOMIC_RELAXED)) return;
    // where the light goes, and the point a placed light is picked up from: above the player's feet, or the free
    // camera itself
    float at[3];
    FreecamTelemetry cam;
    freecam_get_telemetry(&cam);
    int by_cam = cam.state != FREECAM_OFF && cam.started;
    if (by_cam) {
        for (int i = 0; i < 3; i++) at[i] = (float)cam.pos[i];
    } else {
        if (!frame_step_player_pos(at)) return;
        at[1] += LIGHT_HEIGHT;
    }
    plat_mutex_lock(&L.lock);
    load();
    int near = -1, slot = -1, oldest = -1;
    float best = PICK_RANGE * PICK_RANGE;
    for (int i = 0; i < MAX_LIGHTS; i++) {
        if (!L.l[i].used) {
            if (slot < 0) slot = i;
            continue;
        }
        float dx = L.l[i].pos[0] - at[0], dy = L.l[i].pos[1] - at[1], dz = L.l[i].pos[2] - at[2];
        float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 < best) best = d2, near = i;
        if (oldest < 0 || L.l[i].serial < L.l[oldest].serial) oldest = i;
    }
    int placed = near < 0;
    if (!placed) {
        L.l[near].used = 0;
    } else {
        if (slot < 0) slot = oldest;
        const char *col = cfg_value("TOTK_WORLD_LIGHT_COLOR");
        double reach = cfg_double("TOTK_WORLD_LIGHT_RADIUS"), bright = cfg_double("TOTK_WORLD_LIGHT_BRIGHTNESS");
        WLight w = {.pos = {at[0], at[1], at[2]},
                    .reach = (float)(reach < 2 ? 2 : reach > 30 ? 30 : reach),
                    .bright = (float)(bright < 10 ? 10 : bright > 400 ? 400 : bright),
                    .used = 1, .shadows = (uint8_t)(cfg_bool("TOTK_WORLD_LIGHT_SHADOWS") != 0), .serial = ++L.serial};
        for (int c = 0; c < NCOLORS; c++)
            if (!strcmp(col, colors[c].name)) w.color = (uint8_t)c;
        L.l[slot] = w;
        rt_log("placed lights: a %s light at %.1f %.1f %.1f (%s), reach %.0f m, brightness %.0f%%%s",
               colors[w.color].name, (double)w.pos[0], (double)w.pos[1], (double)w.pos[2],
               by_cam ? "the free camera" : "above the player", (double)w.reach, (double)w.bright,
               w.shadows ? ", contact shadows" : "");
    }
    recount();
    save();
    int n = __atomic_load_n(&L.count, __ATOMIC_RELAXED);
    plat_mutex_unlock(&L.lock);
    if (!placed) rt_log("placed lights: one taken away, %d left", n);
    menu_toast_value(placed ? UI_MENU_WLIGHT_PLACED : UI_MENU_WLIGHT_REMOVED, n, 2500);
}

// ---- the pass

// wlight.comp's uniform block (std140)
typedef struct {
    float size[4], proj[4], cfg[4], pos[MAX_LIGHTS][4], col[MAX_LIGHTS][4], rt[4];
} WlightUBO;

// A light in the view space of fr. 0 when the pass leaves it out: behind the camera beyond its reach, or far away.
static int view_light(const VkFrame *fr, const WLight *w, float v[3]) {
    for (int r = 0; r < 3; r++)
        v[r] = fr->view[r * 4] * w->pos[0] + fr->view[r * 4 + 1] * w->pos[1] + fr->view[r * 4 + 2] * w->pos[2] +
               fr->view[r * 4 + 3];
    return !(v[2] > w->reach || v[0] * v[0] + v[1] * v[1] + v[2] * v[2] > SEE_RANGE * SEE_RANGE);
}

int vk_wlight_shadow_list(const VkFrame *fr, float pos[4][4], uint32_t serial[4]) {
    if (!vk_wlight_wanted() || !fr->ok) return 0;
    int n = 0;
    plat_mutex_lock(&L.lock);
    for (int i = 0; i < MAX_LIGHTS; i++) {
        const WLight *w = &L.l[i];
        float v[3];
        if (!w->used || !w->shadows || !view_light(fr, w, v)) continue;
        memcpy(pos[n], v, sizeof v), pos[n][3] = w->reach;
        serial[n++] = w->serial;
    }
    plat_mutex_unlock(&L.lock);
    return n;
}

int vk_wlight_list(const VkFrame *fr, float pos[4][4], float col[4][4]) {
    if (!vk_wlight_wanted() || !fr->ok) return 0;
    int n = 0;
    plat_mutex_lock(&L.lock);
    for (int i = 0; i < MAX_LIGHTS; i++) {
        const WLight *w = &L.l[i];
        float v[3];
        if (!w->used || !view_light(fr, w, v)) continue;
        memcpy(pos[n], v, sizeof v), pos[n][3] = w->reach;
        for (int k = 0; k < 3; k++) col[n][k] = colors[w->color].rgb[k] * WL_GAIN * w->bright / 100.0f;
        n++;
    }
    plat_mutex_unlock(&L.lock);
    return n;
}

int vk_wlight_bounce_list(const VkFrame *fr, float pos[4][4], float col[4][4]) {
    if (!vk_wlight_wanted() || !fr->ok) return 0;
    int n = 0;
    plat_mutex_lock(&L.lock);
    for (int i = 0; i < MAX_LIGHTS; i++) {
        const WLight *w = &L.l[i];
        if (!w->used) continue;
        float d2 = 0.0f;
        for (int a = 0; a < 3; a++) pos[n][a] = w->pos[a] - fr->cam_world[a], d2 += pos[n][a] * pos[n][a];
        if (d2 > SEE_RANGE * SEE_RANGE) continue;
        pos[n][3] = w->reach;
        for (int a = 0; a < 3; a++) col[n][a] = colors[w->color].rgb[a] * WL_GAIN * w->bright / 100.0f;
        col[n++][3] = w->shadows ? 1.0f : 0.0f;
    }
    plat_mutex_unlock(&L.lock);
    return n;
}

static struct {
    PlatMutex lock;
    int tried, ok, logged;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline pipe;
    VkSampler near_samp;
    VkBuffer ubo_buf;
    VmaAllocation ubo_alloc;
    uint8_t *ubo_ptr;
    uint32_t ubo_slot;
} G = {.lock = PLAT_MUTEX_INIT};

// Seven bindings: depth, albedo, the scene colour (storage), normal, the uniform block, the object classes, the
// ray-traced visibility of the lights.
static int init(VkCtx *c) {
    G.tried = 1;
    G.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    VkDescriptorSetLayoutBinding b[7];
    for (uint32_t i = 0; i < 7; i++)
        b[i] = (VkDescriptorSetLayoutBinding){.binding = i, .descriptorCount = 1,
                                              .descriptorType = i == 2 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                                              : i == 4 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                                                                       : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                              .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT};
    VkDescriptorSetLayoutCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                           .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                           .bindingCount = 7, .pBindings = b};
    VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &G.dsl};
    VkSamplerCreateInfo ni = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST,
                              .minFilter = VK_FILTER_NEAREST, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 0};
    VkBufferCreateInfo bci = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = UBO_SLOTS * UBO_STRIDE,
                              .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT};
    VmaAllocationCreateInfo bai = {.usage = VMA_MEMORY_USAGE_AUTO,
                                   .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                                            VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VmaAllocationInfo binfo = {0};
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof wlight_spv,
                                   .pCode = wlight_spv};
    VkShaderModule m = VK_NULL_HANDLE;
    if (!G.push || vkCreateDescriptorSetLayout(c->device, &dci, NULL, &G.dsl) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &li, NULL, &G.layout) != VK_SUCCESS ||
        vkCreateSampler(c->device, &ni, NULL, &G.near_samp) != VK_SUCCESS ||
        vmaCreateBuffer(c->vma, &bci, &bai, &G.ubo_buf, &G.ubo_alloc, &binfo) != VK_SUCCESS ||
        vkCreateShaderModule(c->device, &mi, NULL, &m) != VK_SUCCESS) {
        rt_log("vk: placed lights off: their pipeline could not be created");
        return 0;
    }
    VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                      .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
                                      .layout = G.layout};
    VkResult r = vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, NULL, &G.pipe);
    vkDestroyShaderModule(c->device, m, NULL);
    if (r != VK_SUCCESS) {
        rt_log("vk: placed lights off: their pipeline could not be created");
        return 0;
    }
    G.ubo_ptr = (uint8_t *)binfo.pMappedData;
    return G.ok = 1;
}

void vk_wlight_exec(VkExec *ex, const VkExecJob *j) {
    if (!vk_wlight_wanted()) return;
    if (!j->fr.ok || !j->scene.img || !j->depth.img || !j->albedo.img || j->scene.samples != 1 ||
        !(j->scene.img->usage & VK_IMAGE_USAGE_STORAGE_BIT))
        return;
    uint32_t fw = j->scene.width, fh = j->scene.height;
    WlightUBO u = {.size = {(float)fw, (float)fh, 1.0f / (float)fw, 1.0f / (float)fh}};
    // the lights into view space; the ones behind the camera beyond their reach and the far ones are left out
    int n = 0, n_rt = 0;
    VkImageView rt_v = VK_NULL_HANDLE;
    uint32_t rt_w = 0, rt_h = 0;
    plat_mutex_lock(&L.lock);
    for (int i = 0; i < MAX_LIGHTS; i++) {
        const WLight *w = &L.l[i];
        float v[3];
        if (!w->used || !view_light(&j->fr, w, v)) continue;
        float k = WL_GAIN * w->bright / 100.0f;
        memcpy(u.pos[n], v, sizeof v), u.pos[n][3] = w->reach;
        for (int c = 0; c < 3; c++) u.col[n][c] = colors[w->color].rgb[c] * k;
        // 0: no shadows, 1: contact shadows from the depth on screen, 2 + c: those and the ray-traced visibility in
        // channel c of this frame's trace
        u.col[n][3] = 0.0f;
        if (w->shadows) {
            int ch = vk_hwrt_light_vis(w->serial, &rt_v, &rt_w, &rt_h);
            u.col[n][3] = ch >= 0 ? 2.0f + (float)ch : 1.0f;
            n_rt += ch >= 0;
        }
        n++;
    }
    plat_mutex_unlock(&L.lock);
    if (!n) return;
    if (n_rt) u.rt[0] = (float)rt_w - 1.0f, u.rt[1] = (float)rt_h - 1.0f, u.rt[2] = 1.0f;

    VkCtx *c = vk_ctx();
    plat_mutex_lock(&G.lock);
    if (!G.tried) init(c);
    VkImageView depth_v = vk_exec_target_view(j->depth.img, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D,
                                              VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    VkImageView scene_v = vk_exec_target_view(j->scene.img, VK_FORMAT_B10G11R11_UFLOAT_PACK32, VK_IMAGE_VIEW_TYPE_2D,
                                              VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    VkImageView alb_v = vk_exec_target_view(j->albedo.img, j->albedo.format, VK_IMAGE_VIEW_TYPE_2D,
                                            VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    // without a G-buffer of the scene's size there is no surface to shade
    VkImageView normal_v = vk_scene_normal_view(&j->normal, &j->scene);
    VkImageView cls_v = vk_scene_normal_view(&j->obj_id, &j->scene);
    if (!G.ok || !depth_v || !scene_v || !alb_v || !normal_v || j->albedo.width != fw || j->albedo.height != fh) {
        plat_mutex_unlock(&G.lock);
        return;
    }
    int debug = __atomic_load_n(&P.debug, __ATOMIC_RELAXED);
    u.proj[0] = j->fr.px, u.proj[1] = j->fr.py, u.proj[2] = j->fr.zfar, u.proj[3] = (float)n;
    u.cfg[0] = vk_cel_enabled() ? 1.0f : 0.0f, u.cfg[1] = debug == 1 ? 1.0f : 0.0f, u.cfg[2] = cls_v ? 1.0f : 0.0f;
    u.cfg[3] = vk_depth_near(j->fr.znear);
    uint32_t slot = G.ubo_slot++ % UBO_SLOTS;
    memcpy(G.ubo_ptr + slot * UBO_STRIDE, &u, sizeof u);
    vmaFlushAllocation(c->vma, G.ubo_alloc, slot * UBO_STRIDE, sizeof u);

    VkDescriptorImageInfo d[6] = {{G.near_samp, depth_v, VK_IMAGE_LAYOUT_GENERAL},
                                  {G.near_samp, alb_v, VK_IMAGE_LAYOUT_GENERAL},
                                  {VK_NULL_HANDLE, scene_v, VK_IMAGE_LAYOUT_GENERAL},
                                  {G.near_samp, normal_v, VK_IMAGE_LAYOUT_GENERAL},
                                  // without the object classes the depth: cfg.z tells the shader not to read it
                                  {G.near_samp, cls_v ? cls_v : depth_v, VK_IMAGE_LAYOUT_GENERAL},
                                  // without ray-traced visibility the depth: rt.z tells the shader not to read it
                                  {G.near_samp, n_rt ? rt_v : depth_v, VK_IMAGE_LAYOUT_GENERAL}};
    VkDescriptorBufferInfo bi = {G.ubo_buf, slot * UBO_STRIDE, sizeof(WlightUBO)};
    VkWriteDescriptorSet wr[7];
    for (uint32_t i = 0; i < 7; i++) {
        wr[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = i,
                                       .descriptorCount = 1,
                                       .descriptorType = i == 2 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                                       : i == 4 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                                                                : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER};
        if (i == 4) wr[i].pBufferInfo = &bi;
        else wr[i].pImageInfo = &d[i < 4 ? i : i - 1];
    }
    VkCommandBuffer cb = ex->cb;
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkImageMemoryBarrier2 mb = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                                .srcStageMask = CS,
                                .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT,
                                .dstStageMask = ALL,
                                .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                                .oldLayout = VK_IMAGE_LAYOUT_GENERAL, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = j->scene.image,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1,
                           .pImageMemoryBarriers = &mb};
    VkProfSpan span = vk_prof_begin(cb, PROF_WLIGHT);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.pipe);
    rec_push(G.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.layout, 0, 7, wr);
    vkCmdDispatch(cb, (fw + 7) / 8, (fh + 7) / 8, 1);
    vk_prof_end(cb, &span, 1);
    vk_texture_storage_written(j->scene.img);   // a write-back snapshot of the scene colour made before is stale
    vkCmdPipelineBarrier2(cb, &di);
    ex->recorded += 5;
    if (!G.logged) {
        G.logged = 1;
        rt_log("vk: placed lights on a %ux%u scene: %d in view, %d with ray-traced shadows%s%s", fw, fh, n, n_rt,
               cls_v ? "" : ", no object classes (characters shade as other surfaces)", debug == 1 ? " (debug view)" : "");
    }
    plat_mutex_unlock(&G.lock);
}

void vk_wlight_release(void) {
    VkCtx *c = vk_ctx();
    if (!c || !G.tried) return;
    plat_mutex_lock(&G.lock);
    if (G.ubo_buf) vmaDestroyBuffer(c->vma, G.ubo_buf, G.ubo_alloc), G.ubo_buf = VK_NULL_HANDLE, G.ubo_ptr = NULL;
    if (G.pipe) vkDestroyPipeline(c->device, G.pipe, NULL), G.pipe = VK_NULL_HANDLE;
    if (G.near_samp) vkDestroySampler(c->device, G.near_samp, NULL), G.near_samp = VK_NULL_HANDLE;
    if (G.layout) vkDestroyPipelineLayout(c->device, G.layout, NULL), G.layout = VK_NULL_HANDLE;
    if (G.dsl) vkDestroyDescriptorSetLayout(c->device, G.dsl, NULL), G.dsl = VK_NULL_HANDLE;
    G.tried = G.ok = G.logged = 0;
    plat_mutex_unlock(&G.lock);
}
