// See vk_fg.h. AMD's frame interpolation and its optical flow, from the FidelityFX SDK 1.1.4, called one by one. The SDK
// would rather own the swapchain, which it can only on Windows, and which would go around the port's present.
//
// The interpolation works on the bytes of the window's texture. On an HDR display it would work on the game's float picture,
// but vk_fg_wanted keeps it off there until somebody has seen it on one.
#include "vk_fg.h"

#include <stdlib.h>
#include <string.h>

#include <FidelityFX/host/ffx_frameinterpolation.h>
#include <FidelityFX/host/ffx_opticalflow.h>

#include "ffx_host.h"
#include "fg_pictures.h"
extern "C" {
#include "cfg.h"
#include "fg_times.h"
#include "host.h"
#include "vk_cfx.h"
#include "vk_rec.h"
}

// ---- the setting
extern "C" VkFgEngine vk_fg_engine(void) {
    static uint64_t known;       // the settings' version + 1, and the answer in bit 0
    const uint64_t version = (uint64_t)cfg_version() + 1;
    uint64_t k = __atomic_load_n(&known, __ATOMIC_RELAXED);
    if (k >> 1 != version) {
        const char *v = cfg_value("TOTK_FRAME_GEN");
        const int on = !strcmp(v, "fsr3");
        if ((int)(k & 1) != on || (!k && strcmp(v, "off"))) rt_log("fg: frame_gen = %s%s", v, on || !strcmp(v, "off") ? "" : ", which nothing here answers to: off");
        k = version << 1 | on;
        __atomic_store_n(&known, k, __ATOMIC_RELAXED);
    }
    return k & 1 ? VK_FG_FSR3 : VK_FG_OFF;
}

// ---- AMD's part
// Made for a picture and for scenes up to a size. The game's dynamic resolution moves the scene between sizes all the
// time, and each frame may have its own.
typedef struct {
    uint32_t w, h, most_w, most_h;
    VkFormat format;             // of the window's texture, by its bytes; or of the HDR picture AMD's code gets
    int inverted, infinite;
} Made;

// Images that go from step to step, and two of each that go from frame to frame
enum { FLOW, FLOW_CUTS, DEPTH, MOTION = DEPTH + 2, DEPTH_BEFORE = MOTION + 2 };

static struct {
    int failed;                  // for this run
    Made is;                     // w 0: nothing is
    FfxHost own, effects;        // for the images between the two effects, and for the effects
    FfxHostImages between;
    FfxOpticalflowContext flow;
    FfxFrameInterpolationContext frames;
    bool has_flow, has_frames;
    FfxHostTurns turns;
} amd;

static struct {
    VkFormat window;             // the window texture's format as last seen
    int past;                    // the last frame has one before it, so its depth and picture are there
    int side;                    // of the pairs in amd.between
    uint32_t w, h;               // the scene
    uint64_t at;                 // when it was prepared
    uint64_t id;
    float luminance;             // the last HDR picture's largest, in AMD's nits
    // this frame
    int prepared, reset;
    float ms, near_m, far_m, fov_y;
    int has_picture, hdr;
    FgPictures picture;
    VkFormat hdr_format;
    VkImage made_for;            // the window's texture whose frame has one in between
} now = {.window = VK_FORMAT_R8G8B8A8_UNORM};

static struct { VkImage made, made_for, before; VkFormat made_format, before_format; } shown;   // the last frame's, for the present
static struct { uint64_t made, afresh, resized, without, logged; } count;
static int menu_open;

static bool says(FfxErrorCode e, const char *what) {
    if (e != FFX_OK) rt_log("fg: AMD's %s failed (%#x): no frame generation until the next start", what, (unsigned)e);
    return e != FFX_OK;
}

static void take_down(void) {    // the device is idle
    ffx_host_images_close(&amd.between);
    if (amd.has_frames) ffxFrameInterpolationContextDestroy(&amd.frames);
    if (amd.has_flow) ffxOpticalflowContextDestroy(&amd.flow);
    ffx_host_close(&amd.effects), ffx_host_close(&amd.own);
    amd.has_flow = amd.has_frames = false, amd.is = {};
    now.past = 0;
}

