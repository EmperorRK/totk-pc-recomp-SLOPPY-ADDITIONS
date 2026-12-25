#include "vk_upload.h"
#include <stdlib.h>
#include <string.h>
#include "host.h"
#include "platform/platform.h"
#include "vk_bury.h"

typedef struct { VkBuffer buffer; VmaAllocation alloc; } Kept;
typedef struct {
    VkCommandBuffer cb;
    uint64_t number;            // the value of `over` it signals
    uint64_t held;              // bytes of `kept`, and of scratch buffers that go with it
    Kept *kept;
    int nkept, ckept;
} Batch;

static PlatRMutex lock;         // everything here but the numbers; taken after the lock of the textures
static VkCommandPool pool;
static VkSemaphore over;        // a timeline: the newest batch the GPU is past
static Batch cur;               // open while is_open
static int is_open;
static Batch *sent, *spare;     // sent: in order. spare: their command buffers and lists are used again
static int nsent, csent, nspare, cspare;
static uint64_t newest, done, submitted;    // atomic
static int reaped;              // vk_mem_reaper

static void *more(void *p, int *cap, size_t size) {
    *cap = *cap ? *cap * 2 : 16;
    p = realloc(p, (size_t)*cap * size);
    if (!p) rt_fatal("vk: out of memory for uploads");
    return p;
}

uint64_t upload_newest(void) { return __atomic_load_n(&newest, __ATOMIC_ACQUIRE); }
uint64_t upload_done(void) {
    uint64_t v = __atomic_load_n(&done, __ATOMIC_ACQUIRE);
    if (v == __atomic_load_n(&submitted, __ATOMIC_ACQUIRE)) return v;
    if (vkGetSemaphoreCounterValue(vk_ctx()->device, over, &v) != VK_SUCCESS) return __atomic_load_n(&done, __ATOMIC_ACQUIRE);
    return v;
}

static void retire(void) {      // lock held
    uint64_t v = upload_done();
    int k = 0;
    for (; k < nsent && sent[k].number <= v; k++) {
        Batch *b = &sent[k];
        for (int i = 0; i < b->nkept; i++) vmaDestroyBuffer(vk_ctx()->vma, b->kept[i].buffer, b->kept[i].alloc);
        if (nspare == cspare) spare = more(spare, &cspare, sizeof *spare);
        spare[nspare++] = *b;
    }
    if (!k) return;
    __atomic_store_n(&done, sent[k - 1].number, __ATOMIC_RELEASE);
    nsent -= k;
    memmove(sent, sent + k, sizeof *sent * (size_t)nsent);
}

void upload_retire(void) {
    plat_rmutex_lock(&lock);
    retire();
    plat_rmutex_unlock(&lock);
}

static void make_pool(VkCtx *c) {
    VkCommandPoolCreateInfo pi = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = c->gfx_family,
                                  .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT};
    VkSemaphoreTypeCreateInfo ti = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
                                    .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE, .initialValue = newest};
    VkSemaphoreCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext = &ti};
    if (vkCreateCommandPool(c->device, &pi, NULL, &pool) != VK_SUCCESS || vkCreateSemaphore(c->device, &si, NULL, &over) != VK_SUCCESS)
        rt_fatal("vk: no command pool for uploads");
}

VkCommandBuffer vk_upload_begin(void) {
    if (!plat_rmutex_trylock(&lock)) {
        uint64_t t0 = plat_now_ns();
        plat_rmutex_lock(&lock);
        vk_wait_note(VKW_UPLOCK, plat_now_ns() - t0);
    }
    VkCtx *c = vk_ctx();
    if (!c) rt_fatal("vk: upload before vk_init");
    if (is_open) return cur.cb;
    if (!pool) make_pool(c);
    retire();
    if (nspare) {
        cur = spare[--nspare];
        cur.nkept = 0, cur.held = 0;
        vkResetCommandBuffer(cur.cb, 0);
    } else {
        VkCommandBufferAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
                                          .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
        cur = (Batch){0};
        if (vkAllocateCommandBuffers(c->device, &ai, &cur.cb) != VK_SUCCESS) rt_fatal("vk: no command buffer for uploads");
    }
    VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    vkBeginCommandBuffer(cur.cb, &bi);
    cur.number = newest + 1;
    __atomic_store_n(&newest, cur.number, __ATOMIC_RELEASE);
    vk_crumb(cur.cb, VK_CRUMB_UPLOAD, cur.number);
    is_open = 1;
    return cur.cb;
}

