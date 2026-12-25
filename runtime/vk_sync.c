// The way to the queue. A submission of the game becomes one or more command buffers, "parts", that go to the queue one
// after the other; the last one signals the submission's value on the device's timeline. vk_done.c watches that.
//
// In front of each part goes what it needs: the uploads asked for so far, and a command buffer of our own ("ahead") that
// brings the shadows and the mirrors of the game's memory up to date.
#include <stdlib.h>
#include <string.h>

#include "gfx.h"
#include "host.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "vk.h"
#include "vk_done.h"
#include "vk_gputime.h"

static PlatMutex start_lock = PLAT_MUTEX_INIT, submit_lock = PLAT_MUTEX_INIT;
static int started;

// The rest under submit_lock, that is, on the thread that submits.
static struct { VkCommandBuffer cb; uint64_t until; } *buffers;         // in a circle, in the order of their use; free after `until`
static int nbuffers, oldest;
static VkCommandPool pool;
static uint64_t value;                  // of the submission being recorded
static VkCommandBuffer cur;             // its part being recorded
static int cur_pair;

// Every part signals a number, too: who waits for what one wrote (TOTK_SYNC_AHEAD in place) need not wait for all.
static VkSemaphore part_over;
static uint64_t parts;                  // submitted so far
static int untracked;                   // this submission has chunks from other threads: nobody knows which part wrote what

static VkSemaphore marker_over;         // vk_queue_marker_wait
static uint64_t markers;                // under the queue lock

static void lost(VkResult r, const char *what, uint64_t of) {
    vk_device_fault_report(r);
    rt_fatal("vk: %s %llu failed (%d; is the device lost?)", what, (unsigned long long)of, (int)r);
}

static VkSemaphore timeline_from(VkCtx *c, uint64_t at) {
    VkSemaphore s = VK_NULL_HANDLE;
    VkSemaphoreTypeCreateInfo ti = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO, .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE, .initialValue = at};
    VkSemaphoreCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext = &ti};
    if (vkCreateSemaphore(c->device, &si, NULL, &s) != VK_SUCCESS) rt_fatal("vk: no semaphore for the submissions");
    return s;
}

static uint64_t timeline_at(VkCtx *c) {
    uint64_t at = 0;
    vkGetSemaphoreCounterValue(c->device, c->timeline, &at);
    return at;
}

static uint64_t reach(uint64_t want, uint64_t ns) {     // the completion thread's wait
    VkCtx *c = vk_ctx();
    VkSemaphoreWaitInfo wi = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .semaphoreCount = 1, .pSemaphores = &c->timeline, .pValues = &want};
    VkResult r = vkWaitSemaphores(c->device, &wi, ns);
    if (r != VK_SUCCESS && r != VK_TIMEOUT) lost(r, "the wait for value", want);
    return timeline_at(c);
}

void vk_sync_start(void) {
    if (__atomic_load_n(&started, __ATOMIC_ACQUIRE)) return;
    plat_mutex_lock(&start_lock);
    if (!started) {
        if (!vk_init()) rt_fatal("vk: no graphics card here that Vulkan can use; the lines above that start with vk: say why (TOTK_GPU=null: without one)");
        VkCtx *c = vk_ctx();
        VkCommandPoolCreateInfo pi = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
                                      .queueFamilyIndex = c->gfx_family};
        if (vkCreateCommandPool(c->device, &pi, NULL, &pool) != VK_SUCCESS) rt_fatal("vk: no command pool for the submissions");
        // The front end's values go on over a new device
        uint64_t at = timeline_at(c), was = vk_sync_issued();
        if (at < was) {
            VkSemaphoreSignalInfo si = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO, .semaphore = c->timeline, .value = was};
            if (vkSignalSemaphore(c->device, &si) != VK_SUCCESS) rt_fatal("vk: the timeline does not go on at %llu", (unsigned long long)was);
            at = was;
        }
        part_over = timeline_from(c, parts), marker_over = timeline_from(c, markers);
        gt_wanted(c);
        vk_mem_note_fence(at);
        done_start(at, &(DoneFrom){reach, vk_mem_reap});
        __atomic_store_n(&started, 1, __ATOMIC_RELEASE);
        vk_astc_mode();                 // makes the ASTC decoder now, not at the first upload that needs it
    }
    plat_mutex_unlock(&start_lock);
}

// ---- command buffers
static VkCommandBuffer take(VkCtx *c) {
    if (!nbuffers || (buffers[oldest].until > vk_sync_fence_reached() && buffers[oldest].until > timeline_at(c))) {
        rec_drain();                    // the pool is the recorder's while it has something to do (vk_rec.h)
        buffers = realloc(buffers, sizeof *buffers * (size_t)(nbuffers + 1));
        if (!buffers) rt_fatal("vk: out of memory for command buffers");
        memmove(&buffers[oldest + 1], &buffers[oldest], sizeof *buffers * (size_t)(nbuffers++ - oldest));
        VkCommandBufferAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
                                          .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
        if (vkAllocateCommandBuffers(c->device, &ai, &buffers[oldest].cb) != VK_SUCCESS) rt_fatal("vk: no command buffer");
    }
    VkCommandBuffer cb = buffers[oldest].cb;
    buffers[oldest].until = value;
    oldest = (oldest + 1) % nbuffers;
    return cb;
}

