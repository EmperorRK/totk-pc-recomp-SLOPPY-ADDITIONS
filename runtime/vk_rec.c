// The recorder thread: see vk_rec.h. Every wrapper here has a player next to it: the wrapper leaves the arguments of its
// call in the queue (vk_callq.h), lists copied in behind them, and the player makes the call on the recorder, into the
// command buffer of the part being recorded.
#define VK_REC_IMPL   // this file calls the real vkCmd*
#include "cfg.h"
#include "host.h"
#include "memx.h"
#include "vk.h"
#include "vk_callq.h"

static CallQueue calls;
// The submitting thread's. Other threads read `part` to see that a command buffer is not the one being recorded.
static struct {
    _Alignas(64) VkCommandBuffer part;   // the command buffer whose calls are queued; NULL: none
    int ended;                           // the recorder ended a command buffer that rec_submit has not handed over yet
    uint64_t handed;                     // submissions given to the recorder
    uint64_t parts, queued_parts, aside; // since the last rec_stats_log; aside: calls made here after a drain
} S;
// The recorder's.
static struct {
    _Alignas(64) VkCommandBuffer into;   // where its calls go
    uint64_t submitted;                  // of S.handed, on the queue
    int failed;                          // the first VkResult of a submission that was not VK_SUCCESS
} R;
static struct { _Alignas(64) uint64_t n, ns; } queue_waits;   // rec_queue_wait, any thread
static _Thread_local int is_recorder;

#define WORDS(bytes) (((bytes) + 7) & ~(size_t)7)

// ---- parts

static void rec_thread(void *prio) {
    plat_thread_priority((int)(intptr_t)prio);   // the submitting thread's
    perf_core_thread(PCORE_RECORDER);
    is_recorder = 1;
    cq_serve(&calls);
}

// Whether the next part is the recorder's; starts the thread at the first one.
static int recording(void) {
    static int mode = -1;   // the setting, or 0 when the thread could not be started
    if (mode < 0) {
        // On for every GPU. Versions 0.2.8 to 0.3.x showed lost devices and hangs at startup with it on RDNA 2, 3 and 4
        // (issues #5, #40, #277, #283); since a part stays on one thread from begin to submission, players report
        // more frames there instead. The setting is the way out for a driver that still fails.
        mode = rt_knob("VK_RECORDER", "1");
        if (mode) {
            cq_open(&calls, plat_cpu_usable());
            if (!plat_thread_new(rec_thread, (void *)(intptr_t)plat_thread_priority_get(), "vk recorder")) mode = 0;
            if (!mode) rt_log("vk_rec: no recorder thread: the replay makes its Vulkan calls itself");
            else rt_log("vk_rec: the replay's Vulkan commands are made by a recorder thread%s",
                        mode == 2 ? " in the B blocks (TOTK_AB)" : "");
        }
    }
    return RT_KNOB_ON(mode);
}

void rec_drain(void) { cq_drain(&calls); }
int rec_owns(VkCommandBuffer cb) { return cb && cb == __atomic_load_n(&S.part, __ATOMIC_RELAXED); }

static void *aside(void) {
    rec_drain();
    S.aside++;
    return NULL;
}

// Room in the queue for a call into cb; NULL: the caller makes the call itself, now.
static inline void *room(VkCommandBuffer cb, CqPlay play, size_t bytes) {
    if (cb != __atomic_load_n(&S.part, __ATOMIC_RELAXED)) return NULL;
    void *a = cq_room(&calls, play, bytes);
    return a ? a : aside();
}

static void done(void) { cq_done(&calls); }

typedef struct { VkCommandBuffer cb; int crumb; uint64_t n; } Mark;

static void begin(VkCommandBuffer cb, int crumb, uint64_t n) {
    vkBeginCommandBuffer(cb, &(VkCommandBufferBeginInfo){.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                                         .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT});
    if (crumb) vk_crumb(cb, crumb, n);
}

static void play_begin(void *args) {
    Mark *a = args;
    R.into = a->cb;
    begin(a->cb, a->crumb, a->n);
}

static void play_end(void *args) {
    Mark *a = args;
    if (a->crumb) vk_crumb(a->cb, a->crumb, a->n);
    vkEndCommandBuffer(a->cb);
}

