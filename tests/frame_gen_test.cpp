// runtime/vk_fg.cpp, vk_fsr3.cpp and ffx_host.cpp against a pretended FidelityFX SDK: what AMD's code is asked to do, in
// which order, what frames go without, and that nothing is left over. `done` gets a word for each thing done.
#include "ffx_host.h"
#include "vk_fg.h"
#include "vk_fsr3.h"

#include <FidelityFX/host/ffx_frameinterpolation.h>
#include <FidelityFX/host/ffx_fsr3upscaler.h>
#include <FidelityFX/host/ffx_opticalflow.h>
#include <ffx_shader_blobs.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ffx_fsr3upscaler_vk.h"
#include "ffx_shaders_vk.h"
#include "fg_pictures.h"
extern "C" {
#include "cfg.h"
#include "fg_times.h"
#include "host.h"
#include "vk_cfx.h"
#include "vk_rec.h"
}

static void failed(int line, const char *c) { printf("line %d: %s\n", line, c); fflush(stdout); _Exit(1); }
#define CHECK(c) ((c) ? (void)0 : failed(__LINE__, #c))
static char done[2048], logged[8][500];
static int lines;
__attribute__((format(printf, 1, 2))) static void did(const char *fmt, ...) {
    va_list v;
    const size_t n = strlen(done);
    va_start(v, fmt), vsnprintf(done + n, sizeof done - n, fmt, v), va_end(v);
}
static void expect(int line, const char *want) {
    if (strcmp(done, want)) printf("got  %s\nwant %s\n", done, want), failed(line, "what was done");
    done[0] = 0;
}
#define EXPECT(want) expect(__LINE__, want)
#define CB ((VkCommandBuffer)(uintptr_t)1)
#define I(n) ((VkImage)(uintptr_t)(n))
#define NUMBER(x) ((int)(uintptr_t)(x))

// ---- the runtime
static unsigned version = 1;
static const char *gen = "fsr3";
static int hdr, debug, test_mode, view, halves = 3, idle, locked, stuck, waits, used;
static float light = 5;
static uint64_t clock_ns = 5000000000, gpu_at, waited_for;
extern "C" {
void rt_log(const char *f, ...) { va_list v; va_start(v, f), vsnprintf(logged[lines++ & 7], sizeof logged[0], f, v), va_end(v); }
unsigned cfg_version(void) { return version; }
const char *cfg_value(const char *n) { return CHECK(!strcmp(n, "TOTK_FRAME_GEN")), gen; }
int rt_knob(const char *n, const char *d) {
    CHECK(!strcmp(d, "0"));
    return !strcmp(n, "FG_DEBUG") ? debug : !strcmp(n, "FG_TEST") ? test_mode : !strcmp(n, "FSR3_VIEW") ? view : (CHECK(!strcmp(n, "FSR3_DEBUG")), debug);
}
static VkCtx ctx;
VkCtx *vk_ctx(void) { return &ctx; }
int vk_hdr_wanted(void) { return hdr; }
void vk_hdr_support(float o[4]) { o[0] = light, o[1] = 2; }
uint64_t kern_now_ns(void) { return clock_ns; }
void rec_drain(void) { did("drain "); }
void vk_queue_lock(void) { CHECK(!locked), locked = 1; }
void vk_queue_unlock(void) { CHECK(locked), locked = 0; }
uint64_t vk_sync_fence_done(void) { return gpu_at; }
int vk_sync_fence_wait(uint64_t v, uint64_t ns) { CHECK(ns >= 1000000000), waits++, waited_for = v; if (!stuck) gpu_at = v; return !stuck; }
VKAPI_ATTR VkResult VKAPI_CALL vkDeviceWaitIdle(VkDevice) { return idle = 1, did("idle "), VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFeatures2(VkPhysicalDevice, VkPhysicalDeviceFeatures2 *f) {
    f->features.shaderInt16 = halves & 1, ((VkPhysicalDeviceVulkan12Features *)f->pNext)->shaderFloat16 = halves >> 1;
}
static void any_function(void) {}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice, const char *n) {
    return !strcmp(n, "vkCmdDispatch") || !strcmp(n, "vkGetBufferMemoryRequirements2") ? any_function : nullptr;
}
void vk_cfx_barrier(VkCommandBuffer) { did("| "); }
// ---- fg_times.c and fg_pictures.c
void vk_fg_mark(VkCommandBuffer, int k) { did("%d ", k); }
void fg_times_frame(void) {}
static int logs[2];
void fg_times_log(int whole) { logs[whole]++; }
void fg_times_release(void) { did("times-gone "); }
static int no_picture, side, shots, float_copy;
int fg_pictures_take(VkCommandBuffer, VkImage src, VkFormat f, uint32_t level, uint32_t layer, uint32_t w, uint32_t h, int is_hdr, FgPictures *p) {
    did("take%d.%u.%u ", NUMBER(src), level, layer);
    if (no_picture) return 0;
    p->before_hud = I(200 + side), p->made = I(300 + side), p->w = w, p->h = h;
    p->before_format = !is_hdr ? VK_FORMAT_R8G8B8A8_UNORM : float_copy ? VK_FORMAT_R16G16B16A16_SFLOAT : f;
    p->made_format = is_hdr ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_R8G8B8A8_UNORM;
    return 1;
}
VkImage fg_pictures_finished(VkCommandBuffer, const FgPictures *, VkImage win, VkFormat) { return float_copy ? (did("again "), I(400)) : win; }
void fg_pictures_turn(void) { side ^= 1; }
void fg_pictures_release(void) { did("pictures-gone "); }
void fg_pictures_shoot(VkCommandBuffer, uint64_t, uint64_t, const FgPictures *, VkImage, VkFormat) { shots++; }
}

