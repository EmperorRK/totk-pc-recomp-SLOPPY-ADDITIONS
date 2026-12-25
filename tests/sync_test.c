// Runs runtime/vk_sync.c, with vk_done.c and vk_gputime.c, against a pretended queue and recorder: random submissions in
// parts and chunks, an empty one in between as a present makes it, waits from other threads, and a new device. The queue
// looks at what arrives: in the right order, with what each part needs in front of it, in command buffers that are free.
// clang <a runtime file's flags> tests/sync_test.c runtime/vk_sync.c runtime/vk_done.c runtime/vk_gputime.c <platform>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gfx.h"
#include "host.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "vk.h"
#undef vkCmdResetQueryPool
#undef vkCmdWriteTimestamp

#define CHECK(x) ((x) ? (void)0 : (printf("%s:%d: %s\n", __FILE__, __LINE__, #x), exit(1)))
#define GET(x) __atomic_load_n(&(x), __ATOMIC_SEQ_CST)
#define SET(x, v) __atomic_store_n(&(x), v, __ATOMIC_SEQ_CST)
#define ADD(x, n) __atomic_fetch_add(&(x), n, __ATOMIC_SEQ_CST)
static uint32_t seed = 31337;
static uint32_t rnd(uint32_t n) { seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5; return seed % n; }

typedef struct {
    int begun, queued, chunk, ahead, end_crumb, pair, open;
    uint64_t number, value, needs, shadows, mirrors;    // number: of the part, over the run. needs: uploads and copies up to here
} Cb;
typedef struct { Cb *cb[2]; int n, nsig; uint64_t *sem[2], at[2]; uint64_t frame; } Sub;

static VkCtx ctx;
static uint64_t timeline;
VkCtx *vk_ctx(void) { return &ctx; }
int vk_init(void) { return 1; }
void rt_log(const char *f, ...) { (void)f; }
static int may_fail, reports;
void rt_fatal(const char *f, ...) { if (may_fail) { CHECK(reports == 1); puts("sync_test: ok"); exit(0); } va_list a; va_start(a, f); vprintf(f, a); puts(""); exit(1); }
void vk_device_fault_report(VkResult r) { (void)r; reports++; }

// ---- the queue
static PlatRMutex queue_lock = PLAT_RMUTEX_INIT;
static Sub subs[1 << 18];
static uint64_t nsubs, ran, parts_ran, uploads_ran, shadows_ran, mirrors_ran, frame_id = 1;
static int stop, fini, slow, fails;
void vk_queue_lock(void) { plat_rmutex_lock(&queue_lock); }
void vk_queue_unlock(void) { CHECK(!fini); plat_rmutex_unlock(&queue_lock); }
void vk_queue_fini_hold(int on) { CHECK(fini != on); fini = on; }
static uint64_t uploads_asked, uploads_sent, shadow_asked, mirror_asked, mirror_sealed;
static uint64_t uploads_at[1 << 18];

VkResult vkQueueSubmit2(VkQueue q, uint32_t n, const VkSubmitInfo2 *s, VkFence f) {
    (void)q, (void)f;
    if (fails) return VK_ERROR_DEVICE_LOST;
    plat_rmutex_lock(&queue_lock);
    CHECK(n == 1 && s->commandBufferInfoCount <= 2 && s->signalSemaphoreInfoCount <= 2);
    Sub *b = &subs[nsubs];
    *b = (Sub){.n = (int)s->commandBufferInfoCount, .nsig = (int)s->signalSemaphoreInfoCount};
    for (int i = 0; i < b->n; i++) { b->cb[i] = (Cb *)s->pCommandBufferInfos[i].commandBuffer; CHECK(b->cb[i] && !b->cb[i]->begun && !ADD(b->cb[i]->queued, 1)); }
    for (int i = 0; i < b->nsig; i++) {
        CHECK(s->pSignalSemaphoreInfos[i].stageMask == VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT);
        b->sem[i] = (uint64_t *)s->pSignalSemaphoreInfos[i].semaphore, b->at[i] = s->pSignalSemaphoreInfos[i].value;
    }
    if (s->pNext) b->frame = ((const VkLatencySubmissionPresentIdNV *)s->pNext)->presentID;
    if (b->n || b->nsig == 2) CHECK(b->frame == (ctx.has_nv_reflex ? frame_id : 0));     // not a marker
    uploads_at[nsubs] = uploads_sent;
    ADD(nsubs, 1);
    plat_rmutex_unlock(&queue_lock);
    return VK_SUCCESS;
}

