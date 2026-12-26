// runtime/ngx.c with a pretended driver library, whose parameter object is laid out as this system's compiler does it.
// Runs: none (a driver that works), or the name of what is wrong with it.
// Compile with a runtime file's flags: clang <flags> tests/ngx_test.c runtime/ngx.c -o t
#include "ngx.h"
#include "host.h"
#include "platform/platform.h"
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static void failed(int line, const char *c) { printf("line %d: %s\n", line, c); fflush(stdout); _Exit(1); }
#define CHECK(c) do { if (!(c)) failed(__LINE__, #c); } while (0)
static const char *wrong = "";
static int is(const char *w) { return !strcmp(wrong, w); }
static char said[4096];
void rt_log(const char *fmt, ...) { va_list a; va_start(a, fmt); const size_t n = strlen(said); vsnprintf(said + n, sizeof said - n, fmt, a); va_end(a); }
static VkCtx ctx;
VkCtx *vk_ctx(void) { return &ctx; }

// ---- the parameter object
typedef struct { const void *const *methods; struct { char name[64], type; union { int i; unsigned u; float f; double d; void *p; uint64_t l; } v; } at[64]; int n; } Object;
static int put(Object *o, const char *name, char type) {
    int i = 0;
    while (i < o->n && strcmp(o->at[i].name, name)) i++;
    if (i == o->n) o->n++, snprintf(o->at[i].name, 64, "%s", name);
    o->at[i].type = type;
    return i;
}
static int find(const Object *o, const char *name, char type) { for (int i = 0; i < o->n; i++) if (!strcmp(o->at[i].name, name) && o->at[i].type == type) return i; return -1; }
#define PAIR(N, T, C, F) static void s_##N(Object *o, const char *n, T v) { o->at[put(o, n, C)].v.F = v; } \
    static int g_##N(const Object *o, const char *n, T *v) { const int i = find(o, n, C); if (i < 0) return (int)0xBAD00005u; *v = o->at[i].v.F; return 1; }
PAIR(u64, uint64_t, 'l', l) PAIR(f, float, 'f', f) PAIR(d, double, 'd', d) PAIR(u, unsigned, 'u', u) PAIR(i, int, 'i', i) PAIR(p, void *, 'p', p)
static int never(void) { CHECK(is("order")); return (int)0xBAD00005u; }   // a Direct3D method
#ifdef _WIN32
static const void *const table[17] = {s_p, never, never, s_i, s_u, s_d, s_f, s_u64, g_p, never, never, g_i, g_u, g_d, g_f, g_u64, never};
#else
static const void *const table[17] = {s_u64, s_f, s_d, s_u, s_i, never, never, s_p, g_u64, g_f, g_d, g_u, g_i, never, never, g_p, never};
#endif
static const void *turned[17];               // the other compiler's order
static Object objects[8];
static int live, made_objects;

