// See upscaler.h.
#include "upscaler.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "ngx.h"
#include "platform/platform.h"
#include "vk_dlaa.h"
#include "vk_ffx.h"
#include "vk_fsr3.h"
#include "vk_mblur.h"
#include "vk_rec.h"
#include "vk_taa.h"

// ---- which one
static const struct { const char *setting, *name; } ENGINES[] = {
    [UPSCALER_OFF] = {"off", "none"},        [UPSCALER_DLSS] = {"dlss", "DLSS"}, [UPSCALER_FSR3] = {"fsr3", "FSR 3.1"},
    [UPSCALER_FSR4] = {"fsr4", "FSR 4"}, [UPSCALER_TAA] = {"taa", "TAA"}};
const char *upscaler_name(int engine) { return ENGINES[engine].name; }

// The one the settings name when the game starts stays the engine of the run: DLSS and FSR 4 need extensions a device
// only gets when it is made, and nobody else should pay for loading them.
int vk_upscaler_engine(void) {
    static int picked = -1;
    if (picked >= 0) return picked;
    const char *wanted = cfg_scene_upscaler();
    int e = UPSCALER_TAA;
    while (e > UPSCALER_OFF && strcmp(ENGINES[e].setting, wanted)) e--;
#ifndef _WIN32
    if (e == UPSCALER_FSR4) {
        rt_log("upscaler: AMD has FSR 4 for Windows only: off");
        e = UPSCALER_OFF;
    }
#endif
    return picked = e;
}

// Asked all through the frame, so the setting is read again only after one changed
int vk_upscaler_on(void) {
    static uint64_t known;       // the settings' version + 1, and the answer in bit 0
    const uint64_t version = (uint64_t)cfg_version() + 1;
    uint64_t k = __atomic_load_n(&known, __ATOMIC_RELAXED);
    if (k >> 1 != version) {
        const int e = vk_upscaler_engine();
        k = version << 1 | (e && !strcmp(cfg_scene_upscaler(), ENGINES[e].setting));
        __atomic_store_n(&known, k, __ATOMIC_RELAXED);
    }
    return k & 1;
}

int vk_dlaa_wanted(void) { return vk_upscaler_engine() == UPSCALER_DLSS; }
int vk_dlaa_available(void) { return vk_dlaa_wanted() && ngx_ready(); }

int upscaler_can_run(void) {
    switch (vk_upscaler_engine()) {
    case UPSCALER_DLSS: return ngx_ready();
    case UPSCALER_FSR4: return vk_ffx_available();
    case UPSCALER_FSR3: case UPSCALER_TAA: return 1;
    default: return 0;
    }
}

void vk_dlaa_instance_exts(const char **ext, uint32_t *n, uint32_t max) {
    if (vk_dlaa_wanted()) ngx_instance_exts(ext, n, max);
}
void vk_dlaa_device_exts(const VkExtensionProperties *have, uint32_t nhave, const char **ext, uint32_t *n, uint32_t max) {
    vk_ffx_device_exts(have, nhave, ext, n, max);   // asks for itself whether FSR 4 is the engine
    if (vk_dlaa_wanted()) ngx_device_exts(have, nhave, ext, n, max);
}

static int engine_moves;         // the engine reads the objects' motion. Set once, before the first frame
void vk_dlaa_init(void) {
    if (vk_upscaler_engine() == UPSCALER_DLSS) ngx_start();
    if (vk_upscaler_engine() == UPSCALER_FSR4) vk_ffx_init();
    engine_moves = upscaler_can_run();
}

int vk_fg_objects_on(void) {     // TOTK_FG_OBJECTS=0 (test): frame generation knows the camera's motion alone
    static int on = -1;
    if (on < 0) on = rt_knob("FG_OBJECTS", "1") != 0;
    return on && scene_use.generated;
}
int vk_objmv_wanted(void) { return engine_moves || vk_fg_objects_on() || vk_mblur_objects_wanted(); }

