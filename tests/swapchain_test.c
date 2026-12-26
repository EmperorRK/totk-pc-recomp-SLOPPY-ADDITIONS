// runtime/swapchain.c on a pretend window and driver that keep to the rules of VK_KHR_swapchain: a create retires the
// swapchain it replaces even when it fails, a retired one is good for nothing but its destruction, and one surface has
// one swapchain in use. `swapchain_test` runs the cases, `swapchain_test random <seed>` changes everything at random and
// lets any call fail.
// Compile with a runtime file's flags: clang <flags> tests/swapchain_test.c runtime/swapchain.c -o t
#include "swapchain.h"
#include "cfg.h"
#include "gfx.h"
#include "gfx_wsys.h"
#include "host.h"
#include "ui/menu.h"
#include "vk_color_grade.h"
#include "vk_fg.h"
#include "vk_scene.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void failed(int line, const char *c) { printf("line %d: %s\n", line, c); fflush(stdout); _Exit(1); }
#define CHECK(c) ((c) ? (void)0 : failed(__LINE__, #c))
static uint64_t rs = 88172645463325252ull;
static uint32_t rnd(uint32_t n) { rs ^= rs << 13, rs ^= rs >> 7, rs ^= rs << 17; return (uint32_t)(rs >> 24) % n; }
static int one_in;                           // random: every call fails once in this many, 0 never
static int trouble(void) { return one_in && !rnd((uint32_t)one_in); }

static char said[1 << 14];
void rt_log(const char *f, ...) { size_t n = strlen(said); if (n > sizeof said - 400) n = 0; va_list a; va_start(a, f); vsnprintf(said + n, 400, f, a); va_end(a); strcat(said, "\n"); }

// ---- settings and the window
static char mode_set[16] = "fifo", depth_set[16] = "auto";
static int full, pair, focused = 1, minimized, take_works = 1, os_exclusive, win_w = 1280, win_h = 720, monitor_of;
static unsigned messages;
const char *cfg_value(const char *k) { return strcmp(k, "TOTK_VK_PRESENT") ? strcmp(k, "TOTK_COLOR_OUTPUT_DEPTH") ? "?" : depth_set : mode_set; }
int gfx_cfg_fullscreen(void) { return full; }
VkFgEngine vk_fg_engine(void) { return pair ? VK_FG_FSR3 : VK_FG_OFF; }
int gfx_window_focused(void) { return focused; }
unsigned gfx_window_focus_messages(void) { return messages; }
void wsys_client_size(int *w, int *h) { *w = win_w, *h = win_h; }
int wsys_minimized(void) { return minimized; }
int wsys_exclusive_shown(void) { return os_exclusive; }
static int chained, no_chain, resized_meanwhile;
void *wsys_swapchain_pnext(void *buf, size_t cap, VkExtent2D ext, void *next) {
    CHECK(cap >= 64 && ext.width);
    if (no_chain) return next;
    *(VkBaseOutStructure *)buf = (VkBaseOutStructure){VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_INFO_EXT, next};
    chained++;
    return buf;
}

