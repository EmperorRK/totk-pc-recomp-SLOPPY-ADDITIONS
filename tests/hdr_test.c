// Test of HDR output (runtime/vk_hdr*.c) on a pretended GPU: the settings and the display's format, the game's shaders that
// are changed (small modules written here stand for them), which picture is shown, the passes of the present with their
// barriers (fake_vulkan.h), and the way back to sRGB against the plain formula.
//   hdr_test [random <seed>] [trace]
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "gfx.h"
#include "hdr_encode_spv.h"
#include "hdr_fullscreen_spv.h"
#include "hdr_tonemap_spv.h"
#include "hdr_ui_spv.h"
#include "host.h"
#include "platform/platform.h"
#include "vk.h"
#include "vk_color_grade.h"
#include "vk_exec.h"
#ifdef HDR_SRC   // another file in place of runtime/vk_hdr*.c
#include HDR_SRC
#endif

#define CHECK(c, ...) ((c) ? (void)0 : wrong(__LINE__, __VA_ARGS__))
static uint32_t seed = 1;
static uint32_t rnd(uint32_t n) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % n; }
static char said[1 << 14];
static size_t said_n;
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
    va_end(a);
    said[said_n++] = '\n', said[said_n] = 0;
}
static void quiet(void) { said_n = 0, said[0] = 0; }

static VkCtx ctx;
VkCtx *vk_ctx(void) { return &ctx; }
static int hdr_on = 1, sdr10_wanted, sdr10_active, locks;
static unsigned version = 1, set_version = 1;
static double peak = 1000, game = 200, ui = 100, hue = 70;
int cfg_bool(const char *n) { CHECK(!strcmp(n, "TOTK_HDR"), "asked for %s", n); return hdr_on; }
unsigned cfg_version(void) { return version; }
unsigned cfg_set_version(void) { return set_version; }
double cfg_double(const char *n) {
    if (!strcmp(n, "TOTK_HDR_PEAK_NITS")) return peak;
    if (!strcmp(n, "TOTK_HDR_GAME_NITS")) return game;
    if (!strcmp(n, "TOTK_HDR_UI_NITS")) return ui;
    CHECK(!strcmp(n, "TOTK_HDR_HUE"), "asked for %s", n);
    return hue;
}
void plat_mutex_lock(PlatMutex *m) { (void)m, CHECK(!locks++, "a lock inside a lock"); }
void plat_mutex_unlock(PlatMutex *m) { (void)m, locks--; }
int vk_color_sdr10_wanted(void) { return sdr10_wanted; }
int vk_color_sdr10_active(void) { return sdr10_active; }
enum { TEXTURES = 8 };
static VkTexImage tex[TEXTURES];   // by handle, from 1 on
static int alias_of = -1;          // the texture the colour grade shows another picture for
const VkTexImage *vk_texture_by_id(int id, view_t *view, int *has_view) { CHECK(!view && !has_view && id < TEXTURES, "texture %d", id); return id ? &tex[id] : NULL; }
int vk_color_alias_sample(const VkTexImage *t, VkImageView *v, VkImage *img, VkFormat *f) {
    CHECK(!v, "a view");
    if (alias_of < 0 || t != &tex[alias_of]) return 0;
    *img = (VkImage)(uintptr_t)0x777, *f = VK_FORMAT_R16G16B16A16_SFLOAT;
    return 1;
}
#include "fake_vulkan.h"
static void fake_dispatched(uint32_t x, uint32_t y, uint32_t z) { (void)x, (void)y, (void)z; }

