// The present: the game's finished picture goes into the window's next image, scaled to fit, with the menu over it, and
// from there on screen. Around that sit the copies a frame may be wanted for: screenshots, the flight recorder's
// thumbnails, the problem recorder's video.
//
// The rest of the window is elsewhere: its swapchain in swapchain.c, its state and settings in window_state.c, the
// window system in gfx_window_win.c and gfx_window_sdl.c.
//
// Presents come from any host thread, mostly the back end's present worker, one at a time under vk_present_lock. That
// lock comes before the queue's, which every submission of the port takes (vk_queue_lock).
#include "cfg.h"
#include "coop_core.h"
#include "flight.h"
#include "frame_ring.h"
#include "gfx.h"
#include "gfx_wsys.h"
#include "host.h"
#include "host_copy.h"
#include "look_presets.h"
#include "nvn_api.h"
#include "platform/platform.h"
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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- the queue lock
// vk_rec.c submits what a thread recorded some time later. A thread's first lock therefore waits until its earlier work
// is on the queue, so what it adds now follows it. A nested lock must not: the recorder needs the lock to submit.
static PlatRMutex queue_mutex;
static _Thread_local int queue_depth;
static int teardown;                         // atomic: the holder is taking a memory pool down

void vk_queue_fini_hold(int on) { __atomic_store_n(&teardown, on, __ATOMIC_RELAXED); }

void vk_queue_lock(void) {
    if (!queue_depth++) rec_queue_wait();
    if (plat_rmutex_trylock(&queue_mutex)) return;
    const int behind_teardown = __atomic_load_n(&teardown, __ATOMIC_RELAXED);
    const uint64_t since = plat_now_ns();
    plat_rmutex_lock(&queue_mutex);
    const uint64_t ns = plat_now_ns() - since;
    vk_wait_note(VKW_QL, ns);                // the log's `waits:` line
    if (behind_teardown) vk_wait_note(VKW_QL_FINI, ns);
}

void vk_queue_unlock(void) {
    queue_depth--;
    plat_rmutex_unlock(&queue_mutex);
}

// ---- the present's own state, under its lock
static PlatRMutex present_mutex;
void vk_present_lock(void) { plat_rmutex_lock(&present_mutex); }
void vk_present_unlock(void) { plat_rmutex_unlock(&present_mutex); }

// The presents on their way to the GPU, used in turn.
enum { SLOTS = 2 };
static struct {
    VkCommandBuffer cb;
    VkFence done;
    VkSemaphore acquired;
    // What its last submission reads, for vk_present_reads and vk_present_fault_log, which take no lock (atomics)
    uint64_t source, frame;
    uint64_t followed_by;                    // the timeline value of the submission after it on the queue
    int busy;                                // until its fence was waited for
} slots[SLOTS];
static uint64_t presents;                    // their number so far: the next one uses slot presents % SLOTS
static VkCommandPool pool;

// Images that are drawn but not presented, oldest first. Two only with frame generation: the generated picture, then
// the game's.
static struct Waiting { uint32_t image; int generated; uint64_t frame; } waiting[2];
static int n_waiting;
static uint64_t shown;                       // atomic
static int held;                             // atomic: the window keeps its picture

uint64_t gfx_presents_shown(void) { return __atomic_load_n(&shown, __ATOMIC_RELAXED); }
// Quick load (quicksave.c) works the game's load menu underneath the last picture; nothing new is shown meanwhile.
void gfx_present_hold(int on) { __atomic_store_n(&held, on != 0, __ATOMIC_RELEASE); }

// ---- where the picture goes
static float picture_at[4];
static int picture_known;                    // atomic
static int scaled;                           // the last present: 0 the picture 1:1, 1 scaled by a blit, 2 by a shader

int gfx_picture_rect(float out[4]) {
    if (!__atomic_load_n(&picture_known, __ATOMIC_ACQUIRE)) return 0;
    memcpy(out, picture_at, sizeof picture_at);
    return 1;
}

// n * to / of, rounded
static int part(int n, int to, int of) { return (int)(((int64_t)n * to + of / 2) / of); }

