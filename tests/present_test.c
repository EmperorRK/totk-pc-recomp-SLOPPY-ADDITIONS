// runtime/gfx_present.c with host_copy.c, frame_ring.c and present_pixels.c on a pretend device. An image holds what was
// drawn into it (which picture, scaled or not, menu, Inventory+), copies take effect when their fence is waited for,
// and every barrier, fence and semaphore is checked. `present_test` runs the cases, `present_test random <seed>` mixes
// presents, pairs, wishes and failures.
// Compile with a runtime file's flags: clang <flags> tests/present_test.c runtime/{gfx_present,host_copy,frame_ring,present_pixels}.c -o t
#include "cfg.h"
#include "coop_core.h"
#include "flight.h"
#include "frame_ring.h"
#include "gfx.h"
#include "gfx_wsys.h"
#include "host.h"
#include "host_copy.h"
#include "look_presets.h"
#include "outfit_card.h"
#include "problem_report.h"
#include "screenshot.h"
#include "shader_groups.h"
#include "swapchain.h"
#include "ui/menu.h"
#include "vk.h"
#include "vk_color_grade.h"
#include "vk_prof.h"
#include "vk_scale.h"
#include "vk_scene.h"
#include "world_tune.h"
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void failed(int line, const char *c) { printf("line %d: %s\n", line, c); fflush(stdout); _Exit(1); }
#define CHECK(c) ((c) ? (void)0 : failed(__LINE__, #c))
static uint64_t rs = 88172645463325252ull;
static uint32_t rnd(uint32_t n) { rs ^= rs << 13, rs ^= rs >> 7, rs ^= rs << 17; return (uint32_t)(rs >> 24) % n; }

// ---- the rest of the runtime, quiet
static char said[4096];
void rt_log(const char *f, ...) { va_list a; va_start(a, f); vsnprintf(said, sizeof said, f, a); va_end(a); }
static jmp_buf dead;
static int may_die;
void rt_fatal(const char *f, ...) { va_list a; va_start(a, f); vsnprintf(said, sizeof said, f, a); if (!may_die) puts(said); CHECK(may_die); longjmp(dead, 1); }
GfxStats gfx_counters;
static uint64_t now = 1;
uint64_t kern_now_ns(void) { return now += 1000; }
uint64_t plat_now_ns(void) { return now += 1000; }
static int depth[4], contended, waits_noted;   // of the locks: 0 queue, 1 present, 2 start; found by address
static PlatRMutex *known[4];
static int which(PlatRMutex *m) { for (int i = 0; i < 4; i++) { if (!known[i]) known[i] = m; if (known[i] == m) return i; } return 3; }
void plat_rmutex_lock(PlatRMutex *m) { depth[which(m)]++; }
int plat_rmutex_trylock(PlatRMutex *m) { if (contended) return 0; depth[which(m)]++; return 1; }
void plat_rmutex_unlock(PlatRMutex *m) { CHECK(depth[which(m)]-- > 0); }
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
static int rec_waits;
void rec_queue_wait(void) { rec_waits++; }
void vk_wait_note(int s, uint64_t ns) { CHECK(ns); waits_noted |= 1 << (s == VKW_QL_FINI); }
static const char *aspect = "fit";
const char *cfg_value(const char *k) { CHECK(!strcmp(k, "TOTK_ASPECT")); return aspect; }
static int flare, version;
int cfg_bool(const char *k) { return !strcmp(k, "TOTK_HIDE_LENS_FLARE") && flare; }
unsigned cfg_version(void) { return (unsigned)version; }
static int patch_on, patch_switches, followed, screens_told, windows_told;
int rt_patch_set(const char *n) { return strcmp(n, "hide_lens_flare") ? -1 : 4; }
int rt_patch_enabled(int s) { CHECK(s == 4); return patch_on; }
void rt_patch_switch(int s, int on) { CHECK(s == 4 && on != patch_on); patch_on = on, patch_switches++; }
void res_fov_live(void) {} void res_dynres_live(void) {} void world_tune_live(void) {} void shader_groups_tick(void) {} void look_auto_tick(void) {}
void gfx_window_apply_settings(void) { windows_told++; }
void screen_settings_changed(void) { screens_told++; }
void low_latency_follow(void) { followed++; }
void coop_view_shown(int w, int h, int cx, int cy, int cw, int ch, const int to[4], int sw, int sh) { (void)w, (void)h, (void)cx, (void)cy, (void)cw, (void)ch, (void)to, (void)sw, (void)sh; }
void gfx_vsync_start(void) {}
VkProfSpan vk_prof_present_begin(VkCommandBuffer cb, int s, VkProfScope p) { (void)cb, (void)s, (void)p; VkProfSpan v; memset(&v, 0, sizeof v); return v; }
void vk_prof_present_end(VkCommandBuffer cb, const VkProfSpan *s) { (void)cb, (void)s; }
void vk_prof_present_slot_begin(VkCommandBuffer cb, int s) { (void)cb, (void)s; }
void vk_crumb(VkCommandBuffer cb, int t, uint64_t v) { (void)cb, (void)t, (void)v; }
void vk_device_fault_report(VkResult r) { (void)r; }
static uint64_t issued = 100, fence_done;
uint64_t vk_sync_issued(void) { return issued; }
uint64_t vk_sync_fence_done(void) { return fence_done; }
void menu_vk_release(void) {} void vk_fsr_release(void) {} void vk_scale_release(void) {} void vk_color_release(void) {}
void vk_color_grade_release(void) {} void vk_hdr_release(void) {} void vk_contact_release(void) {} void vk_scene_release(void) {} void low_latency_release(void) {}
static void opaque(const uint8_t *i, uint8_t *o, size_t n, int h) { (void)h; memmove(o, i, n * 4); for (size_t k = 0; k < n; k++) o[4 * k + 3] = 255; }
void vk_hdr_to_srgb8(const uint8_t *i, uint8_t *o, size_t n, int h) { opaque(i, o, n, h); }
void vk_hdr_to_srgb8_fast(const uint8_t *i, uint8_t *o, size_t n, int h) { opaque(i, o, n, h); }
void vk_color_sdr10_to_srgb8(const uint8_t *i, uint8_t *o, size_t n, int h) { opaque(i, o, n, h); }

