// Runs runtime/vk_texmove.c and vk_texfirst.c on random textures against a pretended GPU that carries out each command as
// it is recorded: what an image holds is compared with what the storage, or the image it came from, says it should. A GPU
// that does one thing after the other needs no barrier, so tests/hazards.h checks those: the game uses every image and its
// storage right before and right after each operation, with no barrier of its own towards ours.
// clang <a runtime file's flags> tests/texmove_test.c runtime/{vk_texmove,vk_texfirst,vk_texcopy,nvn_tex,tex_deswizzle}.c
#include "vk_texfirst.h"
#include "cfg.h"
#include "gfx.h"
#include "host.h"
#include "nvn_api.h"
#include "nvn_tex.h"
#include "vk_ahead.h"
#include "vk_exec.h"
#include "vk_rec.h"
#include "vk_teximage.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int round_;
static void wrong(int line, const char *what) { printf("round %d line %d: %s\n", round_, line, what); fflush(stdout); _Exit(1); }
#define CHECK(c) ((void)((c) || (wrong(__LINE__, #c), 0)))
#include "hazards.h"
void rt_fatal(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); puts(" (fatal)"); fflush(stdout); _Exit(2); }
void rt_log(const char *f, ...) { (void)f; }
void vkx_log(volatile int32_t *n, const char *f, ...) { (void)n, (void)f; }
const char *cfg_get(const char *n) { (void)n; return NULL; }
int cfg_bool(const char *n) { (void)n; return 1; }
int cfg_int(const char *n) { (void)n; return 0; }
uint64_t perf_begin(void) { return 0; }
void perf_end(int k, uint64_t t) { (void)k, (void)t; }
uint64_t kern_now_ns(void) { return 0; }
VkCtx *vk_ctx(void) { static VkCtx c; return &c; }
VkAheadGuards vk_ahead_g;
int vk_ahead_on;
void vk_ahead_read(uint64_t a, uint64_t n, int use, uint64_t v) { (void)a, (void)n, (void)use, (void)v; }

static uint64_t x = 88172645463325252ull;
static uint32_t rnd(uint32_t n) { x ^= x << 13, x ^= x >> 7, x ^= x << 17; return (uint32_t)(x >> 24) % n; }
static uint32_t half(uint32_t v, uint32_t by) { v >>= by; return v ? v : 1; }
static uint32_t up(uint32_t a, uint32_t b) { return (a + b - 1) / b; }

// ---- memory
enum { ROOM = 1 << 18, TEXTURES = 6 };
static _Alignas(4096) uint8_t store[ROOM * TEXTURES];    // the pool; the storage of texture i begins at i * ROOM
static int pool_there, gpu_astc, no_scratch, takes_none, cpu_only;       // the setting