// The rectangle {x, y, w, h} of a dw x dh window for a cw x ch picture: all of it with TOTK_ASPECT=stretch, else the
// largest of the picture's shape, in the middle. A side is made even or odd as the window's is, so that the bars are
// equal; a picture one pixel short of the window thereby fills it.
void gfx_fit_rect(int cw, int ch, int dw, int dh, int out[4]) {
    int w = dw, h = dh;
    if (cw > 0 && ch > 0 && strcmp(cfg_value("TOTK_ASPECT"), "stretch")) {
        if ((int64_t)dw * ch > (int64_t)dh * cw) w = part(dh, cw, ch);
        else h = part(dw, ch, cw);
        w += (dw - w) & 1, h += (dh - h) & 1;
    }
    out[0] = (dw - w) / 2, out[1] = (dh - h) / 2, out[2] = w, out[3] = h;
}

// ---- the copies
static HostCopy capture;                     // the window as shown
static int capture_all, capture_there;       // for the probes: every present, and there is one
// The flight recorder's thumbnails, by frame number: the whole window, menu and all
static FrameRing thumbs = {.name = "flight thumbnails", .max_w = FLIGHT_THUMB_W, .max_h = FLIGHT_THUMB_H};
static uint64_t thumb_frame;                 // the frame the next present shows, 0: no thumbnail is wanted
// The problem recorder's frames, counted 1, 2, 3...: the game's picture before the menu goes over it
static FrameRing video = {.name = "problem recorder video", .max_w = PROBLEM_VID_MAX_W, .max_h = PROBLEM_VID_MAX_H, .slots = PROBLEM_VID_SLOTS};
static uint64_t video_frames;
_Static_assert(SLOTS <= sizeof video.in_fence / sizeof *video.in_fence, "frame_ring.h: a key per fence slot");

void vk_thumbs_enable(int n) {
    vk_present_lock();
    if (!thumbs.slots && n > 0) thumbs.slots = (unsigned)n;
    vk_present_unlock();
}

void vk_thumbs_frame(uint64_t frame) {
    vk_present_lock();
    thumb_frame = frame;
    vk_present_unlock();
}

int vk_thumbs_read(uint64_t frame, uint8_t *rgba) {
    RingPicture pic;
    return frame_ring_read(&thumbs, frame, rgba, &pic);
}

uint32_t vk_recvid_newest(void) { return (uint32_t)frame_ring_newest(&video); }

int vk_recvid_read(uint32_t seq, uint8_t *rgba, int *w, int *h, uint64_t *t_ns, uint64_t *frame) {
    RingPicture pic;
    if (!frame_ring_read(&video, seq, rgba, &pic)) return 0;
    *w = pic.w, *h = pic.h, *t_ns = pic.time_ns, *frame = pic.frame;
    return 1;
}

void vk_present_capture(int on) {
    vk_present_lock();
    capture_all = on;
    capture_there &= on;
    vk_present_unlock();
}

int vk_present_captured(const uint8_t **px, int *w, int *h, VkFormat *format) {
    vk_present_lock();
    const int there = capture_there;
    if (there) *px = capture.pixels, *w = capture.w, *h = capture.h, *format = capture.format;
    vk_present_unlock();
    return there;
}

static void record_thumb(VkCommandBuffer cb, ImgState *window, unsigned slot) {
    const int all[4] = {0, 0, (int)screen.size.width, (int)screen.size.height};
    frame_ring_record(&thumbs, cb, window, all, FLIGHT_THUMB_W, FLIGHT_THUMB_H, screen.hdr, thumb_frame, thumb_frame, slot);
    thumb_frame = 0;
}

// The picture at `at` (x, y, w, h) of the window, as large as the recorder takes it in the same shape, with even sides
// for the video.
static void record_video(VkCommandBuffer cb, ImgState *window, const int at[4], uint64_t frame, unsigned slot) {
    const int64_t w = at[2], h = at[3], max_w = PROBLEM_VID_MAX_W, max_h = PROBLEM_VID_MAX_H;
    if (w <= 0 || h <= 0) return;
    const int wide = w * max_h >= h * max_w;   // the width decides
    const int vw = (int)(wide ? max_w : max_h * w / h) & ~1, vh = (int)(wide ? max_w * h / w : max_h) & ~1;
    if (vw && vh) frame_ring_record(&video, cb, window, at, vw, vh, screen.hdr, ++video_frames, frame, slot);
}

