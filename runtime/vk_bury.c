#include "vk_bury.h"
#include <stdlib.h>
#include <string.h>
#include "host.h"
#include "platform/platform.h"
#include "vk_upload.h"

typedef struct { uint64_t handle, value, batch; VmaAllocation alloc; int kind; } Grave;

static PlatMutex lock = PLAT_MUTEX_INIT;    // never held while something is destroyed: vkFreeMemory can take tens of ms
static PlatCond dug = PLAT_COND_INIT;
static Grave *graves;                       // [first, end) in the order of `value`
static int first, end, cap, digging;
static uint64_t recorded, sent;             // atomic: the newest submission whose recording began, and that goes to the queue

// The last ones, for the report of a lost device: an object that went too early is among them.
enum { LAST = 16 };
static struct { Grave g; uint64_t issued; } last[LAST];
static uint64_t nlast;

void vk_mem_note_fence(uint64_t value) {
    uint64_t was = __atomic_load_n(&recorded, __ATOMIC_RELAXED);
    while (was < value && !__atomic_compare_exchange_n(&recorded, &was, value, 1, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED)) {}
}

void vk_mem_note_submit(uint64_t value) { __atomic_store_n(&sent, value, __ATOMIC_SEQ_CST); }

// Never only up to the newest submission: the present thread may have queued a copy of an image behind it, which has no
// value of its own. The next value comes after that. A submission counts from before it goes to the queue: vk_sync_issued
// has it only some time after, when such a copy may already be behind it.
uint64_t bury_value(void) {
    uint64_t next = __atomic_load_n(&sent, __ATOMIC_SEQ_CST), now = __atomic_load_n(&recorded, __ATOMIC_SEQ_CST), issued = vk_sync_issued();
    if (next < issued) next = issued;
    return now > next ? now : next + 1;
}

static int rec_kind(int kind) { return kind == BURY_VIEW ? REC_VIEW : kind == BURY_BUFFER ? REC_BUFFER : REC_IMAGE; }

void bury(int kind, uint64_t handle, VmaAllocation alloc, uint64_t until) {
    if (!handle) return;
    Grave g = {handle, bury_value(), upload_newest(), alloc, kind};
    if (until > g.value) g.value = until;
    if (kind != BURY_MEMORY) rec_check_handle(rec_kind(kind), handle, 0, g.value, vk_sync_fence_done());
    plat_mutex_lock(&lock);
    if (end == cap) {
        if (first > cap / 2) {
            memmove(graves, graves + first, sizeof *graves * (size_t)(end - first));
            end -= first, first = 0;
        } else {
            cap = cap ? cap * 2 : 256;
            graves = realloc(graves, sizeof *graves * (size_t)cap);
            if (!graves) rt_fatal("vk: out of memory for objects that are to go");
        }
    }
    int at = end++;
    for (; at > first && graves[at - 1].value > g.value; at--) graves[at] = graves[at - 1];
    graves[at] = g;
    if (kind != BURY_MEMORY) {
        last[nlast % LAST].g = g, last[nlast % LAST].issued = vk_sync_issued();
        __atomic_store_n(&nlast, nlast + 1, __ATOMIC_RELEASE);
    }
    plat_mutex_unlock(&lock);
}

static void destroy(const Grave *g, uint64_t reached) {
    VkCtx *c = vk_ctx();
    if (g->kind == BURY_MEMORY) { free((void *)(uintptr_t)g->handle); return; }
    rec_check_handle(rec_kind(g->kind), g->handle, 1, g->value, reached);
    if (g->kind == BURY_VIEW) vkDestroyImageView(c->device, (VkImageView)(uintptr_t)g->handle, NULL);
    else if (g->kind == BURY_BUFFER) vmaDestroyBuffer(c->vma, (VkBuffer)(uintptr_t)g->handle, g->alloc);
    else if (g->alloc) vmaDestroyImage(c->vma, (VkImage)(uintptr_t)g->handle, g->alloc);
    else vkDestroyImage(c->device, (VkImage)(uintptr_t)g->handle, NULL);
}

