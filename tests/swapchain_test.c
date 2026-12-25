// The game's window pictures (the swapchain code of runtime/gfx_present.c) with a pretended graphics driver that keeps
// the rules of Vulkan and fails when it likes. swapchain_test.py puts the code under test in the place of the line CODE.
//
// Every run is a window with its own list of formats, modes and limits. It is resized, minimised, put in front and back,
// its settings change, and calls fail at random; the frames go on. The driver stops the test when the code uses
// something that is destroyed, takes a picture of a retired swapchain, hands a retired one in again, destroys what a
// queue may still use, or leaves something behind. After every rebuild the test looks at what the code says it has.
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define VK_NO_PROTOTYPES   // the test has the functions
#include <vulkan/vulkan.h>

enum { GFX_FS_WINDOWED, GFX_FS_BORDERLESS, GFX_FS_EXCLUSIVE, VK_FG_OFF = 0 };
typedef struct { VkDevice device; VkPhysicalDevice phys; VkQueue gfx_queue; int has_nv_reflex, has_amd_antilag; void *vma; } VkCtx;
typedef void *VmaAllocation;

static uint64_t seed;
static int step;
static char story[12][160];
static int told;
static void tell(const char *format, ...) {
    va_list args;
    va_start(args, format);
    vsnprintf(story[told++ % 12], sizeof *story, format, args);
    va_end(args);
}
static void wrong(const char *format, ...) {
    printf("window %llu, step %d: ", (unsigned long long)seed, step);
    va_list args;
    va_start(args, format);
    vprintf(format, args);
    va_end(args);
    for (int i = told > 12 ? told - 12 : 0; i < told; i++) printf("\n    %s", story[i % 12]);
    printf("\n");
    fflush(stdout);
    exit(1);
}
#define MUST(ok, ...) do { if (!(ok)) wrong(__VA_ARGS__); } while (0)

static uint64_t dice;
static unsigned roll(unsigned n) {   // 0 .. n - 1
    dice ^= dice << 13, dice ^= dice >> 7, dice ^= dice << 17;
    return (unsigned)((dice * 0x2545F4914F6CDD1Dull >> 33) % n);
}
static int trouble;                  // calls may fail
static int unlucky(unsigned n) { return trouble && !roll(n); }

// ---- the window system and the rest of the runtime
static struct { int w, h, minimised, focused, fullscreen; unsigned focus_messages; const char *mode; int generator, hdr, ten_bit; } window;
static int driver_gives_exclusive, shown_exclusive;
static int queue_locked, idle;
static char no_such_mode[16];
static VkCtx context;
static volatile int32_t g_dirty;
static int32_t plat_xchg32(volatile int32_t *at, int32_t v) { int32_t old = *at; *at = v; return old; }
static VkCtx *vk_ctx(void) { return &context; }
static const char *cfg_value(const char *name) { MUST(!strcmp(name, "TOTK_VK_PRESENT"), "asks for %s", name); return window.mode; }
static void rt_log(const char *format, ...) {
    char text[300];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof text, format, args);
    va_end(args);
    tell("log: %.140s", text);
}
static void wsys_client_size(int *w, int *h) { *w = window.w, *h = window.h; }
static int gfx_cfg_fullscreen(void) { return window.fullscreen; }
static int gfx_window_focused(void) { return window.focused; }
static unsigned gfx_window_focus_messages(void) { return window.focus_messages; }
static int wsys_exclusive_shown(void) { return shown_exclusive; }
static int vk_fg_engine(void) { return window.generator; }
static void vk_queue_lock(void) { MUST(!queue_locked, "locks the queue twice"); queue_locked = 1, idle = 0; }
static void vk_queue_unlock(void) { MUST(queue_locked, "unlocks a free queue"); queue_locked = 0; }
static void vk_device_fault_report(VkResult r) { (void)r; }
static void vk_reflex_marker(int what, uint64_t id);
static void latency_note(VkCtx *c, uint64_t id) { (void)c, (void)id; }
static void vk_antilag_present(uint64_t frame) { (void)frame; }
static int captures_freed, reflex_applied;
static void free_capture(void) { captures_freed++; }
static int g_reflex_mode;
static void reflex_apply_locked(void) { MUST(g_reflex_mode == -1, "keeps the low latency mode of the old swapchain"); g_reflex_mode = 1, reflex_applied++; }
static void vk_scene_audit_swapchain_formats(const VkSurfaceFormatKHR *f, uint32_t n) { (void)f, (void)n; }
static int hdr_active = -1, ten_active = -1;
static VkSwapchainKHR hdr_told;
static void vk_hdr_set_active(int on) { hdr_active = on; }
static void vk_color_sdr10_set_active(int on) { ten_active = on; }
static void vk_hdr_metadata(VkSwapchainKHR chain, int fresh) { hdr_told = fresh ? chain : hdr_told; }
static int with_format(const VkSurfaceFormatKHR *f, uint32_t n, VkFormat format, VkColorSpaceKHR space, VkSurfaceFormatKHR *out) {
    for (uint32_t i = 0; i < n; i++)
        if (f[i].format == format && f[i].colorSpace == space) return *out = f[i], 1;
    return 0;
}
static int vk_hdr_surface_format(const VkSurfaceFormatKHR *f, uint32_t n, VkSurfaceFormatKHR *out) {
    return window.hdr && with_format(f, n, VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT, out);
}
static int vk_color_sdr10_surface_format(const VkSurfaceFormatKHR *f, uint32_t n, VkSurfaceFormatKHR *out) {
    return window.ten_bit && with_format(f, n, VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, out);
}