// ---- settings, followed at every present
// Two popups and the lens flare are parts of the game's code left out by a patch set each (recomp/patches-*.txt), which
// can be switched while the game runs.
static void patches_follow(void) {
    static struct { const char *patch, *setting; int set; } sets[] = {
        {"hide_lens_flare", "TOTK_HIDE_LENS_FLARE", -2},
        {"hide_rupee_popup", "TOTK_HIDE_RUPEE_POPUP", -2},
        {"hide_poe_popup", "TOTK_HIDE_POE_POPUP", -2},
    };
    for (size_t i = 0; i < sizeof sets / sizeof *sets; i++) {
        if (sets[i].set == -2) sets[i].set = rt_patch_set(sets[i].patch);   // below 0: this game version has none
        const int want = cfg_bool(sets[i].setting);
        if (sets[i].set >= 0 && rt_patch_enabled(sets[i].set) != want) rt_patch_switch(sets[i].set, want);
    }
}

static void settings_follow(void) {
    static int64_t seen = -1;                // cfg_version(), -1 before the first present
    low_latency_follow();                    // every time: it goes by the frame limit, which may follow the monitor
    const unsigned now = cfg_version();
    if (seen == now) return;
    const int first = seen < 0;
    seen = now;
    res_fov_live();
    res_dynres_live();
    world_tune_live();
    patches_follow();
    if (first) return;                       // the window was just opened with these settings
    screen_settings_changed();
    gfx_window_apply_settings();
}

// ---- on screen
// The oldest image waiting goes to the display.
static void show_one(void) {
    if (!n_waiting) return;
    const struct Waiting w = waiting[0];
    waiting[0] = waiting[1];
    n_waiting--;
    if (!screen.sc) return;
    const uint64_t id = low_latency_present_begin(w.frame, w.generated);
    const VkPresentIdKHR with_id = {.sType = VK_STRUCTURE_TYPE_PRESENT_ID_KHR, .swapchainCount = 1, .pPresentIds = &id};
    const VkPresentInfoKHR what = {.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .pNext = id ? &with_id : NULL, .waitSemaphoreCount = 1,
                                   .pWaitSemaphores = &screen.at[w.image].drawn, .swapchainCount = 1, .pSwapchains = &screen.sc,
                                   .pImageIndices = &w.image};
    vk_queue_lock();
    const VkResult r = vkQueuePresentKHR(vk_ctx()->gfx_queue, &what);
    vk_queue_unlock();
    low_latency_present_end(w.frame, id, w.generated);
    vk_device_fault_report(r);
    screen_result(r);
    __atomic_add_fetch(&shown, 1, __ATOMIC_RELAXED);
}

void present_waiting_images(void) { while (n_waiting) show_one(); }

void vk_present_flip(void) {
    vk_present_lock();
    show_one();
    vk_present_unlock();
}

// ---- one present
typedef enum { ALONE, GENERATED, AFTER_GENERATED } Role;   // the last two are frame generation's pair
typedef struct {
    VkImage image;
    VkFormat format;
    int general;                             // the image's layout: GENERAL, or TRANSFER_SRC
    int w, h;
    int part[4];                             // the part to show: x, y, w, h
} Picture;

// What else is wanted of this present.
typedef struct {
    int menu;                                // the menu and the port's other overlays
    const char *menu_shot;                   // the menu's test hook: a PNG of the window
    int shot, clean, report;         // the player's screenshot, one without the overlays, the problem report's
    int inventory;                           // Inventory+ stands in for the game's own screen: in the clean picture too
    int capture, thumb, video;
    char path[PLAT_PATH_MAX + 64];
} Wishes;

