// World particles (all off by default): fireflies (TOTK_PARTICLES_FIREFLIES), butterflies, falling leaves, ash and
// embers, snow, drips from edges in the rain (TOTK_RAIN_DRIPS), and what the placed emitters give off (vk_emitters.c).
// Each amount is a percentage, 0 = off; with all at 0 nothing is planned or recorded.
//
// No particle is simulated or stored: shaders/particles_vs.vert works out its place, shape and light from its number
// and a clock (see there), so the CPU's part is a few numbers a frame. That makes the motion the same at every frame
// rate, lets a pause simply hold the clock, and gives the exact place of the frame before for the motion vectors. Only
// the rain drips keep something: a ring of places on the GPU where one hangs (shaders/rain_drips.comp).
//
// They are drawn where the game's bloom chain starts (the first row of vk_scene.c late[]): over the finished scene
// with its water and transparents, before the bloom, so fireflies and embers glow. They test against the game's linear
// depth in the fragment shader and fade softly where they touch a surface. Their light is the scene's: the sun or moon
// through the game's shadow maps, and its environment cube.
//
// Upscalers and frame generation: where DLSS or FSR runs after this point its input holds the particles, so they are
// drawn with the scene's jitter, and once more into the motion vector image as the last step of scene_motion.c
// (vk_particles_motion). Where DLAA already ran before the effects they are drawn over its picture, without jitter.
// The numbers of a frame are fixed when its late job is planned (vk_particles_plan) and live in a slot the jobs name
// (VkExecJob.part), so the chunks of a parallel replay may record in any order.
//
// When they show (TOTK_PARTICLES_WHEN): "auto" follows world_state.c. Fireflies come at night and butterflies by day,
// both in dry weather; leaves fall in the open country; ash and embers belong to Eldin; snow needs snowfall; drips need
// rain and go on for a while after it. None of them in the Depths, in caves (the game's cave weather) or in houses (the
// game's interior mask, per pixel). "always" shows each kind at any time and place.
#include "vk_particles.h"

#include <math.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "particles_fs_spv.h"
#include "particles_mv_spv.h"
#include "particles_vs_spv.h"
#include "platform/platform.h"
#include "rain_drips_spv.h"
#include "vk.h"
#include "vk_dlaa.h"
#include "vk_emitters.h"
#include "vk_exec.h"
#include "vk_prof.h"
#include "world_state.h"

enum { SLOTS = 8, UBO_STRIDE = 512, DRIPS = 1024, MAX_DRAWS = PART_KINDS + MAX_EMITTERS };
#define CLOCK_WRAP 1024.0        // the shaders' clock (s); every speed and swing there is a whole number of turns in it
#define ENV_LEVEL 3              // the environment cube's level the light is read from: 8x8 texels a face
#define DRIP_TRIES 2600.0        // places a second rain_drips.comp looks at for an edge, at 100 %

// The kinds around the camera at 100 %: how many fill the box, its sides, the size of one, the brightness of its own
// light in the scene colour's units (the sun's is about 10 by day), and how much of the wind it takes
static const struct { const char *key; int count, verts; float box[3], size, glow, wind; } K[PART_KINDS] = {
    [PART_FIREFLY]   = {"TOTK_PARTICLES_FIREFLIES", 900, 6, {40, 14, 40}, 0.12f, 10.0f, 0.0f},
    [PART_BUTTERFLY] = {"TOTK_PARTICLES_BUTTERFLIES", 420, 12, {34, 14, 34}, 0.085f, 0.0f, 0.0f},
    [PART_LEAF]      = {"TOTK_PARTICLES_LEAVES", 900, 6, {32, 16, 32}, 0.065f, 0.0f, 1.0f},
    [PART_ASH]       = {"TOTK_PARTICLES_ASH", 4200, 6, {28, 16, 28}, 0.014f, 14.0f, 0.7f},
    [PART_SNOW]      = {"TOTK_PARTICLES_SNOW", 14000, 6, {26, 14, 26}, 0.016f, 0.0f, 0.8f},
    [PART_DRIP]      = {"TOTK_RAIN_DRIPS", DRIPS, 6, {0, 0, 0}, 0.014f, 0.0f, 0.0f},
    [PART_SPARKLE]   = {NULL, 0, 6, {0, 0, 0}, 0.035f, 7.0f, 0.0f},
};
// An emitter's particles at 100 % for a reach of 4 m, and the height of its column (m)
static const struct { int count; float height; } EM[PART_KINDS] = {
    [PART_FIREFLY] = {40, 2.4f}, [PART_BUTTERFLY] = {16, 2.0f}, [PART_LEAF] = {40, 5.0f},
    [PART_ASH] = {260, 4.0f},    [PART_SNOW] = {500, 5.0f},     [PART_SPARKLE] = {90, 2.5f},
};