// ---- the driver. A handle is a number that is never given out twice
enum { MANY = 64, CHAIN = 1, IMAGE, VIEW, SEMAPHORE };
typedef struct {
    uint64_t handle;
    int kind, retired, exclusive;
    uint64_t of;                     // the swapchain of an image, the image of a view
    VkSwapchainCreateInfoKHR made;
    uint32_t images, taken, waiting; // pictures; bits of those the game holds
    uint64_t last_id;
    unsigned focus;                  // the focus message it was made after
} Thing;
static Thing things[4096];
static int thing_count;
static uint64_t next_handle = 100;
static VkSurfaceFormatKHR formats[80];
static uint32_t format_count, mode_count;
static VkPresentModeKHR modes[40];
static VkSurfaceCapabilitiesKHR caps;

static Thing *find(uint64_t handle, int kind, const char *use) {
    for (int i = 0; i < thing_count; i++)
        if (things[i].handle == handle && things[i].kind == kind) return &things[i];
    wrong("%s: %llu is destroyed or was never made", use, (unsigned long long)handle);
    return NULL;
}
static Thing *make(int kind, uint64_t of) {
    MUST(thing_count < 4096, "leaves thousands of things behind");
    Thing *t = &things[thing_count++];
    *t = (Thing){.handle = ++next_handle, .kind = kind, .of = of};
    return t;
}
static void drop(Thing *t) { *t = things[--thing_count]; }
static int count(int kind) {
    int n = 0;
    for (int i = 0; i < thing_count; i++) n += things[i].kind == kind;
    return n;
}
static Thing *live_chain(void) {
    for (int i = 0; i < thing_count; i++)
        if (things[i].kind == CHAIN && !things[i].retired) return &things[i];
    return NULL;
}

static VkResult vkGetPhysicalDeviceSurfaceCapabilitiesKHR(VkPhysicalDevice p, VkSurfaceKHR s, VkSurfaceCapabilitiesKHR *out) {
    (void)p, (void)s;
    *out = caps;
    if (!unlucky(20)) return VK_SUCCESS;
    memset(out, 0x5A, sizeof *out);          // undefined after a failure
    return VK_ERROR_SURFACE_LOST_KHR;
}
#define LIST(from, total) do { \
    if (!out) { *n = total; return VK_SUCCESS; } \
    uint32_t room = *n; \
    *n = room < total ? room : total; \
    memcpy(out, from, *n * sizeof *out); \
    return *n < total ? VK_INCOMPLETE : VK_SUCCESS; } while (0)
static VkResult vkGetPhysicalDeviceSurfaceFormatsKHR(VkPhysicalDevice p, VkSurfaceKHR s, uint32_t *n, VkSurfaceFormatKHR *out) {
    (void)p, (void)s;
    LIST(formats, format_count);
}
static VkResult vkGetPhysicalDeviceSurfacePresentModesKHR(VkPhysicalDevice p, VkSurfaceKHR s, uint32_t *n, VkPresentModeKHR *out) {
    (void)p, (void)s;
    LIST(modes, mode_count);
}
static VkResult vkDeviceWaitIdle(VkDevice d) { (void)d; idle = 1; return VK_SUCCESS; }