static void *works(void *arg) {
    while (!GET(stop) || GET(ran) < GET(nsubs)) {
        if (GET(ran) == GET(nsubs)) { plat_yield(); continue; }
        Sub *s = &subs[ran];
        if (uploads_at[ran] > uploads_ran) uploads_ran = uploads_at[ran];
        for (int i = 0; i < s->n; i++) {
            Cb *b = s->cb[i];
            if (b->ahead) CHECK(i == 0 && s->n <= 2), shadows_ran = b->shadows, mirrors_ran = b->mirrors;
            else {
                CHECK(b->number == ++parts_ran);        // all of them, in their order
                CHECK(uploads_ran >= b->needs && mirrors_ran >= b->mirrors && shadows_ran >= b->shadows);
            }
            CHECK(!b->open && (s->nsig < 2 || b->ahead || b->end_crumb));
            if (GET(slow)) plat_sleep_ns((uint64_t)GET(slow));
        }
        // The signals come when all before is over
        for (int i = 0; i < s->n; i++) SET(s->cb[i]->queued, 0);
        for (int i = 0; i < s->nsig; i++) { CHECK(s->at[i] == GET(*s->sem[i]) + 1); SET(*s->sem[i], s->at[i]); }
        ADD(ran, 1);
    }
    return arg;
}

static uint64_t base_of(VkSemaphore s) { return GET(*(uint64_t *)s); }
VkResult vkCreateSemaphore(VkDevice d, const VkSemaphoreCreateInfo *i, const VkAllocationCallbacks *a, VkSemaphore *s) {
    (void)d, (void)a;
    const VkSemaphoreTypeCreateInfo *t = i->pNext;
    CHECK(t && t->semaphoreType == VK_SEMAPHORE_TYPE_TIMELINE);
    uint64_t *v = malloc(8);
    *v = t->initialValue, *s = (VkSemaphore)v, ctx.gfx_family++;
    return VK_SUCCESS;
}
void vkDestroySemaphore(VkDevice d, VkSemaphore s, const VkAllocationCallbacks *a) { (void)d, (void)a; CHECK(s); free((void *)s), ctx.gfx_family--; }
VkResult vkGetSemaphoreCounterValue(VkDevice d, VkSemaphore s, uint64_t *v) { (void)d; *v = base_of(s); return VK_SUCCESS; }
VkResult vkSignalSemaphore(VkDevice d, const VkSemaphoreSignalInfo *i) { (void)d; CHECK(i->value > base_of(i->semaphore)); SET(*(uint64_t *)i->semaphore, i->value); return VK_SUCCESS; }
VkResult vkWaitSemaphores(VkDevice d, const VkSemaphoreWaitInfo *w, uint64_t ns) {
    (void)d;
    CHECK(w->semaphoreCount == 1 || w->flags == VK_SEMAPHORE_WAIT_ANY_BIT);
    for (uint64_t t0 = plat_now_ns();; plat_yield()) {
        if (GET(fails)) return VK_ERROR_DEVICE_LOST;
        for (uint32_t i = 0; i < w->semaphoreCount; i++) if (base_of(w->pSemaphores[i]) >= w->pValues[i]) return VK_SUCCESS;
        if (plat_now_ns() - t0 >= ns) return VK_TIMEOUT;
    }
}