// ---- the SDK. `fail` names a step that fails; shared images are 1000 * what + a running number
static const char *fail = "";
static int live, made_images;
static size_t scratch;
static FfxErrorCode so(const char *step) { return strcmp(fail, step) ? FFX_OK : FFX_ERROR_BACKEND_API_ERROR; }
static FfxErrorCode owner_new(FfxInterface *i, FfxEffect e, FfxEffectBindlessConfig *, FfxUInt32 *id) {
    CHECK(i->scratchBuffer && (e == FFX_EFFECT_SHAREDAPIBACKEND || e == FFX_EFFECT_SHAREDRESOURCES));
    return *id = 9, so("owner") == FFX_OK ? live++, FFX_OK : so("owner");
}
static FfxErrorCode owner_gone(FfxInterface *i, FfxUInt32 id) { CHECK(i->scratchBuffer && id == 9 && !made_images); return live--, FFX_OK; }
static FfxErrorCode image_new(FfxInterface *, const FfxCreateResourceDescription *d, FfxUInt32 id, FfxResourceInternal *o) {
    CHECK(id == 9);
    if (so("image") != FFX_OK && made_images == 2) return so("image");
    return live++, o->internalIndex = (int)d->id * 1000 + made_images++, FFX_OK;
}
static FfxErrorCode image_gone(FfxInterface *, FfxResourceInternal, FfxUInt32 id) { CHECK(id == 9); return live--, made_images--, FFX_OK; }
static FfxResource image_get(FfxInterface *, FfxResourceInternal r) { FfxResource x = {}; return x.resource = (void *)(uintptr_t)r.internalIndex, x; }
size_t ffxGetScratchMemorySizeVK(VkPhysicalDevice, size_t n) { return 1000 * n; }
static PFN_vkGetDeviceProcAddr ask;
FfxDevice ffxGetDeviceVK(VkDeviceContext *d) { return ask = d->vkDeviceProcAddr, (FfxDevice)1; }
FfxErrorCode ffxGetInterfaceVK(FfxInterface *i, FfxDevice, void *m, size_t size, size_t n) {
    CHECK((uintptr_t)m % 256 == 0 && size >= 1000 * n && size % 256 == 0);
    for (size_t k = 0; k < size; k++) CHECK(!((char *)m)[k]);
    memset(m, 0xcc, size), scratch += n;
    i->fpCreateBackendContext = owner_new, i->fpDestroyBackendContext = owner_gone, i->fpCreateResource = image_new, i->fpDestroyResource = image_gone, i->fpGetResource = image_get, i->scratchBuffer = m;
    return so("backend");
}
FfxCommandList ffxGetCommandListVK(VkCommandBuffer cb) { return (FfxCommandList)cb; }
FfxSurfaceFormat ffxGetSurfaceFormatVK(VkFormat f) { return (FfxSurfaceFormat)f; }
FfxResourceDescription ffxGetImageResourceDescriptionVK(VkImage, VkImageCreateInfo i, FfxResourceUsage u) {
    CHECK(i.mipLevels == 1 && i.arrayLayers == 1 && !!(i.usage & VK_IMAGE_USAGE_STORAGE_BIT) == (u == FFX_RESOURCE_USAGE_UAV));
    FfxResourceDescription d = {};
    return d.format = (FfxSurfaceFormat)i.format, d.width = i.extent.width, d.height = i.extent.height, d.usage = u, d;
}
FfxResource ffxGetResourceVK(void *r, FfxResourceDescription d, const wchar_t *, FfxResourceStates s) {
    CHECK((s == FFX_RESOURCE_STATE_UNORDERED_ACCESS) == (d.usage == FFX_RESOURCE_USAGE_UAV));
    FfxResource x = {};
    return x.resource = r, x.description = d, x.state = s, x;
}
static int is(const FfxResource &r, int number, VkFormat f, uint32_t w, uint32_t h, int writes) {
    return NUMBER(r.resource) == number && r.description.format == (FfxSurfaceFormat)f && r.description.width == w && r.description.height == h && (r.description.usage == FFX_RESOURCE_USAGE_UAV) == writes;
}
static FfxOpticalflowContextDescription flow_is;
static FfxFrameInterpolationContextDescription frames_is;
static FfxFsr3UpscalerContextDescription up_is;
FfxErrorCode ffxOpticalflowContextCreate(FfxOpticalflowContext *, FfxOpticalflowContextDescription *d) { return so("flow") == FFX_OK ? live++, flow_is = *d, FFX_OK : so("flow"); }
FfxErrorCode ffxOpticalflowContextDestroy(FfxOpticalflowContext *) { CHECK(idle || !used); return live--, FFX_OK; }
FfxErrorCode ffxOpticalflowGetSharedResourceDescriptions(FfxOpticalflowContext *, FfxOpticalflowSharedResourceDescriptions *d) { d->opticalFlowVector.id = 1, d->opticalFlowSCD.id = 2; return FFX_OK; }
FfxErrorCode ffxFrameInterpolationContextCreate(FfxFrameInterpolationContext *, FfxFrameInterpolationContextDescription *d) { return so("frames") == FFX_OK ? live++, frames_is = *d, FFX_OK : so("frames"); }
FfxErrorCode ffxFrameInterpolationContextDestroy(FfxFrameInterpolationContext *) { CHECK(idle || !used); return live--, FFX_OK; }
FfxErrorCode ffxFrameInterpolationGetSharedResourceDescriptions(FfxFrameInterpolationContext *, FfxFrameInterpolationSharedResourceDescriptions *d) { d->dilatedDepth.id = 3, d->dilatedMotionVectors.id = 4, d->reconstructedPrevNearestDepth.id = 5; return FFX_OK; }
static FfxFrameInterpolationPrepareDescription prepared;
static FfxOpticalflowDispatchDescription flown;
static FfxFrameInterpolationDispatchDescription interpolated;
FfxErrorCode ffxFrameInterpolationPrepare(FfxFrameInterpolationContext *, const FfxFrameInterpolationPrepareDescription *d) { return prepared = *d, used = 1, idle = 0, did("prepare "), so("prepare"); }
FfxErrorCode ffxOpticalflowContextDispatch(FfxOpticalflowContext *, const FfxOpticalflowDispatchDescription *d) { return flown = *d, used = 1, idle = 0, did("flow "), so("dispatch-flow"); }
FfxErrorCode ffxFrameInterpolationDispatch(FfxFrameInterpolationContext *, const FfxFrameInterpolationDispatchDescription *d) { return interpolated = *d, used = 1, idle = 0, did("make "), so("make"); }
FfxErrorCode ffxFsr3UpscalerContextCreate(FfxFsr3UpscalerContext *, const FfxFsr3UpscalerContextDescription *d) { return so("upscaler") == FFX_OK ? live++, up_is = *d, FFX_OK : so("upscaler"); }
FfxErrorCode ffxFsr3UpscalerContextDestroy(FfxFsr3UpscalerContext *) { CHECK(idle || !used); return live--, FFX_OK; }
FfxErrorCode ffxFsr3UpscalerContextGetGpuMemoryUsage(FfxFsr3UpscalerContext *, FfxEffectMemoryUsage *u) { u->totalUsageInBytes = 3 << 20; return FFX_OK; }
FfxErrorCode ffxFsr3UpscalerGetSharedResourceDescriptions(FfxFsr3UpscalerContext *, FfxFsr3UpscalerSharedResourceDescriptions *d) { d->dilatedDepth.id = 6, d->dilatedMotionVectors.id = 7, d->reconstructedPrevNearestDepth.id = 8; return FFX_OK; }
static FfxFsr3UpscalerDispatchDescription upscaled;
FfxErrorCode ffxFsr3UpscalerContextDispatch(FfxFsr3UpscalerContext *, const FfxFsr3UpscalerDispatchDescription *d) { return upscaled = *d, used = 1, idle = 0, did("upscale "), so("upscale"); }

