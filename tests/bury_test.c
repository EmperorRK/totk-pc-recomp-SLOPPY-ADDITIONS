// Runs runtime/vk_bury.c and runtime/vk_upload.c with an imitated GPU: a replay that records and uploads, two threads that
// replace objects under it, one that presents, and the completion thread, all at once. The GPU looks at every object the
// moment it uses it; it must still be there.
// clang <a runtime file's flags> tests/bury_test.c runtime/vk_bury.c runtime/vk_upload.c <platform>
#include "vk_bury.h"
#include "vk_upload.h"
#include "host.h"
#include "platform/platform.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("line %d: %s\n", __LINE__, #c); fflush(stdout); _Exit(1); } } while (0)
#define GET(x) __atomic_load_n(&(x), __ATOMIC_SEQ_CST)
#define SET(x, v) __atomic_store_n(&(x), v, __ATOMIC_SEQ_CST)
void rt_fatal(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); puts(" (fatal)"); fflush(stdout); _Exit(2); }
void rt_log(const char *f, ...) { (void)f; }
void rt_oom_request(void) {}
void vk_headroom_release(void) {}
void vk_wait_note(int k, uint64_t ns) { (void)k, (void)ns; }
void vk_device_fault_report(VkResult r) { (void)r; }
void vk_crumb(VkCommandBuffer cb, int kind, uint64_t n) { (void)cb, (void)kind, (void)n; }
static int checked;
void rec_check_handle(int kind, uint64_t h, int destroy, uint64_t tl, uint64_t gpu) {
    (void)h;
    CHECK(kind == REC_IMAGE || kind == REC_VIEW || kind == REC_BUFFER);
    if (!destroy) return;
    CHECK(tl <= gpu);
    __atomic_add_fetch(&checked, 1, __ATOMIC_RELAXED);
}

// ---- objects. Never given back, so that a late look finds `there` at 0.
typedef struct { int there, kind; } Obj;
static int live, made;
static Obj *obj(int kind) {
    Obj *o = malloc(sizeof *o);
    *o = (Obj){1, kind};
    __atomic_add_fetch(&live, 1, __ATOMIC_RELAXED), __atomic_add_fetch(&made, 1, __ATOMIC_RELAXED);
    return o;
}
static int slow;        // 1: the next destruction takes long; 2: it runs; 3: it is over
static void gone(Obj *o, int kind) {
    if (GET(slow) == 1) { SET(slow, 2); plat_sleep_ms(60); SET(slow, 3); }
    CHECK(o->kind == kind && __atomic_exchange_n(&o->there, 0, __ATOMIC_SEQ_CST) == 1);
    __atomic_sub_fetch(&live, 1, __ATOMIC_RELAXED);
}
enum { IMAGE, OWN_IMAGE, VIEW, BUFFER };
void vkDestroyImage(VkDevice d, VkImage i, const VkAllocationCallbacks *a) { (void)d, (void)a; gone((Obj *)i, IMAGE); }
void vkDestroyImageView(VkDevice d, VkImageView i, const VkAllocationCallbacks *a) { (void)d, (void)a; gone((Obj *)i, VIEW); }
void vmaDestroyImage(VmaAllocator v, VkImage i, VmaAllocation a) { (void)v; CHECK((void *)a == (void *)i); gone((Obj *)i, OWN_IMAGE); }
void vmaDestroyBuffer(VmaAllocator v, VkBuffer i, VmaAllocation a) { (void)v; CHECK((void *)a == (void *)i); gone((Obj *)i, BUFFER); }
VkResult vmaFlushAllocation(VmaAllocator v, VmaAllocation a, VkDeviceSize o, VkDeviceSize n) { (void)v, (void)o, (void)n; CHECK(((Obj *)a)->there); return VK_SUCCESS; }
static void give_up(Obj *o, uint64_t until) {
    switch (o->kind) {
    case IMAGE: vk_defer_image((VkImage)o, NULL); break;
    case OWN_IMAGE: vk_defer_image((VkImage)o, (VmaAllocation)o); break;
    case VIEW: vk_defer_view((VkImageView)o); break;
    default: if (until) vk_defer_buffer_until((VkBuffer)o, (VmaAllocation)o, until); else vk_defer_buffer((VkBuffer)o, (VmaAllocation)o);
    }
}

