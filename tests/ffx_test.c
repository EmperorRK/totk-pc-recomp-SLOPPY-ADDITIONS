// Test of runtime/vk_ffx.c (Windows) with a pretended AMD library: which version is taken, what the library is told, when
// its context is made anew, that nothing the GPU may still use is used again, and that an error turns it off for good.
//   ffx_test [no_dll | no_entry <1-4> | random <seed>] [trace]
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
static HMODULE WINAPI fake_load(const wchar_t *path, HANDLE f, DWORD flags);
static FARPROC WINAPI fake_entry(HMODULE m, const char *name);
#define LoadLibraryExW fake_load
#define GetProcAddress fake_entry
#ifndef FFX_SRC
#define FFX_SRC "vk_ffx.c"
#endif
#include FFX_SRC
#undef LoadLibraryExW
#undef GetProcAddress

#define CHECK(c, ...) ((c) ? (void)0 : wrong(__LINE__, __VA_ARGS__))
static uint32_t seed = 1;
static uint32_t rnd(uint32_t n) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % n; }
static char said[1 << 14];
static size_t said_n;
static int trace;
static _Noreturn void wrong(int line, const char *f, ...) {
    va_list a;
    va_start(a, f);
    printf("line %d: ", line), vprintf(f, a), printf("\n%s", said);
    va_end(a);
    exit(1);
}
void rt_log(const char *f, ...) {
    va_list a;
    va_start(a, f);
    if (said_n > sizeof said - 2048) said_n = 0;
    said_n += (size_t)vsnprintf(said + said_n, 1536, f, a);
    if (trace) printf("log "), vprintf(f, a), printf("\n");
    va_end(a);
    said[said_n++] = '\n', said[said_n] = 0;
}
static void quiet(void) { said_n = 0, said[0] = 0; }
static VkCtx ctx = {.device = (VkDevice)(uintptr_t)0x100, .phys = (VkPhysicalDevice)(uintptr_t)0x200};
VkCtx *vk_ctx(void) { return &ctx; }
static int engine = UPSCALER_FSR4, debug, locked, idles, busy;
int vk_upscaler_engine(void) { return engine; }
int(rt_knob)(const char *n, const char *def) { CHECK(!strcmp(n, "FSR4_DEBUG") && !strcmp(def, "0"), "asked for %s", n); return debug; }
void vk_queue_lock(void) { CHECK(!locked++, "locked twice"); }
void vk_queue_unlock(void) { locked--; }
VKAPI_ATTR VkResult VKAPI_CALL vkDeviceWaitIdle(VkDevice d) { CHECK(d == ctx.device && locked, "waits without the queues"); idles++, busy = 0; return VK_SUCCESS; }
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice d, const char *n) { (void)d, (void)n; return NULL; }
static uint64_t done;
static int waited, stuck;
uint64_t vk_sync_fence_done(void) { return done; }
int vk_sync_fence_wait(uint64_t f, uint64_t ns) { CHECK(ns == 2000000000ull && f > done, "a needless wait"); waited++; if (!stuck) done = f; return !stuck; }