static void part_begin(VkCtx *c) {
    cur = take(c);
    rec_begin(cur, value, VK_CRUMB_SUBMIT, value);      // by the recorder, if it records the part
    cur_pair = vk_sync_ts_open(cur);
}

static void part_end(int crumb) {
    if (!rec_end_cb(cur, crumb, value)) vkEndCommandBuffer(cur);
}

// After the part is recorded, as that asked for the uploads and copies. mine: this thread records it itself, because the
// recorder's part goes on after this one.
static VkCommandBuffer ahead_of_part(VkCtx *c, int mine) {
    vk_upload_flush(0);
    if (mine) rec_drain();
    // The mirror copies asked for so far read the shadows, so those are brought up to date in between: by the CPU at once,
    // or in the command buffer, if the GPU still reads what is there.
    vk_mem_mirror_seal();
    vk_mem_shadow_sync(value);
    if (!vk_mem_mirror_pending() && !vk_mem_shadow_deferred()) return VK_NULL_HANDLE;
    VkCommandBuffer cb = take(c);
    VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    if (mine) vkBeginCommandBuffer(cb, &bi);
    else rec_begin(cb, value, 0, 0);
    int pair = vk_sync_ts_open(cb);
    vk_mem_shadow_prologue(cb, value);
    vk_mem_mirror_prologue(cb, value);
    vk_sync_ts_close(cb, pair, value);
    if (mine || !rec_end_cb(cb, 0, 0)) vkEndCommandBuffer(cb);
    return cb;
}

// ---- to the queue
enum { CHUNK, PART, LAST };             // CHUNK: from another thread, while a part of the recorder's is open
static void send(VkCtx *c, VkCommandBuffer ahead, VkCommandBuffer cb, int kind) {
    VkCommandBufferSubmitInfo cbs[2];
    VkSemaphoreSubmitInfo over[2];
    VkCommandBuffer both[2];
    // Reflex wants the frame's number on every submission. With it on the last part only, the driver took the frame's work
    // for a long queue, and kept the game's thread asleep for 3 ms a frame while the GPU idled.
    VkLatencySubmissionPresentIdNV frame = {.sType = VK_STRUCTURE_TYPE_LATENCY_SUBMISSION_PRESENT_ID_NV, .presentID = vk_reflex_submit_id()};
    VkSubmitInfo2 si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2, .pNext = c->has_nv_reflex ? &frame : NULL, .pCommandBufferInfos = cbs, .pSignalSemaphoreInfos = over};
    if (ahead) both[si.commandBufferInfoCount++] = ahead;
    if (cb) both[si.commandBufferInfoCount++] = cb;
    for (uint32_t i = 0; i < si.commandBufferInfoCount; i++)
        cbs[i] = (VkCommandBufferSubmitInfo){.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = both[i]};
    const VkSemaphoreSubmitInfo signal = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
    if (kind == LAST) over[si.signalSemaphoreInfoCount] = signal, over[si.signalSemaphoreInfoCount].semaphore = c->timeline, over[si.signalSemaphoreInfoCount++].value = value;
    if (kind != CHUNK) over[si.signalSemaphoreInfoCount] = signal, over[si.signalSemaphoreInfoCount].semaphore = part_over, over[si.signalSemaphoreInfoCount++].value = parts + 1;

    int marked = kind == LAST && cb && c->has_nv_reflex;
    VkResult r;
    gt_sent(both, si.commandBufferInfoCount);
    if (marked) vk_reflex_marker(2, frame.presentID);           // VK_LATENCY_MARKER_RENDERSUBMIT_START_NV
    if (kind == LAST) vk_mem_note_submit(value);
    if (kind == CHUNK) {
        vk_queue_lock();
        r = vkQueueSubmit2(c->gfx_queue, 1, &si, VK_NULL_HANDLE);
        vk_queue_unlock();
    } else r = rec_submit(&si);         // by the recorder, if it recorded the part
    if (marked) vk_reflex_marker(3, frame.presentID);           // ..._END_NV
    if (r != VK_SUCCESS) lost(r, kind == LAST ? "submitting value" : "submitting a part of value", value);
    if (kind != CHUNK) __atomic_store_n(&parts, parts + 1, __ATOMIC_RELEASE);
}

void vk_sync_part(VkCommandBuffer cb) {
    VkCtx *c = vk_ctx();
    send(c, ahead_of_part(c, 1), cb, CHUNK);
}

VkCommandBuffer vk_sync_split(void) {
    VkCtx *c = vk_ctx();
    vk_sync_ts_close(cur, cur_pair, value);
    part_end(0);
    send(c, ahead_of_part(c, 0), cur, PART);
    part_begin(c);
    return cur;
}

