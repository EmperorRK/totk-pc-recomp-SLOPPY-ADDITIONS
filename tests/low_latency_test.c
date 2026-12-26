// runtime/low_latency.c with a pretend driver that checks the rules of VK_NV_low_latency2 and VK_AMD_anti_lag.
// `low_latency_test nv`, `amd` or `none`: which of the two the device has.
// Compile with a runtime file's flags: clang <flags> tests/low_latency_test.c runtime/low_latency.c -o t
#include "low_latency.h"
#include "gfx.h"
#include "host.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void failed(int line, const char *c) { printf("line %d: %s\n", line, c); fflush(stdout); _Exit(1); }
#define CHECK(c) ((c) ? (void)0 : failed(__LINE__, #c))
static char said[1024];
static int lines;
void rt_log(const char *f, ...) { va_list a; va_start(a, f); vsnprintf(said, sizeof said, f, a); va_end(a); lines++; }
unsigned rt_trace;
static uint64_t now = 1000000;
uint64_t kern_now_ns(void) { return now; }
static double hz = 60;
double frame_step_limit_hz(void) { return hz; }
static const char *setting = "on";
const char *cfg_value(const char *k) { CHECK(!strcmp(k, "TOTK_REFLEX")); return setting; }
static int locked;
void vk_present_lock(void) { locked++; }
void vk_present_unlock(void) { CHECK(locked-- > 0); }