// For the menu. What the driver or AMD's library said counts once one was asked, which happens only at a start with that
// engine; before that the maker of the GPU and the files beside the game have to do.
int vk_upscaler_missing(int engine) {
    enum { AMD = 0x1002, NVIDIA = 0x10de };
    int there, files, asked;
    uint32_t maker;
    if (engine == UPSCALER_DLSS) {
        files = res_dlss_dll(), asked = ngx_asked(), there = ngx_ready(), maker = NVIDIA;
    } else if (engine == UPSCALER_FSR4) {
#ifndef _WIN32
        return UPSCALER_MISSING_OS;
#endif
        files = res_ffx_dlls(), asked = vk_ffx_tried(), there = vk_ffx_available(), maker = AMD;
    } else {
        return 0;
    }
    if (!files) return UPSCALER_MISSING_DLL;
    if (!asked) there = vk_ctx()->props.vendorID == maker;
    return there ? 0 : UPSCALER_MISSING_GPU;
}

// ---- settings
void upscaler_follow_settings(int runs) {
    static char mode[32];
    static unsigned read;
    static float now;
    if (read != cfg_version() + 1) {
        read = cfg_version() + 1;
        const char *wanted = cfg_value("TOTK_DLSS");
        if (strcmp(wanted, mode)) snprintf(mode, sizeof mode, "%s", wanted), res_dlss_mode(wanted);
    }
    // NVIDIA and AMD both ask for one step more than the difference in size, in place too: without it Quality looks
    // softer than DLAA. TAA keeps less of the detail, and half a step is where fine textures begin to shimmer.
    float bias = 0;
    if (runs) bias = res_dlss_lod_bias() - (vk_upscaler_engine() == UPSCALER_TAA ? 0.5f : 1.0f);
    if (bias != now) vk_sampler_dlss_bias(now = bias);
}

float upscaler_bias(void) {
    if (vk_upscaler_engine() != UPSCALER_DLSS) return 0;
    const char *v = cfg_get("TOTK_DLSS_CHAR_MASK");
    const long percent = v && *v ? strtol(v, NULL, 10) : 65;
    return percent <= 0 ? 0 : percent >= 100 ? 1 : (float)percent / 100;
}

static int dlss_model(void) {    // dlss_preset: a letter from a to m for one model in every mode, else NVIDIA's choice
    const char *v = cfg_get("TOTK_DLSS_PRESET");
    if (!v || !v[0] || v[1]) return 0;
    const int letter = (v[0] | 0x20) - 'a' + 1;
    return letter >= 1 && letter <= 13 ? letter : 0;
}

// ---- the frame
static float frame_ms(void) {    // since the last picture; as at 60 fps where there is none, or after a pause
    static uint64_t before;
    const uint64_t now = plat_now_ns();
    const double ms = before ? (double)(now - before) / 1e6 : 0;
    before = now;
    return ms > 0 && ms < 100 ? (float)ms : 16.67f;
}

static int dlss(VkExec *ex, const UpscalerFrame *f) {
    static unsigned read;
    static int model, fixed;     // what the features there are were made with
    SceneSize *s = f->size;
    int reset = f->reset;
    if (read != cfg_version() + 1) {
        read = cfg_version() + 1;
        const int m = dlss_model(), x = cfg_bool("TOTK_DLSS_FIXED_EXPOSURE");
        if (m != model || x != fixed) model = m, fixed = x, reset = 1, scene_sizes_drop_dlss();
    }
    unsigned error = 0;
    if (!s->dlss) {
        const NgxDlssSetup setup = {.w = s->w, .h = s->h, .ow = s->out_w, .oh = s->out_h, .preset = model, .fixed_exposure = fixed};
        s->dlss = ngx_dlss_make(ex->cb, &setup, &error);
        if (!s->dlss) return rt_log("upscaler: DLSS could not be set up (%08x): off until the next start", error), 0;
        reset = 1;
        rt_log("upscaler: DLSS from %ux%u to %ux%u, mode %d, model %c, exposure %s", s->w, s->h, s->out_w, s->out_h,
               ngx_dlss_mode(s->w, s->out_w), 'A' + ngx_dlss_preset(&setup) - 1, fixed ? "fixed" : "from the picture");
    }
    const NgxDlssFrame d = {.color = {f->color->image, f->color_view, f->color->format}, .depth = {f->depth->image, f->depth_view, f->depth->format},
                            .motion = {s->motion.img, s->motion.view, s->motion.fmt}, .out = {s->out.img, s->out.view, s->out.fmt},
                            .bias = {s->biased ? s->bias.img : VK_NULL_HANDLE, s->bias.view, s->bias.fmt},
                            .w = s->w, .h = s->h, .ow = s->out_w, .oh = s->out_h, .jitter = {f->shift[0], f->shift[1]}, .ms = frame_ms(), .reset = reset};
    error = ngx_dlss_run(ex->cb, s->dlss, &d);
    if (error) rt_log("upscaler: DLSS failed (%08x): off until the next start", error);
    return !error;
}