// Starts and ends of parts go out at once: the recorder can begin while the first commands are still being found.
static void mark(CqPlay play, VkCommandBuffer cb, int crumb, uint64_t n) {
    *(Mark *)cq_room(&calls, play, sizeof(Mark)) = (Mark){cb, crumb, n};
    cq_give(&calls);
}

void rec_begin(VkCommandBuffer cb, uint64_t fence, int crumb, uint64_t n) {
    (void)fence;
    S.parts++;
    if (!recording()) {
        rec_drain();   // the part before may have been queued, and only one thread at a time may use the part pool
        begin(cb, crumb, n);
        return;
    }
    S.queued_parts++;
    mark(play_begin, cb, crumb, n);
    __atomic_store_n(&S.part, cb, __ATOMIC_RELAXED);
}

int rec_end_cb(VkCommandBuffer cb, int crumb, uint64_t n) {
    if (!rec_owns(cb)) {
        if (crumb) vk_crumb(cb, crumb, n);
        return 0;
    }
    __atomic_store_n(&S.part, NULL, __ATOMIC_RELAXED);
    S.ended = 1;
    mark(play_end, cb, crumb, n);
    return 1;
}

// ---- submissions

typedef struct {
    VkSubmitInfo2 si;   // its pointers are set by the player
    VkLatencySubmissionPresentIdNV frame;
    VkCommandBufferSubmitInfo cb[2];
    VkSemaphoreSubmitInfo sig[2];
} Submission;

VkResult vk_queue_submit_now(const VkSubmitInfo2 *si) {
    vk_queue_lock();
    VkResult r = vkQueueSubmit2(vk_ctx()->gfx_queue, 1, si, VK_NULL_HANDLE);
    vk_queue_unlock();
    return r;
}

static void play_submit(void *args) {
    Submission *a = args;
    if (a->si.pNext) a->si.pNext = &a->frame;
    a->si.pCommandBufferInfos = a->cb, a->si.pSignalSemaphoreInfos = a->sig;
    VkResult r = vk_queue_submit_now(&a->si);
    if (r != VK_SUCCESS && !R.failed) __atomic_store_n(&R.failed, r, __ATOMIC_RELEASE);
    __atomic_store_n(&R.submitted, R.submitted + 1, __ATOMIC_RELEASE);
}

// Does not wait for the recorder, which cost the submitting thread 0.3 ms a frame in a town on a Ryzen 7900X. What the
// part signals counts as issued right away (vk_sync.c): a wait for a timeline value may come before its submission.
VkResult rec_submit(const VkSubmitInfo2 *si) {
    if (!S.ended) return vk_queue_submit_now(si);
    S.ended = 0;
    const VkBaseInStructure *next = si->pNext;
    if (si->commandBufferInfoCount > 2 || si->signalSemaphoreInfoCount > 2 || si->waitSemaphoreInfoCount ||
        (next && (next->sType != VK_STRUCTURE_TYPE_LATENCY_SUBMISSION_PRESENT_ID_NV || next->pNext)))
        rt_fatal("vk_rec: a submission of %u command buffers, %u waits and %u signals the recorder cannot carry",
                 si->commandBufferInfoCount, si->waitSemaphoreInfoCount, si->signalSemaphoreInfoCount);
    Submission *a = cq_room(&calls, play_submit, sizeof *a);
    a->si = *si;
    if (next) a->frame = *(const VkLatencySubmissionPresentIdNV *)next;
    for (uint32_t i = 0; i < si->commandBufferInfoCount; i++) a->cb[i] = si->pCommandBufferInfos[i];
    for (uint32_t i = 0; i < si->signalSemaphoreInfoCount; i++) a->sig[i] = si->pSignalSemaphoreInfos[i];
    __atomic_store_n(&S.handed, S.handed + 1, __ATOMIC_RELEASE);
    cq_give(&calls);
    return (VkResult)__atomic_load_n(&R.failed, __ATOMIC_ACQUIRE);
}