// A buffer as the GPU has it, and as the CPU maps it; only a flush and an invalidate bring one to the other.
typedef struct { uint8_t *gpu, *map; uint64_t size; int kept, back; } Buf;   // kept: the caller frees it; back: written for the CPU
static Buf pool = {store, NULL, sizeof store, 1, 0}, *all[64];
static int nall, live, batch, inlined, flushed, invalidated;
static Buf *buffer(uint64_t size, int mapped, int kept) {
    Buf *b = calloc(1, sizeof *b);
    *b = (Buf){malloc(size), mapped ? malloc(size) : NULL, size, kept, 0};
    memset(b->gpu, 0xdd, size), live++;
    if (mapped) memset(b->map, 0xcc, size);
    if (!kept) CHECK(nall < 64), all[nall++] = b;
    return b;
}
static void gone(Buf *b) { free(b->gpu), free(b->map), free(b), live--; }
VkResult vk_scratch_buffer(VkDeviceSize n, VkBuffer *b, VmaAllocation *a) {
    if (no_scratch && rnd(2)) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    Buf *o = buffer(n, 0, 1);
    *b = (VkBuffer)o, *a = (VmaAllocation)o;
    return VK_SUCCESS;
}
void vk_defer_buffer(VkBuffer b, VmaAllocation a) { CHECK((void *)b == (void *)a && nall < 64); all[nall++] = (Buf *)b; }
void *vk_staging(VkDeviceSize n, VkBuffer *b, VmaAllocation *a) {
    CHECK(a || batch);
    Buf *o = buffer(n, 1, a != NULL);
    *b = (VkBuffer)o;
    if (a) *a = (VmaAllocation)o;
    return o->map;
}
VkBuffer vk_exec_inline_buffer(VkDeviceSize n) { return no_scratch && rnd(2) ? VK_NULL_HANDLE : (VkBuffer)buffer(n, 0, 0); }
void vmaDestroyBuffer(VmaAllocator v, VkBuffer b, VmaAllocation a) { (void)v; CHECK((void *)b == (void *)a && ((Buf *)b)->kept); gone((Buf *)b); }
VkResult vmaFlushAllocation(VmaAllocator v, VmaAllocation a, VkDeviceSize at, VkDeviceSize n) {
    Buf *b = (Buf *)a;
    (void)v;
    CHECK(!at && n == VK_WHOLE_SIZE);
    memcpy(b->gpu, b->map, b->size), flushed++;
    return VK_SUCCESS;
}
VkResult vmaInvalidateAllocation(VmaAllocator v, VmaAllocation a, VkDeviceSize at, VkDeviceSize n) {
    Buf *b = (Buf *)a;
    (void)v;
    CHECK(!at && n == VK_WHOLE_SIZE);
    memcpy(b->map, b->gpu, b->size), invalidated++;
    return VK_SUCCESS;
}
int vk_mem_resolve(uint64_t addr, uint64_t size, VkMemSpan *o) {
    uint64_t at = addr - (uintptr_t)store;
    if (!pool_there || at >= sizeof store || sizeof store - at < size) return 0;
    *o = (VkMemSpan){.buffer = (VkBuffer)&pool, .offset = at, .avail = sizeof store - at};
    return 1;
}
int vk_mem_span_live(const VkMemSpan *s) { return s->buffer == (VkBuffer)&pool; }

// ---- images: tight blocks, level by level, layer by layer (or slice)
typedef struct { VkTexImage pub; tex_t t; TexVkFormat f; VkcForm form; uint8_t *is; const uint8_t *lies; uint64_t size, span; int laid; } Img;   // lies .. span: its memory
static Img img[TEXTURES];
static VktTex tex(Img *i) { return (VktTex){&i->pub, &i->t, &i->f}; }
static uint32_t slices(const Img *i, uint32_t level) { return i->pub.type == VK_IMAGE_TYPE_3D ? half(i->pub.depth, level) : i->pub.layers; }
static uint64_t row_of(const Img *i, uint32_t level) { return (uint64_t)up(half(i->pub.width, level), i->form.image.bw) * i->form.image.bytes; }
static uint32_t rows_of(const Img *i, uint32_t level) { return up(half(i->pub.height, level), i->form.image.bh); }
static uint8_t *level_of(const Img *i, uint32_t level) {
    uint8_t *p = i->is;
    for (uint32_t l = 0; l < level; l++) p += row_of(i, l) * rows_of(i, l) * slices(i, l);
    return p;
}
static void touch(Img *i, int write) { hz_use(i->lies, i->span, VK_PIPELINE_STAGE_2_COPY_BIT, write ? VK_ACCESS_2_TRANSFER_WRITE_BIT : VK_ACCESS_2_TRANSFER_READ_BIT, write ? HZ_WRITE : 0); }

