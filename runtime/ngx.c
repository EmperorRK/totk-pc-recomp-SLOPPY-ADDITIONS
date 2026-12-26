// See ngx.h. The driver's core is _nvngx.dll on Windows, where the registry names it, and libnvidia-ngx.so.1 on Linux
// (plat_ngx_core_path). DLSS's model is a library of its own, which NGX looks for in the game's folder.
#include "ngx.h"
#include "host.h"
#include "platform/platform.h"
#include <stdbool.h>
#include <string.h>
#include <wchar.h>

#ifdef _WIN32
#define DLSS_LIBRARY "nvngx_dlss.dll"
#else
#define DLSS_LIBRARY "libnvidia-ngx-dlss.so.<version>"
#endif

// ---- the interface, as NVIDIA documents it
typedef int Result;
static int good(Result r) { return ((unsigned)r & 0xFFF00000u) != 0xBAD00000u; }
enum { INTERFACE = 0x15, DLSS_FEATURE = 1 };
#define APPLICATION 231313132ull             // the number NVIDIA gives programs without one of their own

typedef struct Params { const void *const *methods; } Params;
typedef struct {
    union {
        struct { VkImageView view; VkImage image; VkImageSubresourceRange range; VkFormat format; unsigned w, h; } image;
        struct { VkBuffer buffer; unsigned size; } buffer;
    } of;
    int is_buffer;
    bool written;
} Resource;

static struct {
    Result (*init)(unsigned long long app, const wchar_t *folder, VkInstance, VkPhysicalDevice, VkDevice,
                   PFN_vkGetInstanceProcAddr, PFN_vkGetDeviceProcAddr, int interface, const void *more);
    Result (*extensions)(unsigned *instance_n, const char ***instance, unsigned *device_n, const char ***device);
    Result (*capabilities)(Params **);
    Result (*params_make)(Params **);
    Result (*params_free)(Params *);
    Result (*make)(VkCommandBuffer, int feature, Params *, NgxDlss **);
    Result (*run)(VkCommandBuffer, const NgxDlss *, const Params *, void *progress);
    Result (*free)(NgxDlss *);
} ngx;
static int asked, loaded, ready;

// The parameter object is a C++ class: eight overloads of Set, then eight of Get, called through its table of methods.
// The SDK declares them for u64, float, double, u32, int, two Direct3D pointers and void *. GCC, which built the Linux
// core, keeps that order in the table; MSVC turns each group of overloads around.
enum { OF_U64, OF_FLOAT, OF_DOUBLE, OF_U32, OF_INT, OF_D3D11, OF_D3D12, OF_POINTER, OVERLOADS };
static const void *method(const Params *p, int of, int get) {
#ifdef _WIN32
    of = OVERLOADS - 1 - of;
#endif
    return p->methods[of + (get ? OVERLOADS : 0)];
}
static void set_u(Params *p, const char *name, unsigned v) { ((void (*)(Params *, const char *, unsigned))method(p, OF_U32, 0))(p, name, v); }
static void set_i(Params *p, const char *name, int v) { ((void (*)(Params *, const char *, int))method(p, OF_INT, 0))(p, name, v); }
static void set_f(Params *p, const char *name, float v) { ((void (*)(Params *, const char *, float))method(p, OF_FLOAT, 0))(p, name, v); }
static void set_p(Params *p, const char *name, void *v) { ((void (*)(Params *, const char *, void *))method(p, OF_POINTER, 0))(p, name, v); }
static int get_u(const Params *p, const char *name, unsigned *v) { return good(((Result (*)(const Params *, const char *, unsigned *))method(p, OF_U32, 1))(p, name, v)); }
static int get_i(const Params *p, const char *name, int *v) { return good(((Result (*)(const Params *, const char *, int *))method(p, OF_INT, 1))(p, name, v)); }
static int get_f(const Params *p, const char *name, float *v) { return good(((Result (*)(const Params *, const char *, float *))method(p, OF_FLOAT, 1))(p, name, v)); }
static int get_p(const Params *p, const char *name, void **v) { return good(((Result (*)(const Params *, const char *, void **))method(p, OF_POINTER, 1))(p, name, v)); }