// ---- command buffers, and the recorder's side of them
static int allocated, drained, recorder;        // recorder: what it was given and has not done
static Cb *cbs[4096];
static Cb *unused;
static Cb *of(VkCommandBuffer cb) { return (Cb *)cb; }
VkResult vkCreateCommandPool(VkDevice d, const VkCommandPoolCreateInfo *i, const VkAllocationCallbacks *a, VkCommandPool *p) {
    (void)d, (void)a;
    CHECK(i->flags & VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT);
    *p = (VkCommandPool)1;
    return VK_SUCCESS;
}
void vkDestroyCommandPool(VkDevice d, VkCommandPool p, const VkAllocationCallbacks *a) {
    (void)d, (void)p, (void)a;
    for (int i = 0; i < allocated; i++) CHECK(!cbs[i]->queued), free(cbs[i]);
    allocated = 0;
}
VkResult vkAllocateCommandBuffers(VkDevice d, const VkCommandBufferAllocateInfo *a, VkCommandBuffer *cb) {
    (void)d;
    CHECK(a->commandBufferCount == 1 && !recorder && allocated < 4096);
    cbs[allocated] = calloc(1, sizeof(Cb)), *cb = (VkCommandBuffer)cbs[allocated++];
    return VK_SUCCESS;
}
static void begin(Cb *b) { CHECK(!b->begun && !GET(b->queued)); *b = (Cb){.begun = 1}; }
VkResult vkBeginCommandBuffer(VkCommandBuffer cb, const VkCommandBufferBeginInfo *i) { CHECK(!recorder && i->flags == VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT); begin(of(cb)); return VK_SUCCESS; }
VkResult vkEndCommandBuffer(VkCommandBuffer cb) { CHECK(of(cb)->begun); of(cb)->begun = 0; return VK_SUCCESS; }
void rec_begin(VkCommandBuffer cb, uint64_t value, int crumb, uint64_t n) {
    if (of(cb) == unused) unused = NULL;
    begin(of(cb)), of(cb)->value = value, recorder = 1;
    CHECK(value == vk_sync_issued() + 1 && (!crumb || (crumb == VK_CRUMB_SUBMIT && n == value)));
}
void rec_drain(void) { recorder = 0, drained++; }
int rec_end_cb(VkCommandBuffer cb, int crumb, uint64_t n) {
    Cb *b = of(cb);
    CHECK(b->begun && (!crumb || (crumb == VK_CRUMB_SUBMIT_END && n == b->value)));
    b->end_crumb = crumb == VK_CRUMB_SUBMIT_END;
    if (rnd(2)) return 0;
    b->begun = 0;                       // the recorder does
    return 1;
}
VkResult rec_submit(const VkSubmitInfo2 *s) { return vkQueueSubmit2(NULL, 1, s, VK_NULL_HANDLE); }
void rec_stats_log(void) {}

// ---- timestamps: only that each command buffer has a pair, or none
static int timing, recorded_as;
int perf_gpu_timing(void) { return GET(timing); }
void (*perf_gpu_stats)(PerfGpu *);
void perf_gpu_busy(uint64_t ns) { (void)ns; }
void vkGetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice d, uint32_t *n, VkQueueFamilyProperties *q) { (void)d; if (q) for (uint32_t i = 0; i < *n; i++) q[i].timestampValidBits = 64; *n = 9; }
VkResult vkCreateQueryPool(VkDevice d, const VkQueryPoolCreateInfo *i, const VkAllocationCallbacks *a, VkQueryPool *p) { (void)d, (void)i, (void)a; *p = (VkQueryPool)1; return VK_SUCCESS; }
void vkDestroyQueryPool(VkDevice d, VkQueryPool p, const VkAllocationCallbacks *a) { (void)d, (void)p, (void)a; }
VkResult vkGetQueryPoolResults(VkDevice d, VkQueryPool p, uint32_t q, uint32_t n, size_t size, void *to, VkDeviceSize step, VkQueryResultFlags f) {
    (void)d, (void)p, (void)q, (void)n, (void)step, (void)f;
    memset(to, 0, size);
    return VK_SUCCESS;
}
PFN_vkVoidFunction vkGetDeviceProcAddr(VkDevice d, const char *n) { (void)d, (void)n; return NULL; }
void rc_vkCmdResetQueryPool(VkCommandBuffer cb, VkQueryPool p, uint32_t q, uint32_t n) { (void)p, (void)q, (void)n; CHECK(of(cb)->begun); }
void rc_vkCmdWriteTimestamp(VkCommandBuffer cb, VkPipelineStageFlagBits s, VkQueryPool p, uint32_t q) { (void)p, (void)q; CHECK(of(cb)->begun && of(cb) != unused); of(cb)->open += s == VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT ? 1 : -1, of(cb)->pair++; }
int vk_mem_vram(uint64_t *u, uint64_t *b, int *e) { (void)u, (void)b, (void)e; return 0; }

