// Vulkan surface and swapchain, present blit, 60 Hz vsync thread, focus: the window-system-free half of the window
// (the other half: gfx_window_win.c with Win32, gfx_window_sdl.c with SDL, through gfx_wsys.h).
// Swapchain set-up ported from LAS Recomp, runtime/nvn/vulkan/device.c:254-330 (https://github.com/peiikai/LASRecomp @
// da35b83a9611d046a9a681aae668d7085954d37f, MIT, Copyright (c) 2026 Peiikai). Focus and vsync behaviour from
// MacNativeGames, games/totk/runtime/frontend.m:88-97, 175-176, 350-352 (https://github.com/ly05010419/MacNativeGames @
// b75be8cfa704df3701e86130c8ced268e79d6b11, MIT, Copyright (c) 2026 MacNativeGames contributors).
//
// Threads: the window thread (the back end's) owns the window and never runs guest code. The vsync thread signals the
// bound system events. Presents come from any host thread (the back end's present worker) and take g_pl; every queue
// submission takes the recursive queue lock (vk_queue_lock). The swapchain is rebuilt lazily: a resize only marks it
// dirty (gfx_window_mark_dirty), the next present (or gfx_window_resize) rebuilds it.
//
// The in-game menu (ui/menu.h) draws over the game image in the present's command buffer, after the blit. The window's
// size and fullscreen state are the settings TOTK_WINDOW_SIZE and TOTK_FULLSCREEN, which the back end applies at start
// and whenever a cfg_set changes them (window_settings_live -> gfx_window_apply_settings).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "coop_core.h"
#include "flight.h"
#include "fs.h"
#include "gfx.h"
#include "gfx_wsys.h"
#include "host.h"
#include "input.h"
#include "look_presets.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "problem_report.h"
#include "outfit_card.h"
#include "screenshot.h"
#include "shader_groups.h"
#include "ui/menu.h"
#include "update.h"
#include "vk.h"
#include "vk_scene.h"
#include "vk_color_grade.h"
#include "vk_scale.h"
#include "vk_fg.h"
#include "vk_prof.h"
#include "world_tune.h"

#define FRAMES 2
#define MAX_IMAGES 16
#define VSYNC_NS 1000000000ull
#define VSYNC_HZ 60

// ---- queue lock
// The recorder queues the parts it records and submits them later (vk_rec.c rec_submit): the first lock of a thread
// waits until the parts queued before it are submitted, so whatever it puts on the queue comes after them, as when
// the submitting thread submitted them itself. Not inside a held lock: the recorder takes this lock to submit.
// A contended lock is timed for the `waits:` line (VKW_QL); ql_fini marks a pool teardown holding it (VKW_QL_FINI).
static PlatRMutex g_ql;
static _Thread_local int ql_depth;
static volatile int32_t ql_fini;
void vk_queue_lock(void) {
    if (!ql_depth) rec_queue_wait();
    if (!plat_rmutex_trylock(&g_ql)) {
        uint64_t t0 = plat_now_ns();
        int fini = __atomic_load_n(&ql_fini, __ATOMIC_RELAXED);
        plat_rmutex_lock(&g_ql);
        uint64_t ns = plat_now_ns() - t0;
        vk_wait_note(VKW_QL, ns);
        if (fini) vk_wait_note(VKW_QL_FINI, ns);
    }
    ql_depth++;
}
void vk_queue_fini_hold(int on) { __atomic_store_n(&ql_fini, on, __ATOMIC_RELAXED); }
void vk_queue_unlock(void) {
    ql_depth--;
    plat_rmutex_unlock(&g_ql);
}

// ---- window state shared with the back end
static VkSurfaceKHR g_surface;
static volatile int32_t g_dirty;               // the window was resized; swapchain stale
static volatile int32_t g_restart;             // gfx_window_request_restart: closing the window starts the game again
static volatile int32_t g_focused = 1;
static volatile int32_t g_focus_msgs;
static PlatRMutex g_start_lock;       // gfx_window_start / vsync start
static int g_started;

void gfx_window_mark_dirty(void) { plat_xchg32(&g_dirty, 1); }

// The window gained or lost the focus: the game hears it as nn::oe's focus state and a notification message. The line
// carries the local wall time, the only one in the log: when a GPU hang takes the whole system down, the log ends
// without an error, and this time set against the driver's entry in the Windows event log (nvlddmkm 153, Display 4101)
// tells whether an alt-tab or an overlay came before the hang or followed it.
void gfx_window_focus_changed(int in) {
    plat_xchg32(&g_focused, in);
    oe_set_focus(in);                          // pinned to 1 by TOTK_ASSUME_FOCUS inside
    oe_push_message(OE_MSG_FOCUS_STATE_CHANGED);
    plat_inc32(&g_focus_msgs);
    struct tm t;
    plat_local_time(&t);
    rt_log("gfx: window %s the focus at %04d-%02d-%02d %02d:%02d:%02d local time", in ? "gained" : "lost",
           t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec);
}

// The window was closed: the process ends with it, as in MNG, once a save Commit still running in the background is
// done. After gfx_window_request_restart the executable then starts again with the same command line and environment
// (plat_restart), and the new process waits until this one is gone (main.c) before it moves the log and opens the
// RomFS and the saves.
void gfx_window_closed(void) {
    int restart = plat_cas32(&g_restart, 0, 0) != 0;
    rt_log("gfx: window closed; %s", restart ? "restarting" : "exiting");
    fs_failed_summary();
    fs_save_flush();
    cfg_save();   // a menu edit may still be inside its 400 ms write debounce
    vk_pipeline_save();
    playtime_save();
    input_record_save();
    prof_write();   // plat_exit runs no atexit handlers
    // Install now (update.c): the staged setup waits for this process to end, installs the release and starts the
    // game itself, so no restart of this build
    if (update_on_exit()) restart = 0;
    if (restart) {
        plat_setenv("TOTK_REEXEC", NULL);   // the new process counts its own address-space retries (memory.c)
        if (!plat_restart()) rt_log("gfx: the restart could not start the game again");
    }
    plat_exit(0);
}

void gfx_window_request_restart(void) {
    plat_xchg32(&g_restart, 1);
    gfx_window_request_close();
}

// TOTK_FULLSCREEN: 0 a window, 1 borderless over the monitor, exclusive: the game owns the monitor (GFX_FS_*).
// TOTK_WINDOW_SIZE=<w>x<h>: client area of the window (the swapchain follows the window; the game image is scaled to it).
int gfx_cfg_fullscreen(void) {
    if (!strcmp(cfg_value("TOTK_FULLSCREEN"), "exclusive")) return GFX_FS_EXCLUSIVE;
    return cfg_bool("TOTK_FULLSCREEN") ? GFX_FS_BORDERLESS : GFX_FS_WINDOWED;
}

void gfx_cfg_window_size(int *w, int *h) {
    int x = 0, y = 0;
    if (sscanf(cfg_value("TOTK_WINDOW_SIZE"), "%dx%d", &x, &y) != 2 || x < 640 || y < 360 || x > 7680 || y > 4320)
        sscanf(cfg_meta("WINDOW_SIZE")->def, "%dx%d", &x, &y);   // unparsable or out of range: the default
    *w = x;
    *h = y;
}

// The refresh rate of the window's monitor (TOTK_FPS_LIMIT=display), measured by the back end's window thread when the
// window opens, lands on another monitor or the display mode changes; readers take the stored value.
static volatile int32_t g_rate_mhz;   // millihertz, 0 unknown

void gfx_window_set_refresh(double hz) {
    int32_t mhz = (int32_t)(hz * 1000 + 0.5);
    if (plat_xchg32(&g_rate_mhz, mhz) != mhz) rt_log("gfx: monitor refresh rate %.3f Hz", hz);
}

double gfx_window_refresh_hz(void) { return plat_cas32(&g_rate_mhz, 0, 0) / 1000.0; }

// ---- swapchain and present state (g_pl)
static PlatRMutex g_pl;
static VkSwapchainKHR g_sc;
static VkFormat g_sc_fmt;
static int g_sc_hdr;                        // HDR10 (TOTK_HDR, vk_hdr.c): PQ code values in Rec. 2020
static VkExtent2D g_sc_ext;
static int g_scaler;                        // the last present: 0 the game image 1:1, 1 scaled by the blit, 2 by FSR
static uint32_t g_sc_n;
static VkImage g_sc_img[MAX_IMAGES];
static VkImageView g_sc_view[MAX_IMAGES];   // colour attachment views for the menu overlay
static VkSemaphore g_render_done[MAX_IMAGES];
static VkCommandPool g_pool;
static VkCommandBuffer g_cb[FRAMES];
static VkFence g_fence[FRAMES];
static VkSemaphore g_acquire[FRAMES];
// Per fence slot, what its last submission read, for vk_present_reads and vk_present_fault_log without g_pl: the
// source image, the frame, the timeline value after it (the next submission's signal follows the blit in queue order),
// and 1 until the slot's fence wait has seen it done.
static struct { uint64_t img, frame, tl_after; int busy; } g_src[FRAMES];
static unsigned g_frame;
static int g_capture;
static VkBuffer g_cap_buf;
static VmaAllocation g_cap_alloc;
static uint8_t *g_cap_ptr;
static VkDeviceSize g_cap_size;
static int g_cap_w, g_cap_h, g_cap_valid;
// vk_present_blit submitted the blits of swapchain images g_flip_idx[0 .. g_flip_n), oldest first; vk_present_flip
// presents the oldest. Two only with frame generation's pair (vk_present_blit_pair): the generated picture, then the
// game's frame.
static int g_flip_n;
static uint32_t g_flip_idx[2];
static int g_flip_gen[2];          // that blit shows a generated picture: its present carries no present ID
static volatile int64_t g_shown;   // presents queued since the start (gfx_presents_shown)
static int g_overlay_on;           // the pair's generated picture laid the menu out: the game's frame draws it again
static int g_fg_images = -1;       // the swapchain was built with frame generation's extra image (build_swapchain)
// Exclusive fullscreen: a swapchain made for it exists only while it holds the monitor. Presenting one that does not hold
// it (Alt+Tab, a refusal) reports it lost on every frame, so then a plain one takes its place, the borderless picture,
// until the next focus change.
static int g_fse_active;           // g_sc holds the monitor
static int g_fse_refused;          // refused or lost at focus message g_sc_focus_seq: not asked again before the next one
static unsigned g_sc_focus_seq;    // gfx_window_focus_messages() when g_sc was built
static volatile int32_t g_fs_got = -1;   // GFX_FS_* in effect, -1 before the first swapchain (the menu's note)

int gfx_window_fullscreen_mode(void) { return plat_cas32(&g_fs_got, 0, 0); }

// ---- TOTK_FLIGHT thumbnails (flight.c; g_pl): each present also blits the swapchain image down into slot frame % g_th_n
// of a host-visible ring. A slot's tag names the frame it holds complete; recording a new frame clears the tag first,
// and the tag is set once the fence of that present has signalled.
#define TH_BYTES ((VkDeviceSize)FLIGHT_THUMB_W * FLIGHT_THUMB_H * 4)
static int g_th_n, g_th_failed;
static uint64_t g_th_frame;                // frame of the next vk_present_image call (vk_thumbs_frame)
static uint64_t *g_th_tag;                 // per ring slot
static uint64_t g_th_pending[FRAMES];      // per fence slot: the frame whose thumbnail its submission writes
static VkImage g_th_img;
static VmaAllocation g_th_img_alloc;
static VkFormat g_th_fmt;
static VkBuffer g_th_buf;
static VmaAllocation g_th_alloc;
static uint8_t *g_th_ptr;