static bool set_up(const Made &m) {
    if (says(ffx_host_open(&amd.own, 1), "backend") || says(ffx_host_open(&amd.effects, 2), "backend")) return false;

    FfxOpticalflowContextDescription flow = {};
    flow.backendInterface = amd.effects.sdk, flow.resolution = {m.w, m.h};
    if (says(ffxOpticalflowContextCreate(&amd.flow, &flow), "optical flow")) return false;
    amd.has_flow = true;

    FfxFrameInterpolationContextDescription frames = {};
    frames.backendInterface = amd.effects.sdk, frames.displaySize = {m.w, m.h}, frames.maxRenderSize = {m.most_w, m.most_h};
    if (m.inverted) frames.flags |= FFX_FRAMEINTERPOLATION_ENABLE_DEPTH_INVERTED;
    if (m.infinite) frames.flags |= FFX_FRAMEINTERPOLATION_ENABLE_DEPTH_INFINITE;
    const bool bytes = m.format == VK_FORMAT_R8G8B8A8_UNORM || m.format == VK_FORMAT_B8G8R8A8_UNORM;
    frames.backBufferFormat = ffxGetSurfaceFormatVK(m.format);
    frames.previousInterpolationSourceFormat = ffxGetSurfaceFormatVK(bytes ? VK_FORMAT_R8G8B8A8_UNORM : m.format);   // FgPictures.before_format: it is copied
    if (says(ffxFrameInterpolationContextCreate(&amd.frames, &frames), "frame interpolation")) return false;
    amd.has_frames = true;

    FfxOpticalflowSharedResourceDescriptions f = {};
    FfxFrameInterpolationSharedResourceDescriptions i = {};
    if (says(ffxOpticalflowGetSharedResourceDescriptions(&amd.flow, &f), "optical flow") ||
        says(ffxFrameInterpolationGetSharedResourceDescriptions(&amd.frames, &i), "frame interpolation") ||
        says(ffx_host_images_open(&amd.between, &amd.own, FFX_EFFECT_SHAREDAPIBACKEND), "backend"))
        return false;
    const FfxCreateResourceDescription *const in_order[] = {&f.opticalFlowVector, &f.opticalFlowSCD, &i.dilatedDepth, &i.dilatedDepth,
                                                            &i.dilatedMotionVectors, &i.dilatedMotionVectors,
                                                            &i.reconstructedPrevNearestDepth, &i.reconstructedPrevNearestDepth};
    for (const auto *image : in_order)
        if (says(ffx_host_images_add(&amd.between, image), "backend")) return false;
    amd.is = m;
    return true;
}

static bool fits(const Made &m) {
    return amd.is.w == m.w && amd.is.h == m.h && m.most_w <= amd.is.most_w && m.most_h <= amd.is.most_h && amd.is.format == m.format &&
           amd.is.inverted == m.inverted && amd.is.infinite == m.infinite;
}
static uint32_t larger(uint32_t a, uint32_t b) { return a > b ? a : b; }

static bool room_for(const VkFgScene *s) {
    Made m = {s->ow, s->oh, larger(s->w, s->ow), larger(s->h, s->oh), now.window, s->inverted, s->infinite};
    if (fits(m)) return true;
    if (amd.is.w) {              // the GPU may be at work on frames with the old one
        if (amd.is.w == m.w && amd.is.h == m.h) m.most_w = larger(m.most_w, amd.is.most_w), m.most_h = larger(m.most_h, amd.is.most_h);
        vk_queue_lock();
        vkDeviceWaitIdle(vk_ctx()->device);
        vk_queue_unlock();
        take_down();
    }
    if (!set_up(m)) return take_down(), false;
    rt_log("fg: AMD's frame generation is ready for %ux%u, scenes up to %ux%u, window texture format %d", m.w, m.h, m.most_w, m.most_h, (int)m.format);
    return true;
}