static void copy(Buf *b, Img *i, uint32_t n, const VkBufferImageCopy *g, int in) {
    CHECK(i->laid && (batch || inlined));
    if (in && b->map && !b->kept) memcpy(b->gpu, b->map, b->size);      // the batch flushes its own
    touch(i, in);
    for (; n--; g++) {
        uint32_t level = g->imageSubresource.mipLevel, bw = i->form.image.bw, bh = i->form.image.bh, c = i->form.image.bytes, deep = i->pub.type == VK_IMAGE_TYPE_3D;
        uint32_t w = up(g->imageExtent.width, bw), h = up(g->imageExtent.height, bh), k = deep ? g->imageExtent.depth : g->imageSubresource.layerCount;
        uint32_t first = deep ? (uint32_t)g->imageOffset.z : g->imageSubresource.baseArrayLayer;
        uint64_t len = up(g->bufferRowLength ? g->bufferRowLength : g->imageExtent.width, bw) * (uint64_t)c, high = up(g->bufferImageHeight ? g->bufferImageHeight : g->imageExtent.height, bh);
        CHECK(g->imageSubresource.aspectMask == i->pub.aspect && level < i->pub.levels && first + k <= slices(i, level) && w && h && k);
        CHECK(g->imageOffset.x + g->imageExtent.width <= half(i->pub.width, level) && g->imageOffset.y + g->imageExtent.height <= half(i->pub.height, level));
        uint64_t bytes = ((k - 1) * high + h - 1) * len + (uint64_t)w * c, row = row_of(i, level);
        CHECK(g->bufferOffset + bytes <= b->size);
        hz_use(b->gpu + g->bufferOffset, bytes, VK_PIPELINE_STAGE_2_COPY_BIT, in ? VK_ACCESS_2_TRANSFER_READ_BIT : VK_ACCESS_2_TRANSFER_WRITE_BIT, in ? 0 : HZ_WRITE | (b->back ? HZ_HOST : 0));
        for (uint32_t z = 0; z < k; z++)
            for (uint32_t y = 0; y < h; y++) {
                uint8_t *p = level_of(i, level) + ((uint64_t)(first + z) * rows_of(i, level) + (uint32_t)g->imageOffset.y / bh + y) * row + (uint32_t)g->imageOffset.x / bw * c;
                uint8_t *q = b->gpu + g->bufferOffset + (z * high + y) * len;
                memcpy(in ? p : q, in ? q : p, (size_t)w * c);
            }
    }
}
void vkCmdCopyBufferToImage(VkCommandBuffer cb, VkBuffer b, VkImage i, VkImageLayout l, uint32_t n, const VkBufferImageCopy *g) { CHECK(cb && l == VK_IMAGE_LAYOUT_GENERAL && n); copy((Buf *)b, (Img *)i, n, g, 1); }
void vkCmdCopyImageToBuffer(VkCommandBuffer cb, VkImage i, VkImageLayout l, VkBuffer b, uint32_t n, const VkBufferImageCopy *g) {
    CHECK(cb && l == VK_IMAGE_LAYOUT_GENERAL && n);
    ((Buf *)b)->back = ((Buf *)b)->map != NULL;
    copy((Buf *)b, (Img *)i, n, g, 0);
}
static void trash(Img *i) {     // a write to an image changes what others on the same memory show
    for (int k = 0; k < TEXTURES; k++) if (&img[k] != i && img[k].is && img[k].lies < i->lies + i->span && i->lies < img[k].lies + img[k].span) memset(img[k].is, 0x99, img[k].size);
}
static uint32_t clears;
static void clear(Img *i, const VkImageSubresourceRange *r) {
    CHECK(i->laid && r->aspectMask == i->pub.aspect && !r->baseMipLevel && !r->baseArrayLayer && r->levelCount == i->pub.levels && r->layerCount == i->pub.layers);
    hz_use(i->lies, i->span, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, HZ_WRITE);
    trash(i), memset(i->is, 0, i->size), clears++;
}
void vkCmdClearColorImage(VkCommandBuffer cb, VkImage i, VkImageLayout l, const VkClearColorValue *v, uint32_t n, const VkImageSubresourceRange *r) {
    CHECK(cb && l == VK_IMAGE_LAYOUT_GENERAL && n == 1 && !v->uint32[0] && !v->uint32[3] && !((Img *)i)->f.depth && ((Img *)i)->form.image.bw == 1);
    clear((Img *)i, r);
}
void vkCmdClearDepthStencilImage(VkCommandBuffer cb, VkImage i, VkImageLayout l, const VkClearDepthStencilValue *v, uint32_t n, const VkImageSubresourceRange *r) {
    CHECK(cb && l == VK_IMAGE_LAYOUT_GENERAL && n == 1 && !v->depth && !v->stencil && ((Img *)i)->f.depth);
    clear((Img *)i, r);
}
void vkCmdPipelineBarrier2(VkCommandBuffer cb, const VkDependencyInfo *d) {
    CHECK(cb && (batch || inlined) && d->memoryBarrierCount + d->imageMemoryBarrierCount == 1);
    if (d->memoryBarrierCount) { hz_barrier(d->pMemoryBarriers); return; }
    const VkImageMemoryBarrier2 *b = d->pImageMemoryBarriers;
    Img *i = (Img *)b->image;
    CHECK(b->oldLayout == VK_IMAGE_LAYOUT_UNDEFINED && b->newLayout == VK_IMAGE_LAYOUT_GENERAL && !i->laid);
    CHECK(b->subresourceRange.levelCount == i->pub.levels && b->subresourceRange.layerCount == i->pub.layers && b->subresourceRange.aspectMask == i->pub.aspect);
    hz_layout(b, i->lies, i->span);
    i->laid = 1, trash(i), memset(i->is, 0x77, i->size);
}
void vkGetImageMemoryRequirements(VkDevice d, VkImage i, VkMemoryRequirements *r) { (void)d; *r = (VkMemoryRequirements){.size = ((Img *)i)->span}; }

