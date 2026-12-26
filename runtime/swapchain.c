#include "swapchain.h"
#include "cfg.h"
#include "gfx.h"
#include "gfx_wsys.h"
#include "host.h"
#include "platform/platform.h"
#include "ui/menu.h"
#include "vk_color_grade.h"
#include "vk_fg.h"
#include "vk_scene.h"
#include <stdlib.h>
#include <string.h>

Screen screen;
static VkSurfaceKHR surface;
static int stale;                            // atomic

// Exclusive fullscreen exists only while the swapchain holds the monitor. Once refused or lost (Alt+Tab) every present
// on such a swapchain fails, so a plain one replaces it, the borderless picture, and the monitor is not asked for again
// before the window's focus or the setting changes.
static enum { FREE, HELD, REFUSED } monitor;
static unsigned focus_seen;                  // gfx_window_focus_messages() when the swapchain was built
static int32_t shown_as = -1;                // atomic: GFX_FS_* in effect

// The settings a swapchain is built from; a change of any of them needs a new one.
typedef struct { char mode[16], depth[16]; int fullscreen, pair; } Settings;
static Settings built;

int gfx_window_fullscreen_mode(void) { return __atomic_load_n(&shown_as, __ATOMIC_ACQUIRE); }
void screen_stale(void) { __atomic_store_n(&stale, 1, __ATOMIC_RELEASE); }

static Settings settings_now(void) {
    Settings s = {.fullscreen = gfx_cfg_fullscreen(), .pair = vk_fg_engine() != VK_FG_OFF};
    strncpy(s.mode, cfg_value("TOTK_VK_PRESENT"), sizeof s.mode - 1);
    strncpy(s.depth, cfg_value("TOTK_COLOR_OUTPUT_DEPTH"), sizeof s.depth - 1);
    return s;
}

void screen_settings_changed(void) {
    const Settings now = settings_now();
    if (now.fullscreen != built.fullscreen && monitor == REFUSED) monitor = FREE;
    const int depth = !screen.hdr && strcmp(now.depth, built.depth);   // the depth setting is about SDR
    if (depth || strcmp(now.mode, built.mode) || now.fullscreen != built.fullscreen || now.pair != built.pair) screen_stale();
}

// ---- present mode
static const struct { const char *name; VkPresentModeKHR mode; } modes[] = {
    {"fifo", VK_PRESENT_MODE_FIFO_KHR},                  // first: every surface has it, so it is what a missing one becomes
    {"mailbox", VK_PRESENT_MODE_MAILBOX_KHR},
    {"immediate", VK_PRESENT_MODE_IMMEDIATE_KHR},
    {"adaptive", VK_PRESENT_MODE_FIFO_RELAXED_KHR},      // a frame that comes late is shown at once instead of a refresh later
};
static const char *mode_name = "";                       // atomic: of the swapchain there is

const char *gfx_window_present_mode(void) { return __atomic_load_n(&mode_name, __ATOMIC_ACQUIRE); }
int vk_present_is_immediate(void) { return !strcmp(gfx_window_present_mode(), "immediate"); }

static int choose_mode(const char *wanted) {             // an index into modes
    int want = 0;
    for (int i = 0; i < (int)(sizeof modes / sizeof *modes); i++) if (!strcmp(wanted, modes[i].name)) want = i;
    uint32_t n = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(vk_ctx()->phys, surface, &n, NULL);
    VkPresentModeKHR *has = n ? malloc(n * sizeof *has) : NULL;
    if (has && vkGetPhysicalDeviceSurfacePresentModesKHR(vk_ctx()->phys, surface, &n, has) < 0) n = 0;
    int got = 0;
    for (uint32_t i = 0; has && i < n; i++) if (has[i] == modes[want].mode) got = want;
    free(has);
    return got;
}

// ---- format
typedef enum { SDR, SDR10, HDR } Kind;

// HDR10 or 10-bit SDR when set and offered. Otherwise 8 bits without an sRGB encode: the game's bytes are shown as they
// are.
static int choose_format(VkSurfaceFormatKHR *out, Kind *kind) {
    uint32_t n = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(vk_ctx()->phys, surface, &n, NULL);
    VkSurfaceFormatKHR *has = n ? malloc(n * sizeof *has) : NULL;
    if (has && vkGetPhysicalDeviceSurfaceFormatsKHR(vk_ctx()->phys, surface, &n, has) < 0) n = 0;
    if (!has || !n) { free(has); return 0; }
    vk_scene_audit_swapchain_formats(has, n);
    *out = has[0];
    *kind = vk_hdr_surface_format(has, n, out) ? HDR : vk_color_sdr10_surface_format(has, n, out) ? SDR10 : SDR;
    if (*kind == SDR) {
        static const VkFormat plain[] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B8G8R8A8_UNORM};   // the later one wins
        for (int p = 0; p < 2; p++)
            for (uint32_t i = 0; i < n; i++)
                if (has[i].format == plain[p] && has[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) *out = has[i];
    }
    free(has);
    return 1;
}