void rec_queue_wait(void) {
    uint64_t want = __atomic_load_n(&S.handed, __ATOMIC_ACQUIRE);
    if (is_recorder || __atomic_load_n(&R.submitted, __ATOMIC_ACQUIRE) >= want) return;
    uint64_t t0 = plat_now_ns();
    for (unsigned i = 0; __atomic_load_n(&R.submitted, __ATOMIC_ACQUIRE) < want; i++)
        if (i < 20000) __builtin_ia32_pause();
        else plat_yield();
    __atomic_add_fetch(&queue_waits.n, 1, __ATOMIC_RELAXED);
    __atomic_add_fetch(&queue_waits.ns, plat_now_ns() - t0, __ATOMIC_RELAXED);
}

void rec_stats_log(void) {
    static uint64_t words, handed;
    if (!(rt_trace & RT_TRACE_PERF) || !S.parts) return;
    typedef unsigned long long U;
    rt_log("vk_rec: %llu of %llu parts recorded by the recorder: %.1f MiB of calls, %llu drains (%llu for a call the "
           "queue cannot carry) waited %.2f ms in all, queue full %llu times, %llu submissions; the recorder slept %llu "
           "times and was woken %llu times; others waited for its submissions %llu times (%.2f ms)",
           (U)S.queued_parts, (U)S.parts, (double)(calls.in - words) / (1 << 17), (U)calls.drains, (U)S.aside,
           (double)calls.drain_ns / 1e6, (U)calls.full, (U)(S.handed - handed),
           (U)__atomic_exchange_n(&calls.sleeps, 0, __ATOMIC_RELAXED), (U)calls.wakes,
           (U)__atomic_exchange_n(&queue_waits.n, 0, __ATOMIC_RELAXED),
           (double)__atomic_exchange_n(&queue_waits.ns, 0, __ATOMIC_RELAXED) / 1e6);
    words = calls.in, handed = S.handed;
    S.parts = S.queued_parts = S.aside = 0;
    calls.full = calls.drains = calls.drain_ns = calls.wakes = 0;
}

// ---- lists behind the arguments, each starting on a word

static inline void *behind(void *args, size_t bytes) { return (uint8_t *)args + WORDS(bytes); }

static inline void put(uint8_t **at, const void *list, size_t bytes) {
    MX_CPY(*at, list, bytes);
    *at += WORDS(bytes);
}

static inline const void *take(uint8_t **at, size_t bytes) {
    const void *list = *at;
    *at += WORDS(bytes);
    return list;
}

// ---- vkCmd*

// A wrapper and its player. k: the arguments in the queue, bytes: of the lists behind them.
#define COMMAND(name, PARAMS, FIELDS, BYTES, NOW, KEEP, PLAY)                                                          \
    typedef struct { FIELDS; } Args_##name;                                                                            \
    static void play_##name(void *args) {                                                                              \
        Args_##name *k = args;                                                                                         \
        vkCmd##name PLAY;                                                                                              \
    }                                                                                                                  \
    void rc_vkCmd##name PARAMS {                                                                                       \
        Args_##name *k = room(cb, play_##name, WORDS(sizeof *k) + (BYTES));                                            \
        if (!k) { vkCmd##name NOW; return; }                                                                           \
        KEEP;                                                                                                          \
        done();                                                                                                        \
    }
#define CB VkCommandBuffer cb
#define TO R.into

#define V0(name) COMMAND(name, (CB), char none, 0, (cb), (void)0, (((void)k, TO)))
#define V1(name, A) COMMAND(name, (CB, A a), A a, 0, (cb, a), k->a = a, (TO, k->a))
#define V2(name, A, B) COMMAND(name, (CB, A a, B b), A a; B b, 0, (cb, a, b), (k->a = a, k->b = b), (TO, k->a, k->b))
#define V3(name, A, B, C)                                                                                              \
    COMMAND(name, (CB, A a, B b, C c), A a; B b; C c, 0, (cb, a, b, c), (k->a = a, k->b = b, k->c = c),                \
            (TO, k->a, k->b, k->c))
#define V4(name, A, B, C, D)                                                                                           \
    COMMAND(name, (CB, A a, B b, C c, D d), A a; B b; C c; D d, 0, (cb, a, b, c, d),                                   \
            (k->a = a, k->b = b, k->c = c, k->d = d), (TO, k->a, k->b, k->c, k->d))
