// HDR output (TOTK_HDR=1): the window shows HDR10 (Rec. 2020 colours, PQ brightness), and highlights go above the white of
// the HUD. TOTK_HDR counts at start; TOTK_HDR_PEAK_NITS (the most the display does), TOTK_HDR_GAME_NITS (white in the
// game's picture), TOTK_HDR_UI_NITS (white in HUD and menu) and TOTK_HDR_HUE count at once. Without TOTK_HDR nothing of
// this runs.
//
// What the game does (docs/architecture.md, "HDR"): it tonemaps its scene into a float target, scales that up, draws the
// HUD into another float target, and copies this one into the 8-bit window texture with one last draw. What we do:
//   vk_hdr_shader.c   the tonemap keeps what is brighter than white, and nothing after it cuts that off
//   here              the present shows the float target that last draw copied, instead of the 8-bit copy
//   vk_hdr_pass.c     the present turns it into PQ, and puts our menu over it
// A last draw that is no such copy (menus, movies) shows the window texture itself, at the HUD's white.
#include "vk_hdr.h"

#include <math.h>
#include <stdio.h>

#include "cfg.h"
#include "gfx.h"
#include "host.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "vk_color_grade.h"
#include "vk_exec.h"

// ---- settings
static int wanted = -1;   // -1: not read yet

int vk_hdr_wanted(void) {
    if (wanted < 0) wanted = cfg_bool("TOTK_HDR");
    return wanted;
}

void vk_hdr_off(void) { wanted = 0; }

// Every recorded draw asks for these, so a reader takes no lock. One that reads while they change may get some old and
// some new values, for one draw.
static float setting[4];
static unsigned setting_of = ~0u;   // cfg_version they are from
static PlatMutex setting_lock = PLAT_MUTEX_INIT;

HdrNits vk_hdr_nits(void) {
    const unsigned now = cfg_version();
    if (__atomic_load_n(&setting_of, __ATOMIC_ACQUIRE) != now) {
        plat_mutex_lock(&setting_lock);
        static const char *const name[] = {"TOTK_HDR_PEAK_NITS", "TOTK_HDR_GAME_NITS", "TOTK_HDR_UI_NITS"};
        for (int i = 0; i < 3; i++) __atomic_store_n(&setting[i], fmaxf((float)cfg_double(name[i]), 80.0f), __ATOMIC_RELAXED);
        __atomic_store_n(&setting[3], fminf(fmaxf((float)cfg_double("TOTK_HDR_HUE"), 0.0f), 100.0f) / 100.0f, __ATOMIC_RELAXED);
        __atomic_store_n(&setting_of, now, __ATOMIC_RELEASE);
        plat_mutex_unlock(&setting_lock);
    }
    float v[4];
    for (int i = 0; i < 4; i++) v[i] = __atomic_load_n(&setting[i], __ATOMIC_RELAXED);
    return (HdrNits){v[0], v[1], v[2], v[3]};
}

void vk_hdr_support(float out[4]) {   // 1.0 in the picture is the HUD's white, as the HUD is drawn over it with values up to 1
    const HdrNits n = vk_hdr_nits();
    out[0] = n.game / n.ui, out[1] = fmaxf(n.peak / n.game, 1.0f), out[2] = n.hue, out[3] = 0;
}

// ---- the display
static volatile int32_t active;   // the window shows HDR10

void vk_hdr_set_active(int on) { plat_xchg32(&active, on); }   // from swapchain.c
int vk_hdr_active(void) { return plat_cas32(&active, 0, 0); }

int vk_hdr_surface_format(const VkSurfaceFormatKHR *f, uint32_t n, VkSurfaceFormatKHR *out) {
    if (!vk_hdr_wanted()) return 0;
    const VkSurfaceFormatKHR *best = NULL;   // R in the low bits before R in the high bits
    for (uint32_t i = 0; i < n; i++)
        if (f[i].colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT &&
            ((f[i].format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 && (!best || best->format != f[i].format)) ||
             (f[i].format == VK_FORMAT_A2R10G10B10_UNORM_PACK32 && !best)))
            best = &f[i];
    if (best) *out = *best;
    static int told;
    if (!told) {
        told = 1;
        char list[1024] = "";
        for (uint32_t i = 0, at = 0; i < n && at < sizeof list - 32; i++)
            at += (uint32_t)snprintf(list + at, sizeof list - at, " %d/%d", (int)f[i].format, (int)f[i].colorSpace);
        rt_log("hdr: surface formats (VkFormat/VkColorSpaceKHR):%s", list);
        if (best) rt_log("hdr: HDR10 swapchain (format %d)", (int)best->format);
        else
            rt_log("hdr: the display offers no HDR10 format, so the picture stays SDR (Windows: turn on \"Use HDR\" in the "
                   "display settings; Linux: a Wayland compositor with colour management and HDR on)");
    }
    return best != NULL;
}

void vk_hdr_metadata(VkSwapchainKHR sc, int new_sc) {   // tells the display what to expect: at every present, sent when it changed
    static unsigned sent = ~0u;
    const unsigned now = cfg_set_version();
    if (!vk_ctx()->has_hdr_metadata || (!new_sc && now == sent)) return;
    sent = now;
    const PFN_vkSetHdrMetadataEXT send = (PFN_vkSetHdrMetadataEXT)vkGetDeviceProcAddr(vk_ctx()->device, "vkSetHdrMetadataEXT");
    if (!send) return;
    const HdrNits n = vk_hdr_nits();
    send(vk_ctx()->device, 1, &sc, &(VkHdrMetadataEXT){
        .sType = VK_STRUCTURE_TYPE_HDR_METADATA_EXT,
        .displayPrimaryRed = {0.708f, 0.292f}, .displayPrimaryGreen = {0.170f, 0.797f}, .displayPrimaryBlue = {0.131f, 0.046f},   // Rec. 2020
        .whitePoint = {0.3127f, 0.3290f},   // D65
        .maxLuminance = n.peak, .maxContentLightLevel = n.peak, .maxFrameAverageLightLevel = n.game});
}