static unsigned refused_at;          // the focus message after which the monitor was refused or lost, 0: not
static int asks_exclusive(const void *next) {
    for (const VkBaseInStructure *b = next; b; b = b->pNext)
        if (b->sType == VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_INFO_EXT) return 1;
    return 0;
}
static VkBaseInStructure for_exclusive = {VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_INFO_EXT, NULL};
static void *wsys_swapchain_pnext(void *room, size_t size, VkExtent2D ext, void *next) {
    MUST(size >= sizeof(VkBaseInStructure) && ext.width, "no room or size for the window system's part");
    *(VkBaseInStructure *)room = (VkBaseInStructure){VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_INFO_EXT, next};
    return room;
}
static int wsys_fs_exclusive(VkDevice d, VkSwapchainKHR chain, int take) {
    (void)d;
    Thing *t = find((uint64_t)chain, CHAIN, take ? "takes the monitor" : "gives the monitor back");
    MUST(!t->retired, "a retired swapchain %s the monitor", take ? "takes" : "gives back");
    MUST(asks_exclusive(&t->made) || !take, "takes the monitor with a swapchain that was not made for it");
    MUST(take != t->exclusive, "takes the monitor twice, or gives back what it does not hold");
    if (take && !driver_gives_exclusive) return refused_at = window.focus_messages, 0;
    tell(take ? "takes the monitor" : "gives the monitor back");
    t->exclusive = take;
    return 1;
}

static VkResult vkCreateSwapchainKHR(VkDevice d, const VkSwapchainCreateInfoKHR *info, const void *a, VkSwapchainKHR *out) {
    (void)d, (void)a;
    MUST(queue_locked && idle, "makes a swapchain while the queue works");
    MUST(info->imageExtent.width && info->imageExtent.height, "makes a swapchain without a size");
    int low_latency = 0;
    for (const VkBaseInStructure *b = info->pNext; b; b = b->pNext) low_latency |= b->sType == VK_STRUCTURE_TYPE_SWAPCHAIN_LATENCY_CREATE_INFO_NV;
    MUST(low_latency == context.has_nv_reflex, "low latency is %s for the swapchain", low_latency ? "asked" : "not asked");
    Thing *living = live_chain();
    if (info->oldSwapchain) {
        Thing *old = find((uint64_t)info->oldSwapchain, CHAIN, "oldSwapchain");
        MUST(!old->retired, "hands in a retired swapchain as oldSwapchain");
        MUST(!old->exclusive, "replaces a swapchain that still holds the monitor");
        old->retired = 1;            // by the call, also when it fails
    } else {
        MUST(!living, "makes a second swapchain for the window");
    }
    MUST(info->minImageCount >= caps.minImageCount && (!caps.maxImageCount || info->minImageCount <= caps.maxImageCount),
         "asks for %u images of %u to %u", info->minImageCount, caps.minImageCount, caps.maxImageCount);
    if (unlucky(4)) {
        tell("a swapchain fails");
        if (asks_exclusive(info->pNext)) refused_at = window.focus_messages;
        *out = VK_NULL_HANDLE;
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }
    Thing *t = make(CHAIN, 0);
    t->made = *info, t->focus = window.focus_messages;
    t->made.pNext = NULL;
    if (asks_exclusive(info->pNext)) t->made.pNext = &for_exclusive;
    t->images = info->minImageCount + roll(3);
    if (unlucky(12)) t->images = MAX_IMAGES + 1 + roll(3);
    uint64_t chain = t->handle;
    for (uint32_t i = 0, n = t->images; i < n; i++) make(IMAGE, chain);
    *out = (VkSwapchainKHR)chain;
    tell("swapchain %llu, %ux%u", (unsigned long long)chain, info->imageExtent.width, info->imageExtent.height);
    return VK_SUCCESS;
}
static void vkDestroySwapchainKHR(VkDevice d, VkSwapchainKHR chain, const void *a) {
    (void)d, (void)a;
    MUST(idle && queue_locked, "destroys a swapchain while the queue works");
    Thing *t = find((uint64_t)chain, CHAIN, "destroys a swapchain");
    MUST(!t->exclusive, "destroys a swapchain that holds the monitor");
    MUST(!t->waiting, "destroys a swapchain with a picture that was never shown");
    drop(t);
    for (int i = 0; i < thing_count;)
        if (things[i].kind == IMAGE && things[i].of == (uint64_t)chain) drop(&things[i]);
        else i++;
}
static VkResult vkGetSwapchainImagesKHR(VkDevice d, VkSwapchainKHR chain, uint32_t *n, VkImage *out) {
    (void)d;
    Thing *t = find((uint64_t)chain, CHAIN, "asks for images");
    if (unlucky(15)) return VK_ERROR_OUT_OF_HOST_MEMORY;
    VkImage all[MANY];
    uint32_t total = 0;
    for (int i = 0; i < thing_count; i++)
        if (things[i].kind == IMAGE && things[i].of == t->handle) all[total++] = (VkImage)things[i].handle;
    LIST(all, total);
}
static VkResult vkCreateSemaphore(VkDevice d, const VkSemaphoreCreateInfo *info, const void *a, VkSemaphore *out) {
    (void)d, (void)a, (void)info;
    *out = (VkSemaphore)(uintptr_t)0xDEAD;   // undefined after a failure
    if (unlucky(40)) return VK_ERROR_OUT_OF_HOST_MEMORY;
    *out = (VkSemaphore)make(SEMAPHORE, 0)->handle;
    return VK_SUCCESS;
}
static void vkDestroySemaphore(VkDevice d, VkSemaphore s, const void *a) {
    (void)d, (void)a;
    MUST(idle && queue_locked, "destroys a semaphore while the queue works");
    drop(find((uint64_t)s, SEMAPHORE, "destroys a semaphore"));
}
static VkResult vkCreateImageView(VkDevice d, const VkImageViewCreateInfo *info, const void *a, VkImageView *out) {
    (void)d, (void)a;
    Thing *image = find((uint64_t)info->image, IMAGE, "a view");
    MUST(info->format == find(image->of, CHAIN, "a view's swapchain")->made.imageFormat, "a view of another format");
    *out = (VkImageView)(uintptr_t)0xDEAD;
    if (unlucky(40)) return VK_ERROR_OUT_OF_HOST_MEMORY;
    *out = (VkImageView)make(VIEW, image->handle)->handle;
    return VK_SUCCESS;
}
static void vkDestroyImageView(VkDevice d, VkImageView v, const void *a) {
    (void)d, (void)a;
    Thing *t = find((uint64_t)v, VIEW, "destroys a view");
    find(t->of, IMAGE, "destroys the view of an image that is gone");
    drop(t);
}