#define V5(name, A, B, C, D, E)                                                                                        \
    COMMAND(name, (CB, A a, B b, C c, D d, E e), A a; B b; C c; D d; E e, 0, (cb, a, b, c, d, e),                      \
            (k->a = a, k->b = b, k->c = c, k->d = d, k->e = e), (TO, k->a, k->b, k->c, k->d, k->e))
REC_VALUES(V0, V1, V2, V3, V4, V5)

#define LIST behind(k, sizeof *k)
#define KEEP_LIST(n, list) (k->count = n, MX_CPY(LIST, list, sizeof *(list) * (n)))
#define L0(name, T)                                                                                                    \
    COMMAND(name, (CB, uint32_t n, const T *list), uint32_t count, sizeof(T) * n, (cb, n, list), KEEP_LIST(n, list),   \
            (TO, k->count, LIST))
#define L2(name, T, A, B)                                                                                              \
    COMMAND(name, (CB, A a, B b, uint32_t n, const T *list), A a; B b; uint32_t count, sizeof(T) * n,                  \
            (cb, a, b, n, list), (k->a = a, k->b = b); KEEP_LIST(n, list), (TO, k->a, k->b, k->count, LIST))
#define L3(name, T, A, B, C)                                                                                           \
    COMMAND(name, (CB, A a, B b, C c, uint32_t n, const T *list), A a; B b; C c; uint32_t count, sizeof(T) * n,        \
            (cb, a, b, c, n, list), (k->a = a, k->b = b, k->c = c); KEEP_LIST(n, list),                                \
            (TO, k->a, k->b, k->c, k->count, LIST))
#define L4(name, T, A, B, C, D)                                                                                        \
    COMMAND(name, (CB, A a, B b, C c, D d, uint32_t n, const T *list), A a; B b; C c; D d; uint32_t count,             \
            sizeof(T) * n, (cb, a, b, c, d, n, list), (k->a = a, k->b = b, k->c = c, k->d = d); KEEP_LIST(n, list),    \
            (TO, k->a, k->b, k->c, k->d, k->count, LIST))
REC_LISTS(L0, L2, L3, L4)

COMMAND(SetBlendConstants, (CB, const float c[4]), float c[4], 0, (cb, c), memcpy(k->c, c, sizeof k->c), (TO, k->c))
COMMAND(BlitImage, (CB, VkImage src, VkImageLayout sl, VkImage dst, VkImageLayout dl, uint32_t n, const VkImageBlit *r, VkFilter f),
        VkImage src; VkImage dst; VkImageLayout sl; VkImageLayout dl; VkFilter f; uint32_t count, sizeof *r * n, (cb, src, sl, dst, dl, n, r, f),
        (k->src = src, k->dst = dst, k->sl = sl, k->dl = dl, k->f = f); KEEP_LIST(n, r),
        (TO, k->src, k->sl, k->dst, k->dl, k->count, LIST, k->f))
COMMAND(ClearColorImage, (CB, VkImage img, VkImageLayout l, const VkClearColorValue *v, uint32_t n, const VkImageSubresourceRange *r),
        VkImage img; VkImageLayout l; VkClearColorValue v; uint32_t count, sizeof *r * n, (cb, img, l, v, n, r),
        (k->img = img, k->l = l, k->v = *v); KEEP_LIST(n, r), (TO, k->img, k->l, &k->v, k->count, LIST))
COMMAND(ClearDepthStencilImage, (CB, VkImage img, VkImageLayout l, const VkClearDepthStencilValue *v, uint32_t n, const VkImageSubresourceRange *r),
        VkImage img; VkImageLayout l; VkClearDepthStencilValue v; uint32_t count, sizeof *r * n, (cb, img, l, v, n, r),
        (k->img = img, k->l = l, k->v = *v); KEEP_LIST(n, r), (TO, k->img, k->l, &k->v, k->count, LIST))
COMMAND(PushConstants, (CB, VkPipelineLayout l, VkShaderStageFlags st, uint32_t off, uint32_t n, const void *data),
        VkPipelineLayout l; VkShaderStageFlags st; uint32_t off; uint32_t n, n, (cb, l, st, off, n, data),
        (k->l = l, k->st = st, k->off = off, k->n = n); MX_CPY(LIST, data, n), (TO, k->l, k->st, k->off, k->n, LIST))

