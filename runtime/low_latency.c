// Low latency: NVIDIA Reflex (VK_NV_low_latency2) or AMD Anti-Lag 2 (VK_AMD_anti_lag). Both let the driver hold the game
// back just before it reads the controller, so a frame does not wait in a queue with an old input.
//
// The driver has to know which work belongs to which frame. A frame gets its number when the game takes its window
// texture (vk_reflex_frame_begin), and everything the frame does later carries it: the input sample, the submissions
// (vk_reflex_submit_id) and the present, on whichever thread they run.
#include "low_latency.h"
#include "cfg.h"
#include "gfx.h"
#include "host.h"
#include <stdio.h>
#include <string.h>

// ---- frame numbers
static uint64_t frames;                 // the newest frame's number: the one the game simulates
static uint64_t blit_frame;
static _Thread_local uint64_t submits;  // the frame this thread works for, 0: the newest

uint64_t vk_reflex_frame(void) { return __atomic_load_n(&frames, __ATOMIC_RELAXED); }
void vk_reflex_submit_frame(uint64_t frame) { submits = frame; }
uint64_t vk_reflex_submit_id(void) { return submits ? submits : vk_reflex_frame(); }
void vk_reflex_present_frame(uint64_t frame) { __atomic_store_n(&blit_frame, frame, __ATOMIC_RELAXED); }
uint64_t low_latency_blit_frame(void) { return __atomic_load_n(&blit_frame, __ATOMIC_RELAXED); }

// ---- the driver
typedef enum { OFF, ON, BOOST } Mode;
static const char *const mode_names[] = {"off", "on", "on with boost"};
static struct {                          // under the present lock, but `active`
    VkSwapchainKHR sc;
    VkSemaphore wake;                    // the driver signals it when the game may go on
    uint64_t sleeps, last_id;            // sleeps asked for; the last present ID used
    int set;                             // mode and interval_us are what the driver was told for sc
    Mode mode;
    uint32_t interval_us;
    int active;                          // read without the lock: markers and sleeps do something
    PFN_vkSetLatencySleepModeNV set_mode;
    PFN_vkLatencySleepNV sleep;
    PFN_vkSetLatencyMarkerNV mark;
    PFN_vkGetLatencyTimingsNV timings;
} nv;
static PFN_vkAntiLagUpdateAMD anti_lag;

int vk_has_reflex(void) { const VkCtx *c = vk_ctx(); return c && c->has_nv_reflex; }

static Mode wanted_mode(void) {
    const char *v = cfg_value("TOTK_REFLEX");
    if (!strcmp(v, "off") || !strcmp(v, "0")) return OFF;
    return !strcmp(v, "boost") || !strcmp(v, "2") ? BOOST : ON;
}

static int load_nv(VkCtx *c) {
    if (!nv.set_mode) {
        nv.sleep = (PFN_vkLatencySleepNV)vkGetDeviceProcAddr(c->device, "vkLatencySleepNV");
        nv.mark = (PFN_vkSetLatencyMarkerNV)vkGetDeviceProcAddr(c->device, "vkSetLatencyMarkerNV");
        nv.timings = (PFN_vkGetLatencyTimingsNV)vkGetDeviceProcAddr(c->device, "vkGetLatencyTimingsNV");
        nv.set_mode = (PFN_vkSetLatencySleepModeNV)vkGetDeviceProcAddr(c->device, "vkSetLatencySleepModeNV");
    }
    if (!nv.set_mode || !nv.sleep || !nv.mark) return 0;
    if (!nv.wake) {
        const VkSemaphoreTypeCreateInfo counts = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO, .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE};
        const VkSemaphoreCreateInfo want = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext = &counts};
        if (vkCreateSemaphore(c->device, &want, NULL, &nv.wake) != VK_SUCCESS) nv.wake = VK_NULL_HANDLE;
        nv.sleeps = 0;
    }
    return nv.wake != VK_NULL_HANDLE;
}