static void wishes_of(Wishes *w, Role role, uint32_t image, const Picture *p) {
    static int menu_laid_out;                // of a pair, the generated picture lays the menu out and the game's draws it again
    *w = (Wishes){0};
    const int game_frame = role != GENERATED;
    w->shot = game_frame && screenshot_pending(w->path, sizeof w->path);
    w->report = game_frame && problem_report_shot_wanted();
    if (role != AFTER_GENERATED) {
        const VkCtx *c = vk_ctx();
        const MenuTarget target = {c->instance, c->phys, c->device, c->gfx_family, c->gfx_queue,
                                   screen.hdr ? VK_FORMAT_R8G8B8A8_UNORM : screen.format, screen.size.width, screen.size.height,
                                   p->part[2], p->part[3], scaled};
        menu_laid_out = screen.at[image].view && menu_overlay_frame(__atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED), &target, &w->menu_shot);
    }
    w->menu = menu_laid_out && screen.at[image].view;
    w->capture = (capture_all || w->menu_shot || w->shot || w->report) &&
                 host_copy_room(&capture, (int)screen.size.width, (int)screen.size.height, screen.format, screen.hdr);
    // All captures share one copy, and all but the player's want the window as it is. So a clean screenshot is only
    // possible when no other is due.
    w->inventory = w->shot && w->menu && menu_overlay_photo();
    w->clean = w->capture && w->shot && w->menu && !capture_all && !w->menu_shot && !w->report && screenshot_clean();
    if (w->shot && !w->clean && screenshot_card()) {   // an outfit card with the menu in it is worthless
        screenshot_saved(0, w->path);
        w->shot = 0;
    }
    w->thumb = game_frame && thumb_frame && frame_ring_ready(&thumbs, screen.format);
    w->video = game_frame && problem_rec_due(kern_now_ns()) && frame_ring_ready(&video, screen.format);
}

// The menu, or for a clean screenshot Inventory+ alone, over the window's picture. In HDR it is drawn as sRGB on its own
// first and then laid over the PQ picture at the brightness set for the HUD (vk_hdr.c).
static void record_overlay(VkCommandBuffer cb, uint32_t image, ImgState *window, void (*draw)(VkCommandBuffer)) {
    const uint32_t w = screen.size.width, h = screen.size.height;
    const VkImageView apart = screen.hdr ? vk_hdr_ui_target(cb, w, h) : VK_NULL_HANDLE;
    if (screen.hdr && !apart) return;
    img_to(cb, window, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
           VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    const VkRenderingAttachmentInfo on = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = apart ? apart : screen.at[image].view,
                                          .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                          .loadOp = apart ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD,
                                          .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
    const VkRenderingInfo pass = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, screen.size}, .layerCount = 1,
                                  .colorAttachmentCount = 1, .pColorAttachments = &on};
    vkCmdBeginRendering(cb, &pass);
    draw(cb);
    vkCmdEndRendering(cb);
    if (apart) vk_hdr_ui_compose(cb, screen.at[image].view, screen.format, w, h);
}