// ---- Problem recorder frames (problem_report.c; g_pl): at the recorder's rate (problem_rec_due) the present blits the
// picture, after scaling and before the menu overlay, down into slot seq % RV_SLOTS of a host-visible ring. A slot's tag
// is the sequence number of the frame it holds complete: recording a new frame clears it first, the fence of that
// present sets it. The encoder thread copies a slot without the lock and keeps the copy only if the tag is unchanged.
#define RV_SLOTS PROBLEM_VID_SLOTS
#define RV_BYTES ((VkDeviceSize)PROBLEM_VID_MAX_W * PROBLEM_VID_MAX_H * 4)
static int g_rv_failed;
static VkImage g_rv_img;
static VmaAllocation g_rv_img_alloc;
static VkFormat g_rv_fmt;
static VkBuffer g_rv_buf;
static VmaAllocation g_rv_alloc;
static uint8_t *g_rv_ptr;
static uint32_t g_rv_seq;                    // the last sequence number recorded
static volatile uint32_t g_rv_tag[RV_SLOTS];
static volatile uint32_t g_rv_newest;
static uint32_t g_rv_pending[FRAMES];        // per fence slot: the sequence its submission writes
static struct { int w, h, hdr; VkFormat fmt; uint64_t t_ns, frame; } g_rv_meta[RV_SLOTS];
static PlatMutex g_rv_read = PLAT_MUTEX_INIT;   // a reader's copy against free_recvid (the device going away)

// ---- vsync
static PlatMutex g_vs_lock = PLAT_MUTEX_INIT;
static uint64_t g_vs_ev[16];
static int g_vs_nev;
static volatile int32_t *g_vs_ctr[4];
static int g_vs_nctr;
static volatile int64_t g_ticks;
static volatile int64_t g_vs_start_ns;
static int g_vs_started;

static void vsync_main(void *arg) {
    (void)arg;
    plat_thread_priority(PLAT_PRIO_HIGHEST);
    uint64_t n = 0;
    for (;;) {
        uint64_t start = (uint64_t)g_vs_start_ns;
        uint64_t due = start + (n + 1) * VSYNC_NS / VSYNC_HZ;
        uint64_t now = kern_now_ns();
        if (now > due + 100000000ull) {                  // the process stalled: restart the schedule, no catch-up burst
            g_vs_start_ns = (int64_t)(now - (n + 1) * VSYNC_NS / VSYNC_HZ);
        } else if (due > now) {
            plat_wait_ns(due - now);
        }
        n++;
        plat_xchg64(&g_ticks, (int64_t)n);
        uint64_t ev[16];
        volatile int32_t *ctr[4];
        int ne, nc;
        plat_mutex_lock_shared(&g_vs_lock);
        ne = g_vs_nev;
        nc = g_vs_nctr;
        memcpy(ev, g_vs_ev, sizeof ev);
        memcpy(ctr, g_vs_ctr, sizeof ctr);
        plat_mutex_unlock_shared(&g_vs_lock);
        for (int i = 0; i < nc; i++) plat_inc32(ctr[i]);
        for (int i = 0; i < ne; i++) kern_signal_system_event(ev[i]);
    }
    return;
}

static void vsync_ensure(void) {
    plat_rmutex_lock(&g_start_lock);
    if (!g_vs_started) {
        g_vs_started = 1;
        g_vs_start_ns = (int64_t)kern_now_ns();
        if (!plat_thread_spawn(vsync_main, NULL, "vsync", 0)) rt_fatal("gfx: cannot start the vsync thread");
    }
    plat_rmutex_unlock(&g_start_lock);
}

void gfx_vsync_bind(uint64_t system_event) {
    plat_mutex_lock(&g_vs_lock);
    int have = 0;
    for (int i = 0; i < g_vs_nev; i++) have |= g_vs_ev[i] == system_event;
    if (!have) {
        if (g_vs_nev == 16) rt_fatal("gfx: more than 16 vsync events");
        g_vs_ev[g_vs_nev++] = system_event;
    }
    plat_mutex_unlock(&g_vs_lock);
    vsync_ensure();
}

void gfx_vsync_bind_counter(volatile int32_t *counter) {
    plat_mutex_lock(&g_vs_lock);
    if (g_vs_nctr == 4) rt_fatal("gfx: more than 4 vsync counters");
    g_vs_ctr[g_vs_nctr++] = counter;
    plat_mutex_unlock(&g_vs_lock);
    vsync_ensure();
}

uint64_t gfx_vsync_ticks(void) { return (uint64_t)plat_cas64(&g_ticks, 0, 0); }
uint64_t gfx_vsync_time_ns(uint64_t tick) { return (uint64_t)g_vs_start_ns + tick * VSYNC_NS / VSYNC_HZ; }

// ---- focus
int gfx_window_focused(void) { return g_focused; }
unsigned gfx_window_focus_messages(void) { return (unsigned)g_focus_msgs; }

// Present path (g_pl held): a settings change (cfg_version) reaches the window thread, which applies a changed size or
// fullscreen; a changed TOTK_VK_PRESENT rebuilds the swapchain at this present.
static void reflex_apply_locked(void);

// Hide lens flare (TOTK_HIDE_LENS_FLARE, Lighting tab): the patch set hide_lens_flare (recomp/patches-v121.txt) keeps
// the game's own "lens flare off" request set; rt_patches_init gives it the saved value, this follows the menu.
static void lens_flare_live(void) {
    static int set = -2;
    if (set == -2) set = rt_patch_set("hide_lens_flare");
    if (set < 0) return;
    int want = cfg_bool("TOTK_HIDE_LENS_FLARE");
    if (rt_patch_enabled(set) != want) rt_patch_switch(set, want);
}

// The rupee and Poe popups (TOTK_HIDE_RUPEE_POPUP, TOTK_HIDE_POE_POPUP, QOL tab): each is a patch set that leaves out
// the call opening the top-right counter when that count changes. Followed from the menu like the lens flare.
static void popup_sets_live(void) {
    static struct { const char *name, *key; int set; } sets[] = {
        {"hide_rupee_popup", "TOTK_HIDE_RUPEE_POPUP", -2},
        {"hide_poe_popup", "TOTK_HIDE_POE_POPUP", -2},
    };
    for (size_t i = 0; i < sizeof sets / sizeof *sets; i++) {
        if (sets[i].set == -2) sets[i].set = rt_patch_set(sets[i].name);
        if (sets[i].set < 0) continue;
        int want = cfg_bool(sets[i].key);
        if (rt_patch_enabled(sets[i].set) != want) rt_patch_switch(sets[i].set, want);
    }
}

static void window_settings_live(void) {
    static unsigned seen;
    static int started;
    static char present[16];   // the TOTK_VK_PRESENT the swapchain was made with
    static char depth_mode[16];
    static int fs_mode = -1;   // the TOTK_FULLSCREEN mode last seen
    unsigned v = cfg_version();
    // Every present: Reflex follows the frame limit, and with fps_limit = display the window measures the monitor's
    // rate after the swapchain is made, with no settings change to announce it. Unchanged, it returns at once.
    if (started) reflex_apply_locked();
    if (started && v == seen) return;
    seen = v;
    res_fov_live();
    res_dynres_live();
    lens_flare_live();
    world_tune_live();
    popup_sets_live();
    const char *e = cfg_value("TOTK_VK_PRESENT");
    if (!started || strncmp(e, present, sizeof present - 1)) {
        snprintf(present, sizeof present, "%s", e);
        if (started) plat_xchg32(&g_dirty, 1);
    }
    const char *dm = cfg_value("TOTK_COLOR_OUTPUT_DEPTH");
    if (!started || strncmp(dm, depth_mode, sizeof depth_mode - 1)) {
        snprintf(depth_mode, sizeof depth_mode, "%s", dm);
        if (started && !g_sc_hdr) plat_xchg32(&g_dirty, 1);
    }
    int cur_fs = gfx_cfg_fullscreen();
    if (!started || cur_fs != fs_mode) {
        fs_mode = cur_fs;
        g_fse_refused = 0;
        if (started) plat_xchg32(&g_dirty, 1);
    }
    // frame_gen switched in the menu: the swapchain is built again with its image count
    if (started && g_fg_images >= 0 && (vk_fg_engine() != VK_FG_OFF) != g_fg_images) plat_xchg32(&g_dirty, 1);
    if (started) gfx_window_apply_settings();
    reflex_apply_locked();
    started = 1;
}

// ---- NVIDIA Reflex Low Latency (VK_NV_low_latency2)
static PFN_vkSetLatencySleepModeNV g_reflex_set_mode;
static PFN_vkLatencySleepNV g_reflex_sleep;
static PFN_vkSetLatencyMarkerNV g_reflex_marker;
static VkSemaphore g_reflex_sem;
static uint64_t g_reflex_val;
// Present IDs (VK_KHR_present_id, VK_NV_low_latency2): each frame gets its ID once, when the game acquires its window
// texture (SIMULATION_START, vk_reflex_frame_begin), and the frame carries it to its input sample, its submissions
// (vk_reflex_submit_id: the game thread's current frame, or the frame a replay or present thread set for the work it
// does) and its present (PresentJob.pid, vk_reflex_present_frame, flip_locked), so the driver can match every marker
// of a frame to the present of that frame.
static uint64_t g_reflex_frame_next;            // the last ID handed out
static uint64_t g_reflex_frame;                 // the frame the game simulates now
static _Thread_local uint64_t t_reflex_submit;  // the frame whose work this thread submits; 0: g_reflex_frame
static uint64_t g_blit_pid, g_flip_pid[2];      // the frame of the blit being made and of each present waiting (g_pl)
static uint64_t g_last_pid;                     // the last present ID presented (g_pl): present IDs only go up
static int g_reflex_mode = -1;   // 0=off, 1=on, 2=boost
static uint32_t g_reflex_min_us = 1;

static int reflex_mode_from_cfg(void) {
    const char *v = cfg_value("TOTK_REFLEX");
    if (!v || !strcmp(v, "off") || !strcmp(v, "0")) return 0;
    if (!strcmp(v, "boost") || !strcmp(v, "2")) return 2;
    return 1;
}

static void reflex_apply_locked(void) {
    VkCtx *c = vk_ctx();
    if (!c || !c->has_nv_reflex || !g_sc) return;
    if (!g_reflex_set_mode) {
        g_reflex_set_mode = (PFN_vkSetLatencySleepModeNV)vkGetDeviceProcAddr(c->device, "vkSetLatencySleepModeNV");
        g_reflex_sleep = (PFN_vkLatencySleepNV)vkGetDeviceProcAddr(c->device, "vkLatencySleepNV");
        g_reflex_marker = (PFN_vkSetLatencyMarkerNV)vkGetDeviceProcAddr(c->device, "vkSetLatencyMarkerNV");
    }
    if (!g_reflex_set_mode) return;
    if (!g_reflex_sem) {
        VkSemaphoreTypeCreateInfo ti = {
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
            .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE,
            .initialValue = 0
        };
        VkSemaphoreCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext = &ti};
        if (vkCreateSemaphore(c->device, &si, NULL, &g_reflex_sem) != VK_SUCCESS) return;
    }
    int mode = reflex_mode_from_cfg();
    uint32_t min_us = 0;
    // The driver's sleep holds frames to the same rate as the pacer (frame_rate.c frame_step_limit_hz): the setting,
    // the monitor's rate for fps_limit = display, 60 without the real-time step. cfg_int would read "display" as the
    // setting's default, 60, and Reflex would hold a 144 Hz monitor to 60 fps.
    double hz = frame_step_limit_hz();
    if (hz > 0) min_us = (uint32_t)(1e6 / hz);
    if (mode == g_reflex_mode && min_us == g_reflex_min_us) return;
    g_reflex_mode = mode;
    g_reflex_min_us = min_us;
    VkLatencySleepModeInfoNV mi = {
        .sType = VK_STRUCTURE_TYPE_LATENCY_SLEEP_MODE_INFO_NV,
        .lowLatencyMode = mode > 0 ? VK_TRUE : VK_FALSE,
        .lowLatencyBoost = mode == 2 ? VK_TRUE : VK_FALSE,
        .minimumIntervalUs = min_us
    };
    VkResult r = g_reflex_set_mode(c->device, g_sc, &mi);
    rt_log("REFLEX: NVIDIA Reflex Low Latency -> %s (minInterval=%u us, VK_NV_low_latency2=%s)",
           mode == 2 ? "ON + BOOST" : mode == 1 ? "ON" : "OFF", min_us, r == VK_SUCCESS ? "OK" : "ERR");
}

int vk_has_reflex(void) {
    VkCtx *c = vk_ctx();
    return c && c->has_nv_reflex;
}

