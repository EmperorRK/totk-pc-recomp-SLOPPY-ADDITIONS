// The recorder thread (runtime/vk_rec.c) against a model driver that writes down every call with everything its pointers
// lead to. The same random stream of commands goes into a command buffer nobody records, where each wrapper makes the
// call at once, and into a part of the recorder: both must arrive the same. The caller's lists are overwritten after
// every call. A part must be begun, filled, ended and submitted by the recorder, calls the queue cannot carry included in
// order, and whoever takes the queue lock must find every submission handed over before it on the queue.
#define VK_REC_IMPL   // the model is the real vkCmd*
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "vk.h"
#include "platform/platform.h"

#define CHECK(c) ((c) ? (void)0 : (printf("rec_test.c:%d: %s\n", __LINE__, #c), exit(1)))

// ---- what lies around the recorder
unsigned rt_trace;
int vk_memx_mode;
void vk_memx_bad(const char *f, int l, size_t n) { (void)f, (void)l, (void)n; }
static int knob, block;
int rt_knob(const char *n, const char *d) {
#ifdef OLD
    if (strcmp(n, "VK_RECORDER")) return atoi(d);
#endif
    CHECK(!strcmp(n, "VK_RECORDER") && !strcmp(d, "1"));
    return knob;
}
int rt_ab(void) { return block; }
const char *cfg_get(const char *n) { (void)n; return NULL; }
uint64_t rt_now_ns(void) { return plat_now_ns(); }
static char said[4096];
void rt_log(const char *f, ...) {
    va_list v;
    va_start(v, f);
    vsnprintf(said, sizeof said, f, v);
    va_end(v);
}
void rt_fatal(const char *f, ...) { printf("fatal: %s\n", f); exit(2); }
static VkCtx ctx = {.gfx_queue = (VkQueue)77};
VkCtx *vk_ctx(void) { return &ctx; }
static _Thread_local int me;   // 1: the test's submitting thread, 2: the one with uploads, 0: the recorder
static int recorder_role;
void perf_core_thread(int role) { recorder_role = role; }
static PlatRMutex queue_mutex;
static _Thread_local int queue_depth;
void vk_queue_lock(void) {   // as gfx_present.c does
    if (!queue_depth) rec_queue_wait();
    plat_rmutex_lock(&queue_mutex);
    queue_depth++;
}
void vk_queue_unlock(void) { queue_depth--; plat_rmutex_unlock(&queue_mutex); }