// ---- a frame of the game
static struct { uint32_t w, h, ow, oh; int inverted, infinite, reset, hdr; VkFormat win; uint64_t n; int skip; } is_frame = {1600, 900, 1920, 1080, 1, 1, 0, 0, VK_FORMAT_R8G8B8A8_SRGB, 0, 0};
enum { NO_PREPARE = 1, NO_PICTURE = 2, NO_FINISH = 4 };
static VkFgScene scene(void) {
    VkFgScene s = {};
    s.depth = I(10), s.mv = I(11), s.w = is_frame.w, s.h = is_frame.h, s.ow = is_frame.ow, s.oh = is_frame.oh, s.jx = 0.25f, s.jy = -0.5f;
    s.near_m = 0.1f, s.far_m = 5000, s.fov_y = 0.9f, s.inverted = is_frame.inverted, s.infinite = is_frame.infinite, s.reset = is_frame.reset;
    for (int i = 0; i < 3; i++) s.pos[i] = 1 + (float)i, s.up[i] = 11 + (float)i, s.right[i] = 21 + (float)i, s.fwd[i] = 31 + (float)i;
    return s;
}
static VkFormat hdr_picture = VK_FORMAT_B10G11R11_UFLOAT_PACK32;
static int frame(void) {                // 1: with one in between
    const VkFgScene s = scene();
    int made = 0;
    is_frame.n++, gpu_at = is_frame.n > 2 ? is_frame.n - 2 : 0, clock_ns += 20000000;
    if (!(is_frame.skip & NO_PREPARE)) vk_fg_prepare(CB, &s);
    if (!(is_frame.skip & NO_PICTURE)) vk_fg_hudless(CB, I(20), is_frame.hdr ? hdr_picture : VK_FORMAT_B10G11R11_UFLOAT_PACK32, 1, 2, is_frame.ow, is_frame.oh, is_frame.hdr);
    if (!(is_frame.skip & NO_FINISH)) made = vk_fg_generate(CB, is_frame.n, is_frame.n, I(30), is_frame.hdr ? hdr_picture : is_frame.win, is_frame.ow, is_frame.oh);
    vk_fg_frame();
    return made;
}
#define QUIET() (done[0] = 0)