// shaders/particles.glsl Part and PC
typedef struct {
    float view[12], pview[12], proj[4], size[4], jit[4], dcam[4], time[4], sun[4], sunc[4], player[4], cam[4], splits[4],
        m[64];
} PartUBO;
typedef struct { float box[4], off[4], wind[4], par[4]; } PartPC;
_Static_assert(sizeof(PartUBO) <= UBO_STRIDE, "the uniform block fits its slot");

typedef struct {
    uint64_t frame;
    PartUBO u;
    int ndraws, drip_draw, clear_drips;
    struct { PartPC pc; uint32_t verts, count; } d[MAX_DRAWS];
    PartPC drip_pc;   // the search for new drips: box[0] places to look at, 0: none
    VkExecTarget depth, shadow, cube, interior;
} Slot;

static struct {   // the replay's thread alone, as it plans
    Slot s[SLOTS];
    unsigned next;
    unsigned seen;
    float amount[PART_KINDS];
    int always, any;
    float lens;                  // the rain on the lens (vk_rain_lens.c): the setting
    float lens_wet, lens_clock;  // atomics, for its draw on another thread
    double clock;
    double wind[2];              // the wind's path since the start (m)
    float show[PART_KINDS];      // 0..1: how much of a kind the time, weather and place let show
    float wet;                   // 0..1: rises in rain, dries after it
    int primed;
    double tries;                // the fraction of a drip search left over
    uint32_t seed;
    // the frame before
    uint64_t last_frame;
    float pview[12], ppx, ppy;
    double pcam[3];
    int logged;
} P = {.seen = ~0u};

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static float ramp(float a, float b, float x) {   // 0 at a .. 1 at b, smooth; b may be below a
    float t = clampf((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

static void read_cfg(void) {
    unsigned v = cfg_version();
    if (__atomic_load_n(&P.seen, __ATOMIC_ACQUIRE) == v) return;
    int any = 0;
    for (int i = 0; i < PART_KINDS; i++) {
        double a = K[i].key ? cfg_double(K[i].key) : 0.0;
        P.amount[i] = a > 0.0 ? (float)(a > 300.0 ? 3.0 : a / 100.0) : 0.0f;
        any |= P.amount[i] > 0.0f;
    }
    double l = cfg_double("TOTK_RAIN_LENS");
    P.lens = l > 0.0 ? (float)(l > 200.0 ? 2.0 : l / 100.0) : 0.0f;
    any |= P.lens > 0.0f;
    P.always = !strcmp(cfg_value("TOTK_PARTICLES_WHEN"), "always");
    __atomic_store_n(&P.any, any, __ATOMIC_RELAXED);
    __atomic_store_n(&P.seen, v, __ATOMIC_RELEASE);
}

int vk_particles_wanted(void) {
    read_cfg();
    return __atomic_load_n(&P.any, __ATOMIC_RELAXED) || vk_emitters_wanted();
}

int vk_particles_lens(float *wet, float *clock, int *in_houses) {
    read_cfg();
    if (P.lens <= 0.0f) return 0;
    __atomic_load(&P.lens_wet, wet, __ATOMIC_RELAXED);
    __atomic_load(&P.lens_clock, clock, __ATOMIC_RELAXED);
    *in_houses = P.always;
    return *wet > 0.004f;
}

// ---- When and where

// Eldin's volcanic country round Death Mountain: 1 inside, fading over its rim (world x, z)
static float eldin(const float p[3]) {
    float dx = p[0] - 2100.0f, dz = p[2] + 2500.0f;
    return ramp(1250.0f, 950.0f, sqrtf(dx * dx + dz * dz));
}
// The Gerudo desert's sand
static float desert(const float p[3]) {
    return ramp(-2500.0f, -2900.0f, p[0]) * ramp(1400.0f, 1800.0f, p[2]);
}

static void show_target(const WorldState *w, float out[PART_KINDS], float *rain) {
    memset(out, 0, sizeof(float) * PART_KINDS);
    *rain = 0.0f;
    if (!w->ok) return;
    int t = w->weather;
    *rain = t == WS_RAIN ? 0.7f : t == WS_HEAVY_RAIN || t == WS_THUNDER_RAIN ? 1.0f : t == WS_SUNSHOWER ? 0.5f : 0.0f;
    float snowfall = t == WS_SNOW ? 0.6f : t == WS_HEAVY_SNOW || t == WS_SUPER_HEAVY_SNOW ? 1.0f : 0.0f;
    float open = (1.0f - ramp(0.05f, 0.4f, w->cave)) * (w->player[1] < -250.0f ? 0.0f : 1.0f);
    float dry = t == WS_CLEAR || t == WS_CLOUDY || t == WS_WEATHER_UNKNOWN ? 1.0f : 0.0f;
    float h = w->hour, night = h > 12.0f ? ramp(19.0f, 20.5f, h) : ramp(5.0f, 4.0f, h);
    float day = ramp(6.0f, 7.5f, h) * ramp(18.5f, 17.0f, h);
    // Below the snow line of Hyrule's mountains, or up on the sky islands
    float mild = w->player[1] > 900.0f ? 1.0f : ramp(520.0f, 400.0f, w->player[1]);
    float el = eldin(w->player), land = mild * (1.0f - el) * (1.0f - desert(w->player));
    out[PART_FIREFLY] = night * dry * open * land;
    out[PART_BUTTERFLY] = day * dry * open * land;
    out[PART_LEAF] = open * land * (snowfall > 0.0f ? 0.0f : 1.0f);
    out[PART_ASH] = open * el;
    out[PART_SNOW] = open * snowfall;
    out[PART_DRIP] = open;
    *rain *= open;
}

// ---- The frame's numbers

static double wrap1(double v) { return v - floor(v); }

void vk_particles_plan(VkExecJob *j) {
    j->part = 0;
    if (!vk_particles_wanted()) return;
    const VkFrame *f = &j->fr;
    uint64_t now = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    if (!f->ok || j->scene.samples != 1 || j->depth.width != j->scene.width || j->depth.height != j->scene.height) return;
    WorldState w;
    world_state_get(&w);
    int follows = P.last_frame && now - P.last_frame == 1;
    // The clock: the game's own step, so slow motion slows the particles too; none in a pause, nor for a second scene
    // of one frame
    double dt = frame_step_now_s();
    if (!(dt > 0.0) || w.paused || P.last_frame == now) dt = 0.0;
    if (dt > 0.1) dt = 0.1;
    P.clock += dt;
    if (P.clock >= CLOCK_WRAP) P.clock -= CLOCK_WRAP;

    float show[PART_KINDS], rain;
    show_target(&w, show, &rain);
    if (P.always) {
        for (int i = 0; i < PART_KINDS; i++) show[i] = 1.0f;
        rain = 1.0f;
    }
    float ease = P.primed ? 1.0f - expf(-(float)dt / 1.5f) : 1.0f;
    for (int i = 0; i < PART_KINDS; i++) P.show[i] += (show[i] - P.show[i]) * ease;
    P.wet += (rain - P.wet) * (P.primed ? 1.0f - expf(-(float)dt / (rain > P.wet ? 3.0f : 14.0f)) : 1.0f);
    if (w.ok || P.always) P.primed = 1;
    float lw = w.covered ? 0.0f : P.wet * P.lens, lc = (float)P.clock;
    __atomic_store(&P.lens_wet, &lw, __ATOMIC_RELAXED);
    __atomic_store(&P.lens_clock, &lc, __ATOMIC_RELAXED);

    // The wind turns slowly and blows harder in bad weather
    double blow = w.ok && w.weather >= WS_RAIN ? 1.9 : 0.8, ang = 0.6 + 0.7 * sin(P.clock * (2.0 * 3.14159265358979 * 3.0 / CLOCK_WRAP));
    double gust = 1.0 + 0.45 * sin(P.clock * (2.0 * 3.14159265358979 * 61.0 / CLOCK_WRAP));
    double wx = cos(ang) * blow * gust * dt, wz = sin(ang) * blow * gust * dt;
    P.wind[0] += wx, P.wind[1] += wz;

    Slot *s = &P.s[P.next % SLOTS];
    uint8_t name = (uint8_t)(P.next % SLOTS + 1);
    double cam[3] = {f->cam_world[0], f->cam_world[1], f->cam_world[2]};
    s->ndraws = 0, s->drip_draw = -1, s->drip_pc.box[0] = 0.0f, s->clear_drips = 0;
    for (int i = 0; i < PART_DRIP; i++) {
        float a = P.show[i];
        int n = (int)(P.amount[i] * (float)K[i].count + 0.5f);
        if (n <= 0 || a < 0.004f) continue;
        PartPC *pc = &s->d[s->ndraws].pc;
        *pc = (PartPC){.box = {K[i].box[0], K[i].box[1], K[i].box[2]},
                       .wind = {(float)(wx * K[i].wind), 0.0f, (float)(wz * K[i].wind), a},
                       .par = {K[i].size, K[i].glow, P.always ? 0.0f : 1.0f, (float)(i + 1)}};
        for (int k = 0; k < 3; k++) {
            double drift = k == 0 ? P.wind[0] : k == 2 ? P.wind[1] : 0.0;
            pc->off[k] = (float)wrap1((drift * K[i].wind - cam[k]) / K[i].box[k]);
        }
        pc->off[3] = (float)i;
        s->d[s->ndraws].verts = (uint32_t)K[i].verts, s->d[s->ndraws++].count = (uint32_t)n;
    }
    Emitter em[MAX_EMITTERS];
    int nem = vk_emitters_list(em);
    for (int i = 0; i < nem; i++) {
        double d[3] = {em[i].pos[0] - cam[0], em[i].pos[1] - cam[1], em[i].pos[2] - cam[2]};
        double far2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
        if (far2 > 160.0 * 160.0) continue;
        int kd = em[i].kind;
        float area = em[i].reach / 4.0f, n = (float)EM[kd].count * em[i].amount / 100.0f * clampf(area * area, 0.25f, 8.0f);
        PartPC *pc = &s->d[s->ndraws].pc;
        *pc = (PartPC){.box = {0.0f, em[i].reach, EM[kd].height}, .off = {(float)d[0], (float)d[1], (float)d[2], (float)kd},
                       .wind = {0, 0, 0, 1.0f - ramp(120.0f, 160.0f, (float)sqrt(far2))},
                       .par = {K[kd].size, K[kd].glow, 0.0f, (float)(100 + em[i].serial % 1000)}};
        s->d[s->ndraws].verts = (uint32_t)K[kd].verts, s->d[s->ndraws++].count = (uint32_t)(n < 1.0f ? 1.0f : n);
    }
    if (P.amount[PART_DRIP] > 0.0f && P.show[PART_DRIP] > 0.004f) {
        P.tries += dt * DRIP_TRIES * P.amount[PART_DRIP] * P.wet;
        double whole = floor(P.tries);
        P.tries -= whole;
        PartPC pc = {.box = {(float)(whole > 1024.0 ? 1024.0 : whole), DRIPS}, .off = {0, 0, 0, PART_DRIP},
                     .wind = {0, 0, 0, P.show[PART_DRIP]},
                     .par = {K[PART_DRIP].size, 0.0f, P.always ? 0.0f : 1.0f, (float)(++P.seed & 0xffff)}};
        s->drip_pc = pc;
        s->drip_draw = s->ndraws;
        pc.par[3] = PART_DRIP + 1;
        s->d[s->ndraws].pc = pc, s->d[s->ndraws].verts = 6, s->d[s->ndraws++].count = DRIPS;
    }

    if (P.lens > 0.0f && s->drip_pc.box[0] < 1.0f) {   // its first run keeps the interior's share for the lens
        s->drip_pc = (PartPC){.box = {1.0f, DRIPS, 1.0f}, .par = {0, 0, 1.0f, 0}};
    }

    PartUBO *u = &s->u;
    memset(u, 0, sizeof *u);
    float wd = (float)j->scene.width, ht = (float)j->scene.height;
    memcpy(u->view, f->view, sizeof u->view);
    memcpy(u->pview, follows ? P.pview : f->view, sizeof u->pview);
    u->proj[0] = f->px, u->proj[1] = f->py, u->proj[2] = vk_depth_near(f->znear), u->proj[3] = f->zfar;
    u->size[0] = wd, u->size[1] = ht, u->size[2] = 1.0f / wd, u->size[3] = 1.0f / ht;
    vk_dlaa_pending_jitter(u->jit);
    u->jit[2] = follows ? P.ppx : f->px, u->jit[3] = follows ? P.ppy : f->py;
    for (int k = 0; k < 3; k++) u->dcam[k] = follows ? (float)(cam[k] - P.pcam[k]) : 0.0f, u->cam[k] = f->cam_world[k];
    u->dcam[3] = (float)dt;
    const VkTexImage *sh = j->shadow.img, *env = j->sky_cube.img, *in = j->interior.img;
    int has_sh = sh && sh->layers >= 4 && sh->samples == 1 && sh->usage & VK_IMAGE_USAGE_SAMPLED_BIT && f->sun_ok;
    int has_env = env && env->view_type == VK_IMAGE_VIEW_TYPE_CUBE && env->layers == 6 && env->samples == 1 &&
                  env->levels > ENV_LEVEL && env->usage & VK_IMAGE_USAGE_SAMPLED_BIT;
    int has_in = in && j->interior.samples == 1 && !j->interior.is3d && in->usage & VK_IMAGE_USAGE_SAMPLED_BIT;
    u->time[0] = (float)P.clock, u->time[1] = has_sh ? clampf(f->sun_world[1], 0.05f, 1.0f) : 0.0f;
    u->time[2] = has_in ? 1.0f : 0.0f, u->time[3] = has_env ? 1.0f : 0.0f;
    memcpy(u->sun, f->sun_world, sizeof f->sun_world);
    memcpy(u->sunc, f->sun_color, sizeof f->sun_color);
    if (w.ok) {
        for (int k = 0; k < 3; k++) u->player[k] = (float)(w.player[k] - cam[k]);
        u->player[3] = 1.0f;
    }
    memcpy(u->splits, f->shadow_split, sizeof f->shadow_split);
    memcpy(u->m, f->shadow_m, sizeof u->m);
    s->depth = j->depth;
    s->shadow = has_sh ? j->shadow : (VkExecTarget){0};
    s->cube = has_env ? j->sky_cube : (VkExecTarget){0};
    s->interior = has_in ? j->interior : (VkExecTarget){0};
    s->frame = now;

    memcpy(P.pview, f->view, sizeof P.pview);
    memcpy(P.pcam, cam, sizeof P.pcam);
    P.ppx = f->px, P.ppy = f->py;
    P.last_frame = now;
    if (!s->ndraws && P.lens <= 0.0f) return;
    if (!P.logged) {
        P.logged = 1;
        rt_log("vk: particles on a %ux%u scene: %d draws, shadow maps %s, environment %s, interior mask %s", j->scene.width,
               j->scene.height, s->ndraws, has_sh ? "yes" : "no", has_env ? "yes" : "no", has_in ? "yes" : "no");
    }
    P.next++;
    __atomic_store_n(&s->frame, now, __ATOMIC_RELEASE);
    j->part = name;
}

uint8_t vk_particles_planned(void) {
    if (!P.next || !vk_particles_wanted()) return 0;
    unsigned at = (P.next - 1) % SLOTS;
    return P.s[at].frame == __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED) ? (uint8_t)(at + 1) : 0;
}

// ---- Vulkan

static struct {
    PlatMutex lock;
    int tried, ok, drips_fresh;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline p_draw, p_mv, p_find;
    VkFormat draw_fmt;
    VkSampler near_samp, lin_samp;
    VkBuffer ubo, drips;
    VmaAllocation ubo_mem, drips_mem;
    uint8_t *ubo_ptr;
    // stand-ins for an input the frame does not have: the block tells the shaders not to read them
    VkImage none_img;
    VmaAllocation none_mem;
    VkImageView none_2d, none_arr, none_cube;
} G = {.lock = PLAT_MUTEX_INIT};

enum { STAGES = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT };

static int make_module(VkCtx *c, const uint32_t *code, size_t bytes, VkShaderModule *m) {
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = bytes, .pCode = code};
    return vkCreateShaderModule(c->device, &mi, NULL, m) == VK_SUCCESS;
}

static VkPipeline make_draw(VkCtx *c, VkFormat fmt, const uint32_t *fs, size_t fs_bytes, int blend) {
    VkShaderModule vm = VK_NULL_HANDLE, fm = VK_NULL_HANDLE;
    VkPipeline p = VK_NULL_HANDLE;
    if (make_module(c, particles_vs_spv, sizeof particles_vs_spv, &vm) && make_module(c, fs, fs_bytes, &fm)) {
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
                                                   .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
        VkPipelineColorBlendAttachmentState ba = {
            .blendEnable = blend ? VK_TRUE : VK_FALSE, .srcColorBlendFactor = VK_BLEND_FACTOR_ONE,
            .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, .colorBlendOp = VK_BLEND_OP_ADD,
            .srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO, .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
            .alphaBlendOp = VK_BLEND_OP_ADD,
            .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | (blend ? VK_COLOR_COMPONENT_B_BIT : 0)};
        VkPipelineColorBlendStateCreateInfo bs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
                                                  .attachmentCount = 1, .pAttachments = &ba};
        VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT_WITH_COUNT, VK_DYNAMIC_STATE_SCISSOR_WITH_COUNT};
        VkPipelineDynamicStateCreateInfo dy = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
                                               .dynamicStateCount = 2, .pDynamicStates = dyn};
        VkPipelineRenderingCreateInfo ri = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
                                            .colorAttachmentCount = 1, .pColorAttachmentFormats = &fmt};
        VkGraphicsPipelineCreateInfo gi = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &ri,
                                           .stageCount = 2, .pStages = st, .pVertexInputState = &vi,
                                           .pInputAssemblyState = &ia, .pViewportState = &vp, .pRasterizationState = &rs,
                                           .pMultisampleState = &ms, .pColorBlendState = &bs, .pDynamicState = &dy,
                                           .layout = G.layout};
        if (vkCreateGraphicsPipelines(c->device, VK_NULL_HANDLE, 1, &gi, NULL, &p) != VK_SUCCESS) p = VK_NULL_HANDLE;
    }
    if (vm) vkDestroyShaderModule(c->device, vm, NULL);
    if (fm) vkDestroyShaderModule(c->device, fm, NULL);
    return p;
}