static VkCtx ctx;
static int gone;
VkCtx *vk_ctx(void) { return gone ? NULL : &ctx; }
#define SC(n) ((VkSwapchainKHR)(uintptr_t)(n))
static VkSwapchainKHR live;          // the swapchain that exists
static int semaphores, sem_fails, wakes_made, sets, sleeps, waits, sleep_fails, vanish;
static uint64_t slept, marks[8], mark_n;
static VkLatencySleepModeInfoNV mode;
static struct { int stage; uint64_t frame; uint32_t fps; } lag[8];
static int lags;
VKAPI_ATTR VkResult VKAPI_CALL vkCreateSemaphore(VkDevice d, const VkSemaphoreCreateInfo *i, const VkAllocationCallbacks *a, VkSemaphore *o) {
    (void)d, (void)a;
    *o = (VkSemaphore)(uintptr_t)77;
    if (sem_fails) return VK_ERROR_OUT_OF_HOST_MEMORY;
    const VkSemaphoreTypeCreateInfo *t = i->pNext;
    CHECK(t && t->semaphoreType == VK_SEMAPHORE_TYPE_TIMELINE && !semaphores++);
    *o = (VkSemaphore)(uintptr_t)(50 + ++wakes_made), slept = t->initialValue;
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroySemaphore(VkDevice d, VkSemaphore s, const VkAllocationCallbacks *a) { (void)d, (void)a; CHECK((int)(uintptr_t)s == 50 + wakes_made && semaphores--); }
VKAPI_ATTR VkResult VKAPI_CALL vkWaitSemaphores(VkDevice d, const VkSemaphoreWaitInfo *i, uint64_t ns) {
    (void)d;
    CHECK(!locked && i->semaphoreCount == 1 && (int)(uintptr_t)i->pSemaphores[0] == 50 + wakes_made && i->pValues[0] == slept && ns == 100000000);
    waits++;
    return VK_SUCCESS;
}
static VKAPI_ATTR VkResult VKAPI_CALL set_mode(VkDevice d, VkSwapchainKHR s, const VkLatencySleepModeInfoNV *i) { (void)d; CHECK(s && s == live); mode = *i, sets++; return VK_SUCCESS; }
static VKAPI_ATTR VkResult VKAPI_CALL nap(VkDevice d, VkSwapchainKHR s, const VkLatencySleepInfoNV *i) {
    (void)d;
    CHECK(locked && s && s == live && i->value > slept && (int)(uintptr_t)i->signalSemaphore == 50 + wakes_made);
    slept = i->value, sleeps++;
    return sleep_fails ? VK_ERROR_UNKNOWN : VK_SUCCESS;
}
static VKAPI_ATTR void VKAPI_CALL mark(VkDevice d, VkSwapchainKHR s, const VkSetLatencyMarkerInfoNV *i) {
    (void)d;
    CHECK(locked && s && s == live && i->presentID && mode.lowLatencyMode);
    marks[mark_n++ % 8] = i->presentID * 10 + (unsigned)i->marker;
}
static uint32_t reports;
static VKAPI_ATTR void VKAPI_CALL timings(VkDevice d, VkSwapchainKHR s, VkGetLatencyMarkerInfoNV *i) {
    (void)d;
    CHECK(s == live);
    if (!i->pTimings) { i->timingCount = reports; return; }
    CHECK(i->timingCount <= 64);
    for (uint32_t k = 0; k < i->timingCount; k++) {
        CHECK(i->pTimings[k].sType == VK_STRUCTURE_TYPE_LATENCY_TIMINGS_FRAME_REPORT_NV);
        VkLatencyTimingsFrameReportNV *t = &i->pTimings[k];
        t->simStartTimeUs = 1000, t->simEndTimeUs = k % 2 ? 1500 : 0, t->renderSubmitStartTimeUs = t->presentStartTimeUs = 2000, t->gpuRenderEndTimeUs = 9000;
    }
}
static VKAPI_ATTR void VKAPI_CALL lag_update(VkDevice d, const VkAntiLagDataAMD *i) {
    (void)d;
    CHECK(i->mode == VK_ANTI_LAG_MODE_ON_AMD && lags < 8);
    lag[lags].stage = i->pPresentationInfo->stage, lag[lags].frame = i->pPresentationInfo->frameIndex, lag[lags++].fps = i->maxFPS;
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice d, const char *n) {
    (void)d;
    if (vanish) return NULL;
    if (ctx.has_amd_antilag && !strcmp(n, "vkAntiLagUpdateAMD")) return (PFN_vkVoidFunction)lag_update;
    if (!ctx.has_nv_reflex) return NULL;
    return !strcmp(n, "vkSetLatencySleepModeNV") ? (PFN_vkVoidFunction)set_mode : !strcmp(n, "vkLatencySleepNV") ? (PFN_vkVoidFunction)nap
         : !strcmp(n, "vkSetLatencyMarkerNV") ? (PFN_vkVoidFunction)mark : !strcmp(n, "vkGetLatencyTimingsNV") ? (PFN_vkVoidFunction)timings : NULL;
}
static void swapchain(int n) { live = NULL, low_latency_swapchain(VK_NULL_HANDLE), live = SC(n), low_latency_swapchain(live); }
static uint64_t present(uint64_t frame, int generated) {
    vk_present_lock();
    const uint64_t id = low_latency_present_begin(frame, generated);
    low_latency_present_end(frame, id, generated);
    vk_present_unlock();
    return id;
}
static void quiet(void) {   // nothing here reaches a driver
    const int a = sleeps, b = lags;
    const uint64_t m = mark_n;
    vk_reflex_sleep(), vk_reflex_marker(0, 5), vk_antilag_input(5);
    CHECK(sleeps == a && mark_n == m && lags == b && !waits);
}

int main(int argc, char **argv) {
    CHECK(argc == 2);
    const int is_nv = *argv[1] == 'n' && argv[1][1] == 'v', amd = *argv[1] == 'a';
    ctx.has_nv_reflex = is_nv, ctx.has_amd_antilag = amd;
    // Numbers: on every device
    CHECK(vk_reflex_frame_begin() == 1 && vk_reflex_frame_begin() == 2 && vk_reflex_frame() == 2 && vk_reflex_submit_id() == 2);
    vk_reflex_submit_frame(1);
    CHECK(vk_reflex_submit_id() == 1 && vk_reflex_frame() == 2);
    vk_reflex_submit_frame(0);
    vk_reflex_present_frame(2);
    CHECK(vk_reflex_submit_id() == 2 && low_latency_blit_frame() == 2 && vk_has_reflex() == is_nv);
    quiet();                                     // before the first swapchain
    CHECK(is_nv || !present(2, 0));
    if (!is_nv) {
        swapchain(1);
        CHECK(!lines && !semaphores && !present(2, 0) && lags == amd);
        if (amd) {
            CHECK(lag[0].stage == VK_ANTI_LAG_STAGE_PRESENT_AMD && lag[0].frame == 2 && lag[0].fps == 60);
            hz = 143.6;
            vk_antilag_input(3);
            CHECK(lags == 2 && lag[1].stage == VK_ANTI_LAG_STAGE_INPUT_AMD && lag[1].frame == 3 && lag[1].fps == 144);
            hz = 0, present(3, 1);               // a generated picture is no frame of the game
            vk_antilag_input(0);
            CHECK(lags == 2);
            present(3, 0);
            CHECK(lags == 3 && !lag[2].fps);
        } else quiet();
        low_latency_release();
    } else {
        sem_fails = 1, swapchain(1), sem_fails = 0;
        CHECK(!sets), quiet();
        low_latency_follow();                    // tried again at the next present
        CHECK(sets == 1 && mode.lowLatencyMode && !mode.lowLatencyBoost && mode.minimumIntervalUs == 16666 && lines == 1 && strstr(said, "reflex: on,"));
        low_latency_follow();
        CHECK(sets == 1);
        vk_reflex_sleep();
        CHECK(sleeps == 1 && waits == 1);
        sleep_fails = 1, vk_reflex_sleep(), sleep_fails = 0;
        CHECK(sleeps == 2 && waits == 1);
        vk_reflex_marker(6, 7), vk_reflex_marker(6, 0);
        CHECK(mark_n == 1 && marks[0] == 76);
        hz = 144, low_latency_follow();
        CHECK(sets == 2 && mode.minimumIntervalUs == 6944);
        hz = 0, setting = "boost", low_latency_follow();
        CHECK(sets == 3 && mode.lowLatencyBoost && !mode.minimumIntervalUs && strstr(said, "boost"));

        // Present IDs are the frames' and grow; a generated picture has none and no marks
        mark_n = 0;
        CHECK(present(20, 0) == 20 && mark_n == 2 && marks[0] == 200 + VK_LATENCY_MARKER_PRESENT_START_NV && marks[1] == 200 + VK_LATENCY_MARKER_PRESENT_END_NV);
        CHECK(!present(21, 1) && mark_n == 2);
        CHECK(present(21, 0) == 21 && present(0, 0) == 22 && present(22, 0) == 23 && present(30, 0) == 30);

        // A new swapchain starts off, so it is told again; between two of them nothing is called
        live = NULL, low_latency_swapchain(VK_NULL_HANDLE), waits = 0;
        quiet();
        live = SC(2), low_latency_swapchain(live);
        CHECK(sets == 4 && semaphores == 1);
        setting = "off", low_latency_follow();
        CHECK(sets == 5 && !mode.lowLatencyMode && strstr(said, "off"));
        quiet();
        CHECK(present(40, 0) == 40);             // the ID stays: the extension asks for one on every present
        setting = "on", low_latency_follow();

        // The driver's reports, 600 presents apart: every second frame misses a mark
        rt_trace = RT_TRACE_PERF, reports = 100, lines = 0;
        for (int i = 0; i < 595; i++) {
            const uint64_t f = vk_reflex_frame_begin();
            now += 4000000, present(f, 0), present(f, 1);
        }
        present(1000000, 0);
        CHECK(!lines);
        for (int i = 0; i < 600 && !lines; i++) { const uint64_t f = vk_reflex_frame_begin(); now += 4000000, present(f, 0); }
        CHECK(lines == 1 && strstr(said, " 4.00 ms from a frame's start") && strstr(said, "599 frames") && strstr(said, "32 of 64 frames whole, 8.00 ms"));
        for (int i = 0; i < 600; i++) { const uint64_t f = vk_reflex_frame_begin(); now += 6000000, present(f, 0); }
        CHECK(lines == 2 && strstr(said, " 6.00 ms") && strstr(said, "600 frames"));

        live = NULL, low_latency_release();
        CHECK(!semaphores), quiet();
        live = SC(3), low_latency_swapchain(live);   // the device came back
        CHECK(semaphores == 1);
        vk_reflex_sleep();
        CHECK(slept == 1);
        live = NULL, low_latency_release();
        gone = 1, low_latency_follow(), low_latency_release();
    }
    CHECK(!semaphores && !locked);
    printf("low latency (%s): numbers, driver calls and release passed\n", argv[1]);
    return 0;
}