// TOTK_TRACE=perf, every LAT_EVERY presents: the time from a frame's start (its window texture acquired) to its
// present call on the host, with Reflex off or on, and with Reflex on the driver's own reports of the same frames
// (vkGetLatencyTimingsNV): how many came back with every marker matched to their present, and their simulation start
// to GPU render end. The frame's start is kept by its ID, so it also shows that a present carries its frame's ID.
#define LAT_RING 64
#define LAT_EVERY 600
static struct { uint64_t id, start_ns; } g_lat_start[LAT_RING];
static struct { uint64_t n, ns, presents; } g_lat;
static PFN_vkGetLatencyTimingsNV g_reflex_timings;

uint64_t vk_reflex_frame_begin(void) {
    uint64_t id = __atomic_add_fetch(&g_reflex_frame_next, 1, __ATOMIC_RELAXED);
    __atomic_store_n(&g_reflex_frame, id, __ATOMIC_RELAXED);
    if (rt_trace & RT_TRACE_PERF) g_lat_start[id % LAT_RING].start_ns = kern_now_ns(), g_lat_start[id % LAT_RING].id = id;
    return id;
}

// g_pl held, after the present of frame pid
static void latency_note(VkCtx *c, uint64_t pid) {
    if (!(rt_trace & RT_TRACE_PERF) || !pid) return;
    if (g_lat_start[pid % LAT_RING].id == pid) g_lat.n++, g_lat.ns += kern_now_ns() - g_lat_start[pid % LAT_RING].start_ns;
    if (++g_lat.presents % LAT_EVERY) return;
    char drv[200] = "";
    if (g_reflex_mode > 0 && g_sc) {
        if (!g_reflex_timings) g_reflex_timings = (PFN_vkGetLatencyTimingsNV)vkGetDeviceProcAddr(c->device, "vkGetLatencyTimingsNV");
        static VkLatencyTimingsFrameReportNV rep[64];
        VkGetLatencyMarkerInfoNV gi = {.sType = VK_STRUCTURE_TYPE_GET_LATENCY_MARKER_INFO_NV};
        if (g_reflex_timings) {
            g_reflex_timings(c->device, g_sc, &gi);   // the count first
            if (gi.timingCount > 64) gi.timingCount = 64;
            for (uint32_t i = 0; i < gi.timingCount; i++)
                rep[i] = (VkLatencyTimingsFrameReportNV){.sType = VK_STRUCTURE_TYPE_LATENCY_TIMINGS_FRAME_REPORT_NV};
            gi.pTimings = rep;
            if (gi.timingCount) g_reflex_timings(c->device, g_sc, &gi);
            uint32_t full = 0;
            double sum = 0;
            for (uint32_t i = 0; i < gi.timingCount; i++) {
                const VkLatencyTimingsFrameReportNV *r = &rep[i];
                if (r->simStartTimeUs && r->simEndTimeUs && r->renderSubmitStartTimeUs && r->presentStartTimeUs &&
                    r->gpuRenderEndTimeUs > r->simStartTimeUs)
                    full++, sum += (double)(r->gpuRenderEndTimeUs - r->simStartTimeUs);
            }
            snprintf(drv, sizeof drv, "; driver reports: %u of %u frames with every marker, simulation start to GPU render "
                     "end %.2f ms", full, gi.timingCount, full ? sum / full / 1000.0 : 0.0);
        }
    }
    rt_log("reflex: frame start to present %.2f ms over %llu frames (reflex %s%s)%s", g_lat.n ? g_lat.ns / 1e6 / g_lat.n : 0.0,
           (unsigned long long)g_lat.n, g_reflex_mode == 2 ? "boost" : g_reflex_mode == 1 ? "on" : "off",
           c->has_amd_antilag ? ", anti-lag on" : "", drv);
    g_lat.n = g_lat.ns = 0;
}

uint64_t vk_reflex_frame(void) { return __atomic_load_n(&g_reflex_frame, __ATOMIC_RELAXED); }

void vk_reflex_submit_frame(uint64_t id) { t_reflex_submit = id; }

uint64_t vk_reflex_submit_id(void) { return t_reflex_submit ? t_reflex_submit : vk_reflex_frame(); }

// The present thread, before the blit of frame id: the present of that blit carries id.
void vk_reflex_present_frame(uint64_t id) {
    // g_blit_pid feeds flip_locked's VkPresentIdKHR (Reflex) and latency_note (TOTK_TRACE=perf); with neither, the
    // present skips the lock
    VkCtx *c = vk_ctx();
    if (!vk_has_reflex() && !(c && c->has_amd_antilag) && !(rt_trace & RT_TRACE_PERF)) return;
    plat_rmutex_lock(&g_pl);
    g_blit_pid = id;
    plat_rmutex_unlock(&g_pl);
}

void vk_reflex_marker(int marker, uint64_t pid) {
    VkCtx *c = vk_ctx();
    if (!c || !c->has_nv_reflex || !g_reflex_marker || g_reflex_mode <= 0 || !g_sc || !pid) return;
    plat_rmutex_lock(&g_pl);
    if (g_sc && g_reflex_marker) {
        VkSetLatencyMarkerInfoNV mi = {
            .sType = VK_STRUCTURE_TYPE_SET_LATENCY_MARKER_INFO_NV,
            .presentID = pid,
            .marker = (VkLatencyMarkerNV)marker
        };
        g_reflex_marker(c->device, g_sc, &mi);
    }
    plat_rmutex_unlock(&g_pl);
}

void vk_reflex_sleep(void) {
    VkCtx *c = vk_ctx();
    if (!c || !c->has_nv_reflex || !g_reflex_sleep || !g_reflex_sem || g_reflex_mode <= 0 || !g_sc) return;
    uint64_t val = __atomic_add_fetch(&g_reflex_val, 1, __ATOMIC_RELAXED);
    VkLatencySleepInfoNV si = {
        .sType = VK_STRUCTURE_TYPE_LATENCY_SLEEP_INFO_NV,
        .signalSemaphore = g_reflex_sem,
        .value = val
    };
    // vkLatencySleepNV uses the swapchain, which Vulkan wants externally synchronised with the acquire and the present
    // (they run under g_pl on the present thread). The wait for the semaphore stays outside the lock.
    VkResult r = VK_ERROR_INITIALIZATION_FAILED;
    plat_rmutex_lock(&g_pl);
    if (g_sc) r = g_reflex_sleep(c->device, g_sc, &si);
    plat_rmutex_unlock(&g_pl);
    if (r == VK_SUCCESS) {
        VkSemaphoreWaitInfo wi = {
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO,
            .semaphoreCount = 1,
            .pSemaphores = &g_reflex_sem,
            .pValues = &val
        };
        vkWaitSemaphores(c->device, &wi, 100000000ULL);
    }
}

// ---- AMD Anti-Lag 2 (VK_AMD_anti_lag)
static PFN_vkAntiLagUpdateAMD g_antilag_update;

// The INPUT call runs on the game thread (nvnWindowAcquireTexture), the PRESENT call on the present thread (flip_one,
// g_pl held): both carry the frame's ID, as the spec asks of a frame's two calls. The first call of either thread loads
// the entry point; the atomics keep that load race-free.
static void antilag_update(VkAntiLagStageAMD stage, uint64_t frame) {
    VkCtx *c = vk_ctx();
    if (!c || !c->has_amd_antilag || !frame) return;
    PFN_vkAntiLagUpdateAMD fn = __atomic_load_n(&g_antilag_update, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (PFN_vkAntiLagUpdateAMD)vkGetDeviceProcAddr(c->device, "vkAntiLagUpdateAMD");
        if (!fn) return;
        __atomic_store_n(&g_antilag_update, fn, __ATOMIC_RELEASE);
    }
    // the driver holds frames to the pacer's frame limit, as Reflex's minimum interval does (0: no limit known)
    double hz = frame_step_limit_hz();
    VkAntiLagPresentationInfoAMD pi = {
        .sType = VK_STRUCTURE_TYPE_ANTI_LAG_PRESENTATION_INFO_AMD, .stage = stage, .frameIndex = frame};
    VkAntiLagDataAMD d = {.sType = VK_STRUCTURE_TYPE_ANTI_LAG_DATA_AMD, .mode = VK_ANTI_LAG_MODE_ON_AMD,
                          .maxFPS = hz > 0 ? (uint32_t)(hz + 0.5) : 0, .pPresentationInfo = &pi};
    fn(c->device, &d);
}

void vk_antilag_input(uint64_t frame) { antilag_update(VK_ANTI_LAG_STAGE_INPUT_AMD, frame); }
void vk_antilag_present(uint64_t frame) { antilag_update(VK_ANTI_LAG_STAGE_PRESENT_AMD, frame); }

// ---- swapchain
static const char *g_present_got = "";   // the TOTK_VK_PRESENT value of the mode the swapchain got; "" before one

static VkPresentModeKHR pick_present_mode(VkPhysicalDevice pd) {
    const char *e = cfg_value("TOTK_VK_PRESENT");
    // adaptive is FIFO_RELAXED: vsync that tears the frame it is late for instead of waiting a whole refresh, which is
    // what a VRR display wants and what "adaptive vsync" means elsewhere.
    VkPresentModeKHR want = !strcmp(e, "mailbox") ? VK_PRESENT_MODE_MAILBOX_KHR
                          : !strcmp(e, "immediate") ? VK_PRESENT_MODE_IMMEDIATE_KHR
                          : !strcmp(e, "adaptive") ? VK_PRESENT_MODE_FIFO_RELAXED_KHR : VK_PRESENT_MODE_FIFO_KHR;
    uint32_t n = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(pd, g_surface, &n, NULL);
    // Enough for every mode the spec has; the driver decides the order, so a small fixed buffer could silently drop the
    // one that was asked for (adaptive was missed this way on a surface that listed it past the sixteenth entry).
    VkPresentModeKHR m[32];
    uint32_t total = n;
    if (n > 32) n = 32;
    if (n) vkGetPhysicalDeviceSurfacePresentModesKHR(pd, g_surface, &n, m);
    VkPresentModeKHR got = VK_PRESENT_MODE_FIFO_KHR;
    for (uint32_t i = 0; i < n; i++) if (m[i] == want) got = want;
    return got;
}

// Publish only a mode whose swapchain was created: a failed replacement leaves no usable swapchain.
static void present_mode_created(VkPresentModeKHR got) {
    const char *e = cfg_value("TOTK_VK_PRESENT");
    const char *name = got == VK_PRESENT_MODE_MAILBOX_KHR ? "mailbox" : got == VK_PRESENT_MODE_IMMEDIATE_KHR ? "immediate"
                     : got == VK_PRESENT_MODE_FIFO_RELAXED_KHR ? "adaptive" : "fifo";
    __atomic_store_n(&g_present_got, name, __ATOMIC_RELEASE);
    static int logged = -1;   // the mode last logged: a change from the menu shows in the log
    if ((int)got != logged) {
        logged = (int)got;
        rt_log("gfx: present mode %s (TOTK_VK_PRESENT=%s)", name, e);
    }
}

const char *gfx_window_present_mode(void) { return __atomic_load_n(&g_present_got, __ATOMIC_ACQUIRE); }
int vk_present_is_immediate(void) { return !strcmp(gfx_window_present_mode(), "immediate"); }

static void exclusive_lost(void) {
    rt_log("gfx: exclusive fullscreen lost, the window stays borderless until it is in front again");
    g_fse_active = 0, g_fse_refused = 1;
    plat_xchg32(&g_dirty, 1);
}

