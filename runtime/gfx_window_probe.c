// --probe-window: the window as the player gets it. Opens it and shows pictures of one colour through vk_present_image, each of
// which has to come out of the swapchain exactly; then with made-up events the focus and the release of the mouse, another
// size, the window modes, and the pace of the 60 Hz clock. TOTK_VK_VALIDATION=1 counts Vulkan's complaints too.
#include <stdio.h>

#include "cfg.h"
#include "gfx.h"
#include "gfx_wsys.h"
#include "input.h"
#include "platform/platform.h"
#include "ui/menu.h"
#include "vk.h"
#include "vk_own.h"

enum { PICTURE_W = 640, PICTURE_H = 360, FRAMES = 300 };

static struct { OwnImage picture; VkCommandPool pool; VkCommandBuffer cb; VkFence fence; int shown, w, h; } S;   // w, h: of the last picture on screen

static int source_make(void) {
    const VkCtx *c = vk_ctx();
    const VkCommandPoolCreateInfo pool = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = c->gfx_family};
    const VkFenceCreateInfo fence = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    // sampled only because a view has to be good for something
    if (!own_image(&S.picture, PICTURE_W, PICTURE_H, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT) ||
        vkCreateCommandPool(c->device, &pool, NULL, &S.pool) != VK_SUCCESS || vkCreateFence(c->device, &fence, NULL, &S.fence) != VK_SUCCESS) return 0;
    const VkCommandBufferAllocateInfo cb = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = S.pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    return vkAllocateCommandBuffers(c->device, &cb, &S.cb) == VK_SUCCESS;
}

static void source_free(void) {
    vkDestroyFence(vk_ctx()->device, S.fence, NULL);
    vkDestroyCommandPool(vk_ctx()->device, S.pool, NULL);
    own_image_free(&S.picture);
}

// The picture in one colour, waited for, so that the present finds it finished.
static int paint(const uint8_t rgb[3]) {
    enum { COPY = VK_PIPELINE_STAGE_2_TRANSFER_BIT, SRC = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, DST = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL };
    const VkCtx *c = vk_ctx();
    const VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    const VkClearColorValue colour = {.float32 = {(float)rgb[0] / 255, (float)rgb[1] / 255, (float)rgb[2] / 255, 1}};
    const VkImageSubresourceRange all = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vkResetCommandBuffer(S.cb, 0) != VK_SUCCESS || vkBeginCommandBuffer(S.cb, &begin) != VK_SUCCESS) return 0;
    own_image_barrier(S.cb, S.picture.img, S.shown ? SRC : VK_IMAGE_LAYOUT_UNDEFINED, DST, COPY, S.shown ? VK_ACCESS_2_TRANSFER_READ_BIT : 0, COPY, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    vkCmdClearColorImage(S.cb, S.picture.img, DST, &colour, 1, &all);
    own_image_barrier(S.cb, S.picture.img, DST, SRC, COPY, VK_ACCESS_2_TRANSFER_WRITE_BIT, COPY, VK_ACCESS_2_TRANSFER_READ_BIT);
    if (vkEndCommandBuffer(S.cb) != VK_SUCCESS) return 0;
    const VkCommandBufferSubmitInfo cb = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = S.cb};
    const VkSubmitInfo2 submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2, .commandBufferInfoCount = 1, .pCommandBufferInfos = &cb};
    vk_queue_lock();
    const VkResult r = vkQueueSubmit2(c->gfx_queue, 1, &submit, S.fence);
    vk_queue_unlock();
    return r == VK_SUCCESS && vkWaitForFences(c->device, 1, &S.fence, VK_TRUE, 5000000000ull) == VK_SUCCESS && vkResetFences(c->device, 1, &S.fence) == VK_SUCCESS;
}