// ---- the batch, the replay and the two decoders
static uint32_t flushes;
VkCommandBuffer vk_upload_begin(void) { CHECK(!batch && !inlined); batch = 1; return (VkCommandBuffer)1; }
void vk_upload_end(void) { CHECK(batch); batch = 0; }
VkDeviceSize vk_upload_held(void) { return rnd(3) ? 0 : 1ull << 30; }
uint64_t vk_upload_flush(int wait) { CHECK(!wait && !batch); flushes++; return 0; }
static int recording, zeroes;
uint32_t vk_exec_replay_pos(void) { return recording ? 5 : UINT32_MAX; }
VkCommandBuffer vk_exec_inline_begin(int *again) { *again = 7; CHECK(!batch); inlined = recording; return recording ? (VkCommandBuffer)2 : VK_NULL_HANDLE; }
void vk_exec_inline_end(int again) { CHECK(again == 7 && inlined); inlined = 0; }
int vk_fix_zero(void) { return zeroes; }
int vkx_block_format(VkFormat f) { return f == VK_FORMAT_BC1_RGBA_UNORM_BLOCK; }
int vk_deswz_mode(void) { return cpu_only ? VK_DESWZ_CPU : VK_DESWZ_GPU; }
int vk_deswz_fits(VkDeviceSize at, VkDeviceSize size, const VkDeswzRegion *g, int n, VkDeviceSize most) { (void)at, (void)size, (void)g, (void)n; CHECK(most >= 32 << 20); return 1; }
static uint32_t dispatched, decoded;
int vk_deswz_record(VkCommandBuffer cb, VkBuffer src, VkDeviceSize at, VkDeviceSize size, VkBuffer dst, VkDeviceSize room, const VkDeswzRegion *g, int n) {
    CHECK(cb && batch && src == (VkBuffer)&pool);
    if (takes_none) return 0;
    const Img *i = &img[at / ROOM];
    CHECK(at == (uint64_t)(i->t.mem - store) && size == i->t.L.size);
    hz_use(store + at, size, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT, 0);
    for (; n--; g++) {
        uint32_t layer = (uint32_t)(g->src / i->t.L.layer_size), level = 0;     // which part it is, by where it begins
        while (layer * i->t.L.layer_size + nvn_tex_level_offset(&i->t.d, level) != g->src) CHECK(++level < (uint32_t)i->t.d.levels);
        uint64_t bytes = 16ull * g->pitch16 * g->rows * g->slices;
        CHECK(g->dst + bytes <= room);
        hz_use(((Buf *)dst)->gpu + g->dst, bytes, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, HZ_WRITE);
        CHECK(!nvn_deswizzle(&i->t.d, level, layer, store + at, ((Buf *)dst)->gpu + g->dst, 16 * g->pitch16));
    }
    dispatched++;
    return 1;
}
// Not ASTC, but texels that depend on their block and place.
void astc_decode_ldr_mt(const uint8_t *b, uint32_t w, uint32_t h, uint32_t bw, uint32_t bh, bool srgb, uint8_t *out) {
    uint32_t per = up(w, bw);
    for (uint32_t y = 0; y < h; y++)
        for (uint32_t c = 0; c < w; c++) {
            const uint8_t *k = b + (y / bh * per + c / bw) * 16;
            uint8_t v[4] = {k[0], k[y % bh], k[c % bw], (uint8_t)(k[15] + srgb)};
            memcpy(out + (y * w + c) * 4, v, 4);
        }
}
int vk_astc_gpu(void) { return gpu_astc; }
int vk_astc_record(VkCommandBuffer cb, VkBuffer src, VkDeviceSize size, const VkAstcRegion *g, int n, uint32_t bw, uint32_t bh, int srgb, int bc, VkImage image, VkImageAspectFlags aspect, VkBuffer back) {
    Img *i = (Img *)image;
    Buf *b = (Buf *)src;
    CHECK(cb && batch && i->laid && bw == i->f.astc_bw && bh == i->f.astc_bh && !bc && aspect == VK_IMAGE_ASPECT_COLOR_BIT && !back && size == b->size);
    if (takes_none) return 0;
    if (b->map && !b->kept) memcpy(b->gpu, b->map, b->size);
    hz_use(b->gpu, size, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT, 0);
    for (; n--; g++) {
        uint32_t per = up(g->w, bw), k = per * up(g->h, bh) * 16;
        CHECK(g->src + (uint64_t)k * g->slices <= size);
        uint8_t *px = malloc((size_t)g->w * g->h * 4);
        for (uint32_t z = 0; z < g->slices; z++) {
            astc_decode_ldr_mt(b->gpu + g->src + z * k, g->w, g->h, bw, bh, srgb, px);
            for (uint32_t y = 0; y < g->h; y++)
                memcpy(level_of(i, g->level) + ((uint64_t)(g->layer + (uint32_t)g->offset.z + z) * rows_of(i, g->level) + (uint32_t)g->offset.y + y) * row_of(i, g->level) + g->offset.x * 4, px + y * g->w * 4, g->w * 4);
        }
        free(px);
    }
    touch(i, 1), decoded++;     // by a copy, all at once
    return 1;
}