static VkResult vkQueuePresentKHR(VkQueue q, const VkPresentInfoKHR *info);

// ---- the code under test
CODE

// ---- frames
static uint64_t frame, last_id, marked[2];
static struct { uint32_t image; uint64_t frame; int generated; } expected[2];
static int expected_n;
static uint64_t shown;
static int stale;                    // the driver has said that the swapchain should be made anew
static void vk_reflex_marker(int what, uint64_t id) { marked[what - 4] = id; }

static VkResult vkQueuePresentKHR(VkQueue q, const VkPresentInfoKHR *info) {
    (void)q;
    MUST(queue_locked, "shows a picture without the queue");
    MUST(info->swapchainCount == 1 && info->waitSemaphoreCount == 1, "one picture, one semaphore");
    Thing *t = find((uint64_t)info->pSwapchains[0], CHAIN, "shows a picture");
    MUST(!t->retired, "shows a picture of a retired swapchain");
    uint32_t image = info->pImageIndices[0];
    MUST(expected_n && image == expected[0].image, "shows picture %u, the oldest is %u", image, expected_n ? expected[0].image : 99);
    MUST(info->pWaitSemaphores[0] == g_render_done[image], "waits for another picture's semaphore");
    find((uint64_t)info->pWaitSemaphores[0], SEMAPHORE, "waits for a semaphore");
    const VkPresentIdKHR *id = info->pNext;
    MUST(!id == (!context.has_nv_reflex || expected[0].generated), "the number of a frame is given wrongly");
    if (id) {
        MUST(id->sType == VK_STRUCTURE_TYPE_PRESENT_ID_KHR && id->pPresentIds[0] > t->last_id, "frame numbers must grow");
        // A picture that is no frame of the game has taken the next number: then the frame after it is one behind
        MUST(expected[0].frame <= last_id || id->pPresentIds[0] == expected[0].frame, "frame %llu goes out as %llu",
             (unsigned long long)expected[0].frame, (unsigned long long)id->pPresentIds[0]);
        MUST(marked[0] == id->pPresentIds[0], "no mark before the frame");
        t->last_id = last_id = id->pPresentIds[0];
    }
    t->waiting &= ~(1u << image), t->taken &= ~(1u << image);
    expected[0] = expected[1], expected_n--;
    shown++;
    if (t->exclusive && unlucky(6)) {
        t->exclusive = 0, stale = 1, refused_at = t->focus;
        return VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT;
    }
    VkResult r = unlucky(12) ? VK_ERROR_OUT_OF_DATE_KHR : unlucky(12) ? VK_SUBOPTIMAL_KHR : VK_SUCCESS;
    stale |= r != VK_SUCCESS;
    return r;
}