// The picture into the window's image at `to`, by the best scaler there is: FSR when it grows (TOTK_UPSCALER), a sharp
// filter when it shrinks (TOTK_DOWNSCALER), else a blit. The last two need an image in GENERAL.
static void record_scaling(VkCommandBuffer cb, unsigned slot, const Picture *p, ImgState *src, ImgState *window, const int to[4]) {
    const int resized = p->part[2] != to[2] || p->part[3] != to[3];
    if (p->general && (vk_fsr_record(cb, slot, p->image, p->format, p->w, p->h, p->part, window->img, to) ||
                       vk_scale_downscale(cb, slot, p->image, p->format, (uint32_t)p->w, (uint32_t)p->h, p->part, window->img, to, screen.hdr))) {
        scaled = 2;
        return;
    }
    scaled = resized;
    img_to(cb, src, src->layout, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    const VkImageSubresourceLayers color = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    const VkImageBlit region = {.srcSubresource = color, .dstSubresource = color,
                                .srcOffsets = {{p->part[0], p->part[1], 0}, {p->part[0] + p->part[2], p->part[1] + p->part[3], 1}},
                                .dstOffsets = {{to[0], to[1], 0}, {to[0] + to[2], to[1] + to[3], 1}}};
    vkCmdBlitImage(cb, src->img, src->layout, window->img, window->layout, 1, &region, VK_FILTER_LINEAR);
}

// The whole present into the slot's command buffer. photo: the screenshot of the picture before it is scaled, when
// wanted; it stays empty when that is the window's picture anyway, or cannot be had.
static void record(unsigned slot, uint32_t image, const Picture *shown_picture, const Wishes *want, const int to[4], HostCopy *photo) {
    const VkCommandBuffer cb = slots[slot].cb;
    const uint64_t frame = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    Picture p = *shown_picture;
    vkResetCommandBuffer(cb, 0);
    vkBeginCommandBuffer(cb, &(VkCommandBufferBeginInfo){.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT});
    vk_prof_present_slot_begin(cb, slot);
    vk_crumb(cb, VK_CRUMB_PRESENT, frame);

    // The submission waits for the acquired image at the transfer stage, so its first barrier starts there
    ImgState window = {screen.at[image].image, VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_TRANSFER_BIT, 0};
    img_write_by_copy(cb, &window);
    if (to[2] != (int)screen.size.width || to[3] != (int)screen.size.height) {   // black bars
        const VkClearColorValue black = {.float32 = {0, 0, 0, 1}};
        vkCmdClearColorImage(cb, window.img, window.layout, &black, 1, &(VkImageSubresourceRange){VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1});
        img_write_by_copy(cb, &window);
    }

    // For HDR10 the picture is turned into PQ, for 10-bit SDR a float picture into sRGB with dither. The result is only
    // the part to show, and its own barriers leave it in GENERAL.
    VkProfSpan span = vk_prof_present_begin(cb, slot, PROF_COLOR_SDR10);
    const VkImage encoded = !p.general ? VK_NULL_HANDLE : (screen.hdr ? vk_hdr_encode : vk_color_sdr10_encode)(cb, slot, p.image, p.format, p.part);
    if (encoded) {
        vk_prof_present_end(cb, &span);
        p = (Picture){encoded, VK_FORMAT_R16G16B16A16_SFLOAT, 1, p.part[2], p.part[3], {0, 0, p.part[2], p.part[3]}};
    }
    // A picture in GENERAL was written by earlier submissions in any way; one in TRANSFER_SRC was made ready for a copy
    ImgState src = p.general ? (ImgState){p.image, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT}
                             : (ImgState){p.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, 0};
    span = vk_prof_present_begin(cb, slot, PROF_PRES_SCALE);
    record_scaling(cb, slot, &p, &src, &window, to);
    vk_prof_present_end(cb, &span);

    // Inventory+ is laid out for the window, so a screenshot with it is the window's
    if (want->shot && !want->inventory && screenshot_full_size() && (p.part[2] != to[2] || p.part[3] != to[3]) &&
        !(host_copy_room(photo, p.part[2], p.part[3], screen.format, screen.hdr) && host_copy_picture(photo, cb, &src, p.part)))
        host_copy_free(photo);
    // Whoever writes the picture next waits for a copy that read it; the shaders' own barriers did that for them
    if (p.general && src.stage == VK_PIPELINE_STAGE_2_TRANSFER_BIT) img_to(cb, &src, src.layout, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0);

    if (want->video) record_video(cb, &window, to, frame, slot);
    if (want->clean) {
        if (want->inventory) record_overlay(cb, image, &window, menu_overlay_photo_draw);
        host_copy_image(&capture, cb, &window);
    }
    if (want->menu) {
        span = vk_prof_present_begin(cb, slot, PROF_PRES_OVERLAY);
        record_overlay(cb, image, &window, menu_overlay_draw);
        vk_prof_present_end(cb, &span);
    }
    if (want->capture && !want->clean) host_copy_image(&capture, cb, &window);
    if (want->thumb) record_thumb(cb, &window, slot);
    img_to(cb, &window, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_PIPELINE_STAGE_2_NONE, 0);
    vk_crumb(cb, VK_CRUMB_PRESENT_END, frame);
    vkEndCommandBuffer(cb);
}

static void fatal(const char *what, VkResult r) {
    vk_device_fault_report(r);
    rt_fatal("gfx: present %s failed (%d; device lost?)", what, (int)r);
}

// A submit that found no memory left everything as it was, so the same one is tried once more. Giving the frame up
// instead is no way out: its fence is reset and nothing would ever signal it.
static void submit(unsigned slot, uint32_t image, VkImage source) {
    VkCtx *c = vk_ctx();
    const VkSemaphoreSubmitInfo wait = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = slots[slot].acquired, .stageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT};
    const VkSemaphoreSubmitInfo signal = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = screen.at[image].drawn, .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
    const VkCommandBufferSubmitInfo work = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = slots[slot].cb};
    const VkSubmitInfo2 all = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2, .waitSemaphoreInfoCount = 1, .pWaitSemaphoreInfos = &wait, .commandBufferInfoCount = 1,
                               .pCommandBufferInfos = &work, .signalSemaphoreInfoCount = 1, .pSignalSemaphoreInfos = &signal};
    VkResult r = vkResetFences(c->device, 1, &slots[slot].done);
    if (r != VK_SUCCESS) fatal("fence reset", r);
    vk_queue_lock();
    r = vkQueueSubmit2(c->gfx_queue, 1, &all, slots[slot].done);
    const VkResult first = r;
    if (r == VK_ERROR_OUT_OF_HOST_MEMORY || r == VK_ERROR_OUT_OF_DEVICE_MEMORY) r = vkQueueSubmit2(c->gfx_queue, 1, &all, slots[slot].done);
    vk_queue_unlock();
    if (r != VK_SUCCESS) fatal("submit", r);
    if (first != VK_SUCCESS) rt_log("gfx: present submit went through at the second try (%d)", (int)first);
    __atomic_store_n(&slots[slot].source, (uint64_t)(uintptr_t)source, __ATOMIC_RELAXED);
    __atomic_store_n(&slots[slot].frame, presents, __ATOMIC_RELAXED);
    __atomic_store_n(&slots[slot].followed_by, vk_sync_issued() + 1, __ATOMIC_RELAXED);
    __atomic_store_n(&slots[slot].busy, 1, __ATOMIC_RELEASE);
}