// ---- textures
static const struct { int fmt; TexVkFormat f; } kinds[] = {
    {0x25, {.vk = VK_FORMAT_R8G8B8A8_UNORM, .ideal = VK_FORMAT_R8G8B8A8_UNORM}},
    {0x42, {.vk = VK_FORMAT_BC1_RGBA_UNORM_BLOCK, .ideal = VK_FORMAT_BC1_RGBA_UNORM_BLOCK}},
    {0x19, {.vk = VK_FORMAT_R8G8B8A8_UNORM, .ideal = VK_FORMAT_R8G8B8_UNORM, .expand_rgb = 1}},
    {0x79, {.vk = VK_FORMAT_R8G8B8A8_UNORM, .ideal = VK_FORMAT_ASTC_4x4_UNORM_BLOCK}},
    {0x32, {.vk = VK_FORMAT_D16_UNORM, .ideal = VK_FORMAT_D16_UNORM, .depth = 1}},
};
static void take_away(Img *i) { free(i->is); memset(i, 0, sizeof *i); }
static Img *make(int slot, int kind, const Img *like) {
    static const uint32_t sides[] = {1, 5, 16, 33, 64, 70};
    Img *i = &img[slot];
    take_away(i);
    nvn_texdesc *d = &i->t.d;
    i->t.mem = store + slot * ROOM;
    i->f = kinds[kind].f;
    if (like) *d = like->t.d, nvn_tex_layout(d, &i->t.L);
    while (!like) {
        memset(d, 0, sizeof *d);
        d->format = kinds[kind].fmt, d->target = (int[]){1, 1, 2, 4}[rnd(kind == 4 ? 2 : 4)];
        d->width = sides[rnd(6)], d->height = sides[rnd(6)], d->depth = d->target == 1 ? 1 : 1 + rnd(5), d->levels = 1 + rnd(4);
        uint32_t most = 1;
        for (uint32_t m = d->width > d->height ? d->width : d->height; m > 1; m >>= 1) most++;
        if ((uint32_t)d->levels > most) d->levels = (int)most;
        if (d->target == 1 && !rnd(3)) {
            int bw, bytes = nvn_fmt_bpb(d->format, &bw, NULL);
            d->flags = NVN_TEXTURE_FLAGS_LINEAR, d->levels = 1, d->stride = up(d->width, (uint32_t)bw) * (uint32_t)bytes;
            d->stride = up(d->stride, 48) * 48;
        }
        nvn_tex_layout(d, &i->t.L);
        if (i->t.L.size && i->t.L.size <= ROOM) break;
    }
    if (kind == 3) nvn_fmt_bpb(d->format, &(int){0}, &(int){0}), i->f.astc_bw = i->f.astc_bh = 4;
    CHECK(vkc_form(d->format, &i->f, &i->form));
    int deep = d->target == 2;
    i->pub = (VkTexImage){.image = (VkImage)i, .format = i->f.vk, .type = deep ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D, .aspect = kind == 4 ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT,
                          .width = d->width, .height = d->height, .depth = deep ? d->depth : 1, .levels = (uint32_t)d->levels, .layers = d->target == 4 ? d->depth : 1,
                          .samples = 1, .addr = (uintptr_t)i->t.mem, .mirrored = (uint8_t)rnd(2)};
    CHECK(deep || i->pub.layers == (i->t.L.layers ? i->t.L.layers : 1));
    for (uint32_t l = 0; l < i->pub.levels; l++) i->size += row_of(i, l) * rows_of(i, l) * slices(i, l);
    i->is = malloc(i->size), i->span = i->size;
    i->lies = (const uint8_t *)((1ull << 45) + ((uint64_t)slot << 32));    // memory of its own; never read
    return i;
}
static void random_texels(Img *i) { for (uint64_t k = 0; k < i->size; k++) i->is[k] = (uint8_t)rnd(256); }

