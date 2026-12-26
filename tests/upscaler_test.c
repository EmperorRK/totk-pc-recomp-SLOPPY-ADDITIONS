// runtime/upscaler.c with pretended engines. The first argument is the engine the settings name when the game starts.
#include "upscaler.h"
#include "host.h"
#include "platform/platform.h"
#include "vk_dlaa.h"
#include "vk_ffx.h"
#include "vk_fsr3.h"
#include "vk_mblur.h"
#include "vk_rec.h"
#include "vk_taa.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void failed(int line, const char *c) { printf("line %d: %s\n", line, c); fflush(stdout); _Exit(1); }
#define CHECK(c) ((c) ? (void)0 : failed(__LINE__, #c))
static int near(float a, float b) { return fabsf(a - b) < 1e-4f; }

// ---- the settings and the PC
static char said[512];
void rt_log(const char *fmt, ...) { va_list v; va_start(v, fmt), vsnprintf(said, sizeof said, fmt, v), va_end(v); }
static const char *upscaler = "off", *mode = "quality", *preset, *mask;
static unsigned version = 7;
static int fixed, sharpness = 80, scaler_asked, mode_sets, objects_knob = 1;
unsigned cfg_version(void) { return version; }
const char *cfg_scene_upscaler(void) { return scaler_asked++, upscaler; }
const char *cfg_value(const char *n) { return CHECK(!strcmp(n, "TOTK_DLSS")), mode; }
const char *cfg_get(const char *n) { return !strcmp(n, "TOTK_DLSS_PRESET") ? preset : (CHECK(!strcmp(n, "TOTK_DLSS_CHAR_MASK")), mask); }
int cfg_bool(const char *n) { return CHECK(!strcmp(n, "TOTK_DLSS_FIXED_EXPOSURE")), fixed; }
int cfg_int(const char *n) { return CHECK(!strcmp(n, "TOTK_FSR_SHARPNESS")), sharpness; }
int rt_knob(const char *n, const char *d) { (void)d; return CHECK(!strcmp(n, "FG_OBJECTS")), objects_knob; }
static float lod = -0.585f, bias_set;
static int bias_sets, dlss_file = 1, amd_files = 1, blur;
int res_dlss_mode(const char *m) { return CHECK(!strcmp(m, mode)), mode_sets++, 1; }
float res_dlss_lod_bias(void) { return lod; }
void vk_sampler_dlss_bias(float b) { bias_set = b, bias_sets++; }
int res_dlss_dll(void) { return dlss_file; }
int res_ffx_dlls(void) { return amd_files; }
int vk_mblur_objects_wanted(void) { return blur; }
SceneUse scene_use;
static VkCtx ctx;
VkCtx *vk_ctx(void) { return &ctx; }
static uint64_t now_ns = 1000000000;
uint64_t plat_now_ns(void) { return now_ns; }