static int make_view(VkCtx *c, VkImageViewType type, uint32_t layers, VkImageView *out) {
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = G.none_img, .viewType = type,
                                .format = VK_FORMAT_R8G8B8A8_UNORM,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, layers}};
    return vkCreateImageView(c->device, &vi, NULL, out) == VK_SUCCESS;
}

static int init(VkCtx *c) {   // under G.lock
    G.tried = 1;
    G.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    // the block, depth, shadow maps, environment, interior mask, drips
    VkDescriptorSetLayoutBinding b[6];
    for (uint32_t i = 0; i < 6; i++)
        b[i] = (VkDescriptorSetLayoutBinding){.binding = i, .descriptorCount = 1,
                                              .descriptorType = i == 0 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                                                              : i == 5 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER
                                                                       : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                              .stageFlags = STAGES};
    VkDescriptorSetLayoutCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                           .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                           .bindingCount = 6, .pBindings = b};
    VkPushConstantRange pr = {STAGES, 0, sizeof(PartPC)};
    VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &G.dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    VkSamplerCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_LINEAR,
                              .minFilter = VK_FILTER_LINEAR, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 0};
    VkSamplerCreateInfo ni = si;
    ni.magFilter = ni.minFilter = VK_FILTER_NEAREST;
    VkBufferCreateInfo ub = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = SLOTS * UBO_STRIDE,
                             .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT};
    VmaAllocationCreateInfo ua = {.usage = VMA_MEMORY_USAGE_AUTO,
                                  .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                                           VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VkBufferCreateInfo db = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 16 + DRIPS * 16,
                             .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo da = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT,
                            .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {1, 1, 1},
                            .mipLevels = 1, .arrayLayers = 6, .samples = VK_SAMPLE_COUNT_1_BIT,
                            .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_SAMPLED_BIT};
    VmaAllocationInfo inf = {0};
    VkShaderModule m = VK_NULL_HANDLE;
    int ok = G.push && vkCreateDescriptorSetLayout(c->device, &dci, NULL, &G.dsl) == VK_SUCCESS &&
             vkCreatePipelineLayout(c->device, &li, NULL, &G.layout) == VK_SUCCESS &&
             vkCreateSampler(c->device, &si, NULL, &G.lin_samp) == VK_SUCCESS &&
             vkCreateSampler(c->device, &ni, NULL, &G.near_samp) == VK_SUCCESS &&
             vmaCreateBuffer(c->vma, &ub, &ua, &G.ubo, &G.ubo_mem, &inf) == VK_SUCCESS &&
             vmaCreateBuffer(c->vma, &db, &da, &G.drips, &G.drips_mem, NULL) == VK_SUCCESS &&
             vmaCreateImage(c->vma, &ii, &da, &G.none_img, &G.none_mem, NULL) == VK_SUCCESS &&
             make_view(c, VK_IMAGE_VIEW_TYPE_2D, 1, &G.none_2d) &&
             make_view(c, VK_IMAGE_VIEW_TYPE_2D_ARRAY, 4, &G.none_arr) &&
             make_view(c, VK_IMAGE_VIEW_TYPE_CUBE, 6, &G.none_cube) &&
             make_module(c, rain_drips_spv, sizeof rain_drips_spv, &m);
    if (ok) {
        VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                          .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                    .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
                                          .layout = G.layout};
        ok = vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, NULL, &G.p_find) == VK_SUCCESS;
        vkDestroyShaderModule(c->device, m, NULL);
    }
    if (ok) ok = (G.p_mv = make_draw(c, VK_FORMAT_R16G16_SFLOAT, particles_mv_spv, sizeof particles_mv_spv, 0)) != VK_NULL_HANDLE;
    if (!ok) {
        rt_log("vk: particles off: their pipelines could not be created");
        return 0;
    }
    G.ubo_ptr = (uint8_t *)inf.pMappedData;
    VkCommandBuffer cb = vk_upload_begin();
    VkImageMemoryBarrier2 ib = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                                .srcStageMask = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
                                .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                .dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                                .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = G.none_img,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 6}};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1,
                           .pImageMemoryBarriers = &ib};
    vkCmdPipelineBarrier2(cb, &di);
    vk_upload_end();
    G.drips_fresh = 1;
    return G.ok = 1;
}