// Queues the present of the oldest blit vk_present_blit left waiting (g_pl held).
static void flip_one(void) {
    if (!g_flip_n) return;
    uint32_t idx = g_flip_idx[0];
    uint64_t frame_pid = g_flip_pid[0];
    int generated = g_flip_gen[0];
    g_flip_idx[0] = g_flip_idx[1], g_flip_pid[0] = g_flip_pid[1], g_flip_gen[0] = g_flip_gen[1];
    g_flip_n--;
    if (!g_sc) return;
    VkCtx *c = vk_ctx();
    uint64_t pid = 0;
    VkPresentIdKHR pid_info = {0};
    // A generated picture goes out between two frames whose IDs follow each other: no ID is left for it, and the
    // game's frame after it keeps the one its markers were set with (the rule of PR #1089)
    int with_id = c && c->has_nv_reflex && !generated;
    if (with_id) {
        // The frame's own ID; a present without one (a probe, a skipped frame's neighbour) takes the next free value,
        // as present IDs must grow on a swapchain
        pid = frame_pid > g_last_pid ? frame_pid : g_last_pid + 1;
        g_last_pid = pid;
        pid_info.sType = VK_STRUCTURE_TYPE_PRESENT_ID_KHR;
        pid_info.swapchainCount = 1;
        pid_info.pPresentIds = &pid;
        vk_reflex_marker(4, pid);   // VK_LATENCY_MARKER_PRESENT_START_NV
    }
    if (!generated) vk_antilag_present(frame_pid);
    VkPresentInfoKHR pi = {.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
                           .pNext = with_id ? &pid_info : NULL,
                           .waitSemaphoreCount = 1,
                           .pWaitSemaphores = &g_render_done[idx], .swapchainCount = 1, .pSwapchains = &g_sc,
                           .pImageIndices = &idx};
    vk_queue_lock();
    VkResult r = vkQueuePresentKHR(c->gfx_queue, &pi);
    vk_queue_unlock();
    if (with_id) vk_reflex_marker(5, pid);   // VK_LATENCY_MARKER_PRESENT_END_NV
    if (c && !generated) latency_note(c, pid ? pid : frame_pid);
    vk_device_fault_report(r);
    if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR) plat_xchg32(&g_dirty, 1);
    if (r == VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT) exclusive_lost();
    __atomic_add_fetch(&g_shown, 1, __ATOMIC_RELAXED);
}

uint64_t gfx_presents_shown(void) { return (uint64_t)__atomic_load_n(&g_shown, __ATOMIC_RELAXED); }

// Every blit left waiting goes out, in order (g_pl held): before a swapchain rebuild and before the next blit (but the
// pair's second); the device release drops them.
static void flip_locked(void) {
    while (g_flip_n) flip_one();
}

static void free_capture(void) {
    VkCtx *c = vk_ctx();
    if (g_cap_buf && c) vmaDestroyBuffer(c->vma, g_cap_buf, g_cap_alloc);
    g_cap_buf = VK_NULL_HANDLE;
    g_cap_ptr = NULL;
    g_cap_size = 0;
    g_cap_valid = 0;
}

// Gives the monitor back, on the live swapchain: a retired one can no longer be named in the release.
static void release_exclusive(VkCtx *c) {
    if (g_sc && g_fse_active) wsys_fs_exclusive(c->device, g_sc, 0);
    g_fse_active = 0;
}

// The queue is idle and g_pl is held. A replacement create retires its oldSwapchain even on failure
// (VkSwapchainCreateInfoKHR, oldSwapchain), so neither its images nor its handle can be acquired/reused afterwards.
static void destroy_swapchain_locked(VkCtx *c) {
    for (uint32_t i = 0; i < g_sc_n; i++) {
        vkDestroySemaphore(c->device, g_render_done[i], NULL);
        if (g_sc_view[i]) vkDestroyImageView(c->device, g_sc_view[i], NULL);
        g_sc_view[i] = VK_NULL_HANDLE;
        g_render_done[i] = VK_NULL_HANDLE;
        g_sc_img[i] = VK_NULL_HANDLE;
    }
    g_sc_n = 0;
    release_exclusive(c);
    if (g_sc) vkDestroySwapchainKHR(c->device, g_sc, NULL);
    g_sc = VK_NULL_HANDLE;
    __atomic_store_n(&g_present_got, "", __ATOMIC_RELEASE);
}

// The driver can return more images than requested. Every acquired index needs an image and a signal
// semaphore. Keep g_sc_n at the initialized prefix so the usual teardown also handles a partial failure.
static int setup_swapchain_images(VkCtx *c, VkFormat format) {
    uint32_t count = MAX_IMAGES;
    VkResult r = vkGetSwapchainImagesKHR(c->device, g_sc, &count, g_sc_img);
    if (r != VK_SUCCESS || !count || count > MAX_IMAGES) {
        rt_log("gfx: cannot enumerate all swapchain images (%d, capacity %u)", (int)r, (unsigned)MAX_IMAGES);
        return 0;
    }
    VkSemaphoreCreateInfo semi = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for (uint32_t i = 0; i < count; i++) {
        VkSemaphore done;
        r = vkCreateSemaphore(c->device, &semi, NULL, &done);
        if (r != VK_SUCCESS) {
            rt_log("gfx: swapchain semaphore %u of %u failed (%d)", i + 1, count, (int)r);
            return 0;
        }
        g_render_done[i] = done;
        g_sc_n = i + 1;
        VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = g_sc_img[i],
                                    .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = format,
                                    .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        if (vkCreateImageView(c->device, &vi, NULL, &g_sc_view[i]) != VK_SUCCESS) g_sc_view[i] = VK_NULL_HANDLE;
    }
    return 1;
}

static int build_swapchain(void) {
    flip_locked();   // the acquired image goes out before its swapchain is replaced
    VkCtx *c = vk_ctx();
    VkSurfaceCapabilitiesKHR caps;
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(c->phys, g_surface, &caps) != VK_SUCCESS) return 0;
    int cw = 0, ch = 0;
    wsys_client_size(&cw, &ch);
    VkExtent2D ext = caps.currentExtent.width != UINT32_MAX ? caps.currentExtent
                                                            : (VkExtent2D){(uint32_t)cw, (uint32_t)ch};
    if (!ext.width || !ext.height) return 0;
    uint32_t nf = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(c->phys, g_surface, &nf, NULL);
    // All of them: a driver may list its HDR10 formats after dozens of others. One buffer, kept between rebuilds.
    static VkSurfaceFormatKHR *fmts;
    static uint32_t fmts_cap;
    if (nf > fmts_cap) {
        VkSurfaceFormatKHR *grown = realloc(fmts, nf * sizeof *fmts);
        if (grown) fmts = grown, fmts_cap = nf;
    }
    if (nf > fmts_cap) nf = fmts_cap;
    if (nf) vkGetPhysicalDeviceSurfaceFormatsKHR(c->phys, g_surface, &nf, fmts);
    if (!nf) return 0;
    vk_scene_audit_swapchain_formats(fmts, nf);
    // UNORM: the blit writes the bytes the game wrote (no sRGB encode). TOTK_HDR: HDR10 when the surface offers it.
    VkSurfaceFormatKHR sf = fmts[0];
    int hdr = vk_hdr_surface_format(fmts, nf, &sf), sdr10 = 0, found = hdr;
    if (!found) {
        sdr10 = vk_color_sdr10_surface_format(fmts, nf, &sf);
        found = sdr10;
    }
    for (uint32_t i = 0; i < nf && !found; i++)
        if (fmts[i].format == VK_FORMAT_B8G8R8A8_UNORM && fmts[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) { sf = fmts[i]; found = 1; }
    for (uint32_t i = 0; i < nf && !found; i++)
        if (fmts[i].format == VK_FORMAT_R8G8B8A8_UNORM && fmts[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) { sf = fmts[i]; found = 1; }
    // Frame generation's pair holds two images acquired at once (the generated picture's blit waits while the game's
    // frame is blitted): one image more, while frame_gen names a generator
    int fg_images = vk_fg_engine() != VK_FG_OFF;
    uint32_t count = caps.minImageCount + 1 + (fg_images ? 1u : 0u);
    if (caps.maxImageCount && count > caps.maxImageCount) count = caps.maxImageCount;
    if (count > 8) count = caps.minImageCount > 8 ? caps.minImageCount : 8;   // enough, but never below the minimum

    vk_queue_lock();
    vkDeviceWaitIdle(c->device);
    VkSwapchainKHR old = g_sc;
    VkSwapchainLatencyCreateInfoNV sci = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_LATENCY_CREATE_INFO_NV,
        .latencyModeEnable = VK_TRUE
    };
    int want_fs = gfx_cfg_fullscreen();
    uint64_t fs_pnext_buf[16];
    void *base_pnext = (c->has_nv_reflex) ? (void *)&sci : NULL;
    unsigned focus_seq = gfx_window_focus_messages();
    if (focus_seq != g_sc_focus_seq) g_fse_refused = 0;
    g_sc_focus_seq = focus_seq;
    // Only exclusive fullscreen chains anything: a windowed or borderless swapchain is left to the driver's default
    void *fs_pnext = want_fs == GFX_FS_EXCLUSIVE && gfx_window_focused() && !g_fse_refused
                         ? wsys_swapchain_pnext(fs_pnext_buf, sizeof fs_pnext_buf, ext, base_pnext) : base_pnext;
    release_exclusive(c);
    VkSwapchainCreateInfoKHR ci = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .pNext = fs_pnext,
        .surface = g_surface, .minImageCount = count,
        .imageFormat = sf.format, .imageColorSpace = sf.colorSpace, .imageExtent = ext, .imageArrayLayers = 1,
        .imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                      VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,   // every surface supports it (the menu overlay draws into it)
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE, .preTransform = caps.currentTransform,
        .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, .presentMode = pick_present_mode(c->phys), .clipped = VK_TRUE,
        .oldSwapchain = old};
    VkSwapchainKHR replacement = VK_NULL_HANDLE;
    VkResult r = vkCreateSwapchainKHR(c->device, &ci, NULL, &replacement);
    int exclusive = 0;
    if (fs_pnext != base_pnext) {
        exclusive = r == VK_SUCCESS && wsys_fs_exclusive(c->device, replacement, 1);
        if (!exclusive) {   // the borderless swapchain instead
            if (r != VK_SUCCESS) rt_log("gfx: no swapchain for exclusive fullscreen (%d), the window stays borderless", (int)r);
            else vkDestroySwapchainKHR(c->device, replacement, NULL);
            g_fse_refused = 1;
            destroy_swapchain_locked(c);
            ci.pNext = base_pnext;
            ci.oldSwapchain = replacement = VK_NULL_HANDLE;
            r = vkCreateSwapchainKHR(c->device, &ci, NULL, &replacement);
        }
    }
    if (r != VK_SUCCESS) {
        rt_log("gfx: vkCreateSwapchainKHR failed (%d)", (int)r);
        // old was retired by this call. Drop it and retry with oldSwapchain = NULL at the next present, rather
        // than acquiring its released images or passing the retired handle into another create.
        destroy_swapchain_locked(c);
        vk_queue_unlock();
        return 0;
    }
    destroy_swapchain_locked(c);
    g_sc = replacement;
    g_fse_active = exclusive;
    if (!setup_swapchain_images(c, sf.format)) {
        destroy_swapchain_locked(c);
        vk_queue_unlock();
        return 0;
    }
    plat_xchg32(&g_fs_got, want_fs != GFX_FS_EXCLUSIVE || g_fse_active || wsys_exclusive_shown() ? want_fs
                                                                                                 : GFX_FS_BORDERLESS);
    g_fg_images = fg_images;
    present_mode_created(ci.presentMode);
    g_sc_fmt = sf.format;
    g_sc_hdr = hdr;
    vk_hdr_set_active(hdr);
    vk_color_sdr10_set_active(sdr10);
    if (hdr) vk_hdr_metadata(g_sc, 1);
    g_sc_ext = ext;
    free_capture();
    vk_queue_unlock();
    if (fg_images) {
        static uint32_t said;
        if (said != g_sc_n)
            said = g_sc_n, rt_log("gfx: swapchain of %u images (minimum %u; one more for frame generation's pair)", g_sc_n,
                                  caps.minImageCount);
    }
    // The Reflex sleep mode belongs to the swapchain: a new one (resize, fullscreen, out of date) starts with low
    // latency off, so the mode is set on it again even though the setting did not change.
    g_reflex_mode = -1;
    reflex_apply_locked();
    return 1;
}

// Returns 1 with a usable swapchain, 0 when the window has no area (minimised). Called with g_pl held. The stale mark
// goes before the surface is read: a resize during the build keeps it. The switch to fullscreen at start lands there
// on the window thread, and the driver does not report the swapchain as out of date.
static int create_swapchain(void) {
    plat_xchg32(&g_dirty, 0);
    if (build_swapchain()) return 1;
    plat_xchg32(&g_dirty, 1);
    return 0;
}