// ---- the GPU
typedef struct { Obj *use[64]; int n, queued, begun; } Cb;
typedef struct { Obj *use; Cb *cb; uint64_t *sem, value; } Op;
static Op queue[1 << 14];
static uint32_t head, tail;
static uint64_t timeline, issued;
static PlatMutex queue_lock = PLAT_MUTEX_INIT;
static VkCtx ctx;
static int no_device;
VkCtx *vk_ctx(void) { return no_device ? NULL : &ctx; }
void vk_queue_lock(void) { plat_mutex_lock(&queue_lock); }
void vk_queue_unlock(void) { plat_mutex_unlock(&queue_lock); }
uint64_t vk_sync_issued(void) { return GET(issued); }
uint64_t vk_sync_fence_done(void) { return GET(timeline); }
static void push(Op o) {        // queue_lock held
    while (tail - GET(head) >= (1 << 14) - 1) plat_yield();
    queue[tail & ((1 << 14) - 1)] = o;
    SET(tail, tail + 1);
}
static int stop, no_more, held_back;     // no_more: nobody is left who would wait for the GPU
static void step(void) {
    Op o = queue[head & ((1 << 14) - 1)];
    if (o.use) CHECK(GET(o.use->there));
    if (o.cb) {
        for (int i = 0; i < o.cb->n; i++) CHECK(GET(o.cb->use[i]->there));
        SET(o.cb->queued, 0);
    }
    if (o.sem) { CHECK(o.value > *o.sem); SET(*o.sem, o.value); }
    SET(head, head + 1);
}
static void gpu(void *arg) {
    (void)arg;
    uint32_t r = 1;
    while (!GET(no_more) || GET(head) != GET(tail)) {
        if (GET(head) == GET(tail) || GET(held_back)) { plat_yield(); continue; }
        r = r * 1664525 + 1013904223;
        if (r >> 20 == 0) plat_sleep_ms(1);
        step();
    }
}
static int cbs;
VkResult vkAllocateCommandBuffers(VkDevice d, const VkCommandBufferAllocateInfo *a, VkCommandBuffer *cb) { (void)d, (void)a; *cb = calloc(1, sizeof(Cb)); cbs++; return VK_SUCCESS; }
VkResult vkResetCommandBuffer(VkCommandBuffer cb, VkCommandBufferResetFlags f) { (void)f; Cb *b = (Cb *)cb; CHECK(!GET(b->queued) && !b->begun); b->n = 0; return VK_SUCCESS; }
VkResult vkBeginCommandBuffer(VkCommandBuffer cb, const VkCommandBufferBeginInfo *i) { (void)i; Cb *b = (Cb *)cb; CHECK(!b->begun && !b->n); b->begun = 1; return VK_SUCCESS; }
VkResult vkEndCommandBuffer(VkCommandBuffer cb) { Cb *b = (Cb *)cb; CHECK(b->begun); b->begun = 0; return VK_SUCCESS; }
VkResult rc_vkBeginCommandBuffer(VkCommandBuffer cb, const VkCommandBufferBeginInfo *i) { return vkBeginCommandBuffer(cb, i); }
VkResult rc_vkEndCommandBuffer(VkCommandBuffer cb) { return vkEndCommandBuffer(cb); }
VkResult vkCreateCommandPool(VkDevice d, const VkCommandPoolCreateInfo *i, const VkAllocationCallbacks *a, VkCommandPool *p) { (void)d, (void)i, (void)a; *p = (VkCommandPool)(uintptr_t)1; return VK_SUCCESS; }
void vkDestroyCommandPool(VkDevice d, VkCommandPool p, const VkAllocationCallbacks *a) { (void)d, (void)p, (void)a; }
VkResult vkCreateSemaphore(VkDevice d, const VkSemaphoreCreateInfo *i, const VkAllocationCallbacks *a, VkSemaphore *s) {
    (void)d, (void)a;
    uint64_t *v = malloc(8);
    *v = ((const VkSemaphoreTypeCreateInfo *)i->pNext)->initialValue, *s = (VkSemaphore)v;
    return VK_SUCCESS;
}
void vkDestroySemaphore(VkDevice d, VkSemaphore s, const VkAllocationCallbacks *a) { (void)d, (void)a; free((void *)s); }
VkResult vkGetSemaphoreCounterValue(VkDevice d, VkSemaphore s, uint64_t *v) { (void)d; *v = GET(*(uint64_t *)s); return VK_SUCCESS; }
VkResult vkWaitSemaphores(VkDevice d, const VkSemaphoreWaitInfo *w, uint64_t ns) {
    (void)d, (void)ns;
    while (GET(*(uint64_t *)w->pSemaphores[0]) < w->pValues[0]) plat_yield();
    return VK_SUCCESS;
}
VkResult vkQueueSubmit2(VkQueue q, uint32_t n, const VkSubmitInfo2 *s, VkFence f) {
    (void)q, (void)f;
    CHECK(n == 1 && s->signalSemaphoreInfoCount == 1);
    Cb *b = (Cb *)s->pCommandBufferInfos[0].commandBuffer;
    CHECK(!b->begun && !b->queued);
    b->queued = 1;
    push((Op){.cb = b, .sem = (uint64_t *)s->pSignalSemaphoreInfos[0].semaphore, .value = s->pSignalSemaphoreInfos[0].value});
    return VK_SUCCESS;
}