void vk_upload_end(void) { plat_rmutex_unlock(&lock); }

void upload_keep(VkBuffer buffer, VmaAllocation alloc, uint64_t size) {
    if (cur.nkept == cur.ckept) cur.kept = more(cur.kept, &cur.ckept, sizeof *cur.kept);
    cur.kept[cur.nkept++] = (Kept){buffer, alloc};
    cur.held += size;
}

void upload_holds(uint64_t size) { if (is_open) cur.held += size; }
VkDeviceSize vk_upload_held(void) { return is_open ? cur.held : 0; }

static void lost(VkResult r, const char *what) {
    vk_device_fault_report(r);
    rt_fatal("vk: upload %s failed (%d; device lost?)", what, (int)r);
}

static void send(VkCtx *c) {
    for (int i = 0; i < cur.nkept; i++) vmaFlushAllocation(c->vma, cur.kept[i].alloc, 0, VK_WHOLE_SIZE);
    vk_crumb(cur.cb, VK_CRUMB_UPLOAD_END, cur.number);
    vkEndCommandBuffer(cur.cb);
    VkCommandBufferSubmitInfo cbi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = cur.cb};
    VkSemaphoreSubmitInfo sig = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = over, .value = cur.number,
                                 .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
    VkSubmitInfo2 si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2, .commandBufferInfoCount = 1, .pCommandBufferInfos = &cbi,
                        .signalSemaphoreInfoCount = 1, .pSignalSemaphoreInfos = &sig};
    vk_queue_lock();
    VkResult r = vkQueueSubmit2(c->gfx_queue, 1, &si, VK_NULL_HANDLE);
    vk_queue_unlock();
    if (r != VK_SUCCESS) lost(r, "submit");
    if (nsent == csent) sent = more(sent, &csent, sizeof *sent);
    sent[nsent++] = cur;
    is_open = 0;
    __atomic_store_n(&submitted, cur.number, __ATOMIC_RELEASE);
}

uint64_t vk_upload_flush(int wait) {
    VkCtx *c = vk_ctx();
    if (!c) return 0;
    plat_rmutex_lock(&lock);
    uint64_t number = newest;
    if (is_open) send(c);
    retire();
    plat_rmutex_unlock(&lock);
    if (wait && upload_done() < number) {
        VkSemaphoreWaitInfo wi = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .semaphoreCount = 1, .pSemaphores = &over, .pValues = &number};
        VkResult r = vkWaitSemaphores(c->device, &wi, UINT64_MAX);
        if (r != VK_SUCCESS) lost(r, "wait");
        upload_retire();
    }
    // The completion thread destroys what is free to go, if it runs: that can take long, and this is the replay's thread
    if (!__atomic_load_n(&reaped, __ATOMIC_RELAXED)) bury_dig(INT32_MAX);
    return number;
}

void vk_mem_reaper(int on) { __atomic_store_n(&reaped, on, __ATOMIC_RELAXED); }

int vk_mem_reap(int most) {
    if (!vk_ctx()) return 0;
    upload_retire();
    return bury_dig(most);
}

void vk_mem_collect(void) { vk_mem_reap(INT32_MAX); }

// Any lock may be held but VMA's.
void vk_oom_release(void) {
    rt_oom_request();
    vk_headroom_release();
    vk_mem_collect();
}

void vk_mem_fault_log(void) {
    bury_fault_log();
    VkCtx *c = vk_ctx();
    uint64_t v = 0;
    VkResult r = c && over ? vkGetSemaphoreCounterValue(c->device, over, &v) : VK_SUCCESS;
    rt_log("vk: upload batches at the fault: %llu opened, the last %s, %llu submitted, the GPU is past %llu%s",
           (unsigned long long)upload_newest(), __atomic_load_n(&is_open, __ATOMIC_RELAXED) ? "still open" : "submitted",
           (unsigned long long)__atomic_load_n(&submitted, __ATOMIC_RELAXED), (unsigned long long)v, r == VK_SUCCESS ? "" : " (lost)");
}

void upload_shutdown(void) {
    VkCtx *c = vk_ctx();
    plat_rmutex_lock(&lock);
    retire();
    for (int i = 0; i < nspare; i++) free(spare[i].kept);
    nspare = 0;
    if (pool) vkDestroyCommandPool(c->device, pool, NULL);
    if (over) vkDestroySemaphore(c->device, over, NULL);
    pool = VK_NULL_HANDLE, over = VK_NULL_HANDLE;
    plat_rmutex_unlock(&lock);
}
