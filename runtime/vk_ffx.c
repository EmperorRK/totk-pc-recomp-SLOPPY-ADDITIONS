// AMD FSR 4 as the scene upscaler (scene_upscaler = fsr4), on Windows: AMD ships it as signed libraries only, so they are
// loaded while the game runs, from the folder of totk.exe, and called through the interface in ffx_api_min.h. The first,
// amd_fidelityfx_loader_vk.dll, finds the upscaler itself beside it.
//
// The upscaler brings several versions and says which of them the graphics card runs. We take the newest FSR 4 and hold it to
// that. A card without one gets no upscaler; FSR 3.1 is an engine of its own here (vk_fsr3.cpp).
//
// FSR's conventions are those our frame is made with: motion vectors in pixels of the scene from this frame to the last,
// without the jitter; jitter in the same pixels, y down; depth from 0 near to 1 at a finite far plane; linear light, to
// which FSR finds the exposure itself.
#include "vk_ffx.h"

#include "cfg.h"
#include "host.h"

#ifndef _WIN32
int vk_ffx_wanted(void) { return 0; }
void vk_ffx_device_exts(const VkExtensionProperties *have, uint32_t nhave, const char **ext, uint32_t *n, uint32_t max) { (void)have, (void)nhave, (void)ext, (void)n, (void)max; }
void vk_ffx_init(void) {}
int vk_ffx_tried(void) { return 0; }
int vk_ffx_available(void) { return 0; }
int vk_ffx_dispatch(VkCommandBuffer cb, const VkFfxDispatch *d) { return (void)cb, (void)d, 0; }
void vk_ffx_release(void) {}
const char *vk_ffx_version(void) { return ""; }
#else
#include <stdio.h>
#include <string.h>
#include <windows.h>

#include "ffx_api_min.h"

enum { VERSIONS = 16 };
// The library keeps what a dispatch uses for this many dispatches and then uses it again, without asking the GPU
// (FFX_MAX_QUEUED_FRAMES in the SDK).
enum { KEPT = 4 };

static struct {   // the library; it stays loaded until the game ends
    int tried, loaded;
    PfnFfxCreateContext create;
    PfnFfxDestroyContext destroy;
    PfnFfxQuery query;
    PfnFfxDispatch dispatch;
} lib;
static struct {
    VkDeviceContext device;
    int available, failed;        // failed: no more FSR 4 in this run
    uint64_t version;             // the library's number for it
    char name[48];
    ffxContext context;
    uint32_t most_w, most_h;      // the largest picture the context makes
    uint32_t w, h;                // the size of the last one; 0: none yet
    uint64_t fence[KEPT];         // of the last dispatches: number n at n % KEPT
    uint64_t dispatches, waits;
} F;

int vk_ffx_wanted(void) { return vk_upscaler_engine() == UPSCALER_FSR4; }
int vk_ffx_tried(void) { return lib.tried; }
int vk_ffx_available(void) { return vk_ffx_wanted() && F.available; }
const char *vk_ffx_version(void) { return F.available ? F.name : ""; }

static int load(void) {
    if (lib.tried) return lib.loaded;
    lib.tried = 1;
    static const wchar_t name[] = L"amd_fidelityfx_loader_vk.dll";
    static wchar_t path[32768 + 32];   // Windows has no longer ones
    DWORD n = GetModuleFileNameW(NULL, path, 32768);
    while (n && path[n - 1] != L'\\') n--;
    memcpy(path + n, name, sizeof name);
    const HMODULE dll = LoadLibraryExW(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);   // it looks for the other one in the same folder
    if (!dll) {
        rt_log("fsr4: cannot load amd_fidelityfx_loader_vk.dll next to totk.exe (error %lu): the scene upscaler is off", GetLastError());
        return 0;
    }
    lib.create = (PfnFfxCreateContext)(void *)GetProcAddress(dll, "ffxCreateContext");
    lib.destroy = (PfnFfxDestroyContext)(void *)GetProcAddress(dll, "ffxDestroyContext");
    lib.query = (PfnFfxQuery)(void *)GetProcAddress(dll, "ffxQuery");
    lib.dispatch = (PfnFfxDispatch)(void *)GetProcAddress(dll, "ffxDispatch");
    lib.loaded = lib.create && lib.destroy && lib.query && lib.dispatch;
    if (!lib.loaded) rt_log("fsr4: amd_fidelityfx_loader_vk.dll lacks the ffx-api entry points: the scene upscaler is off");
    return lib.loaded;
}

// Two extensions FSR 4's network is faster with, or needs: asked for where the card has them. All else it uses is in
// Vulkan 1.3 and enabled anyway (vk_device.c).
void vk_ffx_device_exts(const VkExtensionProperties *have, uint32_t nhave, const char **ext, uint32_t *n, uint32_t max) {
    static const char *const useful[] = {VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME,
#ifdef VK_EXT_SHADER_FLOAT8_EXTENSION_NAME
                                         VK_EXT_SHADER_FLOAT8_EXTENSION_NAME,
#endif
    };
    for (size_t u = 0; u < sizeof useful / sizeof *useful && vk_ffx_wanted(); u++) {
        int there = 0, listed = 0;
        for (uint32_t i = 0; i < nhave; i++) there |= !strcmp(have[i].extensionName, useful[u]);
        for (uint32_t i = 0; i < *n; i++) listed |= !strcmp(ext[i], useful[u]);
        if (there && !listed && *n < max) ext[(*n)++] = useful[u];
    }
}