// ---- the engines
static int drained, drops, ngx_up = 1, ngx_was_asked, ffx_up = 1, ffx_was_tried, make_fails, run_fails, made, runs, ngx_exts, ffx_exts;
void rec_drain(void) { drained++; }
int ngx_start(void) { return ngx_was_asked = 1, ngx_up; }
int ngx_ready(void) { return ngx_was_asked && ngx_up; }
int ngx_asked(void) { return ngx_was_asked; }
void ngx_instance_exts(const char **e, uint32_t *n, uint32_t m) { (void)e, (void)n, (void)m; ngx_exts += 1; }
void ngx_device_exts(const VkExtensionProperties *h, uint32_t k, const char **e, uint32_t *n, uint32_t m) { (void)h, (void)k, (void)e, (void)n, (void)m; ngx_exts += 10; }
void vk_ffx_device_exts(const VkExtensionProperties *h, uint32_t k, const char **e, uint32_t *n, uint32_t m) { (void)h, (void)k, (void)e, (void)n, (void)m; ffx_exts++; }
void vk_ffx_init(void) { ffx_was_tried = 1; }
int vk_ffx_tried(void) { return ffx_was_tried; }
int vk_ffx_available(void) { return ffx_was_tried && ffx_up; }
static NgxDlssSetup setup;
static NgxDlssFrame dlss_frame;
#define FEATURE ((NgxDlss *)(uintptr_t)77)
#define CB ((VkCommandBuffer)(uintptr_t)1)
NgxDlss *ngx_dlss_make(VkCommandBuffer cb, const NgxDlssSetup *s, unsigned *error) {
    CHECK(cb == CB && drained);
    if (make_fails) return *error = 0xbad00005, NULL;
    return setup = *s, made++, FEATURE;
}
unsigned ngx_dlss_run(VkCommandBuffer cb, NgxDlss *d, const NgxDlssFrame *f) { return CHECK(cb == CB && d == FEATURE && drained), dlss_frame = *f, runs++, run_fails ? 0xbad00001 : 0; }
int ngx_dlss_mode(uint32_t w, uint32_t ow) { return w == ow ? 5 : 2; }
int ngx_dlss_preset(const NgxDlssSetup *s) { return s->preset ? s->preset : 11; }
static SceneSize size;
void scene_sizes_drop_dlss(void) { drops++, size.dlss = NULL; }
static VkTaaFrame taa_frame;
int vk_taa_run(VkCommandBuffer cb, const VkTaaFrame *f) { return CHECK(cb == CB && drained), taa_frame = *f, runs++, !run_fails; }
static VkFfxDispatch fsr4_frame;
int vk_ffx_dispatch(VkCommandBuffer cb, const VkFfxDispatch *d) { return CHECK(cb == CB && drained), fsr4_frame = *d, runs++, !run_fails; }
static Fsr3Frame fsr3_frame;
int fsr3_dispatch(VkCommandBuffer cb, const Fsr3Frame *f) { return CHECK(cb == CB && drained), fsr3_frame = *f, runs++, !run_fails; }

// ---- a frame
#define IMG(n) ((VkImage)(uintptr_t)(n))
#define VIEW(n) ((VkImageView)(uintptr_t)(n))
static VkExecTarget color = {.image = IMG(1), .format = VK_FORMAT_B10G11R11_UFLOAT_PACK32}, depth = {.image = IMG(2), .format = VK_FORMAT_D32_SFLOAT};
static VkFgScene camera = {.near_m = 0.1f, .far_m = 5000, .fov_y = 0.9f};
static UpscalerFrame frame = {.color = &color, .depth = &depth, .color_view = VIEW(11), .depth_view = VIEW(12), .size = &size, .shift = {0.25f, -0.375f}, .camera = &camera};
static VkExec ex = {.cb = CB, .fence = 99};
static int run(int reset) { return drained = 0, said[0] = 0, frame.reset = reset, upscaler_run(&ex, &frame); }

