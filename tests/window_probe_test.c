// Test of runtime/gfx_window_probe.c: a pretended window, swapchain and clock, which the probe has to pass when they work and to
// fail for each way in which they do not. Nothing opens on the screen.
//   window_probe_test [<fault>]
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gfx.h"
#include "host.h"
#include "gfx_wsys.h"
#include "platform/platform.h"
#include "ui/menu.h"
#include "vk.h"
#define printf probe_said   // what the probe prints is looked at
static int probe_said(const char *f, ...);
#ifndef PROBE_SRC
#define PROBE_SRC "gfx_window_probe.c"
#endif
#include PROBE_SRC
#undef printf

#define CHECK(c, ...) ((c) ? (void)0 : (printf("line %d: ", __LINE__), printf(__VA_ARGS__), printf("\n%s", said), exit(1)))
static char said[1 << 16];
static int probe_said(const char *f, ...) {
    va_list a;
    va_start(a, f);
    const size_t n = strlen(said);
    const int r = vsnprintf(said + n, sizeof said - n, f, a);
    va_end(a);
    return r;
}
static VkCtx ctx = {.device = (VkDevice)(uintptr_t)0x100};
VkCtx *vk_ctx(void);
#include "fake_vulkan.h"
static void fake_dispatched(uint32_t x, uint32_t y, uint32_t z) { (void)x, (void)y, (void)z; }

enum { GOOD, BGRA, FONT, DEVICE, FORMAT, NOT_SHOWN, CHANNELS, ONE_PIXEL, LAST_PIXEL, BARS, ALPHA, STALE, FOCUS_STAYS, FOCUS_LOST, FOCUS_TWICE, ESC, CLICK, ACTIVATE, TITLE, RETURN, NO_SIZE, OLD_SIZE,
       NO_BORDERLESS, STAYS_FULL, SLOW, FAST, STOPPED, INVALID, NO_IMAGE, NO_POOL, NO_FENCE, NO_BUFFER, SUBMIT, WAIT, NO_EXCLUSIVE, NO_TITLE, OLD_MODE_SIZE, FAULTS };
static int fault;

// ---- the window
static int win_w = 640, win_h = 480, chain_w = 640, chain_h = 480, mode, wish, focused = 1, released, menu, capture, hdr = 1, deep = 1, listed = 1, started, down;
static unsigned told;
static uint64_t clock_ns, wish_at;
static volatile int32_t *counter;
void vk_hdr_off(void) { hdr = 0; }
int menu_font_check(void) { return fault != FONT; }
int menu_is_open(void) { return menu; }
void menu_toggle(void) { menu ^= 1; }
void gfx_window_start(void) { started = 1; }
VkCtx *vk_ctx(void) { return fault == DEVICE || !started ? NULL : &ctx; }
unsigned gfx_window_focus_messages(void) { return told; }
int gfx_window_focused(void) { return focused; }
void wsys_probe_focus(int in) {
    if (fault == FOCUS_STAYS && !in) { told++; return; }
    told += 1 + (fault == FOCUS_TWICE), focused = in && fault != FOCUS_LOST;
    if (in && fault != RETURN) released = 0;
}
void wsys_probe_escape(void) { released = fault != ESC, menu = 1; }
int wsys_probe_click(int where) {
    if (where == 2) { if (fault == NO_TITLE) return 0; released = fault != TITLE; return 1; }
    released = where == 0 ? fault == CLICK : fault == ACTIVATE;
    return 1;
}
int input_cursor_released(void) { return released; }
void wsys_client_size(int *w, int *h) { *w = win_w, *h = win_h; }
static void size(int w, int h) { win_w = w, win_h = h; if (fault != OLD_SIZE && (fault != OLD_MODE_SIZE || !mode)) chain_w = w, chain_h = h; }
void gfx_window_resize(int w, int h) { if (fault != NO_SIZE) size(w, h); }
void cfg_set(const char *n, const char *v) {
    if (!strcmp(n, "TOTK_COLOR_OUTPUT_DEPTH")) { deep = strcmp(v, "8bit"); return; }
    if (!strcmp(n, "TOTK_MODS_OVERLAY")) { listed = strcmp(v, "0"); return; }
    CHECK(!strcmp(n, "TOTK_FULLSCREEN"), "sets %s", n); wish = !strcmp(v, "exclusive") ? 2 : atoi(v), wish_at = clock_ns + 100000000;
}
int gfx_window_fullscreen_mode(void) { return mode; }
static void window_thread(void) {
    if (!wish_at || clock_ns < wish_at) return;
    wish_at = 0, mode = wish;
    if (mode == 2 && fault == NO_EXCLUSIVE) mode = 1;
    if (mode == 1 && fault == NO_BORDERLESS) mode = 0;
    if (!mode && fault == STAYS_FULL) mode = 1;
    size(mode ? 1000 : 1280, mode ? 500 : 720);
}
static void ticks(void) { if (counter && fault != STOPPED) *counter = (int32_t)(clock_ns * (fault == SLOW ? 59 : fault == FAST ? 61 : 60) / 1000000000); }
uint64_t plat_now_ns(void) { clock_ns += 1000, ticks(); return clock_ns; }
void plat_sleep_ms(uint32_t ms) { clock_ns += ms * 1000000ull, ticks(), window_thread(); }
void gfx_vsync_bind_counter(volatile int32_t *c) { counter = c; }