void vk_ffx_init(void) {   // for the device just made
    F.available = 0;
    if (!vk_ffx_wanted() || !load()) return;
    F.device = (VkDeviceContext){vk_ctx()->device, vk_ctx()->phys, vkGetDeviceProcAddr};
    uint64_t n = VERSIONS, id[VERSIONS] = {0};
    const char *name[VERSIONS] = {0};
    struct ffxQueryDescGetVersions ask = {.header = {.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS},
                                          .createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE, .device = &F.device,
                                          .outputCount = &n, .versionIds = id, .versionNames = name};
    const ffxReturnCode_t r = lib.query(NULL, &ask.header);
    if (r != FFX_API_RETURN_OK || !n) {
        rt_log("fsr4: no upscaler for this device (query %u, %llu versions; is amd_fidelityfx_upscaler_vk.dll next to totk.exe?): "
               "the scene upscaler is off", (unsigned)r, (unsigned long long)n);
        return;
    }
    char list[256] = "";
    size_t at = 0;
    long newest = -1;
    for (uint64_t i = 0; i < n && i < VERSIONS; i++) {
        int major = 0, minor = 0, patch = 0;
        if (at < sizeof list) at += (size_t)snprintf(list + at, sizeof list - at, "%s%s", i ? ", " : "", name[i] ? name[i] : "?");
        if (!name[i] || sscanf(name[i], "%d.%d.%d", &major, &minor, &patch) < 1 || major != 4 || minor * 10000L + patch <= newest) continue;
        newest = minor * 10000L + patch, F.version = id[i], F.available = 1;
        snprintf(F.name, sizeof F.name, "FSR %s", name[i]);
    }
    if (F.available) rt_log("fsr4: upscaler versions for this device: %s; using %s", list, F.name);
    else rt_log("fsr4: the FSR libraries offer %s for this device, no FSR 4: the scene upscaler is off", list);
}

static void message(uint32_t type, const wchar_t *text) {   // from the library
    char s[1024];
    if (text && WideCharToMultiByte(CP_UTF8, 0, text, -1, s, sizeof s, NULL, NULL))
        rt_log("fsr4: %s: %s", type == FFX_API_MESSAGE_TYPE_ERROR ? "error" : "warning", s);
}

// A context for pictures up to w x h, of scenes up to that size.
static int create(uint32_t w, uint32_t h) {
    struct ffxOverrideVersion pin = {.header = {.type = FFX_API_DESC_TYPE_OVERRIDE_VERSION}, .versionId = F.version};
    struct ffxCreateContextDescUpscaleVersion api = {.header = {FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION, &pin.header}, .version = FFX_UPSCALER_VERSION};
    struct ffxCreateBackendVKDesc vulkan = {.header = {FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK, &api.header}, .deviceContext = F.device};
    struct ffxCreateContextDescUpscale want = {
        .header = {FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE, &vulkan.header},
        .flags = FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE | FFX_UPSCALE_ENABLE_AUTO_EXPOSURE | FFX_UPSCALE_ENABLE_DYNAMIC_RESOLUTION |
                 (rt_knob("FSR4_DEBUG", "0") ? FFX_UPSCALE_ENABLE_DEBUG_CHECKING : 0),   // the library checks our calls
        .maxRenderSize = {w, h}, .maxUpscaleSize = {w, h}, .fpMessage = message};
    const ffxReturnCode_t r = lib.create(&F.context, &want.header, NULL);
    if (r != FFX_API_RETURN_OK || !F.context) {
        rt_log("fsr4: context creation failed (%u) at %ux%u: FSR 4 off for this run", (unsigned)r, w, h);
        return F.context = NULL, 0;
    }
    struct ffxQueryGetProviderVersion made = {.header = {.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION}};
    lib.query(&F.context, &made.header);
    rt_log("fsr4: context up to %ux%u -> %ux%u with %s (flags %#x)", w, h, w, h, made.versionName ? made.versionName : F.name, want.flags);
    F.most_w = w, F.most_h = h, F.w = F.h = 0;
    F.dispatches = 0;   // the fences of the context before count no more
    return 1;
}

static void destroy(void) {   // once the GPU is done with it; other threads submit too, so the queues are held meanwhile
    if (!F.context) return;
    vk_queue_lock();
    vkDeviceWaitIdle(vk_ctx()->device);
    vk_queue_unlock();
    lib.destroy(&F.context, NULL);
    F.context = NULL;
}

