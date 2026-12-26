// The replay of submissions (runtime/vk_exec.c, vk_chunks.c, vk_passes.c, vk_target.c, vk_standin.c, vk_drawn.c) over a
// model of what lies around it. A random game records submissions; every command buffer that comes out is played by a
// model GPU, which keeps what each slice of each image holds. The same ops are played by a simple reading of what the
// game asked for, and both have to agree: on the order of the ops, the state each draw sees, its targets, and what every
// image holds at the end of each submission. The GPU also checks what makes a frame right on real ones: a barrier between
// writes and what comes after them, the layout every image is in, no use of an image or view that is gone.
// Arguments: recording threads (0: one stream, 1: chunks on the calling thread), submissions; then "old" for a replay
// that starts chunks only outside of called recordings, "trace" for a hash of all commands of each submission.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "nvn_api.h"
#include "nvn_tex.h"
#include "platform/platform.h"
#include "tex.h"
#include "vk.h"
#include "vk_dlaa.h"
#include "vk_exec.h"
#include "vk_hwrt.h"
#include "vk_msaa.h"
#include "vk_pass.h"
#include "vk_scene.h"

static int workers, old, trace;
static uint32_t sub;      // the submission, from 1
static void fail(int line, const char *what) {
    printf("exec_test.c:%d: %s (submission %u)\n", line, what, sub);
    fflush(stdout);
    _Exit(1);
}
#define CHECK(c) ((c) ? (void)0 : fail(__LINE__, #c))
#define GET(x) __atomic_load_n(&(x), __ATOMIC_SEQ_CST)
#define SET(x, v) __atomic_store_n(&(x), v, __ATOMIC_SEQ_CST)
#define ADD(x, v) __atomic_add_fetch(&(x), v, __ATOMIC_SEQ_CST)

static uint64_t rng = 88172645463325252ull;
static uint32_t rnd(uint32_t n) { rng ^= rng << 13, rng ^= rng >> 7, rng ^= rng << 17; return (uint32_t)(rng >> 24) % n; }
static uint64_t mix(uint64_t h, uint64_t v) { h = (h ^ v) * 0x9E3779B97F4A7C15ull; return h ^ h >> 29; }
static uint64_t mix_bytes(uint64_t h, const void *p, size_t n) {
    for (const uint8_t *b = p; n--; b++) h = (h ^ *b) * 0x100000001b3ull;
    return h ^ h >> 31;
}

// ---- the program around it
unsigned rt_trace = RT_TRACE_PERF | RT_TRACE_GFX;
GfxStats gfx_counters;
VkCaps vk_caps;
int vk_dump_armed, vk_dlaa_fg_on, nvn_rec_checking = 1, shown_lines;
static VkCtx context = {.feedback = VK_FEEDBACK_LAYOUT};
VkCtx *vk_ctx(void) { return &context; }
void rt_log(const char *f, ...) {
    char b[2048];
    va_list a;
    va_start(a, f);
    vsnprintf(b, sizeof b, f, a);
    va_end(a);
    if (strstr(b, "state after the last chunk") || strstr(b, "planned record") || strstr(b, "unrun")) printf("%s\n", b), fail(__LINE__, "the replay noticed a fault of its own");
    if (getenv("EXEC_LOG")) printf("%s\n", b);
}
void rt_fatal(const char *f, ...) {
    va_list a;
    va_start(a, f);
    vprintf(f, a), printf("\n");
    va_end(a);
    fail(__LINE__, "rt_fatal");
    abort();
}
static uint64_t now_ns = 1;
uint64_t kern_now_ns(void) { return ADD(now_ns, 400); }
enum { PART_DRAWS = 5, PART_US = 6 };
int cfg_int(const char *n) {
    if (!strcmp(n, "TOTK_SPLIT_DRAWS")) return PART_DRAWS;
    if (!strcmp(n, "TOTK_SPLIT_US")) return trace ? 0 : PART_US;
    if (!strcmp(n, "TOTK_REPLAY_WORKERS")) return workers;
    if (!strcmp(n, "TOTK_REPLAY_CHUNKS")) return workers == 1 ? 7 : 0;
    if (!strcmp(n, "TOTK_REPLAY_CHUNK_DRAWS")) return 6;
    if (!strcmp(n, "TOTK_REPLAY_SKEW_US")) return workers == 4 ? 60 : 0;
    CHECK(!"a number it should not ask for");
    return 0;
}
static int icon_wait;
int cfg_bool(const char *n) {
    if (!strcmp(n, "TOTK_PIPE_ICON_WAIT")) return icon_wait;
    return !strcmp(n, "TOTK_REPLAY_STATE_CHECK") || !strcmp(n, "TOTK_BARRIER_MERGE");
}
const char *cfg_get(const char *n) { (void)n; return NULL; }
int rt_ab(void) { return 0; }
int rt_knob(const char *n, const char *d) { return strcmp(n, "SPLIT_ALT") ? atoi(d) : 0; }
void nvn_inject_replay(void) {}
uint64_t nvn_submit_count(void) { return sub; }
static p_set_rt last_rt;
void nvn_pins_sweep(uint64_t now, const tex_t *const *keep, int n) {
    CHECK(now == sub && n == 9 && !memcmp(keep, last_rt.color, sizeof last_rt.color) && keep[8] == last_rt.depth);
}
static uint32_t entered;
void nvn_rec_check(uint64_t h) { CHECK(((const op_hdr *)(uintptr_t)h)->op == OP_BEGIN); ADD(entered, 1); }
const char *nvn_op_name(uint32_t op) { (void)op; return "?"; }
void vk_exec_draw_begin(void) {}
void vk_exec_ub_perf(void) {}
void coop_view_pass(VkExec *ex) { CHECK(!ex->in_pass); }

int vk_astc_bc(void) { return 0; }
int vk_astc_native(VkFormat f) { (void)f; return 0; }

// ---- textures
enum { LEVELS = 3, SLICES = 6, TEXTURES = 24 };
typedef struct { int format, target, w, h, d, levels, samples, scale; } Kind;
enum { BLOCK = 0x2c, RGBA16F = 0x29, SRGB = 0x38 };   // BLOCK: four 16-bit integers, as large as a block
static const Kind kinds[TEXTURES] = {
    {0x25, NVN_TEXTURE_TARGET_2D, 64, 64, 1, 1, 1, 1},          // 0, 1: the scene and what follows it (the effects)
    {0x25, NVN_TEXTURE_TARGET_2D, 64, 64, 1, 1, 1, 1},
    {0x25, NVN_TEXTURE_TARGET_2D, 64, 64, 1, 3, 1, 1},
    {0x25, NVN_TEXTURE_TARGET_2D_ARRAY, 64, 32, 6, 2, 1, 1},
    {0x25, NVN_TEXTURE_TARGET_3D, 32, 32, 6, 2, 1, 1},          // slices drawn as layers
    {0x25, NVN_TEXTURE_TARGET_2D, 64, 64, 1, 1, 1, 1},          // 5: the grade's stand-in at times
    {0x42, NVN_TEXTURE_TARGET_2D, 128, 128, 1, 3, 1, 1},        // compressed, drawn through stand-ins
    {0x42, NVN_TEXTURE_TARGET_2D_ARRAY, 64, 64, 4, 2, 1, 1},
    {0x49, NVN_TEXTURE_TARGET_3D, 64, 32, 6, 2, 1, 1},
    {0x42, NVN_TEXTURE_TARGET_2D_ARRAY, 128, 64, 3, 2, 1, 1},   // 9: compressed, with views of its blocks
    {0x33, NVN_TEXTURE_TARGET_2D, 64, 64, 1, 1, 1, 1},          // 10..13: depth, the last two larger than the game's
    {0x32, NVN_TEXTURE_TARGET_2D, 64, 64, 1, 1, 1, 1},
    {0x35, NVN_TEXTURE_TARGET_2D_ARRAY, 64, 64, 4, 1, 1, 2},
    {0x34, NVN_TEXTURE_TARGET_2D, 64, 64, 1, 1, 1, 2},
    {0x25, NVN_TEXTURE_TARGET_2D, 64, 64, 1, 1, 1, 1},          // 14: the image may be a new one
    {0x25, NVN_TEXTURE_TARGET_2D, 64, 64, 1, 1, 1, 1},
    {0x34, NVN_TEXTURE_TARGET_2D, 64, 64, 1, 1, 1, 1},
    {0x25, NVN_TEXTURE_TARGET_2D, 64, 64, 1, 1, 1, 1},          // 17: none that can be drawn into
    {0x25, NVN_TEXTURE_TARGET_2D, 64, 64, 1, 1, 1, 1},          // 18: no memory
    {0x25, NVN_TEXTURE_TARGET_2D, 32, 48, 1, 1, 1, 1},
    {0x25, NVN_TEXTURE_TARGET_2D, 64, 64, 1, 1, 1, 2}, {0x25, NVN_TEXTURE_TARGET_2D, 64, 64, 1, 1, 1, 1},
    {0x34, NVN_TEXTURE_TARGET_2D, 48, 64, 1, 1, 1, 1}, {0x25, NVN_TEXTURE_TARGET_2D, 48, 64, 1, 1, 1, 1},
};
typedef struct {
    int of, alive, layout, depth, blocks;   // of: its texture, or -1
    uint32_t w, h, slices, levels, samples;
    VkFormat format;
    uint64_t holds[LEVELS][SLICES];
} Image;
static tex_t tex[TEXTURES];
static VkTexImage rec[TEXTURES];
static uint32_t made_at[TEXTURES];          // the op of a chunk that made the image in this submission, if one did
static Image images[1 << 16];
static uint32_t nimages = 1;
static PlatMutex lock = PLAT_MUTEX_INIT;    // the tables of the model
#define IMAGE(h) (&images[(uintptr_t)(h)])

static uint32_t at_level(uint32_t v, uint32_t l) { return v >> l ? v >> l : 1; }
static uint32_t new_image(int of, uint32_t w, uint32_t h, uint32_t slices, uint32_t levels) {
    uint32_t i = ADD(nimages, 1) - 1;
    CHECK(i < 1 << 16);
    images[i] = (Image){.of = of, .alive = 1, .layout = VK_IMAGE_LAYOUT_UNDEFINED, .w = w, .h = h, .slices = slices, .levels = levels, .samples = 1};
    for (int l = 0; l < LEVELS; l++)
        for (int s = 0; s < SLICES; s++) images[i].holds[l][s] = 0xbad;
    return i;
}
static uint64_t fresh(int t, int l, int s) { return mix(mix(mix(77, (uint64_t)t), (uint64_t)l), (uint64_t)s); }

static void make_image_of(int t) {
    const Kind *k = &kinds[t];
    int volume = k->target == NVN_TEXTURE_TARGET_3D;
    TexVkFormat f;
    CHECK(tex_vk_format(k->format, &f));
    uint32_t i = new_image(t, (uint32_t)(k->w * k->scale), (uint32_t)(k->h * k->scale), (uint32_t)k->d, (uint32_t)k->levels);
    images[i].layout = VK_IMAGE_LAYOUT_GENERAL, images[i].format = f.vk;
    images[i].blocks = k->format == 0x42 || k->format == 0x49;
    VkTexImage r = {.image = (VkImage)(uintptr_t)i, .format = f.vk, .type = volume ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D,
                    .usage = f.depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : images[i].blocks && t != 9 ? 0 : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
                    .aspect = f.depth || f.stencil ? (f.depth ? VK_IMAGE_ASPECT_DEPTH_BIT : 0) | (f.stencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0) : VK_IMAGE_ASPECT_COLOR_BIT,
                    .width = images[i].w, .height = images[i].h, .depth = volume ? (uint32_t)k->d : 1, .layers = volume ? 1 : (uint32_t)k->d,
                    .levels = (uint32_t)k->levels, .samples = 1, .block_views = t == 9, .scale = k->scale > 1 ? (uint8_t)k->scale : (uint8_t)(t & 1), .fb_usage = 1,
                    .fb_learned = !images[i].blocks && t % 3 == 0};
    if (t == 17) r.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
    images[i].depth = (r.aspect & VK_IMAGE_ASPECT_COLOR_BIT) == 0;
    for (int l = 0; l < k->levels; l++)
        for (int s = 0; s < k->d; s++) images[i].holds[l][s] = fresh(t, l, s);
    rec[t] = r;
}

static int32_t is_there[TEXTURES];
static uint32_t gpu_written;
const VkTexImage *vk_texture_get(const tex_t *t) {
    int i = (int)(t - tex);
    CHECK(t >= tex && i < TEXTURES);
    if (i == 18) return NULL;
    plat_mutex_lock(&lock);
    uint32_t pos = vk_exec_replay_pos();
    if (!is_there[i]) make_image_of(i), made_at[i] = pos, SET(is_there[i], 1);
    CHECK(pos == UINT32_MAX || made_at[i] == UINT32_MAX || made_at[i] <= pos);   // its first op made it, not a chunk ahead
    plat_mutex_unlock(&lock);
    return &rec[i];
}
const VkTexImage *vk_texture_revive(const tex_t *t, uint32_t pos) {
    int i = (int)(t - tex);
    CHECK(pos > 0 && workers);
    return i == 18 || !GET(is_there[i]) ? NULL : &rec[i];
}
void vk_texture_gpu_written(const tex_t *t) { (void)t; ADD(gpu_written, 1); }