// ---- making and dropping one
static void drop(void) {   // the queue is idle
    VkCtx *c = vk_ctx();
    low_latency_swapchain(VK_NULL_HANDLE);
    // The monitor goes back first: a swapchain that is gone, or replaced, cannot be named for it any more
    if (monitor == HELD) wsys_fs_exclusive(c->device, screen.sc, 0), monitor = FREE;
    for (uint32_t i = 0; i < screen.count; i++) {
        vkDestroySemaphore(c->device, screen.at[i].drawn, NULL);
        if (screen.at[i].view) vkDestroyImageView(c->device, screen.at[i].view, NULL);
    }
    memset(screen.at, 0, sizeof screen.at);
    screen.count = 0;
    if (screen.sc) vkDestroySwapchainKHR(c->device, screen.sc, NULL);
    screen.sc = VK_NULL_HANDLE;
    __atomic_store_n(&mode_name, "", __ATOMIC_RELEASE);
}

// screen.count grows with each image that is complete, so drop() clears up after a failure in the middle.
static int take_images(void) {
    VkCtx *c = vk_ctx();
    VkImage image[SCREEN_IMAGES];
    uint32_t n = SCREEN_IMAGES;            // the driver may make more than were asked for, and any of them can come up
    const VkResult r = vkGetSwapchainImagesKHR(c->device, screen.sc, &n, image);
    if (r != VK_SUCCESS || !n) {
        rt_log("gfx: the swapchain's images cannot be had (%d, room for %d)", (int)r, SCREEN_IMAGES);
        return 0;
    }
    for (; screen.count < n; screen.count++) {
        const uint32_t i = screen.count;
        const VkSemaphoreCreateInfo plain = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VkSemaphore drawn;
        const VkResult s = vkCreateSemaphore(c->device, &plain, NULL, &drawn);
        if (s != VK_SUCCESS) {
            rt_log("gfx: no semaphore for swapchain image %u of %u (%d)", i + 1, n, (int)s);
            return 0;
        }
        const VkImageViewCreateInfo whole = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image[i], .viewType = VK_IMAGE_VIEW_TYPE_2D,
                                             .format = screen.format, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        VkImageView view;
        if (vkCreateImageView(c->device, &whole, NULL, &view) != VK_SUCCESS) view = VK_NULL_HANDLE;   // then without the menu
        screen.at[i].image = image[i], screen.at[i].view = view, screen.at[i].drawn = drawn;
    }
    return 1;
}

// A create retires the swapchain it replaces even when it fails, so whatever comes of it the old one is dropped.
static VkResult make(VkSwapchainCreateInfoKHR *want, const void *next) {
    VkSwapchainKHR made = VK_NULL_HANDLE;
    want->pNext = next, want->oldSwapchain = screen.sc;
    const VkResult r = vkCreateSwapchainKHR(vk_ctx()->device, want, NULL, &made);
    drop();
    if (r == VK_SUCCESS) screen.sc = made;
    return r;
}