// ---- settings and the display
static void settings(void) {
    float s[4];
    vk_hdr_support(s);
    CHECK(s[0] == 2 && s[1] == 5 && s[2] == 0.7f && !s[3], "support %g %g %g", s[0], s[1], s[2]);
    peak = 100, game = 400;
    vk_hdr_support(s);
    CHECK(s[0] == 2, "a value changed without cfg_version");
    version++;
    vk_hdr_support(s);
    CHECK(s[0] == 4 && s[1] == 1, "a peak below the game's white: %g %g", s[0], s[1]);
    peak = 0, game = 5, ui = 10, hue = 300, version++;
    vk_hdr_support(s);
    CHECK(s[0] == 1 && s[1] == 1 && s[2] == 1, "limits: %g %g %g", s[0], s[1], s[2]);
    hue = -5, version++;
    vk_hdr_support(s);
    CHECK(s[2] == 0, "hue below 0");
    hue = 50, vk_hdr_support(s);
    CHECK(s[2] == 0, "read again though nothing changed");
    peak = 1000, game = 200, ui = 100, hue = 70, version++;
}
static void formats(void) {
    enum { PQ = VK_COLOR_SPACE_HDR10_ST2084_EXT, HI = VK_FORMAT_A2R10G10B10_UNORM_PACK32, LO = VK_FORMAT_A2B10G10R10_UNORM_PACK32 };
    const VkSurfaceFormatKHR f[] = {{VK_FORMAT_B8G8R8A8_UNORM, 0}, {LO, 0}, {HI, PQ}, {LO, PQ}, {VK_FORMAT_R16G16B16A16_SFLOAT, PQ}};
    VkSurfaceFormatKHR o = {0, 0};
    quiet();
    CHECK(!vk_hdr_surface_format(f, 2, &o) && !o.format && strstr(said, " 44/0 64/0\n") && strstr(said, "offers no HDR10 format"), "SDR display");
    CHECK(vk_hdr_surface_format(f, 3, &o) && o.format == HI && o.colorSpace == PQ, "only the other order");
    CHECK(vk_hdr_surface_format(f, 5, &o) && o.format == LO && o.colorSpace == PQ, "both orders");
    CHECK(vk_hdr_surface_format((VkSurfaceFormatKHR[]){{LO, PQ}, {HI, PQ}}, 2, &o) && o.format == LO, "both, the better one first");
    CHECK(!vk_hdr_surface_format(f, 0, &o), "no formats");
    vk_hdr_set_active(1);
    CHECK(vk_hdr_active() == 1, "active");
    vk_hdr_set_active(0);
    CHECK(vk_hdr_active() == 0, "not active");
}

static int told;
static VkHdrMetadataEXT tells;
static VKAPI_ATTR void VKAPI_CALL tell(VkDevice d, uint32_t n, const VkSwapchainKHR *sc, const VkHdrMetadataEXT *m) { CHECK(d == ctx.device && n == 1 && *sc == (VkSwapchainKHR)(uintptr_t)5, "metadata"); told++, tells = *m; }
static void metadata(void) {
    const VkSwapchainKHR sc = (VkSwapchainKHR)(uintptr_t)5;
    fake_command = (PFN_vkVoidFunction)(uintptr_t)tell;
    vk_hdr_metadata(sc, 1);
    CHECK(!told, "without the extension");
    ctx.has_hdr_metadata = 1;
    vk_hdr_metadata(sc, 0), vk_hdr_metadata(sc, 0);
    CHECK(told == 1 && tells.maxLuminance == 1000 && tells.maxContentLightLevel == 1000 && tells.maxFrameAverageLightLevel == 200 && tells.minLuminance == 0, "what the display is told");
    CHECK(tells.sType == VK_STRUCTURE_TYPE_HDR_METADATA_EXT && tells.displayPrimaryRed.x == 0.708f && tells.displayPrimaryRed.y == 0.292f && tells.displayPrimaryGreen.x == 0.170f && tells.displayPrimaryGreen.y == 0.797f && tells.displayPrimaryBlue.x == 0.131f && tells.displayPrimaryBlue.y == 0.046f && tells.whitePoint.x == 0.3127f && tells.whitePoint.y == 0.3290f, "Rec. 2020");
    vk_hdr_metadata(sc, 1);
    CHECK(told == 2, "a new swapchain");
    set_version++, vk_hdr_metadata(sc, 0), vk_hdr_metadata(sc, 0);
    CHECK(told == 3, "changed settings");
    fake_command = NULL;
}