// Shows n pictures, each of another colour, and reads every pixel of the screen's: the colour where the picture is, black
// beside it when the window has another shape.
static int show(int n) {
    for (; n; n--, S.shown++) {
        const uint8_t rgb[3] = {(uint8_t)(S.shown * 7), (uint8_t)(S.shown * 13 + 40), (uint8_t)(S.shown * 29 + 90)};
        const uint8_t *px;
        VkFormat f;
        int at[4];
        if (!paint(rgb)) return printf("probe-window: cannot paint picture %d\n", S.shown), 0;
        vk_present_image(S.picture.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_FORMAT_R8G8B8A8_UNORM, PICTURE_W, PICTURE_H, NULL);
        if (!vk_present_captured(&px, &S.w, &S.h, &f)) return printf("probe-window: picture %d was not shown\n", S.shown), 0;
        const int bgra = f == VK_FORMAT_B8G8R8A8_UNORM;
        if (!bgra && f != VK_FORMAT_R8G8B8A8_UNORM) return printf("probe-window: the swapchain's format is %d, not RGBA or BGRA in 8 bits\n", (int)f), 0;
        gfx_fit_rect(PICTURE_W, PICTURE_H, S.w, S.h, at);
        for (int y = 0; y < S.h; y++)
            for (int x = 0; x < S.w; x++, px += 4) {
                const int in = x >= at[0] && x < at[0] + at[2] && y >= at[1] && y < at[1] + at[3];
                const uint8_t r = in ? rgb[0] : 0, g = in ? rgb[1] : 0, b = in ? rgb[2] : 0;
                if (px[bgra ? 2 : 0] == r && px[1] == g && px[bgra ? 0 : 2] == b && px[3] == 255) continue;
                return printf("probe-window: picture %d has %02x %02x %02x %02x at %d, %d of %dx%d, not the colour %02x %02x %02x\n", S.shown, px[bgra ? 2 : 0], px[1], px[bgra ? 0 : 2], px[3], x, y, S.w, S.h, r, g, b), 0;
            }
    }
    return 1;
}

// ---- the checks: each NULL, or what is wrong
static const char *pictures(void) {
    if (!show(FRAMES)) return "presented pixels differ";
    printf("probe-window: %d presents, readback %dx%d exact\n", FRAMES, S.w, S.h);
    return NULL;
}

static const char *focus(void) {
    const unsigned before = gfx_window_focus_messages();
    wsys_probe_focus(0);
    const int out = gfx_window_focused();
    wsys_probe_focus(1);
    const int in = gfx_window_focused();
    const unsigned told = gfx_window_focus_messages() - before;
    printf("probe-window: focus off=%d on=%d, the game was told %u times\n", out, in, told);
    return out || !in || told != 2 ? "focus" : NULL;
}

// Esc lets the mouse go, a click into the window takes it back, one on the title bar (where the system tells) lets it go, and
// coming back to the window takes it again. What is looked at is the wish, as the window may not be in front here.
static const char *mouse(void) {
    wsys_probe_escape();
    const int esc = input_cursor_released();
    wsys_probe_click(0);
    const int click = input_cursor_released();
    wsys_probe_click(1);
    const int activated = input_cursor_released();
    const int title = wsys_probe_click(2) ? input_cursor_released() : 1;
    wsys_probe_focus(0), wsys_probe_focus(1);
    const int back = input_cursor_released();
    if (menu_is_open()) menu_toggle();   // Esc opened it; the pictures to come are read without
    printf("probe-window: the mouse is free after Esc=%d click=%d activation=%d title bar=%d return=%d\n", esc, click, activated, title, back);
    return !esc || click || activated || !title || back ? "cursor release" : NULL;
}

static int fills_window(void) {
    int w = 0, h = 0;
    wsys_client_size(&w, &h);
    if (w != S.w || h != S.h) printf("probe-window: readback %dx%d, client area %dx%d\n", S.w, S.h, w, h);
    return w == S.w && h == S.h;
}