static int same_name(const char *a, const char *b) { return !strcmp(a, b); }

// After a rebuild that succeeded: what the code says of its swapchain is what the driver made
static void look(void) {
    Thing *t = live_chain();
    MUST(t && (uint64_t)g_sc == t->handle && count(CHAIN) == 1, "%d swapchains, the live one is not used", count(CHAIN));
    const VkSwapchainCreateInfoKHR *made = &t->made;
    MUST(g_sc_n == t->images && count(SEMAPHORE) == (int)g_sc_n, "%u images, says %u, %d semaphores", t->images, g_sc_n, count(SEMAPHORE));
    int views = 0;
    for (uint32_t i = 0; i < g_sc_n; i++) {
        find((uint64_t)g_sc_img[i], IMAGE, "an image");
        find((uint64_t)g_render_done[i], SEMAPHORE, "a semaphore");
        for (uint32_t k = 0; k < i; k++) MUST(g_sc_img[k] != g_sc_img[i], "one image twice");
        if (!g_sc_view[i]) continue;
        MUST(find((uint64_t)g_sc_view[i], VIEW, "a view")->of == (uint64_t)g_sc_img[i], "a view of another image");
        views++;
    }
    MUST(count(VIEW) == views, "%d views, %d known", count(VIEW), views);
    // The size and the number of images
    VkExtent2D size = caps.currentExtent.width == UINT32_MAX ? (VkExtent2D){(uint32_t)window.w, (uint32_t)window.h} : caps.currentExtent;
    MUST(made->imageExtent.width == size.width && made->imageExtent.height == size.height, "a swapchain of the wrong size");
    MUST(g_sc_ext.width == size.width && g_sc_ext.height == size.height, "says another size");
    uint32_t want = caps.minImageCount + (window.generator ? 2 : 1);
    if (want > 8) want = caps.minImageCount > 8 ? caps.minImageCount : 8;
    if (caps.maxImageCount && want > caps.maxImageCount) want = caps.maxImageCount;
    MUST(made->minImageCount == want, "asks for %u images, should be %u", made->minImageCount, want);
    MUST(g_fg_images == (window.generator != 0), "says nothing of the extra image");
    // The format: HDR, else 10 bits, else 8 bits of blue first, else of red first, else what there is
    VkSurfaceFormatKHR f = formats[0], got = {made->imageFormat, made->imageColorSpace};
    int hdr = vk_hdr_surface_format(formats, format_count, &f), ten = !hdr && vk_color_sdr10_surface_format(formats, format_count, &f);
    if (!hdr && !ten && !with_format(formats, format_count, VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, &f))
        with_format(formats, format_count, VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, &f);
    MUST(got.format == f.format && got.colorSpace == f.colorSpace, "format %d of %d, should be %d of %d", got.format, got.colorSpace, f.format, f.colorSpace);
    MUST(g_sc_fmt == f.format && g_sc_hdr == hdr && hdr_active == hdr && ten_active == ten, "says another format");
    MUST(!hdr || hdr_told == g_sc, "the display is not told of the HDR picture");
    // The mode
    static const struct { const char *name; VkPresentModeKHR mode; } named[] = {{"mailbox", VK_PRESENT_MODE_MAILBOX_KHR},
        {"immediate", VK_PRESENT_MODE_IMMEDIATE_KHR}, {"adaptive", VK_PRESENT_MODE_FIFO_RELAXED_KHR}, {"fifo", VK_PRESENT_MODE_FIFO_KHR}};
    int k = 3;
    for (int i = 0; i < 3; i++)
        for (uint32_t m = 0; m < mode_count; m++)
            if (same_name(named[i].name, window.mode) && modes[m] == named[i].mode) k = i;
    MUST(made->presentMode == named[k].mode, "mode %d, should be %s", made->presentMode, named[k].name);
    MUST(same_name(gfx_window_present_mode(), named[k].name), "says mode %s, has %s", gfx_window_present_mode(), named[k].name);
    MUST(vk_present_is_immediate() == (named[k].mode == VK_PRESENT_MODE_IMMEDIATE_KHR), "immediate or not?");
    // Fullscreen
    MUST(g_fse_active == t->exclusive, "says %d of the monitor, the driver %d", g_fse_active, t->exclusive);
    MUST(!t->exclusive || (window.fullscreen == GFX_FS_EXCLUSIVE && window.focused), "holds the monitor behind other windows");
    MUST(!!asks_exclusive(made) == t->exclusive, "a swapchain for exclusive fullscreen without the monitor");
    int told_mode = window.fullscreen == GFX_FS_EXCLUSIVE && !t->exclusive && !shown_exclusive ? GFX_FS_BORDERLESS : window.fullscreen;
    MUST(g_fs_got == told_mode, "the menu shows window mode %d, should be %d", g_fs_got, told_mode);
}

