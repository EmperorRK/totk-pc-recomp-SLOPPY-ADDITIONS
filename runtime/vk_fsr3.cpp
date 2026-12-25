// See vk_fsr3.h. AMD's upscaler from the FidelityFX SDK 1.1.4, called without the library AMD wraps around it. Its input is
// the lit scene before the bloom, so it runs in its mode for linear, unbounded light.
#include "vk_fsr3.h"

#include <stdio.h>

#include <FidelityFX/host/ffx_fsr3upscaler.h>

#include "ffx_host.h"
extern "C" {
#include "cfg.h"
#include "host.h"
}

static struct {
    bool made, failed;
    FfxHost host;
    FfxFsr3UpscalerContext context;
    FfxHostImages between;        // the depth and motion its first pass spreads out, and the last frame's depth: AMD leaves them to us
    FfxHostTurns turns;
    uint32_t most_w, most_h;      // the largest picture it is made for; the scene may be as large
    uint32_t w, h;                // the last picture
} fsr;

static void message(FfxMsgType type, const wchar_t *text) {
    static int left = 32;         // TOTK_FSR3_DEBUG repeats itself every frame
    char line[512];
    if (left-- <= 0) return;
    snprintf(line, sizeof line, "%ls", text);
    rt_log("fsr3: AMD's %s: %s", type == FFX_MESSAGE_TYPE_ERROR ? "error" : "warning", line);
}

// The device is idle, or nothing was recorded yet.
static void take_down(void) {
    ffx_host_images_close(&fsr.between);
    if (fsr.made) ffxFsr3UpscalerContextDestroy(&fsr.context);
    ffx_host_close(&fsr.host);
    fsr.made = false, fsr.w = fsr.h = 0;
}

static FfxErrorCode set_up(uint32_t w, uint32_t h, const char **step) {
    FfxErrorCode e;
    *step = "the backend";
    if ((e = ffx_host_open(&fsr.host, FFX_FSR3UPSCALER_CONTEXT_COUNT + 1)) != FFX_OK) return e;   // and one for the images between

    // As it is by default: motion as large as the scene and without the shift, depth 0 at the near plane
    FfxFsr3UpscalerContextDescription d = {};
    d.flags = FFX_FSR3UPSCALER_ENABLE_HIGH_DYNAMIC_RANGE | FFX_FSR3UPSCALER_ENABLE_DYNAMIC_RESOLUTION;
    if (rt_knob("FSR3_DEBUG", "0")) d.flags |= FFX_FSR3UPSCALER_ENABLE_DEBUG_CHECKING;   // AMD's checks of what it gets
    d.maxRenderSize = d.maxUpscaleSize = {w, h};
    d.fpMessage = message, d.backendInterface = fsr.host.sdk;
    *step = "the upscaler";
    if ((e = ffxFsr3UpscalerContextCreate(&fsr.context, &d)) != FFX_OK) return e;
    fsr.made = true;

    FfxFsr3UpscalerSharedResourceDescriptions wants = {};
    *step = "its images";
    if ((e = ffxFsr3UpscalerGetSharedResourceDescriptions(&fsr.context, &wants)) != FFX_OK) return e;
    if ((e = ffx_host_images_open(&fsr.between, &fsr.host, FFX_EFFECT_SHAREDRESOURCES)) != FFX_OK) return e;
    const FfxCreateResourceDescription *const images[] = {&wants.dilatedDepth, &wants.dilatedMotionVectors, &wants.reconstructedPrevNearestDepth};
    for (const auto *image : images)
        if ((e = ffx_host_images_add(&fsr.between, image)) != FFX_OK) return e;

    fsr.most_w = w, fsr.most_h = h;
    FfxEffectMemoryUsage use = {};
    ffxFsr3UpscalerContextGetGpuMemoryUsage(&fsr.context, &use);
    rt_log("fsr3: FSR 3.1 is ready for pictures up to %ux%u, with %.1f MiB of video memory", w, h, (double)use.totalUsageInBytes / (1 << 20));
    return FFX_OK;
}