// The game's work around an operation, on the image and on the storage.
static void game(void) {
    for (int k = 0; k < TEXTURES; k++) {
        if (!img[k].is) continue;
        if (img[k].laid) hz_use(img[k].lies, img[k].span, HZ_ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, HZ_WRITE | HZ_GAME);
        hz_use(img[k].t.mem, img[k].t.L.size, HZ_ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, HZ_WRITE | HZ_GAME);
    }
}
// Behind a read its next command buffer, which begins with a full barrier (exec_test.c); what we wrote does without.
static void game_next(void) {
    hz_barrier(&(VkMemoryBarrier2){.srcStageMask = HZ_ALL, .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT, .dstStageMask = HZ_ALL, .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT});
    game();
}
static void done(void) {
    hz_host();
    while (nall) gone(all[--nall]);
}

static void check_level(const Img *i, uint32_t level, uint32_t layer) {
    static uint8_t rows[ROOM], as_image[8 * ROOM];
    const nvn_texdesc *d = &i->t.d;
    uint32_t w = half(d->width, level), h = half(d->height, level), row = up(w, i->form.store.bw) * i->form.store.bytes, n = up(h, i->form.store.bh);
    uint32_t deep = i->pub.type == VK_IMAGE_TYPE_3D ? slices(i, level) : 1;
    CHECK(!nvn_deswizzle(d, level, layer, i->t.mem, rows, row));
    uint64_t to = row_of(i, level) * rows_of(i, level);
    for (uint32_t z = 0; z < deep; z++)
        if (i->form.decoded) astc_decode_ldr_mt(rows + z * row * n, w, h, i->f.astc_bw, i->f.astc_bh, 0, as_image + z * to);
        else vkc_to_image(&i->form, as_image + z * to, rows + z * row * n, row, row, n);
    CHECK(!memcmp(as_image, level_of(i, level) + layer * to, to * deep));
}