static void nothing_left(const char *when) {
    MUST(!g_sc && !g_sc_n && !thing_count, "%s: %d things are left, g_sc %llu", when, thing_count, (unsigned long long)g_sc);
    MUST(same_name(gfx_window_present_mode(), ""), "%s: still says mode %s", when, gfx_window_present_mode());
    MUST(!g_fse_active, "%s: still says it holds the monitor", when);
}

static int rebuild(void) {
    int freed = captures_freed, applied = reflex_applied, waiting = expected_n;
    Thing *t = live_chain();
    uint64_t before = t ? t->handle : 0;
    int refused = refused_at == window.focus_messages;
    g_dirty = roll(2);
    int ok = create_swapchain();
    MUST(!queue_locked, "keeps the queue");
    MUST(!waiting || !expected_n || !before, "a picture is lost in a rebuild");
    if (ok) {
        stale = 0;
        look();
        MUST(captures_freed > freed && reflex_applied > applied, "keeps what belongs to the old swapchain");
        t = live_chain();
        MUST(t->handle != before, "says it made a swapchain");
        MUST(!refused || !t->exclusive, "asks again for a monitor it was refused");
        MUST(refused || t->exclusive || window.fullscreen != GFX_FS_EXCLUSIVE || !window.focused || !driver_gives_exclusive || trouble,
             "does not take the monitor");
    } else {
        MUST(g_dirty, "a failure without another try");
        t = live_chain();
        // Either the swapchain from before is untouched and in use, or everything is gone
        if (t) MUST(t->handle == before && (uint64_t)g_sc == before && g_sc_n == t->images, "a failure leaves half a swapchain");
        else nothing_left("after a failure");
    }
    return ok;
}

// What present_image does around the code under test
static void show(int pair) {
    if (pair != 2) flip_locked();
    if (pair != 2) MUST(!expected_n, "a picture was not shown");
    MUST(!stale || g_dirty, "the driver wants a new swapchain, nobody has noticed");
    if ((!g_sc || g_dirty) && !rebuild() && !g_sc) return;
    Thing *t = find((uint64_t)g_sc, CHAIN, "takes a picture");
    MUST(!t->retired, "takes a picture of a retired swapchain");
    if (unlucky(15)) {
        if (t->exclusive && roll(2)) {
            t->exclusive = 0, refused_at = t->focus;   // the system took it back
            exclusive_lost();
            MUST(!g_fse_active && g_dirty, "a lost monitor changes nothing");
        }
        if (!rebuild()) return;
        t = find((uint64_t)g_sc, CHAIN, "takes a picture");
    }
    if (pair == 2 && t->images < 2) return;
    uint32_t image;
    do image = roll(t->images); while (t->taken >> image & 1);
    t->taken |= 1u << image, t->waiting |= 1u << image;
    if (expected_n == 2) wrong("three pictures wait");
    uint64_t id = pair == 1 || !roll(20) ? 0 : ++frame;
    expected[expected_n].image = image, expected[expected_n].frame = id, expected[expected_n++].generated = pair == 1;
    g_flip_idx[g_flip_n] = image, g_flip_pid[g_flip_n] = id, g_flip_gen[g_flip_n] = pair == 1, g_flip_n++;
    if (roll(3)) flip_one();
}