static void usual(void) {
    const VkFgScene s = scene();
    CHECK(vk_fg_engine() == VK_FG_FSR3 && vk_fg_active() && vk_fg_wanted());
    CHECK(vk_fg_prepare(CB, &s) == 1);
    EXPECT("2 drain prepare 3 ");
    CHECK(scratch == 3 && live == 11 && flow_is.resolution.width == 1920 && frames_is.displaySize.height == 1080 && frames_is.maxRenderSize.width == 1920 && frames_is.maxRenderSize.height == 1080);
    CHECK(frames_is.flags == (FFX_FRAMEINTERPOLATION_ENABLE_DEPTH_INVERTED | FFX_FRAMEINTERPOLATION_ENABLE_DEPTH_INFINITE));
    CHECK(frames_is.backBufferFormat == (FfxSurfaceFormat)VK_FORMAT_R8G8B8A8_UNORM && frames_is.previousInterpolationSourceFormat == frames_is.backBufferFormat);
    CHECK(is(prepared.depth, 10, VK_FORMAT_D32_SFLOAT, 1600, 900, 0) && is(prepared.motionVectors, 11, VK_FORMAT_R16G16_SFLOAT, 1600, 900, 0));
    CHECK(prepared.frameID == 1 && prepared.frameTimeDelta == 16.67f && prepared.renderSize.width == 1600 && prepared.renderSize.height == 900);
    CHECK(prepared.jitterOffset.x == 0.25f && prepared.jitterOffset.y == -0.5f && prepared.motionVectorScale.x == 1 && prepared.motionVectorScale.y == 1);
    CHECK(prepared.cameraNear == 0.1f && prepared.cameraFar == 5000 && prepared.cameraFovAngleVertical == 0.9f && prepared.viewSpaceToMetersFactor == 1);
    CHECK(prepared.cameraPosition[1] == 2 && prepared.cameraUp[1] == 12 && prepared.cameraRight[1] == 22 && prepared.cameraForward[2] == 33);
    CHECK(vk_fg_hudless(CB, I(20), VK_FORMAT_B10G11R11_UFLOAT_PACK32, 1, 2, 1920, 1080, 0) == 1);
    EXPECT("4 take20.1.2 5 ");
    CHECK(vk_fg_generate(CB, 1, 1, I(30), VK_FORMAT_R8G8B8A8_SRGB, 1920, 1080) == 1);
    EXPECT("6 drain flow make | 7 ");
    CHECK(shots == 1 && is(flown.color, 200, VK_FORMAT_R8G8B8A8_UNORM, 1920, 1080, 0) && flown.reset && flown.backbufferTransferFunction == FFX_BACKBUFFER_TRANSFER_FUNCTION_SRGB);
    CHECK(NUMBER(flown.opticalFlowVector.resource) / 1000 == 1 && NUMBER(flown.opticalFlowSCD.resource) / 1000 == 2);
    CHECK(is(interpolated.currentBackBuffer, 30, VK_FORMAT_R8G8B8A8_UNORM, 1920, 1080, 0) && is(interpolated.currentBackBuffer_HUDLess, 200, VK_FORMAT_R8G8B8A8_UNORM, 1920, 1080, 0) && is(interpolated.output, 300, VK_FORMAT_R8G8B8A8_UNORM, 1920, 1080, 1));
    CHECK(interpolated.reset && interpolated.frameID == 1 && interpolated.frameTimeDelta == 16.67f && !interpolated.flags && interpolated.renderSize.width == 1600 && interpolated.displaySize.width == 1920);
    CHECK(interpolated.interpolationRect.width == 1920 && interpolated.interpolationRect.height == 1080 && interpolated.opticalFlowBlockSize == 8 && interpolated.opticalFlowBufferSize.width == 240 && interpolated.opticalFlowBufferSize.height == 135);
    CHECK(interpolated.opticalFlowScale.x == 1.0f / 1920 && interpolated.opticalFlowScale.y == 1.0f / 1080 && interpolated.minMaxLuminance[1] == 1 && interpolated.cameraNear == 0.1f && interpolated.cameraFar == 5000 && interpolated.cameraFovAngleVertical == 0.9f);
    // the images prepare wrote are the ones that are read
    CHECK(interpolated.dilatedDepth.resource == prepared.dilatedDepth.resource && interpolated.dilatedMotionVectors.resource == prepared.dilatedMotionVectors.resource && interpolated.reconstructedPrevDepth.resource == prepared.reconstructedPrevDepth.resource);
    CHECK(NUMBER(prepared.dilatedDepth.resource) / 1000 == 3 && NUMBER(prepared.dilatedMotionVectors.resource) / 1000 == 4 && NUMBER(prepared.reconstructedPrevDepth.resource) / 1000 == 5);
    // The present
    VkFormat f = VK_FORMAT_UNDEFINED;
    CHECK(!vk_fg_present_gen(I(30), &f));          // not before the frame is over
    vk_fg_frame();
    CHECK(!vk_fg_present_gen(I(31), &f) && vk_fg_present_gen(I(30), &f) == I(300) && f == VK_FORMAT_R8G8B8A8_UNORM);
    VkImage i = I(30);
    CHECK(!vk_fg_present_swap(&i, &f) && i == I(30));
    // The second frame has a past, and the other of each pair
    const void *z = prepared.dilatedDepth.resource, *m = prepared.dilatedMotionVectors.resource, *p = prepared.reconstructedPrevDepth.resource;
    clock_ns += 15000000;
    is_frame.n = 1, CHECK(frame());
    CHECK(!interpolated.reset && !flown.reset && interpolated.frameTimeDelta == 35 && interpolated.frameID == 2 && prepared.dilatedDepth.resource != z && prepared.dilatedMotionVectors.resource != m && prepared.reconstructedPrevDepth.resource != p);
    CHECK(is(flown.color, 201, VK_FORMAT_R8G8B8A8_UNORM, 1920, 1080, 0) && vk_fg_present_gen(I(30), &f) == I(301));
    frame();
    CHECK(prepared.dilatedDepth.resource == z && prepared.dilatedMotionVectors.resource == m && prepared.reconstructedPrevDepth.resource == p && prepared.frameTimeDelta == 20);
    // A scene of another size, a cut, a pause
    is_frame.w = 1280, is_frame.h = 720, CHECK(frame() && interpolated.reset && frame() && !interpolated.reset && scratch == 3);
    is_frame.reset = 1, CHECK(frame() && interpolated.reset && flown.reset), is_frame.reset = 0;
    clock_ns += 100000000, CHECK(frame() && interpolated.frameTimeDelta == 16.67f && !interpolated.reset);
    clock_ns += 79000000, CHECK(frame() && interpolated.frameTimeDelta == 99);
    // Frames that miss a step: none in between, and the next starts afresh
    for (int skip = 1; skip <= 4; skip *= 2) {
        is_frame.skip = skip, CHECK(!frame() && !vk_fg_present_gen(I(30), &f)), is_frame.skip = 0;
        CHECK(frame() && interpolated.reset && frame() && !interpolated.reset);
    }
    // A window texture that is not as expected
    QUIET(), is_frame.win = VK_FORMAT_B8G8R8A8_SRGB;
    CHECK(!frame() && scratch == 3 && frame() && interpolated.reset && scratch == 6 && frames_is.backBufferFormat == (FfxSurfaceFormat)VK_FORMAT_B8G8R8A8_UNORM && frames_is.previousInterpolationSourceFormat == (FfxSurfaceFormat)VK_FORMAT_R8G8B8A8_UNORM);
    CHECK(is(interpolated.currentBackBuffer, 30, VK_FORMAT_B8G8R8A8_UNORM, 1920, 1080, 0) && live == 11);
    is_frame.win = VK_FORMAT_A2B10G10R10_UNORM_PACK32, CHECK(!frame() && !frame() && scratch == 6), is_frame.win = VK_FORMAT_B8G8R8A8_SRGB;
    // A larger scene than the picture, and then a smaller one again; another picture; another kind of depth
    is_frame.w = 2560, is_frame.h = 1440, CHECK(frame() && frames_is.maxRenderSize.width == 2560 && frames_is.displaySize.width == 1920 && scratch == 9);
    is_frame.w = 1280, is_frame.h = 720, CHECK(frame() && scratch == 9 && frame() && !interpolated.reset);
    is_frame.inverted = 0, CHECK(frame() && interpolated.reset && scratch == 12 && frames_is.maxRenderSize.width == 2560 && frames_is.maxRenderSize.height == 1440 && frames_is.flags == FFX_FRAMEINTERPOLATION_ENABLE_DEPTH_INFINITE);
    is_frame.infinite = 0, CHECK(frame() && scratch == 15 && !frames_is.flags);
    is_frame.ow = 2560, is_frame.oh = 1440, CHECK(frame() && scratch == 18 && frames_is.displaySize.width == 2560 && live == 11);
    // the window's texture has another size than the picture before the HUD
    const VkFgScene t = scene();
    vk_fg_prepare(CB, &t), vk_fg_hudless(CB, I(20), VK_FORMAT_B10G11R11_UFLOAT_PACK32, 0, 0, 2560, 1440, 0);
    CHECK(!vk_fg_generate(CB, is_frame.n, 1, I(30), VK_FORMAT_B8G8R8A8_SRGB, 2560, 1400) && !vk_fg_generate(CB, is_frame.n, 1, I(30), VK_FORMAT_B8G8R8A8_SRGB, 2500, 1440));
    vk_fg_frame();
    for (int k = 0; k < 2; k++) {       // and the other way round
        vk_fg_prepare(CB, &t), vk_fg_hudless(CB, I(20), VK_FORMAT_B10G11R11_UFLOAT_PACK32, 0, 0, k ? 2560 : 2500, k ? 1400 : 1440, 0);
        CHECK(!vk_fg_generate(CB, is_frame.n, 1, I(30), VK_FORMAT_B8G8R8A8_SRGB, 2560, 1440));
        vk_fg_frame();
    }
    is_frame.w = 2600, CHECK(frame() && frames_is.maxRenderSize.width == 2600 && frames_is.maxRenderSize.height == 1440 && scratch == 21);
    // The log now and then, and the end
    logs[0] = logs[1] = 0;
    for (int k = 0; k < 1201; k++) frame();
    CHECK(logs[0] == 2 && !logs[1]);
    CHECK(!waits);
    QUIET(), idle = 0, vk_fg_release();
    EXPECT("idle pictures-gone times-gone ");
    CHECK(!live && logs[1] == 1 && !vk_fg_present_gen(I(30), &f));
    CHECK(frame() && interpolated.reset && is(interpolated.currentBackBuffer, 30, VK_FORMAT_B8G8R8A8_UNORM, 2560, 1440, 0));   // and it can come again
}