static int taa(VkExec *ex, const UpscalerFrame *f) {
    const SceneSize *s = f->size;
    const VkTaaFrame t = {.color = f->color_view, .depth = f->depth_view, .motion = s->motion.view, .out = s->out.view, .w = s->w, .h = s->h,
                          .ow = s->out_w, .oh = s->out_h, .jx = f->shift[0], .jy = f->shift[1], .reset = f->reset};
    return vk_taa_run(ex->cb, &t);
}

// AMD's two take images, not views, so the scene has to be all of its images; it always was so far.
static int fsr(VkExec *ex, const UpscalerFrame *f, int four) {
    const SceneSize *s = f->size;
    const VkExecTarget *c = f->color, *z = f->depth;
    if (c->level || c->base_layer || z->level || z->base_layer || z->format != VK_FORMAT_D32_SFLOAT)
        return rt_log("upscaler: the scene is not in images of its own"), 0;
    const VkFgScene *cam = f->camera;
    const float far_m = cam->infinite || cam->far_m <= cam->near_m ? 1e5f : cam->far_m, ms = frame_ms();
    // The game sharpens in its FXAA, which these frames go without (game_fxaa.c), so FSR does it (fsr_sharpness)
    const int percent = cfg_int("TOTK_FSR_SHARPNESS");
    const float sharp = percent < 0 ? 0 : percent > 100 ? 1 : (float)percent / 100;
    if (four) {
        const VkFfxDispatch d = {.color = {c->image, c->format, s->w, s->h}, .depth = {z->image, z->format, s->w, s->h},
                                 .mv = {s->motion.img, s->motion.fmt, s->w, s->h}, .out = {s->out.img, s->out.fmt, s->out_w, s->out_h},
                                 .jx = f->shift[0], .jy = f->shift[1], .dt_ms = ms, .cam_near = cam->near_m, .cam_far = far_m,
                                 .fov_y = cam->fov_y, .sharpness = sharp, .reset = f->reset, .fence = ex->fence};
        return vk_ffx_dispatch(ex->cb, &d);
    }
    const Fsr3Frame d = {.color = c->image, .color_format = c->format, .depth = z->image, .mv = s->motion.img, .out = s->out.img, .w = s->w,
                         .h = s->h, .ow = s->out_w, .oh = s->out_h, .jx = f->shift[0], .jy = f->shift[1], .near_m = cam->near_m,
                         .far_m = far_m, .fov_y = cam->fov_y, .dt_ms = ms, .reset = f->reset, .sharpness = sharp, .fence = ex->fence};
    return fsr3_dispatch(ex->cb, &d);
}

int upscaler_run(VkExec *ex, const UpscalerFrame *f) {
    const int e = vk_upscaler_engine();
    rec_drain();                 // the libraries record into the command buffer themselves
    if (e == UPSCALER_DLSS) return dlss(ex, f);
    if (e == UPSCALER_TAA ? taa(ex, f) : fsr(ex, f, e == UPSCALER_FSR4)) return 1;
    rt_log("upscaler: %s failed: off until the next start", ENGINES[e].name);
    return 0;
}