// ---- images: 1..9 the game's, 20 + i the window's, 50 the encoder's, from 100 those of vmaCreateImage
typedef struct { uint8_t pic, flags; } Seen;                  // what is to be seen; flags below
enum { MENU = 1, INVENTORY = 2, SHRUNK = 4, BARS = 8, SHADER = 16, ENCODED = 32 };
static struct { VkImageLayout layout; VkPipelineStageFlags2 stage; VkAccessFlags2 ready; Seen has; int live, w, h, bgra; } im[4000];
static struct { uint8_t *px; uint64_t bytes; int live, in_flight; } bufs[4000];
static int n_im = 100, n_buf, live_im, live_buf;
static int memory_fails;                                      // 1 for buffers, 2 for images, 3 buffers without a mapping
static struct { int buf; uint64_t at; int w, h; Seen s; int slot, bgra; } copy[64];   // recorded, and not there before their fence
static int copies, cur_slot, host_due;
static int in(VkImage i) { return (int)(uintptr_t)i; }
#define IMG(n) ((VkImage)(uintptr_t)(n))
static VkCtx ctx;
VkCtx *vk_ctx(void) { return &ctx; }
int vk_init(void) { return 1; }
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFormatProperties(VkPhysicalDevice p, VkFormat f, VkFormatProperties *o) { (void)p, (void)f; o->optimalTilingFeatures = VK_FORMAT_FEATURE_BLIT_DST_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT; }
VkResult vmaCreateBuffer(VmaAllocator a, const VkBufferCreateInfo *b, const VmaAllocationCreateInfo *c, VkBuffer *o, VmaAllocation *m, VmaAllocationInfo *i) {
    (void)a, (void)c;
    *o = (VkBuffer)(uintptr_t)3999;
    if (memory_fails == 1) return VK_ERROR_OUT_OF_HOST_MEMORY;
    CHECK(++n_buf < 4000), live_buf++;
    bufs[n_buf].px = calloc(1, b->size), bufs[n_buf].bytes = b->size, bufs[n_buf].live = 1;
    *o = (VkBuffer)(uintptr_t)n_buf, *m = (VmaAllocation)(uintptr_t)n_buf, i->pMappedData = memory_fails == 3 ? NULL : bufs[n_buf].px;
    return VK_SUCCESS;
}
void vmaDestroyBuffer(VmaAllocator a, VkBuffer b, VmaAllocation m) { (void)a, (void)m; const int k = (int)(uintptr_t)b; CHECK(bufs[k].live && !bufs[k].in_flight); bufs[k].live = 0, live_buf--, free(bufs[k].px); }
VkResult vmaCreateImage(VmaAllocator a, const VkImageCreateInfo *c, const VmaAllocationCreateInfo *w, VkImage *o, VmaAllocation *m, VmaAllocationInfo *i) {
    (void)a, (void)w, (void)i;
    *o = IMG(3999);
    if (memory_fails == 2) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    CHECK(++n_im < 4000), live_im++;
    im[n_im].live = 1, im[n_im].w = (int)c->extent.width, im[n_im].h = (int)c->extent.height, im[n_im].bgra = c->format == VK_FORMAT_B8G8R8A8_UNORM;
    *o = IMG(n_im), *m = (VmaAllocation)(uintptr_t)n_im;
    return VK_SUCCESS;
}
void vmaDestroyImage(VmaAllocator a, VkImage i, VmaAllocation m) { (void)a, (void)m; CHECK(im[in(i)].live); im[in(i)].live = 0, live_im--; }
VkResult vmaInvalidateAllocation(VmaAllocator a, VmaAllocation m, VkDeviceSize o, VkDeviceSize n) {
    (void)a;
    CHECK(bufs[(uintptr_t)m].live);
    for (int k = 0; k < copies; k++) CHECK(copy[k].buf != (int)(uintptr_t)m || (n != VK_WHOLE_SIZE && (copy[k].at < o || copy[k].at >= o + n)));
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier2(VkCommandBuffer cb, const VkDependencyInfo *d) {
    (void)cb;
    if (d->memoryBarrierCount) { CHECK(host_due && d->pMemoryBarriers->dstStageMask == VK_PIPELINE_STAGE_2_HOST_BIT), host_due = 0; return; }
    const VkImageMemoryBarrier2 *b = d->pImageMemoryBarriers;
    const int i = in(b->image);
    CHECK(d->imageMemoryBarrierCount == 1 && im[i].live);
    if (b->oldLayout == VK_IMAGE_LAYOUT_UNDEFINED) CHECK(i >= 20), im[i].has = (Seen){0};
    else CHECK(b->oldLayout == im[i].layout && (b->srcStageMask & im[i].stage || b->srcStageMask == VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT));
    if (b->oldLayout != VK_IMAGE_LAYOUT_UNDEFINED && im[i].ready & IMG_WRITES) CHECK(b->srcAccessMask & (im[i].ready | VK_ACCESS_2_MEMORY_WRITE_BIT));
    im[i].layout = b->newLayout, im[i].stage = b->dstStageMask, im[i].ready = b->dstAccessMask;
}
static void readable(int i, VkImageLayout l) { CHECK(im[i].live && im[i].layout == l && im[i].ready & VK_ACCESS_2_TRANSFER_READ_BIT && im[i].stage & VK_PIPELINE_STAGE_2_TRANSFER_BIT); }
static void writable(int i, VkImageLayout l) { CHECK(im[i].live && im[i].layout == l && l == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL && im[i].ready & VK_ACCESS_2_TRANSFER_WRITE_BIT); }
static int fit[4];
static void onto_window(int d, Seen s, const int to[4]) {
    CHECK((to[2] == (int)screen.size.width && to[3] == (int)screen.size.height) == !(im[d].has.flags & BARS));
    im[d].has.pic = s.pic, im[d].has.flags |= s.flags;
    memcpy(fit, to, sizeof fit);
}
VKAPI_ATTR void VKAPI_CALL vkCmdClearColorImage(VkCommandBuffer cb, VkImage i, VkImageLayout l, const VkClearColorValue *c, uint32_t n, const VkImageSubresourceRange *r) { (void)cb, (void)c, (void)n, (void)r; writable(in(i), l); im[in(i)].has.flags = BARS, im[in(i)].ready = 0; }
VKAPI_ATTR void VKAPI_CALL vkCmdBlitImage(VkCommandBuffer cb, VkImage s, VkImageLayout sl, VkImage d, VkImageLayout dl, uint32_t n, const VkImageBlit *r, VkFilter f) {
    (void)cb;
    CHECK(n == 1);
    readable(in(s), sl), writable(in(d), dl);
    const int sw = r->srcOffsets[1].x - r->srcOffsets[0].x, sh = r->srcOffsets[1].y - r->srcOffsets[0].y, dw = r->dstOffsets[1].x - r->dstOffsets[0].x, dh = r->dstOffsets[1].y - r->dstOffsets[0].y;
    CHECK(r->srcOffsets[0].x >= 0 && r->srcOffsets[0].y >= 0 && r->srcOffsets[1].x <= im[in(s)].w && r->srcOffsets[1].y <= im[in(s)].h && sw > 0 && sh > 0);
    CHECK(r->dstOffsets[1].x <= im[in(d)].w && r->dstOffsets[1].y <= im[in(d)].h && dw > 0 && dh > 0);
    CHECK(f == VK_FILTER_LINEAR || (sw == dw && sh == dh));
    if (in(d) < 50) { onto_window(in(d), im[in(s)].has, (int[4]){r->dstOffsets[0].x, r->dstOffsets[0].y, dw, dh}); if (sw != dw || sh != dh) im[in(d)].has.flags |= SHRUNK; }
    else im[in(d)].has = im[in(s)].has;
}
VKAPI_ATTR void VKAPI_CALL vkCmdCopyImageToBuffer(VkCommandBuffer cb, VkImage s, VkImageLayout l, VkBuffer b, uint32_t n, const VkBufferImageCopy *r) {
    (void)cb, (void)n;
    readable(in(s), l);
    CHECK(copies < 64 && !host_due && bufs[(uintptr_t)b].live && r->bufferOffset + 4ull * r->imageExtent.width * r->imageExtent.height <= bufs[(uintptr_t)b].bytes);
    copy[copies].buf = (int)(uintptr_t)b, copy[copies].at = r->bufferOffset, copy[copies].w = (int)r->imageExtent.width, copy[copies].h = (int)r->imageExtent.height;
    copy[copies].s = im[in(s)].has, copy[copies].bgra = im[in(s)].bgra, copy[copies++].slot = cur_slot, host_due = 1, bufs[(uintptr_t)b].in_flight++;
}
static int inside;                                            // the image a pass draws into, 0 none; 60 the menu's own in HDR
static int no_hdr_menu, composed;
VKAPI_ATTR void VKAPI_CALL vkCmdBeginRendering(VkCommandBuffer cb, const VkRenderingInfo *i) {
    (void)cb;
    inside = (int)(uintptr_t)i->pColorAttachments->imageView - 500;
    CHECK(inside == 60 ? screen.hdr && i->pColorAttachments->loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR : i->pColorAttachments->loadOp == VK_ATTACHMENT_LOAD_OP_LOAD);
    if (inside != 60) CHECK(im[inside].layout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL && im[inside].ready & VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
}
static uint8_t apart;
VKAPI_ATTR void VKAPI_CALL vkCmdEndRendering(VkCommandBuffer cb) { (void)cb; CHECK(inside), inside = 0; }
static void drew(int f) { CHECK(inside); if (inside == 60) apart = (uint8_t)f; else im[inside].has.flags |= f; }
VkImageView vk_hdr_ui_target(VkCommandBuffer cb, uint32_t w, uint32_t h) { (void)cb; CHECK(w == screen.size.width && h == screen.size.height); return no_hdr_menu ? VK_NULL_HANDLE : (VkImageView)(uintptr_t)560; }
void vk_hdr_ui_compose(VkCommandBuffer cb, VkImageView v, VkFormat f, uint32_t w, uint32_t h) { (void)cb, (void)f, (void)w, (void)h; const int i = (int)(uintptr_t)v - 500; CHECK(im[i].layout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL); im[i].has.flags |= apart, composed++; }
static int encodes, encoded_part[4];
static VkImage encode(VkImage s, const int c[4]) { if (!encodes) return VK_NULL_HANDLE; memcpy(encoded_part, c, sizeof encoded_part); im[50].live = 1, im[50].layout = VK_IMAGE_LAYOUT_GENERAL, im[50].stage = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, im[50].ready = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, im[50].has = im[in(s)].has, im[50].has.flags |= ENCODED, im[50].w = c[2], im[50].h = c[3]; return IMG(50); }
VkImage vk_hdr_encode(VkCommandBuffer cb, unsigned s, VkImage i, VkFormat f, const int c[4]) { (void)cb, (void)s, (void)f; CHECK(screen.hdr); return encode(i, c); }
VkImage vk_color_sdr10_encode(VkCommandBuffer cb, unsigned s, VkImage i, VkFormat f, const int c[4]) { (void)cb, (void)s, (void)f; CHECK(!screen.hdr); return encode(i, c); }
static int fsr, down;
static int by_shader(int on, VkImage s, int sw, int sh, const int c[4], VkImage d, const int to[4]) { CHECK(im[in(s)].layout == VK_IMAGE_LAYOUT_GENERAL && sw == im[in(s)].w && sh == im[in(s)].h && c[0] + c[2] <= sw && c[1] + c[3] <= sh); if (on) onto_window(in(d), (Seen){im[in(s)].has.pic, (uint8_t)(im[in(s)].has.flags | SHADER)}, to); return on; }
int vk_fsr_record(VkCommandBuffer cb, unsigned l, VkImage s, VkFormat f, int sw, int sh, const int c[4], VkImage d, const int to[4]) { (void)cb, (void)l, (void)f; return by_shader(fsr, s, sw, sh, c, d, to); }
int vk_scale_downscale(VkCommandBuffer cb, int l, VkImage s, VkFormat f, uint32_t sw, uint32_t sh, const int c[4], VkImage d, const int to[4], int hdr) { (void)cb, (void)l, (void)f; CHECK(hdr == screen.hdr && !fsr); return by_shader(down, s, (int)sw, (int)sh, c, d, to); }

// ---- the queue: two slots with a fence each, the window's images with a semaphore each
static struct { int signalled, running, acquired, number; } sl[3];     // slots 1 and 2
static int next_cb, next_fence, next_sem, submits, submit_fails, late, open_objects, resets;
VKAPI_ATTR VkResult VKAPI_CALL vkCreateCommandPool(VkDevice d, const VkCommandPoolCreateInfo *i, const VkAllocationCallbacks *a, VkCommandPool *o) { (void)d, (void)i, (void)a; *o = (VkCommandPool)(uintptr_t)1, open_objects++, next_cb = next_fence = next_sem = 0; return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkDestroyCommandPool(VkDevice d, VkCommandPool p, const VkAllocationCallbacks *a) { (void)d, (void)a, (void)p; open_objects--; }
VKAPI_ATTR VkResult VKAPI_CALL vkAllocateCommandBuffers(VkDevice d, const VkCommandBufferAllocateInfo *i, VkCommandBuffer *o) { (void)d; CHECK(i->commandBufferCount == 1); *o = (VkCommandBuffer)(uintptr_t)++next_cb; return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkCreateFence(VkDevice d, const VkFenceCreateInfo *i, const VkAllocationCallbacks *a, VkFence *o) { (void)d, (void)a; CHECK(i->flags & VK_FENCE_CREATE_SIGNALED_BIT); *o = (VkFence)(uintptr_t)++next_fence, sl[next_fence].signalled = 1, sl[next_fence].running = sl[next_fence].acquired = 0, open_objects++; return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkDestroyFence(VkDevice d, VkFence f, const VkAllocationCallbacks *a) { (void)d, (void)f, (void)a; open_objects--; }
VKAPI_ATTR VkResult VKAPI_CALL vkCreateSemaphore(VkDevice d, const VkSemaphoreCreateInfo *i, const VkAllocationCallbacks *a, VkSemaphore *o) { (void)d, (void)i, (void)a; *o = (VkSemaphore)(uintptr_t)(200 + ++next_sem), open_objects++; return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkDestroySemaphore(VkDevice d, VkSemaphore s, const VkAllocationCallbacks *a) { (void)d, (void)s, (void)a; open_objects--; }
VKAPI_ATTR void VKAPI_CALL vkDestroySurfaceKHR(VkInstance d, VkSurfaceKHR s, const VkAllocationCallbacks *a) { (void)d, (void)a; CHECK((uintptr_t)s == 77 && !screen.sc); open_objects--; }
static void through(int f) {                                  // what slot f submitted has run, and so has all before it
    if (sl[3 - f].running && sl[3 - f].number < sl[f].number) through(3 - f);
    for (int i = 0; i < copies; i++) {
        if (copy[i].slot != f) continue;
        uint8_t *p = bufs[copy[i].buf].px + copy[i].at;
        for (int k = 0; k < copy[i].w * copy[i].h; k++) p[4 * k + (copy[i].bgra ? 2 : 0)] = copy[i].s.pic, p[4 * k + 1] = copy[i].s.flags, p[4 * k + (copy[i].bgra ? 0 : 2)] = (uint8_t)(k % copy[i].w);
        bufs[copy[i].buf].in_flight--;
        copy[i--] = copy[--copies];
    }
    sl[f].running = 0, sl[f].signalled = 1;
}
VKAPI_ATTR VkResult VKAPI_CALL vkWaitForFences(VkDevice d, uint32_t n, const VkFence *f, VkBool32 all, uint64_t t) {
    (void)d, (void)n, (void)all;
    const int k = (int)(uintptr_t)*f;
    CHECK(t && (sl[k].running || sl[k].signalled));
    if (late < 0) return VK_ERROR_DEVICE_LOST;
    if (late && sl[k].running) { late--; return VK_TIMEOUT; }
    through(k);
    return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL vkGetFenceStatus(VkDevice d, VkFence f) { (void)d; return sl[(uintptr_t)f].signalled ? VK_SUCCESS : VK_NOT_READY; }
VKAPI_ATTR VkResult VKAPI_CALL vkDeviceWaitIdle(VkDevice d) { (void)d; CHECK(depth[1] || depth[0] || depth[2]); for (int i = 1; i < 3; i++) if (sl[i].running) through(i); return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkResetFences(VkDevice d, uint32_t n, const VkFence *f) { (void)d, (void)n; CHECK(sl[(uintptr_t)*f].signalled); sl[(uintptr_t)*f].signalled = 0, resets++; return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkResetCommandBuffer(VkCommandBuffer cb, VkCommandBufferResetFlags f) { (void)f; cur_slot = (int)(uintptr_t)cb; CHECK(!sl[cur_slot].running); return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkBeginCommandBuffer(VkCommandBuffer cb, const VkCommandBufferBeginInfo *i) { (void)cb, (void)i; return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkEndCommandBuffer(VkCommandBuffer cb) { (void)cb; CHECK(!host_due && !inside); return VK_SUCCESS; }
static int drawn[8];                                          // the window images' semaphores: signalled
VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit2(VkQueue q, uint32_t n, const VkSubmitInfo2 *s, VkFence f) {
    (void)q, (void)n;
    const int k = (int)(uintptr_t)f, img = (int)(uintptr_t)s->pSignalSemaphoreInfos->semaphore - 300;
    CHECK(!sl[k].signalled && !sl[k].running && sl[k].acquired && (int)(uintptr_t)s->pCommandBufferInfos->commandBuffer == k);
    CHECK((int)(uintptr_t)s->pWaitSemaphoreInfos->semaphore == 200 + k && s->pWaitSemaphoreInfos->stageMask == VK_PIPELINE_STAGE_2_TRANSFER_BIT && !drawn[img]);
    if (submit_fails) { submit_fails--; return VK_ERROR_OUT_OF_DEVICE_MEMORY; }
    sl[k].running = 1, sl[k].number = submits, sl[k].acquired = 0, drawn[img] = 1, submits++, issued++;
    return VK_SUCCESS;
}
static struct { int pic, flags, generated, image, id; } on_screen[8];   // the last few shown, newest first
static int shows;
static VkResult show_says;
static int begun_generated;
static uint64_t begun_frame;
VKAPI_ATTR VkResult VKAPI_CALL vkQueuePresentKHR(VkQueue q, const VkPresentInfoKHR *p) {
    (void)q;
    const int i = (int)*p->pImageIndices;
    CHECK(drawn[i] && (int)(uintptr_t)*p->pWaitSemaphores == 300 + i && im[20 + i].layout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    drawn[i] = 0;
    memmove(on_screen + 1, on_screen, sizeof on_screen - sizeof *on_screen);
    on_screen[0].pic = im[20 + i].has.pic, on_screen[0].flags = im[20 + i].has.flags, on_screen[0].generated = begun_generated, on_screen[0].image = i;
    const VkPresentIdKHR *id = p->pNext;
    CHECK(!id == !begun_frame && (!id || *id->pPresentIds == begun_frame));
    shows++;
    return show_says;
}
static uint64_t blit_frame;
uint64_t low_latency_blit_frame(void) { return blit_frame; }
uint64_t low_latency_present_begin(uint64_t f, int g) { begun_generated = g; return begun_frame = g ? 0 : f; }
void low_latency_present_end(uint64_t f, uint64_t id, int g) { (void)f; CHECK(id == begun_frame && g == begun_generated); }

// ---- the swapchain's part
Screen screen;
static int usable = 1, acquires = 1, rebuilds, told_result, metadata, last_image;
static void screen_make(int w, int h, VkFormat f, int hdr) {
    screen = (Screen){.sc = (VkSwapchainKHR)(uintptr_t)88, .format = f, .size = {(uint32_t)w, (uint32_t)h}, .hdr = hdr, .count = 4};
    memset(drawn, 0, sizeof drawn);
    for (int i = 0; i < 4; i++) screen.at[i].image = IMG(20 + i), screen.at[i].view = (VkImageView)(uintptr_t)(520 + i), screen.at[i].drawn = (VkSemaphore)(uintptr_t)(300 + i), im[20 + i].live = 1, im[20 + i].w = w, im[20 + i].h = h, im[20 + i].bgra = f == VK_FORMAT_B8G8R8A8_UNORM;
}
void screen_open(VkSurfaceKHR s) { CHECK((uintptr_t)s == 77); }
void screen_close(void) { screen = (Screen){0}; }
void screen_stale(void) {}
int screen_rebuild(void) { present_waiting_images(); rebuilds++; if (!screen.sc) screen_make(1280, 720, VK_FORMAT_R8G8B8A8_UNORM, 0); return 1; }
int screen_usable(void) { return usable; }
int screen_acquire(VkSemaphore s, uint32_t *image) {
    const int k = (int)(uintptr_t)s - 200;
    CHECK(sl[k].signalled && !sl[k].acquired);
    if (acquires < 0) { acquires = 1; return 0; }
    if (!acquires) return 0;
    do last_image = (last_image + 1) % 4; while (drawn[last_image]);
    sl[k].acquired = 1, *image = (uint32_t)last_image;
    return 1;
}
void screen_result(VkResult r) { told_result = (int)r; }
void vk_hdr_metadata(VkSwapchainKHR s, int fresh) { (void)s; CHECK(!fresh); metadata++; }
int wsys_open(void) { return 1; }
VkSurfaceKHR wsys_surface(VkInstance i) { (void)i; open_objects++; return (VkSurfaceKHR)(uintptr_t)77; }
void wsys_client_size(int *w, int *h) { *w = 1280, *h = 720; }
void wsys_resize(int w, int h) { screen_make(w, h, screen.format, screen.hdr); }
unsigned gfx_window_dpi(void) { return 96; }

// ---- the menu and the wishes
static int menu_on, inventory_on, layouts, wish_shot, wish_report, clean, full_size, card, video_due, seen_scaler;
static const char *hook;
int menu_overlay_frame(uint64_t f, const MenuTarget *t, const char **shot) { (void)f; layouts++, seen_scaler = t->scaler, *shot = hook; return menu_on; }
void menu_overlay_draw(VkCommandBuffer cb) { (void)cb; drew(MENU | (inventory_on ? INVENTORY : 0)); }
int menu_overlay_photo(void) { return inventory_on; }
void menu_overlay_photo_draw(VkCommandBuffer cb) { (void)cb; drew(INVENTORY); }
int screenshot_pending(char *p, size_t n) { if (!wish_shot) return 0; wish_shot = 0; snprintf(p, n, "shot.png"); return 1; }
int problem_report_shot_wanted(void) { const int w = wish_report; wish_report = 0; return w; }
int screenshot_clean(void) { return clean; }
int screenshot_full_size(void) { return full_size; }
int screenshot_card(void) { return card; }
static int crop_on;
int screenshot_crop(int w, int h, int o[4]) { if (!crop_on) return 0; o[0] = w / 4, o[1] = 0, o[2] = w / 2, o[3] = h; return 1; }
int outfit_card_rect(int w, int h, int o[4]) { o[0] = w / 3, o[1] = 0, o[2] = w / 3, o[3] = h; return 1; }
int problem_rec_due(uint64_t t) { (void)t; return video_due; }
typedef struct { int n, w, h, pic, flags, x; } File;           // x: the first column, of 256
static File player, hooked, report, carded;
static void took(File *f, const uint8_t *px, int w, int h) { for (int i = 0; i < w * h; i++) CHECK(px[4 * i] == px[0] && px[4 * i + 1] == px[1] && px[4 * i + 2] == (uint8_t)(px[2] + i % w) && px[4 * i + 3] == 255); f->n++, f->w = w, f->h = h, f->pic = px[0], f->flags = px[1], f->x = px[2]; }
int rt_write_png_try(const char *p, const uint8_t *px, uint32_t w, uint32_t h) { took(strcmp(p, "shot.png") ? &hooked : &player, px, (int)w, (int)h); return 1; }
int outfit_card_write(const char *p, const uint8_t *px, int w, int h) { (void)p; took(&carded, px, w, h); return 1; }
static int shot_answers, shot_ok;
void screenshot_saved(int ok, const char *p) { CHECK(!strcmp(p, "shot.png")); shot_answers++, shot_ok = ok; }
static int report_answers;
void problem_report_shot(uint8_t *px, int w, int h) { report_answers++; if (px) took(&report, px, w, h); free(px); }

static void game_image(int i, int w, int h, VkImageLayout l) {
    im[i].live = 1, im[i].w = w, im[i].h = h, im[i].layout = l, im[i].has = (Seen){(uint8_t)i, 0};
    im[i].stage = l == VK_IMAGE_LAYOUT_GENERAL ? VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT : VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    im[i].ready = l == VK_IMAGE_LAYOUT_GENERAL ? VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT : VK_ACCESS_2_TRANSFER_READ_BIT;
}
static void show(int i, int w, int h) { game_image(i, w, h, VK_IMAGE_LAYOUT_GENERAL); vk_present_image(IMG(i), VK_IMAGE_LAYOUT_GENERAL, VK_FORMAT_R8G8B8A8_UNORM, w, h, NULL); CHECK(!depth[0] && !depth[1] && !depth[2]); }
static void nothing_left(void) { gfx_window_release_vk(); CHECK(!live_im && !live_buf && !open_objects && !copies); }

static void random_run(void) {
    static const VkFormat f[] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_A2B10G10R10_UNORM_PACK32};
    int asked = 0, reports_asked = 0;
    blit_frame = 1;
    for (int i = 0; i < 1500; i++) {
        if (!rnd(40)) gfx_window_release_vk(), CHECK(!live_im && !live_buf && !open_objects);
        gfx_window_start();
        if (!rnd(12)) { vk_present_lock(), present_waiting_images(), vk_present_unlock(), vkDeviceWaitIdle((depth[0]++, (VkDevice)0)), depth[0]--; const int k = (int)rnd(3); screen_make(64 + 2 * (int)rnd(200), 64 + 2 * (int)rnd(150), f[k], k == 2 && rnd(2)); }
        usable = !!rnd(20), acquires = !!rnd(20), fsr = !rnd(4), down = !rnd(4), encodes = rnd(2), menu_on = rnd(2), inventory_on = !rnd(3), clean = rnd(2), full_size = rnd(2);
        card = !rnd(4), crop_on = !rnd(3), video_due = !rnd(3), no_hdr_menu = !rnd(4), memory_fails = rnd(12) ? 0 : 1 + (int)rnd(3), submit_fails = !rnd(20);
        gfx_present_hold(!rnd(20));
        if (!rnd(3)) vk_thumbs_enable(3), vk_thumbs_frame((uint64_t)i + 1);
        if (!rnd(9)) vk_present_capture((int)rnd(2));
        hook = rnd(10) ? NULL : "hook.png";
        if (!rnd(4) && !wish_shot) wish_shot = 1, asked++;
        if (!rnd(6) && !wish_report) wish_report = 1, reports_asked++;
        for (int k = 1; k < 5; k++) if (!im[k].live || !rnd(4)) game_image(k, 40 + (int)rnd(400), 40 + (int)rnd(300), VK_IMAGE_LAYOUT_GENERAL);
        const int g = 1 + (int)rnd(4), w = im[g].w, h = im[g].h, crop[4] = {(int)rnd(60) - 10, (int)rnd(60) - 10, (int)rnd(500) - 20, (int)rnd(500) - 20};
        if (!rnd(3)) game_image(5, w, h, VK_IMAGE_LAYOUT_GENERAL), im[5].layout = VK_IMAGE_LAYOUT_GENERAL, vk_present_blit_pair(IMG(5), f[0], IMG(g), f[0], w, h, rnd(2) ? crop : NULL);
        else if (rnd(2)) vk_present_blit(IMG(g), VK_IMAGE_LAYOUT_GENERAL, f[0], w, h, rnd(2) ? crop : NULL);
        else vk_present_image(IMG(g), VK_IMAGE_LAYOUT_GENERAL, f[0], w, h, rnd(2) ? crop : NULL);
        for (int k = (int)rnd(3); k; k--) vk_present_flip();
        CHECK(!depth[0] && !depth[1] && !depth[2] && shot_answers == asked - wish_shot && report_answers == reports_asked - wish_report);
        submit_fails = 0;
    }
    nothing_left();
}

int main(int argc, char **argv) {
    if (argc > 2) {
        rs ^= strtoull(argv[2], NULL, 10) * 0x9e3779b97f4a7c15ull;
        for (int k = 0; k < 20; k++) rnd(2);
        random_run();
        return 0;
    }
    // The queue lock: earlier recordings first, once per outermost lock; a wait for it is noted
    vk_queue_lock(), vk_queue_lock();
    CHECK(rec_waits == 1);
    vk_queue_unlock(), vk_queue_unlock(), vk_queue_lock(), vk_queue_unlock();
    CHECK(rec_waits == 2 && !waits_noted && !depth[0]);
    contended = 1, vk_queue_lock(), vk_queue_unlock();
    CHECK(waits_noted == 1);
    vk_queue_fini_hold(1), vk_queue_lock(), vk_queue_unlock(), vk_queue_fini_hold(0), contended = 0;
    CHECK(waits_noted == 3);
    float where[4];
    CHECK(!gfx_picture_rect(where) && !gfx_presents_shown());

    // One picture on screen: 1:1, larger, with bars, a part of it, one made ready for copying
    blit_frame = 9, menu_on = 0;
    show(1, 1280, 720);
    CHECK(shows == 1 && on_screen[0].pic == 1 && !on_screen[0].flags && rebuilds == 1 && gfx_presents_shown() == 1 && !told_result);
    CHECK(gfx_picture_rect(where) && where[0] == 0 && where[2] == 1 && where[3] == 1);
    show(2, 640, 360);
    CHECK(on_screen[0].pic == 2 && on_screen[0].flags == SHRUNK && fit[2] == 1280);
    menu_on = 1, show(1, 1280, 720);
    CHECK(seen_scaler == 1 && on_screen[0].flags == MENU);
    fsr = 1, show(3, 960, 720), fsr = 0;
    CHECK(on_screen[0].flags == (MENU | BARS | SHADER) && fit[0] == 160 && fit[1] == 0 && fit[2] == 960 && fit[3] == 720);
    CHECK(gfx_picture_rect(where) && where[0] == 0.125f && where[2] == 0.75f && where[3] == 1);
    show(1, 1280, 720);
    CHECK(seen_scaler == 2);
    menu_on = 0;
    game_image(4, 2000, 1000, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL), encodes = 1;
    vk_present_image(IMG(4), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_FORMAT_R8G8B8A8_UNORM, 2000, 1000, (int[4]){-5, 900, 3000, 300});
    CHECK(on_screen[0].pic == 4 && fit[2] == 1280 && fit[3] == 64);
    game_image(4, 2000, 1000, VK_IMAGE_LAYOUT_GENERAL);
    vk_present_image(IMG(4), VK_IMAGE_LAYOUT_GENERAL, VK_FORMAT_R16G16B16A16_SFLOAT, 2000, 1000, (int[4]){40, 100, 1280, 720});
    CHECK(on_screen[0].pic == 4 && on_screen[0].flags == ENCODED && encoded_part[0] == 40 && encoded_part[3] == 720), encodes = 0;
    int before = submits;
    vk_present_image(IMG(4), VK_IMAGE_LAYOUT_GENERAL, VK_FORMAT_R8G8B8A8_UNORM, 2000, 1000, (int[4]){2000, 0, 10, 10});
    CHECK(submits == before);

    // The rectangle of a picture in a window
    int r[4];
    gfx_fit_rect(1920, 1080, 1280, 800, r);
    CHECK(r[0] == 0 && r[1] == 40 && r[2] == 1280 && r[3] == 720);
    gfx_fit_rect(1920, 1080, 1366, 768, r);
    CHECK(r[2] == 1366 && r[3] == 768);
    gfx_fit_rect(3, 2, 1282, 1000, r);
    CHECK(r[3] == 856 && r[1] == 72);                      // 854.67 is 855, and even like the window
    aspect = "stretch", gfx_fit_rect(100, 100, 1280, 800, r), aspect = "fit";
    CHECK(!r[0] && !r[1] && r[2] == 1280 && r[3] == 800);

    // Blit now, show later; the next one shows what still waits; nothing happens while held or without an image
    before = shows;
    game_image(1, 1280, 720, VK_IMAGE_LAYOUT_GENERAL);
    vk_present_blit(IMG(1), VK_IMAGE_LAYOUT_GENERAL, VK_FORMAT_R8G8B8A8_UNORM, 1280, 720, NULL);
    CHECK(shows == before);
    uint64_t frame = 0;
    fence_done = 0;
    CHECK(vk_present_reads(IMG(1), &frame) && frame && !vk_present_reads(IMG(3), &frame));
    fence_done = issued + 1;
    CHECK(!vk_present_reads(IMG(1), &frame));
    fence_done = 0;
    vk_present_fault_log();
    CHECK(strstr(said, "fence"));
    show(2, 1280, 720);
    CHECK(shows == before + 2 && on_screen[1].pic == 1 && on_screen[0].pic == 2);
    vk_present_flip();
    CHECK(shows == before + 2);
    show(3, 1280, 720), show(3, 1280, 720);
    CHECK(!vk_present_reads(IMG(1), &frame));              // its slot was used again
    show(1, 1280, 720), show(2, 1280, 720), acquires = 0, show(3, 1280, 720), acquires = 1;
    CHECK(!vk_present_reads(IMG(1), &frame) && vk_present_reads(IMG(2), &frame));   // waited for, though not used again
    before = submits;
    gfx_present_hold(1), show(1, 1280, 720), gfx_present_hold(0);
    usable = 0, show(1, 1280, 720), usable = 1;
    acquires = 0, show(1, 1280, 720), acquires = 1;
    CHECK(submits == before);
    show_says = VK_SUBOPTIMAL_KHR, show(1, 1280, 720), show_says = VK_SUCCESS;
    CHECK(submits == before + 1 && told_result == VK_SUBOPTIMAL_KHR);

    // Frame generation's pair: two wait, the generated one first and without a number; the menu is laid out once
    menu_on = 1, before = shows, layouts = 0;
    wish_shot = 1, player = (File){0};
    game_image(5, 1280, 720, VK_IMAGE_LAYOUT_GENERAL), game_image(6, 1280, 720, VK_IMAGE_LAYOUT_GENERAL);
    CHECK(vk_present_blit_pair(IMG(5), VK_FORMAT_R8G8B8A8_UNORM, IMG(6), VK_FORMAT_R8G8B8A8_UNORM, 1280, 720, NULL) && shows == before && layouts == 1);
    CHECK(player.n == 1 && player.pic == 6 && shot_ok);    // the screenshot is the game's frame
    vk_present_flip();
    CHECK(shows == before + 1 && on_screen[0].pic == 5 && on_screen[0].generated && on_screen[0].flags == MENU);
    vk_present_flip();
    CHECK(shows == before + 2 && on_screen[0].pic == 6 && !on_screen[0].generated && on_screen[0].flags == MENU);
    acquires = 0;
    CHECK(!vk_present_blit_pair(IMG(5), VK_FORMAT_R8G8B8A8_UNORM, IMG(6), VK_FORMAT_R8G8B8A8_UNORM, 1280, 720, NULL)), acquires = 1;
    game_image(1, 1280, 720, VK_IMAGE_LAYOUT_GENERAL);
    vk_present_blit(IMG(1), VK_IMAGE_LAYOUT_GENERAL, VK_FORMAT_R8G8B8A8_UNORM, 1280, 720, NULL);
    acquires = -1, layouts = 0, before = shows;            // the first of the two fails: the second is a present like any
    CHECK(!vk_present_blit_pair(IMG(5), VK_FORMAT_R8G8B8A8_UNORM, IMG(6), VK_FORMAT_R8G8B8A8_UNORM, 1280, 720, NULL) && layouts == 1);
    vk_present_flip(), vk_present_flip();
    CHECK(shows == before + 2 && on_screen[0].pic == 6);

    // Screenshots: as shown, clean, with Inventory+, the game's own size, cards, and what happens without memory
    #define SHOOT(i, w, h) (wish_shot = 1, player = carded = (File){0}, shot_answers = 0, show(i, w, h), CHECK(shot_answers == 1))
    SHOOT(1, 640, 360);
    CHECK(shot_ok && player.n == 1 && player.flags == (SHRUNK | MENU) && player.w == 1280 && player.h == 720);
    clean = 1, SHOOT(1, 640, 360);
    CHECK(player.flags == SHRUNK && on_screen[0].flags == (SHRUNK | MENU));
    inventory_on = 1, SHOOT(1, 640, 360);
    CHECK(player.flags == (SHRUNK | INVENTORY) && on_screen[0].flags == (SHRUNK | MENU | INVENTORY));
    full_size = 1, SHOOT(1, 640, 360);
    CHECK(player.w == 1280), inventory_on = 0;
    SHOOT(1, 2560, 1440);
    CHECK(player.w == 2560 && player.h == 1440 && !player.flags && player.pic == 1);
    down = 1, SHOOT(1, 2560, 1440), down = 0;
    CHECK(player.w == 2560 && on_screen[0].flags == (SHADER | MENU));
    memory_fails = 2, SHOOT(1, 2560, 1440), memory_fails = 0;
    CHECK(shot_ok && player.w == 1280);                    // the window's, whose copy is there already
    late = 1, SHOOT(1, 2560, 1440);
    CHECK(!shot_ok && !late);                              // the GPU is behind: no file, and the memory waits for it
    full_size = 0;
    crop_on = 1, SHOOT(3, 960, 720), crop_on = 0;
    CHECK(player.w == 480 && player.h == 720 && player.x == (uint8_t)(160 + 240) && player.flags & BARS);
    card = 1, SHOOT(3, 960, 720);
    CHECK(shot_ok && carded.n == 1 && carded.w == 320 && !player.n);
    clean = 0, SHOOT(3, 960, 720);
    CHECK(!shot_ok && !carded.n && !player.n), card = 0;
    clean = 1, wish_report = 1, report = (File){0}, SHOOT(1, 1280, 720);
    CHECK(player.flags == MENU && report.n == 1 && report.flags == MENU && report.w == 1280);   // together: the window as it is
    hook = "hook.png", show(2, 1280, 720), hook = NULL;
    CHECK(hooked.n == 1 && hooked.pic == 2 && hooked.flags == MENU);
    late = 1, wish_report = 1, report = (File){0}, report_answers = 0, show(1, 1280, 720);
    CHECK(late || (!report.n && report_answers == 1)), late = 0;

    // The probes' copy of every present
    const uint8_t *px;
    int w, h;
    VkFormat f;
    menu_on = 0;
    vk_present_capture(0);
    CHECK(!vk_present_captured(&px, &w, &h, &f));
    vk_present_capture(1), show(6, 1280, 720);
    CHECK(vk_present_captured(&px, &w, &h, &f) && px[0] == 6 && w == 1280 && h == 720 && f == VK_FORMAT_R8G8B8A8_UNORM);
    vk_present_capture(0);
    CHECK(!vk_present_captured(&px, &w, &h, &f));

    // Recorders: the thumbnail has the menu, the video has not; each is there once its slot comes round again
    static uint8_t small[PROBLEM_VID_MAX_W * PROBLEM_VID_MAX_H * 4];
    menu_on = 1, video_due = 1;
    vk_thumbs_enable(8), vk_thumbs_frame(41), show(3, 960, 720);
    CHECK(!vk_thumbs_read(41, small) && !vk_recvid_newest());
    video_due = 0, show(1, 1280, 720), show(1, 1280, 720);
    CHECK(vk_thumbs_read(41, small) && small[0] == 3 && small[1] & MENU && !vk_thumbs_read(42, small));
    uint64_t t;
    CHECK(vk_recvid_newest() == 1 && vk_recvid_read(1, small, &w, &h, &t, &frame) && small[0] == 3 && !(small[1] & MENU) && w == 640 && h == 480 && t);

    // HDR: the menu goes over it on its own
    gfx_window_release_vk(), gfx_window_start(), screen_make(1280, 720, VK_FORMAT_A2B10G10R10_UNORM_PACK32, 1);
    encodes = 1, composed = metadata = 0, show(2, 1280, 720);
    CHECK(composed == 1 && metadata == 1 && on_screen[0].flags == (MENU | ENCODED));
    no_hdr_menu = 1, show(2, 1280, 720), no_hdr_menu = 0, encodes = 0;
    CHECK(composed == 1 && on_screen[0].flags == ENCODED);

    // Settings: the window hears of a change, not of the first present; the patch follows both ways
    CHECK(!screens_told && followed > 10);
    version++, flare = 1, show(1, 1280, 720), show(1, 1280, 720);
    CHECK(screens_told == 1 && windows_told == 1 && patch_on && patch_switches == 1);
    version++, flare = 0, show(1, 1280, 720);
    CHECK(!patch_on && screens_told == 2);
    gfx_window_resize(800, 600);
    show(1, 1280, 720);
    CHECK(fit[2] == 800 && fit[3] == 450);

    // Trouble: one refused submit goes through at the second try, two end the game, as a lost device does
    submit_fails = 1, before = submits, show(1, 1280, 720);
    CHECK(submits == before + 1 && !submit_fails && strstr(said, "second try"));
    late = 1, before = submits, show(1, 1280, 720), show(1, 1280, 720);
    CHECK(submits == before + 1 && strstr(said, "still busy"));
    late = 0, nothing_left();
    show(1, 1280, 720);                                    // and the window opens again on a new device
    CHECK(on_screen[0].pic == 1);
    vk_present_blit(IMG(1), VK_IMAGE_LAYOUT_GENERAL, VK_FORMAT_R8G8B8A8_UNORM, 1280, 720, NULL), before = shows;
    nothing_left(), gfx_window_start(), vk_present_flip();
    CHECK(shows == before);                                // what waited went with the old one
    may_die = 1;
    if (!setjmp(dead)) { late = -1; show(1, 1280, 720); CHECK(!"went on without a device"); }
    if (!setjmp(dead)) { late = 0, submit_fails = 2; show(1, 1280, 720); CHECK(!"went on without a submit"); }
    puts("present: pictures, pairs, screenshots, recorders, settings and trouble passed");
    return 0;
}