static void fills(void) {
    Img *i = make(0, (int)rnd(5), NULL);
    VktTex t = tex(i);
    int again = (int)rnd(2);
    i->laid = 1, random_texels(i);
    vk_ahead_g.deswz = (uint8_t)rnd(2), vk_ahead_on = (int)rnd(2);
    game();
    vkt_fill(&t, again);
    game(), done();
    if (!takes_none || !(i->form.decoded && gpu_astc))
        for (uint32_t l = 0; l < i->pub.levels; l++) for (uint32_t k = 0; k < i->pub.layers; k++) check_level(i, l, k);
}

static void boxes(void) {
    static uint8_t rows[4 * ROOM], out[4 * ROOM];
    Img *i = make(0, (int)rnd(5), NULL);
    VktTex t = tex(i);
    int bw, bh, bytes = nvn_fmt_bpb(i->t.d.format, &bw, &bh), deep = i->pub.type == VK_IMAGE_TYPE_3D;
    uint32_t level = rnd(i->pub.levels), w = half(i->pub.width, level), h = half(i->pub.height, level), n = slices(i, level), z = rnd(n);
    view_t v = {.set_levels = 1, .base_level = (uint8_t)level};
    NVNcopyRegion r = {.xoffset = (int)(rnd(up(w, (uint32_t)bw)) * (uint32_t)bw), .yoffset = (int)(rnd(up(h, (uint32_t)bh)) * (uint32_t)bh), .zoffset = (int)z};
    r.width = 1 + (int)rnd(w - (uint32_t)r.xoffset), r.height = 1 + (int)rnd(h - (uint32_t)r.yoffset), r.depth = 1 + (int)rnd(n - z);
    VkcBox b;
    CHECK(vkc_box(&i->t.d, &v, &r, 0, 0, &b) && b.deep == deep);
    CHECK(b.img * b.n <= sizeof rows && bytes);
    i->laid = 1, random_texels(i);
    if (rnd(4)) {
        VkTexWrite c;
        for (uint64_t k = 0; k < b.img * b.n; k++) rows[k] = (uint8_t)rnd(256);
        CHECK(vkt_write_plan(&t, &b, &c));
        vkt_write_stage(&c, rows);
        game();
        vkt_write_record(&i->pub, &c);
        if (!i->form.decoded && rnd(2)) game();
        else if (!i->form.decoded) goto read;           // what is written is read back at once
        game(), done();
        vmaDestroyBuffer(vk_ctx()->vma, c.buf, c.mem);
        if (!i->form.decoded || takes_none) return;
        uint64_t row = row_of(i, level), to = (uint64_t)b.w * b.h * 4;
        for (uint32_t k = 0; k < b.n; k++) {
            astc_decode_ldr_mt(rows + k * b.img, b.w, b.h, 4, 4, 0, out);
            for (uint32_t y = 0; y < b.h; y++) CHECK(!memcmp(out + y * b.w * 4, level_of(i, level) + ((uint64_t)(z + k) * h + b.y + y) * row + b.x * 4, to / b.h));
        }
        return;
    read:;
        VktRead a;
        CHECK(vkt_read_record(&t, &b, &a));
        game_next(), done();
        memset(out, 0xee, b.img * b.n + 1);
        vkt_read_rows(&a, out);
        CHECK(!memcmp(out, rows, b.img * b.n) && out[b.img * b.n] == 0xee);
        vkt_read_free(&a), vmaDestroyBuffer(vk_ctx()->vma, c.buf, c.mem);
        return;
    }
    VktRead a;
    game();
    int got = vkt_read_record(&t, &b, &a);
    CHECK(got == !i->form.decoded);
    game_next(), done();
    if (!got) return;
    vkt_read_rows(&a, out);
    uint32_t pick = rnd(b.n), y = rnd(b.hb), c = i->form.image.bytes, s = i->form.store.bytes;
    CHECK(!memcmp(out + pick * b.img + y * b.row, level_of(i, level) + ((uint64_t)(z + pick) * rows_of(i, level) + b.yb + y) * row_of(i, level) + b.xb / s * c, s));
    vkt_read_free(&a);
}