// ---- which picture is shown
// For each window texture, the float picture that its last draw copied. The last one in the game's order counts: parts of
// a frame are recorded at the same time, so an earlier draw can come here after a later one.
enum { WINDOWS = 4 };
static struct { VkImage win, src; VkFormat fmt; uint64_t fence; uint32_t pos; } copied[WINDOWS];   // no win: free
static PlatMutex copied_lock = PLAT_MUTEX_INIT;
int vk_hdr_track;   // vk_exec_draw.c calls vk_hdr_draw: from the first present on

static int is_float(VkFormat f) {
    return f == VK_FORMAT_B10G11R11_UFLOAT_PACK32 || f == VK_FORMAT_R16G16B16A16_SFLOAT || f == VK_FORMAT_R32G32B32A32_SFLOAT;
}

// The only texture the draw's fragment shader reads, if it is an ordinary 2D one: null when there are others.
static const VkTexImage *only_texture(VkExec *ex, const VkPipeInfo *info) {
    enum { TYPE = 0x7ff, PLAIN_2D = 3 };   // GfxShaderRes.type without its flags above, and a 2D float texture's
    const GfxShaderRes *one = NULL;
    for (uint32_t i = 0; i < info->n_bindings; i++) {
        const VkPipeBinding *b = &info->bindings[i];
        if (b->kind != GFX_RES_TEX || b->stage != GFX_STAGE_FS || !b->res) continue;
        if (one || b->count > 1) return NULL;
        one = b->res;
    }
    if (!one || (one->type & TYPE) != PLAIN_2D || one->separate || one->slot < 0 || one->slot >= 128 || !ex->tex[1][one->slot]) return NULL;
    return vk_texture_by_id(NVN_HANDLE_TEX(ex->tex[1][one->slot]), NULL, NULL);
}

void vk_hdr_draw(VkExec *ex, const VkPipeInfo *info) {
    const VkExecTarget *to = &ex->color[0];
    int mine = 0;
    for (int i = 0; i < WINDOWS && to->image; i++) mine |= __atomic_load_n(&copied[i].win, __ATOMIC_RELAXED) == to->image;
    if (!mine) return;   // nearly every draw
    VkImage src = VK_NULL_HANDLE;
    VkFormat fmt = VK_FORMAT_UNDEFINED;
    const VkTexImage *t = only_texture(ex, info);
    if (t && !t->gone && t->width == to->width && t->height == to->height && t->samples == 1 &&
        !vk_color_alias_sample(t, NULL, &src, &fmt) && is_float(t->format))   // the colour grade may show another picture for it
        src = t->image, fmt = t->format;
    plat_mutex_lock(&copied_lock);
    for (int i = 0; i < WINDOWS; i++)
        if (copied[i].win == to->image && (ex->fence > copied[i].fence || (ex->fence == copied[i].fence && ex->pos >= copied[i].pos)))
            copied[i].src = src, copied[i].fmt = fmt, copied[i].fence = ex->fence, copied[i].pos = ex->pos;
    plat_mutex_unlock(&copied_lock);
}

static int find(VkImage win) {   // under the lock; -1: not there
    for (int i = 0; i < WINDOWS; i++)
        if (copied[i].win == win) return i;
    return -1;
}

void vk_hdr_present_source(const VkTexImage *win, VkImage *image, VkFormat *format) {
    if (!win->image || (!vk_hdr_wanted() && !vk_color_sdr10_wanted())) return;
    vk_hdr_track = 1;
    plat_mutex_lock(&copied_lock);
    int i = find(win->image);
    if (i < 0 && (i = find(VK_NULL_HANDLE)) >= 0) __atomic_store_n(&copied[i].win, win->image, __ATOMIC_RELAXED);   // watched from now on
    // the copy stays after this: the game may present the same picture again
    const int other = i >= 0 && copied[i].src && (vk_hdr_active() || vk_color_sdr10_active());
    if (other) *image = copied[i].src, *format = copied[i].fmt;
    plat_mutex_unlock(&copied_lock);
    static int told;
    if (other && !told) told = 1, rt_log("hdr/sdr10: the present reads the game's float picture (fmt %d)", (int)*format);
}

int vk_hdr_copy_source(VkImage win, VkImage *src, VkFormat *fmt) {
    plat_mutex_lock(&copied_lock);
    const int i = win ? find(win) : -1;
    if (i >= 0) *src = copied[i].src, *fmt = copied[i].fmt;
    plat_mutex_unlock(&copied_lock);
    return i >= 0 && *src && vk_hdr_active();
}

void vk_hdr_image_gone(VkImage image) {
    if (!vk_hdr_track || !image) return;   // before the first present nothing is noted
    plat_mutex_lock(&copied_lock);
    for (int i = 0; i < WINDOWS; i++) {
        if (copied[i].src == image) copied[i].src = VK_NULL_HANDLE;
        if (copied[i].win == image) {
            copied[i].src = VK_NULL_HANDLE, copied[i].fence = 0, copied[i].pos = 0;
            __atomic_store_n(&copied[i].win, VK_NULL_HANDLE, __ATOMIC_RELAXED);
        }
    }
    plat_mutex_unlock(&copied_lock);
}