static const char *resize(void) {
    gfx_window_resize(1280, 720);
    if (!show(10)) return "presents after resize";
    if (!fills_window()) return "swapchain size after resize";
    printf("probe-window: resized to %dx%d, presents still exact\n", S.w, S.h);
    return NULL;
}

// Exclusive fullscreen is the driver's to give, and only to a window in front: borderless will do in its place.
static const char *modes(void) {
    static const char *const name[] = {"windowed", "borderless", "exclusive"};
    static const struct { const char *set; int mode; } step[] = {{"1", GFX_FS_BORDERLESS}, {"exclusive", GFX_FS_EXCLUSIVE}, {"1", GFX_FS_BORDERLESS}, {"exclusive", GFX_FS_EXCLUSIVE}, {"0", GFX_FS_WINDOWED}};
    for (size_t i = 0; i < sizeof step / sizeof *step; i++) {
        cfg_set("TOTK_FULLSCREEN", step[i].set);
        for (int k = 0; k < 40; k++, plat_sleep_ms(10)) if (!show(1)) return "presents after a window mode change";   // the window's thread takes the setting meanwhile
        const int got = gfx_window_fullscreen_mode();
        printf("probe-window: fullscreen = %s runs %s at %dx%d\n", step[i].set, got >= 0 && got < 3 ? name[got] : "?", S.w, S.h);
        if (!fills_window() || (got != step[i].mode && (step[i].mode != GFX_FS_EXCLUSIVE || got != GFX_FS_BORDERLESS))) return "window mode";
    }
    return NULL;
}

static uint64_t next_tick(volatile const int32_t *ticks, int32_t *n) {   // when it came
    const uint64_t give_up = plat_now_ns() + 1000000000ull;
    for (const int32_t was = *ticks; (*n = *ticks) == was && plat_now_ns() < give_up;) plat_sleep_ms(1);
    return plat_now_ns();
}

static const char *clock_rate(double *hz) {
    static volatile int32_t ticks;
    int32_t first, last;
    gfx_vsync_bind_counter(&ticks);
    const uint64_t from = next_tick(&ticks, &first);
    plat_sleep_ms(5000);
    const uint64_t to = next_tick(&ticks, &last);
    *hz = (double)(last - first) * 1e9 / (double)(to - from);
    printf("probe-window: vsync %d ticks in %.3f s = %.3f Hz\n", last - first, (double)(to - from) / 1e9, *hz);
    return *hz < 59.7 || *hz > 60.3 ? "vsync rate" : NULL;
}

static int failed(const char *what) { return printf("probe-window: FAILED (%s)\n", what), 1; }

int probe_window(void) {
    // The pictures are read in 8 bits, and the list of mods at the start would lie over them.
    vk_hdr_off();
    cfg_set("TOTK_COLOR_OUTPUT_DEPTH", "8bit");
    cfg_set("TOTK_MODS_OVERLAY", "0");
    if (!menu_font_check()) return failed("the menu's font check takes a damaged font or refuses a good one");
    gfx_window_start();
    if (!vk_ctx()) return failed("no Vulkan device");
    if (!source_make()) return failed("source image");
    static const char *(*const checks[])(void) = {pictures, focus, mouse, resize, modes};
    vk_present_capture(1);
    for (size_t i = 0; i < sizeof checks / sizeof *checks; i++) {
        const char *wrong = checks[i]();
        if (wrong) return failed(wrong);
    }
    vk_present_capture(0);
    double hz;
    const char *wrong = clock_rate(&hz);
    if (wrong) return failed(wrong);
    source_free();
    vk_mem_shutdown();
    vk_shutdown();
    char validation[64];
    const long errors = vk_validation_errors_total();
    vk_validation_summary(validation, errors);
    if (errors) return failed(validation);
    printf("probe-window: passed (%d frames, %s, vsync %.1f Hz)\n", FRAMES, validation, hz);
    return 0;
}