static uint32_t rnd(uint64_t *x, uint32_t n) { *x ^= *x << 13, *x ^= *x >> 7, *x ^= *x << 17; return (uint32_t)(*x >> 24) % n; }

// ---- what the game has, under its lock as the textures are
enum { THINGS = 60 };
static Obj *things[THINGS];
static PlatMutex things_lock = PLAT_MUTEX_INIT;

static void use_in_batch(VkCommandBuffer cb, Obj *o) { Cb *b = (Cb *)cb; if (b->n < 64) b->use[b->n++] = o; }
static Obj *staging(void) { Obj *o = obj(BUFFER); upload_keep((VkBuffer)o, (VmaAllocation)o, 1000); return o; }

static void upload(uint64_t *x) {
    plat_mutex_lock(&things_lock);
    VkCommandBuffer cb = vk_upload_begin();
    CHECK(vk_upload_begin() == cb);     // again on the same thread
    use_in_batch(cb, staging()), use_in_batch(cb, things[rnd(x, THINGS)]);
    CHECK(vk_upload_held() >= 1000);
    vk_upload_end(), vk_upload_end();
    plat_mutex_unlock(&things_lock);
}

static void replacer(void *arg) {
    uint64_t x = 777 + (uint64_t)(uintptr_t)arg;
    while (!GET(stop)) {
        uint32_t i = rnd(&x, THINGS);
        plat_mutex_lock(&things_lock);
        give_up(things[i], 0);
        things[i] = obj((int)rnd(&x, 4));
        if (rnd(&x, 40) == 0) vk_defer_free(malloc(10));
        plat_mutex_unlock(&things_lock);
        if (rnd(&x, 6) == 0) upload(&x);
        if (rnd(&x, 200) == 0) {        // a reader of the program's: its own buffer, destroyed after the wait
            Obj *o = obj(BUFFER);
            use_in_batch(vk_upload_begin(), o);
            vk_upload_end();
            CHECK(vk_upload_flush(1) >= 1);
            gone(o, BUFFER);
        }
        if (rnd(&x, 300) == 0) vk_mem_collect();
        for (volatile uint32_t w = rnd(&x, 3000); w; w--) {}
    }
}

// Copies the image of the newest submission; there is no value that says when that is over.
static void present(void *arg) {
    (void)arg;
    uint64_t x = 4242;
    while (!GET(stop)) {
        plat_mutex_lock(&things_lock);
        vk_queue_lock();
        push((Op){.use = things[rnd(&x, THINGS)]});
        vk_queue_unlock();
        plat_mutex_unlock(&things_lock);
        for (volatile uint32_t w = rnd(&x, 20000); w; w--) {}
    }
}

static void completion(void *arg) {
    (void)arg;
    while (!GET(stop)) if (!vk_mem_reap(16)) plat_yield();
}

static void together(void) {
    uint64_t x = 88172645463325252ull, most = 0;
    for (int i = 0; i < THINGS; i++) things[i] = obj(i % 4);
    PlatThread *t[] = {plat_thread_new(gpu, NULL, "gpu"), plat_thread_new(replacer, (void *)1, "one"), plat_thread_new(replacer, (void *)2, "two"),
                       plat_thread_new(present, NULL, "present"), plat_thread_new(completion, NULL, "completion")};
    Obj *ahead = NULL;
    for (uint64_t t0 = plat_now_ms(); plat_now_ms() - t0 < 2000;) {
        uint64_t v = issued + 1;
        while (GET(timeline) + 3 < v) plat_yield();
        vk_mem_note_fence(v);
        Obj *named[40];
        int n = 0;
        if (ahead) named[n++] = ahead, ahead = NULL;
        while (n < 40) {                // recorded without the lock being held all the time: what it named may go meanwhile
            plat_mutex_lock(&things_lock);
            for (int k = 0; k < 5 && n < 40; k++) named[n++] = things[rnd(&x, THINGS)];
            plat_mutex_unlock(&things_lock);
            if (rnd(&x, 3) == 0) upload(&x);
        }
        if (rnd(&x, 8) == 0) ahead = obj(BUFFER), give_up(ahead, v + 1);      // the next submission will use it
        vk_upload_flush(0);
        vk_queue_lock();
        for (int i = 0; i < n; i++) push((Op){.use = named[i]});
        vk_mem_note_submit(v);
        push((Op){.sem = &timeline, .value = v});
        vk_queue_unlock();
        if (v % 4 == 0) plat_yield();
        SET(issued, v);
        uint64_t c = (uint64_t)bury_count();
        if (c > most) most = c;
    }
    SET(stop, 1);
    for (int i = 1; i < 5; i++) plat_thread_join(t[i]);
    SET(no_more, 1);
    plat_thread_join(t[0]);
    printf("%llu submissions, %llu batches with %d command buffers, %d objects made, at most %llu waiting\n", (unsigned long long)issued,
           (unsigned long long)upload_newest(), cbs, made, (unsigned long long)most);
    CHECK(issued > 60 && upload_newest() > 60 && made > 2000 && cbs < 100 && checked > 1000);
    for (int i = 0; i < THINGS; i++) give_up(things[i], 0);
}