// ---- commands with more than one list

typedef struct { uint32_t na, nr; } Args_Clears;
static void play_clears(void *args) {
    Args_Clears *k = args;
    uint8_t *at = LIST;
    const VkClearAttachment *a = take(&at, sizeof *a * k->na);
    vkCmdClearAttachments(R.into, k->na, a, k->nr, (const VkClearRect *)at);
}
void rc_vkCmdClearAttachments(CB, uint32_t na, const VkClearAttachment *a, uint32_t nr, const VkClearRect *r) {
    Args_Clears *k = room(cb, play_clears, WORDS(sizeof *k) + WORDS(sizeof *a * na) + sizeof *r * nr);
    if (!k) { vkCmdClearAttachments(cb, na, a, nr, r); return; }
    uint8_t *at = LIST;
    k->na = na, k->nr = nr;
    put(&at, a, sizeof *a * na), put(&at, r, sizeof *r * nr);
    done();
}

typedef struct { VkPipelineLayout l; VkPipelineBindPoint bp; uint32_t first, n, ndyn; } Args_Sets;
static void play_sets(void *args) {
    Args_Sets *k = args;
    uint8_t *at = LIST;
    const VkDescriptorSet *sets = take(&at, sizeof *sets * k->n);
    vkCmdBindDescriptorSets(R.into, k->bp, k->l, k->first, k->n, sets, k->ndyn, (const uint32_t *)at);
}
void rc_vkCmdBindDescriptorSets(CB, VkPipelineBindPoint bp, VkPipelineLayout l, uint32_t first, uint32_t n,
                                const VkDescriptorSet *sets, uint32_t ndyn, const uint32_t *dyn) {
    Args_Sets *k = room(cb, play_sets, WORDS(sizeof *k) + sizeof *sets * n + sizeof *dyn * ndyn);
    if (!k) { vkCmdBindDescriptorSets(cb, bp, l, first, n, sets, ndyn, dyn); return; }
    uint8_t *at = LIST;
    k->l = l, k->bp = bp, k->first = first, k->n = n, k->ndyn = ndyn;
    put(&at, sets, sizeof *sets * n), put(&at, dyn, sizeof *dyn * ndyn);
    done();
}

typedef struct { uint32_t first, n; int sized, strided; } Args_Vertices;   // buffers, offsets, then the sizes and strides given
static void play_vertices(void *args) {
    Args_Vertices *k = args;
    uint8_t *at = LIST;
    const VkBuffer *buf = take(&at, sizeof *buf * k->n);
    const VkDeviceSize *off = take(&at, sizeof *off * k->n), *size = k->sized ? take(&at, sizeof *size * k->n) : NULL;
    vkCmdBindVertexBuffers2(R.into, k->first, k->n, buf, off, size, k->strided ? (const VkDeviceSize *)at : NULL);
}
void rc_vkCmdBindVertexBuffers2(CB, uint32_t first, uint32_t n, const VkBuffer *buf, const VkDeviceSize *off,
                                const VkDeviceSize *size, const VkDeviceSize *stride) {
    size_t each = sizeof *off * n;
    Args_Vertices *k = room(cb, play_vertices, WORDS(sizeof *k) + sizeof *buf * n + each * (1u + !!size + !!stride));
    if (!k) { vkCmdBindVertexBuffers2(cb, first, n, buf, off, size, stride); return; }
    uint8_t *at = LIST;
    k->first = first, k->n = n, k->sized = size != NULL, k->strided = stride != NULL;
    put(&at, buf, sizeof *buf * n), put(&at, off, each);
    if (size) put(&at, size, each);
    if (stride) put(&at, stride, each);
    done();
}

// ---- commands that take a structure: the queue holds the structure, its player points it at the lists behind it

// A list pointer in a structure in the queue: the caller's until the player sets it, and NULL stays NULL.
#define POINT(field, n) ((field) = (field) ? take(&at, sizeof *(field) * (n)) : NULL)
#define ANY_NEXT(yes, list, n) for (uint32_t i_ = 0; i_ < (n); i_++) (yes) |= (list)[i_].pNext != NULL