// ---- the game's shaders. A module is written instruction by instruction.
static uint32_t *mod;
static uint64_t mod_n;
static void ins(uint32_t op, int n, const uint32_t *a) {
    mod = realloc(mod, (mod_n + (uint64_t)n + 1) * 4);
    mod[mod_n++] = (uint32_t)(n + 1) << 16 | op;
    memcpy(mod + mod_n, a, (size_t)n * 4), mod_n += (uint64_t)n;
}
#define INS(op, ...) ins(op, sizeof((uint32_t[]){__VA_ARGS__}) / 4, (uint32_t[]){__VA_ARGS__})
static void text(uint32_t op, uint32_t id, const char *s) {
    uint32_t a[16] = {id};
    strcpy((char *)(a + 1), s);
    ins(op, 2 + (int)strlen(s) / 4, a);
}
static void begin(uint32_t ids) { mod = NULL, mod_n = 5, mod = calloc(5, 4), mod[0] = 0x07230203, mod[3] = ids; }
static uint32_t bits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static const char *const names[5] = {"support_buffer", "fp_t_tcb_8", "fp_t_tcb_A", "fp_c1", "fp_c3"};
// The tonemap; `without`: 0 to 4 a name, 5 to 8 a constant, 9 a binding, 10 a set, 11 the float type is a double's.
static void tonemap(int without, uint32_t base) {
    static const float has[4] = {0.298900008f, -1.44269502f, 0.666666687f, 10000.0f};
    begin(100);
    text(11, 1, "GLSL.std.450");
    text(5, 4, "main");
    for (uint32_t k = 0; k < 5; k++) text(5, 10 + k, without == (int)k ? "other" : names[k]);
    for (uint32_t k = 0; k < 5; k++) {
        if (without != 9 || k != 3) INS(71, 10 + k, 33, base + 7 * k);
        if (without != 10 || k != 2) INS(71, 10 + k, 34, k == 1 ? 1 : 0);
        INS(71, 10 + k, 24);
    }
    INS(22, 6, without == 11 ? 64 : 32);
    for (int k = 0; k < 4; k++) if (without != 5 + k) INS(43, 6, 20 + (uint32_t)k, bits(has[k]));
    INS(43, 7, 30, bits(has[0]));
}
static int binding_of(const uint32_t *w, uint64_t n, uint32_t id, uint32_t what) {
    for (uint64_t i = 5; i < n; i += w[i] >> 16) if (w[i] == (4u << 16 | 71) && w[i + 1] == id && w[i + 2] == what) return (int)w[i + 3];
    return -1;
}
static void swaps(void) {
    for (int without = -1; without < 12; without++) {
        tonemap(without, 40);
        uint32_t *was = mod, *copy = malloc(mod_n * 4);
        const uint64_t n = mod_n;
        memcpy(copy, mod, n * 4), quiet();
        uint32_t *w = mod;
        uint64_t words = n;
        vk_hdr_shader_swap(&w, &words);
        if (without >= 0) { CHECK(w == was && words == n && !memcmp(w, copy, n * 4) && !said_n, "changed a shader without %d", without); free(w), free(copy); continue; }
        CHECK(words == sizeof hdr_tonemap_spv / 4 && strstr(said, "tonemap shader runs as"), "the tonemap was not replaced");
        for (uint64_t i = 5; i < words; i += w[i] >> 16) {
            CHECK((hdr_tonemap_spv[i] & 0xffff) == (w[i] & 0xffff), "another instruction");
            if (w[i] != (4u << 16 | 71) || (w[i + 2] != 33 && w[i + 2] != 34)) { CHECK(!memcmp(w + i, hdr_tonemap_spv + i, (w[i] >> 16) * 4), "word %d", (int)i); continue; }
            const int k = binding_of(hdr_tonemap_spv, words, w[i + 1], 33);
            const uint32_t want = k < 0 || k > 4 ? hdr_tonemap_spv[i + 3] : w[i + 2] == 33 ? 40 + 7 * (uint32_t)k : k == 1;
            CHECK(w[i + 3] == want, "resource %d at %u, not %u", k, w[i + 3], want);
        }
        int seen = 0;
        for (int k = 0; k < 5; k++) for (uint32_t id = 0; id < w[3]; id++) seen += binding_of(w, words, id, 33) == 40 + 7 * k;
        CHECK(seen == 5, "%d resources", seen);
        free(w), free(copy);
    }
    // Not whole, empty, or HDR off.
    tonemap(-1, 0);
    uint32_t *w = mod;
    uint64_t words = mod_n - 1;
    vk_hdr_shader_swap(&w, &words);
    CHECK(w == mod && words == mod_n - 1, "a module cut off");
    words = 3, vk_hdr_shader_swap(&w, &words);
    uint32_t *none = NULL;
    words = 100, vk_hdr_shader_swap(&none, &words);
    const uint32_t was = w[5];
    w[5] = 0, words = mod_n, vk_hdr_shader_swap(&w, &words);
    CHECK(w == mod && words == mod_n, "an instruction without length");
    w[5] = was;
    free(w);
}
// FSR's pass: a weight's clamp, one stored to the output itself, one to a part of it, one that is stored elsewhere, one with other limits.
static uint32_t *fsr(int without, uint64_t *n) {
    begin(200);
    if (without != 1) text(11, 1, "GLSL.std.450");
    text(5, 9, without == 2 ? "fp_t_tcb_9" : "fp_t_tcb_8");
    INS(22, 6, 32), INS(21, 7, 32, 0);
    INS(43, 7, 20, 0x7ef07ebb);
    if (without != 3) INS(43, 7, 21, 0x7ef19fff);
    INS(43, 7, 24, 0), INS(43, 7, 25, 0x3f800000);   // the same bits as integers
    if (without != 4) INS(43, 6, 22, 0);
    if (without != 5) INS(43, 6, 23, 0x3f800000);
    INS(59, 8, 30, 3), INS(59, 8, 31, 3), INS(59, 8, 32, 7);
    INS(12, 6, 40, 1, 43, 50, 22, 23), INS(124, 7, 41, 40);            // a weight
    INS(12, 6, 42, 1, 43, 51, 22, 23), INS(62, 30, 42);                // the output
    INS(65, 8, 43, 31, 20), INS(65, 8, 44, 43, 20);
    if (without != 6) INS(12, 6, 45, 1, 43, 52, 22, 23), INS(62, 44, 45);   // part of a part of an output
    INS(12, 6, 46, 1, 43, 53, 22, 23), INS(62, 32, 46);                // a variable of its own
    INS(12, 6, 47, 1, 43, 54, 23, 23), INS(62, 30, 47);                // other limits
    INS(12, 6, 48, 1, 43, 54, 22, 22), INS(62, 30, 48);
    INS(12, 6, 49, 2, 43, 54, 22, 23), INS(62, 30, 49);                // another instruction set
    INS(12, 6, 55, 1, 37, 54, 22, 23), INS(62, 30, 55);                // another instruction
    INS(253);
    *n = mod_n;
    return mod;
}
static void clamps(void) {
    for (int without = 0; without < 7; without++) {
        uint64_t n, words;
        uint32_t *w = fsr(without, &n), *was = malloc(n * 4);
        memcpy(was, w, n * 4), words = n, quiet();
        vk_hdr_shader_swap(&w, &words);
        const int changed = without == 0 ? 2 : without == 6 ? 1 : 0;
        char want[64];
        sprintf(want, "(%d output clamps", changed);
        CHECK(words == n - (uint64_t)changed && (changed ? strstr(said, want) != NULL : !strstr(said, "output clamps")), "without %d: %d words fewer\n", without, (int)(n - words));
        uint64_t i = 5, k = 5;
        for (; i < n; i += was[i] >> 16, k += w[k] >> 16) {
            const uint32_t id = was[i + 2];
            if ((was[i] & 0xffff) == 12 && changed && (id == 42 || id == 45)) CHECK(w[k] == (7u << 16 | 12) && w[k + 2] == id && w[k + 1] == 6 && w[k + 3] == 1 && w[k + 4] == 40 && w[k + 5] == was[i + 5] && w[k + 6] == 22, "clamp %u", id);
            else CHECK(!memcmp(w + k, was + i, (was[i] >> 16) * 4), "word %d", (int)i);
        }
        CHECK(k == words, "the end");
        free(w), free(was);
    }
}