// ---- the library
static int no_dll, no_entry, contexts, query_fails, create_fails, dispatch_fails;
static uint64_t offered = 1;
static const char *offers[20] = {"4.0.2"};
static struct { uint32_t w, h, flags; uint64_t version, fence[4], n; } made;   // the context there is
static struct ffxDispatchDescUpscale last;
static uint64_t now;                   // the fence of the frame being recorded
static HMODULE WINAPI fake_load(const wchar_t *path, HANDLE f, DWORD flags) {
    static wchar_t want[1024];
    GetModuleFileNameW(NULL, want, 900), wcscpy(wcsrchr(want, L'\\') + 1, L"amd_fidelityfx_loader_vk.dll");
    CHECK(!wcscmp(path, want) && !f && flags == LOAD_WITH_ALTERED_SEARCH_PATH, "loads %ls", path);
    SetLastError(126);
    return no_dll ? NULL : (HMODULE)(uintptr_t)0x5000;
}
static ffxReturnCode_t query(ffxContext *c, ffxQueryDescHeader *h) {
    if (h->type == FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION) { CHECK(c && *c == &made, "of no context"); if (made.version == 1003) ((struct ffxQueryGetProviderVersion *)h)->versionName = "4.0.3x"; return 0; }
    const struct ffxQueryDescGetVersions *q = (void *)h;
    const VkDeviceContext *d = q->device;
    CHECK(!c && h->type == FFX_API_QUERY_DESC_TYPE_GET_VERSIONS && !h->pNext && q->createDescType == 0x10000 && d->vkDevice == ctx.device && d->vkPhysicalDevice == ctx.phys && d->vkDeviceProcAddr == vkGetDeviceProcAddr && *q->outputCount == 16, "the question for versions");
    for (uint64_t i = 0; i < offered && i < 16; i++) q->versionIds[i] = 1000 + i, q->versionNames[i] = offers[i];
    *q->outputCount = offered;
    return query_fails ? 4 : 0;
}
static ffxReturnCode_t make(ffxContext *c, ffxCreateContextDescHeader *h, const ffxAllocationCallbacks *a) {
    const struct ffxCreateContextDescUpscale *u = (void *)h;
    CHECK(!a && !*c && h->type == 0x10000 && u->fpMessage && u->maxRenderSize.width == u->maxUpscaleSize.width && u->maxRenderSize.height == u->maxUpscaleSize.height, "the context's description");
    const struct ffxCreateBackendVKDesc *b = (void *)h->pNext;
    CHECK(b->header.type == 0x01000003 && b->deviceContext.vkDevice == ctx.device && b->deviceContext.vkPhysicalDevice == ctx.phys && b->deviceContext.vkDeviceProcAddr == vkGetDeviceProcAddr, "the device");
    const struct ffxCreateContextDescUpscaleVersion *v = (void *)b->header.pNext;
    CHECK(v->header.type == 0x1000b && v->version == (4 << 22 | 1 << 12 | 2), "the interface's version");
    const struct ffxOverrideVersion *o = (void *)v->header.pNext;
    CHECK(o->header.type == 5 && !o->header.pNext, "the version to use");
    if (create_fails) return *c = create_fails == 2 ? NULL : (ffxContext)&made, create_fails == 2 ? 0 : 3;
    CHECK(!contexts++, "two contexts");
    memset(&made, 0, sizeof made), made.w = u->maxUpscaleSize.width, made.h = u->maxUpscaleSize.height, made.flags = u->flags, made.version = o->versionId, *c = &made;
    u->fpMessage(0, L"a \u00e9"), u->fpMessage(1, L"b"), u->fpMessage(1, NULL);
    if (trace) printf("context %u %u %#x %llu\n", made.w, made.h, made.flags, (unsigned long long)made.version);
    return 0;
}
static ffxReturnCode_t unmake(ffxContext *c, const ffxAllocationCallbacks *a) { CHECK(*c == &made && !a && !busy && contexts == 1, "destroys a context in use"); contexts--; if (trace) printf("destroyed\n"); return 0; }
static ffxReturnCode_t run(ffxContext *c, const ffxDispatchDescHeader *h) {
    CHECK(*c == &made && h->type == 0x10001 && !h->pNext, "dispatch");
    memcpy(&last, h, sizeof last);
    CHECK(last.upscaleSize.width <= made.w && last.upscaleSize.height <= made.h && last.renderSize.width <= last.upscaleSize.width && last.renderSize.height <= last.upscaleSize.height, "larger than the context");
    // what the dispatch three before used is used again now
    CHECK(made.n < 3 || made.fence[(made.n - 3) % 4] <= done, "uses again what the GPU still reads: dispatch %llu", (unsigned long long)made.n);
    made.fence[made.n++ % 4] = now, busy = 1;
    if (trace) { printf("dispatch"); for (size_t i = 16; i < sizeof last; i += 4) { uint32_t v; memcpy(&v, (char *)&last + i, 4); if (i != offsetof(struct ffxDispatchDescUpscale, enableSharpening) && i != offsetof(struct ffxDispatchDescUpscale, reset)) printf(" %x", v); } printf(" %d %d\n", last.enableSharpening, last.reset); }
    return dispatch_fails ? 6 : 0;
}
static FARPROC WINAPI fake_entry(HMODULE m, const char *n) {
    CHECK(m == (HMODULE)(uintptr_t)0x5000, "an entry of no library");
    static const char *const names[] = {"ffxQuery", "ffxCreateContext", "ffxDestroyContext", "ffxDispatch"};
    for (int i = 0; i < 4; i++) if (!strcmp(n, names[i])) return no_entry == i + 1 ? NULL : i == 0 ? (FARPROC)query : i == 1 ? (FARPROC)make : i == 2 ? (FARPROC)unmake : (FARPROC)run;
    wrong(__LINE__, "asks for %s", n);
}