static void play_barrier(void *args) {
    VkDependencyInfo *k = args;
    uint8_t *at = LIST;
    POINT(k->pMemoryBarriers, k->memoryBarrierCount);
    POINT(k->pBufferMemoryBarriers, k->bufferMemoryBarrierCount);
    POINT(k->pImageMemoryBarriers, k->imageMemoryBarrierCount);
    vkCmdPipelineBarrier2(R.into, k);
}
void rc_vkCmdPipelineBarrier2(CB, const VkDependencyInfo *di) {
    uint32_t nm = di->memoryBarrierCount, nb = di->bufferMemoryBarrierCount, ni = di->imageMemoryBarrierCount;
    int next = di->pNext != NULL;
    ANY_NEXT(next, di->pMemoryBarriers, nm);
    ANY_NEXT(next, di->pBufferMemoryBarriers, nb);
    ANY_NEXT(next, di->pImageMemoryBarriers, ni);
    size_t m = sizeof *di->pMemoryBarriers * nm, b = sizeof *di->pBufferMemoryBarriers * nb, i = sizeof *di->pImageMemoryBarriers * ni;
    VkDependencyInfo *k = room(cb, play_barrier, next ? SIZE_MAX / 2 : WORDS(sizeof *k) + WORDS(m) + WORDS(b) + WORDS(i));
    if (!k) { vkCmdPipelineBarrier2(cb, di); return; }
    uint8_t *at = LIST;
    *k = *di;
    if (di->pMemoryBarriers) put(&at, di->pMemoryBarriers, m);
    if (di->pBufferMemoryBarriers) put(&at, di->pBufferMemoryBarriers, b);
    if (di->pImageMemoryBarriers) put(&at, di->pImageMemoryBarriers, i);
    done();
}

static void play_rendering(void *args) {
    VkRenderingInfo *k = args;
    uint8_t *at = LIST;
    POINT(k->pColorAttachments, k->colorAttachmentCount);
    POINT(k->pDepthAttachment, 1);
    POINT(k->pStencilAttachment, 1);
    vkCmdBeginRendering(R.into, k);
}
void rc_vkCmdBeginRendering(CB, const VkRenderingInfo *ri) {
    const VkRenderingAttachmentInfo *c = ri->pColorAttachments, *d = ri->pDepthAttachment, *s = ri->pStencilAttachment;
    int next = ri->pNext || (d && d->pNext) || (s && s->pNext);
    ANY_NEXT(next, c, ri->colorAttachmentCount);
    size_t colors = sizeof *c * ri->colorAttachmentCount, both = (!!d + !!s) * WORDS(sizeof *d);
    VkRenderingInfo *k = room(cb, play_rendering, next ? SIZE_MAX / 2 : WORDS(sizeof *k) + WORDS(colors) + both);
    if (!k) { vkCmdBeginRendering(cb, ri); return; }
    uint8_t *at = LIST;
    *k = *ri;
    if (c) put(&at, c, colors);
    if (d) put(&at, d, sizeof *d);
    if (s) put(&at, s, sizeof *s);
    done();
}

// ---- commands reached through a device function pointer

typedef struct { PFN_vkCmdPushDescriptorSetWithTemplateKHR fn; VkDescriptorUpdateTemplate tpl; VkPipelineLayout l; uint32_t set; } Args_PushTpl;
static void play_push_tpl(void *args) {
    Args_PushTpl *k = args;
    k->fn(R.into, k->tpl, k->l, k->set, LIST);
}
void rec_push_tpl(PFN_vkCmdPushDescriptorSetWithTemplateKHR fn, CB, VkDescriptorUpdateTemplate tpl, VkPipelineLayout l,
                  uint32_t set, const void *data, uint32_t bytes) {
    Args_PushTpl *k = room(cb, play_push_tpl, WORDS(sizeof *k) + bytes);
    if (!k) { fn(cb, tpl, l, set, data); return; }
    k->fn = fn, k->tpl = tpl, k->l = l, k->set = set;
    MX_CPY(LIST, data, bytes);
    done();
}