// ---- loading
static int load(void) {
    if (asked) return loaded;
    asked = 1;
    char path[PLAT_PATH_MAX];
    if (!plat_ngx_core_path(path, sizeof path)) {
        rt_log("ngx: the driver brings no NGX: no DLSS");
        return 0;
    }
    void *core = plat_lib_open(path);
    if (!core) {
        char why[256];
        plat_lib_error(why, sizeof why);
        rt_log("ngx: cannot load %s (%s): no DLSS", path, why);
        return 0;
    }
    const struct { void **to; const char *name; } want[] = {
        {(void **)&ngx.init, "NVSDK_NGX_VULKAN_Init_Ext2"},
        {(void **)&ngx.extensions, "NVSDK_NGX_VULKAN_RequiredExtensions"},
        {(void **)&ngx.capabilities, "NVSDK_NGX_VULKAN_GetCapabilityParameters"},
        {(void **)&ngx.params_make, "NVSDK_NGX_VULKAN_AllocateParameters"},
        {(void **)&ngx.make, "NVSDK_NGX_VULKAN_CreateFeature"},
        {(void **)&ngx.run, "NVSDK_NGX_VULKAN_EvaluateFeature"},
        {(void **)&ngx.free, "NVSDK_NGX_VULKAN_ReleaseFeature"},
    };
    for (size_t i = 0; i < sizeof want / sizeof *want; i++)
        if (!(*want[i].to = plat_lib_sym(core, want[i].name))) {
            rt_log("ngx: %s has no %s: no DLSS", path, want[i].name);
            return 0;
        }
    ngx.params_free = plat_lib_sym(core, "NVSDK_NGX_VULKAN_DestroyParameters");   // not in every version
    rt_log("ngx: %s", path);
    return loaded = 1;
}

static void add(const char *name, const char **ext, uint32_t *n, uint32_t max) {
    for (uint32_t i = 0; i < *n; i++) if (!strcmp(ext[i], name)) return;
    if (*n < max) ext[(*n)++] = name;
}

void ngx_instance_exts(const char **ext, uint32_t *n, uint32_t max) {
    unsigned ni = 0, nd = 0;
    const char **instance = NULL, **device = NULL;
    if (!load() || !good(ngx.extensions(&ni, &instance, &nd, &device))) return;
    for (unsigned i = 0; i < ni; i++) add(instance[i], ext, n, max);
}

void ngx_device_exts(const VkExtensionProperties *have, uint32_t nhave, const char **ext, uint32_t *n, uint32_t max) {
    unsigned ni = 0, nd = 0;
    const char **instance = NULL, **device = NULL;
    if (!load() || !good(ngx.extensions(&ni, &instance, &nd, &device))) return;
    for (unsigned i = 0; i < nd; i++) {
        uint32_t k = 0;
        while (k < nhave && strcmp(have[k].extensionName, device[i])) k++;
        if (k < nhave) add(device[i], ext, n, max);
        else rt_log("ngx: the device has no %s, which NGX asks for", device[i]);
    }
}

// The table of methods is this file's assumption about another compiler, so it is tried on values that would come back
// changed through any other method.
static int methods_right(void) {
    Params *p = NULL;
    if (!good(ngx.params_make(&p)) || !p) return 0;
    int i = 0;
    unsigned u = 0;
    float f = 0;
    void *v = NULL;
    set_i(p, "Check.Int", -7);
    set_u(p, "Check.Unsigned", 0xf0000001u);
    set_f(p, "Check.Float", 0.375f);
    set_p(p, "Check.Pointer", &p);
    const int right = get_i(p, "Check.Int", &i) && i == -7 && get_u(p, "Check.Unsigned", &u) && u == 0xf0000001u &&
                      get_f(p, "Check.Float", &f) && f == 0.375f && get_p(p, "Check.Pointer", &v) && v == (void *)&p;
    if (ngx.params_free) ngx.params_free(p);
    if (!right) rt_log("ngx: its parameters do not come back as they were set (%d %u %g %p): no DLSS", i, u, f, v);
    return right;
}

int ngx_start(void) {
    wchar_t folder[PLAT_PATH_MAX];           // for DLSS's library and NGX's own logs
    if (!load()) return 0;
    if (!plat_exe_dir_wide(folder, PLAT_PATH_MAX)) return rt_log("ngx: the game's folder has no name NGX takes: no DLSS"), 0;
    const VkCtx *c = vk_ctx();
    const Result r = ngx.init(APPLICATION, folder, c->instance, c->phys, c->device, vkGetInstanceProcAddr, vkGetDeviceProcAddr, INTERFACE, NULL);
    if (!good(r)) return rt_log("ngx: does not start (%08x): no DLSS", (unsigned)r), 0;
    if (!methods_right()) return 0;
    Params *can = NULL;
    int dlss = 0, old_driver = 0;
    if (good(ngx.capabilities(&can)) && can) {
        get_i(can, "SuperSampling.Available", &dlss);
        get_i(can, "SuperSampling.NeedsUpdatedDriver", &old_driver);
    }
    rt_log("ngx: DLSS %s%s", dlss ? "available" : "NOT available (is " DLSS_LIBRARY " beside the game?)", old_driver ? "; the driver needs an update" : "");
    return ready = dlss != 0;
}

int ngx_ready(void) { return ready; }
int ngx_asked(void) { return asked; }

// ---- DLSS
// The modes by their share of the output's width: Quality two thirds, Balanced 0.58, Performance a half.
int ngx_dlss_mode(uint32_t w, uint32_t ow) {
    if (w >= ow) return 5;
    const double share = (double)w / ow;
    return share >= 0.66 ? 2 : share >= 0.57 ? 1 : share >= 0.49 ? 0 : 3;
}