// The library is about to use again what the dispatch KEPT - 1 before this one used. With the two or three frames the game
// has on the way that one is long done.
static int wait_for_oldest(uint64_t fence) {
    const uint64_t oldest = F.dispatches >= KEPT - 1 ? F.fence[(F.dispatches + 1) % KEPT] : 0;
    if (oldest && vk_sync_fence_done() < oldest) {
        if (!F.waits++) rt_log("fsr4: waiting for the submission of a dispatch %d back (more frames in flight than the SDK's rings hold)", KEPT - 1);
        if (!vk_sync_fence_wait(oldest, 2000000000ull)) {
            rt_log("fsr4: the submission %llu of a dispatch %d back is not done after 2 s: FSR 4 off for this run", (unsigned long long)oldest, KEPT - 1);
            return 0;
        }
    }
    F.fence[F.dispatches % KEPT] = fence;
    return 1;
}

// All our images are in the layout GENERAL, which is what the library takes these two states for and leaves them in.
static struct FfxApiResource image(const VkFfxImage *i, uint32_t usage, enum FfxApiResourceState state) {
    if (!i->image) return (struct FfxApiResource){0};
    const uint32_t format = i->format == VK_FORMAT_B10G11R11_UFLOAT_PACK32 ? FFX_API_SURFACE_FORMAT_R11G11B10_FLOAT
                          : i->format == VK_FORMAT_R16G16B16A16_SFLOAT     ? FFX_API_SURFACE_FORMAT_R16G16B16A16_FLOAT
                          : i->format == VK_FORMAT_R16G16_SFLOAT           ? FFX_API_SURFACE_FORMAT_R16G16_FLOAT
                          : i->format == VK_FORMAT_D32_SFLOAT              ? FFX_API_SURFACE_FORMAT_R32_FLOAT
                                                                           : FFX_API_SURFACE_FORMAT_UNKNOWN;
    return (struct FfxApiResource){.resource = (void *)i->image, .state = state,
                                   .description = {.type = FFX_API_RESOURCE_TYPE_TEXTURE2D, .format = format, .width = i->width,
                                                   .height = i->height, .depth = 1, .mipCount = 1, .usage = usage}};
}

static int dispatch(VkCommandBuffer cb, const VkFfxDispatch *d) {
    const uint32_t w = d->out.width, h = d->out.height, sw = d->color.width, sh = d->color.height;
    if (!F.context || w > F.most_w || h > F.most_h) {   // a smaller picture keeps the context
        const uint32_t mw = F.context && F.most_w > w ? F.most_w : w, mh = F.context && F.most_h > h ? F.most_h : h;
        destroy();
        if (!create(mw, mh)) return 0;
    }
    if (sw > w || sh > h) {
        rt_log("fsr4: a %ux%u scene is larger than the %ux%u output: FSR 4 off for this run", sw, sh, w, h);
        return 0;
    }
    if (!wait_for_oldest(d->fence)) return 0;
    const int resized = F.w && (w != F.w || h != F.h);   // what it remembers does not fit; another scene size does no harm
    F.w = w, F.h = h, F.dispatches++;
    const struct ffxDispatchDescUpscale u = {
        .header = {.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE}, .commandList = (void *)cb,
        .color = image(&d->color, FFX_API_RESOURCE_USAGE_READ_ONLY, FFX_API_RESOURCE_STATE_GENERIC_READ),
        .depth = image(&d->depth, FFX_API_RESOURCE_USAGE_DEPTHTARGET, FFX_API_RESOURCE_STATE_GENERIC_READ),
        .motionVectors = image(&d->mv, FFX_API_RESOURCE_USAGE_READ_ONLY, FFX_API_RESOURCE_STATE_GENERIC_READ),
        .output = image(&d->out, FFX_API_RESOURCE_USAGE_UAV, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS),
        .jitterOffset = {d->jx, d->jy}, .motionVectorScale = {1, 1}, .renderSize = {sw, sh}, .upscaleSize = {w, h},
        .enableSharpening = d->sharpness > 0, .sharpness = d->sharpness < 1 ? d->sharpness : 1,
        .frameTimeDelta = d->dt_ms, .preExposure = 1, .reset = d->reset || resized,
        .cameraNear = d->cam_near, .cameraFar = d->cam_far, .cameraFovAngleVertical = d->fov_y, .viewSpaceToMetersFactor = 1};
    const ffxReturnCode_t r = lib.dispatch(&F.context, &u.header);
    if (r != FFX_API_RETURN_OK) rt_log("fsr4: dispatch failed (%u) at %ux%u -> %ux%u: FSR 4 off for this run", (unsigned)r, sw, sh, w, h);
    return r == FFX_API_RETURN_OK;
}

int vk_ffx_dispatch(VkCommandBuffer cb, const VkFfxDispatch *d) {
    if (!F.available || F.failed) return 0;
    F.failed = !dispatch(cb, d);
    return !F.failed;
}

void vk_ffx_release(void) {
    if (!F.context || !vk_ctx() || !vk_ctx()->device) return;
    if (F.waits) rt_log("fsr4: %llu dispatches waited for an earlier one's submission", (unsigned long long)F.waits);
    destroy();
}
#endif