// ---- the GPU's commands
enum { E_BARRIER, E_LAYOUT, E_BEGIN, E_TARGET, E_END, E_DRAW, E_OP, E_CLEAR_IN, E_CLEAR, E_COPY, E_EFFECT, E_MIRROR, E_INLINE };
typedef struct { uint8_t kind; uint32_t a[12]; uint64_t v; } Event;
typedef struct { Event *e; int n, room, open, id; } Commands;
static Commands *commands[1 << 14];
static int ncommands = 1;
#define OF(cb) (commands[(uintptr_t)(cb)])
static VkCommandBuffer new_commands(void) {
    plat_mutex_lock(&lock);
    int i = 1;
    while (i < ncommands && commands[i]) i++;
    if (i == ncommands) ncommands++;
    CHECK(i < 1 << 14);
    commands[i] = calloc(1, sizeof **commands);
    commands[i]->open = 1;
    plat_mutex_unlock(&lock);
    return (VkCommandBuffer)(uintptr_t)i;
}
static Event *put(VkCommandBuffer cb, int kind) {
    Commands *c = OF(cb);
    CHECK(c && c->open);
    if (c->n == c->room) c->e = realloc(c->e, sizeof *c->e * (size_t)(c->room = c->room ? c->room * 2 : 64));
    c->e[c->n] = (Event){.kind = (uint8_t)kind};
    return &c->e[c->n++];
}
typedef struct { uint32_t image, level, first, n; VkFormat format; int alive; } View;
static View views[1 << 16];
static uint32_t nviews = 1;
static VkImageView view_on(VkImage image, VkFormat f, uint32_t level, uint32_t first, uint32_t n, VkImageViewType type) {
    CHECK(IMAGE(image)->alive && n && level < IMAGE(image)->levels && first + n <= IMAGE(image)->slices);
    CHECK((type == VK_IMAGE_VIEW_TYPE_2D_ARRAY) == (n > 1));
    plat_mutex_lock(&lock);
    uint32_t v = 1;
    View want = {(uint32_t)(uintptr_t)image, level, first, n, f, 1};
    while (v < nviews && memcmp(&views[v], &want, sizeof want)) v++;
    CHECK(v < 1 << 16);
    if (v == nviews) views[nviews++] = want;
    plat_mutex_unlock(&lock);
    return (VkImageView)(uintptr_t)v;
}
VkImageView vk_exec_target_view(const VkTexImage *i, VkFormat f, VkImageViewType type, uint32_t aspect, uint32_t level, uint32_t base, uint32_t layers, int blocks) {
    CHECK(i == &rec[IMAGE(i->image)->of] && aspect && !(aspect & ~i->aspect) && !blocks == !i->block_views && (!blocks || layers == 1));
    return view_on(i->image, f, level, base, layers, type);
}
VkResult vkCreateImageView(VkDevice d, const VkImageViewCreateInfo *c, const VkAllocationCallbacks *a, VkImageView *v) {
    (void)d, (void)a;
    CHECK(c->subresourceRange.levelCount == 1);
    *v = view_on(c->image, c->format, c->subresourceRange.baseMipLevel, c->subresourceRange.baseArrayLayer, c->subresourceRange.layerCount, c->viewType);
    return VK_SUCCESS;
}
void vk_defer_view(VkImageView v) { views[(uintptr_t)v].alive = 0; }
void vkDestroyImageView(VkDevice d, VkImageView v, const VkAllocationCallbacks *a) { (void)d, (void)a; vk_defer_view(v); }
static int32_t live_memory, live_buffers;
VkResult vmaCreateImage(VmaAllocator m, const VkImageCreateInfo *c, const VmaAllocationCreateInfo *a, VkImage *image, VmaAllocation *mem, VmaAllocationInfo *info) {
    (void)m, (void)a;
    CHECK(c->imageType == VK_IMAGE_TYPE_2D && c->mipLevels == 1 && c->usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    uint32_t i = new_image(-1, c->extent.width, c->extent.height, c->arrayLayers, 1);
    images[i].format = c->format, images[i].samples = c->samples;
    if (info) info->size = 1;
    *image = (VkImage)(uintptr_t)i, *mem = (VmaAllocation)(uintptr_t)i;
    ADD(live_memory, 1);
    return VK_SUCCESS;
}
static int recording_now, ngoing;            // what is released while a submission is recorded stays until the GPU is through with it
static VkImage going[256];
static void image_gone(VkImage image) {
    CHECK(IMAGE(image)->alive);
    if (!recording_now) { IMAGE(image)->alive = 0; return; }
    CHECK(old || IMAGE(image)->of >= 0);   // two chunks made one stand-in: the later one should have waited
    int i = ADD(ngoing, 1) - 1;
    CHECK(i < 256);
    going[i] = image;
}
void vk_defer_image(VkImage image, VmaAllocation a) { CHECK((uintptr_t)a == (uintptr_t)image); image_gone(image), ADD(live_memory, -1); }
void vmaDestroyImage(VmaAllocator m, VkImage image, VmaAllocation a) { (void)m; vk_defer_image(image, a); }
VkResult vmaCreateBuffer(VmaAllocator m, const VkBufferCreateInfo *c, const VmaAllocationCreateInfo *a, VkBuffer *b, VmaAllocation *mem, VmaAllocationInfo *i) {
    (void)m, (void)a, (void)i;
    CHECK(c->size == 48);
    *b = (VkBuffer)5, *mem = (VmaAllocation)5, ADD(live_buffers, 1);
    return VK_SUCCESS;
}
void vmaDestroyBuffer(VmaAllocator m, VkBuffer b, VmaAllocation a) { (void)m; CHECK(b == (VkBuffer)5 && a == (VmaAllocation)5); ADD(live_buffers, -1); }
void vkGetPhysicalDeviceFormatProperties(VkPhysicalDevice p, VkFormat f, VkFormatProperties *o) {
    (void)p;
    *o = (VkFormatProperties){.optimalTilingFeatures = f == VK_FORMAT_R8G8B8A8_SNORM ? 0 : VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT};
}

void vkCmdPipelineBarrier2(VkCommandBuffer cb, const VkDependencyInfo *d) {
    for (uint32_t i = 0; i < d->memoryBarrierCount; i++) {
        const VkMemoryBarrier2 *m = &d->pMemoryBarriers[i];
        Event *e = put(cb, E_BARRIER);
        e->a[0] = m->srcStageMask == VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT ? 3 : m->srcStageMask == VK_PIPELINE_STAGE_2_COPY_BIT ? 2 : 0;
        e->a[1] = m->dstStageMask == VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT ? 3 : m->dstStageMask == VK_PIPELINE_STAGE_2_COPY_BIT ? 2 : 0;
        CHECK(m->srcAccessMask == (e->a[0] == 3 ? VK_ACCESS_2_MEMORY_WRITE_BIT : VK_ACCESS_2_TRANSFER_WRITE_BIT));
        CHECK(m->dstAccessMask == (e->a[1] == 3 ? VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT : VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT));
    }
    for (uint32_t i = 0; i < d->imageMemoryBarrierCount; i++) {
        const VkImageMemoryBarrier2 *m = &d->pImageMemoryBarriers[i];
        Event *e = put(cb, E_LAYOUT);
        e->a[0] = (uint32_t)(uintptr_t)m->image, e->a[1] = m->oldLayout, e->a[2] = m->newLayout;
        CHECK(m->dstStageMask == VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT && m->dstAccessMask == (VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT));
        CHECK(m->srcQueueFamilyIndex == m->dstQueueFamilyIndex);
        if (m->oldLayout) CHECK(m->srcStageMask == VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT && m->srcAccessMask == VK_ACCESS_2_MEMORY_WRITE_BIT);
        CHECK(m->subresourceRange.layerCount == VK_REMAINING_ARRAY_LAYERS || m->subresourceRange.layerCount == IMAGE(m->image)->slices);
        CHECK((m->subresourceRange.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT) == !IMAGE(m->image)->depth);
    }
}
static _Thread_local int rt_pass, oq_pass, prof_pass, mark_pass, msaa_asked;   // pairs around a pass
void vkCmdBeginRendering(VkCommandBuffer cb, const VkRenderingInfo *r) {
    CHECK(rt_pass == 1 && prof_pass == 1 && mark_pass == 1 && !r->renderArea.offset.x && !r->renderArea.offset.y);
    Event *b = put(cb, E_BEGIN);
    b->a[0] = r->renderArea.extent.width, b->a[1] = r->renderArea.extent.height, b->a[2] = r->layerCount, b->a[3] = r->colorAttachmentCount;
    for (uint32_t i = 0; i < 9; i++) {
        const VkRenderingAttachmentInfo *a = i == 8 ? (r->pDepthAttachment ? r->pDepthAttachment : r->pStencilAttachment) : i < r->colorAttachmentCount ? &r->pColorAttachments[i] : NULL;
        if (!a || !a->imageView) continue;
        CHECK(a->sType == VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO);
        if (i == 8 && r->pDepthAttachment && r->pStencilAttachment) CHECK(!memcmp(r->pDepthAttachment, r->pStencilAttachment, sizeof *a));
        Event *e = put(cb, E_TARGET);
        e->a[0] = i, e->a[1] = (uint32_t)(uintptr_t)a->imageView, e->a[2] = a->imageLayout;
        e->a[3] = a->loadOp == VK_ATTACHMENT_LOAD_OP_LOAD && a->storeOp == VK_ATTACHMENT_STORE_OP_STORE;
        if (i == 8) {
            VkImageAspectFlags has = (r->pDepthAttachment ? VK_IMAGE_ASPECT_DEPTH_BIT : 0) | (r->pStencilAttachment ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
            CHECK(has == rec[images[views[e->a[1]].image].of].aspect);
        }
    }
}
void vkCmdEndRendering(VkCommandBuffer cb) { CHECK(rt_pass == 2 && oq_pass == 1); oq_pass = 0; put(cb, E_END); }
void vkCmdClearAttachments(VkCommandBuffer cb, uint32_t n, const VkClearAttachment *a, uint32_t m, const VkClearRect *r) {
    CHECK(n == 1 && m == 1 && r->rect.extent.width && r->rect.extent.height && !r->baseArrayLayer);
    Event *e = put(cb, E_CLEAR_IN);
    e->a[0] = a->aspectMask == VK_IMAGE_ASPECT_COLOR_BIT ? a->colorAttachment : 8, e->a[1] = a->aspectMask, e->a[6] = r->layerCount;
    e->a[2] = (uint32_t)r->rect.offset.x, e->a[3] = (uint32_t)r->rect.offset.y, e->a[4] = r->rect.extent.width, e->a[5] = r->rect.extent.height;
    e->v = mix_bytes(1, &a->clearValue, a->aspectMask == VK_IMAGE_ASPECT_COLOR_BIT ? 16 : 8);
}
static _Thread_local int asked_clear;
static void clear_event(VkCommandBuffer cb, VkImage i, VkImageLayout l, const VkImageSubresourceRange *r, const void *v, size_t n) {
    CHECK(l == VK_IMAGE_LAYOUT_GENERAL && r->levelCount == 1 && asked_clear);
    asked_clear = 0;
    Event *e = put(cb, E_CLEAR);
    e->a[0] = (uint32_t)(uintptr_t)i, e->a[1] = r->aspectMask, e->a[2] = r->baseMipLevel, e->a[3] = r->baseArrayLayer, e->a[4] = r->layerCount;
    e->v = mix_bytes(1, v, n);
}
void vkCmdClearColorImage(VkCommandBuffer cb, VkImage i, VkImageLayout l, const VkClearColorValue *v, uint32_t n, const VkImageSubresourceRange *r) { CHECK(n == 1); clear_event(cb, i, l, r, v, 16); }
void vkCmdClearDepthStencilImage(VkCommandBuffer cb, VkImage i, VkImageLayout l, const VkClearDepthStencilValue *v, uint32_t n, const VkImageSubresourceRange *r) { CHECK(n == 1); clear_event(cb, i, l, r, v, 8); }
void vkCmdCopyImage(VkCommandBuffer cb, VkImage a, VkImageLayout la, VkImage b, VkImageLayout lb, uint32_t n, const VkImageCopy *r) {
    CHECK(n == 1 && la == VK_IMAGE_LAYOUT_GENERAL && lb == la && !r->srcOffset.x && !r->srcOffset.y && !r->dstOffset.x && !r->dstOffset.y);
    const Image *from = IMAGE(a), *to = IMAGE(b);
    int va = from->of >= 0 && rec[from->of].type == VK_IMAGE_TYPE_3D, vb = to->of >= 0 && rec[to->of].type == VK_IMAGE_TYPE_3D;
    uint32_t sa = va ? (uint32_t)r->srcOffset.z : r->srcSubresource.baseArrayLayer, sb = vb ? (uint32_t)r->dstOffset.z : r->dstSubresource.baseArrayLayer;
    uint32_t ca = va ? r->extent.depth : r->srcSubresource.layerCount, cbn = vb ? r->extent.depth : r->dstSubresource.layerCount;
    if (va) CHECK(!r->srcSubresource.baseArrayLayer && r->srcSubresource.layerCount == 1); else CHECK(!r->srcOffset.z);
    if (vb) CHECK(!r->dstSubresource.baseArrayLayer && r->dstSubresource.layerCount == 1); else CHECK(!r->dstOffset.z);
    if (!va && !vb) CHECK(r->extent.depth == 1);
    CHECK(ca == cbn && r->extent.width == at_level(from->w, r->srcSubresource.mipLevel) && r->extent.height == at_level(from->h, r->srcSubresource.mipLevel));
    uint32_t tw = at_level(to->w, r->dstSubresource.mipLevel), th = at_level(to->h, r->dstSubresource.mipLevel);
    CHECK(from->blocks ? tw == (r->extent.width + 3) / 4 && th == (r->extent.height + 3) / 4 : (tw + 3) / 4 == r->extent.width && (th + 3) / 4 == r->extent.height);
    Event *e = put(cb, E_COPY);
    e->a[0] = (uint32_t)(uintptr_t)a, e->a[1] = r->srcSubresource.mipLevel, e->a[2] = sa, e->a[3] = ca;
    e->a[4] = (uint32_t)(uintptr_t)b, e->a[5] = r->dstSubresource.mipLevel, e->a[6] = sb;
}

// ---- submission of command buffers. Uploads run before the part recorded at the time.
static VkCommandBuffer upload;
static PlatRMutex upload_lock = PLAT_RMUTEX_INIT;
VkCommandBuffer vk_upload_begin(void) { plat_rmutex_lock(&upload_lock); if (!upload) upload = new_commands(); return upload; }
void vk_upload_end(void) { plat_rmutex_unlock(&upload_lock); }
static VkCommandBuffer queue[1 << 12];
static int nqueue, parts, chunks_out;
static void to_queue(VkCommandBuffer cb) {
    plat_rmutex_lock(&upload_lock);
    if (upload) queue[nqueue++] = upload, upload = NULL;
    plat_rmutex_unlock(&upload_lock);
    CHECK(nqueue < (1 << 12) - 2);
    queue[nqueue++] = cb;
}
static uint64_t draws_in_part, part_since;
static VkCommandBuffer in_stream;
VkCommandBuffer vk_sync_split(void) {
    CHECK(!workers || !GET(chunks_out));
    CHECK(draws_in_part >= PART_DRAWS && GET(now_ns) - part_since > (trace ? 0 : PART_US * 1000 - 3000));
    draws_in_part = 0, part_since = GET(now_ns), parts++;
    to_queue(in_stream);
    return in_stream = new_commands();
}
static int untracked;
void vk_sync_part(VkCommandBuffer cb) { CHECK(!OF(cb)->open && draws_in_part == 0 && untracked); to_queue(cb), chunks_out++; }
void vk_sync_parts_untracked(void) { untracked = 1; }
int vk_sync_ts_open(VkCommandBuffer cb) { CHECK(OF(cb)->n == 0); return 7; }
void vk_sync_ts_close(VkCommandBuffer cb, int pair, uint64_t fence) { CHECK(OF(cb)->open && pair == 7 && fence == sub); }
static uint64_t done_fence;
uint64_t vk_sync_fence_done(void) { return done_fence; }
VkResult vkCreateCommandPool(VkDevice d, const VkCommandPoolCreateInfo *c, const VkAllocationCallbacks *a, VkCommandPool *p) { (void)d, (void)a; CHECK(c->flags & VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT); *p = (VkCommandPool)1; return VK_SUCCESS; }
VkResult vkAllocateCommandBuffers(VkDevice d, const VkCommandBufferAllocateInfo *c, VkCommandBuffer *cb) { (void)d; CHECK(c->commandBufferCount == 1); *cb = new_commands(); OF(*cb)->id = -1, OF(*cb)->open = 0; return VK_SUCCESS; }
VkResult vkBeginCommandBuffer(VkCommandBuffer cb, const VkCommandBufferBeginInfo *b) {
    CHECK(b->flags & VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT);
    Commands *c = OF(cb);
    CHECK(!c->open && (c->id == -1 || (uint64_t)c->id <= done_fence));   // the GPU is through with it
    c->open = 1, c->n = 0, c->id = (int)sub;
    return VK_SUCCESS;
}
VkResult vkEndCommandBuffer(VkCommandBuffer cb) { CHECK(OF(cb)->open); OF(cb)->open = 0; return VK_SUCCESS; }

typedef struct { uint64_t fence; void (*fn)(void *); void *arg; } Callback;
static Callback callbacks[4096];
static int ncallbacks;
static _Thread_local VkDeferred *deferred;
void vk_completion_defer(VkDeferred *d) { CHECK(!d != !deferred); deferred = d; }
void vk_completion_flush(VkDeferred *d) {
    plat_mutex_lock(&lock);
    for (int i = 0; i < d->n; i++) CHECK(ncallbacks < 4096), callbacks[ncallbacks++] = ((Callback *)d->items)[i];
    plat_mutex_unlock(&lock);
    d->n = 0;
}
void vk_completion_add_free(uint64_t fence, void (*fn)(void *), void *arg) {
    CHECK(fence == sub);
    if (!deferred) { plat_mutex_lock(&lock); CHECK(ncallbacks < 4096); callbacks[ncallbacks++] = (Callback){fence, fn, arg}; plat_mutex_unlock(&lock); return; }
    VkDeferred *d = deferred;
    if (d->n == d->cap) d->items = realloc(d->items, sizeof(Callback) * (size_t)(d->cap = d->cap ? d->cap * 2 : 8));
    ((Callback *)d->items)[d->n++] = (Callback){fence, fn, arg};
}

// ---- memory around it
static int mirrors, usnap, mirror_ended, usnap_ended;
void vk_mem_mirror_begin(void) { CHECK(ADD(mirrors, 1) == 1); if (workers > 1) plat_sleep_ns(20000); }
int vk_mem_mirror_end(VkCommandBuffer cb, uint64_t fence) { CHECK(fence == sub && !mirror_ended++); put(cb, E_MIRROR); return 1; }
static int ub_waiting;   // uniform updates kept back (in one stream only)
int vk_mem_parts_on(void) { return !untracked && sub % 3; }
int vk_mem_mirror_part_end(VkCommandBuffer cb, uint64_t fence) { CHECK(fence == sub && (!ub_waiting || !vk_mem_parts_on())); put(cb, E_MIRROR); return 1; }
void vk_exec_ub_flush(VkExec *ex) { if (!ex->chunked && ub_waiting) ub_waiting = 0, put(ex->cb, E_MIRROR), ex->recorded++; }
int vk_exec_ub_pending(const VkExec *ex) { return !ex->chunked && ub_waiting; }
static _Thread_local int64_t (*counting)[VK_MUSE_N];
void vk_mem_count_local(int64_t (*a)[VK_MUSE_N]) { CHECK(!a != !counting); counting = a; }
void vk_mem_count_flush(int64_t (*a)[VK_MUSE_N]) { CHECK(a && !counting); }
int vk_mem_resolve(uint64_t a, uint64_t n, VkMemSpan *s) { (void)n, (void)s; return a != 13; }
static struct { uint64_t addr, n; uint32_t at; } drops[8192];
static int ndrops;
void vk_usnap_begin(const uint64_t *h, int n, uint64_t fence) {
    CHECK(h && n > 0 && fence == sub && !GET(usnap));
    if (workers > 1) plat_sleep_ns(30000);
    SET(ndrops, 0), SET(usnap, 1);
}
void vk_usnap_end(uint64_t fence) { CHECK(fence == sub && !usnap_ended++); }
void vk_usnap_drop_at(uint64_t a, uint64_t n, uint32_t at) {
    CHECK(GET(usnap) && a && n);
    plat_mutex_lock(&lock);
    CHECK(ndrops < 8192);
    drops[ndrops].addr = a, drops[ndrops].n = n, drops[ndrops++].at = at;
    plat_mutex_unlock(&lock);
}
static int dropped(uint64_t a, uint32_t at) {
    int r = 0;
    plat_mutex_lock(&lock);
    for (int i = 0; i < ndrops; i++) r |= drops[i].at <= at && a - drops[i].addr < drops[i].n;
    plat_mutex_unlock(&lock);
    return r;
}

// ---- the game: a submission as the model sees it
enum { OPS = 700 };
typedef struct {
    uint32_t op;
    union {
        p_set_rt rt; p_clear_color cc; p_clear_ds cd; p_viewports vp; p_scissor sc; p_depth_range dr; p_flag flag; p_render_cond cond;
        p_prim_restart pr; p_stencil st; p_poly_offset po; p_blend_color bc; p_set_pool pool; p_draw d; p_draw_idx di; p_draw_idx_ind dii;
        p_dispatch dp; p_copy_b2b bb; p_clear_buf cb; p_copy_stride cs; p_barrier b; p_copy_b2t bt; p_bind_buf ub; p_report_counter rc;
        struct { p_update_ub u; uint64_t data[2]; } up;
    } p;
    uint32_t size;
    // what the simple reading makes of it
    int runs, open;               // a draw or clear is carried out; one more pass is not needed for it
    uint64_t state;               // the state a draw sees
    uint64_t reads;               // an address its uniforms lie at, whether an op before it wrote there
    int stale;
    uint32_t writes_at;           // where
    int16_t writes;               // a draw or dispatch writes storage: -1 its shader was not known before the submission
    uint32_t updates, conds;      // before it
    int32_t played;               // how often
    int32_t dlss;                 // how many have run by then
    int effect;                   // 1: an effect is due before it, 2: DLSS too
} Op;
static Op ops[OPS];
static uint32_t pos_of[OPS], op_at[2 * OPS + 200];   // the replay's number of an op, from 1
static int nops;
static uint32_t nconds;

typedef struct {   // a target as the game means it
    int t;         // texture, -1 none
    uint32_t level, first, n, w, h, scale, format, alias, stand_in;
} Want;
typedef struct {
    Want color[8], depth;
    uint32_t w, h, layers, slots, scale, any;
} WantPass;

static struct {   // the queue's state, which outlives a submission
    p_set_rt rt;
    float vp[16][6], range[2], blend[4], poly[3];
    int has_vp, has_sc;
    p_scissor sc;
    uint32_t st[3][2];
    p_prim_restart pr;
    int clamp, discard, off;
    int64_t stride;
    uint64_t bound, uniform;
} G = {.range = {0, 1}, .st = {{0xff, 0xff}, {0xff, 0xff}, {0, 0}}};
static int alias_on, alias_want;   // now, and as the model has it at the op it reads
static uint32_t alias_image;

static Want want_target(const tex_t *x, const view_t *v, int depth) {
    Want w = {.t = -1};
    if (!x || x == &tex[17] || x == &tex[18]) return w;
    int t = (int)(x - tex), compressed = kinds[t].format == 0x42 || kinds[t].format == 0x49, is_depth = kinds[t].format >= 0x32 && kinds[t].format <= 0x35;
    if (depth != is_depth) return w;
    uint32_t level = v && v->set_levels ? v->base_level : 0;
    if (level >= (uint32_t)kinds[t].levels) return w;
    uint32_t slices = kinds[t].target == NVN_TEXTURE_TARGET_3D ? at_level((uint32_t)kinds[t].d, level) : (uint32_t)kinds[t].d;
    uint32_t first = v && v->set_layers ? v->min_layer : 0, n = v && v->set_layers && v->nlayers ? v->nlayers : 0;
    if (first >= slices) return w;
    if (!n || first + n > slices) n = slices - first;
    w = (Want){t, level, first, n, at_level((uint32_t)(kinds[t].w * kinds[t].scale), level), at_level((uint32_t)(kinds[t].h * kinds[t].scale), level), (uint32_t)kinds[t].scale, (uint32_t)kinds[t].format, 0, 0};
    if (compressed) {
        if (!v || !v->set_format || v->format != BLOCK) return (Want){.t = -1};
        w.format = v->format, w.w = (w.w + 3) / 4, w.h = (w.h + 3) / 4;
        if (t == 9) w.n = 1; else w.stand_in = 1;
    } else if (!depth && v && v->set_format && v->format == SRGB) {
        w.format = SRGB;   // the other format of its size the game uses; those that cannot be drawn into stay what they are
    }
    return w;
}

static WantPass want_pass(void) {
    WantPass p = {.w = 1u << 20, .h = 1u << 20, .layers = 1000, .scale = 1};
    p.slots = G.rt.n < 0 ? 0 : G.rt.n > 8 ? 8 : (uint32_t)G.rt.n;
    for (uint32_t i = 0; i < 9; i++) {
        Want *w = i < 8 ? &p.color[i] : &p.depth;
        *w = i == 8 ? want_target(G.rt.depth, G.rt.has_dview ? &G.rt.dview : NULL, 1)
             : i < p.slots ? want_target(G.rt.color[i], G.rt.has_cview[i] ? &G.rt.cview[i] : NULL, 0) : (Want){.t = -1};
        if (i == 0 && w->t == 5 && alias_want) w->alias = 1, w->format = RGBA16F;
        if (w->t < 0) continue;
        p.any = 1;
        if (w->w < p.w) p.w = w->w;
        if (w->h < p.h) p.h = w->h;
        if (w->n < p.layers) p.layers = w->n;
        if (w->scale > p.scale) p.scale = w->scale;
    }
    if (!p.any) {
        double x = 0, y = 0;
        if (G.has_vp) x = G.vp[0][0] + (G.vp[0][2] > 0 ? G.vp[0][2] : 0), y = G.vp[0][1] + (G.vp[0][3] > 0 ? G.vp[0][3] : 0);
        if ((x < 1 || y < 1) && G.has_sc) x = G.sc.x + (double)G.sc.w, y = G.sc.y + (double)G.sc.h;
        p.w = x < 1 ? 1 : (uint32_t)(x + 0.999), p.h = y < 1 ? 1 : (uint32_t)(y + 0.999), p.layers = 1;
        if (p.w > 16384) p.w = 16384;
        if (p.h > 16384) p.h = 16384;
    }
    return p;
}

static uint64_t hash_target(uint64_t h, uint32_t t, uint32_t level, uint32_t first, uint32_t n, uint32_t w, uint32_t hh, uint32_t format, uint32_t other) {
    uint32_t v[8] = {t, level, first, n, w, hh, format, other};
    return mix_bytes(h, v, sizeof v);
}
static uint64_t state_of_game(void) {
    uint64_t h = 1;
#define H(x) h = mix_bytes(h, &(x), sizeof(x))
    H(G.vp), H(G.has_vp), H(G.has_sc), H(G.sc), H(G.range), H(G.st), H(G.blend), H(G.poly), H(G.pr), H(G.clamp), H(G.discard), H(G.stride), H(G.bound), H(G.uniform);
    WantPass p = want_pass();
    for (int i = 0; i < 9; i++) {
        const Want *w = i < 8 ? &p.color[i] : &p.depth;
        if (w->t >= 0) h = hash_target(h, (uint32_t)w->t, w->level, w->first, w->n, w->w, w->h, w->format, w->alias);
        else h = mix(h, 3);
    }
    uint32_t v[5] = {p.w, p.h, p.layers, p.scale, p.slots};
    return mix_bytes(h, v, sizeof v);
}
static uint64_t state_of_context(const VkExec *ex) {
    uint64_t h = 1;
    int clamp = ex->pipe.depth_clamp, discard = ex->pipe.raster_discard;
    uint32_t st[3][2];
    memcpy(st[0], ex->st_vmask, 8), memcpy(st[1], ex->st_wmask, 8), memcpy(st[2], ex->st_ref, 8);
    H(ex->vp), H(ex->has_vp), H(ex->has_scissor), H(ex->scissor), H(ex->depth_range), H(st);
    H(ex->blend_color), H(ex->poly_offset), H(ex->prim_restart), H(clamp), H(discard), H(ex->copy_stride), H(ex->prog_serial), H(ex->ubo[0][0].addr);
    for (int i = 0; i < 9; i++) {
        const VkExecTarget *t = i < 8 ? &ex->color[i] : &ex->depth;
        CHECK((i < 8 ? ex->pipe.color_fmt[i] : ex->pipe.depth_fmt) == (t->image ? t->nvn_format : 0));
        if (!t->image) { h = mix(h, 3); continue; }
        int own = t->image == t->img->image, alias = (uintptr_t)t->image == alias_image && alias_image;
        CHECK(t->samples == 1 && t->image && t->layers && (own || alias || IMAGE(t->img->image)->blocks));
        CHECK(t->view_type == (t->layers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D));
        CHECK(!own || i == 8 || t->format == (t->nvn_format == SRGB ? VK_FORMAT_R8G8B8A8_SRGB : t->nvn_format == BLOCK ? t->format : t->img->format));
        // A stand-in is one level of its texture
        uint32_t level = t->level;
        if (!own && !alias) {
            CHECK(!level);
            for (level = 0; level < LEVELS && (at_level(t->img->width, level) + 3) / 4 != t->width; level++) {}
        }
        h = hash_target(h, (uint32_t)(t->tex - tex), level, t->base_layer, t->layers, t->width, t->height, (uint32_t)t->nvn_format, (uint32_t)alias);
    }
    uint32_t v[5] = {ex->pass_w, ex->pass_h, ex->pass_layers, ex->pass_scale, ex->pass_ncolor};
    return mix_bytes(h, v, sizeof v);
}
#undef H

// What each slice holds, by the simple reading: [TEXTURES] is the grade's image.
static uint64_t holds[TEXTURES + 1][LEVELS][SLICES];
static uint64_t *slice_of(const Want *w, uint32_t i) { return &holds[w->alias ? TEXTURES : w->t][w->level][w->first + i]; }
static uint64_t part_value(uint64_t before, uint32_t W, uint32_t H, const int64_t r[4], uint32_t aspect, uint32_t all, uint64_t value) {
    if (aspect == all && r[0] <= 0 && r[1] <= 0 && r[2] >= W && r[3] >= H) return value;
    uint64_t h = mix(mix(before, value), aspect);
    for (int i = 0; i < 4; i++) h = mix(h, (uint64_t)r[i]);
    return h;
}

static view_t view(int levels, int layers, int format) {
    view_t v;
    memset(&v, 0, sizeof v);
    v.base_level = 1, v.min_layer = 1, v.nlayers = 1, v.format = 0x26;   // what is not set does not count
    if (levels) v.set_levels = 1, v.base_level = (uint8_t)rnd((uint32_t)levels + (rnd(12) == 0)), v.nlevels = 1;
    if (layers) v.set_layers = 1, v.min_layer = (uint16_t)rnd((uint32_t)layers + (rnd(12) == 0)), v.nlayers = (uint16_t)rnd(4);
    if (format) v.set_format = 1, v.format = (uint16_t)format;
    return v;
}
static p_set_rt random_targets(void) {
    p_set_rt r;
    memset(&r, 0, sizeof r);
    static const int color[] = {0, 0, 1, 1, 2, 3, 4, 5, 5, 6, 7, 8, 9, 14, 15, 17, 18, 19, 20, 21, 23}, depth[] = {10, 11, 12, 13, 16, 22, 2};
    r.n = (int32_t)(rnd(12) ? rnd(4) : rnd(10));
    if (!rnd(40)) r.n = -1;
    for (int i = 0, used = 0; i < 8; i++) {
        int t = color[rnd(sizeof color / sizeof *color)], f = kinds[t].format;
        if (used >> t & 1 || !rnd(5)) continue;   // a pass has one target of an image
        if (i && (t < 2 || t == 5)) continue;     // the effects and the grade look at slot 0
        used |= 1 << t;
        r.color[i] = &tex[t];
        int blocks = f == 0x42 || f == 0x49;
        r.has_cview[i] = (uint8_t)(t > 1 && t != 5 && (blocks ? rnd(12) : rnd(2)));
        if (r.has_cview[i]) r.cview[i] = view(rnd(2) ? kinds[t].levels : 0, rnd(2) ? kinds[t].d : 0, blocks ? (rnd(12) ? BLOCK : 0x25) : rnd(3) ? 0 : rnd(2) ? SRGB : 0x26);
        else r.cview[i].base_level = 1, r.cview[i].set_levels = 1;   // what is not said to be there does not count
    }
    if (rnd(2)) r.depth = &tex[depth[rnd(rnd(6) ? 6 : 7)]];
    if (r.depth && !rnd(3)) r.has_dview = 1, r.dview = view(0, kinds[r.depth - tex].d, 0);
    else r.dview.set_layers = 1, r.dview.min_layer = 7;
    if (!rnd(3)) r.color[0] = &tex[rnd(2)], r.has_cview[0] = 0;   // often what the effects wait for
    if (!rnd(6)) {   // as an item's picture is taken: seldom, with a depth buffer of every frame
        r.n = 3, r.color[0] = &tex[rnd(2) ? 21 : 14], r.color[1] = NULL, r.color[2] = rnd(3) ? &tex[15] : NULL, r.depth = &tex[rnd(2) ? 12 : 16];
        r.has_cview[0] = r.has_cview[2] = r.has_dview = 0;
    }
    if (!rnd(7)) {   // two slices of one image
        r.n = 2 + (int32_t)rnd(2);
        for (int i = 0; i < 2; i++) r.color[i] = &tex[3], r.has_cview[i] = 1, r.cview[i] = view(0, 0, 0), r.cview[i].set_layers = 1, r.cview[i].min_layer = (uint16_t)(2 * i), r.cview[i].nlayers = 1;
        if (r.color[2] == &tex[3]) r.color[2] = NULL;
    }
    return r;
}

static void add(uint32_t op, const void *payload, uint32_t size) {
    Op *o = &ops[nops++];
    memset(o, 0, sizeof *o);
    o->op = op, o->size = size;
    if (size) memcpy(&o->p, payload, size);
}
#define ADD_OP(op, ...) do { __typeof__(__VA_ARGS__) p_; memset(&p_, 0, sizeof p_); p_ = __VA_ARGS__; add(op, &p_, sizeof p_); } while (0)
static float some(void) { return (float)rnd(64) / 4; }

static p_set_rt recent[3];
static void random_op(void) {
    uint32_t k = rnd(100);
    if (k < 40) {
        int a = rnd(12) ? 3 : 0;
        if (rnd(3)) ADD_OP(OP_DRAW, (p_draw){4, nops, a, 0, 1});
        else if (rnd(3)) ADD_OP(OP_DRAW_IDX, (p_draw_idx){4, (int32_t)(a ? rnd(3) : rnd(2) ? 3 : 1), a, nops, 0, 1, 64});
        else ADD_OP(OP_DRAW_IDX_IND, (p_draw_idx_ind){4, a ? NVN_INDEX_TYPE_UNSIGNED_INT : 7, 64, (uint64_t)nops * 16});
    } else if (k < 43) {
        ADD_OP(OP_DISPATCH, (p_dispatch){1, 1, 1, (uint64_t)nops});
    } else if (k < 52) {
        p_set_rt r = rnd(3) ? recent[rnd(3)] : random_targets();
        recent[rnd(3)] = r;
        add(OP_SET_RT, &r, sizeof r);
    } else if (k < 58) {
        ADD_OP(OP_BARRIER, (p_barrier){rnd(3) ? (rnd(2) ? 0x10 : 0x12) : (rnd(2) ? 0x10 : 0) | 1 << rnd(6), 0});
    } else if (k < 63) {
        if (!rnd(3)) {   // targets that are only cleared
            p_set_rt r = random_targets();
            add(OP_SET_RT, &r, sizeof r);
        }
        ADD_OP(OP_CLEAR_COLOR, (p_clear_color){(int32_t)(rnd(3) ? 0 : rnd(20) ? rnd(5) : rnd(2) ? 9 : (uint32_t)-1), rnd(12) ? 0xf : (int32_t)rnd(16), {some(), some(), some(), some()}});
    } else if (k < 66) {
        ADD_OP(OP_CLEAR_DS, (p_clear_ds){(float)rnd(9) / 4 - 0.5f, rnd(4) != 0, (int32_t)rnd(600), rnd(2) ? 0xff : (int32_t)rnd(2) * 0x0f});
    } else if (k < 70) {
        p_viewports v = {(int32_t)rnd(3) - (rnd(9) == 0), (int32_t)(rnd(9) ? 1 : rnd(17)), {{0}}};
        for (int i = 0; i < 16; i++)
            for (int j = 0; j < 6; j++) v.v[i][j] = (j == 3 && rnd(2)) || (j == 2 && !rnd(5)) ? -some() * 4.1f : some() * 4.1f;
        add(OP_VIEWPORTS, &v, sizeof v);
    } else if (k < 74) {
        ADD_OP(OP_SCISSOR, rnd(2) ? (p_scissor){0, 0, rnd(2) ? 4096 : 8 << rnd(4), rnd(2) ? 4096 : 8 << rnd(4)} : (p_scissor){(int32_t)rnd(40) - 8, (int32_t)rnd(40) - 8, (int32_t)rnd(70), (int32_t)rnd(70)});
    } else if (k < 76) {
        ADD_OP(OP_BIND_PROGRAM, (p_bind_program){.serial = 1 + rnd(1000)});
    } else if (k < 80) {
        ADD_OP(OP_BIND_UBO, (p_bind_buf){0, 0, 0x10000 + 256 * rnd(24), 256});
    } else if (k < 83) {
        struct { p_update_ub u; uint64_t data[2]; } u = {{rnd(20) ? 0x10000 + 256 * rnd(24) : 13, rnd(12) ? 16 : 0, {}}, {rnd(99), (uint64_t)nops}};
        add(OP_UPDATE_UB, &u, sizeof u);
    } else if (k < 86) {
        if (rnd(2)) ADD_OP(OP_COPY_B2B, (p_copy_b2b){1 + (uint64_t)nops, 0x10000 + 256 * rnd(24), rnd(9) ? 256 * (1 + rnd(3)) : 0});
        else ADD_OP(OP_CLEAR_BUF, (p_clear_buf){0x10000 + 256 * rnd(24), 256, (uint32_t)nops, 0});
    } else if (k < 88) {
        p_copy_b2t c = {.src = (uint64_t)nops, .tex = &tex[rnd(2) ? 14 + rnd(3) : rnd(5)]};
        add(OP_COPY_B2T, &c, sizeof c);
    } else if (k < 90) {
        if (rnd(2)) ADD_OP(OP_RENDER_ENABLE, (p_flag){rnd(3) != 0});
        else ADD_OP(OP_RENDER_COND, (p_render_cond){0, 0, 0x900 + rnd(3)});
    } else if (k < 92) {
        ADD_OP(OP_STENCIL, (p_stencil){(int32_t)rnd(4), (int32_t)rnd(256), (int32_t)rnd(256), (int32_t)rnd(256), (int32_t)rnd(3)});
    } else {
        switch (rnd(9)) {
        case 0: ADD_OP(OP_DEPTH_RANGE, (p_depth_range){some(), some()}); break;
        case 1: ADD_OP(OP_POLY_OFFSET, (p_poly_offset){some(), some(), some()}); break;
        case 2: ADD_OP(OP_BLEND_COLOR, (p_blend_color){{some(), some(), some(), some()}}); break;
        case 3: ADD_OP(OP_PRIM_RESTART, (p_prim_restart){(int32_t)rnd(2), rnd(9)}); break;
        case 4: ADD_OP(OP_DEPTH_CLAMP, (p_flag){(int32_t)rnd(3)}); break;
        case 5: ADD_OP(OP_RASTER_DISCARD, (p_flag){(int32_t)rnd(3)}); break;
        case 6: ADD_OP(OP_SET_TEX_POOL, (p_set_pool){(const void *)(uintptr_t)(8 * rnd(4))}); break;
        case 7: ADD_OP(OP_SET_SAMP_POOL, (p_set_pool){(const void *)(uintptr_t)(8 * rnd(4))}); break;
        default: ADD_OP(OP_COPY_STRIDE, (p_copy_stride){(int64_t)rnd(4) * 64});
        }
    }
}

static int is_draw(uint32_t op) { return op == OP_DRAW || op == OP_DRAW_IDX || op == OP_DRAW_IDX_IND; }
static int draws_something(const Op *o) {
    return o->op == OP_DRAW ? o->p.d.count > 0 : o->op == OP_DRAW_IDX ? o->p.di.count > 0 && o->p.di.itype < 3 : o->p.dii.itype != 7;
}
static int condition(uint64_t addr) { return (mix(addr, sub) & 3) != 0; }

// Reads the submission once, in order.
static int scene_seen;
// The grade's stand-in for texture 5: from a draw into it with one of some programs, the game's tonemap, to the next pass
// on texture 0, where a scene starts.
static int starts_stand_in(uint32_t slots, int t, uint64_t program) { return slots && t == 5 && program % 4 == 0; }
static void read_ops(void) {
    static uint8_t written[64];
    memset(written, 0, sizeof written);
    uint32_t updates = 0;
    static int due, dlss;   // as plan_effect counts them
    nconds = 0;
    for (int i = 0; i < nops; i++) {
        Op *o = &ops[i];
        o->updates = updates, o->conds = nconds;
        // Outside a pass a clear takes all the slices of its target, in a pass those every target has. The game does not
        // clear where the two differ, and which it is depends on where a pass was cut.
        if (o->op == OP_CLEAR_COLOR || o->op == OP_CLEAR_DS) {
            WantPass t = want_pass();
            for (int j = 0; j < 9; j++) {
                const Want *w = j < 8 ? &t.color[j] : &t.depth;
                if (w->t >= 0 && w->n != t.layers) o->op = OP_BARRIER, o->size = sizeof(p_barrier), o->p.b = (p_barrier){1, 0};
            }
        }
        uint64_t to = 0, size = 0;
        WantPass p;
        switch (o->op) {
        case OP_SET_RT: G.rt = o->p.rt; break;
        case OP_VIEWPORTS:
            for (int j = 0; j < o->p.vp.n; j++)
                if (o->p.vp.first + j >= 0 && o->p.vp.first + j < 16) memcpy(G.vp[o->p.vp.first + j], o->p.vp.v[j], sizeof G.vp[0]);
            G.has_vp = 1;
            break;
        case OP_SCISSOR: G.sc = o->p.sc, G.has_sc = 1; break;
        case OP_DEPTH_RANGE: memcpy(G.range, &o->p.dr, 8); break;
        case OP_STENCIL:
            for (int f = 0; f < 2; f++)
                if (o->p.st.face >> f & 1) G.st[o->p.st.which][f] = (uint32_t)(o->p.st.which == 0 ? o->p.st.value_mask : o->p.st.which == 1 ? o->p.st.mask : o->p.st.ref);
            break;
        case OP_POLY_OFFSET: memcpy(G.poly, &o->p.po, 12); break;
        case OP_BLEND_COLOR: memcpy(G.blend, &o->p.bc, 16); break;
        case OP_PRIM_RESTART: G.pr = o->p.pr; break;
        case OP_DEPTH_CLAMP: G.clamp = o->p.flag.value != 0; break;
        case OP_RASTER_DISCARD: G.discard = o->p.flag.value != 0; break;
        case OP_COPY_STRIDE: G.stride = o->p.cs.stride; break;
        case OP_SET_TEX_POOL: break;
        case OP_SET_SAMP_POOL: break;
        case OP_BIND_PROGRAM: { p_bind_program b; memcpy(&b, &o->p, sizeof b); G.bound = b.serial; break; }
        case OP_BIND_UBO: G.uniform = o->p.ub.addr; break;
        case OP_RENDER_ENABLE: G.off = !o->p.flag.value; break;
        case OP_RENDER_COND: G.off = !condition(o->p.cond.addr), nconds++; break;
        case OP_UPDATE_UB: if (o->p.up.u.size && o->p.up.u.dst != 13) to = o->p.up.u.dst, size = 16, updates++; break;
        case OP_COPY_B2B: to = o->p.bb.dst, size = o->p.bb.size; break;
        case OP_CLEAR_BUF: to = o->p.cb.addr, size = 256; break;
        case OP_COPY_B2T: { int t = (int)(o->p.bt.tex - tex); holds[t][0][0] = mix(holds[t][0][0], 9000 + (uint64_t)i); break; }
        case OP_DISPATCH: o->runs = 1; break;
        case OP_DRAW: case OP_DRAW_IDX: case OP_DRAW_IDX_IND:
            if (G.off || !draws_something(o)) break;
            o->runs = 1;
            p = want_pass();
            if (starts_stand_in(p.slots, p.color[0].t, G.bound)) alias_want = 1, p = want_pass();
            for (int j = 0; j < 9; j++) {
                const Want *w = j < 8 ? &p.color[j] : &p.depth;
                for (uint32_t s = 0; w->t >= 0 && s < p.layers; s++) *slice_of(w, s) = mix(*slice_of(w, s), (uint64_t)i);
            }
            o->state = state_of_game();
            break;
        case OP_CLEAR_COLOR: case OP_CLEAR_DS: {
            if (G.off) break;
            p = want_pass();
            const p_clear_ds *d = &o->p.cd;
            int c = o->op == OP_CLEAR_COLOR ? o->p.cc.index : 8;
            const Want *w = c == 8 ? &p.depth : c < 0 || c > 8 ? NULL : &p.color[c];
            if (!w || w->t < 0 || (c < 8 && o->p.cc.mask != 0xf)) break;
            uint64_t value;
            uint32_t aspect = VK_IMAGE_ASPECT_COLOR_BIT, all = aspect;
            if (c < 8) {
                float v[4];
                memcpy(v, o->p.cc.rgba, 16);
                if (w->alias) v[3] = 1;
                value = mix_bytes(1, v, 16);
            } else {
                int has_stencil = kinds[w->t].format == 0x35;
                all = VK_IMAGE_ASPECT_DEPTH_BIT | (has_stencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
                aspect = (d->depth_mask ? VK_IMAGE_ASPECT_DEPTH_BIT : 0) | (has_stencil && d->stencil_mask == 0xff ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
                if (!aspect) break;
                VkClearDepthStencilValue v = {d->depth < 0 ? 0 : d->depth > 1 ? 1 : d->depth, (uint32_t)d->stencil & 0xff};
                value = mix_bytes(1, &v, 8);
            }
            o->runs = 1;
            int64_t r[4] = {0, 0, p.w, p.h};
            if (G.has_sc) {
                r[0] = G.sc.x * (int64_t)p.scale, r[1] = G.sc.y * (int64_t)p.scale;
                r[2] = r[0] + G.sc.w * (int64_t)p.scale, r[3] = r[1] + G.sc.h * (int64_t)p.scale;
                if (r[0] < 0) r[0] = 0;
                if (r[1] < 0) r[1] = 0;
                if (r[2] > p.w) r[2] = p.w;
                if (r[3] > p.h) r[3] = p.h;
                if (r[2] <= r[0] || r[3] <= r[1]) break;
            }
            for (uint32_t s = 0; s < p.layers; s++) *slice_of(w, s) = part_value(*slice_of(w, s), w->w, w->h, r, aspect, all, value);
            break;
        }
        default: break;
        }
        if (o->runs && (is_draw(o->op) || o->op == OP_DISPATCH)) {
            o->reads = G.uniform;
            if (!rnd(7)) o->writes = rnd(3) ? 1 : -1, to = 0x10000 + 256 * rnd(24), size = 256, o->writes_at = (uint32_t)to;
        }
        for (uint64_t a = to; to && a < to + size; a += 256) written[(a >> 8) & 63] = 1;
        o->stale = o->reads && written[(o->reads >> 8) & 63];   // what an op writes itself counts too
        // The effect that waits for the scene: due at the first draw or clear on texture 1 after one on texture 0.
        // A clear that clears nothing opens no pass, but the scan of a chunked replay asks the effects at it all the same.
        // The passes they look for have none.
        if ((o->op == OP_CLEAR_COLOR || o->op == OP_CLEAR_DS) && !o->runs && !G.off && (G.rt.color[0] == &tex[0] || G.rt.color[0] == &tex[1]))
            o->op = OP_BARRIER, o->size = sizeof(p_barrier), o->p.b = (p_barrier){1, 0};
        if (o->runs && o->op != OP_DISPATCH) {
            const tex_t *c = want_pass().slots ? G.rt.color[0] : NULL;
            if (c == &tex[0]) scene_seen = 1, alias_want = 0;
            if (c == &tex[1] && scene_seen) o->effect = 1, scene_seen = 0, dlss += ++due % 2;
        }
        o->dlss = dlss;
    }
}

// ---- effects
struct VkExecDraw {   // what a context remembers of its last draw
    VkCommandBuffer known;
    uint64_t gen, pipe;
    struct { float vp[16][6], range[2], blend[4]; p_poly_offset po; p_scissor sc; uint32_t st[3][2]; uint32_t scale; } dynamic;
};
static int stream_seen, effects_due, effects_run, others_due, others_run, dlss_run, others_left;
static int plan_effect(const VkExec *s, int pass, VkExecJob *j) {
    int *seen = &stream_seen;   // the scan and the stream both ask in order, and never in one submission
    if (!pass && workers && !(s->pos % 3) && others_left) {   // one that is due where a pass ends (one stream asks elsewhere)
        memset(j, 0, sizeof *j);
        j->kind = VK_JOB_CONTACT, j->at = 1 << 20;
        others_left--;
        return ++others_due;
    }
    if (!pass || !s->pass_ncolor) return 0;
    if (s->color[0].tex == &tex[0]) *seen = 1;
    if (s->color[0].tex != &tex[1] || !*seen) return 0;
    *seen = 0;
    memset(j, 0, sizeof *j);
    j->kind = ADD(effects_due, 1) % 2 ? VK_JOB_DLSS : VK_JOB_CONTACT, j->at = (uint64_t)effects_due;
    return 1;
}
static void run_effect(VkExec *ex, const VkExecJob *j) {
    if (ex->chunked && ex->draw) ex->draw->known = NULL;   // it binds its own
    if (j->at == 1 << 20) {
        CHECK(!ex->in_pass && ex->chunked);
        ADD(others_run, 1);
        vk_exec_barrier(ex);
        put(ex->cb, E_INLINE), ex->recorded++;
        return;
    }
    CHECK(!ex->in_pass);
    if (ex->chunked) CHECK(ops[op_at[ex->pos + 1]].effect);
    if (j->kind == VK_JOB_DLSS) ADD(dlss_run, 1);
    CHECK(ADD(effects_run, 1) == (int)j->at);   // in the order they were planned
    if (j->kind == VK_JOB_DLSS && ex->chunked)  // every draw before it is recorded
        for (int i = 0; i < nops && pos_of[i] <= ex->pos; i++) CHECK(!ops[i].runs || !is_draw(ops[i].op) || GET(ops[i].played));
    vk_exec_barrier(ex);
    Event *e = put(ex->cb, E_EFFECT);
    e->a[0] = (uint32_t)j->at;
    ex->recorded++;
}
static void all_before(const VkExec *ex) {   // every draw before the op a chunk is at is recorded
    for (int i = 0; i < nops && pos_of[i] <= ex->pos; i++) CHECK(!ops[i].runs || !is_draw(ops[i].op) || GET(ops[i].played));
}
static int resets, resets_early, tonemaps;
static _Thread_local int resetting;
static uint32_t reset_pos;
int vk_color_alias_active(void) { return GET(alias_on); }
void vk_color_alias_begin_frame(void) {
    if (!resetting) {   // the scan does it itself: only before anything is recorded
        resets_early++;
        for (int i = 0; i < nops; i++) CHECK(!GET(ops[i].played) && (pos_of[i] >= reset_pos || !ops[i].runs) && (pos_of[i] >= reset_pos || ops[i].op != OP_COPY_B2T));
    }
    __atomic_store_n(&alias_on, 0, __ATOMIC_RELEASE);
}
static int plan_reset(const VkExec *s, int pass, VkExecJob *j) {
    if (!pass || !s->pass_ncolor || s->color[0].tex != &tex[0]) return 0;
    if (!s->chunked) reset_pos = s->pos;   // the scan's: the threads record no plans
    if (!vk_exec_alias_due(s)) return 0;
    memset(j, 0, sizeof *j);
    j->kind = VK_JOB_COLOR_ALIAS_RESET;
    return 1;
}
static void run_reset(VkExec *ex, const VkExecJob *j) {
    CHECK(j->kind == VK_JOB_COLOR_ALIAS_RESET && !ex->in_pass);
    if (ex->chunked) all_before(ex);
    resetting = 1, vk_color_alias_begin_frame(), resetting = 0;
    ADD(resets, 1);
}
const VkFxHook vk_fx_hooks[] = {{.name = "none"}, {.name = "effect", .plan = plan_effect, .exec = run_effect, .at_flush = 1, .revive = 1},
                               {.name = "reset", .plan = plan_reset, .exec = run_reset, .revive = 1}};
const int vk_fx_nhooks = 3;
static int revived;
int vk_fx_revive(VkExecJob *j) { CHECK(j->hook == 1); ADD(revived, 1); return 1; }
static void ask(VkExec *ex) { VkExecJob j; if (ex->chunked) return; if (plan_effect(ex, 1, &j)) run_effect(ex, &j); if (plan_reset(ex, 1, &j)) run_reset(ex, &j); }
void vk_fx_pass_begin(VkExec *ex) { ask(ex); }
void vk_fx_before_clear(VkExec *ex) { CHECK(!ex->in_pass); ask(ex), asked_clear = 1; }
static _Thread_local p_set_rt pass_rt;
void vk_fx_pass_end(VkExec *ex) { CHECK(!ex->in_pass && !memcmp(&pass_rt, &ex->rt, sizeof pass_rt)); }   // with the targets it had
void vk_fx_scan_draw(VkExec *s, const GfxShader *fs) {
    CHECK(fs == (const GfxShader *)3);
    if (starts_stand_in(s->pass_ncolor, s->color[0].tex ? (int)(s->color[0].tex - tex) : -1, s->prog_serial)) vk_exec_alias_scanned(s);
}
const GfxShader *vk_exec_draw_scan_fs(const VkExec *s) { (void)s; return (const GfxShader *)3; }
int vk_dlaa_hud_plan(const VkExec *ex, VkExecJob *j) { (void)ex, (void)j; return 0; }
static int ends_told;
void vk_dlaa_sub_end(VkExec *ex) { CHECK(!ex->in_pass && nqueue >= chunks_out && vk_exec_recording_fence() == sub); ends_told++; }
int vk_msaa_wanted(void) { return 0; }
void vk_msaa_pre_pass(VkExec *ex) { CHECK(!ex->in_pass && ex->rt_resolved); }
int vk_msaa_will_attach(const VkExec *ex) { (void)ex; msaa_asked = 1; return 0; }
int vk_msaa_attach(VkExec *ex, VkRenderingAttachmentInfo ca[8], VkRenderingAttachmentInfo *da) { (void)ex, (void)ca, (void)da; CHECK(msaa_asked); msaa_asked = 0; return 0; }
static int clears_told;
void vk_msaa_capture_clear_color(const VkExecTarget *t, const VkClearColorValue *v) { CHECK(t->image && v); ADD(clears_told, 1); }
void vk_msaa_capture_clear_ds(const VkExecTarget *t, const VkClearDepthStencilValue *v) { CHECK(t->image && v->depth >= 0 && v->depth <= 1); ADD(clears_told, 1); }
int vk_hwrt_xfb_enabled(void) { return 0; }
int vk_hwrt_pass_prepare(VkExec *ex) { CHECK(!rt_pass && ex->barrier_at == ex->recorded); rt_pass = 1, pass_rt = ex->rt; return 1; }
void vk_hwrt_pass_end(VkExec *ex) { CHECK(rt_pass == 1 && ex->in_pass && ex->hwrt_pass_cap); rt_pass = 2; }
void vk_exec_oq_pass_end(VkExec *ex) { CHECK(ex->in_pass && !oq_pass); oq_pass = 1; }
static int oq_flushes;
void vk_exec_oq_flush(VkExec *ex) { CHECK(!ex->in_pass); ADD(oq_flushes, 1); }
VkProfSpan vk_prof_begin(VkCommandBuffer cb, VkProfScope s) { (void)s; CHECK(OF(cb)->open && !prof_pass); prof_pass = 1; return (VkProfSpan){.slot = 1}; }
void vk_prof_end(VkCommandBuffer cb, const VkProfSpan *s, uint32_t draws) { CHECK(OF(cb)->open && s->slot == 1 && prof_pass == 1 && draws <= OPS); prof_pass = 0, rt_pass = 0; }
int vk_prof_active(void) { return 0; }
int vk_scene_after_tonemap(uint32_t *w, uint32_t *h) { (void)w, (void)h; return 0; }
VkScenePassKind vk_scene_classify_pass(const VkExec *ex) { (void)ex; return 0; }
static _Thread_local VkPassMark the_mark;
VkPassMark *vk_pass_mark_begin(VkCommandBuffer cb, int kind, uint64_t fence) { CHECK(OF(cb)->open && kind == VK_MARK_PASS && fence == sub && !mark_pass); mark_pass = 1; memset(&the_mark, 0, sizeof the_mark); the_mark.draws = 12345; return &the_mark; }
static _Thread_local uint32_t draws_of_pass;
void vk_pass_mark_end(VkCommandBuffer cb, const VkPassMark *m) { CHECK(OF(cb)->open && m == &the_mark && mark_pass && m->draws == draws_of_pass && m->w && m->first[0]); mark_pass = 0, draws_of_pass = 0; }
void vk_exec_draw_shaders(const VkExec *ex, const GfxShader **v, const GfxShader **f) { (void)ex; *v = *f = (const GfxShader *)2; }
static int dump_copies, dump_passes;
void vk_dump_init(void) {}
void vk_dump_copy(VkExec *ex, uint32_t op, const void *p) { (void)ex, (void)p; CHECK(vk_dump_armed && op == (op == OP_COPY_B2T ? OP_COPY_B2T : OP_COPY_B2B)); dump_copies++; }
void vk_dump_pass_end(VkExec *ex) { CHECK(vk_dump_armed && !ex->in_pass); dump_passes++; }

// ---- the colour grade's picture in place of the scene
void vk_color_alias_rt(VkExecTarget *t) {
    if (t->tex != &tex[5] || !GET(alias_on)) return;
    t->image = (VkImage)(uintptr_t)alias_image, t->format = VK_FORMAT_R16G16B16A16_SFLOAT, t->nvn_format = RGBA16F;
}
VkImageView vk_color_alias_view(VkImage i) { return i && (uintptr_t)i == alias_image ? view_on(i, VK_FORMAT_R16G16B16A16_SFLOAT, 0, 0, 1, VK_IMAGE_VIEW_TYPE_2D) : VK_NULL_HANDLE; }
int vk_color_is_alias(VkImage i) { return i && (uintptr_t)i == alias_image; }

// ---- draws and other ops, as the files they go to would take them
void vk_pipe_state_defaults(VkPipeState *s) { memset(s, 0, sizeof *s); s->prim = 9; }
void vk_exec_draw_new_cb(VkExec *ex) {
    vk_exec_dirty_all(ex);
    if (ex->draw) ex->draw->known = ex->cb, memset(&ex->draw->dynamic, 0xee, sizeof ex->draw->dynamic);
}
void vk_exec_draw_flush(VkExec *ex) { CHECK(ex->cb); }
void vk_exec_feedback_cleared(const VkExec *ex, uint32_t slot) { CHECK(ex->in_pass && slot < 8 && ex->fb_dirty >> slot & 1); }
void vk_exec_bind(VkExec *ex, uint32_t op, const void *payload) {
    if (op == OP_BIND_PROGRAM) ex->prog_serial = ((const p_bind_program *)payload)->serial;
    else if (op == OP_BIND_UBO) ex->ubo[0][0] = *(const p_bind_buf *)payload;
    else CHECK(!"no binding");
}
static uint32_t number_of(uint32_t op, const void *p) {
    if (op == OP_DRAW) return (uint32_t)((const p_draw *)p)->first;
    if (op == OP_DRAW_IDX) return (uint32_t)((const p_draw_idx *)p)->base_vertex;
    if (op == OP_DRAW_IDX_IND) return (uint32_t)(((const p_draw_idx_ind *)p)->ind / 16);
    if (op == OP_DISPATCH) return (uint32_t)((const p_dispatch *)p)->caller;
    if (op == OP_UPDATE_UB) return (uint32_t)((const uint64_t *)((const p_update_ub *)p)->data)[1];
    if (op == OP_COPY_B2B) return (uint32_t)((const p_copy_b2b *)p)->src - 1;
    if (op == OP_CLEAR_BUF) return ((const p_clear_buf *)p)->value;
    return (uint32_t)((const p_copy_b2t *)p)->src;
}

int vk_exec_draw_writes(const VkExec *s, int dispatch, uint64_t (*out)[2], int max) {
    const Op *o = &ops[op_at[s->pos]];
    CHECK(s->pos && s->chunked && s->upd_n == o->updates && max >= 1 && (dispatch != 0) != is_draw(o->op));
    CHECK(dispatch || !s->render_disabled);
    if (o->writes > 0) out[0][0] = o->writes_at, out[0][1] = 256;
    return o->runs ? o->writes : 0;
}

typedef struct { uint32_t image, level, first, slot; uint64_t last, before; } Drawn;   // which frames drew where, by the GPU
static Drawn drawn[4096];
static int ndrawn;
static uint64_t frames_ago(const VkExecTarget *t, uint64_t now) {
    uint64_t f = 0;
    for (int i = 0; i < ndrawn; i++)
        if (drawn[i].image == (uint32_t)(uintptr_t)t->image && drawn[i].level == t->level && drawn[i].first == t->base_layer) f = drawn[i].last < now ? drawn[i].last : drawn[i].before;
    return f;
}
static uint32_t asked_recent, said_recent;
static int parts_seen, last_mark;
static void check_recent(VkExec *ex) {
    uint64_t now = gfx_counters.frames + 1;
    int n = 0, color = 0, depth = 0, fresh_color = 0, all = 1;
    for (int i = 0; i < 9; i++) {
        const VkExecTarget *t = i < 8 ? &ex->color[i] : &ex->depth;
        if (!t->image) continue;
        uint64_t f = frames_ago(t, now);
        n++;
        if (f == now - 1) *(i < 8 ? &color : &depth) = 1; else all = 0;
        if (i < 8 && !f) fresh_color = 1;
    }
    int icon = n > 2 && ex->pass_w == ex->pass_h && ex->depth.image && ex->depth.format == VK_FORMAT_D32_SFLOAT;
    int any = color || (depth && !fresh_color && !(icon && icon_wait));
    CHECK(!vk_exec_targets_recent(ex, 1) == !any);
    CHECK(!vk_exec_targets_recent(ex, 0) == !(n && all));
    char line[300];
    memset(line, 1, sizeof line);
    vk_exec_targets_describe(ex, line, !workers && rnd(2) ? 40 : 300);
    CHECK(memchr(line, 0, sizeof line) && (n || !strcmp(line, "no targets")));
    ADD(asked_recent, 1), ADD(said_recent, any);
}

void vk_exec_op_draw(VkExec *ex, uint32_t op, const void *payload) {
    if (op == OP_BIND_PROGRAM || op == OP_BIND_UBO) { vk_exec_bind(ex, op, payload); return; }
    uint32_t n = number_of(op, payload);
    Op *o = &ops[n];
    CHECK((int)n < nops && o->op == op && GET(mirrors) == 1 && GET(usnap) == 1);
    CHECK(ADD(o->played, 1) == 1);
    CHECK(vk_exec_recording_fence() == sub && vk_exec_replay_pos() == (ex->chunked ? pos_of[n] : UINT32_MAX));
    CHECK(vk_exec_part_mark() == (ex->chunked ? 0 : ex->part_start));
    if (!ex->chunked && parts != parts_seen) CHECK(ex->part_start > (parts > 1 ? last_mark : 0)), parts_seen = parts, last_mark = ex->part_start;
    CHECK(!ex->chunked || GET(dlss_run) >= ops[n ? n - 1 : 0].dlss || !n);   // the chunks after one with DLSS wait for it
    if (op == OP_UPDATE_UB) {
        const p_update_ub *u = payload;
        if (!u->size || u->dst == 13) return;
        if (ex->chunked) {
            const VkExecUpd *l = &ex->upd[ex->upd_n++];
            CHECK(ex->upd_n == o->updates + 1 && l->lo == u->dst && l->hi == u->dst + u->size && l->data == u->data);
            vk_exec_pass_end(ex);
        } else {
            ub_waiting = 1;
            if (!ex->in_pass) vk_exec_barrier(ex);
        }
        return;
    }
    if (ex->chunked) CHECK(ex->upd_n == o->updates && ex->cond_i == o->conds);
    if (!ex->chunked) draws_in_part++;
    if (op == OP_DISPATCH) {
        CHECK(o->runs);
        vk_exec_barrier(ex);
        Event *e = put(ex->cb, E_OP);
        e->a[0] = n, ex->recorded++;
    } else {
        CHECK(ex->render_disabled ? !o->runs : o->runs == draws_something(o));
        if (!o->runs) return;
        if (ex->pass_noatt) {
            uint32_t w, h;
            vk_exec_noatt_dims(ex, &w, &h);
            if (w != ex->pass_w || h != ex->pass_h) vk_exec_pass_end(ex), ex->rt_resolved = 0;
        }
        if (!ex->rt_resolved || !ex->in_pass) vk_exec_pass_begin(ex);
        else if (o->reads % 1024 == 0 && !(n & 7)) vk_exec_pass_end(ex), vk_exec_pass_begin(ex);   // a pass that starts anew
        if (starts_stand_in(ex->pass_ncolor, ex->color[0].tex ? (int)(ex->color[0].tex - tex) : -1, ex->prog_serial)) {
            ADD(tonemaps, 1);
            if (ex->chunked) vk_exec_chunk_settle(), all_before(&(VkExec){.pos = ex->pos - 1});
            if (!GET(alias_on)) {
                __atomic_store_n(&alias_on, 1, __ATOMIC_RELEASE);
                vk_exec_pass_end(ex), ex->rt_resolved = 0, vk_exec_pass_begin(ex);
            }
        }
        CHECK(ex->in_pass && state_of_context(ex) == o->state);
        if (!ex->draw) ex->draw = calloc(1, sizeof *ex->draw), ex->draw->known = ex->cb;
        struct VkExecDraw *d = ex->draw;
        if (d->known != ex->cb) {   // only a submission's first part comes without a word
            CHECK(ex->dirty == VK_EXEC_DIRTY_ALL && !ex->chunked && !parts);
            d->known = ex->cb, memset(&d->dynamic, 0xee, sizeof d->dynamic);
        }
        uint64_t pipe = mix_bytes(1, &ex->pipe, sizeof ex->pipe);
        CHECK(!d->gen || d->gen != ex->pipe_gen || d->pipe == pipe);   // an unchanged number says the pipeline stayed
        for (int i = 0; i < 8; i++) CHECK(!(ex->ans_ok & 2) || ex->ans_frag[i] == ex->pipe.color_fmt[i]);   // what a shader answered for these formats
        d->gen = ex->pipe_gen, d->pipe = pipe, ex->ans_ok |= 2;
        for (int i = 0; i < 8; i++) ex->ans_frag[i] = (uint8_t)ex->pipe.color_fmt[i];
        if (ex->dirty & VK_EXEC_DIRTY_VIEWPORT) memcpy(d->dynamic.vp, ex->vp, sizeof ex->vp), memcpy(d->dynamic.range, ex->depth_range, 8);
        if (ex->dirty & VK_EXEC_DIRTY_SCISSOR) d->dynamic.sc = ex->scissor;
        if (ex->dirty & VK_EXEC_DIRTY_DEPTH_BIAS) d->dynamic.po = ex->poly_offset;
        if (ex->dirty & VK_EXEC_DIRTY_BLEND_CONST) memcpy(d->dynamic.blend, ex->blend_color, 16);
        if (ex->dirty & VK_EXEC_DIRTY_STENCIL) memcpy(d->dynamic.st, ex->st_vmask, 8), memcpy(d->dynamic.st[1], ex->st_wmask, 8), memcpy(d->dynamic.st[2], ex->st_ref, 8);
        ex->dirty = 0;
        CHECK(!memcmp(d->dynamic.vp, ex->vp, sizeof ex->vp) && !memcmp(d->dynamic.range, ex->depth_range, 8) && !memcmp(&d->dynamic.sc, &ex->scissor, 16));
        CHECK(!memcmp(&d->dynamic.po, &ex->poly_offset, 12) && !memcmp(d->dynamic.blend, ex->blend_color, 16));
        CHECK(!memcmp(d->dynamic.st, ex->st_vmask, 8) && !memcmp(d->dynamic.st[1], ex->st_wmask, 8) && !memcmp(d->dynamic.st[2], ex->st_ref, 8));
        for (int i = 0; i < 9; i++) {
            const VkExecTarget *t = i < 8 ? &ex->color[i] : &ex->depth;
            CHECK((ex->fbl_mask >> i & 1) == (t->image && t->img->fb_learned));
        }
        if (!(n % 5)) check_recent(ex);
        Event *e = put(ex->cb, E_DRAW);
        e->a[0] = n, ex->recorded++, ex->fr.draws++, draws_of_pass++;
        if (o->writes) ex->pass_storage = 1, e->a[1] = 1;
        if (!(n % 11)) {   // commands at this place, as a new texture needs them
            int again;
            VkCommandBuffer cb = vk_exec_inline_begin(&again);
            CHECK(cb == ex->cb && again && !ex->in_pass);
            CHECK(vk_exec_inline_buffer(48) == (VkBuffer)5);
            put(cb, E_INLINE);
            vk_exec_inline_end(again);
            CHECK(ex->in_pass);
        }
        if (!(n % 13) && ex->chunked && workers > 1) {
            vk_exec_chunk_settle();
            CHECK(!vk_exec_chunk_behind());
            for (uint32_t i = 0; i < n; i++) CHECK(!ops[i].runs || !is_draw(ops[i].op) || GET(ops[i].played));
        }
    }
    if (ex->chunked) {
        if (o->writes < 0) vk_usnap_drop_at(o->writes_at, 256, ex->drop_n);
        CHECK(!o->reads || dropped(o->reads, ex->drop_n) == o->stale);   // the scan knows what earlier ops wrote
        if (o->writes && workers > 2 && !(n & 3)) plat_sleep_ns(20000);
    }
}

int vk_exec_xfer_scan(VkExec *s, uint32_t op, const void *payload) {
    if (op == OP_RENDER_ENABLE) s->render_disabled = !((const p_flag *)payload)->value;
    if (op == OP_RENDER_COND) return s->render_disabled = !condition(((const p_render_cond *)payload)->addr), !s->render_disabled;
    return 1;
}
int vk_exec_xfer_revive(uint32_t op, const void *payload, uint32_t pos) { return op == OP_COPY_B2T && !vk_texture_revive(((const p_copy_b2t *)payload)->tex, pos); }
uint64_t vk_exec_xfer_written(const VkExec *ex, uint32_t op, const void *payload, uint64_t *addr) {
    (void)ex;
    CHECK(op == OP_COPY_B2B || op == OP_CLEAR_BUF);
    if (op == OP_COPY_B2B) return *addr = ((const p_copy_b2b *)payload)->dst, ((const p_copy_b2b *)payload)->size;
    return *addr = ((const p_clear_buf *)payload)->addr, 256;
}
void vk_exec_op_xfer(VkExec *ex, uint32_t op, const void *payload) {
    if (op == OP_RENDER_ENABLE) { ex->render_disabled = !((const p_flag *)payload)->value; return; }
    if (op == OP_RENDER_COND) {
        int c = condition(((const p_render_cond *)payload)->addr);
        if (ex->chunked) CHECK(ex->cond_i < nconds && ex->cond[ex->cond_i] == c), ex->cond_i++;
        ex->render_disabled = !c;
        return;
    }
    uint32_t n = number_of(op, payload);
    CHECK((int)n < nops && ops[n].op == op && ADD(ops[n].played, 1) == 1);
    vk_exec_barrier(ex);
    Event *e = put(ex->cb, E_OP);
    e->a[0] = n, ex->recorded++;
    if (op == OP_COPY_B2T) e->a[1] = (uint32_t)(uintptr_t)vk_texture_get(((const p_copy_b2t *)payload)->tex)->image;
}

// ---- the model GPU
static uint64_t traced;
static uint32_t passes, clears_alone, clears_in, copies, merged_draws, drawn_ops;
static void gpu_drew(const View *v) {
    uint64_t now = gfx_counters.frames + 1;
    int i = 0;
    while (i < ndrawn && (drawn[i].image != v->image || drawn[i].level != v->level || drawn[i].first != v->first)) i++;
    CHECK(i < 4096);
    if (i == ndrawn) drawn[ndrawn++] = (Drawn){.image = v->image, .level = v->level, .first = v->first};
    if (drawn[i].last != now) drawn[i].before = drawn[i].last, drawn[i].last = now;
}

static uint32_t name(uint32_t image) {   // an image by what it is, not by when it was made
    const Image *i = &images[image];
    return i->of >= 0 ? (uint32_t)i->of : 1000 + i->w + 100 * i->h + 10000 * i->slices + 100000 * i->samples;
}
static void note(const Event *e) {
    Event n = *e;
    if (e->kind == E_LAYOUT || e->kind == E_CLEAR || e->kind == E_COPY) n.a[0] = name(e->a[0]);
    if (e->kind == E_COPY) n.a[4] = name(e->a[4]);
    if (e->kind == E_OP) n.a[1] = e->a[1] ? name(e->a[1]) : 0;
    if (e->kind == E_TARGET) {
        const View *v = &views[e->a[1]];
        n.a[1] = name(v->image), n.a[4] = v->level, n.a[5] = v->first, n.a[6] = v->n, n.a[7] = v->format;
    }
    traced = mix(mix_bytes(mix(traced, n.kind), n.a, sizeof n.a), n.v);
    if (trace > 1) {
        printf("  %d:", n.kind);
        for (int i = 0; i < 9; i++) printf(" %x", n.a[i]);
        printf(" %llx\n", (unsigned long long)n.v);
    }
}

static void gpu(void) {
    enum { DONE = 0, COPY_SEES = 1, PENDING = 2 };   // what became of the writes so far
    int wrote_gfx = DONE, wrote_copy = DONE, in = 0, last_op = -1, last_draw = -1, before = -1, old_stored = 0, effect = 0;
    uint32_t to[9] = {0}, w = 0, h = 0, layers = 0, slots = 0, stored = 0;
    int kept[9] = {0};
    for (int q = 0; q < nqueue; q++) {
        Commands *c = OF(queue[q]);
        int behind = 0;   // the command buffer waits for those before it, however they end
        for (int k = 0; k < c->n; k++) {
            const Event *e = &c->e[k];
            if (trace) note(e);
            if (e->kind == E_BARRIER) {
                CHECK(!in);
                behind |= e->a[0] == 3;
                if (k && k + 1 < c->n && e[-1].kind == E_BARRIER && e[1].kind != E_LAYOUT) CHECK(e[-1].a[0] + e[-1].a[1] + e->a[0] + e->a[1] < 12);   // twice for nothing
                int becomes = e->a[1] == 3 ? DONE : COPY_SEES;
                if (e->a[0] == 3 && becomes < wrote_gfx) wrote_gfx = becomes;
                if (e->a[0] && becomes < wrote_copy) wrote_copy = becomes;
                continue;
            }
            if (e->kind == E_LAYOUT) {
                Image *i = &images[e->a[0]];
                CHECK(!in && i->alive && i->layout == (int)e->a[1] && e->a[1] != e->a[2]);
                i->layout = (int)e->a[2];
                continue;
            }
            if (e->kind == E_BEGIN || e->kind == E_CLEAR || e->kind == E_COPY) CHECK(behind);
            if (e->kind != E_TARGET && !in) CHECK(e->kind == E_COPY ? wrote_gfx != PENDING && wrote_copy != PENDING : e->kind == E_MIRROR || (!wrote_gfx && !wrote_copy));
            switch (e->kind) {
            case E_BEGIN:
                CHECK(!in);
                in = 1, passes++, w = e->a[0], h = e->a[1], layers = e->a[2], slots = e->a[3], last_draw = -1, stored = 0;
                memset(to, 0, sizeof to);
                CHECK(w && h && layers && slots <= 8);
                break;
            case E_TARGET: {
                const View *v = &views[e->a[1]];
                Image *i = &images[v->image];
                CHECK(in && v->alive && i->alive && i->layout == (int)e->a[2]);
                CHECK(e->a[2] == VK_IMAGE_LAYOUT_GENERAL || (i->of >= 0 && rec[i->of].fb_learned));
                CHECK(at_level(i->w, v->level) >= w || i->blocks);
                CHECK(v->n >= layers);
                to[e->a[0]] = e->a[1], kept[e->a[0]] = (int)e->a[3];
                if (!e->a[3]) CHECK(i->of < 0 && i->format == VK_EXEC_NULL_ATTACH_FMT && vk_caps.null_attach && e->a[0] < slots);
                break;
            }
            case E_END:
                CHECK(in);
                in = 0, wrote_gfx = PENDING;
                for (int s = 0; s < 9; s++)
                    if (to[s] && kept[s]) gpu_drew(&views[to[s]]);
                break;
            case E_DRAW: {
                int n = (int)e->a[0];
                CHECK(in && n > last_op);
                if (ops[n].effect) effect++;
                drawn_ops++;
                if (last_draw >= 0) {   // the pass went on over all between
                    int crossed = 0;
                    for (int i = last_draw + 1; i < n; i++) {
                        CHECK(ops[i].op != OP_DISPATCH && ops[i].op != OP_COPY_B2B && ops[i].op != OP_COPY_B2T && ops[i].op != OP_CLEAR_BUF);
                        if (ops[i].op != OP_BARRIER) continue;
                        crossed = 1;
                        CHECK(ops[i].p.b.bits == 0x10 || ops[i].p.b.bits == 0x12);
                        CHECK(!stored);
                        for (int s = 0; s < 8; s++)
                            if (to[s] && kept[s]) CHECK(images[views[to[s]].image].of >= 0);
                    }
                    merged_draws += (uint32_t)crossed;
                }
                if (!workers && last_draw < 0 && before >= 0 && before == last_op) {   // was a new pass needed?
                    int needed = old_stored || !(before % 11) || (ops[n].reads % 1024 == 0 && !(n & 7)) || vk_dump_armed;
                    int real = 0;
                    for (int s = 0; s < 9; s++)
                        if (to[s] && kept[s]) real = 1, needed |= images[views[to[s]].image].of < 0;
                    for (int i = before + 1; i < n; i++) needed |= ops[i].op == OP_SET_RT || (ops[i].op == OP_BARRIER && ops[i].p.b.bits != 0x10 && ops[i].p.b.bits != 0x12);
                    CHECK(needed || !real);
                }
                last_op = last_draw = before = n, stored |= e->a[1], old_stored = stored;
                if (vk_caps.null_attach) {
                    int above = 0;
                    for (int s = 7; s >= 0; s--) {
                        if (to[s] && kept[s]) above = 1;
                        else CHECK(!to[s] == !above);
                    }
                }
                for (int s = 0; s < 9; s++)
                    for (uint32_t l = 0; to[s] && kept[s] && l < layers; l++) {
                        const View *v = &views[to[s]];
                        uint64_t *x = &images[v->image].holds[v->level][v->first + l];
                        *x = mix(*x, (uint64_t)n);
                    }
                break;
            }
            case E_CLEAR_IN: {
                const View *v = &views[to[e->a[0]]];
                Image *i = &images[v->image];
                CHECK(in && to[e->a[0]] && kept[e->a[0]] && e->a[6] == layers);
                int64_t r[4] = {(int32_t)e->a[2], (int32_t)e->a[3], (int32_t)e->a[2] + (int64_t)e->a[4], (int32_t)e->a[3] + (int64_t)e->a[5]};
                CHECK(r[0] >= 0 && r[1] >= 0 && r[2] <= w && r[3] <= h);
                uint32_t W = at_level(i->w, v->level), H = at_level(i->h, v->level);
                if (i->blocks) W = (W + 3) / 4, H = (H + 3) / 4;
                uint32_t all = i->of >= 0 && !i->blocks ? rec[i->of].aspect : VK_IMAGE_ASPECT_COLOR_BIT;
                for (uint32_t l = 0; l < layers; l++) i->holds[v->level][v->first + l] = part_value(i->holds[v->level][v->first + l], W, H, r, e->a[1], all, e->v);
                clears_in++;
                break;
            }
            case E_CLEAR: {
                Image *i = &images[e->a[0]];
                CHECK(!in && i->alive && i->layout == VK_IMAGE_LAYOUT_GENERAL && !i->blocks && (i->of < 0 || rec[i->of].type != VK_IMAGE_TYPE_3D));
                int64_t r[4] = {0, 0, INT32_MAX, INT32_MAX};
                uint32_t all = i->of >= 0 ? rec[i->of].aspect : VK_IMAGE_ASPECT_COLOR_BIT;
                CHECK(e->a[3] + e->a[4] <= i->slices);
                uint32_t W = at_level(i->w, e->a[2]), H = at_level(i->h, e->a[2]);
                r[2] = W, r[3] = H;
                for (uint32_t l = 0; l < e->a[4]; l++) i->holds[e->a[2]][e->a[3] + l] = part_value(i->holds[e->a[2]][e->a[3] + l], W, H, r, e->a[1], all, e->v);
                wrote_gfx = PENDING, clears_alone++;
                break;
            }
            case E_COPY: {
                Image *a = &images[e->a[0]], *b = &images[e->a[4]];
                CHECK(!in && a->alive && b->alive && a->layout == VK_IMAGE_LAYOUT_GENERAL && b->layout == VK_IMAGE_LAYOUT_GENERAL);
                CHECK(e->a[2] + e->a[3] <= a->slices && e->a[6] + e->a[3] <= b->slices);
                for (uint32_t l = 0; l < e->a[3]; l++) b->holds[e->a[5]][e->a[6] + l] = a->holds[e->a[1]][e->a[2] + l];
                wrote_copy = PENDING, copies++;
                break;
            }
            case E_OP: {
                int n = (int)e->a[0];
                CHECK(!in && n > last_op);
                last_op = n, wrote_gfx = PENDING;
                if (e->a[1]) images[e->a[1]].holds[0][0] = mix(images[e->a[1]].holds[0][0], 9000 + (uint64_t)n);
                break;
            }
            case E_EFFECT: CHECK(!in && (int)e->a[0] > effect - 1); wrote_gfx = PENDING; break;
            default: CHECK(!in); wrote_gfx = PENDING; break;
            }
        }
        if (q == nqueue - 1 || !old) CHECK(!in);
    }
    CHECK(!wrote_gfx && !wrote_copy ? 1 : OF(queue[nqueue - 1])->n && OF(queue[nqueue - 1])->e[OF(queue[nqueue - 1])->n - 1].kind == E_MIRROR);
}

// ---- a submission
static uint8_t *memory;
static size_t used;
static op_hdr *record(uint32_t op, const void *payload, uint32_t size) {
    op_hdr *h = (op_hdr *)(void *)(memory + used);
    *h = (op_hdr){op, (uint32_t)sizeof *h + ((size + 7) & ~7u)};
    if (size) memcpy(h + 1, payload, size);
    used += h->size;
    return h;
}
// Ops [from, to) as a recording, some of them behind calls. Their memory comes first, so that calls lead back and forth.
static uint64_t recording_of(int from, int to, int depth, uint32_t *calls) {
    struct { int from, to; uint64_t h; } called[8];
    int n = 0, max = depth < 7 && to - from > 6 ? (int)rnd(4) : 0;
    for (int i = 0, at = from; i < max && at < to; i++) {
        int a = at + (int)rnd((uint32_t)(to - at)), b = a + (int)rnd((uint32_t)(to - a) + 1);
        called[n].from = a, called[n].to = b, called[n++].h = recording_of(a, b, depth + 1, calls);
        at = b;
        ++*calls;
    }
    op_hdr *first = record(OP_BEGIN, NULL, 0);
    for (int i = from, c = 0; i < to || c < n;) {
        if (c < n && called[c].from == i) {
            p_jump j = {called[c].h};
            record(OP_CALL, &j, sizeof j);
            i = called[c++].to;
            continue;
        }
        record(ops[i].op, &ops[i].p, ops[i].size);
        i++;
        if (!rnd(20)) { op_hdr *j = record(OP_JUMP, NULL, 8); record(OP_END, NULL, 0); *(uint64_t *)(void *)(j + 1) = (uint64_t)(uintptr_t)(memory + used); }
        if (!rnd(40)) record(OP_FENCE_SYNC, NULL, 8);
    }
    record(OP_END, NULL, 0);
    return (uint64_t)(uintptr_t)first;
}

// Numbers the ops of a recording as the replay does: all it hands out, or with "old" all but the ends.
static void number(uint64_t handle, uint32_t *pos, uint32_t *n) {
    for (const op_hdr *h = nvn_op_first(handle); h->op != OP_END;) {
        int leads = h->op == OP_BEGIN || h->op == OP_CALL || h->op == OP_JUMP;
        const p_jump *to = nvn_op_payload(h);
        if (!leads || old) ++*pos;
        if (!leads && h->op != OP_FENCE_SYNC) pos_of[*n] = *pos, op_at[*pos] = (*n)++;
        if (h->op == OP_CALL) number(to->target, pos, n);
        h = h->op == OP_JUMP ? nvn_op_first(to->target) : nvn_op_next(h);
    }
}

static void one(void) {
    sub++;
    done_fence = sub > 2 ? sub - 2 : 0;
    for (int i = 0, n = ncallbacks; i < n; i++) callbacks[i].fn(callbacks[i].arg);
    ncallbacks = 0;
    CHECK(!live_buffers);
    if (rnd(3)) gfx_counters.frames++;
    // Between submissions textures go, the grade comes and goes, targets are learned.
    for (int i = 0; i < TEXTURES; i++) {
        if (is_there[i] && !rnd(i >= 14 && i <= 16 ? 4 : 40)) {
            rec[i].gone = 1;
            vk_exec_bc_gone(rec[i].image);
            image_gone(rec[i].image);
            is_there[i] = 0;
            for (int l = 0; l < LEVELS; l++)
                for (int s = 0; s < SLICES; s++) holds[i][l][s] = fresh(i, l, s);
        }
        made_at[i] = UINT32_MAX;
    }
    if (!rnd(5)) alias_on = !alias_on;
    alias_want = alias_on;
    last_rt = G.rt;

    nops = 0;
    int n = rnd(30) ? (int)rnd(rnd(3) ? 60 : OPS - 8) : 0;
    int calm = !rnd(4);   // a run of draws like the game's own large passes
    int asks = !rnd(30);  // conditions one after the other
    if (n > 4 && alias_on && !rnd(4)) {   // the last frame's stand-in is cleared once more, and a scene starts
        for (int i = 0; i < 2; i++) {
            p_set_rt r;
            memset(&r, 0, sizeof r);
            r.n = 1, r.color[0] = &tex[i ? 0 : 5];
            add(OP_SET_RT, &r, sizeof r);
            ADD_OP(OP_CLEAR_COLOR, (p_clear_color){0, 0xf, {some(), some(), some(), some()}});
        }
    }
    while (nops < n) {
        if (calm && rnd(8)) ADD_OP(OP_DRAW, (p_draw){4, nops, 3, 0, 1});
        else if (asks && rnd(8)) ADD_OP(OP_RENDER_COND, (p_render_cond){0, 0, 0x900 + rnd(3)});
        else random_op();
    }
    read_ops();
    used = 0;
    uint64_t handles[5];
    int nh = 0;
    uint32_t calls = 0;
    for (int at = 0; n && nh < 5 && (at < nops || !nh);) {
        int to = nh == 4 ? nops : at + (int)rnd((uint32_t)(nops - at) + 1);
        handles[nh++] = recording_of(at, to, 0, &calls);
        at = to;
    }
    CHECK(used < 64u << 20);
    uint32_t positions = 0, numbered = 0;
    for (int i = 0; i < nh; i++) number(handles[i], &positions, &numbered);
    CHECK((int)numbered == nops);

    vk_dump_armed = !workers && !rnd(8);
    vk_dlaa_fg_on = !rnd(3), ends_told = 0;
    nqueue = parts = chunks_out = untracked = mirrors = usnap = mirror_ended = usnap_ended = ub_waiting = 0;
    parts_seen = last_mark = 0, others_left = 30;
    entered = 0, draws_in_part = 0, part_since = GET(now_ns);
    int effects_before = effects_due, copies_now = dump_copies, passes_now = dump_passes;
    uint32_t gpu_passes = passes;
    in_stream = new_commands();
    VkExecFrame before = vk_exec_frame;
    recording_now = 1;
    int recorded = vk_exec_record(in_stream, handles, nh, sub);
    recording_now = 0;
    OF(in_stream)->open = 0;
    CHECK((recorded == 0) == (OF(in_stream)->n == 0));
    CHECK(mirrors == (nh > 0) && usnap == mirrors && mirror_ended == mirrors && usnap_ended == mirrors);
    CHECK(ends_told == vk_dlaa_fg_on);
    CHECK(entered >= calls + (uint32_t)nh && !ub_waiting);
    to_queue(in_stream);
    gpu();
    while (ngoing) image_gone(going[--ngoing]);
    int due = 0, copied = 0, seen = 0;
    for (int i = 0; i < nops; i++) {
        const Op *o = &ops[i];
        int counts = is_draw(o->op) || o->op == OP_DISPATCH || o->op == OP_UPDATE_UB || o->op == OP_COPY_B2B || o->op == OP_COPY_B2T || o->op == OP_CLEAR_BUF;
        CHECK(o->played == counts);
        due += o->effect, copied += o->op == OP_COPY_B2B || o->op == OP_COPY_B2T, seen += is_draw(o->op);
    }
    CHECK(others_run == others_due && alias_on == alias_want);
    CHECK(effects_due == effects_before + due && effects_run == effects_due && stream_seen == scene_seen);
    CHECK(vk_exec_frame.draws_seen - before.draws_seen == (uint64_t)seen && vk_exec_frame.copies - before.copies == (uint64_t)copied);
    CHECK(vk_exec_frame.passes - before.passes == passes - gpu_passes);
    if (vk_dump_armed) CHECK(dump_copies - copies_now == copied && dump_passes - passes_now == (int)(passes - gpu_passes));
    for (int t = 0; t <= TEXTURES; t++) {
        const Image *i = t == TEXTURES ? &images[alias_image] : is_there[t] ? IMAGE(rec[t].image) : NULL;
        if (!i) continue;
        CHECK(i->layout == VK_IMAGE_LAYOUT_GENERAL);
        for (uint32_t l = 0; l < i->levels; l++)
            for (uint32_t s = 0; s < i->slices; s++)
                if (t == TEXTURES || rec[t].type != VK_IMAGE_TYPE_3D || s < at_level(i->slices, l)) {
                    if (i->holds[l][s] != holds[t][l][s]) printf("texture %d level %u slice %u\n", t, l, s);
                    CHECK(i->holds[l][s] == holds[t][l][s]);
                }
    }
    if (trace) printf("%u %016llx\n", sub, (unsigned long long)traced);
    for (int i = 0; i < nqueue; i++) {
        Commands *c = OF(queue[i]);
        if (c->id) continue;   // a thread's: it uses it again
        free(c->e), free(c);
        OF(queue[i]) = NULL;
    }
    // Old images of the frame history go with their names.
    if (nimages > 60000 || nviews > 60000) CHECK(!"the tables are full: fewer submissions");
}

int main(int argc, char **argv) {
    workers = argc > 1 ? atoi(argv[1]) : 0;
    int n = argc > 2 ? atoi(argv[2]) : 600;
    for (int i = 3; i < argc; i++) old |= !strcmp(argv[i], "old"), trace |= !strcmp(argv[i], "trace"), trace += !strcmp(argv[i], "all");
    icon_wait = workers != 1, vk_caps.null_attach = workers != 1;
    memory = malloc(80u << 20);
    for (int t = 0; t < TEXTURES; t++) {
        const Kind *k = &kinds[t];
        tex[t].d.format = k->format, tex[t].d.target = k->target, tex[t].d.width = k->w, tex[t].d.height = k->h, tex[t].d.depth = k->d, tex[t].d.levels = k->levels;
        tex[t].mem = t == 18 ? NULL : (uint8_t *)(uintptr_t)(0x1000 * (t + 1));
        for (int l = 0; l < LEVELS; l++)
            for (int s = 0; s < SLICES; s++) holds[t][l][s] = fresh(t, l, s);
    }
    alias_image = new_image(-1, 64, 64, 1, 1);
    images[alias_image].layout = VK_IMAGE_LAYOUT_GENERAL;
    holds[TEXTURES][0][0] = images[alias_image].holds[0][0];
    for (int i = 0; i < n; i++) one();
    if (!trace) printf("%d submissions, %u draws, %u passes, %u draws over a merged barrier, %u and %u clears, %u copies, %d effects, %u of %u targets recent, stand-in: %d draws, %d and %d ends\n", n,
           drawn_ops, passes, merged_draws, clears_alone, clears_in, copies, effects_run, said_recent, asked_recent, tonemaps, resets, resets_early);
    return 0;
}