// ---- the driver
typedef struct { const char *name; uint64_t hash; int by; } Call;
typedef struct { Call *call; int n, cap; int state; } Buffer;   // state 1: begun, 2: ended, 3: submitted
static Call at_once[1 << 17], recorded[2][1 << 17], uploads[1 << 12];
static Buffer buf[4] = {{at_once, 0, 1 << 17, 0}, {recorded[0], 0, 1 << 17, 0}, {recorded[1], 0, 1 << 17, 0}, {uploads, 0, 1 << 12, 0}};
#define CBUF(i) ((VkCommandBuffer)&buf[i])
static _Thread_local uint64_t hash;
static void mix(const void *p, size_t n) {
    const uint8_t *b = p;
    hash = (hash ^ n) * 0x100000001B3ull;
    while (n--) hash = (hash ^ *b++) * 0x100000001B3ull;
}
#define M(x) mix(&(x), sizeof(x))
#define ML(list, n) ((n) ? (hash += (list) != NULL, (list) ? mix(list, sizeof *(list) * (n)) : (void)0) : (void)0)
static void note(VkCommandBuffer cb, const char *name) {
    Buffer *b = (Buffer *)cb;
    CHECK(b >= buf && b < buf + 4 && b->n < b->cap && b->state == 1);
    b->call[b->n] = (Call){name, hash, me};
    __atomic_store_n(&b->n, b->n + 1, __ATOMIC_RELEASE);
    hash = 0;
}
VKAPI_ATTR VkResult VKAPI_CALL vkBeginCommandBuffer(VkCommandBuffer cb, const VkCommandBufferBeginInfo *bi) {
    Buffer *b = (Buffer *)cb;
    CHECK(b->state == 0 && bi->flags == VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT && !bi->pNext && !bi->pInheritanceInfo);
    b->state = 1, b->n = 0;
    note(cb, "begin");
    return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL vkEndCommandBuffer(VkCommandBuffer cb) { note(cb, "end"); ((Buffer *)cb)->state = 2; return VK_SUCCESS; }
void vk_crumb(VkCommandBuffer cb, int kind, uint64_t n) { M(kind), M(n), note(cb, "crumb"); }
void vk_pass_mark_cmd(VkCommandBuffer cb, uint32_t id, int end) { M(id), M(end), note(cb, "pass mark"); }

#define API(name) VKAPI_ATTR void VKAPI_CALL vkCmd##name
#define V0(name) API(name)(VkCommandBuffer cb) { note(cb, #name); }
#define V1(name, A) API(name)(VkCommandBuffer cb, A a) { M(a), note(cb, #name); }
#define V2(name, A, B) API(name)(VkCommandBuffer cb, A a, B b) { M(a), M(b), note(cb, #name); }
#define V3(name, A, B, C) API(name)(VkCommandBuffer cb, A a, B b, C c) { M(a), M(b), M(c), note(cb, #name); }
#define V4(name, A, B, C, D) API(name)(VkCommandBuffer cb, A a, B b, C c, D d) { M(a), M(b), M(c), M(d), note(cb, #name); }
#define V5(name, A, B, C, D, E) API(name)(VkCommandBuffer cb, A a, B b, C c, D d, E e) { M(a), M(b), M(c), M(d), M(e), note(cb, #name); }
#define L0(name, T) API(name)(VkCommandBuffer cb, uint32_t n, const T *l) { M(n), ML(l, n), note(cb, #name); }
#define L2(name, T, A, B) API(name)(VkCommandBuffer cb, A a, B b, uint32_t n, const T *l) { M(a), M(b), M(n), ML(l, n), note(cb, #name); }
#define L3(name, T, A, B, C) API(name)(VkCommandBuffer cb, A a, B b, C c, uint32_t n, const T *l) { M(a), M(b), M(c), M(n), ML(l, n), note(cb, #name); }
#define L4(name, T, A, B, C, D) API(name)(VkCommandBuffer cb, A a, B b, C c, D d, uint32_t n, const T *l) { M(a), M(b), M(c), M(d), M(n), ML(l, n), note(cb, #name); }
REC_VALUES(V0, V1, V2, V3, V4, V5)
REC_LISTS(L0, L2, L3, L4)
API(SetBlendConstants)(VkCommandBuffer cb, const float c[4]) { ML(c, 4), note(cb, "blend constants"); }
API(BlitImage)(VkCommandBuffer cb, VkImage s, VkImageLayout sl, VkImage d, VkImageLayout dl, uint32_t n, const VkImageBlit *r, VkFilter f) { M(s), M(sl), M(d), M(dl), M(n), ML(r, n), M(f), note(cb, "blit"); }
API(ClearColorImage)(VkCommandBuffer cb, VkImage i, VkImageLayout l, const VkClearColorValue *v, uint32_t n, const VkImageSubresourceRange *r) { M(i), M(l), M(*v), M(n), ML(r, n), note(cb, "clear color"); }
API(ClearDepthStencilImage)(VkCommandBuffer cb, VkImage i, VkImageLayout l, const VkClearDepthStencilValue *v, uint32_t n, const VkImageSubresourceRange *r) { M(i), M(l), M(*v), M(n), ML(r, n), note(cb, "clear depth"); }
API(PushConstants)(VkCommandBuffer cb, VkPipelineLayout l, VkShaderStageFlags st, uint32_t o, uint32_t n, const void *v) { M(l), M(st), M(o), M(n), mix(v, n), note(cb, "constants"); }
API(ClearAttachments)(VkCommandBuffer cb, uint32_t na, const VkClearAttachment *a, uint32_t nr, const VkClearRect *r) { M(na), ML(a, na), M(nr), ML(r, nr), note(cb, "clear"); }
API(BindDescriptorSets)(VkCommandBuffer cb, VkPipelineBindPoint bp, VkPipelineLayout l, uint32_t f, uint32_t n, const VkDescriptorSet *s, uint32_t nd, const uint32_t *d) { M(bp), M(l), M(f), M(n), ML(s, n), M(nd); if (nd) ML(d, nd); note(cb, "sets"); }
API(BindVertexBuffers2)(VkCommandBuffer cb, uint32_t f, uint32_t n, const VkBuffer *b, const VkDeviceSize *o, const VkDeviceSize *s, const VkDeviceSize *st) { M(f), M(n), ML(b, n), ML(o, n), hash *= 3, ML(s, n), hash *= 3, ML(st, n), note(cb, "vertex buffers"); }
API(PipelineBarrier2)(VkCommandBuffer cb, const VkDependencyInfo *d) {
    int chain = d->pNext != NULL;
    for (uint32_t i = 0; i < d->memoryBarrierCount; i++) chain |= d->pMemoryBarriers[i].pNext != NULL;
    for (uint32_t i = 0; i < d->bufferMemoryBarrierCount; i++) chain |= d->pBufferMemoryBarriers[i].pNext != NULL;
    for (uint32_t i = 0; i < d->imageMemoryBarrierCount; i++) chain |= d->pImageMemoryBarriers[i].pNext != NULL;
    M(d->sType), M(d->pNext), M(d->dependencyFlags), M(d->memoryBarrierCount), M(d->bufferMemoryBarrierCount), M(d->imageMemoryBarrierCount);
    ML(d->pMemoryBarriers, d->memoryBarrierCount), hash *= 3, ML(d->pBufferMemoryBarriers, d->bufferMemoryBarrierCount);
    hash *= 3, ML(d->pImageMemoryBarriers, d->imageMemoryBarrierCount), note(cb, chain ? "barrier, chained" : "barrier");
}
API(BeginRendering)(VkCommandBuffer cb, const VkRenderingInfo *r) {
    const VkRenderingAttachmentInfo *c = r->pColorAttachments, *d = r->pDepthAttachment, *s = r->pStencilAttachment;
    int chain = r->pNext || (d && d->pNext) || (s && s->pNext);
    for (uint32_t i = 0; i < r->colorAttachmentCount; i++) chain |= c[i].pNext != NULL;
    M(r->sType), M(r->pNext), M(r->flags), M(r->renderArea), M(r->layerCount), M(r->viewMask), M(r->colorAttachmentCount);
    ML(c, r->colorAttachmentCount), hash *= 3, ML(d, 1), hash *= 3, ML(s, 1), note(cb, chain ? "rendering, chained" : "rendering");
}
static VKAPI_ATTR void VKAPI_CALL push_tpl(VkCommandBuffer cb, VkDescriptorUpdateTemplate t, VkPipelineLayout l, uint32_t set, const void *v) { M(t), M(l), M(set), mix(v, *(const uint32_t *)v), note(cb, "push tpl"); }
static VKAPI_ATTR void VKAPI_CALL set_tpl(VkDevice cb, VkDescriptorSet s, VkDescriptorUpdateTemplate t, const void *v) { M(s), M(t), mix(v, *(const uint32_t *)v), note((VkCommandBuffer)cb, "set tpl"); }
static VKAPI_ATTR void VKAPI_CALL push(VkCommandBuffer cb, VkPipelineBindPoint bp, VkPipelineLayout l, uint32_t set, uint32_t n, const VkWriteDescriptorSet *w) {
    int chain = 0;
    M(bp), M(l), M(set), M(n);
    for (uint32_t i = 0; i < n; i++) {
        chain |= w[i].pNext != NULL;
        M(w[i].sType), M(w[i].dstSet), M(w[i].dstBinding), M(w[i].dstArrayElement), M(w[i].descriptorCount), M(w[i].descriptorType);
        ML(w[i].pImageInfo, w[i].descriptorCount), hash *= 3, ML(w[i].pBufferInfo, w[i].descriptorCount), hash *= 3;
        ML(w[i].pTexelBufferView, w[i].descriptorCount);
    }
    note(cb, chain ? "push, chained" : "push");
}
static VKAPI_ATTR void VKAPI_CALL vertex_input(VkCommandBuffer cb, uint32_t nb, const VkVertexInputBindingDescription2EXT *b, uint32_t na, const VkVertexInputAttributeDescription2EXT *a) { M(nb), M(na), ML(b, nb), ML(a, na), note(cb, "vertex input"); }
static VKAPI_ATTR void VKAPI_CALL set_bool(VkCommandBuffer cb, VkBool32 v) { M(v), note(cb, "bool"); }
static VKAPI_ATTR void VKAPI_CALL set_bool2(VkCommandBuffer cb, VkBool32 v) { M(v), note(cb, "the other bool"); }
static VKAPI_ATTR void VKAPI_CALL set_mode(VkCommandBuffer cb, VkPolygonMode v) { M(v), note(cb, "polygon mode"); }
static VKAPI_ATTR void VKAPI_CALL set_enable(VkCommandBuffer cb, uint32_t f, uint32_t n, const VkBool32 *v) { M(f), M(n), ML(v, n), note(cb, "blend enable"); }
static VKAPI_ATTR void VKAPI_CALL set_equation(VkCommandBuffer cb, uint32_t f, uint32_t n, const VkColorBlendEquationEXT *v) { M(f), M(n), ML(v, n), note(cb, "blend equation"); }
static VKAPI_ATTR void VKAPI_CALL set_mask(VkCommandBuffer cb, uint32_t f, uint32_t n, const VkColorComponentFlags *v) { M(f), M(n), ML(v, n), note(cb, "write mask"); }
static VKAPI_ATTR void VKAPI_CALL xfb_bind(VkCommandBuffer cb, uint32_t f, uint32_t n, const VkBuffer *b, const VkDeviceSize *o, const VkDeviceSize *s) { CHECK(n == 1); M(f), ML(b, n), ML(o, n), ML(s, n), note(cb, "xfb bind"); }
static VKAPI_ATTR void VKAPI_CALL xfb_begin(VkCommandBuffer cb, uint32_t f, uint32_t n, const VkBuffer *b, const VkDeviceSize *o) { CHECK(!n && !b && !o); M(f), note(cb, "xfb begin"); }
static VKAPI_ATTR void VKAPI_CALL xfb_end(VkCommandBuffer cb, uint32_t f, uint32_t n, const VkBuffer *b, const VkDeviceSize *o) { CHECK(!n && !b && !o); M(f), note(cb, "xfb end"); }

// ---- the queue: what arrived, and who brought it
typedef struct { uint64_t value[2], frame; uint32_t ncb, nsig; VkCommandBuffer cb[2]; int by; } Submitted;
static Submitted last;
static uint64_t arrived;   // submissions of parts
static uint64_t fail_at;   // that one fails, and the next with another error
static uint64_t slow_ns;
VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit2(VkQueue q, uint32_t n, const VkSubmitInfo2 *si, VkFence f) {
    CHECK(q == ctx.gfx_queue && n == 1 && !f && queue_depth == 1);
    CHECK(si->sType == VK_STRUCTURE_TYPE_SUBMIT_INFO_2 && !si->waitSemaphoreInfoCount);
    if (slow_ns) plat_sleep_ns(slow_ns);
    last = (Submitted){.ncb = si->commandBufferInfoCount, .nsig = si->signalSemaphoreInfoCount, .by = me};
    const VkLatencySubmissionPresentIdNV *id = si->pNext;
    if (id) CHECK(id->sType == VK_STRUCTURE_TYPE_LATENCY_SUBMISSION_PRESENT_ID_NV && !id->pNext);
    if (id) last.frame = id->presentID;
    for (uint32_t i = 0; i < last.ncb; i++) {
        last.cb[i] = si->pCommandBufferInfos[i].commandBuffer;
        CHECK(si->pCommandBufferInfos[i].sType == VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO && ((Buffer *)last.cb[i])->state == 2);
        ((Buffer *)last.cb[i])->state = 3;
    }
    for (uint32_t i = 0; i < last.nsig; i++) last.value[i] = si->pSignalSemaphoreInfos[i].value;
    __atomic_store_n(&arrived, arrived + 1, __ATOMIC_RELEASE);
    return fail_at && arrived == fail_at ? VK_ERROR_DEVICE_LOST : fail_at && arrived == fail_at + 1 ? VK_ERROR_OUT_OF_HOST_MEMORY : VK_SUCCESS;
}

// ---- the stream
static uint64_t rng;
static uint64_t rnd(void) { rng ^= rng << 13, rng ^= rng >> 7; return rng ^= rng << 17; }
static uint64_t scratch[4][1 << 16];   // the caller's lists; other content after every call
static void *list(int i, size_t bytes) {
    CHECK(bytes <= sizeof scratch[i]);
    for (size_t k = 0; k < (bytes + 7) / 8; k++) scratch[i][k] = rnd();
    return scratch[i];
}
static void spoil(void) { for (int i = 0; i < 4; i++) for (int k = 0; k < 400; k++) scratch[i][k] ^= 0x5555555555555555ull; }
#define CHAIN ((const void *)0x1230)   // an extension structure the recorder must not look into
#define ANY(T) (*(T *)&(uint64_t){rnd()})
static uint32_t some(void) { uint64_t r = rnd() % 16; return r == 0 ? 0 : r < 12 ? 1 + rnd() % 3 : 1 + rnd() % 20; }

static int kinds;
static void one(VkCommandBuffer cb, int kind) {
    int k = 0;
#undef V0
#undef V1
#undef V2
#undef V3
#undef V4
#undef V5
#undef L0
#undef L2
#undef L3
#undef L4
#define V0(name) if (k++ == kind) rc_vkCmd##name(cb);
#define V1(name, A) if (k++ == kind) rc_vkCmd##name(cb, ANY(A));
#define V2(name, A, B) if (k++ == kind) { A a = ANY(A); rc_vkCmd##name(cb, a, ANY(B)); }
#define V3(name, A, B, C) if (k++ == kind) { A a = ANY(A); B b = ANY(B); rc_vkCmd##name(cb, a, b, ANY(C)); }
#define V4(name, A, B, C, D) if (k++ == kind) { A a = ANY(A); B b = ANY(B); C c = ANY(C); rc_vkCmd##name(cb, a, b, c, ANY(D)); }
#define V5(name, A, B, C, D, E) if (k++ == kind) { A a = ANY(A); B b = ANY(B); C c = ANY(C); D d = ANY(D); rc_vkCmd##name(cb, a, b, c, d, ANY(E)); }
#define L0(name, T) if (k++ == kind) { uint32_t n = some(); rc_vkCmd##name(cb, n, list(0, n * sizeof(T))); }
#define L2(name, T, A, B) if (k++ == kind) { uint32_t n = some(); A a = ANY(A); B b = ANY(B); rc_vkCmd##name(cb, a, b, n, list(0, n * sizeof(T))); }
#define L3(name, T, A, B, C) if (k++ == kind) { uint32_t n = some(); A a = ANY(A); B b = ANY(B); C c = ANY(C); rc_vkCmd##name(cb, a, b, c, n, list(0, n * sizeof(T))); }
#define L4(name, T, A, B, C, D) if (k++ == kind) { uint32_t n = some(); A a = ANY(A); B b = ANY(B); C c = ANY(C); D d = ANY(D); rc_vkCmd##name(cb, a, b, c, d, n, list(0, n * sizeof(T))); }
    REC_VALUES(V0, V1, V2, V3, V4, V5)
    REC_LISTS(L0, L2, L3, L4)
    uint32_t n = some(), m = some(), o = some();
    VkPipelineLayout pl = ANY(VkPipelineLayout);
    VkImage im = ANY(VkImage);
    uint32_t u = (uint32_t)rnd(), v = (uint32_t)rnd();
    int chain = rnd() % 8 == 0;
    if (k++ == kind) rc_vkCmdSetBlendConstants(cb, list(0, 16));
    if (k++ == kind) rc_vkCmdBlitImage(cb, im, u, ANY(VkImage), v, n, list(0, n * sizeof(VkImageBlit)), ANY(VkFilter));
    if (k++ == kind) rc_vkCmdClearColorImage(cb, im, u, list(1, 16), n, list(0, n * sizeof(VkImageSubresourceRange)));
    if (k++ == kind) rc_vkCmdClearDepthStencilImage(cb, im, u, list(1, 8), n, list(0, n * sizeof(VkImageSubresourceRange)));
    if (k++ == kind) rc_vkCmdPushConstants(cb, pl, u, v, n * 4, list(0, n * 4));
    if (k++ == kind) { const void *a = list(0, n * sizeof(VkClearAttachment)); rc_vkCmdClearAttachments(cb, n, a, m, list(1, m * sizeof(VkClearRect))); }
    if (k++ == kind) { const void *a = list(0, n * 8); rc_vkCmdBindDescriptorSets(cb, u, pl, v, n, a, m, m ? list(1, m * 4) : NULL); }
    if (k++ == kind) {
        const void *a = list(0, n * 8), *b = list(1, n * 8), *c = rnd() % 2 ? list(2, n * 8) : NULL;
        rc_vkCmdBindVertexBuffers2(cb, u, n, a, b, c, rnd() % 2 ? list(3, n * 8) : NULL);
    }
    if (k++ == kind) {
        VkMemoryBarrier2 *a = list(0, n * sizeof *a);
        VkBufferMemoryBarrier2 *b = list(1, m * sizeof *b);
        VkImageMemoryBarrier2 *c = list(2, o * sizeof *c);
        for (uint32_t i = 0; i < n; i++) a[i].pNext = NULL;
        for (uint32_t i = 0; i < m; i++) b[i].pNext = NULL;
        for (uint32_t i = 0; i < o; i++) c[i].pNext = NULL;
        static VkDependencyInfo d;
        d = (VkDependencyInfo){VK_STRUCTURE_TYPE_DEPENDENCY_INFO, NULL, u, n, n ? a : NULL, m, b, o, o ? c : NULL};
        if (chain) switch (rnd() % 4) {
            case 0: d.pNext = CHAIN; break;
            case 1: if (n) a[rnd() % n].pNext = CHAIN; break;
            case 2: if (m) b[rnd() % m].pNext = CHAIN; break;
            default: if (o) c[rnd() % o].pNext = CHAIN;
        }
        rc_vkCmdPipelineBarrier2(cb, &d);
        memset(&d, 0x55, sizeof d);
    }
    if (k++ == kind) {
        VkRenderingAttachmentInfo *a = list(0, n * sizeof *a), *d = list(1, sizeof *d), *s = list(2, sizeof *s);
        for (uint32_t i = 0; i < n; i++) a[i].pNext = NULL;
        d->pNext = s->pNext = NULL;
        static VkRenderingInfo r;
        r = (VkRenderingInfo){VK_STRUCTURE_TYPE_RENDERING_INFO, NULL, u, *(VkRect2D *)list(3, sizeof(VkRect2D)), v, m, n, n ? a : NULL, rnd() % 2 ? d : NULL, rnd() % 2 ? s : NULL};
        if (chain) switch (rnd() % 4) {
            case 0: r.pNext = CHAIN; break;
            case 1: if (n) a[rnd() % n].pNext = CHAIN; break;
            case 2: d->pNext = CHAIN; break;
            default: s->pNext = CHAIN;
        }
        rc_vkCmdBeginRendering(cb, &r);
        memset(&r, 0x55, sizeof r);
    }
    // A template's data starts with its size, for the model; now and then it is too long for the queue.
    uint32_t bytes = rnd() % 64 ? 8 + 8 * (n + m) : (1u << 19), *data = kind == k || kind == k + 1 ? list(0, bytes) : NULL;
    if (data) data[0] = bytes;
    if (k++ == kind) rec_push_tpl(push_tpl, cb, ANY(VkDescriptorUpdateTemplate), pl, u, data, bytes);
#ifdef OLD
    if (k++ == kind) rec_set_tpl(set_tpl, cb, (VkDevice)cb, ANY(VkDescriptorSet), (VkDescriptorUpdateTemplate)pl, data, bytes, NULL);
#else
    if (k++ == kind) rec_set_tpl(set_tpl, cb, (VkDevice)cb, ANY(VkDescriptorSet), (VkDescriptorUpdateTemplate)pl, data, bytes);
#endif
    if (k++ == kind) {
        VkWriteDescriptorSet *w = list(0, n * sizeof *w);
        uint8_t *b = list(1, n * 3 * 4 * 24);
        for (uint32_t i = 0; i < n; i++) {
            uint32_t c = rnd() % 5, which = rnd() % 8;
            w[i].pNext = NULL, w[i].descriptorCount = c;
            w[i].pImageInfo = which & 1 ? (void *)(b + i * 288) : NULL, w[i].pBufferInfo = which & 2 ? (void *)(b + i * 288 + 96) : NULL;
            w[i].pTexelBufferView = which & 4 ? (void *)(b + i * 288 + 192) : NULL;
        }
        if (chain && n) w[rnd() % n].pNext = CHAIN;
        rec_push(push, cb, u, pl, v, n, w);
    }
    if (k++ == kind) { const void *a = list(0, n * sizeof(VkVertexInputBindingDescription2EXT)); rec_vertex_input(vertex_input, cb, n, a, m, list(1, m * sizeof(VkVertexInputAttributeDescription2EXT))); }
    if (k++ == kind) rec_bool(chain ? set_bool2 : set_bool, cb, u);
    if (k++ == kind) rec_polygon_mode(set_mode, cb, u);
    if (k++ == kind) rec_blend_enable(set_enable, cb, u, n, list(0, n * 4));
    if (k++ == kind) rec_blend_equation(set_equation, cb, u, n, list(0, n * sizeof(VkColorBlendEquationEXT)));
    if (k++ == kind) rec_write_mask(set_mask, cb, u, n, list(0, n * 4));
    if (k++ == kind) rec_xfb_begin(xfb_bind, xfb_begin, cb, (VkBuffer)im, u, v);
    if (k++ == kind) rec_xfb_end(xfb_end, cb);
    if (k++ == kind) rec_pass_mark(cb, u, (int)v);
    kinds = k;
}
static void stream(VkCommandBuffer cb, uint64_t seed, int n) {
    rng = seed;
    for (int i = 0; i < n; i++) one(cb, (int)(rnd() % (unsigned)kinds)), spoil();
}

// ---- another user of the queue and of the wrappers, all the while
static uint64_t handed;    // parts the submitting thread gave to rec_submit
static int stop;
static void upload(void *arg) {
    (void)arg;
    me = 2;
    while (!__atomic_load_n(&stop, __ATOMIC_ACQUIRE)) {
        uint64_t want = __atomic_load_n(&handed, __ATOMIC_ACQUIRE);
        vk_queue_lock();
        CHECK(__atomic_load_n(&arrived, __ATOMIC_ACQUIRE) >= want);
        vk_queue_lock(), vk_queue_unlock();
        vk_queue_unlock();
        buf[3].state = 1, buf[3].n = 0;
        rc_vkCmdDispatch(CBUF(3), 1, 2, 3);
        CHECK(buf[3].n == 1 && buf[3].call[0].by == 2);
        plat_sleep_ns(20000);
    }
}

static uint64_t value;
static VkResult hand_over(VkCommandBuffer a, VkCommandBuffer b, uint64_t frame) {
    value++;
    static VkCommandBufferSubmitInfo cb[2];   // static, so that overwriting them below is not optimized away
    static VkSemaphoreSubmitInfo sig[2];
    static VkLatencySubmissionPresentIdNV id;
    static VkSubmitInfo2 si;
    VkCommandBufferSubmitInfo cb_[2] = {{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, NULL, a, 0}, {VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, NULL, b, 0}};
    VkSemaphoreSubmitInfo sig_[2] = {{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .value = value}, {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .value = value * 7}};
    memcpy(cb, cb_, sizeof cb), memcpy(sig, sig_, sizeof sig);
    id = (VkLatencySubmissionPresentIdNV){VK_STRUCTURE_TYPE_LATENCY_SUBMISSION_PRESENT_ID_NV, NULL, frame};
    si = (VkSubmitInfo2){.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2, .pNext = frame ? &id : NULL, .commandBufferInfoCount = !!a + !!b,
                        .pCommandBufferInfos = a ? cb : cb + 1, .signalSemaphoreInfoCount = 1 + value % 2, .pSignalSemaphoreInfos = sig};
    VkResult r = rec_submit(&si);
    __atomic_store_n(&handed, handed + 1, __ATOMIC_RELEASE);
    memset(cb, 0x55, sizeof cb), memset(sig, 0x55, sizeof sig), memset(&si, 0x55, sizeof si), memset(&id, 0x55, sizeof id);
    return r;
}

// A part (buffer 1), and a prologue (buffer 2) begun after it and submitted before it, as vk_sync.c does.
static void part(uint64_t seed, int n, int on, int with_prologue) {
    int by = on ? 0 : 1;
    rng = seed;
    uint64_t frame = seed % 3 ? seed : 0;
    buf[0].state = 1, buf[0].n = 0;
    stream(CBUF(0), seed, n);
    buf[1].state = buf[2].state = 0;
    rec_begin(CBUF(1), value + 1, 5, seed);
    CHECK(rec_owns(CBUF(1)) == on && !rec_owns(CBUF(0)));
    stream(CBUF(1), seed, n);
    if (seed % 4 == 0) {
        rec_drain();
        CHECK(buf[1].n == n + 2 + (buf[0].n - n));
    }
    int ended = rec_end_cb(CBUF(1), 6, seed + 1);
    CHECK(ended == on && !rec_owns(CBUF(1)));
    if (!ended) vkEndCommandBuffer(CBUF(1));
    if (with_prologue) {
        rec_begin(CBUF(2), value + 1, 0, 0);
        rc_vkCmdDraw(CBUF(2), 1, 2, 3, 4);
        if (!rec_end_cb(CBUF(2), 0, 0)) vkEndCommandBuffer(CBUF(2));
    }
    CHECK(hand_over(with_prologue ? CBUF(2) : NULL, CBUF(1), frame) == VK_SUCCESS);
    rec_queue_wait();
    CHECK(arrived == handed && last.by == by && last.frame == frame && last.ncb == 1u + with_prologue && last.nsig == 1 + value % 2);
    CHECK(last.value[0] == value && (last.nsig == 1 || last.value[1] == value * 7) && last.cb[with_prologue] == CBUF(1));
    // begin, breadcrumb, the stream, breadcrumb, end
    CHECK(buf[1].n == buf[0].n + 4);
    const Call *c = buf[1].call, *want = buf[0].call;
    CHECK(!strcmp(c[0].name, "begin") && !strcmp(c[1].name, "crumb") && !strcmp(c[buf[1].n - 2].name, "crumb") && !strcmp(c[buf[1].n - 1].name, "end"));
    CHECK(c[1].hash != c[buf[1].n - 2].hash && c[0].by == by && c[1].by == by && c[buf[1].n - 2].by == by && c[buf[1].n - 1].by == by);
    for (int i = 0; i < buf[0].n; i++) {
        if (c[i + 2].name != want[i].name || c[i + 2].hash != want[i].hash) printf("call %d: %s, not %s\n", i, c[i + 2].name, want[i].name), exit(1);
        CHECK(want[i].by == 1);
        if (!strcmp(want[i].name, "xfb bind")) CHECK(!strcmp(want[i + 1].name, "xfb begin"));   // the wrapper's own order
        if (!strstr(want[i].name, "tpl")) CHECK(c[i + 2].by == (strstr(want[i].name, "chained") ? 1 : by));
    }
    if (with_prologue) CHECK(last.cb[0] == CBUF(2) && buf[2].n == 3 && buf[2].call[1].by == by);
}

int main(int argc, char **argv) {
    knob = argc > 1 ? atoi(argv[1]) : 1;   // 0: no recorder, 1: always, 2: in the B blocks
    me = 1;
    rec_drain(), rec_queue_wait();   // before the first part
    one(CBUF(3), -1);
    PlatThread *t = plat_thread_new(upload, NULL, "upload");
    uint64_t seen = 0;
    for (uint64_t s = 1; s <= 400; s++) {
        block = (int)(s / 3 % 2);
        slow_ns = s % 16 == 0 ? 300000 : 0;
        part(s * 0x9E3779B97F4A7C15ull | 1, s % 50 == 0 ? 20000 : (int)(s * 7 % 500), knob == 2 ? block : knob, s % 5 == 0);
        for (int i = 0; i < buf[0].n; i++) seen = seen * 31 + buf[0].call[i].hash;
    }
    CHECK(knob ? recorder_role == PCORE_RECORDER : !recorder_role);
    // A part the caller records begins once the recorder is done with the one before.
    if (knob == 2) {
        block = 1, slow_ns = 3000000;
        buf[1].state = buf[2].state = 0;
        rec_begin(CBUF(1), 0, 0, 0);
        CHECK(rec_end_cb(CBUF(1), 0, 0));
        hand_over(NULL, CBUF(1), 0);
        block = 0;
        rec_begin(CBUF(2), 0, 0, 0);
        CHECK(arrived == handed && buf[1].state == 3 && !rec_owns(CBUF(2)) && buf[2].call[0].by == 1);
        CHECK(!rec_end_cb(CBUF(2), 0, 0));
        vkEndCommandBuffer(CBUF(2));
        hand_over(NULL, CBUF(2), 0);
    }
    slow_ns = 0;
    // A submission from the recorder that fails is reported by a later one, the first failure for good. A direct one
    // answers for itself.
    block = 1;
    fail_at = arrived + 1;
    for (int i = 0; i < 4; i++) {
        buf[1].state = 0;
        rec_begin(CBUF(1), 0, 0, 0);
        if (!rec_end_cb(CBUF(1), 0, 0)) vkEndCommandBuffer(CBUF(1));
        VkResult r = hand_over(NULL, CBUF(1), 0);
        rec_queue_wait();
        CHECK(knob ? i == 0 || r == VK_ERROR_DEVICE_LOST : r == (i == 0 ? VK_ERROR_DEVICE_LOST : i == 1 ? VK_ERROR_OUT_OF_HOST_MEMORY : VK_SUCCESS));
    }
    __atomic_store_n(&stop, 1, __ATOMIC_RELEASE);
    plat_thread_join(t);
    rt_trace = 0, said[0] = 0;
    rec_stats_log();
    CHECK(!said[0]);
    rt_trace = RT_TRACE_PERF;
    rec_stats_log();
    CHECK(strstr(said, knob == 1 ? "484 of 484 parts" : knob ? " of 486 parts" : "0 of 484 parts"));
    said[0] = 0;
    rec_stats_log();
    CHECK(!said[0]);
    printf("%d kinds of commands through the recorder: ok (%llx)\n", kinds, (unsigned long long)seen);
    return 0;
}