static void barrier(VkCommandBuffer cb, VkPipelineStageFlags2 ss, VkAccessFlags2 sa, VkPipelineStageFlags2 ds,
                    VkAccessFlags2 da) {
    VkMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = ss, .srcAccessMask = sa,
                          .dstStageMask = ds, .dstAccessMask = da};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &d);
}

typedef struct { VkImageView depth, shadow, cube, interior; } Views;

// The slot's inputs as they are now: a chunk of a parallel replay may run after an image was made again
static const VkTexImage *img_of(const VkExecTarget *t) { return t->tex ? vk_texture_get(t->tex) : NULL; }

static int views_of(const Slot *s, Views *v) {
    const VkTexImage *d = img_of(&s->depth), *sh = img_of(&s->shadow), *cu = img_of(&s->cube), *in = img_of(&s->interior);
    v->depth = d ? vk_exec_target_view(d, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0)
                 : VK_NULL_HANDLE;
    v->shadow = sh ? vk_exec_target_view(sh, sh->format, VK_IMAGE_VIEW_TYPE_2D_ARRAY, VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 4, 0)
                   : G.none_arr;
    v->cube = cu ? vk_exec_target_view(cu, cu->format, VK_IMAGE_VIEW_TYPE_CUBE, VK_IMAGE_ASPECT_COLOR_BIT, ENV_LEVEL, 0, 6, 0)
                 : G.none_cube;
    v->interior = in ? vk_exec_target_view(in, s->interior.format, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0)
                     : G.none_2d;
    return v->depth && v->shadow && v->cube && v->interior;
}