enum { PATIENCE_S = 5 };                     // for the GPU; without a lost device it is never that far behind

// The files, once the GPU is through with the copies they come from.
static void save_copies(unsigned slot, const Wishes *want, const int to[4], HostCopy *photo) {
    if (!want->capture && !want->shot && !want->report) return;
    const int through = (want->capture || photo->pixels) &&
                        vkWaitForFences(vk_ctx()->device, 1, &slots[slot].done, VK_TRUE, PATIENCE_S * 1000000000ull) == VK_SUCCESS;
    const int have = through && want->capture;
    if (have) host_copy_arrived(&capture), capture_there = 1;
    if (have && want->menu_shot) host_copy_save(&capture, want->menu_shot, NULL);
    if (want->shot) {
        int ok = 0;
        if (photo->pixels) {
            const int all[4] = {0, 0, photo->w, photo->h};
            if (through) host_copy_arrived(photo), ok = host_copy_save(photo, want->path, all);
        } else ok = have && host_copy_save(&capture, want->path, to);
        screenshot_saved(ok, want->path);
    }
    if (want->report) {
        const int all[4] = {0, 0, capture.w, capture.h};
        problem_report_shot(have ? host_copy_rgba(&capture, all, 1) : NULL, have ? capture.w : 0, have ? capture.h : 0);
    }
    if (photo->pixels && !through) {         // its memory must not go while it is written
        vk_queue_lock();
        vkDeviceWaitIdle(vk_ctx()->device);
        vk_queue_unlock();
    }
    host_copy_free(photo);
}

// The part of a w x h picture to show: crop where it lies inside, all of it without one. 0: nothing is left.
static int clip(const int crop[4], int w, int h, int out[4]) {
    const int whole[4] = {0, 0, w, h};
    memcpy(out, crop && crop[2] > 0 && crop[3] > 0 ? crop : whole, sizeof whole);
    if (out[0] < 0) out[0] = 0;
    if (out[1] < 0) out[1] = 0;
    if (out[2] > w - out[0]) out[2] = w - out[0];
    if (out[3] > h - out[1]) out[3] = h - out[1];
    return out[2] > 0 && out[3] > 0;
}