// NVIDIA's advice for DLSS 4.5: model K, but M in Performance and L in Ultra Performance.
static unsigned model_for(int mode, int preset) { return (unsigned)(preset ? preset : mode == 0 ? 13 : mode == 3 ? 12 : 11); }
int ngx_dlss_preset(const NgxDlssSetup *s) { return (int)model_for(ngx_dlss_mode(s->w, s->ow), s->preset); }

static Params *params;                       // one object, filled in anew by every call

NgxDlss *ngx_dlss_make(VkCommandBuffer cb, const NgxDlssSetup *s, unsigned *error) {
    static const struct { const char *name; int mode; } models[] = {
        {"DLSS.Hint.Render.Preset.DLAA", 5}, {"DLSS.Hint.Render.Preset.UltraQuality", 2}, {"DLSS.Hint.Render.Preset.Quality", 2},
        {"DLSS.Hint.Render.Preset.Balanced", 1}, {"DLSS.Hint.Render.Preset.Performance", 0}, {"DLSS.Hint.Render.Preset.UltraPerformance", 3}};
    *error = 0;
    if (!params) {
        const Result r = ngx.params_make(&params);
        if (!good(r) || !params) return *error = (unsigned)r, params = NULL, NULL;
    }
    set_u(params, "CreationNodeMask", 1);
    set_u(params, "VisibilityNodeMask", 1);
    set_u(params, "Width", s->w);
    set_u(params, "Height", s->h);
    set_u(params, "OutWidth", s->ow);
    set_u(params, "OutHeight", s->oh);
    set_i(params, "PerfQualityValue", ngx_dlss_mode(s->w, s->ow));
    // The scene is linear light (1) and its motion as large as itself (2). DLSS's own estimate of the exposure (64) moves
    // with the camera in the Depths, where nearly everything is dark: distant blocks in even fog changed by up to 0.7 of
    // 255 from frame to frame, where the game's own picture holds still. Without it the exposure is 1.
    set_i(params, "DLSS.Feature.Create.Flags", 1 | 2 | (s->fixed_exposure ? 0 : 64));
    set_i(params, "DLSS.Enable.Output.Subrects", 0);
    for (size_t i = 0; i < sizeof models / sizeof *models; i++) set_u(params, models[i].name, model_for(models[i].mode, s->preset));
    NgxDlss *made = NULL;
    const Result r = ngx.make(cb, DLSS_FEATURE, params, &made);
    if (good(r)) return made;
    return *error = (unsigned)r, NULL;
}

void ngx_dlss_free(NgxDlss *d) { if (d) ngx.free(d); }

static Resource resource(const NgxImage *i, uint32_t w, uint32_t h, VkImageAspectFlags aspect, bool written) {
    Resource r;
    memset(&r, 0, sizeof r);
    r.of.image.view = i->view, r.of.image.image = i->image, r.of.image.format = i->format, r.of.image.w = w, r.of.image.h = h;
    r.of.image.range = (VkImageSubresourceRange){aspect, 0, 1, 0, 1};
    r.written = written;
    return r;
}

unsigned ngx_dlss_run(VkCommandBuffer cb, NgxDlss *d, const NgxDlssFrame *f) {
    Resource color = resource(&f->color, f->w, f->h, VK_IMAGE_ASPECT_COLOR_BIT, false), depth = resource(&f->depth, f->w, f->h, VK_IMAGE_ASPECT_DEPTH_BIT, false);
    Resource motion = resource(&f->motion, f->w, f->h, VK_IMAGE_ASPECT_COLOR_BIT, false), out = resource(&f->out, f->ow, f->oh, VK_IMAGE_ASPECT_COLOR_BIT, true);
    Resource bias = resource(&f->bias, f->w, f->h, VK_IMAGE_ASPECT_COLOR_BIT, false);
    set_p(params, "Color", &color);
    set_p(params, "Depth", &depth);
    set_p(params, "MotionVectors", &motion);
    set_p(params, "Output", &out);
    set_p(params, "DLSS.Input.Bias.Current.Color.Mask", f->bias.image ? &bias : NULL);   // said each time: the object keeps it
    set_u(params, "DLSS.Input.Bias.Current.Color.Subrect.Base.X", 0);
    set_u(params, "DLSS.Input.Bias.Current.Color.Subrect.Base.Y", 0);
    set_u(params, "DLSS.Render.Subrect.Dimensions.Width", f->w);
    set_u(params, "DLSS.Render.Subrect.Dimensions.Height", f->h);
    set_f(params, "Jitter.Offset.X", f->jitter[0]);
    set_f(params, "Jitter.Offset.Y", f->jitter[1]);
    set_f(params, "MV.Scale.X", 1.0f);
    set_f(params, "MV.Scale.Y", 1.0f);
    set_f(params, "DLSS.Pre.Exposure", 1.0f);
    set_f(params, "DLSS.Exposure.Scale", 1.0f);
    set_f(params, "Sharpness", 0.0f);
    set_f(params, "FrameTimeDeltaInMsec", f->ms);
    set_i(params, "Reset", f->reset);
    const Result r = ngx.run(cb, d, params, NULL);
    return good(r) ? 0 : (unsigned)r;
}