// ---- when
extern "C" int vk_fg_active(void) { return vk_fg_engine() != VK_FG_OFF && !__atomic_load_n(&amd.failed, __ATOMIC_RELAXED); }
extern "C" void vk_fg_menu(int open) { __atomic_store_n(&menu_open, open, __ATOMIC_RELAXED); }

extern "C" int vk_fg_wanted(void) {
    if (!vk_fg_active()) return 0;
    if (vk_hdr_wanted()) {
        static int told;
        if (!told) told = 1, rt_log("fg: no frame generation with HDR output (hdr = 1)");
        return 0;
    }
    return !__atomic_load_n(&menu_open, __ATOMIC_RELAXED);
}

static int fail(void) { return __atomic_store_n(&amd.failed, 1, __ATOMIC_RELAXED), 0; }

// ---- the end of the scene
extern "C" int vk_fg_prepare(VkCommandBuffer cb, const VkFgScene *s) {
    if (amd.failed) return 0;
    if (!room_for(s)) return fail();
    const uint64_t t = kern_now_ns(), took = now.at ? t - now.at : 0;
    now.at = t, now.ms = took && took < 100000000 ? (float)(took / 1e6) : 16.67f;   // after a pause as at 60 fps
    const bool resized = s->w != now.w || s->h != now.h;   // what is kept of the last frame has its size
    now.w = s->w, now.h = s->h, now.near_m = s->near_m, now.far_m = s->far_m, now.fov_y = s->fov_y;
    now.side ^= 1;

    FfxFrameInterpolationPrepareDescription d = {};
    d.commandList = ffxGetCommandListVK(cb), d.frameID = ++now.id, d.frameTimeDelta = now.ms;
    d.renderSize = {s->w, s->h}, d.jitterOffset = {s->jx, s->jy}, d.motionVectorScale = {1, 1};   // both in pixels of the scene
    d.depth = ffx_host_image(s->depth, VK_FORMAT_D32_SFLOAT, s->w, s->h, FFX_HOST_READS);
    d.motionVectors = ffx_host_image(s->mv, VK_FORMAT_R16G16_SFLOAT, s->w, s->h, FFX_HOST_READS);
    d.dilatedDepth = ffx_host_images_get(&amd.between, DEPTH + now.side);
    d.dilatedMotionVectors = ffx_host_images_get(&amd.between, MOTION + now.side);
    d.reconstructedPrevDepth = ffx_host_images_get(&amd.between, DEPTH_BEFORE + now.side);
    d.cameraNear = s->near_m, d.cameraFar = s->far_m, d.cameraFovAngleVertical = s->fov_y, d.viewSpaceToMetersFactor = 1;
    memcpy(d.cameraPosition, s->pos, sizeof s->pos), memcpy(d.cameraForward, s->fwd, sizeof s->fwd);
    memcpy(d.cameraUp, s->up, sizeof s->up), memcpy(d.cameraRight, s->right, sizeof s->right);
    vk_fg_mark(cb, FG_T_PREP0);
    rec_drain();                 // AMD's code records into cb by itself
    const FfxErrorCode e = ffxFrameInterpolationPrepare(&amd.frames, &d);
    vk_fg_mark(cb, FG_T_PREP1);
    if (says(e, "preparation")) return fail();
    if (resized && now.past) count.resized++;
    now.reset = s->reset || resized || !now.past;
    return now.prepared = 1;
}

// ---- before the HUD
extern "C" int vk_fg_hudless(VkCommandBuffer cb, VkImage src, VkFormat fmt, uint32_t level, uint32_t layer, uint32_t w, uint32_t h, int hdr) {
    if (!now.prepared || amd.failed) return 0;
    vk_fg_mark(cb, FG_T_HL0);
    if (!fg_pictures_take(cb, src, fmt, level, layer, w, h, hdr, &now.picture)) return fail();
    vk_fg_mark(cb, FG_T_HL1);
    now.hdr = hdr, now.hdr_format = fmt;
    return now.has_picture = 1;
}