// Draws p into the window's next image and lets it wait to be shown. 0: no image was to be had, and nothing happened.
static int draw(const Picture *p, Role role) {
    if (role != AFTER_GENERATED) present_waiting_images();
    if (__atomic_load_n(&held, __ATOMIC_ACQUIRE) || !screen_usable()) return 0;
    const unsigned slot = (unsigned)(presents % SLOTS);
    const VkResult r = vkWaitForFences(vk_ctx()->device, 1, &slots[slot].done, VK_TRUE, PATIENCE_S * 1000000000ull);
    if (r == VK_TIMEOUT) {
        rt_log("gfx: the GPU is still busy with an earlier present after %d s", PATIENCE_S);
        return 0;
    }
    if (r != VK_SUCCESS) fatal("fence wait", r);
    __atomic_store_n(&slots[slot].busy, 0, __ATOMIC_RELEASE);
    frame_ring_finished(&thumbs, slot);
    frame_ring_finished(&video, slot);
    uint32_t image = 0;
    if (!screen_acquire(slots[slot].acquired, &image)) return 0;
    if (screen.hdr) vk_hdr_metadata(screen.sc, 0);   // a changed peak or white goes to the display

    shader_groups_tick();
    look_auto_tick();                        // before anything below reads this frame's settings
    settings_follow();
    Wishes want;
    wishes_of(&want, role, image, p);
    int to[4];
    const int sw = (int)screen.size.width, sh = (int)screen.size.height;
    gfx_fit_rect(p->part[2], p->part[3], sw, sh, to);
    for (int i = 0; i < 4; i++) picture_at[i] = (float)to[i] / (float)(i & 1 ? sh : sw);
    __atomic_store_n(&picture_known, 1, __ATOMIC_RELEASE);
    coop_view_shown(p->w, p->h, p->part[0], p->part[1], p->part[2], p->part[3], to, sw, sh);   // co-op's names over the players
    HostCopy photo = {0};
    record(slot, image, p, &want, to, &photo);
    submit(slot, image, p->image);
    waiting[n_waiting++] = (struct Waiting){image, role == GENERATED, low_latency_blit_frame()};
    presents++;
    save_copies(slot, &want, to, &photo);
    return 1;
}

// The lock is held, and the window was opened before it was taken: opening takes the lock too.
static int present(VkImage src, VkImageLayout layout, VkFormat format, int w, int h, const int crop[4], Role role) {
    Picture p = {src, format, layout == VK_IMAGE_LAYOUT_GENERAL, w, h, {0}};
    return clip(crop, w, h, p.part) && draw(&p, role);
}

void vk_present_blit(VkImage src, VkImageLayout layout, VkFormat format, int w, int h, const int crop[4]) {
    gfx_window_start();
    vk_present_lock();
    present(src, layout, format, w, h, crop, ALONE);
    vk_present_unlock();
}

void vk_present_image(VkImage src, VkImageLayout layout, VkFormat format, int w, int h, const int crop[4]) {
    gfx_window_start();
    vk_present_lock();
    present(src, layout, format, w, h, crop, ALONE);
    present_waiting_images();
    vk_present_unlock();
}

int vk_present_blit_pair(VkImage gen, VkFormat gen_format, VkImage src, VkFormat format, int w, int h, const int crop[4]) {
    gfx_window_start();
    vk_present_lock();
    const int both = present(gen, VK_IMAGE_LAYOUT_GENERAL, gen_format, w, h, crop, GENERATED);
    present(src, VK_IMAGE_LAYOUT_GENERAL, format, w, h, crop, both ? AFTER_GENERATED : ALONE);
    vk_present_unlock();
    return both;
}

int vk_present_reads(VkImage img, uint64_t *frame) {
    const uint64_t done = vk_sync_fence_done();
    for (int i = 0; i < SLOTS; i++) {
        if (!__atomic_load_n(&slots[i].busy, __ATOMIC_ACQUIRE) || __atomic_load_n(&slots[i].source, __ATOMIC_RELAXED) != (uint64_t)(uintptr_t)img) continue;
        if (done >= __atomic_load_n(&slots[i].followed_by, __ATOMIC_RELAXED)) continue;
        *frame = __atomic_load_n(&slots[i].frame, __ATOMIC_RELAXED);
        return 1;
    }
    return 0;
}

void vk_present_fault_log(void) {
    VkCtx *c = vk_ctx();
    for (int i = 0; i < SLOTS; i++) {
        if (!slots[i].source) continue;
        const VkResult r = c && slots[i].done ? vkGetFenceStatus(c->device, slots[i].done) : VK_SUCCESS;
        rt_log("gfx: present slot %d at the fault: frame %llu, source image %#llx, followed by value %llu, fence %s", i,
               (unsigned long long)slots[i].frame, (unsigned long long)slots[i].source, (unsigned long long)slots[i].followed_by,
               r == VK_SUCCESS ? "signalled" : r == VK_NOT_READY ? "not signalled" : "lost");
    }
}