uint64_t vk_sync_submit(const uint64_t *handles, int n) {
    static unsigned count;
    vk_sync_start();
    VkCtx *c = vk_ctx();
    plat_mutex_lock(&submit_lock);
    value = vk_sync_issued() + 1, untracked = 0;
    vk_mem_note_fence(value);           // before anything is recorded: what is given up from now on may be named in here
    gt_wanted(c);
    uint64_t t0 = perf_begin();
    part_begin(c);
    int used = vk_exec_record(cur, handles, n, value);          // cur is the last part from here on
    vk_texture_eager_record(used ? cur : VK_NULL_HANDLE, value);
    if (used) vk_sync_ts_close(cur, cur_pair, value);
    else gt_drop(cur_pair);
    part_end(VK_CRUMB_SUBMIT_END);
    perf_replay(t0);
    send(c, ahead_of_part(c, 0), used ? cur : VK_NULL_HANDLE, LAST);
    uint64_t mine = value;
    done_issue(mine);
    if (++count % 4096 == 0) rec_stats_log();
    plat_mutex_unlock(&submit_lock);
    return mine;
}

uint64_t vk_sync_reserve(void) {
    vk_sync_start();
    return done_reserve();
}

// ---- parts
void vk_sync_parts_untracked(void) { untracked = 1; }
uint64_t vk_sync_part_seq(void) { return untracked ? 0 : __atomic_load_n(&parts, __ATOMIC_ACQUIRE) + 1; }

uint64_t vk_sync_part_done(void) {
    uint64_t at = 0;
    return part_over && vkGetSemaphoreCounterValue(vk_ctx()->device, part_over, &at) == VK_SUCCESS ? at : 0;
}

int vk_sync_part_wait(uint64_t part, uint64_t of) {
    if (of && vk_sync_fence_done() >= of) return 1;
    if (part && of <= vk_sync_issued()) {
        VkCtx *c = vk_ctx();
        VkSemaphore either[2] = {part_over, c->timeline};
        uint64_t at[2] = {part, of}, t0 = perf_begin();
        VkSemaphoreWaitInfo wi = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .flags = VK_SEMAPHORE_WAIT_ANY_BIT, .semaphoreCount = of ? 2 : 1,
                                  .pSemaphores = either, .pValues = at};
        VkResult r = vkWaitSemaphores(c->device, &wi, UINT64_MAX);
        perf_end(PERF_FENCE, t0);
        perf_gpu_wait(t0);
        if (r == VK_SUCCESS) return 1;
        if (!of) return 0;
    }
    return !of || vk_sync_fence_wait(of, UINT64_MAX);
}

// ---- waits
int vk_sync_fence_wait(uint64_t v, uint64_t ns) {
    vk_sync_start();
    uint64_t t0 = perf_begin();
    int ok = done_wait(v, ns);
    perf_end(PERF_FENCE, t0);
    perf_gpu_wait(t0);
    return ok;
}

void vk_queue_marker_wait(void) {
    VkCtx *c = vk_ctx();
    if (!c) return;
    vk_sync_start();
    vk_queue_lock();
    vk_queue_fini_hold(1);
    uint64_t at = ++markers;
    VkSemaphoreSubmitInfo over = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = marker_over, .value = at, .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
    VkSubmitInfo2 si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2, .signalSemaphoreInfoCount = 1, .pSignalSemaphoreInfos = &over};
    VkResult r = vkQueueSubmit2(c->gfx_queue, 1, &si, VK_NULL_HANDLE);
    vk_queue_fini_hold(0);
    vk_queue_unlock();
    if (r != VK_SUCCESS) lost(r, "submitting marker", at);
    VkSemaphoreWaitInfo wi = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .semaphoreCount = 1, .pSemaphores = &marker_over, .pValues = &at};
    r = vkWaitSemaphores(c->device, &wi, UINT64_MAX);
    if (r != VK_SUCCESS) lost(r, "the wait for marker", at);
}

void vk_sync_finish(void) {
    vk_sync_start();
    vk_sync_fence_wait(vk_sync_issued(), UINT64_MAX);
    vk_upload_flush(1);
}

void vk_sync_shutdown(void) {
    plat_mutex_lock(&start_lock);
    if (started) {
        vk_sync_finish();
        done_stop();
        plat_mutex_lock(&submit_lock);
        VkCtx *c = vk_ctx();
        if (c) {
            gt_stop(c);
            vkDestroyCommandPool(c->device, pool, NULL);
            vkDestroySemaphore(c->device, part_over, NULL);
            vkDestroySemaphore(c->device, marker_over, NULL);
        }
        pool = VK_NULL_HANDLE, part_over = marker_over = VK_NULL_HANDLE;
        free(buffers);
        buffers = NULL, nbuffers = oldest = 0;
        plat_mutex_unlock(&submit_lock);
        __atomic_store_n(&started, 0, __ATOMIC_RELEASE);
    }
    plat_mutex_unlock(&start_lock);
}