static VkFfxDispatch frame(uint32_t sw, uint32_t sh, uint32_t w, uint32_t h) {
    return (VkFfxDispatch){.color = {(VkImage)(uintptr_t)1, VK_FORMAT_B10G11R11_UFLOAT_PACK32, sw, sh}, .depth = {(VkImage)(uintptr_t)2, VK_FORMAT_D32_SFLOAT, sw, sh}, .mv = {(VkImage)(uintptr_t)3, VK_FORMAT_R16G16_SFLOAT, sw, sh},
                           .out = {(VkImage)(uintptr_t)4, VK_FORMAT_R16G16B16A16_SFLOAT, w, h}, .jx = 0.25f, .jy = -0.5f, .dt_ms = 16, .cam_near = 0.1f, .cam_far = 5000, .fov_y = 0.8f, .sharpness = 0.3f};
}
static int show(VkFfxDispatch d) { d.fence = ++now; return vk_ffx_dispatch((VkCommandBuffer)(uintptr_t)8, &d); }
static void image_is(const struct FfxApiResource *r, uintptr_t n, uint32_t f, uint32_t w, uint32_t h, uint32_t usage, uint32_t state) {
    CHECK((uintptr_t)r->resource == n && r->state == state && r->description.type == 2 && r->description.format == f && r->description.width == w && r->description.height == h && r->description.depth == 1 && r->description.mipCount == 1 && !r->description.flags && r->description.usage == usage, "image %d", (int)n);
}
static void again(void) { vk_ffx_release(); memset(&F, 0, sizeof F), contexts = idles = waited = stuck = busy = 0, now = done = 0, create_fails = dispatch_fails = 0; vk_ffx_init(), quiet(); }