static void dlss(void) {
    CHECK(run(0) && made == 1 && drops == 0 && strstr(said, "from 1280x720 to 1920x1080, mode 2, model K, exposure from the picture"));
    CHECK(setup.w == 1280 && setup.h == 720 && setup.ow == 1920 && setup.oh == 1080 && !setup.preset && !setup.fixed_exposure);
    const NgxDlssFrame *d = &dlss_frame;
    CHECK(d->reset && near(d->ms, 16.67f));            // a new feature knows nothing; and no picture before this one
    CHECK(d->color.image == IMG(1) && d->color.view == VIEW(11) && d->color.format == color.format);
    CHECK(d->depth.image == IMG(2) && d->depth.view == VIEW(12) && d->depth.format == depth.format);
    CHECK(d->motion.image == IMG(3) && d->motion.view == VIEW(13) && d->motion.format == VK_FORMAT_R16G16_SFLOAT);
    CHECK(d->out.image == IMG(4) && d->out.view == VIEW(14) && d->out.format == VK_FORMAT_R16G16B16A16_SFLOAT && !d->bias.image);
    CHECK(d->w == 1280 && d->h == 720 && d->ow == 1920 && d->oh == 1080 && d->jitter[0] == 0.25f && d->jitter[1] == -0.375f);
    size.biased = 1, now_ns += 20000000;
    CHECK(run(0) && made == 1 && !d->reset && near(d->ms, 20) && d->bias.image == IMG(5) && d->bias.view == VIEW(15) && d->bias.format == VK_FORMAT_R8_UNORM && !said[0]);
    now_ns += 100000000, CHECK(run(1) && d->reset && near(d->ms, 16.67f));   // after a pause
    CHECK(run(0) && near(d->ms, 16.67f));              // two in no time at all
    version++, CHECK(run(0) && !d->reset && drops == 0);   // some other setting
    preset = "C", version++, CHECK(run(0) && d->reset && drops == 1 && made == 2 && setup.preset == 3);
    CHECK(run(0) && !d->reset && drops == 1);
    preset = "m", version++, CHECK(run(0) && setup.preset == 13);
    fixed = 1, version++, CHECK(run(0) && setup.fixed_exposure && setup.preset == 13 && drops == 3 && strstr(said, "model M, exposure fixed"));
    const char *none[] = {"n", "auto", "", "1", NULL};
    for (int i = 0; i < 5; i++) preset = none[i], version++, CHECK(run(0) && !setup.preset && drops == 4);
    run_fails = 1, CHECK(!run(0) && strstr(said, "DLSS failed (bad00001)"));
    size.dlss = NULL, make_fails = 1, CHECK(!run(0) && strstr(said, "could not be set up (bad00005)") && runs == 15);
}

static void taa(void) {
    const VkTaaFrame *t = &taa_frame;
    CHECK(run(1) && t->reset && run(0) && !t->reset && t->color == VIEW(11) && t->depth == VIEW(12) && t->motion == VIEW(13) && t->out == VIEW(14));
    CHECK(t->w == 1280 && t->h == 720 && t->ow == 1920 && t->oh == 1080 && t->jx == 0.25f && t->jy == -0.375f);
    run_fails = 1, CHECK(!run(0) && strstr(said, "TAA failed"));
}

static void own_images(void) {                         // AMD's engines take whole images
    const VkExecTarget c = color, z = depth;
    const int before = runs;
    color.level = 1, CHECK(!run(0)), color = c, color.base_layer = 1, CHECK(!run(0)), color = c;
    depth.level = 1, CHECK(!run(0)), depth = z, depth.base_layer = 1, CHECK(!run(0)), depth = z;
    depth.format = VK_FORMAT_D16_UNORM, CHECK(!run(0)), depth = z;
    CHECK(runs == before);
}

static void fsr3(void) {
    const Fsr3Frame *d = &fsr3_frame;
    CHECK(run(1) && d->reset && near(d->dt_ms, 16.67f)), now_ns += 8000000, CHECK(run(0) && !d->reset && near(d->dt_ms, 8));
    CHECK(d->color == IMG(1) && d->color_format == color.format && d->depth == IMG(2) && d->mv == IMG(3) && d->out == IMG(4));
    CHECK(d->w == 1280 && d->h == 720 && d->ow == 1920 && d->oh == 1080 && d->jx == 0.25f && d->jy == -0.375f && d->fence == 99);
    CHECK(d->near_m == 0.1f && d->far_m == 5000 && d->fov_y == 0.9f && near(d->sharpness, 0.8f));
    camera.infinite = 1, CHECK(run(0) && d->far_m == 1e5f), camera.infinite = 0, camera.far_m = 0, CHECK(run(0) && d->far_m == 1e5f);
    sharpness = -3, CHECK(run(0) && d->sharpness == 0), sharpness = 300, CHECK(run(0) && d->sharpness == 1);
    own_images();
    run_fails = 1, CHECK(!run(0) && strstr(said, "FSR 3.1 failed"));
}