// ---- which picture is shown
static VkExec ex;
static GfxShaderRes res[3];
static VkPipeBinding bind[4];
static VkPipeInfo info = {.bindings = bind};
static VkImage image(int n) { return (VkImage)(uintptr_t)(0x100 + n); }
static void reset(void) {
    for (int i = 0; i < 16; i++) vk_hdr_image_gone(image(i));
    for (int i = 1; i < TEXTURES; i++) memset(&tex[i], 0, sizeof *tex), tex[i].image = image(i), tex[i].format = VK_FORMAT_B10G11R11_UFLOAT_PACK32, tex[i].width = 1920, tex[i].height = 1080, tex[i].samples = 1;
    memset(&ex, 0, sizeof ex), memset(res, 0, sizeof res), memset(bind, 0, sizeof bind);
    res[0] = (GfxShaderRes){.type = 3, .slot = 5};
    bind[0] = (VkPipeBinding){.kind = GFX_RES_TEX, .stage = GFX_STAGE_FS, .res = &res[0]}, info.n_bindings = 1;
    ex.tex[1][5] = 2 | 7ull << 20, ex.color[0].image = image(8), ex.color[0].width = 1920, ex.color[0].height = 1080, ex.fence = 10, ex.pos = 100;
    alias_of = -1;
}
static int source(int win) {   // the picture shown for window texture win: its number, 0 the window's own
    VkTexImage w = {.image = image(win), .format = VK_FORMAT_R8G8B8A8_SRGB};
    VkImage i = w.image, j = VK_NULL_HANDLE;
    VkFormat f = w.format, g = 0;
    vk_hdr_present_source(&w, &i, &f);
    const int copy = vk_hdr_copy_source(w.image, &j, &g);
    CHECK(copy == (i != w.image && vk_hdr_active()) && (!copy || (i == j && f == g)) && (i != w.image || f == w.format), "vk_hdr_copy_source says %d", copy);
    return i == w.image ? 0 : i == (VkImage)(uintptr_t)0x777 ? 777 : (int)((uintptr_t)i - 0x100);
}
static int after_draw(void) { source(8), vk_hdr_draw(&ex, &info); return source(8); }
static void pictures(void) {
    CHECK(!vk_hdr_track, "tracks before a present");
    vk_hdr_set_active(1), reset();
    vk_hdr_draw(&ex, &info);
    CHECK(source(8) == 0 && vk_hdr_track, "a draw before the window was presented");
    quiet();
    CHECK(after_draw() == 2 && strstr(said, "float picture (fmt 122)"), "the copied picture");
    CHECK(source(8) == 2, "presented again");
    vk_hdr_set_active(0);
    CHECK(source(8) == 0, "an SDR window");
    sdr10_active = 1;
    CHECK(source(8) == 2, "a 10-bit SDR window");
    sdr10_active = 0, vk_hdr_set_active(1);
#define ONE(change, want, what) reset(); change; CHECK(after_draw() == (want), what)
    ONE(tex[2].gone = 1, 0, "a texture that is gone");
    ONE(tex[2].width = 1919, 0, "narrower"); ONE(tex[2].height = 1081, 0, "higher"); ONE(tex[2].samples = 4, 0, "multisampled");
    ONE(tex[2].format = VK_FORMAT_R8G8B8A8_UNORM, 0, "8 bits"); ONE(tex[2].format = VK_FORMAT_R16G16B16A16_SFLOAT, 2, "16 bits"); ONE(tex[2].format = VK_FORMAT_R32G32B32A32_SFLOAT, 2, "32 bits");
    ONE(alias_of = 2, 777, "the colour grade's picture"); ONE((alias_of = 2, tex[2].format = VK_FORMAT_R8G8B8A8_UNORM), 777, "the colour grade's picture for 8 bits");
    ONE(res[0].type = 3 | 0x100, 0, "an array"); ONE(res[0].type = 4, 0, "3D"); ONE(res[0].separate = 1, 0, "separate handles");
    ONE(bind[0].count = 2, 0, "two in one binding"); ONE(bind[0].count = 1, 2, "one in the binding"); ONE(bind[0].res = NULL, 0, "no texture");
    ONE(bind[0].stage = GFX_STAGE_VS, 0, "the vertex shader's"); ONE(bind[0].kind = GFX_RES_IMG, 0, "an image");
    ONE((bind[1] = bind[0], info.n_bindings = 2), 0, "two textures"); ONE((bind[1] = bind[0], bind[0].stage = GFX_STAGE_VS, info.n_bindings = 2), 2, "one, after the vertex shader's");
    ONE(ex.tex[1][5] = 0, 0, "nothing bound"); ONE(ex.color[0].image = image(9), 0, "a draw elsewhere"); ONE(ex.color[0].image = VK_NULL_HANDLE, 0, "a draw without a target");
    reset(), after_draw();
    ex.tex[1][5] = 3, ex.pos = 99, vk_hdr_draw(&ex, &info);
    CHECK(source(8) == 2, "an earlier draw that comes later");
    ex.fence = 9, ex.pos = 500, vk_hdr_draw(&ex, &info);
    CHECK(source(8) == 2, "a draw of an earlier frame");
    ex.fence = 10, ex.pos = 100, vk_hdr_draw(&ex, &info);
    CHECK(source(8) == 3, "the same place again");
    ex.fence = 11, ex.pos = 1, ex.tex[1][5] = 0, vk_hdr_draw(&ex, &info);
    CHECK(source(8) == 0, "a menu's draw after it");
    ex.pos = 2, ex.tex[1][5] = 4, vk_hdr_draw(&ex, &info), vk_hdr_image_gone(image(4));
    CHECK(source(8) == 0, "the picture is gone");
    ex.pos = 3, ex.tex[1][5] = 5, vk_hdr_draw(&ex, &info), vk_hdr_image_gone(image(8));
    CHECK(source(8) == 0, "the window's texture is gone");
    ex.fence = 1, vk_hdr_draw(&ex, &info);
    CHECK(source(8) == 5, "a new texture with the old one's name starts anew");
    // four windows at once, a fifth stays SDR
    reset();
    for (int i = 8; i < 13; i++) source(i);
    for (int i = 8; i < 13; i++) ex.color[0].image = image(i), ex.tex[1][5] = (uint64_t)i - 7, vk_hdr_draw(&ex, &info);
    for (int i = 8; i < 13; i++) CHECK(source(i) == (i < 12 ? i - 7 : 0), "window %d", i);
    vk_hdr_image_gone(image(9)), source(12), vk_hdr_draw(&ex, &info);
    CHECK(source(12) == 5 && source(8) == 1 && source(10) == 3 && source(11) == 4, "the fifth takes the place of one that went");
    reset();
}
static void many_pictures(int trace) {
    vk_hdr_set_active(1), source(8), reset();
    for (int i = 0; i < 3000; i++) {
        switch (rnd(10)) {
        case 0: vk_hdr_image_gone(image(1 + (int)rnd(11))); break;
        case 1: vk_hdr_set_active(rnd(4) != 0), sdr10_active = rnd(6) == 0; break;
        case 2: tex[1 + rnd(7)].format = rnd(3) ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_R8G8B8A8_UNORM; break;
        case 3: case 4: { const int w = 8 + (int)rnd(4), s = source(w); if (trace) printf("%d shows %d\n", w, s); break; }
        case 5: ex.fence++; break;
        default:
            ex.color[0].image = image(8 + (int)rnd(5)), ex.tex[1][5] = rnd(8), ex.pos = rnd(50), alias_of = rnd(9) ? -1 : (int)rnd(8);
            if (rnd(9) == 0) ex.fence = 5 + rnd(ex.fence);
            vk_hdr_draw(&ex, &info);
        }
    }
    vk_hdr_set_active(0), sdr10_active = 0;
}