void low_latency_follow(void) {
    VkCtx *c = vk_ctx();
    if (!c || !c->has_nv_reflex || !nv.sc || !load_nv(c)) return;
    // The driver's own frame limit is the port's: whichever of the two is lower holds the game, and a limit that follows
    // the monitor is only known as a rate (the setting's text may say "display").
    const double hz = frame_step_limit_hz();
    const uint32_t interval = hz > 0 ? (uint32_t)(1e6 / hz) : 0;
    const Mode mode = wanted_mode();
    if (nv.set && nv.mode == mode && nv.interval_us == interval) return;
    const VkLatencySleepModeInfoNV info = {.sType = VK_STRUCTURE_TYPE_LATENCY_SLEEP_MODE_INFO_NV, .lowLatencyMode = mode != OFF,
                                           .lowLatencyBoost = mode == BOOST, .minimumIntervalUs = interval};
    const VkResult r = nv.set_mode(c->device, nv.sc, &info);
    nv.set = 1, nv.mode = mode, nv.interval_us = interval;
    __atomic_store_n(&nv.active, mode != OFF, __ATOMIC_RELEASE);
    rt_log("reflex: %s, at least %u us a frame%s", mode_names[mode], interval, r == VK_SUCCESS ? "" : " (the driver refused)");
}

// A swapchain starts with low latency off whatever the last one had, so it is always told.
void low_latency_swapchain(VkSwapchainKHR sc) {
    VkCtx *c = vk_ctx();
    __atomic_store_n(&nv.active, 0, __ATOMIC_RELEASE);
    nv.sc = sc, nv.set = 0;
    if (c && c->has_amd_antilag && !anti_lag)
        __atomic_store_n(&anti_lag, (PFN_vkAntiLagUpdateAMD)vkGetDeviceProcAddr(c->device, "vkAntiLagUpdateAMD"), __ATOMIC_RELEASE);
    if (sc) low_latency_follow();
}

void vk_reflex_marker(int marker, uint64_t frame) {
    if (!frame || !__atomic_load_n(&nv.active, __ATOMIC_ACQUIRE)) return;
    vk_present_lock();
    if (nv.active) {   // the swapchain may have gone since
        const VkSetLatencyMarkerInfoNV info = {.sType = VK_STRUCTURE_TYPE_SET_LATENCY_MARKER_INFO_NV, .presentID = frame,
                                               .marker = (VkLatencyMarkerNV)marker};
        nv.mark(vk_ctx()->device, nv.sc, &info);
    }
    vk_present_unlock();
}

void vk_reflex_sleep(void) {
    if (!__atomic_load_n(&nv.active, __ATOMIC_ACQUIRE)) return;
    VkCtx *c = vk_ctx();
    VkResult r = VK_NOT_READY;
    uint64_t value = 0;
    vk_present_lock();
    const VkSemaphore wake = nv.wake;
    if (nv.active) {
        value = ++nv.sleeps;
        const VkLatencySleepInfoNV info = {.sType = VK_STRUCTURE_TYPE_LATENCY_SLEEP_INFO_NV, .signalSemaphore = wake, .value = value};
        r = nv.sleep(c->device, nv.sc, &info);
    }
    vk_present_unlock();
    if (r != VK_SUCCESS) return;
    // Outside the lock: the present thread goes on meanwhile. 100 ms at most, should the driver never signal.
    const VkSemaphoreWaitInfo until = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .semaphoreCount = 1, .pSemaphores = &wake, .pValues = &value};
    vkWaitSemaphores(c->device, &until, 100000000);
}

// Anti-Lag is told of a frame twice, before its input and before its present; the first call is where it holds the game.
static void anti_lag_update(VkAntiLagStageAMD stage, uint64_t frame) {
    const PFN_vkAntiLagUpdateAMD update = __atomic_load_n(&anti_lag, __ATOMIC_ACQUIRE);
    if (!update || !frame) return;
    const double hz = frame_step_limit_hz();
    const VkAntiLagPresentationInfoAMD what = {.sType = VK_STRUCTURE_TYPE_ANTI_LAG_PRESENTATION_INFO_AMD, .stage = stage, .frameIndex = frame};
    const VkAntiLagDataAMD info = {.sType = VK_STRUCTURE_TYPE_ANTI_LAG_DATA_AMD, .mode = VK_ANTI_LAG_MODE_ON_AMD,
                                   .maxFPS = hz > 0 ? (uint32_t)(hz + 0.5) : 0, .pPresentationInfo = &what};
    update(vk_ctx()->device, &info);
}
void vk_antilag_input(uint64_t frame) { anti_lag_update(VK_ANTI_LAG_STAGE_INPUT_AMD, frame); }

// ---- TOTK_TRACE=perf: how long a frame takes from its start to its present, and what the driver measured
enum { KEPT = 64, EVERY = 600 };
static struct { uint64_t frame, ns; } started[KEPT];   // the game thread writes, the present thread reads: ns, then frame
static struct { uint64_t frames, ns, presents; } seen;