// ---- the rest of the back end
uint64_t perf_begin(void) { return 1; }
void perf_end(int k, uint64_t t) { (void)k, (void)t; }
void perf_replay(uint64_t t) { (void)t; }
void perf_gpu_wait(uint64_t t) { (void)t; }
void vk_wait_note(int k, uint64_t ns) { (void)k, (void)ns; }
static int marks;
void vk_reflex_marker(int m, uint64_t id) { CHECK(id == frame_id && m == 2 + marks && recorded_as), marks = !marks; }
uint64_t vk_reflex_submit_id(void) { return frame_id; }
int vk_astc_mode(void) { return 0; }
int vk_mem_reap(int most) { return most < 0; }
static uint64_t noted, sent;
void vk_mem_note_fence(uint64_t v) { CHECK(v >= noted); noted = v; }
void vk_mem_note_submit(uint64_t v) { CHECK(v == noted && v == vk_sync_issued() + 1); sent = v; }
uint64_t vk_upload_flush(int wait) { (void)wait; plat_rmutex_lock(&queue_lock); uploads_sent = uploads_asked; plat_rmutex_unlock(&queue_lock); return 0; }
static uint64_t shadow_synced;
void vk_mem_mirror_seal(void) { mirror_sealed = mirror_asked; CHECK(uploads_sent == uploads_asked); }
void vk_mem_shadow_sync(uint64_t v) { CHECK(v == vk_sync_issued() + 1 && mirror_sealed == mirror_asked); shadow_synced = shadow_asked; }
static uint64_t shadow_recorded, mirror_recorded;
int vk_mem_mirror_pending(void) { return mirror_recorded < mirror_sealed; }
int vk_mem_shadow_deferred(void) { return shadow_recorded < shadow_synced; }
void vk_mem_shadow_prologue(VkCommandBuffer cb, uint64_t v) { CHECK(of(cb)->begun && v == noted); of(cb)->ahead = 1, of(cb)->shadows = shadow_recorded = shadow_synced, of(cb)->mirrors = mirror_recorded; }
void vk_mem_mirror_prologue(VkCommandBuffer cb, uint64_t v) { CHECK(of(cb)->ahead && v == noted); of(cb)->mirrors = mirror_recorded = mirror_sealed; }

static uint64_t nparts;
static void use(Cb *b) {                // records a part that needs things
    CHECK(b->begun);
    if (!rnd(3)) uploads_asked++;
    if (!rnd(4)) mirror_asked++;
    if (!rnd(5)) shadow_asked++;
    b->number = ++nparts, b->needs = uploads_asked, b->mirrors = mirror_asked, b->shadows = shadow_asked;
}
static Cb chunk[2000];
static int nchunk;
static uint64_t part_was;
static VkCommandBuffer last;
int vk_exec_record(VkCommandBuffer cb, const uint64_t *handles, int n, uint64_t value) {
    CHECK(value == vk_sync_issued() + 1 && noted == value && handles && n == 1);
    recorded_as = 1, unused = NULL;
    CHECK(vk_sync_part_seq() > part_was);
    if (handles[0] == 0) { recorded_as = 0, unused = of(cb); return 0; }
    if (!rnd(4)) {                      // in chunks, while cb stays open
        vk_sync_parts_untracked();
        CHECK(!vk_sync_part_seq());
        for (int k = 1 + (int)rnd(5); k > 0; k--) {
            Cb *b = &chunk[nchunk++ % 2000];
            while (GET(b->queued)) plat_yield();
            begin(b), b->chunk = 1;
            int pair = vk_sync_ts_open((VkCommandBuffer)b);
            use(b);
            vk_sync_ts_close((VkCommandBuffer)b, pair, value);
            b->begun = 0, recorder = 1;
            vk_sync_part((VkCommandBuffer)b);
            CHECK(of(cb)->begun);
        }
        use(of(cb)), last = cb;
        return 1;
    }
    for (int k = (int)rnd(4); k > 0; k--) {
        uint64_t seq = vk_sync_part_seq();
        CHECK(seq > part_was);
        use(of(cb));
        VkCommandBuffer next = vk_sync_split();
        CHECK(next != cb && vk_sync_part_seq() == seq + 1);
        part_was = seq, cb = next;
        if (!rnd(6)) {
            CHECK(vk_sync_part_wait(seq, 0) && vk_sync_part_done() >= seq && GET(parts_ran) >= of(cb)->number);
        }
    }
    use(of(cb)), last = cb;
    return 1;
}
void vk_texture_eager_record(VkCommandBuffer cb, uint64_t value) { CHECK(value == noted && cb == (recorded_as ? last : NULL)); if (cb) CHECK(of(cb)->begun); }