// ---- the passes
static int encoded(int frame, int from, VkFormat fmt, const int crop[4]) {
    noted_n = 0, noted[0] = 0;
    const VkImage src = fake_game(from, VK_IMAGE_LAYOUT_GENERAL), o = vk_hdr_encode((VkCommandBuffer)8, (unsigned)frame, src, fmt, crop);
    if (!o) { CHECK(!noted_n, "commands without a picture"); fake_img[FAKE_MOST + from].used = 0; return 0; }
    char want[400];
    sprintf(want, "bind 1 shader %d\narg 0 game%d view %d layout 1 sampler 2\narg 1 own%dx%d/97 view %d layout 1 sampler 0\n %x %x %x %x %x %x %x 0\ndispatch %d %d 1\n", (int)sizeof hdr_encode_spv, from, fmt * 16, crop[2], crop[3], 97 * 16,
            crop[0], crop[1], crop[2], crop[3], bits((float)ui), bits((float)peak), bits(fmt == VK_FORMAT_R8G8B8A8_UNORM || fmt == VK_FORMAT_B8G8R8A8_UNORM), (crop[2] + 7) / 8, (crop[3] + 7) / 8);
    CHECK(strstr(noted, want), "wanted\n%sin\n%s", want, noted);
    CHECK(o == fake_out, "another picture");
    fake_use(o, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT, 0);   // the present copies it
    CHECK(fake_img[FAKE_MOST + from].ready == VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT && !fake_img[FAKE_MOST + from].used, "the game may draw into the picture while it is read");
    return 1;
}
static VkImageView window_view(int format) {
    const VkImageViewCreateInfo vi = {.image = (VkImage)(uintptr_t)(FAKE_MOST + 100), .format = format};
    VkImageView v;
    const int f = fake_fail;
    fake_fail = 0, vkCreateImageView(ctx.device, &vi, NULL, &v), fake_fail = f, fake_step--;
    return v;
}
static int menu(uint32_t w, uint32_t h, int format) {   // 2 shown, 1 drawn but not shown, 0 no target
    noted_n = 0, noted[0] = 0;
    const VkImageView v = vk_hdr_ui_target((VkCommandBuffer)8, w, h);
    if (!v) { CHECK(!noted_n, "commands without a target"); return 0; }
    const VkImage m = (VkImage)(uintptr_t)fake[fake_id(v, 'V')].a;
    CHECK(fake[(uintptr_t)m].a == ((uint64_t)w << 32 | h) && fake[(uintptr_t)m].b >> 32 == 37, "the menu's target");
    fake_use(m, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, 1);
    const int i = FAKE_MOST + 100;
    fake_img[i].layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, fake_img[i].ready = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, fake_img[i].sees = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    const VkImageView onto = window_view(format);
    noted_n = 0, noted[0] = 0;
    vk_hdr_ui_compose((VkCommandBuffer)8, onto, format, w, h);
    vkDestroyImageView(ctx.device, onto, NULL);
    if (!strstr(noted, "draw")) { CHECK(!noted_n, "commands without the menu: %s", noted); return 1; }
    CHECK(!fake_rendering, "rendering goes on");
    char want[500];
    sprintf(want, "scissor 0 0 %u %u\nbind 0 shader %llu\narg 0 own%ux%u/37 view %d layout 5 sampler 2\n %x 0 0 0\ndraw 3 1 0 0\nrendered\n", w, h, (unsigned long long)((uint64_t)sizeof hdr_fullscreen_spv << 32 | sizeof hdr_ui_spv), w, h, 37 * 16, bits((float)ui));
#ifndef HDR_SRC
    CHECK(strstr(noted, want), "wanted\n%sin\n%s", want, noted);
#endif
    sprintf(want, "render onto game100 load 0 store 0 area 0 0 %u %u\n", w, h);
    CHECK(strstr(noted, want), "wanted\n%sin\n%s", want, noted);
    sprintf(want, "viewport 0 0 %u %u 0 1\n", w, h);
    CHECK(strstr(noted, want), "wanted\n%sin\n%s", want, noted);
    CHECK(!strstr(noted, "graphics") || strstr(noted, "blend 1 6 7 0 1 7 0 f\n"), "blending: %s", noted);
    return 2;
}
static void passes(void) {
    static const int crop[4] = {4, 5, 1601, 896};
    vk_hdr_release();
    vk_hdr_ui_compose((VkCommandBuffer)8, VK_NULL_HANDLE, 64, 10, 10);
    CHECK(encoded(0, 0, 43, crop) && fake_live == 1 + 4 + 1 + 2 + 1 && !fake_idles, "%d things", fake_live);
    for (int i = 0; i < 20; i++) CHECK(encoded(i, i % 3, i & 1 ? VK_FORMAT_B8G8R8A8_UNORM : i & 2 ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_B10G11R11_UFLOAT_PACK32, crop), "frame %d", i);
    CHECK(menu(2560, 1440, 64) == 2 && strstr(noted, "graphics pipeline for 64") && menu(2560, 1440, 64) == 2 && !strstr(noted, "graphics") && !fake_idles && fake_live == 16 + 3, "the menu, %d things", fake_live);
    CHECK(menu(2560, 1440, 58) == 2 && fake_idles == 1 && fake_live == 19, "a window of another format");
    CHECK(menu(1280, 720, 58) == 2 && fake_idles == 2 && fake_live == 19, "a window of another size");
    fake_step = 0, fake_fail = 1;
    CHECK(menu(1280, 720, 64) == 1 && strstr(said, "menu is not shown"), "no pipeline for the menu");
    fake_fail = 0;
    CHECK(menu(1280, 720, 64) == 2, "the next frame tries again");
    vk_hdr_release();
    CHECK(!fake_live, "%d things are left", fake_live);
    for (int i = 1; i <= 10; i++) {
        fake_step = 0, fake_fail = i, quiet();
        CHECK(!encoded(0, 0, 43, crop) && (i > 7 || strstr(said, "could not be created")), "failure %d", i);
        fake_fail = 0;
        CHECK(encoded(0, 0, 43, crop) == (i > 7) && menu(100, 50, 64) == (i > 7 ? 2 : 0), "after failure %d", i);
        vk_hdr_release();
        CHECK(!fake_live, "failure %d leaves %d things", i, fake_live);
    }
    for (int i = 1; i <= 5; i++) {   // the menu's image and view, then its two shaders and the pipeline
        encoded(0, 0, 43, crop), fake_step = 0, fake_fail = i;
        CHECK(menu(100, 50, 64) == (i > 2), "failure %d of the menu", i);
        fake_fail = 0, vk_hdr_release();
        CHECK(!fake_live, "failure %d of the menu leaves %d things", i, fake_live);
    }
}
static void many_passes(int trace) {
    int crop[4] = {0, 0, 1920, 1080}, w = 1920, h = 1080, format = 64;
    static const VkFormat fmts[] = {43, 122, 97, 37, 44};
    for (int i = 0; i < 200; i++) {
        if (rnd(12) == 0) for (int k = 0; k < 4; k++) crop[k] = 1 + (int)rnd(k < 2 ? 50 : 2000);
        if (rnd(20) == 0) w = 1 + (int)rnd(3000), h = 1 + (int)rnd(2000);
        if (rnd(20) == 0) format = rnd(2) ? 64 : 58;
        if (rnd(10) == 0) ui = 80 + rnd(300), peak = 80 + rnd(2000), version++;
        if (rnd(50) == 0) vk_hdr_release();
        const int e = encoded(i, (int)rnd(3), fmts[rnd(5)], crop);
        if (trace) printf("%d\n%s", e, noted);
        const int m = rnd(3) ? menu((uint32_t)w, (uint32_t)h, format) : -1;
        if (trace && m >= 0) printf("%d\n%s", m, noted);
    }
    vk_hdr_release();
    CHECK(!fake_live, "%d things are left", fake_live);
}