// ---- the library
static int inits, makes, runs, frees, failing;
static Object seen;                          // the parameters of the last call
static int init(unsigned long long app, const wchar_t *folder, VkInstance i, VkPhysicalDevice p, VkDevice d, PFN_vkGetInstanceProcAddr gi, PFN_vkGetDeviceProcAddr gd, int v, const void *more) {
    CHECK(app && !wcscmp(folder, L"C:/game") && i == ctx.instance && p == ctx.phys && d == ctx.device && gi && gd && v == 0x15 && !more);
    return inits++, is("init") ? (int)0xBAD00002u : 1;
}
static int extensions(unsigned *ni, const char ***i, unsigned *nd, const char ***d) {
    static const char *in[] = {"VK_A", "VK_B"}, *de[] = {"VK_C", "VK_D", "VK_E"};
    if (is("extensions")) return (int)0xBAD00001u;
    return *ni = 2, *i = in, *nd = 3, *d = de, 1;
}
static int params_make(Object **o) {
    if (is("params")) return (int)0xBAD00001u;
    *o = &objects[made_objects++ % 8], memset(*o, 0, sizeof **o), (*o)->methods = is("order") ? turned : table, live++;
    return 1;
}
static int params_free(Object *o) { CHECK(o >= objects && o < objects + 8); return live--, 1; }
static int capabilities(Object **o) {
    static Object can = {.methods = table};
    if (is("capabilities")) return (int)0xBAD00001u;
    s_i(&can, "SuperSampling.Available", !is("dlss")), s_i(&can, "SuperSampling.NeedsUpdatedDriver", is("driver"));
    return *o = &can, 1;
}
static int make(VkCommandBuffer cb, int feature, Object *o, NgxDlss **out) {
    CHECK(cb == (VkCommandBuffer)7 && feature == 1);
    seen = *o, makes++;
    if (failing) return (int)0xBAD0000Au;
    return *out = (NgxDlss *)(uintptr_t)(100 + makes), 1;
}
typedef struct { union { struct { VkImageView view; VkImage image; VkImageSubresourceRange range; VkFormat format; unsigned w, h; } image; } of; int is_buffer; bool written; } Resource;
static struct { char name[64]; Resource r; } given[8];
static int n_given;
static int run(VkCommandBuffer cb, const NgxDlss *d, const Object *o, void *progress) {
    CHECK(cb == (VkCommandBuffer)8 && d == (NgxDlss *)101 && !progress);
    seen = *o, runs++, n_given = 0;
    for (int i = 0; i < o->n; i++) if (o->at[i].type == 'p' && o->at[i].v.p) snprintf(given[n_given].name, 64, "%s", o->at[i].name), given[n_given++].r = *(Resource *)o->at[i].v.p;
    return failing ? (int)0xBAD0000Bu : 1;
}
static int release(NgxDlss *d) { CHECK(d == (NgxDlss *)101); return frees++, 1; }

int plat_ngx_core_path(char *out, size_t cap) { return is("path") ? 0 : snprintf(out, cap, "core"); }
void *plat_lib_open(const char *path) { CHECK(!strcmp(path, "core")); return is("open") ? NULL : (void *)1; }
void plat_lib_error(char *out, size_t cap) { snprintf(out, cap, "not found"); }
int plat_exe_dir_wide(wchar_t *out, size_t cap) { if (is("folder")) return 0; wcsncpy(out, L"C:/game", cap); return 1; }
void *plat_lib_sym(void *lib, const char *name) {
    CHECK(lib == (void *)1);
    if (!strcmp(wrong, name)) return NULL;
    const struct { const char *n; void *f; } all[] = {{"Init_Ext2", init}, {"RequiredExtensions", extensions}, {"GetCapabilityParameters", capabilities}, {"AllocateParameters", params_make},
        {"DestroyParameters", params_free}, {"CreateFeature", make}, {"EvaluateFeature", run}, {"ReleaseFeature", release}};
    for (size_t i = 0; i < 8; i++) if (!strcmp(name + strlen("NVSDK_NGX_VULKAN_"), all[i].n)) return all[i].f;
    return NULL;
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance i, const char *n) { return NULL; }
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice d, const char *n) { return NULL; }

static unsigned U(const char *n) { const int i = find(&seen, n, 'u'); if (i < 0) printf("%s: ", n); CHECK(i >= 0); return seen.at[i].v.u; }
static int I(const char *n) { const int i = find(&seen, n, 'i'); if (i < 0) printf("%s: ", n); CHECK(i >= 0); return seen.at[i].v.i; }
static float F(const char *n) { const int i = find(&seen, n, 'f'); if (i < 0) printf("%s: ", n); CHECK(i >= 0); return seen.at[i].v.f; }
static void image(const char *name, unsigned img, unsigned view, VkFormat f, unsigned w, unsigned h, VkImageAspectFlags a, bool written) {
    int i = 0;
    while (i < n_given && strcmp(given[i].name, name)) i++;
    CHECK(i < n_given);
    const Resource *r = &given[i].r;
    CHECK(r->of.image.image == (VkImage)(uintptr_t)img && r->of.image.view == (VkImageView)(uintptr_t)view && r->of.image.format == f && r->of.image.w == w && r->of.image.h == h);
    CHECK(r->of.image.range.aspectMask == a && r->of.image.range.levelCount == 1 && r->of.image.range.layerCount == 1 && !r->is_buffer && r->written == written);
}
#define IMG(i, v, f) {(VkImage)(uintptr_t)(i), (VkImageView)(uintptr_t)(v), f}