static void wait_for_gpu(void) {
    vk_queue_lock();
    vkDeviceWaitIdle(vk_ctx()->device);
    vk_queue_unlock();
}

// Another size of scene, or a smaller picture, fits what there is. A larger one needs a new upscaler, which then holds both.
static bool room_for(uint32_t w, uint32_t h) {
    if (fsr.made && w <= fsr.most_w && h <= fsr.most_h) return true;
    if (fsr.made) {
        if (w < fsr.most_w) w = fsr.most_w;
        if (h < fsr.most_h) h = fsr.most_h;
        wait_for_gpu();
        take_down();
    }
    const char *step;
    const FfxErrorCode e = set_up(w, h, &step);
    if (e != FFX_OK) rt_log("fsr3: %s could not be made for %ux%u (%#x)", step, w, h, (unsigned)e), take_down();
    return e == FFX_OK;
}

static bool run(VkCommandBuffer cb, const Fsr3Frame *f) {
    if (f->w > f->ow || f->h > f->oh) return rt_log("fsr3: the scene, %ux%u, is larger than the picture, %ux%u", f->w, f->h, f->ow, f->oh), false;
    if (!room_for(f->ow, f->oh) || !ffx_host_turn(&fsr.turns, f->fence, "fsr3")) return false;
    const bool resized = fsr.w && (fsr.w != f->ow || fsr.h != f->oh);
    fsr.w = f->ow, fsr.h = f->oh;

    FfxFsr3UpscalerDispatchDescription d = {};
    d.commandList = ffxGetCommandListVK(cb);
    d.color = ffx_host_image(f->color, f->color_format, f->w, f->h, FFX_HOST_READS);
    d.depth = ffx_host_image(f->depth, VK_FORMAT_D32_SFLOAT, f->w, f->h, FFX_HOST_READS);
    d.motionVectors = ffx_host_image(f->mv, VK_FORMAT_R16G16_SFLOAT, f->w, f->h, FFX_HOST_READS);
    d.output = ffx_host_image(f->out, VK_FORMAT_R16G16B16A16_SFLOAT, f->ow, f->oh, FFX_HOST_WRITES);
    d.dilatedDepth = ffx_host_images_get(&fsr.between, 0);
    d.dilatedMotionVectors = ffx_host_images_get(&fsr.between, 1);
    d.reconstructedPrevNearestDepth = ffx_host_images_get(&fsr.between, 2);
    d.renderSize = {f->w, f->h}, d.upscaleSize = {f->ow, f->oh};
    d.jitterOffset = {f->jx, f->jy}, d.motionVectorScale = {1, 1};   // both in pixels of the scene
    d.cameraNear = f->near_m, d.cameraFar = f->far_m, d.cameraFovAngleVertical = f->fov_y;
    d.viewSpaceToMetersFactor = 1, d.preExposure = 1;
    d.frameTimeDelta = f->dt_ms, d.reset = f->reset || resized;
    d.enableSharpening = f->sharpness > 0, d.sharpness = f->sharpness < 1 ? f->sharpness : 1;
    static int view = -1;         // TOTK_FSR3_VIEW=1: AMD's picture of what goes in and what it keeps
    if (view < 0) view = rt_knob("FSR3_VIEW", "0");
    if (view) d.flags = FFX_FSR3UPSCALER_DISPATCH_DRAW_DEBUG_VIEW;
    const FfxErrorCode e = ffxFsr3UpscalerContextDispatch(&fsr.context, &d);
    if (e != FFX_OK) rt_log("fsr3: AMD's code failed (%#x) from %ux%u to %ux%u", (unsigned)e, f->w, f->h, f->ow, f->oh);
    return e == FFX_OK;
}

extern "C" int fsr3_dispatch(VkCommandBuffer cb, const Fsr3Frame *f) {
    if (!fsr.failed) fsr.failed = !run(cb, f);
    return !fsr.failed;
}

extern "C" void fsr3_release(void) {
    if (!vk_ctx()->device || !fsr.made) return;
    wait_for_gpu();
    take_down();
}