static void setting(void) {
    vk_fg_menu(1), CHECK(!vk_fg_wanted() && vk_fg_active()), vk_fg_menu(0), CHECK(vk_fg_wanted());
    hdr = 1, CHECK(!vk_fg_wanted() && vk_fg_active()), hdr = 0;
    gen = "off", CHECK(vk_fg_engine() == VK_FG_FSR3);      // the setting is asked for once a version
    version++, CHECK(vk_fg_engine() == VK_FG_OFF && !vk_fg_active() && !vk_fg_wanted());
    lines = 0, gen = "dlss", version++, CHECK(vk_fg_engine() == VK_FG_OFF && !lines);
    gen = "fsr3", version++, CHECK(vk_fg_engine() == VK_FG_FSR3 && vk_fg_wanted() && lines == 1);
}

static void hdr_path(void) {            // which nothing asks for yet (vk_fg_wanted)
    is_frame.hdr = 1;
    CHECK(!frame() && frame() && interpolated.backBufferTransferFunction == FFX_BACKBUFFER_TRANSFER_FUNCTION_SCRGB && flown.backbufferTransferFunction == FFX_BACKBUFFER_TRANSFER_FUNCTION_SCRGB);
    CHECK(interpolated.minMaxLuminance[1] == 1000 && flown.minMaxLuminance.x == 0 && flown.minMaxLuminance.y == 1000 && frames_is.previousInterpolationSourceFormat == frames_is.backBufferFormat && frames_is.backBufferFormat == (FfxSurfaceFormat)VK_FORMAT_B10G11R11_UFLOAT_PACK32);
    CHECK(frame() && !interpolated.reset && is(interpolated.output, 300 + !side, VK_FORMAT_R16G16B16A16_SFLOAT, 1920, 1080, 1));
    light = 6, CHECK(frame() && interpolated.reset && interpolated.minMaxLuminance[1] == 1200 && frame() && !interpolated.reset);
    float_copy = 1, CHECK(!frame() && frame() && is(interpolated.currentBackBuffer, 400, VK_FORMAT_R16G16B16A16_SFLOAT, 1920, 1080, 0) && is(interpolated.output, 300 + !side, VK_FORMAT_R16G16B16A16_SFLOAT, 1920, 1080, 1));
}