// Takes up to `most` out. What waits for its batch only stays behind, in its order.
static int take(Grave *out, int most, uint64_t value, uint64_t batch, int *is_more) {
    int n = 0, i = first, stay;
    for (; i < end && graves[i].value <= value && n < most; i++)
        if (graves[i].batch <= batch) out[n++] = graves[i], graves[i].handle = 0;
    stay = i;
    for (int k = i; k-- > first;) if (graves[k].handle) graves[--stay] = graves[k];
    first = stay;
    *is_more = 0;
    for (; i < end && graves[i].value <= value && !*is_more; i++) *is_more = graves[i].batch <= batch;
    return n;
}

int bury_dig(int most) {
    enum { AT_ONCE = 16 };
    Grave g[AT_ONCE];
    VkCtx *c = vk_ctx();
    int is_more = 1;
    if (!c) return 0;
    while (is_more && most > 0) {
        uint64_t batch = upload_done(), value = 0;
        if (c->timeline) vkGetSemaphoreCounterValue(c->device, c->timeline, &value);
        plat_mutex_lock(&lock);
        int n = take(g, most < AT_ONCE ? most : AT_ONCE, value, batch, &is_more);
        digging++;
        plat_mutex_unlock(&lock);
        for (int i = 0; i < n; i++) destroy(&g[i], value);
        most -= n;
        plat_mutex_lock(&lock);
        if (!--digging) plat_cond_broadcast(&dug);
        plat_mutex_unlock(&lock);
    }
    return is_more;
}

int bury_count(void) {
    plat_mutex_lock(&lock);
    int n = end - first;
    plat_mutex_unlock(&lock);
    return n;
}

void bury_shutdown(void) {
    plat_mutex_lock(&lock);
    while (digging) plat_cond_wait(&dug, &lock);
    for (int i = first; i < end; i++) destroy(&graves[i], UINT64_MAX);
    first = end = 0;
    plat_mutex_unlock(&lock);
}

void vk_defer_image(VkImage image, VmaAllocation alloc) { bury(BURY_IMAGE, (uint64_t)(uintptr_t)image, alloc, 0); }
void vk_defer_view(VkImageView view) { bury(BURY_VIEW, (uint64_t)(uintptr_t)view, NULL, 0); }
void vk_defer_buffer(VkBuffer buffer, VmaAllocation alloc) { bury(BURY_BUFFER, (uint64_t)(uintptr_t)buffer, alloc, 0); }
void vk_defer_buffer_until(VkBuffer buffer, VmaAllocation alloc, uint64_t value) { bury(BURY_BUFFER, (uint64_t)(uintptr_t)buffer, alloc, value); }
void vk_defer_free(void *p) { bury(BURY_MEMORY, (uint64_t)(uintptr_t)p, NULL, 0); }

void bury_fault_log(void) {
    static const char *const names[] = {"image", "view", "buffer"};
    rt_log("vk: deferred frees at the fault: %d pending, recording %llu, submitted %llu, done %llu",
           __atomic_load_n(&end, __ATOMIC_RELAXED) - __atomic_load_n(&first, __ATOMIC_RELAXED),
           (unsigned long long)__atomic_load_n(&recorded, __ATOMIC_RELAXED), (unsigned long long)vk_sync_issued(),
           (unsigned long long)vk_sync_fence_done());
    uint64_t n = __atomic_load_n(&nlast, __ATOMIC_ACQUIRE);
    for (uint64_t k = n > LAST ? n - LAST : 0; k < n; k++) {
        const Grave *g = &last[k % LAST].g;
        rt_log("vk:   deferred free %llu: %s %#llx, stamp %llu (submitted then %llu), upload batch %llu", (unsigned long long)k,
               names[g->kind % 3], (unsigned long long)g->handle, (unsigned long long)g->value,
               (unsigned long long)last[k % LAST].issued, (unsigned long long)g->batch);
    }
}