static void fsr4(void) {
    const VkFfxDispatch *d = &fsr4_frame;
    CHECK(run(1) && d->reset && run(0) && !d->reset);
    CHECK(d->color.image == IMG(1) && d->color.format == color.format && d->color.width == 1280 && d->color.height == 720);
    CHECK(d->depth.image == IMG(2) && d->depth.format == depth.format && d->depth.width == 1280 && d->depth.height == 720);
    CHECK(d->mv.image == IMG(3) && d->mv.format == VK_FORMAT_R16G16_SFLOAT && d->mv.width == 1280 && d->mv.height == 720);
    CHECK(d->out.image == IMG(4) && d->out.format == VK_FORMAT_R16G16B16A16_SFLOAT && d->out.width == 1920 && d->out.height == 1080);
    CHECK(d->jx == 0.25f && d->jy == -0.375f && d->cam_near == 0.1f && d->cam_far == 5000 && d->fov_y == 0.9f && near(d->sharpness, 0.8f) && d->fence == 99);
    own_images();
    run_fails = 1, CHECK(!run(0) && strstr(said, "FSR 4 failed"));
}

static void missing(int e) {
    const int dlss_on = e == UPSCALER_DLSS, amd_on = e == UPSCALER_FSR4;
    CHECK(!vk_upscaler_missing(UPSCALER_FSR3) && !vk_upscaler_missing(UPSCALER_TAA) && !vk_upscaler_missing(UPSCALER_OFF));
    // The maker counts until the driver was asked
    ctx.props.vendorID = 0x10de, CHECK(vk_upscaler_missing(UPSCALER_DLSS) == 0);
    ctx.props.vendorID = 0x1002, CHECK(vk_upscaler_missing(UPSCALER_DLSS) == (dlss_on ? 0 : UPSCALER_MISSING_GPU));
    dlss_file = 0, CHECK(vk_upscaler_missing(UPSCALER_DLSS) == UPSCALER_MISSING_DLL), dlss_file = 1;
#ifdef _WIN32
    CHECK(vk_upscaler_missing(UPSCALER_FSR4) == 0);
    ctx.props.vendorID = 0x10de, CHECK(vk_upscaler_missing(UPSCALER_FSR4) == (amd_on ? 0 : UPSCALER_MISSING_GPU));
    amd_files = 0, CHECK(vk_upscaler_missing(UPSCALER_FSR4) == UPSCALER_MISSING_DLL), amd_files = 1;
#else
    CHECK(vk_upscaler_missing(UPSCALER_FSR4) == UPSCALER_MISSING_OS);
#endif
    if (dlss_on) ngx_up = 0, ctx.props.vendorID = 0x10de, CHECK(vk_upscaler_missing(UPSCALER_DLSS) == UPSCALER_MISSING_GPU && !upscaler_can_run() && !vk_dlaa_available()), ngx_up = 1;
    if (amd_on) ffx_up = 0, ctx.props.vendorID = 0x1002, CHECK(vk_upscaler_missing(UPSCALER_FSR4) == UPSCALER_MISSING_GPU && !upscaler_can_run()), ffx_up = 1;
}