static void reap_one(void *arg) { (void)arg; vk_mem_reap(1); }

static void small_cases(void) {
    // Only so many at a time, in the order of their values; one more than the GPU did waits
    Obj *o[40];
    uint64_t v0 = issued;
    for (int i = 0; i < 40; i++) give_up(o[i] = obj(BUFFER), i % 2 ? v0 + 2 : 0);
    CHECK(bury_count() == 40 && !vk_mem_reap(100) && bury_count() == 40);
    issued = timeline = v0 + 1;
    CHECK(vk_mem_reap(5) == 1 && bury_count() == 35 && !o[0]->there && !o[8]->there && o[10]->there);
    CHECK(vk_mem_reap(15) == 0 && bury_count() == 20 && !o[38]->there && o[1]->there);
    issued = timeline = v0 + 2;
    CHECK(vk_mem_reap(100) == 0 && !bury_count() && !o[1]->there);
    // While an upload batch is open, and until the GPU is past it
    use_in_batch(vk_upload_begin(), o[0] = obj(BUFFER));
    give_up(o[0], 0), vk_upload_end();
    give_up(o[1] = obj(BUFFER), v0 + 9);
    issued = timeline = v0 + 5;
    CHECK(!vk_mem_reap(100) && o[0]->there);
    vk_upload_flush(0);
    CHECK(!vk_mem_reap(100) && o[0]->there && !vk_upload_held());
    step();
    CHECK(!vk_mem_reap(100) && !o[0]->there && o[1]->there);
    // One that waits only for its batch does not keep the others
    use_in_batch(vk_upload_begin(), o[0]), vk_upload_end();
    o[0]->there = 1, live++;
    give_up(o[0], 0);
    timeline = v0 + 20, issued = v0 + 20;
    CHECK(!vk_mem_reap(100) && !o[1]->there && o[0]->there && bury_count() == 1);
    give_up(o[2] = obj(BUFFER), 0);         // behind it, and waits for the batch as well
    // Without a completion thread the flush destroys, else not
    vk_upload_flush(0), step(), vk_upload_flush(0);
    CHECK(o[0]->there);
    vk_upload_begin(), vk_upload_end();
    give_up(o[3] = obj(BUFFER), 0);
    issued = timeline = v0 + 21;
    CHECK(vk_mem_reap(1) == 1 && !o[0]->there && vk_mem_reap(1) == 0 && !o[2]->there && o[3]->there);
    issued = timeline = v0 + 20;
    vk_upload_flush(0), step();
    issued = timeline = v0 + 21, o[0] = o[3];
    vk_mem_collect();
    CHECK(!o[0]->there && !bury_count());
    CHECK(bury_value() == v0 + 22);
    vk_mem_note_fence(v0 + 30), vk_mem_note_fence(v0 + 7);
    CHECK(bury_value() == v0 + 30);
    vk_mem_fault_log();
    no_device = 1;
    CHECK(!vk_upload_flush(1) && !vk_mem_reap(4));
    no_device = 0;
}

int main(void) {
    ctx.timeline = (VkSemaphore)&timeline;
    together();
    vk_upload_flush(0);
    while (head != tail) step();
    bury_shutdown();
    upload_shutdown();
    CHECK(!live);
    uint64_t batches = upload_newest();
    small_cases();
    CHECK(upload_newest() == batches + 3);
    give_up(obj(VIEW), 0), give_up(obj(VIEW), issued + 100);
    issued = timeline = bury_value();
    slow = 1;
    PlatThread *t = plat_thread_new(reap_one, NULL, "slow");
    while (GET(slow) < 2) plat_yield();
    bury_shutdown();
    CHECK(GET(slow) == 3);
    plat_thread_join(t);
    upload_shutdown();
    CHECK(!live);
    puts("ok");
    return 0;
}