static void sync_barrier(VkCommandBuffer cb, VkImage img, VkImageLayout from, VkImageLayout to, VkPipelineStageFlags2 s0,
                         VkAccessFlags2 a0, VkPipelineStageFlags2 s1, VkAccessFlags2 a1) {
    VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, .srcStageMask = s0, .srcAccessMask = a0,
                               .dstStageMask = s1, .dstAccessMask = a1, .oldLayout = from, .newLayout = to,
                               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .image = img, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &d);
}

static int ensure_capture_buffer(void) {
    VkCtx *c = vk_ctx();
    VkDeviceSize need = (VkDeviceSize)g_sc_ext.width * g_sc_ext.height * 4;
    if (g_cap_buf && g_cap_size == need) return 1;
    free_capture();
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = need, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                  .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VmaAllocationInfo info;
    if (vmaCreateBuffer(c->vma, &bi, &ai, &g_cap_buf, &g_cap_alloc, &info) != VK_SUCCESS) { g_cap_buf = VK_NULL_HANDLE; return 0; }
    g_cap_ptr = info.pMappedData;
    g_cap_size = need;
    return g_cap_ptr != NULL;
}

void vk_thumbs_enable(int n) {
    plat_rmutex_lock(&g_pl);
    if (!g_th_n && n > 0 && (g_th_tag = calloc((size_t)n, sizeof *g_th_tag))) g_th_n = n;
    plat_rmutex_unlock(&g_pl);
}

void vk_thumbs_frame(uint64_t frame) {
    plat_rmutex_lock(&g_pl);
    g_th_frame = frame;
    plat_rmutex_unlock(&g_pl);
}

static void free_thumbs(void) {
    VkCtx *c = vk_ctx();
    if (g_th_img && c) vmaDestroyImage(c->vma, g_th_img, g_th_img_alloc);
    if (g_th_buf && c) vmaDestroyBuffer(c->vma, g_th_buf, g_th_alloc);
    g_th_img = VK_NULL_HANDLE, g_th_buf = VK_NULL_HANDLE, g_th_ptr = NULL;
    if (g_th_tag) memset(g_th_tag, 0, sizeof *g_th_tag * (size_t)g_th_n);
    memset(g_th_pending, 0, sizeof g_th_pending);
}

// The ring and the blit target in the swapchain's format; allocated on the first present, the image again when the
// swapchain format changes. A failure turns the thumbnails off for the session.
static int ensure_thumbs(void) {
    if (!g_th_n || g_th_failed || !g_th_frame) return 0;
    VkCtx *c = vk_ctx();
    if (!g_th_buf) {
        VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = TH_BYTES * (VkDeviceSize)g_th_n,
                                 .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
        VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                      .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT};
        VmaAllocationInfo info;
        if (vmaCreateBuffer(c->vma, &bi, &ai, &g_th_buf, &g_th_alloc, &info) != VK_SUCCESS || !info.pMappedData) {
            if (g_th_buf) vmaDestroyBuffer(c->vma, g_th_buf, g_th_alloc);
            g_th_buf = VK_NULL_HANDLE;
            g_th_failed = 1;
            rt_log("gfx: flight thumbnails off: no host-visible ring of %llu MB", (unsigned long long)(bi.size >> 20));
            return 0;
        }
        g_th_ptr = info.pMappedData;
    }
    // an HDR10 swapchain blits into RGBA8: its PQ codes, flat-looking but readable as bytes
    VkFormat tf = g_sc_hdr ? VK_FORMAT_R8G8B8A8_UNORM : g_sc_fmt;
    if (g_th_img && g_th_fmt != tf) {
        vmaDestroyImage(c->vma, g_th_img, g_th_img_alloc);   // the previous present's fence was waited for: idle
        g_th_img = VK_NULL_HANDLE;
    }
    if (!g_th_img) {
        VkImageCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = tf,
                                .extent = {FLIGHT_THUMB_W, FLIGHT_THUMB_H, 1}, .mipLevels = 1, .arrayLayers = 1,
                                .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                                .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
        VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
        if (vmaCreateImage(c->vma, &ci, &ai, &g_th_img, &g_th_img_alloc, NULL) != VK_SUCCESS) {
            g_th_img = VK_NULL_HANDLE;
            g_th_failed = 1;
            rt_log("gfx: flight thumbnails off: no %ux%u image", FLIGHT_THUMB_W, FLIGHT_THUMB_H);
            return 0;
        }
        g_th_fmt = tf;
    }
    return 1;
}

// dst (TRANSFER_SRC, the swapchain image just written) -> thumbnail image -> ring slot of g_th_frame.
static void record_thumb(VkCommandBuffer cb, VkImage dst, unsigned fence_slot) {
    uint64_t f = g_th_frame;
    unsigned ring = (unsigned)(f % (uint64_t)g_th_n);
    g_th_tag[ring] = 0;   // under g_pl: vk_thumbs_read no longer hands this slot out
    sync_barrier(cb, g_th_img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                 0, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkImageBlit region = {
        .srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .srcOffsets = {{0, 0, 0}, {(int)g_sc_ext.width, (int)g_sc_ext.height, 1}},
        .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .dstOffsets = {{0, 0, 0}, {FLIGHT_THUMB_W, FLIGHT_THUMB_H, 1}}};
    vkCmdBlitImage(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_th_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region,
                   VK_FILTER_LINEAR);
    sync_barrier(cb, g_th_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                 VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                 VK_ACCESS_2_TRANSFER_READ_BIT);
    VkBufferImageCopy bc = {.bufferOffset = TH_BYTES * ring, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                            .imageExtent = {FLIGHT_THUMB_W, FLIGHT_THUMB_H, 1}};
    vkCmdCopyImageToBuffer(cb, g_th_img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_th_buf, 1, &bc);
    VkMemoryBarrier2 mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                           .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT, .dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT,
                           .dstAccessMask = VK_ACCESS_2_HOST_READ_BIT};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &mb};
    vkCmdPipelineBarrier2(cb, &d);
    g_th_pending[fence_slot] = f;
    g_th_frame = 0;
}

int vk_thumbs_read(uint64_t frame, uint8_t *rgba) {
    int ok = 0;
    plat_rmutex_lock(&g_pl);
    if (g_th_n && g_th_ptr && frame) {
        unsigned ring = (unsigned)(frame % (uint64_t)g_th_n);
        if (g_th_tag[ring] == frame) {
            VkCtx *c = vk_ctx();
            vmaInvalidateAllocation(c->vma, g_th_alloc, TH_BYTES * ring, TH_BYTES);
            memcpy(rgba, g_th_ptr + TH_BYTES * ring, TH_BYTES);
            ok = g_th_fmt == VK_FORMAT_B8G8R8A8_UNORM || g_th_fmt == VK_FORMAT_B8G8R8A8_SRGB ? 2 : 1;
        }
    }
    plat_rmutex_unlock(&g_pl);
    if (ok == 2)
        for (size_t i = 0; i < TH_BYTES; i += 4) {
            uint8_t t = rgba[i];
            rgba[i] = rgba[i + 2], rgba[i + 2] = t;
        }
    return ok != 0;
}

// The swapchain image as it is now into the capture buffer; last, stage and write follow its layout and last access.
static void record_capture(VkCommandBuffer cb, VkImage dst, VkImageLayout *last, VkPipelineStageFlags2 *stage,
                           VkAccessFlags2 *write) {
    sync_barrier(cb, dst, *last, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *stage, *write, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                 VK_ACCESS_2_TRANSFER_READ_BIT);
    VkBufferImageCopy bc = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                            .imageExtent = {g_sc_ext.width, g_sc_ext.height, 1}};
    vkCmdCopyImageToBuffer(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_cap_buf, 1, &bc);
    *last = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    *stage = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    *write = 0;
}

// The overlay (draw: menu_overlay_draw, or for a photo menu_overlay_photo_draw) onto the swapchain image. last, stage and
// write as for record_capture. HDR10: it goes into vk_hdr.c's RGBA8 image, which is then blended onto the swapchain
// image at the HUD's white. 0 when that image cannot be had: nothing is drawn.
static int record_overlay(VkCommandBuffer cb, uint32_t idx, void (*draw)(VkCommandBuffer), VkImageLayout *last,
                          VkPipelineStageFlags2 *stage, VkAccessFlags2 *write) {
    VkImageView menu_view = g_sc_hdr ? vk_hdr_ui_target(cb, g_sc_ext.width, g_sc_ext.height) : VK_NULL_HANDLE;
    if (g_sc_hdr && !menu_view) return 0;
    sync_barrier(cb, g_sc_img[idx], *last, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, *stage, *write,
                 VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                 VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    VkRenderingAttachmentInfo ca = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
                                    .imageView = menu_view ? menu_view : g_sc_view[idx],
                                    .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                    .loadOp = menu_view ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD,
                                    .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
    VkRenderingInfo ri = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, g_sc_ext}, .layerCount = 1,
                          .colorAttachmentCount = 1, .pColorAttachments = &ca};
    vkCmdBeginRendering(cb, &ri);
    draw(cb);
    vkCmdEndRendering(cb);
    if (menu_view) vk_hdr_ui_compose(cb, g_sc_view[idx], g_sc_fmt, g_sc_ext.width, g_sc_ext.height);
    *last = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    *stage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    *write = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    return 1;
}

// The swapchain's 4-byte pixels to sRGB RGBA bytes, in place allowed: what save_capture writes and the recorder encodes.
static void sc_to_rgba8(const uint8_t *in, uint8_t *out, size_t px, VkFormat fmt, int hdr, int fast) {
    int a2r = fmt == VK_FORMAT_A2R10G10B10_UNORM_PACK32;
    if (hdr && (fmt == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || a2r))
        (fast ? vk_hdr_to_srgb8_fast : vk_hdr_to_srgb8)(in, out, px, a2r);
    else if (fmt == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || a2r) vk_color_sdr10_to_srgb8(in, out, px, a2r);
    else {
        int bgra = fmt == VK_FORMAT_B8G8R8A8_UNORM || fmt == VK_FORMAT_B8G8R8A8_SRGB;
        for (size_t i = 0; i < px * 4; i += 4) {
            uint8_t r = in[i + (bgra ? 2 : 0)], g = in[i + 1], b = in[i + (bgra ? 0 : 2)];
            out[i] = r, out[i + 1] = g, out[i + 2] = b, out[i + 3] = 255;
        }
    }
}

static void free_recvid(void) {
    VkCtx *c = vk_ctx();
    plat_mutex_lock(&g_rv_read);
    for (int i = 0; i < RV_SLOTS; i++) __atomic_store_n(&g_rv_tag[i], 0, __ATOMIC_RELEASE);
    if (g_rv_img && c) vmaDestroyImage(c->vma, g_rv_img, g_rv_img_alloc);
    if (g_rv_buf && c) vmaDestroyBuffer(c->vma, g_rv_buf, g_rv_alloc);
    g_rv_img = VK_NULL_HANDLE, g_rv_buf = VK_NULL_HANDLE, g_rv_ptr = NULL;
    plat_mutex_unlock(&g_rv_read);
    memset(g_rv_pending, 0, sizeof g_rv_pending);
}