static void bind(VkCommandBuffer cb, VkPipelineBindPoint bp, const Slot *s, const Views *v) {
    VkDescriptorBufferInfo ub = {G.ubo, (VkDeviceSize)(s - P.s) * UBO_STRIDE, sizeof(PartUBO)}, db = {G.drips, 0, VK_WHOLE_SIZE};
    VkDescriptorImageInfo ii[4] = {{G.near_samp, v->depth, VK_IMAGE_LAYOUT_GENERAL},
                                   {G.near_samp, v->shadow, VK_IMAGE_LAYOUT_GENERAL},
                                   {G.lin_samp, v->cube, VK_IMAGE_LAYOUT_GENERAL},
                                   {G.lin_samp, v->interior, VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet w[6];
    for (uint32_t i = 0; i < 6; i++) {
        w[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = i, .descriptorCount = 1,
                                      .descriptorType = i == 0 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                                                      : i == 5 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER
                                                               : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER};
        if (i == 0) w[i].pBufferInfo = &ub;
        else if (i == 5) w[i].pBufferInfo = &db;
        else w[i].pImageInfo = &ii[i - 1];
    }
    rec_push(G.push, cb, bp, G.layout, 0, 6, w);
}

static void draw_all(VkExec *ex, const Slot *s, const Views *v, VkPipeline p, VkImageView target, uint32_t w, uint32_t h) {
    VkCommandBuffer cb = ex->cb;
    VkRenderingAttachmentInfo ca = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = target,
                                    .imageLayout = VK_IMAGE_LAYOUT_GENERAL, .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
                                    .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
    VkRenderingInfo ri = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, {w, h}}, .layerCount = 1,
                          .colorAttachmentCount = 1, .pColorAttachments = &ca};
    vkCmdBeginRendering(cb, &ri);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
    VkViewport vp = {0.0f, 0.0f, (float)w, (float)h, 0.0f, 1.0f};
    VkRect2D sc = {{0, 0}, {w, h}};
    vkCmdSetViewportWithCount(cb, 1, &vp);
    vkCmdSetScissorWithCount(cb, 1, &sc);
    bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s, v);
    for (int i = 0; i < s->ndraws; i++) {
        vkCmdPushConstants(cb, G.layout, STAGES, 0, sizeof(PartPC), &s->d[i].pc);
        vkCmdDraw(cb, s->d[i].verts, s->d[i].count, 0, 0);
    }
    vkCmdEndRendering(cb);
    ex->recorded += 6 + 2 * s->ndraws;
}