static void settings(int e) {
    CHECK(vk_upscaler_on() == (e != UPSCALER_OFF));
    int asked = scaler_asked;
    vk_upscaler_on(), CHECK(scaler_asked == asked);     // nothing changed
    const char *was = upscaler;
    upscaler = "taa", CHECK(vk_upscaler_engine() == e && vk_upscaler_on() == (e != UPSCALER_OFF));
    version++, CHECK(vk_upscaler_engine() == e && vk_upscaler_on() == (e == UPSCALER_TAA));   // another one runs only after a restart
    upscaler = was, version++, CHECK(vk_upscaler_on() == (e != UPSCALER_OFF));

    upscaler_follow_settings(1), CHECK(mode_sets == 1 && bias_sets == 1 && near(bias_set, lod - (e == UPSCALER_TAA ? 0.5f : 1)));
    upscaler_follow_settings(1), CHECK(mode_sets == 1 && bias_sets == 1);
    mode = "balanced", upscaler_follow_settings(1), CHECK(mode_sets == 1);   // not told of a change yet
    version++, upscaler_follow_settings(1), CHECK(mode_sets == 2);
    version++, upscaler_follow_settings(1), CHECK(mode_sets == 2);
    lod = -1, upscaler_follow_settings(1), CHECK(bias_sets == 2);            // the scene's size changed
    upscaler_follow_settings(0), CHECK(bias_sets == 3 && bias_set == 0);

    const struct { const char *set; float want; } masks[] = {{NULL, 0.65f}, {"", 0.65f}, {"0", 0}, {"-5", 0}, {"40", 0.4f}, {"100", 1}, {"250", 1}};
    for (int i = 0; i < 7; i++) mask = masks[i].set, CHECK(near(upscaler_bias(), e == UPSCALER_DLSS ? masks[i].want : 0));
}

int main(int argc, char **argv) {
    static const char *const names[] = {"off", "dlss", "fsr3", "fsr4", "taa"}, *const shown[] = {"none", "DLSS", "FSR 3.1", "FSR 4", "TAA"};
    int e = 0;
    upscaler = argc > 1 ? argv[1] : "off";
    while (e < 5 && strcmp(names[e], upscaler)) e++;
    if (e == 5) e = UPSCALER_OFF;                      // a word no engine has
#ifndef _WIN32
    if (e == UPSCALER_FSR4) CHECK(vk_upscaler_engine() == UPSCALER_OFF && strstr(said, "Windows only")), exit(0);
#endif
    CHECK(vk_upscaler_engine() == e && !strcmp(upscaler_name(e), shown[e]) && vk_dlaa_wanted() == (e == UPSCALER_DLSS));
    if (argc > 2) {                                    // TOTK_FG_OBJECTS=0
        objects_knob = 0, scene_use.generated = 1;
        CHECK(!vk_fg_objects_on() && !vk_objmv_wanted());
        return 0;
    }
    CHECK(!vk_objmv_wanted());
    vk_dlaa_instance_exts(NULL, NULL, 0), vk_dlaa_device_exts(NULL, 0, NULL, NULL, 0);
    CHECK(ngx_exts == (e == UPSCALER_DLSS ? 11 : 0) && ffx_exts == 1);
    vk_dlaa_init();
    CHECK(ngx_was_asked == (e == UPSCALER_DLSS) && ffx_was_tried == (e == UPSCALER_FSR4) && upscaler_can_run() == (e != UPSCALER_OFF));
    CHECK(vk_dlaa_available() == (e == UPSCALER_DLSS));
    CHECK(vk_objmv_wanted() == (e != UPSCALER_OFF) && !vk_fg_objects_on());
    scene_use.generated = 1, CHECK(vk_objmv_wanted() && vk_fg_objects_on()), scene_use.generated = 0;
    blur = 1, CHECK(vk_objmv_wanted()), blur = 0;
    missing(e), settings(e);

    size = (SceneSize){.w = 1280, .h = 720, .out_w = 1920, .out_h = 1080, .motion = {IMG(3), NULL, VIEW(13), 1280, 720, VK_FORMAT_R16G16_SFLOAT},
                       .out = {IMG(4), NULL, VIEW(14), 1920, 1080, VK_FORMAT_R16G16B16A16_SFLOAT}, .bias = {IMG(5), NULL, VIEW(15), 1280, 720, VK_FORMAT_R8_UNORM}};
    void (*const engines[])(void) = {NULL, dlss, fsr3, fsr4, taa};
    if (engines[e]) engines[e]();
    return 0;
}