// ---- the finished picture
static VkFormat bytes_of(VkFormat f) {   // an sRGB image is read as the numbers in it
    return f == VK_FORMAT_R8G8B8A8_SRGB ? VK_FORMAT_R8G8B8A8_UNORM : f == VK_FORMAT_B8G8R8A8_SRGB ? VK_FORMAT_B8G8R8A8_UNORM : f;
}

static bool window_fits(VkFormat fmt, uint32_t w, uint32_t h) {
    const VkFormat f = now.hdr ? now.picture.before_format : bytes_of(fmt);
    const bool known = now.hdr ? fmt == now.hdr_format : f == VK_FORMAT_R8G8B8A8_UNORM || f == VK_FORMAT_B8G8R8A8_UNORM;
    if (known && f == amd.is.format && w == amd.is.w && h == amd.is.h && w == now.picture.w && h == now.picture.h) return true;
    static int told;
    if (told++ < 4)
        rt_log("fg: no frame in between: the window's texture is %ux%u of format %d, it was expected as %ux%u of format %d, and the picture before the HUD is %ux%u",
               w, h, (int)fmt, amd.is.w, amd.is.h, (int)amd.is.format, now.picture.w, now.picture.h);
    if (known) now.window = f;   // for the next frame
    return false;
}

// AMD's code wants the brightness that is to count as 1, in units of 1/80 of white. The tonemap ends at the display's peak (vk_hdr_support:
// peak over the HUD's white, times that white), but what follows it may go a little over.
static float hdr_top(void) {
    float s[4];
    vk_hdr_support(s);
    return 80 * s[0] * s[1] * 1.25f;
}

static FfxErrorCode make(VkCommandBuffer cb, VkImage finished, float top) {
    static int debug = -1;       // TOTK_FG_DEBUG=1: AMD's picture of its inputs
    if (debug < 0) debug = rt_knob("FG_DEBUG", "0");
    const FgPictures &p = now.picture;
    const FfxResource before = ffx_host_image(p.before_hud, p.before_format, p.w, p.h, FFX_HOST_READS);
    const FfxBackbufferTransferFunction coded = now.hdr ? FFX_BACKBUFFER_TRANSFER_FUNCTION_SCRGB : FFX_BACKBUFFER_TRANSFER_FUNCTION_SRGB;

    FfxOpticalflowDispatchDescription f = {};
    f.commandList = ffxGetCommandListVK(cb), f.color = before, f.reset = now.reset, f.backbufferTransferFunction = coded;
    if (now.hdr) f.minMaxLuminance = {0, top};
    f.opticalFlowVector = ffx_host_images_get(&amd.between, FLOW), f.opticalFlowSCD = ffx_host_images_get(&amd.between, FLOW_CUTS);
    const FfxErrorCode e = ffxOpticalflowContextDispatch(&amd.flow, &f);
    if (e != FFX_OK) return e;

    FfxFrameInterpolationDispatchDescription d = {};
    d.commandList = f.commandList, d.frameID = now.id, d.frameTimeDelta = now.ms, d.reset = now.reset;
    if (debug) d.flags = FFX_FRAMEINTERPOLATION_DISPATCH_DRAW_DEBUG_VIEW;
    d.displaySize = {p.w, p.h}, d.renderSize = {now.w, now.h}, d.interpolationRect = {0, 0, (int)p.w, (int)p.h};
    d.currentBackBuffer = ffx_host_image(finished, amd.is.format, p.w, p.h, FFX_HOST_READS), d.currentBackBuffer_HUDLess = before;
    d.output = ffx_host_image(p.made, p.made_format, p.w, p.h, FFX_HOST_WRITES);
    d.backBufferTransferFunction = coded, d.minMaxLuminance[1] = top;
    d.opticalFlowVector = f.opticalFlowVector, d.opticalFlowSceneChangeDetection = f.opticalFlowSCD;
    d.opticalFlowBlockSize = 8, d.opticalFlowBufferSize = {p.w / 8, p.h / 8}, d.opticalFlowScale = {1.0f / p.w, 1.0f / p.h};
    d.dilatedDepth = ffx_host_images_get(&amd.between, DEPTH + now.side);
    d.dilatedMotionVectors = ffx_host_images_get(&amd.between, MOTION + now.side);
    d.reconstructedPrevDepth = ffx_host_images_get(&amd.between, DEPTH_BEFORE + now.side);
    d.cameraNear = now.near_m, d.cameraFar = now.far_m, d.cameraFovAngleVertical = now.fov_y, d.viewSpaceToMetersFactor = 1;
    return ffxFrameInterpolationDispatch(&amd.frames, &d);
}