int main(int argc, char **argv) {
    if (argc > 1) wrong = argv[1];
#ifdef _WIN32
    const void *const other[17] = {s_u64, s_f, s_d, s_u, s_i, never, never, s_p, g_u64, g_f, g_d, g_u, g_i, never, never, g_p, never};
#else
    const void *const other[17] = {s_p, never, never, s_i, s_u, s_d, s_f, s_u64, g_p, never, never, g_i, g_u, g_d, g_f, g_u64, never};
#endif
    memcpy(turned, other, sizeof turned);
    ctx.instance = (VkInstance)1, ctx.phys = (VkPhysicalDevice)2, ctx.device = (VkDevice)3;
    CHECK(!ngx_asked() && !ngx_ready());
    const char *ext[5] = {"VK_B"};
    uint32_t n = 1;
    const int undestroyed = is("NVSDK_NGX_VULKAN_DestroyParameters");   // an older core
    const int loads = !is("path") && !is("open") && (!strstr(wrong, "NVSDK") || undestroyed), lists = loads && !is("extensions");
    ngx_instance_exts(ext, &n, 5);
    CHECK(ngx_asked() && n == (lists ? 2u : 1u) && (!lists || !strcmp(ext[1], "VK_A")));
    const VkExtensionProperties have[] = {{"VK_X"}, {"VK_C"}, {"VK_E"}};
    ngx_device_exts(have, 3, ext, &n, 3);          // room for one of the two it has
    CHECK(n == (lists ? 3u : 1u) && (!lists || !strcmp(ext[2], "VK_C")) && !!strstr(said, "VK_D") == lists);
    const int works = loads && (!*wrong || is("driver") || is("extensions") || undestroyed);
    CHECK(ngx_start() == works && ngx_ready() == works && live == undestroyed);
    if (!works) {
        CHECK(strstr(said, "no DLSS") || strstr(said, "NOT available") || is("params"));
        puts("ngx: without a driver that works there is no DLSS");
        return 0;
    }
    CHECK(!!strstr(said, "update") == is("driver") && inits == 1);

    // the modes by their shares: 1440p from 1707, 1485, 1280 and 853
    CHECK(ngx_dlss_mode(2560, 2560) == 5 && ngx_dlss_mode(1707, 2560) == 2 && ngx_dlss_mode(1485, 2560) == 1 && ngx_dlss_mode(1280, 2560) == 0 && ngx_dlss_mode(853, 2560) == 3);
    CHECK(ngx_dlss_mode(3840, 2560) == 5);
    const uint32_t widths[] = {2560, 1707, 1485, 1280, 853};
    const int models[] = {11, 11, 11, 13, 12};
    for (int i = 0; i < 5; i++) {
        CHECK(ngx_dlss_preset(&(NgxDlssSetup){.w = widths[i], .ow = 2560}) == models[i]);
        CHECK(ngx_dlss_preset(&(NgxDlssSetup){.w = widths[i], .ow = 2560, .preset = 5}) == 5);
    }
    unsigned error = 1;
    NgxDlss *d = ngx_dlss_make((VkCommandBuffer)7, &(NgxDlssSetup){1280, 720, 2560, 1440, 0, 0}, &error);
    CHECK(d == (NgxDlss *)101 && !error && U("Width") == 1280 && U("Height") == 720 && U("OutWidth") == 2560 && U("OutHeight") == 1440 && I("PerfQualityValue") == 0);
    CHECK(I("DLSS.Feature.Create.Flags") == 67 && I("DLSS.Enable.Output.Subrects") == 0 && U("CreationNodeMask") == 1 && U("VisibilityNodeMask") == 1);
    CHECK(U("DLSS.Hint.Render.Preset.DLAA") == 11 && U("DLSS.Hint.Render.Preset.UltraQuality") == 11 && U("DLSS.Hint.Render.Preset.Quality") == 11);
    CHECK(U("DLSS.Hint.Render.Preset.Balanced") == 11 && U("DLSS.Hint.Render.Preset.Performance") == 13 && U("DLSS.Hint.Render.Preset.UltraPerformance") == 12);
    failing = 1;
    CHECK(!ngx_dlss_make((VkCommandBuffer)7, &(NgxDlssSetup){1280, 720, 2560, 1440, 11, 1}, &error) && error == 0xBAD0000Au);
    CHECK(I("DLSS.Feature.Create.Flags") == 3 && U("DLSS.Hint.Render.Preset.Performance") == 11 && U("DLSS.Hint.Render.Preset.UltraPerformance") == 11);
    failing = 0;

    NgxDlssFrame f = {IMG(1, 11, VK_FORMAT_B10G11R11_UFLOAT_PACK32), IMG(2, 12, VK_FORMAT_D32_SFLOAT), IMG(3, 13, VK_FORMAT_R16G16_SFLOAT), IMG(4, 14, VK_FORMAT_R16G16B16A16_SFLOAT),
                      IMG(5, 15, VK_FORMAT_R8_UNORM), 1280, 720, 2560, 1440, {0.25f, -0.5f}, 12.5f, 1};
    CHECK(!ngx_dlss_run((VkCommandBuffer)8, d, &f) && n_given == 5);
    image("Color", 1, 11, VK_FORMAT_B10G11R11_UFLOAT_PACK32, 1280, 720, VK_IMAGE_ASPECT_COLOR_BIT, false);
    image("Depth", 2, 12, VK_FORMAT_D32_SFLOAT, 1280, 720, VK_IMAGE_ASPECT_DEPTH_BIT, false);
    image("MotionVectors", 3, 13, VK_FORMAT_R16G16_SFLOAT, 1280, 720, VK_IMAGE_ASPECT_COLOR_BIT, false);
    image("Output", 4, 14, VK_FORMAT_R16G16B16A16_SFLOAT, 2560, 1440, VK_IMAGE_ASPECT_COLOR_BIT, true);
    image("DLSS.Input.Bias.Current.Color.Mask", 5, 15, VK_FORMAT_R8_UNORM, 1280, 720, VK_IMAGE_ASPECT_COLOR_BIT, false);
    CHECK(F("Jitter.Offset.X") == 0.25f && F("Jitter.Offset.Y") == -0.5f && F("FrameTimeDeltaInMsec") == 12.5f && I("Reset") == 1 && F("MV.Scale.X") == 1 && F("MV.Scale.Y") == 1);
    CHECK(U("DLSS.Render.Subrect.Dimensions.Width") == 1280 && U("DLSS.Render.Subrect.Dimensions.Height") == 720 && F("Sharpness") == 0 && F("DLSS.Pre.Exposure") == 1 && F("DLSS.Exposure.Scale") == 1);
    CHECK(U("DLSS.Input.Bias.Current.Color.Subrect.Base.X") == 0 && U("DLSS.Input.Bias.Current.Color.Subrect.Base.Y") == 0);
    f.bias.image = 0, f.reset = 0;
    CHECK(!ngx_dlss_run((VkCommandBuffer)8, d, &f) && n_given == 4 && I("Reset") == 0);   // the last frame's mask is gone
    failing = 1;
    CHECK(ngx_dlss_run((VkCommandBuffer)8, d, &f) == 0xBAD0000Bu);
    ngx_dlss_free(d), ngx_dlss_free(NULL);
    CHECK(frees == 1 && live == 1 + undestroyed);              // one parameter object for good
    puts("ngx: loading, extensions, modes, models, feature and frame passed");
    return 0;
}