// ---- the driver
static VkCtx ctx;
VkCtx *vk_ctx(void) { return &ctx; }
static struct { int live, retired, exclusive; } chain[1 << 16];
static int n_chain, chains, sems, sem_id, view_count, queue_locked, idle, creates;
static int fail_create, fail_images, fail_sem_at, fail_view;
static uint32_t gives, can_min = 2, can_max, extent_fixed = 1;
static VkSwapchainCreateInfoKHR last;
static int last_exclusive, last_latency;
static int id(VkSwapchainKHR s) { return (int)(uintptr_t)s; }
#define SURFACE ((VkSurfaceKHR)(uintptr_t)9)
void vk_queue_lock(void) { CHECK(!queue_locked++); }
void vk_queue_unlock(void) { CHECK(queue_locked--); idle = 0; }
VKAPI_ATTR VkResult VKAPI_CALL vkDeviceWaitIdle(VkDevice d) { (void)d; CHECK(queue_locked); idle = 1; return VK_SUCCESS; }
int wsys_fs_exclusive(VkDevice d, VkSwapchainKHR s, int take) {
    (void)d;
    CHECK(chain[id(s)].live && !chain[id(s)].retired);
    if (take) { CHECK(!monitor_of && chain[id(s)].exclusive); if (!take_works || trouble()) return 0; monitor_of = id(s); return 1; }
    CHECK(monitor_of == id(s)), monitor_of = 0;
    return 0;
}
VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceSurfaceCapabilitiesKHR(VkPhysicalDevice p, VkSurfaceKHR s, VkSurfaceCapabilitiesKHR *c) {
    (void)p;
    CHECK(s == SURFACE);
    memset(c, 0, sizeof *c);
    c->minImageCount = can_min, c->maxImageCount = can_max;
    c->currentExtent = extent_fixed ? (VkExtent2D){(uint32_t)win_w, (uint32_t)win_h} : (VkExtent2D){UINT32_MAX, UINT32_MAX};
    if (resized_meanwhile) resized_meanwhile = 0, screen_stale();
    return trouble() ? VK_ERROR_SURFACE_LOST_KHR : VK_SUCCESS;
}
static VkSurfaceFormatKHR formats[70];
static uint32_t n_formats;
static VkPresentModeKHR has_modes[40];
static uint32_t n_modes;
VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceSurfaceFormatsKHR(VkPhysicalDevice p, VkSurfaceKHR s, uint32_t *n, VkSurfaceFormatKHR *o) {
    (void)p, (void)s;
    if (!o) { *n = n_formats; return VK_SUCCESS; }
    if (trouble()) return VK_ERROR_SURFACE_LOST_KHR;
    CHECK(*n == n_formats), memcpy(o, formats, n_formats * sizeof *o);
    return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceSurfacePresentModesKHR(VkPhysicalDevice p, VkSurfaceKHR s, uint32_t *n, VkPresentModeKHR *o) {
    (void)p, (void)s;
    if (!o) { *n = n_modes; return VK_SUCCESS; }
    CHECK(*n == n_modes), memcpy(o, has_modes, n_modes * sizeof *o);
    return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL vkCreateSwapchainKHR(VkDevice d, const VkSwapchainCreateInfoKHR *i, const VkAllocationCallbacks *a, VkSwapchainKHR *o) {
    (void)d, (void)a;
    CHECK(queue_locked && idle && i->surface == SURFACE && !monitor_of);
    const int old = id(i->oldSwapchain);
    for (int k = 1; k <= n_chain; k++) CHECK(!chain[k].live || k == old);
    CHECK(!old || (chain[old].live && !chain[old].retired));
    CHECK(i->minImageCount >= can_min && (!can_max || i->minImageCount <= can_max));
    if (old) chain[old].retired = 1;
    last = *i, last_exclusive = last_latency = 0, creates++;
    for (const VkBaseInStructure *b = i->pNext; b; b = b->pNext) {
        last_exclusive |= b->sType == VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_INFO_EXT;
        last_latency |= b->sType == VK_STRUCTURE_TYPE_SWAPCHAIN_LATENCY_CREATE_INFO_NV;
    }
    *o = (VkSwapchainKHR)(uintptr_t)60000;
    if ((fail_create && fail_create--) || trouble()) return VK_ERROR_INITIALIZATION_FAILED;
    CHECK(n_chain < 59000);
    chain[++n_chain].live = 1, chain[n_chain].exclusive = last_exclusive, chains++;
    *o = (VkSwapchainKHR)(uintptr_t)n_chain;
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroySwapchainKHR(VkDevice d, VkSwapchainKHR s, const VkAllocationCallbacks *a) { (void)d, (void)a; CHECK(chain[id(s)].live && monitor_of != id(s)); chain[id(s)].live = 0, chains--; }
VKAPI_ATTR VkResult VKAPI_CALL vkGetSwapchainImagesKHR(VkDevice d, VkSwapchainKHR s, uint32_t *n, VkImage *o) {
    (void)d;
    CHECK(chain[id(s)].live && !chain[id(s)].retired);
    if (fail_images || trouble()) return VK_ERROR_OUT_OF_HOST_MEMORY;
    const uint32_t made = gives ? gives : last.minImageCount, room = *n;
    *n = made < room ? made : room;
    for (uint32_t i = 0; i < *n; i++) o[i] = (VkImage)(uintptr_t)(id(s) * 100 + i);
    return made > room ? VK_INCOMPLETE : VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL vkCreateSemaphore(VkDevice d, const VkSemaphoreCreateInfo *i, const VkAllocationCallbacks *a, VkSemaphore *o) {
    (void)d, (void)a, (void)i;
    *o = (VkSemaphore)(uintptr_t)1;
    if ((fail_sem_at && !--fail_sem_at) || trouble()) return VK_ERROR_OUT_OF_HOST_MEMORY;
    sems++, *o = (VkSemaphore)(uintptr_t)(100 + ++sem_id);
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroySemaphore(VkDevice d, VkSemaphore s, const VkAllocationCallbacks *a) { (void)d, (void)a; CHECK((uintptr_t)s > 100), sems--; }
VKAPI_ATTR VkResult VKAPI_CALL vkCreateImageView(VkDevice d, const VkImageViewCreateInfo *i, const VkAllocationCallbacks *a, VkImageView *o) {
    (void)d, (void)a;
    *o = (VkImageView)(uintptr_t)1;
    CHECK(i->format == last.imageFormat);
    if (fail_view || trouble()) return VK_ERROR_OUT_OF_HOST_MEMORY;
    view_count++, *o = (VkImageView)((uintptr_t)i->image + 7000000);
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyImageView(VkDevice d, VkImageView v, const VkAllocationCallbacks *a) { (void)d, (void)a; CHECK((uintptr_t)v > 7000000), view_count--; }
static VkResult answer[4];
static int answers;
VKAPI_ATTR VkResult VKAPI_CALL vkAcquireNextImageKHR(VkDevice d, VkSwapchainKHR s, uint64_t t, VkSemaphore m, VkFence f, uint32_t *i) {
    (void)d, (void)f, (void)t;
    CHECK(chain[id(s)].live && !chain[id(s)].retired && (uintptr_t)m == 5 && !queue_locked);
    *i = 1;
    static const VkResult bad[] = {VK_ERROR_OUT_OF_DATE_KHR, VK_SUBOPTIMAL_KHR, VK_TIMEOUT, VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT};
    VkResult r = trouble() ? bad[rnd(monitor_of ? 4 : 3)] : VK_SUCCESS;
    if (answers) r = answer[0], memmove(answer, answer + 1, sizeof answer - sizeof *answer), answers--;
    if (r == VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT) monitor_of = 0;
    return r;
}

// ---- the rest of the runtime
void vk_device_fault_report(VkResult r) { (void)r; }
static int offer_hdr, offer_sdr10, hdr_on, sdr10_on, metadata, audited, flushed;
int vk_hdr_surface_format(const VkSurfaceFormatKHR *f, uint32_t n, VkSurfaceFormatKHR *o) { (void)f, (void)n; if (offer_hdr) o->format = VK_FORMAT_A2B10G10R10_UNORM_PACK32, o->colorSpace = VK_COLOR_SPACE_HDR10_ST2084_EXT; return offer_hdr; }
int vk_color_sdr10_surface_format(const VkSurfaceFormatKHR *f, uint32_t n, VkSurfaceFormatKHR *o) { (void)f, (void)n; if (offer_sdr10) o->format = VK_FORMAT_A2R10G10B10_UNORM_PACK32; return offer_sdr10; }
void vk_scene_audit_swapchain_formats(const VkSurfaceFormatKHR *f, uint32_t n) { (void)f; audited = (int)n; }
void vk_hdr_set_active(int on) { hdr_on = on; }
void vk_color_sdr10_set_active(int on) { sdr10_on = on; }
void vk_hdr_metadata(VkSwapchainKHR s, int fresh) { CHECK(chain[id(s)].live && fresh); metadata++; }
static VkSwapchainKHR latency_of;
void low_latency_swapchain(VkSwapchainKHR s) { CHECK(!s || (chain[id(s)].live && !chain[id(s)].retired)); latency_of = s; }
void present_waiting_images(void) { CHECK(!screen.sc || (chain[id(screen.sc)].live && !chain[id(screen.sc)].retired)); flushed++; }

static void sound(void) {   // what must hold whatever happened
    CHECK(!queue_locked && chains == (screen.sc != VK_NULL_HANDLE) && sems == (int)screen.count && latency_of == screen.sc);
    CHECK(!screen.sc == !screen.count && (screen.sc ? *gfx_window_present_mode() : !*gfx_window_present_mode()));
    int v = 0;
    for (uint32_t i = 0; i < SCREEN_IMAGES; i++) {
        CHECK(!screen.at[i].drawn == (i >= screen.count));
        if (i < screen.count) CHECK((int)((uintptr_t)screen.at[i].image / 100) == id(screen.sc)), v += screen.at[i].view != VK_NULL_HANDLE;
    }
    CHECK(v == view_count && (!monitor_of || monitor_of == id(screen.sc)));
}
static const VkSemaphore ready = (VkSemaphore)(uintptr_t)5;
static int made_again(void) { const int n = creates; const int ok = screen_usable(); sound(); CHECK(ok); return creates - n; }

int main(int argc, char **argv) {
    uint32_t i = 0;
    const VkSurfaceFormatKHR bgra = {VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR}, rgba = {VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
                             srgb = {VK_FORMAT_B8G8R8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR}, wide = {VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_HDR10_ST2084_EXT};
    formats[0] = srgb, formats[1] = wide, formats[2] = rgba, n_formats = 3;
    for (; n_modes < 20; n_modes++) has_modes[n_modes] = (VkPresentModeKHR)(1000 + n_modes);
    has_modes[n_modes++] = VK_PRESENT_MODE_FIFO_RELAXED_KHR, has_modes[n_modes++] = VK_PRESENT_MODE_FIFO_KHR;
    if (argc > 2) {
        rs ^= strtoull(argv[2], NULL, 10) * 0x9e3779b97f4a7c15ull;
        for (int k = 0; k < 20; k++) rnd(2);
        static const char *const m[] = {"fifo", "mailbox", "immediate", "adaptive"};
        screen_open(SURFACE);
        for (int step = 0; step < 20000; step++) {
            one_in = rnd(3) ? 0 : 12;
            switch (rnd(16)) {
            case 0: strcpy(mode_set, m[rnd(4)]), screen_settings_changed(); break;
            case 1: full = (int)rnd(3), screen_settings_changed(); break;
            case 2: focused ^= 1, messages++; if (monitor_of && !focused) answer[0] = VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT, answers = 1; break;
            case 3: win_w = (int)rnd(3) * 640, win_h = 720, screen_stale(); break;
            case 4: minimized = !rnd(4); break;
            case 5: pair ^= 1, screen_settings_changed(); break;
            case 6: take_works = !!rnd(3), no_chain = !rnd(4), offer_hdr = !rnd(3), offer_sdr10 = !rnd(3), extent_fixed = rnd(2); break;
            case 7: can_min = 1 + rnd(4), can_max = rnd(2) ? 0 : can_min + rnd(3), gives = rnd(3) ? 0 : 1 + rnd(20); break;
            case 8: screen_result(rnd(2) ? VK_SUBOPTIMAL_KHR : VK_ERROR_OUT_OF_DATE_KHR); break;
            case 9: if (!rnd(20)) screen_close(), sound(), CHECK(!screen.sc && !screen_usable()), screen_open(SURFACE); break;
            }
            if (screen_usable()) { sound(); CHECK(!minimized); const int ok = screen_acquire(ready, &i); CHECK(!ok || screen.sc); }
            sound();
        }
        one_in = 0;
        screen_close(), sound();
        CHECK(!chains && !sems && !view_count && !monitor_of);
        return 0;
    }

    CHECK(!screen_usable() && !creates && gfx_window_fullscreen_mode() == -1);   // no window yet
    screen_open(SURFACE);
    CHECK(made_again() == 1 && !made_again() && flushed == 2);
    CHECK(screen.format == rgba.format && last.imageColorSpace == rgba.colorSpace && screen.size.width == 1280 && !screen.hdr && audited == 3);
    CHECK(screen.count == 3 && !last_latency && !last_exclusive && !strcmp(gfx_window_present_mode(), "fifo") && gfx_window_fullscreen_mode() == GFX_FS_WINDOWED);

    // Formats: BGRA8 before RGBA8 wherever it stands, both only as sRGB colours; else the first; HDR10, 10-bit SDR
    formats[3] = bgra, n_formats = 4, screen_stale();
    CHECK(made_again() == 1 && screen.format == bgra.format && last.imageColorSpace == bgra.colorSpace);
    n_formats = 2, screen_stale(), made_again();
    CHECK(screen.format == srgb.format);
    offer_sdr10 = 1, screen_stale(), made_again();
    CHECK(sdr10_on && !hdr_on && !screen.hdr && screen.format == VK_FORMAT_A2R10G10B10_UNORM_PACK32 && !metadata);
    strcpy(depth_set, "8"), screen_settings_changed();
    CHECK(made_again() == 1);
    offer_hdr = 1, screen_stale(), made_again();
    CHECK(!sdr10_on && hdr_on && screen.hdr && metadata == 1);
    strcpy(depth_set, "10"), screen_settings_changed();
    CHECK(!made_again());                                // SDR's depth does not matter in HDR
    offer_hdr = offer_sdr10 = 0, n_formats = 4;
    n_formats = 0, screen_stale();
    CHECK(screen_usable() && (sound(), 1));              // the old one, when the surface says nothing for the moment
    n_formats = 4;
    CHECK(made_again() == 1);

    // Modes: the twenty-first of a long list is found, a missing one becomes fifo, a change makes a new swapchain
    strcpy(mode_set, "adaptive"), screen_settings_changed();
    CHECK(made_again() == 1 && last.presentMode == VK_PRESENT_MODE_FIFO_RELAXED_KHR && !strcmp(gfx_window_present_mode(), "adaptive"));
    strcpy(mode_set, "immediate"), screen_settings_changed();
    CHECK(made_again() == 1 && last.presentMode == VK_PRESENT_MODE_FIFO_KHR && !strcmp(gfx_window_present_mode(), "fifo") && !vk_present_is_immediate());
    has_modes[0] = VK_PRESENT_MODE_IMMEDIATE_KHR, has_modes[1] = VK_PRESENT_MODE_MAILBOX_KHR, screen_stale();
    CHECK(made_again() == 1 && last.presentMode == VK_PRESENT_MODE_IMMEDIATE_KHR && vk_present_is_immediate());
    strcpy(mode_set, "mailbox"), screen_settings_changed();
    CHECK(made_again() == 1 && last.presentMode == VK_PRESENT_MODE_MAILBOX_KHR);
    screen_settings_changed();
    CHECK(!made_again());

    // Image counts: one more than needed, two with frame generation, never over the maximum, every one the driver makes
    pair = 1, screen_settings_changed();
    CHECK(made_again() == 1 && last.minImageCount == 4 && strstr(said, "swapchain of 4 images (minimum 2"));
    can_max = 3, screen_stale(), made_again();
    CHECK(last.minImageCount == 3);
    can_max = 0, pair = 0, gives = SCREEN_IMAGES, screen_stale(), made_again();
    CHECK(screen.count == SCREEN_IMAGES);
    gives = SCREEN_IMAGES + 1, screen_stale();
    CHECK(!screen_usable() && strstr(said, "cannot be had")), sound();
    gives = 0;
    CHECK(made_again() == 1);

    // Failures: the old one is retired by the create, so nothing is left; the next present starts afresh
    fail_create = 1, screen_stale();
    CHECK(!screen_usable() && strstr(said, "vkCreateSwapchainKHR failed")), sound();
    CHECK(made_again() == 1 && !last.oldSwapchain);
    fail_images = 1, screen_stale();
    CHECK(!screen_usable()), sound();
    fail_images = 0;
    for (int k = 1; k <= 3; k++) {
        fail_sem_at = k, screen_stale();
        CHECK(!screen_usable()), sound();
        CHECK(made_again() == 1);
    }
    fail_view = 1, screen_stale(), made_again();
    CHECK(!screen.at[0].view), fail_view = 0;            // pictures still go out, without the menu
    screen_stale(), made_again();

    // The window: no size keeps the old one, minimised shows nothing, a surface without a size takes the window's
    win_w = 0, screen_stale();
    CHECK(!made_again()), win_w = 1920;
    minimized = 1;
    CHECK(!screen_usable()), minimized = 0;
    extent_fixed = 0, win_h = 1080;
    CHECK(made_again() == 1 && screen.size.width == 1920 && screen.size.height == 1080);

    resized_meanwhile = 1, screen_stale();                // during the build, on the window's thread
    CHECK(made_again() == 1 && made_again() == 1 && !made_again());

    // Acquire
    CHECK(screen_acquire(ready, &i) && i == 1 && !made_again());
    answer[0] = VK_SUBOPTIMAL_KHR, answers = 1;
    CHECK(screen_acquire(ready, &i) && made_again() == 1);
    answer[0] = VK_ERROR_OUT_OF_DATE_KHR, answers = 1, creates = 0;
    CHECK(screen_acquire(ready, &i) && creates == 1 && !made_again());
    answer[0] = answer[1] = VK_ERROR_OUT_OF_DATE_KHR, answers = 2, creates = 0;
    CHECK(!screen_acquire(ready, &i) && creates == 1 && !answers && made_again() == 1);
    answer[0] = VK_ERROR_OUT_OF_DATE_KHR, answers = 1, fail_create = 1;
    CHECK(!screen_acquire(ready, &i)), sound();
    CHECK(made_again() == 1);
    answer[0] = VK_TIMEOUT, answers = 1;
    CHECK(!screen_acquire(ready, &i) && !made_again());
    screen_result(VK_SUCCESS), screen_result(VK_ERROR_DEVICE_LOST);
    CHECK(!made_again());
    screen_result(VK_ERROR_OUT_OF_DATE_KHR);
    CHECK(made_again() == 1);

    // Exclusive fullscreen: held, lost on Alt+Tab, asked for again when the window is back
    ctx.has_nv_reflex = 1;
    full = GFX_FS_EXCLUSIVE, screen_settings_changed();
    CHECK(made_again() == 1 && monitor_of && last_exclusive && last_latency && gfx_window_fullscreen_mode() == GFX_FS_EXCLUSIVE);
    screen_stale();
    CHECK(made_again() == 1 && monitor_of);              // given back on the old one, taken on the new
    focused = 0, messages++;
    answer[0] = VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT, answers = 1, creates = 0;
    CHECK(screen_acquire(ready, &i) && creates == 1 && !last_exclusive && gfx_window_fullscreen_mode() == GFX_FS_BORDERLESS && !made_again());
    focused = 1, messages++;
    CHECK(made_again() == 1 && monitor_of && !made_again());
    focused = 0, messages++;                             // the driver says nothing: the focus alone gives it back
    CHECK(made_again() == 1 && !monitor_of && !last_exclusive && !made_again());
    take_works = 0, focused = 1, messages++;             // refused: a plain one, and no second try before the next change
    CHECK(made_again() == 2 && !monitor_of && !last_exclusive && !last.oldSwapchain && !made_again());
    screen_stale(), chained = 0;
    CHECK(made_again() == 1 && !chained);
    full = GFX_FS_BORDERLESS, screen_settings_changed(), made_again();
    CHECK(gfx_window_fullscreen_mode() == GFX_FS_BORDERLESS && !chained);
    take_works = 1, full = GFX_FS_EXCLUSIVE, screen_settings_changed();
    CHECK(made_again() == 1 && monitor_of);
    fail_create = 1, screen_stale(), *said = 0;
    CHECK(made_again() == 2 && !last.oldSwapchain && strstr(said, "no swapchain for exclusive"));
    no_chain = 1, messages++;                            // not possible here: like borderless, unless the system does it
    CHECK(made_again() == 1 && gfx_window_fullscreen_mode() == GFX_FS_BORDERLESS);
    os_exclusive = 1, screen_stale(), made_again();
    CHECK(gfx_window_fullscreen_mode() == GFX_FS_EXCLUSIVE);
    no_chain = 0, screen_stale(), made_again();
    CHECK(monitor_of);
    screen_close(), sound();
    CHECK(!chains && !monitor_of && !screen_usable());
    puts("swapchain: formats, modes, images, failures, acquire and exclusive fullscreen passed");
    return 0;
}