// ---- back to sRGB
static float nits_of(float e) { const float p = powf(e, 1.0f / 78.84375f); return 10000.0f * powf(fmaxf(p - 0.8359375f, 0.0f) / (18.8515625f - 18.6875f * p), 1.0f / 0.1593017578125f); }
static void pixels(int n) {
    static const float m[9] = {1.6605f, -0.5876f, -0.0728f, -0.1246f, 1.1329f, -0.0083f, -0.0182f, -0.1006f, 1.1187f};
    uint32_t *in = malloc((size_t)n * 4);
    uint8_t *out = malloc((size_t)n * 4 + 1);
    for (int turn = 0; turn < 4; turn++) {
        ui = turn == 0 ? 100 : 80 + rnd(400), version++;
        const uint32_t range = turn & 1 ? 1024 : 620;   // to 1023, and only what is not cut off at white
        for (int i = 0; i < n; i++) in[i] = i < 1024 ? (uint32_t)i * 0x100401u : rnd(range) | rnd(range) << 10 | rnd(range) << 20 | rnd(4) << 30;
        out[4 * n] = 99;
        const int a2r = turn >> 1;
        uint32_t *const from = turn == 3 ? memcpy(out, in, (size_t)n * 4) : in;
        vk_hdr_to_srgb8((uint8_t *)from, out, (size_t)n, a2r);
        CHECK(out[4 * n] == 99, "wrote past the end");
        for (int i = 0; i < n; i++) {
            float c[3];
            for (int k = 0; k < 3; k++) c[k] = nits_of((float)(in[i] >> 10 * (a2r ? 2 - k : k) & 1023) / 1023.0f) / (float)ui;
            for (int k = 0; k < 3; k++) {
                const float l = fminf(fmaxf(m[3 * k] * c[0] + m[3 * k + 1] * c[1] + m[3 * k + 2] * c[2], 0.0f), 1.0f);
                const float s = l <= 0.0031308f ? 12.92f * l : 1.055f * powf(l, 1.0f / 2.4f) - 0.055f;
                CHECK(out[4 * i + k] == (uint8_t)(s * 255.0f + 0.5f), "pixel %08x channel %d: %d, not %d", in[i], k, out[4 * i + k], (int)(s * 255.0f + 0.5f));
            }
            CHECK(out[4 * i + 3] == 255, "alpha");
        }
    }
    free(in), free(out);
    ui = 100, version++;
}