// ---- other threads
static int over;
static uint64_t asked;
static void *waits(void *arg) {
    uint32_t s = 10 + (uint32_t)(intptr_t)arg;
    while (!GET(over)) {
        s = s * 1664525 + 1013904223;
        uint64_t v = vk_sync_issued(), n = GET(nsubs);
        switch (s >> 28 & 3) {
        case 0: CHECK(vk_sync_fence_wait(v, UINT64_MAX) && vk_sync_fence_done() >= v && base_of(ctx.timeline) >= v); break;
        case 1: vk_queue_marker_wait(); CHECK(GET(ran) >= n); break;
        case 2: CHECK(vk_sync_part_wait(0, v) && vk_sync_fence_done() >= v); break;
        default: if (v) CHECK(vk_sync_part_wait(1u << 30, v) && base_of(ctx.timeline) >= v);
        }
        ADD(asked, 1);
        plat_sleep_ns(30000);
    }
    return arg;
}

int main(void) {
    static const uint64_t some[1] = {1}, none[1] = {0};
    setvbuf(stdout, NULL, _IONBF, 0);
    ctx.timeline = (VkSemaphore)&timeline;
    pthread_t gpu, t[3];
    pthread_create(&gpu, NULL, works, NULL);
    for (int device = 0; device < 3; device++) {
        ctx.has_nv_reflex = device != 1, ctx.gfx_family = 0, ctx.props.limits.timestampPeriod = 1;
        SET(timing, device != 1), SET(over, 0), SET(slow, device == 2 ? 3000 : 0);
        uint64_t before = vk_sync_issued();
        if (device) SET(timeline, 0);   // a new one
        vk_sync_start();
        CHECK(vk_sync_issued() == before && base_of(ctx.timeline) == before);
        for (int i = 0; i < 3; i++) pthread_create(&t[i], NULL, waits, (void *)(intptr_t)(i + 1 + device * 3));
        int most = 0;
        for (int i = 0; i < 4000; i++) {
            uint64_t v = vk_sync_reserve(), at = GET(nsubs);
            frame_id++, drained = 0;
            if (i == 2000) SET(timing, 1);
            uint64_t is = vk_sync_submit(rnd(8) ? some : none, 1);
            CHECK(is == v && vk_sync_issued() == v && sent == v && GET(nsubs) > at && !marks);
            if (vk_sync_part_seq()) part_was = vk_sync_part_seq() - 1;
            if (i == 3997) SET(over, 1), SET(slow, 4000000);
            if (i < 3997 && rnd(3)) vk_sync_fence_wait(v > 3 ? v - rnd(3) : v, UINT64_MAX);
            if (allocated > most) most = allocated;
        }
        CHECK(most < 60);               // they are used again
        for (int i = 0; i < 3; i++) pthread_join(t[i], NULL);
        uint64_t v = vk_sync_issued();
        vk_sync_shutdown();
        CHECK(vk_sync_fence_done() == v && !allocated && ctx.gfx_family == 0 && !perf_gpu_stats);
        vk_sync_shutdown();
    }
    CHECK(GET(parts_ran) == nparts && shadow_recorded > 1000 && mirror_recorded > 1000);
    printf("%llu submissions, %llu parts, %llu waits\n", (unsigned long long)vk_sync_issued(), (unsigned long long)nparts, (unsigned long long)asked);
    SET(timeline, 0), vk_sync_start(), vk_sync_finish();
    SET(fails, 1);
    CHECK(!vk_sync_part_wait(1u << 30, 0));
    may_fail = 1;
    vk_queue_marker_wait();
    puts("a lost device went unnoticed");
    return 1;
}