void vk_particles_exec(VkExec *ex, const VkExecJob *j) {
    if (!j->part || !j->scene.img) return;
    const Slot *s = &P.s[j->part - 1];
    VkCtx *c = vk_ctx();
    plat_mutex_lock(&G.lock);
    if (!G.tried) init(c);
    if (G.ok && (!G.p_draw || G.draw_fmt != j->scene.format)) {
        if (G.p_draw) {
            vkDeviceWaitIdle(c->device);   // another scene format: not seen in play
            vkDestroyPipeline(c->device, G.p_draw, NULL);
        }
        G.p_draw = make_draw(c, j->scene.format, particles_fs_spv, sizeof particles_fs_spv, 1);
        G.draw_fmt = j->scene.format;
    }
    VkImageView scene_v = vk_exec_target_view(j->scene.img, j->scene.format, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT,
                                              0, 0, 1, 0);
    Views v;
    if (!G.ok || !G.p_draw || !scene_v || !views_of(s, &v)) {
        plat_mutex_unlock(&G.lock);
        return;
    }
    memcpy(G.ubo_ptr + (s - P.s) * UBO_STRIDE, &s->u, sizeof s->u);
    vmaFlushAllocation(c->vma, G.ubo_mem, (VkDeviceSize)(s - P.s) * UBO_STRIDE, sizeof s->u);
    VkCommandBuffer cb = ex->cb;
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VS = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT,
                                ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                CA = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    const VkAccessFlags2 SW = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, SR = VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
    VkProfSpan span = vk_prof_begin(cb, PROF_PARTICLES);
    if (G.drips_fresh) {   // no drop hangs anywhere yet: a time below 0
        G.drips_fresh = 0;
        vkCmdFillBuffer(cb, G.drips, 0, 16, 0);
        vkCmdFillBuffer(cb, G.drips, 16, VK_WHOLE_SIZE, 0xbf800000u);
        barrier(cb, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, CS | VS, SR | SW);
        ex->recorded += 2;
    }
    if (s->drip_pc.box[0] >= 1.0f) {
        barrier(cb, VS, 0, CS, SR | SW);   // the frame before has read them
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.p_find);
        bind(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s, &v);
        vkCmdPushConstants(cb, G.layout, STAGES, 0, sizeof(PartPC), &s->drip_pc);
        vkCmdDispatch(cb, ((uint32_t)s->drip_pc.box[0] + 15) / 16, 1, 1);
        barrier(cb, CS, SW, CS | VS | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, SR | SW);
        ex->recorded += 6;
    }
    if (s->ndraws) draw_all(ex, s, &v, G.p_draw, scene_v, j->scene.width, j->scene.height);
    vk_prof_end(cb, &span, (uint32_t)s->ndraws);
    vk_texture_storage_written(j->scene.img);   // a write-back snapshot of the scene colour made before is stale
    barrier(cb, CA, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, ALL, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    ex->recorded++;
    plat_mutex_unlock(&G.lock);
}