// The ring (about 10 MB) on the first recorded present, the blit target again when the swapchain format changes. A
// 10-bit swapchain keeps its format when the GPU can blit into it, so the encoder converts PQ or 10-bit SDR exactly as
// screenshots do; otherwise RGBA8. A failure turns the recorder's video off for the session.
static int ensure_recvid(void) {
    if (g_rv_failed) return 0;
    VkCtx *c = vk_ctx();
    if (!g_rv_buf) {
        VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = RV_BYTES * RV_SLOTS,
                                 .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
        VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                      .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT};
        VmaAllocationInfo info;
        if (vmaCreateBuffer(c->vma, &bi, &ai, &g_rv_buf, &g_rv_alloc, &info) != VK_SUCCESS || !info.pMappedData) {
            if (g_rv_buf) vmaDestroyBuffer(c->vma, g_rv_buf, g_rv_alloc);
            g_rv_buf = VK_NULL_HANDLE;
            g_rv_failed = 1;
            rt_log("gfx: problem recorder video off: no host-visible ring of %llu MB", (unsigned long long)(bi.size >> 20));
            return 0;
        }
        g_rv_ptr = info.pMappedData;
    }
    VkFormat tf = VK_FORMAT_R8G8B8A8_UNORM;
    if (g_sc_fmt == VK_FORMAT_B8G8R8A8_UNORM || g_sc_fmt == VK_FORMAT_R8G8B8A8_UNORM || g_sc_fmt == VK_FORMAT_B8G8R8A8_SRGB ||
        g_sc_fmt == VK_FORMAT_R8G8B8A8_SRGB)
        tf = g_sc_fmt;   // the same format: the bytes as shown, no sRGB decode on the way
    else if (g_sc_fmt == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || g_sc_fmt == VK_FORMAT_A2R10G10B10_UNORM_PACK32) {
        VkFormatProperties fp;
        vkGetPhysicalDeviceFormatProperties(c->phys, g_sc_fmt, &fp);
        if (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT) tf = g_sc_fmt;
    }
    if (g_rv_img && g_rv_fmt != tf) {
        vmaDestroyImage(c->vma, g_rv_img, g_rv_img_alloc);   // the previous present's fence was waited for: idle
        g_rv_img = VK_NULL_HANDLE;
    }
    if (!g_rv_img) {
        VkImageCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = tf,
                                .extent = {PROBLEM_VID_MAX_W, PROBLEM_VID_MAX_H, 1}, .mipLevels = 1, .arrayLayers = 1,
                                .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                                .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
        VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
        if (vmaCreateImage(c->vma, &ci, &ai, &g_rv_img, &g_rv_img_alloc, NULL) != VK_SUCCESS) {
            g_rv_img = VK_NULL_HANDLE;
            g_rv_failed = 1;
            rt_log("gfx: problem recorder video off: no %ux%u image", PROBLEM_VID_MAX_W, PROBLEM_VID_MAX_H);
            return 0;
        }
        g_rv_fmt = tf;
    }
    return 1;
}

// dst (the swapchain image, the picture at to = {x, y, w, h}, in layout *last) -> recorder image -> the next ring slot.
// The copy keeps the picture's aspect ratio inside PROBLEM_VID_MAX_W x PROBLEM_VID_MAX_H, with even sides.
static void record_vid(VkCommandBuffer cb, VkImage dst, unsigned fence_slot, const int to[4], uint64_t frame,
                       VkImageLayout *last, VkPipelineStageFlags2 *last_stage, VkAccessFlags2 *last_write) {
    if (to[2] <= 0 || to[3] <= 0) return;
    int w = PROBLEM_VID_MAX_W, h = (int)((int64_t)PROBLEM_VID_MAX_W * to[3] / to[2]);
    if (h > PROBLEM_VID_MAX_H) h = PROBLEM_VID_MAX_H, w = (int)((int64_t)PROBLEM_VID_MAX_H * to[2] / to[3]);
    w &= ~1, h &= ~1;
    if (w < 2 || h < 2) return;
    uint32_t seq = ++g_rv_seq;
    if (!seq) seq = g_rv_seq = 1;   // 0 means none
    unsigned ring = seq % RV_SLOTS;
    __atomic_store_n(&g_rv_tag[ring], 0, __ATOMIC_RELEASE);   // before the GPU may write it: readers drop their copy
    g_rv_meta[ring].w = w, g_rv_meta[ring].h = h, g_rv_meta[ring].fmt = g_rv_fmt, g_rv_meta[ring].hdr = g_sc_hdr;
    g_rv_meta[ring].t_ns = kern_now_ns(), g_rv_meta[ring].frame = frame;
    sync_barrier(cb, dst, *last, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *last_stage, *last_write,
                 VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    sync_barrier(cb, g_rv_img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                 0, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkImageBlit region = {
        .srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .srcOffsets = {{to[0], to[1], 0}, {to[0] + to[2], to[1] + to[3], 1}},
        .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .dstOffsets = {{0, 0, 0}, {w, h, 1}}};
    vkCmdBlitImage(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_rv_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region,
                   VK_FILTER_LINEAR);
    sync_barrier(cb, g_rv_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                 VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                 VK_ACCESS_2_TRANSFER_READ_BIT);
    VkBufferImageCopy bc = {.bufferOffset = RV_BYTES * ring, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                            .imageExtent = {(uint32_t)w, (uint32_t)h, 1}};
    vkCmdCopyImageToBuffer(cb, g_rv_img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_rv_buf, 1, &bc);
    VkMemoryBarrier2 mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                           .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT, .dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT,
                           .dstAccessMask = VK_ACCESS_2_HOST_READ_BIT};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &mb};
    vkCmdPipelineBarrier2(cb, &d);
    g_rv_pending[fence_slot] = seq;
    *last = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    *last_stage = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    *last_write = 0;
}

uint32_t vk_recvid_newest(void) { return __atomic_load_n(&g_rv_newest, __ATOMIC_ACQUIRE); }

int vk_recvid_read(uint32_t seq, uint8_t *rgba, int *w, int *h, uint64_t *t_ns, uint64_t *frame) {
    unsigned ring = seq % RV_SLOTS;
    if (!seq || __atomic_load_n(&g_rv_tag[ring], __ATOMIC_ACQUIRE) != seq) return 0;
    plat_mutex_lock(&g_rv_read);
    uint8_t *ptr = g_rv_ptr;
    int mw = g_rv_meta[ring].w, mh = g_rv_meta[ring].h, hdr = g_rv_meta[ring].hdr;
    VkFormat fmt = g_rv_meta[ring].fmt;
    uint64_t t = g_rv_meta[ring].t_ns, f = g_rv_meta[ring].frame;
    VkCtx *c = vk_ctx();
    int ok = ptr && c && mw > 0 && mh > 0;
    if (ok) {
        vmaInvalidateAllocation(c->vma, g_rv_alloc, RV_BYTES * ring, RV_BYTES);
        memcpy(rgba, ptr + RV_BYTES * ring, (size_t)mw * (size_t)mh * 4);
    }
    plat_mutex_unlock(&g_rv_read);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (!ok || __atomic_load_n(&g_rv_tag[ring], __ATOMIC_ACQUIRE) != seq) return 0;   // overwritten while copying
    sc_to_rgba8(rgba, rgba, (size_t)mw * (size_t)mh, fmt, hdr, 1);
    *w = mw, *h = mh, *t_ns = t, *frame = f;
    return 1;
}

void vk_present_capture(int on) {
    plat_rmutex_lock(&g_pl);
    g_capture = on;
    if (!on) g_cap_valid = 0;
    plat_rmutex_unlock(&g_pl);
}

int vk_present_captured(const uint8_t **px, int *w, int *h, VkFormat *fmt) {
    plat_rmutex_lock(&g_pl);
    int ok = g_cap_valid;
    if (ok) { *px = g_cap_ptr; *w = g_cap_w; *h = g_cap_h; *fmt = g_sc_fmt; }
    plat_rmutex_unlock(&g_pl);
    return ok;
}

// The captured swapchain image as a PNG (the menu's test hook and the screenshot key), RGBA with opaque alpha.
static int save_capture(const char *path) {
    size_t n = (size_t)g_cap_w * (size_t)g_cap_h * 4;
    uint8_t *px = malloc(n);
    if (!px) return 0;
    sc_to_rgba8(g_cap_ptr, px, n / 4, g_sc_fmt, g_sc_hdr, 0);
    int ok = rt_write_png_try(path, px, (uint32_t)g_cap_w, (uint32_t)g_cap_h);
    free(px);
    if (ok) rt_log("gfx: shot %s (%dx%d)", path, g_cap_w, g_cap_h);
    return ok;
}

// The screenshot of the game's own picture (TOTK_SCREENSHOT_SIZE=game): the picture before it is scaled to the window,
// in the swapchain's format, so a game resolution above the window's gives a photo larger than the screen. Image and
// buffer live for one photo: an 8K picture takes 130 MB twice.
static struct {
    VkImage img;
    VmaAllocation img_alloc;
    VkBuffer buf;
    VmaAllocation buf_alloc;
    uint8_t *px;
    int w, h;
} g_photo;

static void photo_free(void) {
    VkCtx *c = vk_ctx();
    if (g_photo.img && c) vmaDestroyImage(c->vma, g_photo.img, g_photo.img_alloc);
    if (g_photo.buf && c) vmaDestroyBuffer(c->vma, g_photo.buf, g_photo.buf_alloc);
    memset(&g_photo, 0, sizeof g_photo);
}

static int photo_make(int w, int h) {
    VkCtx *c = vk_ctx();
    VkFormatProperties fp;
    vkGetPhysicalDeviceFormatProperties(c->phys, g_sc_fmt, &fp);
    const VkFormatFeatureFlags need = VK_FORMAT_FEATURE_BLIT_DST_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT;
    if ((fp.optimalTilingFeatures & need) != need) return 0;
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = g_sc_fmt,
                            .extent = {(uint32_t)w, (uint32_t)h, 1}, .mipLevels = 1, .arrayLayers = 1,
                            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    VmaAllocationCreateInfo ia = {.usage = VMA_MEMORY_USAGE_AUTO};
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = (VkDeviceSize)w * (VkDeviceSize)h * 4,
                             .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo ba = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                  .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VmaAllocationInfo info = {0};
    if (vmaCreateImage(c->vma, &ii, &ia, &g_photo.img, &g_photo.img_alloc, NULL) != VK_SUCCESS) g_photo.img = VK_NULL_HANDLE;
    else if (vmaCreateBuffer(c->vma, &bi, &ba, &g_photo.buf, &g_photo.buf_alloc, &info) != VK_SUCCESS)
        g_photo.buf = VK_NULL_HANDLE;
    if (!info.pMappedData) {
        photo_free();
        return 0;
    }
    g_photo.px = info.pMappedData, g_photo.w = w, g_photo.h = h;
    return 1;
}

// The picture (rect of src, which is in GENERAL or TRANSFER_SRC as the present got it) into the photo's buffer.
static void photo_record(VkCommandBuffer cb, VkImage src, int general, const int rect[4]) {
    const VkPipelineStageFlags2 XF = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    VkImageLayout from = general ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    sync_barrier(cb, g_photo.img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, XF, 0, XF,
                 VK_ACCESS_2_TRANSFER_WRITE_BIT);
    if (general)
        sync_barrier(cb, src, from, from, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, XF,
                     VK_ACCESS_2_TRANSFER_READ_BIT);
    VkImageBlit region = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                          .srcOffsets = {{rect[0], rect[1], 0}, {rect[0] + rect[2], rect[1] + rect[3], 1}},
                          .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                          .dstOffsets = {{0, 0, 0}, {g_photo.w, g_photo.h, 1}}};
    vkCmdBlitImage(cb, src, from, g_photo.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region, VK_FILTER_NEAREST);
    if (general)   // later submissions that write the source wait for the blit's read
        sync_barrier(cb, src, from, from, XF, 0, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0);
    sync_barrier(cb, g_photo.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, XF,
                 VK_ACCESS_2_TRANSFER_WRITE_BIT, XF, VK_ACCESS_2_TRANSFER_READ_BIT);
    VkBufferImageCopy bc = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                            .imageExtent = {(uint32_t)g_photo.w, (uint32_t)g_photo.h, 1}};
    vkCmdCopyImageToBuffer(cb, g_photo.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_photo.buf, 1, &bc);
}

// A screenshot from w x h swapchain-format pixels. pic is where the game's picture lies in them: with a crop set the
// shape is cut out of that part, so black bars beside the picture never count as part of it.
static int save_photo(const char *path, const uint8_t *in, int w, int h, const int pic[4]) {
    int cut[4] = {0, 0, w, h}, c[4];
    const int card = screenshot_card();
    if (card ? outfit_card_rect(pic[2], pic[3], c) : screenshot_crop(pic[2], pic[3], c)) cut[0] = pic[0] + c[0], cut[1] = pic[1] + c[1], cut[2] = c[2], cut[3] = c[3];
    uint8_t *px = malloc((size_t)cut[2] * (size_t)cut[3] * 4);
    if (!px) return 0;
    for (int y = 0; y < cut[3]; y++)
        sc_to_rgba8(in + ((size_t)(cut[1] + y) * (size_t)w + (size_t)cut[0]) * 4, px + (size_t)y * (size_t)cut[2] * 4,
                    (size_t)cut[2], g_sc_fmt, g_sc_hdr, 0);
    int ok = card ? outfit_card_write(path, px, cut[2], cut[3]) : rt_write_png_try(path, px, (uint32_t)cut[2], (uint32_t)cut[3]);
    free(px);
    if (ok) rt_log("gfx: shot %s (%dx%d)", path, cut[2], cut[3]);
    return ok;
}