// ---- Vulkan, beyond what fake_vulkan.h has
static float colour[4];
static int recording, submitted;
#define DROP(name, Handle, k) VKAPI_ATTR void VKAPI_CALL name(VkDevice d, Handle h, const VkAllocationCallbacks *cb) { (void)d, (void)cb; fake_drop(h, k); }
VKAPI_ATTR VkResult VKAPI_CALL vkCreateCommandPool(VkDevice d, const VkCommandPoolCreateInfo *i, const VkAllocationCallbacks *cb, VkCommandPool *o) { (void)d, (void)cb; CHECK(i->flags & VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, "pool"); if (fault == NO_POOL) return VK_ERROR_OUT_OF_HOST_MEMORY; *o = (VkCommandPool)(uintptr_t)fake_new('C', 0, 0); return VK_SUCCESS; }
DROP(vkDestroyCommandPool, VkCommandPool, 'C')
VKAPI_ATTR VkResult VKAPI_CALL vkCreateFence(VkDevice d, const VkFenceCreateInfo *i, const VkAllocationCallbacks *cb, VkFence *o) { (void)d, (void)cb; CHECK(!i->flags, "fence"); if (fault == NO_FENCE) return VK_ERROR_OUT_OF_HOST_MEMORY; *o = (VkFence)(uintptr_t)fake_new('F', 0, 0); return VK_SUCCESS; }
DROP(vkDestroyFence, VkFence, 'F')
VKAPI_ATTR VkResult VKAPI_CALL vkAllocateCommandBuffers(VkDevice d, const VkCommandBufferAllocateInfo *i, VkCommandBuffer *o) { (void)d; fake_id(i->commandPool, 'C'); *o = (VkCommandBuffer)(uintptr_t)0x9000; return fault == NO_BUFFER ? VK_ERROR_OUT_OF_HOST_MEMORY : VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkResetCommandBuffer(VkCommandBuffer cb, VkCommandBufferResetFlags f) { (void)cb, (void)f; CHECK(!submitted, "reset while the GPU runs it"); return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkBeginCommandBuffer(VkCommandBuffer cb, const VkCommandBufferBeginInfo *i) { (void)cb, (void)i; recording = 1; return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkEndCommandBuffer(VkCommandBuffer cb) { (void)cb; CHECK(recording--, "end"); return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkCmdClearColorImage(VkCommandBuffer cb, VkImage img, VkImageLayout l, const VkClearColorValue *c, uint32_t n, const VkImageSubresourceRange *r) {
    (void)cb;
    CHECK(recording && n == 1 && r->levelCount == 1 && r->layerCount == 1, "clear");
    fake_use(img, l, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, 1), memcpy(colour, c->float32, 16);
}
VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit2(VkQueue q, uint32_t n, const VkSubmitInfo2 *i, VkFence f) { (void)q; CHECK(queue_locked && n == 1 && i->commandBufferInfoCount == 1 && !recording, "submit"); fake_id(f, 'F'); submitted = 1; return fault == SUBMIT ? VK_ERROR_DEVICE_LOST : VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkWaitForFences(VkDevice d, uint32_t n, const VkFence *f, VkBool32 all, uint64_t ns) { (void)d, (void)n, (void)f, (void)all, (void)ns; submitted = submitted == 1 ? 2 : submitted; return fault == WAIT ? VK_TIMEOUT : VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkResetFences(VkDevice d, uint32_t n, const VkFence *f) { (void)d, (void)n, (void)f; CHECK(submitted == 2, "a fence in use"); submitted = 0; return VK_SUCCESS; }

// ---- the present
static uint8_t screen[1280 * 720 * 4];
static int shown;
void gfx_fit_rect(int cw, int ch, int dw, int dh, int o[4]) {
    const int wide = (int64_t)dw * ch > (int64_t)dh * cw;
    o[2] = wide ? dh * cw / ch : dw, o[3] = wide ? dh : dw * ch / cw, o[0] = (dw - o[2]) / 2, o[1] = (dh - o[3]) / 2;
}
void vk_present_capture(int on) { capture = on; }
void vk_present_image(VkImage img, VkImageLayout l, VkFormat f, int w, int h, const int crop[4]) {
    CHECK(!hdr && !deep && !listed && capture && !submitted && f == VK_FORMAT_R8G8B8A8_UNORM && w == 640 && h == 360 && !crop && !menu, "the present");
    fake_use(img, l, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT, 0);
    static uint8_t was[4];
    uint8_t c[4];
    for (int i = 0; i < 4; i++) c[i] = (uint8_t)(colour[i] * 255 + 0.5f);
    if (fault == STALE && shown == 200) memcpy(c, was, 4);
    memcpy(was, c, 4);
    if ((fault == BGRA) != (fault == CHANNELS)) { const uint8_t t = c[0]; c[0] = c[2], c[2] = t; }
    if (fault == ALPHA) c[3] = 254;
    int at[4];
    gfx_fit_rect(w, h, chain_w, chain_h, at);
    for (int y = 0; y < chain_h; y++) for (int x = 0; x < chain_w; x++) {
        const int in = x >= at[0] && x < at[0] + at[2] && y >= at[1] && y < at[1] + at[3];
        static const uint8_t black[4] = {0, 0, 0, 255};
        memcpy(screen + 4 * (y * chain_w + x), in || fault == BARS ? c : black, 4);
    }
    if (fault == ONE_PIXEL && shown == 299) screen[4 * (240 * chain_w + 639) + 1] ^= 1;
    if (fault == LAST_PIXEL && shown == 3) screen[4 * chain_w * chain_h - 2] = 1;
    shown++;
}
int vk_present_captured(const uint8_t **px, int *w, int *h, VkFormat *f) {
    *px = screen, *w = chain_w, *h = chain_h, *f = fault == BGRA ? VK_FORMAT_B8G8R8A8_UNORM : fault == FORMAT ? VK_FORMAT_A2B10G10R10_UNORM_PACK32 : VK_FORMAT_R8G8B8A8_UNORM;
    return !(fault == NOT_SHOWN && shown == 250);
}
void vk_mem_shutdown(void) { CHECK(!capture && fake_live == 0, "%d things are left", fake_live); down = 1; }
void vk_shutdown(void) { CHECK(down == 1, "the order of the end"); down = 2; }
long vk_validation_errors_total(void) { return fault == INVALID ? 3 : 0; }
void vk_validation_summary(char out[64], long errors) { snprintf(out, 64, "%ld validation errors", errors); }

int main(int n, char **v) {
    static const char *const want[FAULTS] = {
        [GOOD] = "passed (300 frames, 0 validation errors, vsync 60.0 Hz)", [BGRA] = "passed (", [NO_EXCLUSIVE] = "passed (", [NO_TITLE] = "passed (", [FONT] = "font check", [DEVICE] = "no Vulkan device", [FORMAT] = "pixels differ", [NOT_SHOWN] = "pixels differ",
        [CHANNELS] = "pixels differ", [ONE_PIXEL] = "pixels differ", [LAST_PIXEL] = "pixels differ", [BARS] = "pixels differ", [ALPHA] = "pixels differ", [STALE] = "pixels differ", [FOCUS_STAYS] = "(focus)",
        [FOCUS_LOST] = "(focus)", [FOCUS_TWICE] = "(focus)", [ESC] = "(cursor release)", [CLICK] = "(cursor release)", [ACTIVATE] = "(cursor release)", [TITLE] = "(cursor release)", [RETURN] = "(cursor release)",
        [NO_SIZE] = "passed (", [OLD_MODE_SIZE] = "(window mode)", [OLD_SIZE] = "(swapchain size after resize)", [NO_BORDERLESS] = "(window mode)", [STAYS_FULL] = "(window mode)", [SLOW] = "(vsync rate)", [FAST] = "(vsync rate)", [STOPPED] = "(vsync rate)",
        [INVALID] = "(3 validation errors)", [NO_IMAGE] = "(source image)", [NO_POOL] = "(source image)", [NO_FENCE] = "(source image)", [NO_BUFFER] = "(source image)", [SUBMIT] = "pixels differ", [WAIT] = "pixels differ"};
    fault = n > 1 ? atoi(v[1]) : 0;
    fake_fail = fault == NO_IMAGE ? 1 : 0;
    const int r = probe_window(), good = fault == GOOD || fault == BGRA || fault == NO_EXCLUSIVE || fault == NO_TITLE || fault == NO_SIZE;   // a desktop may refuse a size
    CHECK(r == !good && strstr(said, want[fault]) && good == !strstr(said, "FAILED"), "fault %d: returns %d", fault, r);
    CHECK(!good || (down == 2 && shown == 300 + 10 + 200), "%d pictures", shown);
}