typedef struct { PFN_vkUpdateDescriptorSetWithTemplate fn; VkDevice dev; VkDescriptorSet set; VkDescriptorUpdateTemplate tpl; } Args_SetTpl;
static void play_set_tpl(void *args) {
    Args_SetTpl *k = args;
    k->fn(k->dev, k->set, k->tpl, LIST);
}
void rec_set_tpl(PFN_vkUpdateDescriptorSetWithTemplate fn, CB, VkDevice dev, VkDescriptorSet set,
                 VkDescriptorUpdateTemplate tpl, const void *data, uint32_t bytes) {
    Args_SetTpl *k = room(cb, play_set_tpl, WORDS(sizeof *k) + bytes);
    if (!k) { fn(dev, set, tpl, data); return; }
    k->fn = fn, k->dev = dev, k->set = set, k->tpl = tpl;
    MX_CPY(LIST, data, bytes);
    done();
}

typedef struct { PFN_vkCmdPushDescriptorSetKHR fn; VkPipelineLayout l; VkPipelineBindPoint bp; uint32_t set, n; } Args_Push;
static void play_push(void *args) {   // the writes, then the lists of each
    Args_Push *k = args;
    uint8_t *at = LIST;
    VkWriteDescriptorSet *w = (VkWriteDescriptorSet *)at;
    at += WORDS(sizeof *w * k->n);
    for (uint32_t i = 0; i < k->n; i++) {
        POINT(w[i].pBufferInfo, w[i].descriptorCount);
        POINT(w[i].pImageInfo, w[i].descriptorCount);
        POINT(w[i].pTexelBufferView, w[i].descriptorCount);
    }
    k->fn(R.into, k->bp, k->l, k->set, k->n, w);
}
void rec_push(PFN_vkCmdPushDescriptorSetKHR fn, CB, VkPipelineBindPoint bp, VkPipelineLayout l, uint32_t set, uint32_t n,
              const VkWriteDescriptorSet *w) {
    int next = 0;
    ANY_NEXT(next, w, n);
    size_t bytes = WORDS(sizeof(Args_Push)) + WORDS(sizeof *w * n);
    for (uint32_t i = 0; i < n; i++)
        bytes += w[i].descriptorCount * ((w[i].pBufferInfo ? sizeof *w->pBufferInfo : 0) + (w[i].pImageInfo ? sizeof *w->pImageInfo : 0) +
                                         (w[i].pTexelBufferView ? sizeof *w->pTexelBufferView : 0));
    Args_Push *k = room(cb, play_push, next ? SIZE_MAX / 2 : bytes);
    if (!k) { fn(cb, bp, l, set, n, w); return; }
    k->fn = fn, k->l = l, k->bp = bp, k->set = set, k->n = n;
    uint8_t *at = LIST;
    put(&at, w, sizeof *w * n);
    for (uint32_t i = 0; i < n; i++) {
        uint32_t c = w[i].descriptorCount;
        if (w[i].pBufferInfo) put(&at, w[i].pBufferInfo, sizeof *w->pBufferInfo * c);
        if (w[i].pImageInfo) put(&at, w[i].pImageInfo, sizeof *w->pImageInfo * c);
        if (w[i].pTexelBufferView) put(&at, w[i].pTexelBufferView, sizeof *w->pTexelBufferView * c);
    }
    done();
}

typedef struct { PFN_vkCmdSetVertexInputEXT fn; uint32_t nb, na; } Args_VertexInput;
static void play_vertex_input(void *args) {
    Args_VertexInput *k = args;
    uint8_t *at = LIST;
    const VkVertexInputBindingDescription2EXT *b = take(&at, sizeof *b * k->nb);
    k->fn(R.into, k->nb, b, k->na, (const VkVertexInputAttributeDescription2EXT *)at);
}
void rec_vertex_input(PFN_vkCmdSetVertexInputEXT fn, CB, uint32_t nb, const VkVertexInputBindingDescription2EXT *b,
                      uint32_t na, const VkVertexInputAttributeDescription2EXT *a) {
    Args_VertexInput *k = room(cb, play_vertex_input, WORDS(sizeof *k) + WORDS(sizeof *b * nb) + sizeof *a * na);
    if (!k) { fn(cb, nb, b, na, a); return; }
    uint8_t *at = LIST;
    k->fn = fn, k->nb = nb, k->na = na;
    put(&at, b, sizeof *b * nb), put(&at, a, sizeof *a * na);   // neither structure has extensions, so no pNext to follow
    done();
}