static void cases(void) {
    const char *ext[3] = {"VK_a"};
    uint32_t n = 1;
    static const VkExtensionProperties have[] = {{"VK_b"}, {"VK_KHR_cooperative_matrix"}, {"VK_EXT_shader_float8"}};
    CHECK(!vk_ffx_tried() && !vk_ffx_available() && !*vk_ffx_version() && !show(frame(960, 540, 1920, 1080)), "before the beginning");
    vk_ffx_release();
    engine = UPSCALER_FSR3, vk_ffx_init(), vk_ffx_device_exts(have, 3, ext, &n, 3);
    CHECK(!vk_ffx_tried() && n == 1 && !vk_ffx_wanted(), "another engine");
    engine = UPSCALER_FSR4;
    vk_ffx_device_exts(have, 1, ext, &n, 3);
    CHECK(n == 1, "extensions the card does not have");
    vk_ffx_device_exts(have, 2, ext, &n, 3), vk_ffx_device_exts(have, 2, ext, &n, 3);
    CHECK(n == 2 && !strcmp(ext[1], "VK_KHR_cooperative_matrix"), "an extension once");
    vk_ffx_device_exts(have, 3, ext, &n, 2);
    CHECK(n == 2, "a full list");
    // Versions.
    static const struct { const char *names[5]; int want; const char *list; } v[] = {
        {{"4.0.1", "5.1.0"}, 0, "using FSR 4.0.1"},
        {{"3.1.5", "4.0.2", "4.1.0", "4.0.9"}, 2, "3.1.5, 4.0.2, 4.1.0, 4.0.9; using FSR 4.1.0"}, {{"4.1.2", "4.1.1"}, 0, "using FSR 4.1.2"}, {{"4.1.1", "4.1.2", "5.0.0"}, 1, "using FSR 4.1.2"}, {{"4", NULL, "x"}, 0, "4, ?, x; using FSR 4"},
        {{"3.1.5"}, -1, "offer 3.1.5 for this device, no FSR 4"}, {{NULL}, -1, "no FSR 4"}, {{"4.0.10", "4.0.9"}, 0, "using FSR 4.0.10"}, {{"4.2.0", "4.1.77"}, 0, "using FSR 4.2.0"}};
    static const int counts[] = {2, 4, 2, 3, 3, 1, 1, 2, 2};
    for (int i = 0; i < 9; i++) {
        memcpy(offers, v[i].names, sizeof v[i].names), offered = (uint64_t)counts[i], quiet(), vk_ffx_init();
        CHECK(vk_ffx_tried() && vk_ffx_available() == (v[i].want >= 0) && strstr(said, v[i].list), "versions %d", i);
        CHECK(v[i].want < 0 ? !*vk_ffx_version() : !strncmp(vk_ffx_version(), "FSR 4", 5) && !strcmp(vk_ffx_version() + 4, v[i].names[v[i].want]), "takes %s", vk_ffx_version());
        CHECK(show(frame(960, 540, 1920, 1080)) == (v[i].want >= 0) && (v[i].want < 0 || made.version == 1000u + (unsigned)v[i].want), "the version of the context, %d", i);
        vk_ffx_release();
    }
    engine = UPSCALER_FSR3;
    CHECK(!vk_ffx_available(), "available for another engine");
    engine = UPSCALER_FSR4;
    for (int i = 0; i < 16; i++) offers[i] = i == 15 ? "4.3.0" : "3.1.4-with-a-very-long-name-that-fills-the-list";
    offered = 19, quiet(), vk_ffx_init();
    CHECK(vk_ffx_available() && !strcmp(vk_ffx_version(), "FSR 4.3.0"), "more than fit");
    offered = 0, quiet(), vk_ffx_init();
    CHECK(strstr(said, "no upscaler for this device (query 0, 0 versions;") != NULL, "no versions");
    CHECK(!vk_ffx_available(), "what the device before had");
    offered = 1, query_fails = 1, quiet(), vk_ffx_init(), query_fails = 0;
    CHECK(strstr(said, "(query 4, 1 versions;") != NULL, "a failed question");
    offers[0] = "4.0.2";

    // A frame.
    again();
    CHECK(show(frame(960, 540, 1920, 1080)) && contexts == 1 && made.w == 1920 && made.h == 1080 && made.flags == 0x61 && made.version == 1000 && !idles, "a context");
    CHECK(strstr(said, "error: a \xc3\xa9\n") && strstr(said, "warning: b\n") && strstr(said, "context up to 1920x1080 -> 1920x1080 with FSR 4.0.2 (flags 0x61)\n"), "what the log says");
    image_is(&last.color, 1, 16, 960, 540, 0, 0x14), image_is(&last.depth, 2, 28, 960, 540, 4, 0x14), image_is(&last.motionVectors, 3, 18, 960, 540, 0, 0x14), image_is(&last.output, 4, 4, 1920, 1080, 2, 2);
    CHECK(!last.exposure.resource && !last.reactive.resource && !last.transparencyAndComposition.resource && (uintptr_t)last.commandList == 8 && last.jitterOffset.x == 0.25f && last.jitterOffset.y == -0.5f && last.motionVectorScale.x == 1 && last.motionVectorScale.y == 1 && last.renderSize.width == 960 && last.renderSize.height == 540 && last.upscaleSize.width == 1920 && last.upscaleSize.height == 1080, "sizes and jitter");
    CHECK(last.enableSharpening && last.sharpness == 0.3f && last.frameTimeDelta == 16 && last.preExposure == 1 && !last.reset && last.cameraNear == 0.1f && last.cameraFar == 5000 && last.cameraFovAngleVertical == 0.8f && last.viewSpaceToMetersFactor == 1 && !last.flags, "the camera");
    VkFfxDispatch d = frame(960, 540, 1920, 1080);
    d.sharpness = 1.5f, d.reset = 4, d.mv.image = VK_NULL_HANDLE, d.color.format = VK_FORMAT_R16G16B16A16_SFLOAT, d.depth.format = VK_FORMAT_R8_UNORM, done = now;
    CHECK(show(d) && last.sharpness == 1 && last.reset && !last.motionVectors.resource && !last.motionVectors.description.width && last.color.description.format == 4 && !last.depth.description.format, "other values");
    d.sharpness = 0, d.reset = 0;
    CHECK(show(d) && !last.enableSharpening && !last.reset, "no sharpening");
    // Sizes.
    done = now;
    CHECK(show(frame(800, 450, 1920, 1080)) && !last.reset && !idles, "another scene size");
    CHECK(show(frame(800, 450, 1280, 1080)) && last.reset && !idles && made.w == 1920, "narrower"); done = now;
    CHECK(show(frame(800, 450, 1280, 1080)) && !last.reset, "the same again"); done = now;
    CHECK(show(frame(800, 450, 1280, 720)) && last.reset && !idles && show(frame(800, 450, 1280, 720)) && !last.reset, "lower"); done = now;
    CHECK(show(frame(800, 450, 1200, 1440)) && idles == 1 && made.w == 1920 && made.h == 1440 && !last.reset, "higher: a context for both"); done = now;
    CHECK(show(frame(800, 450, 2560, 1440)) && idles == 2 && made.w == 2560 && made.h == 1440, "wider"); done = now;
    CHECK(show(frame(800, 450, 2600, 900)) && idles == 3 && made.w == 2600 && made.h == 1440, "wider and lower");
    // Frames on their way.
    again();
    for (int i = 0; i < 3; i++) CHECK(show(frame(960, 540, 1920, 1080)) && !waited, "three frames on their way");
    CHECK(show(frame(960, 540, 1920, 1080)) && waited == 1 && done == 1 && strstr(said, "waiting for the submission of a dispatch 3 back"), "the fourth waits for the first");
    done = 3, quiet();
    CHECK(show(frame(960, 540, 1920, 1080)) && show(frame(960, 540, 1920, 1080)) && waited == 1 && show(frame(960, 540, 1920, 1080)) && waited == 2 && !strstr(said, "waiting"), "said once");
    vk_ffx_release();
    CHECK(!contexts && idles == 1 && strstr(said, "2 dispatches waited"), "the end");
    quiet(), vk_ffx_release();
    CHECK(!said_n && idles == 1, "the end twice");
    CHECK(show(frame(960, 540, 1920, 1080)) && waited == 2, "a new context remembers no frames");
    // What goes wrong stays off.
    again(), show(frame(960, 540, 1920, 1080)), show(frame(960, 540, 1920, 1080)), show(frame(960, 540, 1920, 1080)), stuck = 1;
    CHECK(!show(frame(960, 540, 1920, 1080)) && strstr(said, "submission 1 of a dispatch 3 back is not done"), "stuck");
    stuck = 0, done = now;
    CHECK(!show(frame(960, 540, 1920, 1080)), "on again");
    again();
    CHECK(!show(frame(1921, 540, 1920, 1080)) && strstr(said, "a 1921x540 scene is larger") && !show(frame(960, 540, 1920, 1080)), "too wide");
    again();
    CHECK(!show(frame(960, 1081, 1920, 1080)), "too high");
    for (int i = 1; i < 3; i++) {
        again(), create_fails = i;
        CHECK(!show(frame(960, 540, 1920, 1080)) && strstr(said, "context creation failed"), "no context");
        create_fails = 0;
        CHECK(!show(frame(960, 540, 1920, 1080)), "tries again");
        vk_ffx_release();
    }
    again(), dispatch_fails = 1;
    CHECK(!show(frame(960, 540, 1920, 1080)) && strstr(said, "dispatch failed (6) at 960x540 -> 1920x1080"), "a failed dispatch");
    dispatch_fails = 0;
    CHECK(!show(frame(960, 540, 1920, 1080)) && contexts == 1, "after it");
    again(), debug = 1, offered = 4, offers[3] = "4.1.0", vk_ffx_init();
    CHECK(show(frame(960, 540, 1920, 1080)) && made.flags == 0xe1 && strstr(said, "with 4.0.3x"), "TOTK_FSR4_DEBUG");
    vk_ffx_release();
}