static int build(void) {
    VkCtx *c = vk_ctx();
    VkSurfaceCapabilitiesKHR can;
    VkSurfaceFormatKHR format;
    Kind kind;
    if (!surface || vkGetPhysicalDeviceSurfaceCapabilitiesKHR(c->phys, surface, &can) != VK_SUCCESS) return 0;
    VkExtent2D size = can.currentExtent;
    if (size.width == UINT32_MAX) {        // the swapchain decides the size: the window's own
        int w = 0, h = 0;
        wsys_client_size(&w, &h);
        size = (VkExtent2D){(uint32_t)w, (uint32_t)h};
    }
    if (!size.width || !size.height || !choose_format(&format, &kind)) return 0;

    const Settings s = settings_now();
    const int mode = choose_mode(s.mode);
    // One more than the driver needs, so an acquire does not wait for the display. Frame generation holds two at once.
    uint32_t images = can.minImageCount + 1 + (s.pair ? 1 : 0);
    if (can.maxImageCount && images > can.maxImageCount) images = can.maxImageCount;
    if (gfx_window_focus_messages() != focus_seen && monitor == REFUSED) monitor = FREE;
    focus_seen = gfx_window_focus_messages();

    const VkSwapchainLatencyCreateInfoNV latency = {.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_LATENCY_CREATE_INFO_NV, .latencyModeEnable = VK_TRUE};
    const void *const plain = c->has_nv_reflex ? &latency : NULL;
    uint64_t room[16];                     // of the window system's structures
    const void *exclusive = plain;         // the same as plain: not wanted, or not possible
    if (s.fullscreen == GFX_FS_EXCLUSIVE && gfx_window_focused() && monitor != REFUSED)
        exclusive = wsys_swapchain_pnext(room, sizeof room, size, (void *)plain);

    VkSwapchainCreateInfoKHR want = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, .surface = surface, .minImageCount = images,
        .imageFormat = format.format, .imageColorSpace = format.colorSpace, .imageExtent = size, .imageArrayLayers = 1,
        .imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE, .preTransform = can.currentTransform,
        .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, .presentMode = modes[mode].mode, .clipped = VK_TRUE};
    vk_queue_lock();
    vkDeviceWaitIdle(c->device);
    if (monitor == HELD) wsys_fs_exclusive(c->device, screen.sc, 0), monitor = FREE;
    VkResult r = make(&want, exclusive);
    if (exclusive != plain) {
        if (r == VK_SUCCESS && wsys_fs_exclusive(c->device, screen.sc, 1)) monitor = HELD;
        else {
            if (r != VK_SUCCESS) rt_log("gfx: no swapchain for exclusive fullscreen (%d), the window stays borderless", (int)r);
            drop();                        // before the next create: one surface has one swapchain in use
            monitor = REFUSED;
            r = make(&want, plain);
        }
    }
    if (r != VK_SUCCESS) rt_log("gfx: vkCreateSwapchainKHR failed (%d)", (int)r);
    screen.format = format.format, screen.size = size, screen.hdr = kind == HDR;
    if (r != VK_SUCCESS || !take_images()) {
        drop();
        vk_queue_unlock();
        return 0;
    }
    built = s;
    vk_hdr_set_active(kind == HDR);
    vk_color_sdr10_set_active(kind == SDR10);
    if (kind == HDR) vk_hdr_metadata(screen.sc, 1);
    vk_queue_unlock();

    const int borderless = s.fullscreen == GFX_FS_EXCLUSIVE && monitor != HELD && !wsys_exclusive_shown();
    __atomic_store_n(&shown_as, borderless ? GFX_FS_BORDERLESS : s.fullscreen, __ATOMIC_RELEASE);
    __atomic_store_n(&mode_name, modes[mode].name, __ATOMIC_RELEASE);
    static int mode_said = -1;
    if (mode_said != mode) rt_log("gfx: present mode %s (TOTK_VK_PRESENT=%s)", modes[mode_said = mode].name, s.mode);
    static uint32_t images_said;
    if (s.pair && images_said != screen.count)
        rt_log("gfx: swapchain of %u images (minimum %u; one more for frame generation's pair)", images_said = screen.count, can.minImageCount);
    low_latency_swapchain(screen.sc);
    return 1;
}

// The mark goes before the surface is read: a resize meanwhile sets it again. The window system may switch to fullscreen
// on its own thread during the build, and no driver reports that as out of date.
int screen_rebuild(void) {
    present_waiting_images();
    __atomic_store_n(&stale, 0, __ATOMIC_SEQ_CST);
    if (build()) return 1;
    screen_stale();
    return 0;
}

int screen_usable(void) {
    // Alt+Tab takes the monitor away without a word from the driver
    if (gfx_window_focus_messages() != focus_seen && gfx_cfg_fullscreen() == GFX_FS_EXCLUSIVE && (monitor == HELD || gfx_window_focused()))
        screen_stale();
    if (wsys_minimized()) return 0;
    if (!screen.sc || __atomic_load_n(&stale, __ATOMIC_ACQUIRE)) screen_rebuild();
    return screen.sc != VK_NULL_HANDLE;
}

void screen_result(VkResult r) {
    if (r == VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT) {
        rt_log("gfx: exclusive fullscreen lost, the window stays borderless until it is in front again");
        monitor = REFUSED;
    } else if (r != VK_ERROR_OUT_OF_DATE_KHR && r != VK_SUBOPTIMAL_KHR) return;
    screen_stale();
}

int screen_acquire(VkSemaphore ready, uint32_t *image) {
    VkResult r = VK_NOT_READY;
    for (int again = 0; again < 2; again++) {
        r = vkAcquireNextImageKHR(vk_ctx()->device, screen.sc, 1000000000ull, ready, VK_NULL_HANDLE, image);
        vk_device_fault_report(r);
        screen_result(r);
        if (r != VK_ERROR_OUT_OF_DATE_KHR && r != VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT) break;
        if (again || !screen_rebuild()) break;
    }
    return r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR;   // otherwise lost or not in time: this frame is not shown
}

void screen_open(VkSurfaceKHR s) { surface = s; }

void screen_close(void) {
    drop();
    surface = VK_NULL_HANDLE;
}