// ---- start and end
static PlatRMutex start_mutex;
static int started;                          // atomic
static VkSurfaceKHR window_surface;

static void must(VkResult r, const char *what) { if (r != VK_SUCCESS) rt_fatal("gfx: no %s for the present (%d)", what, (int)r); }

static void open_window(void) {
    static int opened;                       // the window outlives the device (gfx_window_release_vk)
    if (!vk_init()) rt_fatal("gfx: no usable Vulkan device (see the vk: lines above)");
    if (!opened && !wsys_open()) rt_fatal("gfx: window creation failed");
    opened = 1;
    VkCtx *c = vk_ctx();
    const VkSurfaceKHR surface = wsys_surface(c->instance);
    if (!surface) rt_fatal("gfx: no Vulkan surface for the window");
    const VkCommandPoolCreateInfo of = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
                                        .queueFamilyIndex = c->gfx_family};
    must(vkCreateCommandPool(c->device, &of, NULL, &pool), "command pool");
    for (int i = 0; i < SLOTS; i++) {
        const VkCommandBufferAllocateInfo one = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
                                                 .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
        const VkFenceCreateInfo free_now = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, .flags = VK_FENCE_CREATE_SIGNALED_BIT};
        const VkSemaphoreCreateInfo plain = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        must(vkAllocateCommandBuffers(c->device, &one, &slots[i].cb), "command buffer");
        must(vkCreateFence(c->device, &free_now, NULL, &slots[i].done), "fence");
        must(vkCreateSemaphore(c->device, &plain, NULL, &slots[i].acquired), "semaphore");
    }
    vk_present_lock();
    presents = 0;
    screen_open(surface);
    screen_rebuild();
    window_surface = surface;
    vk_present_unlock();
    int w = 0, h = 0;
    wsys_client_size(&w, &h);
    rt_log("gfx: window %dx%d at DPI %u, swapchain %ux%u format %d", w, h, gfx_window_dpi(), screen.size.width, screen.size.height, (int)screen.format);
}

void gfx_window_start(void) {
    if (!__atomic_load_n(&started, __ATOMIC_ACQUIRE)) {
        plat_rmutex_lock(&start_mutex);
        if (!started) {
            open_window();
            __atomic_store_n(&started, 1, __ATOMIC_RELEASE);
        }
        plat_rmutex_unlock(&start_mutex);
    }
    gfx_vsync_start();
}

void gfx_window_mark_dirty(void) { screen_stale(); }

void gfx_window_resize(int w, int h) {
    gfx_window_start();
    wsys_resize(w, h);
    vk_present_lock();
    screen_rebuild();
    vk_present_unlock();
}

// The device goes away (vk_shutdown); the window stays, and the next gfx_window_start gives it a new surface.
void gfx_window_release_vk(void) {
    VkCtx *c = vk_ctx();
    vk_present_lock();
    if (c && started) {
        vk_queue_lock();
        vkDeviceWaitIdle(c->device);
        vk_queue_unlock();
        n_waiting = 0;                       // drawn, never shown
        menu_vk_release();
        vk_fsr_release();
        vk_scale_release();
        vk_color_release();
        vk_color_grade_release();
        vk_hdr_release();
        vk_contact_release();
        vk_scene_release();
        host_copy_free(&capture), capture_there = 0;
        frame_ring_free(&thumbs);
        frame_ring_free(&video);
        screen_close();
        low_latency_release();
        vkDestroySurfaceKHR(c->instance, window_surface, NULL);
        for (int i = 0; i < SLOTS; i++) {
            vkDestroySemaphore(c->device, slots[i].acquired, NULL);
            vkDestroyFence(c->device, slots[i].done, NULL);
        }
        memset(slots, 0, sizeof slots);
        vkDestroyCommandPool(c->device, pool, NULL);
        __atomic_store_n(&started, 0, __ATOMIC_RELEASE);
    }
    vk_present_unlock();
}