uint64_t vk_reflex_frame_begin(void) {
    const uint64_t frame = __atomic_add_fetch(&frames, 1, __ATOMIC_RELAXED);
    if (rt_trace & RT_TRACE_PERF) {
        __atomic_store_n(&started[frame % KEPT].frame, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&started[frame % KEPT].ns, kern_now_ns(), __ATOMIC_RELEASE);
        __atomic_store_n(&started[frame % KEPT].frame, frame, __ATOMIC_RELEASE);
    }
    return frame;
}

// The driver's reports of its last frames. Only those with a time for every mark count: the others lost one on the way.
static void driver_times(char *out, size_t cap) {
    static VkLatencyTimingsFrameReportNV report[KEPT];
    VkGetLatencyMarkerInfoNV ask = {.sType = VK_STRUCTURE_TYPE_GET_LATENCY_MARKER_INFO_NV};
    nv.timings(vk_ctx()->device, nv.sc, &ask);
    if (ask.timingCount > KEPT) ask.timingCount = KEPT;
    for (int i = 0; i < KEPT; i++) report[i] = (VkLatencyTimingsFrameReportNV){.sType = VK_STRUCTURE_TYPE_LATENCY_TIMINGS_FRAME_REPORT_NV};
    ask.pTimings = report;
    if (ask.timingCount) nv.timings(vk_ctx()->device, nv.sc, &ask);
    uint64_t us = 0;
    unsigned whole = 0;
    for (uint32_t i = 0; i < ask.timingCount; i++) {
        const VkLatencyTimingsFrameReportNV *t = &report[i];
        if (!t->simStartTimeUs || !t->simEndTimeUs || !t->renderSubmitStartTimeUs || !t->presentStartTimeUs || t->gpuRenderEndTimeUs <= t->simStartTimeUs) continue;
        whole++, us += t->gpuRenderEndTimeUs - t->simStartTimeUs;
    }
    snprintf(out, cap, "; the driver has %u of %u frames whole, %.2f ms from start to the end on the GPU", whole, ask.timingCount, whole ? (double)us / whole / 1e3 : 0.0);
}

static void note_present(uint64_t frame) {
    const uint64_t ns = __atomic_load_n(&started[frame % KEPT].ns, __ATOMIC_ACQUIRE);
    if (__atomic_load_n(&started[frame % KEPT].frame, __ATOMIC_ACQUIRE) == frame) seen.frames++, seen.ns += kern_now_ns() - ns;
    if (++seen.presents % EVERY) return;
    char driver[160] = "";
    if (nv.active && nv.timings) driver_times(driver, sizeof driver);
    rt_log("low latency: %.2f ms from a frame's start to its present, %llu frames, %s%s", seen.frames ? (double)seen.ns / 1e6 / (double)seen.frames : 0.0,
           (unsigned long long)seen.frames, anti_lag ? "anti-lag on" : nv.active ? mode_names[nv.mode] : mode_names[OFF], driver);
    seen.frames = seen.ns = 0;
}

// ---- the present
// A generated picture goes out between two frames with neighbouring numbers: there is none left for it, and the frame
// after it must keep the one its marks were made with. So it gets no present ID and no marks.
uint64_t low_latency_present_begin(uint64_t frame, int generated) {
    if (generated) return 0;
    uint64_t id = 0;
    if (vk_has_reflex()) {
        // Present IDs must grow on a swapchain. A present without a frame, or with one already shown, takes the next value
        id = nv.last_id = frame > nv.last_id ? frame : nv.last_id + 1;
        vk_reflex_marker(VK_LATENCY_MARKER_PRESENT_START_NV, id);
    }
    anti_lag_update(VK_ANTI_LAG_STAGE_PRESENT_AMD, frame);
    return id;
}

void low_latency_present_end(uint64_t frame, uint64_t id, int generated) {
    vk_reflex_marker(VK_LATENCY_MARKER_PRESENT_END_NV, id);
    if ((rt_trace & RT_TRACE_PERF) && frame && !generated) note_present(frame);
}

void low_latency_release(void) {
    VkCtx *c = vk_ctx();
    low_latency_swapchain(VK_NULL_HANDLE);
    if (nv.wake && c) vkDestroySemaphore(c->device, nv.wake, NULL);
    nv.wake = VK_NULL_HANDLE;
}