static void new_window(void) {
    static const VkFormat f[] = {VK_FORMAT_B8G8R8A8_SRGB, VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_A2B10G10R10_UNORM_PACK32};
    static const VkColorSpaceKHR s[] = {VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, VK_COLOR_SPACE_HDR10_ST2084_EXT, VK_COLOR_SPACE_DISPLAY_P3_NONLINEAR_EXT};
    format_count = roll(8) ? 1 + roll(6) : 60 + roll(20);
    for (uint32_t i = 0; i < format_count; i++)
        formats[i] = i + 6 < format_count ? (VkSurfaceFormatKHR){f[0], s[2]} : (VkSurfaceFormatKHR){f[roll(5)], s[roll(3)]};
    static const VkPresentModeKHR m[] = {VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_FIFO_RELAXED_KHR};
    mode_count = 0;
    modes[mode_count++] = VK_PRESENT_MODE_FIFO_KHR;
    int odd = roll(6) ? 0 : 20;      // a driver with many of its own
    for (int i = 0; i < odd; i++) modes[mode_count++] = (VkPresentModeKHR)(1000361000 + i);
    for (int i = 0; i < 3; i++) if (roll(3)) modes[mode_count++] = m[i];
    uint32_t least = 1 + roll(roll(5) ? 4 : 9);
    caps = (VkSurfaceCapabilitiesKHR){.minImageCount = least, .maxImageCount = roll(2) ? 0 : least + roll(4), .currentTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR};
    context.has_nv_reflex = roll(2);
    driver_gives_exclusive = roll(4) != 0, shown_exclusive = !roll(5);
}

static void change(void) {
    static const char *const names[] = {"mailbox", "immediate", "adaptive", "fifo"};
    switch (roll(9)) {
    case 0: case 1: window.w = 1 + (int)roll(4000), window.h = 1 + (int)roll(2000); break;
    case 2: window.w = window.h = 0; break;                                                   // minimised
    case 3: window.focused = (int)roll(2), window.focus_messages++; break;
    case 4: window.fullscreen = (int)roll(3); break;
    case 5: window.mode = names[roll(4)]; break;
    case 6: window.generator = (int)roll(2); break;
    case 7: window.hdr = (int)roll(2), window.ten_bit = (int)roll(2); break;
    default: driver_gives_exclusive = roll(4) != 0;
    }
    caps.currentExtent = roll(2) ? (VkExtent2D){(uint32_t)window.w, (uint32_t)window.h} : (VkExtent2D){UINT32_MAX, UINT32_MAX};
    tell("window %dx%d, mode %s, fullscreen %d, focus %d", window.w, window.h, window.mode, window.fullscreen, window.focused);
    g_dirty = 1;
}

int main(int argc, char **argv) {
    uint64_t first = strtoull(argv[1], NULL, 10), windows = strtoull(argv[2], NULL, 10), built = 0;
    int steps = argc > 3 ? atoi(argv[3]) : 300;
    for (seed = first; seed < first + windows; seed++) {
        dice = seed * 0x9E3779B97F4A7C15ull | 1;
        told = 0, trouble = 0;
        window.mode = "mailbox", window.w = 1280, window.h = 720;
        window.focus_messages++;
        new_window();
        change();
        for (step = 0; step < steps; step++) {
            trouble = step % 60 < 40;   // then it goes well for a while: everything must come back
            if (!roll(8)) change();
            if (roll(4) || !window.generator) show(0);
            else show(1), show(2);
            if (step % 60 == 59) {
                if (!window.w) window.w = 640, window.h = 480;
                caps.currentExtent = (VkExtent2D){(uint32_t)window.w, (uint32_t)window.h};
                MUST(rebuild(), "no swapchain although nothing fails");
                show(0);
                flip_locked();
                MUST(!g_dirty && g_sc, "it does not settle");
                built++;
            }
        }
        trouble = 0;
        flip_locked();
        vk_queue_lock(), vkDeviceWaitIdle(0);
        destroy_swapchain_locked(&context);
        vk_queue_unlock();
        nothing_left("at the end");
        stale = 0;
    }
    MUST(shown > windows * 50 && built, "hardly a picture was shown: %llu", (unsigned long long)shown);
    MUST(shown == gfx_presents_shown(), "%llu pictures were shown, says %llu", (unsigned long long)shown, (unsigned long long)gfx_presents_shown());
    printf("%llu windows, %llu pictures shown: 0 wrong\n", (unsigned long long)windows, (unsigned long long)shown);
    return 0;
}