static void shown_alone(int mode) {
    test_mode = mode;
    VkFormat f = VK_FORMAT_UNDEFINED;
    VkImage i = I(30);
    CHECK(!vk_fg_present_swap(&i, &f) && frame() && !vk_fg_present_gen(I(30), &f) && vk_fg_present_swap(&i, &f) && i == I(mode == 1 ? 300 : 200) && f == VK_FORMAT_R8G8B8A8_UNORM);
    is_frame.hdr = 1, CHECK(!frame() && frame() && vk_fg_present_swap(&i, &f) && f == (mode == 1 ? VK_FORMAT_R16G16B16A16_SFLOAT : hdr_picture));
}

static void breaks(const char *step) {  // from the first failure on there is none, and nothing is left at the end
    fail = step;
    const int late = !strcmp(step, "dispatch-flow") || !strcmp(step, "make");
    if (!strcmp(step, "picture")) no_picture = 1;
    CHECK(!frame() && !vk_fg_active() && !vk_fg_wanted());
    if (!strcmp(step, "dispatch-flow")) CHECK(!strstr(done, "make"));
    const int parts = !strcmp(step, "prepare") || !strcmp(step, "picture") || late ? 11 : 0;
    CHECK(live == parts);
    fail = "", no_picture = 0, QUIET();
    CHECK(!frame() && !frame());
    EXPECT("");
    idle = 1, vk_fg_release();
    CHECK(!live);
}