static uint32_t taken, saved;
static void starts(void) {      // a new image: from another one, or from nothing
    int kind = (int)rnd(5);
    Img *from = make(1, kind, NULL), *i = make(0, kind, from);
    VktTex t = tex(i), f = tex(from);
    from->laid = 1, random_texels(from);
    if (rnd(2)) from->lies = i->lies;                   // on the same memory
    static uint8_t was[8 * ROOM];
    CHECK(from->size <= sizeof was);
    memcpy(was, from->is, from->size);
    recording = (int)rnd(4);
    game();
    if (vkf_take(&t, &f)) {
        CHECK(vkf_alike(&t, &f));
        game(), done();
        CHECK(!memcmp(was, i->is, i->size));
        taken++;
        return;
    }
    CHECK(!i->laid && (!recording || no_scratch || kind == 4));
    done(), recording = 0;
    // Images on the same memory that parts of the submission wrote
    int n = (int)rnd(4), kept = 0;
    static uint8_t want[4][8 * ROOM];
    VktTex before[4];
    i = make(0, (int)rnd(5), NULL), t = tex(i);
    i->pub.bound = n || rnd(2), zeroes = (int)rnd(2);
    if (i->pub.bound) i->lies = i->t.mem;
    i->span = i->pub.bound ? 3 * ROOM : i->size;        // over the next ones' too
    for (int k = 0; k < n; k++) {
        Img *o = make(1 + k, (int)rnd(4), NULL);        // the last may lie behind it
        o->lies = o->t.mem, o->pub.bound = 1, o->laid = 1, o->span = ROOM;
        random_texels(o), memcpy(want[k], o->is, o->size), before[k] = tex(o);
    }
    recording = i->pub.bound && !rnd(3);
    int inside = recording;
    game();
    kept = vkf_start(&t, before, n);
    game(), done();
    recording = 0;
    CHECK(i->laid && (!inside || !kept) && kept <= (n < 2 ? n : 2));
    if (!inside && !no_scratch) CHECK(kept == (n < 2 ? n : 2));
    if (!no_scratch && !inside) for (int k = 0; k < n; k++) CHECK(!memcmp(want[k], img[1 + k].is, img[1 + k].size));
    int zero = i->f.depth || (!i->pub.mirrored && !i->pub.bound && zeroes && i->form.image.bw == 1);
    if (!kept) for (uint64_t k = 0; k < i->size; k++) CHECK(i->is[k] == (zero ? 0 : 0x77));
    saved += (uint32_t)kept;
}

int main(int argc, char **argv) {
    int rounds = argc > 1 ? atoi(argv[1]) : 12000;
    for (size_t i = 0; i < sizeof store; i++) store[i] = (uint8_t)rnd(256);
    for (; round_ < rounds; round_++) {
        pool_there = rnd(4) > 0, gpu_astc = (int)rnd(2), no_scratch = !rnd(6), takes_none = !rnd(8), cpu_only = !rnd(6), recording = 0;
        for (int k = 0; k < TEXTURES; k++) take_away(&img[k]);
        switch (rnd(3)) {
        case 0: fills(); break;
        case 1: boxes(); break;
        default: starts();
        }
        CHECK(!live && !batch && !inlined && !nall);
    }
    CHECK(dispatched > 100 && decoded > 100 && taken > 100 && saved > 100 && clears > 100 && flushes > 100 && flushed > 100 && invalidated > 100);
    printf("ok: %d rounds, %u by the GPU, %u decoded, %u taken from another, %u saved, %llu pairs had their barrier\n", round_, dispatched, decoded, taken, saved, (unsigned long long)hz_checked);
    return 0;
}