int main(int n, char **v) {
    const int trace = !strcmp(v[n - 1], "trace");
    ctx.device = (VkDevice)(uintptr_t)0x100;
    if (n > 2 && !strcmp(v[1], "random")) {
        seed = (uint32_t)atoi(v[2]) * 2654435761u;
        many_pictures(trace), many_passes(trace), pixels(3000);
        return 0;
    }
    if (n > 1 && !strcmp(v[1], "off")) {   // read once
        hdr_on = 0;
        VkSurfaceFormatKHR o;
        CHECK(!vk_hdr_wanted() && !vk_hdr_surface_format(&(VkSurfaceFormatKHR){64, VK_COLOR_SPACE_HDR10_ST2084_EXT}, 1, &o), "off");
        hdr_on = 1;
        CHECK(!vk_hdr_wanted(), "read again");
        tonemap(-1, 0);
        uint32_t *w = mod;
        vk_hdr_shader_swap(&w, &mod_n);
        CHECK(w == mod && !said_n, "changed a shader without HDR");
        reset(), after_draw();
        CHECK(!vk_hdr_track, "tracks without HDR");
        sdr10_wanted = sdr10_active = 1;
        CHECK(after_draw() == 2, "10-bit SDR shows the float picture too");
        return 0;
    }
    CHECK(vk_hdr_wanted(), "on");
    settings(), formats(), metadata(), swaps(), clamps(), pictures(), passes(), pixels(20000);
    vk_hdr_off();
    CHECK(!vk_hdr_wanted(), "turned off by a probe");
}