// The rectangle {x, y, w, h} of a dw x dh swapchain image the cw x ch picture goes into: the whole image with
// TOTK_ASPECT=stretch, else (fit, the default) the largest one of the picture's own aspect ratio, centred (a 16:9 picture
// on the Steam Deck's 1280x800 screen gets bars of 40 rows above and below; a 16:9 picture in a 21:9 window, bars at the
// sides).
// Where the last present put the picture, as fractions of the swapchain (x, y, w, h): menu_cursor.c's pointer
static float g_pic[4];
static volatile int32_t g_pic_ok;
int gfx_picture_rect(float out[4]) {
    if (!__atomic_load_n(&g_pic_ok, __ATOMIC_ACQUIRE)) return 0;
    memcpy(out, g_pic, sizeof g_pic);
    return 1;
}

void gfx_fit_rect(int cw, int ch, int dw, int dh, int out[4]) {
    out[0] = out[1] = 0, out[2] = dw, out[3] = dh;
    if (cw <= 0 || ch <= 0 || !strcmp(cfg_value("TOTK_ASPECT"), "stretch")) return;
    if ((int64_t)dw * ch > (int64_t)dh * cw) out[2] = (int)(((int64_t)dh * cw + ch / 2) / ch);   // window wider: pillarbox
    else out[3] = (int)(((int64_t)dw * ch + cw / 2) / cw);                                        // taller: letterbox
    // A side of the window's parity keeps the two bars equal; a picture one pixel short of the window fills it
    out[2] += (dw - out[2]) & 1, out[3] += (dh - out[3]) & 1;
    out[0] = (dw - out[2]) / 2, out[1] = (dh - out[3]) / 2;
}

// Quick load (quicksave.c) holds the window on its last picture while it drives the game's load menu underneath:
// no new frame is presented until gfx_present_hold(0), as while the window is minimized.
static volatile int32_t g_hold;
void gfx_present_hold(int on) { plat_xchg32(&g_hold, on != 0); }

// The acquired image and its semaphore belong to this submit. On an allocation error vkQueueSubmit2
// leaves them untouched, so retry the same work once. Skipping the slot would leave its reset fence
// without a submission to signal it and stall every present when that slot comes around again.
static void submit_present(VkCtx *c, const VkSubmitInfo2 *si, VkFence fence) {
    VkResult r = vkResetFences(c->device, 1, &fence);
    if (r != VK_SUCCESS) {
        vk_device_fault_report(r);
        rt_fatal("gfx: present fence reset failed (%d)", (int)r);
    }
    vk_queue_lock();
    r = vkQueueSubmit2(c->gfx_queue, 1, si, fence);
    VkResult first = r;
    if (r == VK_ERROR_OUT_OF_HOST_MEMORY || r == VK_ERROR_OUT_OF_DEVICE_MEMORY)
        r = vkQueueSubmit2(c->gfx_queue, 1, si, fence);
    vk_queue_unlock();
    if (r != VK_SUCCESS) {
        vk_device_fault_report(r);
        rt_fatal("gfx: present submit failed (%d)", (int)r);
    }
    if (first != VK_SUCCESS) rt_log("gfx: present submit recovered after allocation error (%d)", (int)first);
}

// pair: 0 a present of its own; 1 frame generation's generated picture, the first of a pair; 2 the game's frame after
// it, which leaves the first blit's present waiting in front of its own and draws the menu as that blit laid it out.
// Returns 1 when the blit was submitted.
static int present_image(VkImage src, VkImageLayout layout, VkFormat fmt, int w, int h, const int crop[4], int defer,
                         int pair) {
    int general = layout == VK_IMAGE_LAYOUT_GENERAL, done = 0;
    gfx_window_start();
    VkCtx *c = vk_ctx();
    plat_rmutex_lock(&g_pl);
    if (pair != 2) flip_locked();
    if (plat_cas32(&g_hold, 0, 0)) goto out;
    if (gfx_window_focus_messages() != g_sc_focus_seq && gfx_cfg_fullscreen() == GFX_FS_EXCLUSIVE &&
        (g_fse_active || gfx_window_focused()))
        plat_xchg32(&g_dirty, 1);   // exclusive fullscreen is given back on Alt+Tab and taken again in front
    if (!g_sc || plat_cas32(&g_dirty, 0, 0)) {
        if (!wsys_minimized() && !create_swapchain() && !g_sc) goto out;
    }
    if (wsys_minimized() || !g_sc) goto out;
    unsigned slot = g_frame % FRAMES;
    VkResult fr = vkWaitForFences(c->device, 1, &g_fence[slot], VK_TRUE, 5000000000ull);
    if (fr == VK_TIMEOUT) {
        rt_log("gfx: present fence wait timed out");
        goto out;
    }
    if (fr != VK_SUCCESS) {
        vk_device_fault_report(fr);
        rt_fatal("gfx: present fence wait failed (%d; device lost?)", (int)fr);
    }
    __atomic_store_n(&g_src[slot].busy, 0, __ATOMIC_RELEASE);
    uint32_t idx = 0;
    VkResult r = vkAcquireNextImageKHR(c->device, g_sc, 1000000000ull, g_acquire[slot], VK_NULL_HANDLE, &idx);
    if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT) {
        if (r == VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT) exclusive_lost();
        plat_xchg32(&g_dirty, 1);
        if (!create_swapchain()) goto out;
        r = vkAcquireNextImageKHR(c->device, g_sc, 1000000000ull, g_acquire[slot], VK_NULL_HANDLE, &idx);
    }
    vk_device_fault_report(r);
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) goto out;     // lost, not ready: skip the frame
    if (r == VK_SUBOPTIMAL_KHR) plat_xchg32(&g_dirty, 1);
    if (g_sc_hdr) vk_hdr_metadata(g_sc, 0);   // a changed peak or white goes to the display
    if (g_th_pending[slot]) {   // that fence has signalled: the thumbnail its submission wrote is complete
        g_th_tag[g_th_pending[slot] % (uint64_t)g_th_n] = g_th_pending[slot];
        g_th_pending[slot] = 0;
    }
    if (g_rv_pending[slot]) {   // and so is the recorder frame
        uint32_t seq = g_rv_pending[slot];
        __atomic_store_n(&g_rv_tag[seq % RV_SLOTS], seq, __ATOMIC_RELEASE);
        __atomic_store_n(&g_rv_newest, seq, __ATOMIC_RELEASE);
        g_rv_pending[slot] = 0;
    }

    int cx = 0, cy = 0, cw = w, ch = h;
    if (crop && crop[2] > 0 && crop[3] > 0) { cx = crop[0]; cy = crop[1]; cw = crop[2]; ch = crop[3]; }
    if (cx < 0) cx = 0;
    if (cy < 0) cy = 0;
    if (cx + cw > w) cw = w - cx;
    if (cy + ch > h) ch = h - cy;
    shader_groups_tick();
    look_auto_tick();   // before the readers below see the settings of this frame
    window_settings_live();
    // The menu overlay: laid out before recording (its first frame starts the ImGui back end and uploads the font)
    // The screenshot key and combo (screenshot.c): of a frame-generation pair, the game's own frame is saved, not the
    // generated one before it.
    char shot_path[PLAT_PATH_MAX + 64];
    int shot = pair != 1 && screenshot_pending(shot_path, sizeof shot_path);
    int report_shot = pair != 1 && problem_report_shot_wanted();   // a problem report's full-size screenshot
    const char *menu_shot = NULL;
    MenuTarget mt = {c->instance, c->phys, c->device, c->gfx_family, c->gfx_queue,
                     g_sc_hdr ? VK_FORMAT_R8G8B8A8_UNORM : g_sc_fmt, g_sc_ext.width,
                     g_sc_ext.height, cw, ch, g_scaler};
    int overlay;
    if (pair == 2) {
        overlay = g_sc_view[idx] && g_overlay_on;
    } else {
        overlay = g_sc_view[idx] &&
                  menu_overlay_frame(__atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED), &mt, &menu_shot);
        g_overlay_on = overlay;
    }
    int cap = (g_capture || menu_shot || shot || report_shot) && ensure_capture_buffer();
    // A clean screenshot is copied before the port's own overlays are drawn, except Inventory+'s screens (inv): those
    // stand in for the game's inventory, whose panels would look torn open without them. The other captures share the
    // buffer and want the window as it is, so together with one of them the picture keeps the overlays.
    int inv = shot && overlay && menu_overlay_photo();
    int early = cap && shot && overlay && !g_capture && !menu_shot && !report_shot && screenshot_clean();
    if (shot && !early && screenshot_card()) {   // an outfit card without its caption, or with the menu in it, is none
        screenshot_saved(0, shot_path);
        shot = 0;
    }
    int thumb = pair != 1 && g_th_n && ensure_thumbs();   // the flight recorder keeps the game's frames
    int vid = pair != 1 && problem_rec_due(kern_now_ns()) && ensure_recvid();

    VkCommandBuffer cb = g_cb[slot];
    vkResetCommandBuffer(cb, 0);
    VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                   .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    vkBeginCommandBuffer(cb, &bi);
    vk_prof_present_slot_begin(cb, slot);
    uint64_t crumb = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    vk_crumb(cb, VK_CRUMB_PRESENT, crumb);
    VkImage dst = g_sc_img[idx];
    sync_barrier(cb, dst, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, 0,
                 VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    const int rect[4] = {cx, cy, cw, ch};
    int to[4];   // where the picture goes in the swapchain image: {x, y, w, h}
    gfx_fit_rect(cw, ch, (int)g_sc_ext.width, (int)g_sc_ext.height, to);
    if (g_sc_ext.width && g_sc_ext.height) {
        for (int i = 0; i < 4; i++) g_pic[i] = (float)to[i] / (float)(i & 1 ? g_sc_ext.height : g_sc_ext.width);
        __atomic_store_n(&g_pic_ok, 1, __ATOMIC_RELEASE);
    }
    coop_view_shown(w, h, cx, cy, cw, ch, to, (int)g_sc_ext.width, (int)g_sc_ext.height);   // co-op: gfx_world_to_screen (coop_view.c)
    if (to[2] != (int)g_sc_ext.width || to[3] != (int)g_sc_ext.height) {   // black bars beside or above and below it
        VkClearColorValue black = {.float32 = {0, 0, 0, 1}};
        VkImageSubresourceRange all = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &all);
        sync_barrier(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                     VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                     VK_ACCESS_2_TRANSFER_WRITE_BIT);
    }
    // Scene-stage colour grading runs pre-HUD (vk_color_grade.c); on present we only encode PQ (HDR10) or
    // sRGB + dither for 10-bit SDR float HUD targets (old post-HUD vk_color_record is retired per Plan C).
    VkProfSpan p_enc = vk_prof_present_begin(cb, slot, PROF_COLOR_SDR10);
    VkImage graded = !general ? VK_NULL_HANDLE : g_sc_hdr ? vk_hdr_encode(cb, slot, src, fmt, rect)
                                                         : vk_color_sdr10_encode(cb, slot, src, fmt, rect);
    if (graded) vk_prof_present_end(cb, &p_enc);
    const int grect[4] = {0, 0, cw, ch};
    VkImage psrc = graded ? graded : src;
    VkFormat pfmt = graded ? VK_FORMAT_R16G16B16A16_SFLOAT : fmt;
    const int *prect = graded ? grect : rect;
    // FSR (TOTK_UPSCALER) when enlarging, sharp Catmull-Rom / Lanczos-3 (TOTK_DOWNSCALER) when shrinking, else blit
    VkProfSpan p_scl = vk_prof_present_begin(cb, slot, PROF_PRES_SCALE);
    int fsr = general && vk_fsr_record(cb, slot, psrc, pfmt, graded ? cw : w, graded ? ch : h, prect, dst, to);
    int down = !fsr && general && vk_scale_downscale(cb, slot, psrc, pfmt, graded ? (uint32_t)cw : w,
                                                     graded ? (uint32_t)ch : h, prect, dst, to, g_sc_hdr);
    g_scaler = fsr ? 2 : down ? 2 : (cw != to[2] || ch != to[3]);
    if (!fsr && !down) {
        if (general)   // a GENERAL source (vk_texture.c images): earlier submissions' writes become visible to the blit here
            sync_barrier(cb, psrc, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                         VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        VkImageBlit region = {
            .srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
            .srcOffsets = {{prect[0], prect[1], 0}, {prect[0] + cw, prect[1] + ch, 1}},
            .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .dstOffsets = {{to[0], to[1], 0}, {to[0] + to[2], to[1] + to[3], 1}}};
        vkCmdBlitImage(cb, psrc, general ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region, VK_FILTER_LINEAR);
        if (general)   // later submissions that write the source wait for the blit's read
            sync_barrier(cb, psrc, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, 0,
                         VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0);
    }
    vk_prof_present_end(cb, &p_scl);
    // Inventory+ is laid out for the window, so a photo with it is the window's size
    int photo = shot && !inv && screenshot_full_size() && (cw != to[2] || ch != to[3]) && photo_make(cw, ch);
    if (photo) photo_record(cb, psrc, general, prect);
    // last: the image's layout, and the stage and access of its last write, as each step leaves it
    VkImageLayout last = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    VkPipelineStageFlags2 last_stage = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    VkAccessFlags2 last_write = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    // the problem recorder's frame: the game's picture without the menu over it
    if (vid) record_vid(cb, dst, slot, to, crumb, &last, &last_stage, &last_write);
    if (early) {
        if (inv) record_overlay(cb, idx, menu_overlay_photo_draw, &last, &last_stage, &last_write);
        record_capture(cb, dst, &last, &last_stage, &last_write);
    }
    if (overlay) {
        VkProfSpan p_ov = vk_prof_present_begin(cb, slot, PROF_PRES_OVERLAY);
        overlay = record_overlay(cb, idx, menu_overlay_draw, &last, &last_stage, &last_write);
        vk_prof_present_end(cb, &p_ov);
    }
    if (cap && !early) record_capture(cb, dst, &last, &last_stage, &last_write);
    if (thumb) {
        if (last != VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)
            sync_barrier(cb, dst, last, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, last_stage, last_write,
                         VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        last = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        last_stage = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
        last_write = 0;
        record_thumb(cb, dst, slot);
    }
    sync_barrier(cb, dst, last, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, last_stage, last_write, VK_PIPELINE_STAGE_2_NONE, 0);
    vk_crumb(cb, VK_CRUMB_PRESENT_END, crumb);
    vkEndCommandBuffer(cb);

    VkSemaphoreSubmitInfo wait = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = g_acquire[slot],
                                  .stageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT};
    VkSemaphoreSubmitInfo sig = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = g_render_done[idx],
                                 .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
    VkCommandBufferSubmitInfo cbi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = cb};
    VkSubmitInfo2 si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2, .waitSemaphoreInfoCount = 1, .pWaitSemaphoreInfos = &wait,
                        .commandBufferInfoCount = 1, .pCommandBufferInfos = &cbi, .signalSemaphoreInfoCount = 1,
                        .pSignalSemaphoreInfos = &sig};
    submit_present(c, &si, g_fence[slot]);
    __atomic_store_n(&g_src[slot].img, (uint64_t)(uintptr_t)src, __ATOMIC_RELAXED);
    __atomic_store_n(&g_src[slot].frame, (uint64_t)g_frame, __ATOMIC_RELAXED);
    __atomic_store_n(&g_src[slot].tl_after, vk_sync_issued() + 1, __ATOMIC_RELAXED);
    __atomic_store_n(&g_src[slot].busy, 1, __ATOMIC_RELEASE);
    if (g_flip_n == 2) flip_one();   // (not reached: every blit but a pair's second flushes the waiting ones)
    g_flip_pid[g_flip_n] = g_blit_pid;   // the frame this blit shows (vk_reflex_present_frame)
    g_flip_gen[g_flip_n] = pair == 1;
    g_flip_idx[g_flip_n++] = idx;
    done = 1;
    if (!defer) flip_locked();
    g_frame++;
    int photo_ok = 0;
    if (photo && vkWaitForFences(c->device, 1, &g_fence[slot], VK_TRUE, 5000000000ull) == VK_SUCCESS) {
        vmaInvalidateAllocation(c->vma, g_photo.buf_alloc, 0, VK_WHOLE_SIZE);
        const int all[4] = {0, 0, g_photo.w, g_photo.h};
        photo_ok = save_photo(shot_path, g_photo.px, g_photo.w, g_photo.h, all);
        photo_free();
    }
    if (cap && r == VK_SUCCESS) {
        vkWaitForFences(c->device, 1, &g_fence[slot], VK_TRUE, 5000000000ull);
        vmaInvalidateAllocation(c->vma, g_cap_alloc, 0, VK_WHOLE_SIZE);
        g_cap_w = (int)g_sc_ext.width;
        g_cap_h = (int)g_sc_ext.height;
        g_cap_valid = 1;
        if (menu_shot) save_capture(menu_shot);
        if (shot)
            screenshot_saved(photo ? photo_ok : save_photo(shot_path, g_cap_ptr, g_cap_w, g_cap_h, to), shot_path);
        if (report_shot) {
            size_t px = (size_t)g_cap_w * (size_t)g_cap_h;
            uint8_t *rgba = malloc(px * 4);
            if (rgba) sc_to_rgba8(g_cap_ptr, rgba, px, g_sc_fmt, g_sc_hdr, 1);
            problem_report_shot(rgba, g_cap_w, g_cap_h);
        }
    } else {
        if (shot) screenshot_saved(photo_ok, shot_path);
        if (report_shot) problem_report_shot(NULL, 0, 0);
    }