typedef struct { PFN_vkCmdBindTransformFeedbackBuffersEXT bind; PFN_vkCmdBeginTransformFeedbackEXT begin; VkBuffer buf; VkDeviceSize off, size; } Args_Xfb;
static void xfb_begin(const Args_Xfb *x, CB) {
    x->bind(cb, 0, 1, &x->buf, &x->off, &x->size);
    x->begin(cb, 0, 0, NULL, NULL);
}
static void play_xfb_begin(void *args) { xfb_begin(args, R.into); }
void rec_xfb_begin(PFN_vkCmdBindTransformFeedbackBuffersEXT bind, PFN_vkCmdBeginTransformFeedbackEXT begin, CB, VkBuffer buf,
                   VkDeviceSize off, VkDeviceSize size) {
    Args_Xfb x = {bind, begin, buf, off, size}, *k = room(cb, play_xfb_begin, sizeof x);
    if (!k) { xfb_begin(&x, cb); return; }
    *k = x;
    done();
}

static void play_xfb_end(void *args) { (*(PFN_vkCmdEndTransformFeedbackEXT *)args)(R.into, 0, 0, NULL, NULL); }
void rec_xfb_end(PFN_vkCmdEndTransformFeedbackEXT fn, CB) {
    PFN_vkCmdEndTransformFeedbackEXT *k = room(cb, play_xfb_end, sizeof fn);
    if (!k) { fn(cb, 0, 0, NULL, NULL); return; }
    *k = fn;
    done();
}

typedef struct { uint32_t id; int end; } Args_PassMark;
static void play_pass_mark(void *args) { vk_pass_mark_cmd(R.into, ((Args_PassMark *)args)->id, ((Args_PassMark *)args)->end); }
void rec_pass_mark(CB, uint32_t id, int end) {
    Args_PassMark *k = room(cb, play_pass_mark, sizeof *k);
    if (!k) { vk_pass_mark_cmd(cb, id, end); return; }
    *k = (Args_PassMark){id, end};
    done();
}

// One value.
#define STATE(name, Fn, T)                                                                                             \
    typedef struct { Fn fn; T v; } Args_##name;                                                                        \
    static void play_##name(void *args) { ((Args_##name *)args)->fn(R.into, ((Args_##name *)args)->v); }               \
    void name(Fn fn, CB, T v) {                                                                                        \
        Args_##name *k = room(cb, play_##name, sizeof *k);                                                             \
        if (!k) { fn(cb, v); return; }                                                                                 \
        k->fn = fn, k->v = v;                                                                                          \
        done();                                                                                                        \
    }
STATE(rec_bool, PFN_vkCmdSetDepthClampEnableEXT, VkBool32)
STATE(rec_polygon_mode, PFN_vkCmdSetPolygonModeEXT, VkPolygonMode)

// One value for each color target from `first` on.
#define TARGETS(name, Fn, T)                                                                                           \
    typedef struct { Fn fn; uint32_t first, count; } Args_##name;                                                      \
    static void play_##name(void *args) {                                                                              \
        Args_##name *k = args;                                                                                         \
        k->fn(R.into, k->first, k->count, LIST);                                                                       \
    }                                                                                                                  \
    void name(Fn fn, CB, uint32_t first, uint32_t n, const T *v) {                                                     \
        Args_##name *k = room(cb, play_##name, WORDS(sizeof *k) + sizeof *v * n);                                      \
        if (!k) { fn(cb, first, n, v); return; }                                                                       \
        k->fn = fn, k->first = first;                                                                                  \
        KEEP_LIST(n, v);                                                                                               \
        done();                                                                                                        \
    }
TARGETS(rec_blend_enable, PFN_vkCmdSetColorBlendEnableEXT, VkBool32)
TARGETS(rec_blend_equation, PFN_vkCmdSetColorBlendEquationEXT, VkColorBlendEquationEXT)
TARGETS(rec_write_mask, PFN_vkCmdSetColorWriteMaskEXT, VkColorComponentFlags)