extern "C" int vk_fg_generate(VkCommandBuffer cb, uint64_t fence, uint64_t frame, VkImage win, VkFormat fmt, uint32_t w, uint32_t h) {
    if (!now.has_picture || amd.failed || !window_fits(fmt, w, h)) return 0;
    if (!ffx_host_turn(&amd.turns, fence, "fg")) return fail();
    float top = 1;
    VkImage finished = win;
    if (now.hdr) {
        top = hdr_top();
        if (top != now.luminance) now.luminance = top, now.reset = 1;   // the last frame's numbers mean another light
        finished = fg_pictures_finished(cb, &now.picture, win, fmt);
    }
    vk_fg_mark(cb, FG_T_FI0);
    rec_drain();
    const FfxErrorCode e = make(cb, finished, top);
    vk_cfx_barrier(cb);
    vk_fg_mark(cb, FG_T_FI1);
    if (says(e, "frame interpolation")) return fail();
    if (!count.made) rt_log("fg: the first frame in between: %ux%u, from a scene of %ux%u", w, h, now.w, now.h);
    count.made++, count.afresh += now.reset;
    fg_pictures_shoot(cb, fence, frame, &now.picture, win, fmt);
    now.made_for = win;
    return 1;
}

// ---- between frames
static void log_counts(int whole) {
    rt_log("fg: %llu frames in between made, %llu of them without a past (%llu for another scene size); %llu frames got none", (unsigned long long)count.made,
           (unsigned long long)count.afresh, (unsigned long long)count.resized, (unsigned long long)count.without);
    fg_times_log(whole);
}

extern "C" void vk_fg_frame(void) {
    const bool made = now.made_for != VK_NULL_HANDLE;
    if (now.prepared && !made) count.without++;
    fg_times_frame();
    shown = {};
    if (made) shown.made = now.picture.made, shown.made_format = now.picture.made_format, shown.made_for = now.made_for;
    if (now.has_picture) shown.before = now.picture.before_hud, shown.before_format = now.picture.before_format, fg_pictures_turn();
    now.past = made;
    now.prepared = now.has_picture = 0, now.made_for = VK_NULL_HANDLE;
    if (count.made >= count.logged + 600) count.logged = count.made, log_counts(0);
}

static int test(void) {
    static int t = -1;
    if (t < 0) t = rt_knob("FG_TEST", "0");
    return t;
}

extern "C" VkImage vk_fg_present_gen(VkImage presented, VkFormat *fmt) {
    if (test() || !shown.made || presented != shown.made_for) return VK_NULL_HANDLE;
    return *fmt = shown.made_format, shown.made;
}

extern "C" int vk_fg_present_swap(VkImage *img, VkFormat *fmt) {
    const VkImage i = test() == 1 ? shown.made : test() == 2 ? shown.before : VK_NULL_HANDLE;
    if (!i) return 0;
    *img = i, *fmt = test() == 1 ? shown.made_format : shown.before_format;
    return 1;
}

extern "C" void vk_fg_exit_log(void) {
    if (count.made + count.without) log_counts(1);
    count = {};
}

extern "C" void vk_fg_release(void) {
    vkDeviceWaitIdle(vk_ctx()->device);
    vk_fg_exit_log();
    take_down();
    fg_pictures_release();
    fg_times_release();
    now = {.window = now.window}, shown = {};
}