int main(int n, char **v) {
    trace = !strcmp(v[n - 1], "trace");
    if (n > 1 && !strncmp(v[1], "no_", 3)) {
        no_dll = !strcmp(v[1], "no_dll"), no_entry = n > 2 ? atoi(v[2]) : 0, vk_ffx_init();
        CHECK(vk_ffx_tried() && !vk_ffx_available() && strstr(said, no_dll ? "cannot load amd_fidelityfx_loader_vk.dll next to totk.exe (error 126)" : "lacks the ffx-api entry points"), "%s", v[1]);
        quiet(), vk_ffx_init();
        CHECK(!said_n && !show(frame(960, 540, 1920, 1080)), "tries again");
        return 0;
    }
    if (n < 3 || strcmp(v[1], "random")) return cases(), 0;
    seed = (uint32_t)atoi(v[2]) * 2654435761u;
    vk_ffx_init();
    uint32_t w = 1920, h = 1080;
    for (int i = 0; i < 2000; i++) {
        if (rnd(40) == 0) w = 800 + rnd(3000), h = 500 + rnd(1600);
        if (rnd(200) == 0) vk_ffx_release();
        VkFfxDispatch d = frame(1 + rnd(w), 1 + rnd(h), w, h);
        d.jx = (float)rnd(100) / 100, d.sharpness = (float)rnd(5) / 3, d.reset = rnd(10) == 0;
        const uint64_t finished = now > 5 ? now - rnd(5) : now;
        if (finished > done) done = finished;
        CHECK(show(d), "a frame");
    }
    vk_ffx_release();
    CHECK(!contexts, "a context is left");
}