static void behind(int is_stuck) {      // the GPU is more frames behind than the SDK has room for
    const int room = FFX_MAX_QUEUED_FRAMES;
    const VkFgScene s = scene();
    for (int k = 1; k <= room + 3; k++) {
        vk_fg_prepare(CB, &s), vk_fg_hudless(CB, I(20), VK_FORMAT_B10G11R11_UFLOAT_PACK32, 0, 0, 1920, 1080, 0);
        stuck = is_stuck && k > room;
        const int ok = vk_fg_generate(CB, (uint64_t)k, 1, I(30), VK_FORMAT_R8G8B8A8_SRGB, 1920, 1080);
        vk_fg_frame();
        CHECK(waits == (stuck ? 2 : k < room ? 0 : k - room + 1) && ok == !stuck);
        if (waits && !stuck) CHECK(waited_for == (uint64_t)(k - room + 1));
        if (stuck) return CHECK(!vk_fg_active());
    }
}

// ---- the upscaler
static Fsr3Frame picture = {I(11), VK_FORMAT_B10G11R11_UFLOAT_PACK32, I(12), I(13), I(14), 1280, 720, 1920, 1080, 0.25f, -0.5f, 0.1f, 5000, 0.9f, 16, 0, 0.5f, 0};
static int upscale(void) { return picture.fence++, gpu_at = picture.fence > 2 ? picture.fence - 2 : 0, fsr3_dispatch(CB, &picture); }
static void upscaler(void) {
    CHECK(upscale() && scratch == FFX_FSR3UPSCALER_CONTEXT_COUNT + 1 && live == 5);
    CHECK(up_is.flags == (FFX_FSR3UPSCALER_ENABLE_HIGH_DYNAMIC_RANGE | FFX_FSR3UPSCALER_ENABLE_DYNAMIC_RESOLUTION) && up_is.maxRenderSize.width == 1920 && up_is.maxUpscaleSize.height == 1080 && up_is.fpMessage);
    CHECK(is(upscaled.color, 11, VK_FORMAT_B10G11R11_UFLOAT_PACK32, 1280, 720, 0) && is(upscaled.depth, 12, VK_FORMAT_D32_SFLOAT, 1280, 720, 0) && is(upscaled.motionVectors, 13, VK_FORMAT_R16G16_SFLOAT, 1280, 720, 0) && is(upscaled.output, 14, VK_FORMAT_R16G16B16A16_SFLOAT, 1920, 1080, 1));
    CHECK(NUMBER(upscaled.dilatedDepth.resource) / 1000 == 6 && NUMBER(upscaled.dilatedMotionVectors.resource) / 1000 == 7 && NUMBER(upscaled.reconstructedPrevNearestDepth.resource) / 1000 == 8);
    CHECK(upscaled.renderSize.width == 1280 && upscaled.upscaleSize.width == 1920 && upscaled.jitterOffset.x == 0.25f && upscaled.jitterOffset.y == -0.5f && upscaled.motionVectorScale.x == 1 && upscaled.preExposure == 1 && upscaled.viewSpaceToMetersFactor == 1);
    CHECK(upscaled.frameTimeDelta == 16 && upscaled.enableSharpening && upscaled.sharpness == 0.5f && !upscaled.reset && !upscaled.flags && upscaled.cameraNear == 0.1f && upscaled.cameraFar == 5000);
    const size_t before = scratch;
    picture.w = 1920, picture.h = 1080, picture.reset = 1, picture.sharpness = 3, CHECK(upscale() && upscaled.reset && upscaled.sharpness == 1), picture.reset = 0;
    picture.sharpness = 0, CHECK(upscale() && !upscaled.enableSharpening && !upscaled.reset);
    picture.w = picture.h = 100, picture.ow = 1280, picture.oh = 720, CHECK(upscale() && upscaled.reset && upscale() && !upscaled.reset && scratch == before);
    picture.ow = 1000, picture.oh = 1440, CHECK(upscale() && scratch == 2 * before && up_is.maxUpscaleSize.width == 1920 && up_is.maxUpscaleSize.height == 1440 && live == 5);

    wchar_t wide[2000];
    for (int k = 0; k < 1999; k++) wide[k] = L'a';
    wide[1999] = 0, lines = 0;
    for (int k = 0; k < 100; k++) up_is.fpMessage(FFX_MESSAGE_TYPE_ERROR, wide);
    CHECK(lines == 32);
    idle = 0, fsr3_release(), CHECK(!live && idle), idle = 0, fsr3_release(), CHECK(!idle);
    CHECK(upscale() && live == 5);
    picture.w = 1001, CHECK(!upscale()), picture.w = 100, CHECK(!upscale());   // a scene larger than the picture: over for good
}
static void upscaler_behind(void) {
    for (int k = 1; k <= FFX_MAX_QUEUED_FRAMES; k++) {
        CHECK(waits == 0);
        picture.fence++, stuck = 1;
        CHECK(fsr3_dispatch(CB, &picture) == (k < FFX_MAX_QUEUED_FRAMES));
    }
    CHECK(waits == 1);
}
static void upscaler_breaks(const char *step) {
    fail = step, CHECK(!upscale()), fail = "", QUIET(), CHECK(!upscale() && !done[0]);
    CHECK(live == (!strcmp(step, "upscale") ? 5 : 0));
    fsr3_release(), CHECK(!live);
}