void vk_particles_motion(VkExec *ex, uint8_t part, VkImageView mv_view, uint32_t w, uint32_t h) {

    if (!part) return;
    const Slot *s = &P.s[part - 1];
    if ((uint32_t)s->u.size[0] != w || (uint32_t)s->u.size[1] != h) return;
    plat_mutex_lock(&G.lock);
    Views v;
    if (G.ok && s->ndraws && views_of(s, &v)) {
        const VkPipelineStageFlags2 ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        const VkAccessFlags2 RW = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
        barrier(ex->cb, ALL, RW, ALL, RW);
        draw_all(ex, s, &v, G.p_mv, mv_view, w, h);
        barrier(ex->cb, ALL, RW, ALL, RW);
        ex->recorded += 2;
    }
    plat_mutex_unlock(&G.lock);
}

VkBuffer vk_particles_drips(void) {
    plat_mutex_lock(&G.lock);
    VkBuffer b = G.ok && !G.drips_fresh ? G.drips : VK_NULL_HANDLE;
    plat_mutex_unlock(&G.lock);
    return b;
}

void vk_particles_release(void) {
    VkCtx *c = vk_ctx();
    if (!c || !G.tried) return;
    plat_mutex_lock(&G.lock);
    if (G.p_draw) vkDestroyPipeline(c->device, G.p_draw, NULL), G.p_draw = VK_NULL_HANDLE;
    if (G.p_mv) vkDestroyPipeline(c->device, G.p_mv, NULL), G.p_mv = VK_NULL_HANDLE;
    if (G.p_find) vkDestroyPipeline(c->device, G.p_find, NULL), G.p_find = VK_NULL_HANDLE;
    if (G.none_2d) vkDestroyImageView(c->device, G.none_2d, NULL), G.none_2d = VK_NULL_HANDLE;
    if (G.none_arr) vkDestroyImageView(c->device, G.none_arr, NULL), G.none_arr = VK_NULL_HANDLE;
    if (G.none_cube) vkDestroyImageView(c->device, G.none_cube, NULL), G.none_cube = VK_NULL_HANDLE;
    if (G.none_img) vmaDestroyImage(c->vma, G.none_img, G.none_mem), G.none_img = VK_NULL_HANDLE;
    if (G.ubo) vmaDestroyBuffer(c->vma, G.ubo, G.ubo_mem), G.ubo = VK_NULL_HANDLE, G.ubo_ptr = NULL;
    if (G.drips) vmaDestroyBuffer(c->vma, G.drips, G.drips_mem), G.drips = VK_NULL_HANDLE;
    if (G.near_samp) vkDestroySampler(c->device, G.near_samp, NULL), G.near_samp = VK_NULL_HANDLE;
    if (G.lin_samp) vkDestroySampler(c->device, G.lin_samp, NULL), G.lin_samp = VK_NULL_HANDLE;
    if (G.layout) vkDestroyPipelineLayout(c->device, G.layout, NULL), G.layout = VK_NULL_HANDLE;
    if (G.dsl) vkDestroyDescriptorSetLayout(c->device, G.dsl, NULL), G.dsl = VK_NULL_HANDLE;
    G.tried = G.ok = 0;
    plat_mutex_unlock(&G.lock);
}