out:
    plat_rmutex_unlock(&g_pl);
    return done;
}

int vk_present_reads(VkImage img, uint64_t *frame) {
    uint64_t done = vk_sync_fence_done();
    for (int i = 0; i < FRAMES; i++)
        if (__atomic_load_n(&g_src[i].busy, __ATOMIC_ACQUIRE) && __atomic_load_n(&g_src[i].img, __ATOMIC_RELAXED) ==
            (uint64_t)(uintptr_t)img && done < __atomic_load_n(&g_src[i].tl_after, __ATOMIC_RELAXED)) {
            *frame = __atomic_load_n(&g_src[i].frame, __ATOMIC_RELAXED);
            return 1;
        }
    return 0;
}

void vk_present_fault_log(void) {
    VkCtx *c = vk_ctx();
    for (int i = 0; i < FRAMES; i++) {
        if (!__atomic_load_n(&g_src[i].img, __ATOMIC_RELAXED)) continue;
        VkResult r = c && g_fence[i] ? vkGetFenceStatus(c->device, g_fence[i]) : VK_SUCCESS;
        rt_log("gfx: present slot %d at the fault: frame %llu, source image %#llx, followed by value %llu, fence %s", i,
               (unsigned long long)g_src[i].frame, (unsigned long long)g_src[i].img,
               (unsigned long long)g_src[i].tl_after,
               r == VK_SUCCESS ? "signalled" : r == VK_NOT_READY ? "not signalled" : "lost");
    }
}

void vk_present_image(VkImage src, VkImageLayout layout, VkFormat fmt, int w, int h, const int crop[4]) {
    present_image(src, layout, fmt, w, h, crop, 0, 0);
}

void vk_present_blit(VkImage src, VkImageLayout layout, VkFormat fmt, int w, int h, const int crop[4]) {
    present_image(src, layout, fmt, w, h, crop, 1, 0);
}

int vk_present_blit_pair(VkImage gen, VkFormat gen_fmt, VkImage src, VkFormat fmt, int w, int h, const int crop[4]) {
    // without the first blit (no swapchain, minimised, held) the game's frame goes alone, as any present
    if (!present_image(gen, VK_IMAGE_LAYOUT_GENERAL, gen_fmt, w, h, crop, 1, 1)) {
        present_image(src, VK_IMAGE_LAYOUT_GENERAL, fmt, w, h, crop, 1, 0);
        return 0;
    }
    present_image(src, VK_IMAGE_LAYOUT_GENERAL, fmt, w, h, crop, 1, 2);
    return 1;
}

void vk_present_flip(void) {
    plat_rmutex_lock(&g_pl);
    flip_one();
    plat_rmutex_unlock(&g_pl);
}

void gfx_window_resize(int cw, int chh) {
    gfx_window_start();
    wsys_resize(cw, chh);
    plat_rmutex_lock(&g_pl);
    create_swapchain();
    plat_rmutex_unlock(&g_pl);
}

// Called by vk_shutdown before the device goes away; the window and its thread stay.
void gfx_window_release_vk(void) {
    VkCtx *c = vk_ctx();
    plat_rmutex_lock(&g_pl);
    if (c && g_started) {
        vk_queue_lock();
        vkDeviceWaitIdle(c->device);
        vk_queue_unlock();
        g_flip_n = 0;   // their blits are done (device idle); the swapchain goes away unpresented
        menu_vk_release();
        vk_fsr_release();
        vk_scale_release();
        vk_color_release();
        vk_color_grade_release();
        vk_hdr_release();
        vk_contact_release();
        vk_scene_release();
        if (g_reflex_sem) {
            vkDestroySemaphore(c->device, g_reflex_sem, NULL);
            g_reflex_sem = VK_NULL_HANDLE;
        }
        g_reflex_mode = -1;
        free_capture();
        free_thumbs();
        free_recvid();
        for (int i = 0; i < FRAMES; i++) {
            vkDestroySemaphore(c->device, g_acquire[i], NULL);
            vkDestroyFence(c->device, g_fence[i], NULL);
        }
        for (uint32_t i = 0; i < g_sc_n; i++) {
            vkDestroySemaphore(c->device, g_render_done[i], NULL);
            if (g_sc_view[i]) vkDestroyImageView(c->device, g_sc_view[i], NULL);
            g_sc_view[i] = VK_NULL_HANDLE;
        }
        if (g_pool) vkDestroyCommandPool(c->device, g_pool, NULL);
        if (g_sc) vkDestroySwapchainKHR(c->device, g_sc, NULL);
        if (g_surface) vkDestroySurfaceKHR(c->instance, g_surface, NULL);
        g_sc = VK_NULL_HANDLE; g_surface = VK_NULL_HANDLE; g_pool = VK_NULL_HANDLE; g_sc_n = 0;
        g_started = 0;     // the window and its thread stay; the next gfx_window_start makes a new surface
    }
    plat_rmutex_unlock(&g_pl);
}

void gfx_window_start(void) {
    plat_rmutex_lock(&g_start_lock);
    if (!g_started) {
        if (!vk_init()) rt_fatal("gfx: no usable Vulkan device (see the vk: lines above)");
        VkCtx *c = vk_ctx();
        static int opened;
        if (!opened && !(opened = wsys_open())) rt_fatal("gfx: window creation failed");
        g_surface = wsys_surface(c->instance);
        if (!g_surface) rt_fatal("gfx: no Vulkan surface for the window");

        VkCommandPoolCreateInfo pci = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                       .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = c->gfx_family};
        vkCreateCommandPool(c->device, &pci, NULL, &g_pool);
        VkCommandBufferAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = g_pool,
                                          .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = FRAMES};
        vkAllocateCommandBuffers(c->device, &ai, g_cb);
        VkFenceCreateInfo fi = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, .flags = VK_FENCE_CREATE_SIGNALED_BIT};
        VkSemaphoreCreateInfo semi = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        for (int i = 0; i < FRAMES; i++) {
            vkCreateFence(c->device, &fi, NULL, &g_fence[i]);
            vkCreateSemaphore(c->device, &semi, NULL, &g_acquire[i]);
        }
        g_frame = 0;
        g_started = 1;
        plat_rmutex_lock(&g_pl);
        create_swapchain();
        plat_rmutex_unlock(&g_pl);
        int cw = 0, ch = 0;
        wsys_client_size(&cw, &ch);
        rt_log("gfx: window %dx%d at DPI %u, swapchain %ux%u format %d", cw, ch, gfx_window_dpi(), g_sc_ext.width,
               g_sc_ext.height, (int)g_sc_fmt);
    }
    plat_rmutex_unlock(&g_start_lock);
    vsync_ensure();
}