// ---- what the SDK asks for by name
static int same(const FfxShaderBlob &a, const FfxShaderBlob &b) { return a.size && a.size == b.size && !memcmp(a.data, b.data, a.size); }
static void lookups(void) {
    FfxShaderBlob b = {};
    const uint32_t turned = 1 << 2, half = 1 << 7;
    CHECK(ffxGetPermutationBlobByIndex(FFX_EFFECT_FRAMEINTERPOLATION, FFX_FRAMEINTERPOLATION_PASS_RECONSTRUCT_PREV_DEPTH, FFX_BIND_COMPUTE_SHADER_STAGE, turned | 3, &b) == FFX_OK && same(b, ffx_fi_blobs[1][FFX_FRAMEINTERPOLATION_PASS_RECONSTRUCT_PREV_DEPTH]));
    CHECK(ffxGetPermutationBlobByIndex(FFX_EFFECT_FRAMEINTERPOLATION, FFX_FRAMEINTERPOLATION_PASS_RECONSTRUCT_PREV_DEPTH, FFX_BIND_COMPUTE_SHADER_STAGE, 3, &b) == FFX_OK && same(b, ffx_fi_blobs[0][FFX_FRAMEINTERPOLATION_PASS_RECONSTRUCT_PREV_DEPTH]));
    for (int pass = 0; pass < FFX_OPTICALFLOW_PASS_COUNT; pass++) CHECK(ffxGetPermutationBlobByIndex(FFX_EFFECT_OPTICALFLOW, pass, FFX_BIND_COMPUTE_SHADER_STAGE, 0, &b) == FFX_OK && same(b, ffx_of_blobs[pass]));
    int small = 0;
    for (int pass = 0; pass < FFX_FSR3UPSCALER_PASS_COUNT; pass++) {
        if (ffxGetPermutationBlobByIndex(FFX_EFFECT_FSR3UPSCALER, pass, FFX_BIND_COMPUTE_SHADER_STAGE, half, &b) != FFX_OK) continue;
        const int pyramid = pass == FFX_FSR3UPSCALER_PASS_LUMA_PYRAMID || pass == FFX_FSR3UPSCALER_PASS_SHADING_CHANGE_PYRAMID;
        CHECK(same(b, ffx_fu_blobs[halves == 3 && !pyramid][pass])), small += halves == 3 && !pyramid;
        CHECK(ffxGetPermutationBlobByIndex(FFX_EFFECT_FSR3UPSCALER, pass, FFX_BIND_COMPUTE_SHADER_STAGE, 0, &b) == FFX_OK && same(b, ffx_fu_blobs[0][pass]));
    }
    CHECK(!same(ffx_fi_blobs[0][FFX_FRAMEINTERPOLATION_PASS_RECONSTRUCT_PREV_DEPTH], ffx_fi_blobs[1][FFX_FRAMEINTERPOLATION_PASS_RECONSTRUCT_PREV_DEPTH]) && (halves != 3 || small > 5));
    CHECK(ffxGetPermutationBlobByIndex(FFX_EFFECT_FSR3UPSCALER, 99, FFX_BIND_COMPUTE_SHADER_STAGE, 0, &b) != FFX_OK && ffxGetPermutationBlobByIndex(FFX_EFFECT_CAS, 0, FFX_BIND_COMPUTE_SHADER_STAGE, 0, &b) != FFX_OK);
    bool wide = true;
    CHECK(ffxIsWave64(FFX_EFFECT_OPTICALFLOW, 0, wide) == FFX_OK && !wide);
    FfxHost h = {};
    CHECK(ffx_host_open(&h, 2) == FFX_OK);
    CHECK(ask(nullptr, "vkCmdDispatch") == any_function && ask(nullptr, "vkGetBufferMemoryRequirements2KHR") == any_function && ask(nullptr, "vkCmdBeginDebugUtilsLabelEXT") && ask(nullptr, "vkCmdEndDebugUtilsLabelEXT") && !ask(nullptr, "vkOther"));
    ffx_host_close(&h), CHECK(!h.memory), ffx_host_close(&h);
}

int main(int argc, char **argv) {
    ctx.device = (VkDevice)1;
    const char *a = argc > 1 ? argv[1] : "", *b = argc > 2 ? argv[2] : "";
    if (!*a) usual();
    else if (!strcmp(a, "setting")) setting();
    else if (!strcmp(a, "hdr")) hdr_path();
    else if (!strcmp(a, "test")) shown_alone(atoi(b));
    else if (!strcmp(a, "debug")) {
        debug = view = 1;
        CHECK(frame() && interpolated.flags == FFX_FRAMEINTERPOLATION_DISPATCH_DRAW_DEBUG_VIEW && upscale() && upscaled.flags == FFX_FSR3UPSCALER_DISPATCH_DRAW_DEBUG_VIEW && up_is.flags & FFX_FSR3UPSCALER_ENABLE_DEBUG_CHECKING);
    } else if (!strcmp(a, "breaks")) breaks(b);
    else if (!strcmp(a, "behind")) behind(*b);
    else if (!strcmp(a, "upscaler")) !strcmp(b, "behind") ? upscaler_behind() : *b ? upscaler_breaks(b) : upscaler();
    else if (!strcmp(a, "lookups")) { if (*b) halves = atoi(b); lookups(); }
    else return 2;
    puts("ok");
}
