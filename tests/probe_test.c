// runtime/tex_probe.c, tex_probe_tiles.c and astc_probe.c without a GPU: the two probes run on a small model of the renderer
// made of plain memory, and have to pass. Then the model gets a fault at a time, and they have to find each of them.
// clang -std=gnu11 -Iruntime tests/probe_test.c runtime/tex_probe.c runtime/tex_probe_tiles.c runtime/astc_probe.c
//   runtime/probe_vk.c runtime/tex_deswizzle.c runtime/nvn_tex.c runtime/tex_astc.c
// "vkmem <fault>" and "astc <fault>" run one, with what the probe prints; 0 is no fault.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bc3_decode.h"
#include "host.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "tex.h"
#include "vk.h"

static int fault;
#define FAULTY(n) (fault == (n))
#define NEVER(what) (printf("the model has no %s\n", what), exit(9))

// ---- buffers and images are memory, commands happen at once
typedef struct { uint8_t *at; size_t size; int lent; } Buffer;
typedef struct { VkFormat format; uint32_t w[4], h[4]; int levels; uint8_t *at[4]; } Image;
static Buffer *buffer_of(VkBuffer b) { return (Buffer *)(uintptr_t)b; }
static Image *image_of(VkImage i) { return (Image *)(uintptr_t)i; }
static VkBuffer buffer_new(uint8_t *at, size_t size) {
    Buffer *b = calloc(1, sizeof *b);
    *b = (Buffer){at ? at : calloc(1, size), size, at != NULL};
    return (VkBuffer)(uintptr_t)b;
}
static uint8_t *place(VkBuffer b, VkDeviceSize at, VkDeviceSize n) {
    if (!b || at + n > buffer_of(b)->size) printf("a command leaves its buffer\n"), exit(8);
    return buffer_of(b)->at + at;
}
static int blocky(VkFormat f) { return f >= VK_FORMAT_BC1_RGB_UNORM_BLOCK && f <= VK_FORMAT_BC7_SRGB_BLOCK; }
static size_t image_row(const Image *i, int l) { return !blocky(i->format) ? i->w[l] * 4 : (i->w[l] + 3) / 4 * (i->format <= VK_FORMAT_BC1_RGBA_SRGB_BLOCK ? 8 : 16); }
static size_t image_rows(const Image *i, int l) { return blocky(i->format) ? (i->h[l] + 3) / 4 : i->h[l]; }
static VkImage image_new(VkFormat f, uint32_t w, uint32_t h, int levels) {
    Image *i = calloc(1, sizeof *i);
    i->format = f, i->levels = levels;
    for (int l = 0; l < levels; l++) i->w[l] = w >> l ? w >> l : 1, i->h[l] = h >> l ? h >> l : 1, i->at[l] = calloc(image_row(i, l), image_rows(i, l));
    return (VkImage)(uintptr_t)i;
}

static VkCtx ctx;
VkCtx *vk_ctx(void) { return &ctx; }
static int open_batch, batches_left;
int vk_init(void) { return strcpy(ctx.props.deviceName, "model"), !FAULTY(1); }
void vk_shutdown(void) {}
void vk_mem_shutdown(void) {}
void vk_sync_shutdown(void) {}
long vk_validation_errors_total(void) { return FAULTY(2); }
void vk_validation_summary(char out[64], long n) { snprintf(out, 64, "%ld validation errors", n); }
VkCommandBuffer vk_upload_begin(void) { return open_batch++, batches_left = 1, (VkCommandBuffer)&ctx; }
void vk_upload_end(void) { if (open_batch-- < 1) NEVER("end without a begin"); }
uint64_t vk_upload_flush(int wait) { return wait ? batches_left = 0 : 0; }
static VmaAllocation no_memory(void) { return (VmaAllocation)&ctx; }
void *vk_staging(VkDeviceSize n, VkBuffer *b, VmaAllocation *a) {
    *b = buffer_new(NULL, n);
    if (a) *a = no_memory();
    memset(buffer_of(*b)->at, 0x77, n);
    return buffer_of(*b)->at;
}
VkResult vmaFlushAllocation(VmaAllocator v, VmaAllocation a, VkDeviceSize o, VkDeviceSize n) { return VK_SUCCESS; }
VkResult vmaInvalidateAllocation(VmaAllocator v, VmaAllocation a, VkDeviceSize o, VkDeviceSize n) { return VK_SUCCESS; }
void vmaDestroyBuffer(VmaAllocator v, VkBuffer b, VmaAllocation a) {
    if (batches_left) NEVER("way to free a buffer the GPU still has");
    if (!buffer_of(b)->lent) free(buffer_of(b)->at);
    free(buffer_of(b));
}
VkResult vmaCreateImage(VmaAllocator v, const VkImageCreateInfo *c, const VmaAllocationCreateInfo *a, VkImage *i, VmaAllocation *m, VmaAllocationInfo *n) {
    return *i = image_new(c->format, c->extent.width, c->extent.height, c->mipLevels), *m = no_memory(), VK_SUCCESS;
}
void vk_defer_image(VkImage i, VmaAllocation a) { for (int l = 0; l < image_of(i)->levels; l++) free(image_of(i)->at[l]); }
void rc_vkCmdPipelineBarrier2(VkCommandBuffer cb, const VkDependencyInfo *d) {}
void rc_vkCmdCopyBuffer(VkCommandBuffer cb, VkBuffer s, VkBuffer d, uint32_t n, const VkBufferCopy *r) {
    if (n != 1) NEVER("copy of several ranges");
    memmove(place(d, r->dstOffset, r->size), place(s, r->srcOffset, r->size), r->size - (FAULTY(3) && r->size > 4096));
}
void rc_vkCmdFillBuffer(VkCommandBuffer cb, VkBuffer d, VkDeviceSize at, VkDeviceSize n, uint32_t word) {
    for (VkDeviceSize i = 0; i < n; i += 4) memcpy(place(d, at + i, 4), &word, 4);
}
void rc_vkCmdCopyImageToBuffer(VkCommandBuffer cb, VkImage i, VkImageLayout l, VkBuffer d, uint32_t n, const VkBufferImageCopy *r) {
    for (; n--; r++) {
        Image part = *image_of(i);   // from the corner on, as wide as asked
        int level = r->imageSubresource.mipLevel;
        size_t from = image_row(&part, level), row = (part.w[level] = r->imageExtent.width, part.h[level] = r->imageExtent.height, image_row(&part, level));
        for (size_t y = 0; y < image_rows(&part, level); y++) memcpy(place(d, r->bufferOffset + y * row, row), part.at[level] + y * from, row);
    }
}

// ---- the heap, and who wrote to it: found by comparing with a copy
enum { HEAP = 16 << 20, PAGES = HEAP / 4096 };
static uint8_t *heap, *seen[2];          // by the watch, and by the generations
static uint32_t page_gen[PAGES], gen = 1;
uint32_t mem_set_heap_size(uint64_t n, uint64_t *at) {
    if (n != HEAP) NEVER("other heap");
    heap = (uint8_t *)(((uintptr_t)malloc(HEAP + 0x10000) + 0xffff) & ~(uintptr_t)0xffff), memset(heap, 0, HEAP), seen[0] = calloc(1, HEAP), seen[1] = calloc(1, HEAP);
    return *at = (uintptr_t)heap, 0;
}
static uint64_t written(int who, uint64_t at, uint64_t n, uint64_t *pages, uint64_t max, int keep) {
    uint64_t count = 0;
    for (uint64_t o = (at - (uintptr_t)heap) & ~4095ull; o < at - (uintptr_t)heap + n; o += 4096) {
        if (!memcmp(heap + o, seen[who] + o, 4096)) continue;
        if (count < max) pages[count] = (uintptr_t)heap + o;
        count++;
        if (!keep) memcpy(seen[who] + o, heap + o, 4096);
    }
    return count;
}
uint64_t mem_written_pages(uint64_t at, uint64_t n, uint64_t *pages, uint64_t max) { return written(0, at, n, pages, max, 0); }
uint64_t mem_written_peek(uint64_t at, uint64_t n, uint64_t *pages, uint64_t max) { return written(0, at, n, pages, max, 1) + FAULTY(4); }
int vk_mem_changed(uint64_t at, uint64_t n, uint32_t since, uint32_t *now) {
    if (at - (uintptr_t)heap >= HEAP) return FAULTY(5) ? 0 : -1;
    uint64_t pages[PAGES], count = written(1, at, n, pages, PAGES, 0);
    if (count) gen++;
    for (uint64_t i = 0; i < count && !FAULTY(6); i++) page_gen[(pages[i] - (uintptr_t)heap) / 4096] = gen;
    int changed = 0;
    for (uint64_t p = (at - (uintptr_t)heap) / 4096; p <= (at - (uintptr_t)heap + n - 1) / 4096; p++) changed |= page_gen[p] > since;
    return *now = FAULTY(7) ? since : gen, changed;
}
void vk_guest_written(uint64_t at, uint64_t n) { if (!FAULTY(8)) page_gen[(at - (uintptr_t)heap) / 4096] = ++gen; }
void vk_gpu_written(uint64_t at, uint64_t n) {}
void vk_mem_gpu_pending(uint64_t at, uint64_t n) {}
void vk_mem_shadow_sync(uint64_t f) {}
int vk_mem_merge_selftest(void) { return FAULTY(9) ? 4 : 0; }

// ---- pools
typedef struct { const pool_t *key; int kind; VkBuffer buffer; int64_t page[8]; } Pool;   // kind: 0 none, then as below
enum { IN_HEAP = 1, PHYSICAL, VIRTUAL };
static Pool pools[8];
static Pool *pool_of(const void *key) { for (int i = 0; i < 8; i++) if (pools[i].kind && pools[i].key == key) return &pools[i]; return NULL; }
int vk_pool_init(pool_t *p) {
    Pool *q = pools;
    while (q->kind) q++;
    *q = (Pool){p, p->flags & NVN_MEMORY_POOL_FLAGS_VIRTUAL ? VIRTUAL : p->flags & NVN_MEMORY_POOL_FLAGS_PHYSICAL ? PHYSICAL : IN_HEAP};
    if (q->kind != VIRTUAL) q->buffer = buffer_new(q->kind == IN_HEAP && !FAULTY(10) ? p->mem : NULL, p->size);
    memset(q->page, -1, sizeof q->page);
    return !FAULTY(11);
}
void vk_pool_fini(pool_t *p) { if (!(FAULTY(12) && pool_of(p)->kind == VIRTUAL)) pool_of(p)->kind = 0; }
int vk_pool_map_virtual(pool_t *v, int n, const void *requests) {
    const nvn_mapping_t *r = requests;
    for (; n--; r++)
        for (uint64_t o = 0; o < r->size; o += 0x10000)
            pool_of(v)->page[(r->virtual_offset + o) >> 16] = r->physical_pool ? r->physical_offset + (FAULTY(13) ? 0 : (int64_t)o) : FAULTY(14) ? 0x20000 : -1;
    return 1;
}
int vk_mem_resolve(uint64_t at, uint64_t n, VkMemSpan *o) {
    for (int i = 0; i < 8; i++) {
        Pool *p = &pools[i];
        uint64_t off = at - (uintptr_t)(p->kind ? p->key->mem : 0), avail;
        if (!p->kind || off >= p->key->size || (off + n > p->key->size && !FAULTY(15))) continue;
        avail = p->key->size - off;
        if (p->kind == VIRTUAL) {
            int64_t to = p->page[off >> 16];
            if (to < 0) return 0;
            avail = 0x10000 - (off & 0xffff);
            for (uint64_t k = (off >> 16) + 1; k < 8 && p->page[k] == to + (int64_t)((k - (off >> 16)) << 16); k++) avail += 0x10000;
            if (avail < n && !FAULTY(16)) return 0;
            for (p = pools; p->kind != PHYSICAL; p++) {}
            off = to + (off & 0xffff);
        }
        *o = (VkMemSpan){.buffer = p->buffer, .offset = off + (FAULTY(17) ? 256 : 0), .avail = avail + FAULTY(18), .alloc = p->kind == PHYSICAL ? no_memory() : NULL, .alloc_offset = p->kind == PHYSICAL ? off : 0};
        return 1;
    }
    return 0;
}
static uint64_t uploads, again;
void vk_mem_stats(VkMemStats *s) {
    memset(s, 0, sizeof *s);
    for (int i = 0; i < 8; i++) s->imported_pools += pools[i].kind == IN_HEAP, s->physical_pools += pools[i].kind == PHYSICAL, s->virtual_pools += pools[i].kind == VIRTUAL;
    s->import_failures = FAULTY(19);
}

// ---- textures
typedef struct { tex_t t; VkTexImage i; uint32_t since; int live; } Texture;
static Texture textures[16];
static int count_textures;
static Texture *texture_find(const tex_t *t) {
    for (int i = 0; i < count_textures; i++) if (textures[i].t.mem == t->mem && !memcmp(&textures[i].t.d, &t->d, sizeof t->d)) return &textures[i];
    return NULL;
}
static void texture_upload(Texture *x) {
    for (int l = 0; l < x->t.d.levels - FAULTY(20) * (x->t.d.levels > 1); l++) nvn_deswizzle(&x->t.d, l, 0, x->t.mem, image_of(x->i.image)->at[l], image_row(image_of(x->i.image), l));
    uploads++;
}
const VkTexImage *vk_texture_get(const tex_t *t) {
    Texture *x = texture_find(t);
    int fresh = !x, in_heap = t->mem >= heap && t->mem < heap + HEAP;
    if (fresh) {
        x = &textures[count_textures++], x->t = *t;
        VkFormat f = t->d.format == NVN_FORMAT_RGBA8 ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
        if (FAULTY(21) && f != VK_FORMAT_R8G8B8A8_UNORM) f = VK_FORMAT_BC1_RGB_UNORM_BLOCK;
        x->i = (VkTexImage){.image = image_new(f, t->d.width, t->d.height, t->d.levels), .format = f, .levels = t->d.levels, .mirrored = in_heap, .bound = !in_heap && !FAULTY(22)};
    }
    x->live = 1;
    if (in_heap && ((vk_mem_changed((uintptr_t)t->mem, t->L.size, x->since, &x->since) == 1 && !FAULTY(23)) || fresh || FAULTY(24))) texture_upload(x), again += !fresh;
    return &x->i;
}
void vk_texture_release(const tex_t *t) { Texture *x = texture_find(t); if (x) x->live = 0; }
int vk_texture_read_image(const tex_t *t, const view_t *v, const NVNcopyRegion *r, uint8_t *to, uint64_t row, uint64_t image) {
    const Image *i = image_of(vk_texture_get(t)->image);
    int l = v ? v->base_level : 0;
    if (r->width != (int)i->w[l] || r->height != (int)i->h[l] || row != image_row(i, l)) NEVER("way to read a part");
    return memcpy(to, i->at[l], row * image_rows(i, l)), !FAULTY(25);
}
void vk_read_texels(const tex_t *t, const view_t *v, const NVNcopyRegion *r, uint8_t *to, uint64_t row, uint64_t image) {
    if (t->mem >= heap && t->mem < heap + HEAP) nvn_deswizzle(&t->d, FAULTY(26) ? 0 : v ? v->base_level : 0, 0, t->mem, to, row);
    else vk_texture_read_image(t, v, r, to, row, image);
}
void vk_write_texels(const tex_t *t, const view_t *v, const NVNcopyRegion *r, const uint8_t *from, uint64_t row, uint64_t image) {
    if (!FAULTY(27)) memcpy(image_of(vk_texture_get(t)->image)->at[0], from, image);
}
void vk_texture_stats(uint64_t *n, uint64_t *u, uint64_t *a) { if (n) *n = count_textures; if (u) *u = uploads; if (a) *a = again; }
static tex_t slots[16];
void vk_texture_register(int id, const tex_t *t, const view_t *v) { slots[id] = *t; }
const VkTexImage *vk_texture_by_id(int id, view_t *v, int *has) {
    Texture *x = texture_find(&slots[id]);
    for (int i = count_textures; i-- && !x->live && !FAULTY(28);)
        if (textures[i].live && textures[i].t.mem == x->t.mem && (textures[i].t.d.format == x->t.d.format || FAULTY(29))) return &textures[i].i;
    return &x->i;
}
static samp_par sampler[2];
static int has_sampler;
void vk_sampler_register(int id, const samp_par *s) { sampler[id] = *s, has_sampler = 1; }
VkSampler vk_sampler_by_id(int id) { return id < has_sampler + FAULTY(30) ? (VkSampler)(uintptr_t)&sampler[0] : VK_NULL_HANDLE; }
VkSampler vk_sampler_for(const samp_par *s) { return (VkSampler)(uintptr_t)&sampler[memcmp(s, &sampler[0], sizeof *s) || FAULTY(31)]; }

// ---- formats: the model takes all as they are but two
int tex_vk_format(int f, TexVkFormat *o) {
    int w, h, bytes = nvn_fmt_bpb(f, &w, &h);
    *o = (TexVkFormat){.vk = VK_FORMAT_R8G8B8A8_UNORM, .ideal = VK_FORMAT_R8G8B8A8_UNORM, .reason = bytes || FAULTY(32) ? NULL : "no format"};
    if (f >= 0x79 && bytes == 16) o->astc_bw = w + FAULTY(33), o->astc_bh = h, o->ideal = VK_FORMAT_ASTC_4x4_UNORM_BLOCK;
    if (f == 0x35) o->vk = FAULTY(34) ? VK_FORMAT_D24_UNORM_S8_UINT : VK_FORMAT_D32_SFLOAT_S8_UINT;
    return bytes != 0;
}
int tex_vk_format_supported(const TexVkFormat *f) { return !(FAULTY(35) && f->astc_bw) && !(FAULTY(36) && f->vk == VK_FORMAT_D32_SFLOAT_S8_UINT); }

// ---- the system
static uint8_t file[1 << 16];
int plat_temp_dir(char *o, size_t n) { return snprintf(o, n, "temp"), !FAULTY(37); }
unsigned plat_process_id(void) { return 7; }
int plat_file_write(const char *p, const void *d, size_t n) { return memcpy(file, d, n), !FAULTY(38); }
PlatFile *plat_file_open(const char *p) { return FAULTY(39) ? NULL : (PlatFile *)file; }
PlatFile *plat_file_open_unbuffered(const char *p) { return FAULTY(40) ? NULL : (PlatFile *)(file + 1); }
int64_t plat_file_pread(PlatFile *f, void *to, uint32_t n, uint64_t at) { memcpy(to, file + at, n - FAULTY(41)); return n; }
void plat_file_close(PlatFile *f) {}
void plat_file_delete(const char *p) {}
uint64_t plat_now_ns(void) { static uint64_t t; return t += 1000; }
int plat_setenv(const char *n, const char *v) { return 1; }
const char *cfg_get(const char *n) { return NULL; }
void astc_decode_ldr_mt(const uint8_t *b, uint32_t w, uint32_t h, uint32_t bw, uint32_t bh, bool s, uint8_t *o) {
    astc_decode_ldr(b, w, h, bw, bh, s != FAULTY(42), o);
    if (FAULTY(43)) o[(w * h - 1) * 4] ^= 1;
}
enum { VKMEM_FAULTS = 43 };

// ---- the decoder: the CPU's, and BC3 packed between the two texels furthest from one another
static void pack_bc3(const uint8_t t[16][4], uint8_t *b) {
    int far = -1, a = 0, z = 0, low = 255, high = 0;
    for (int i = 0; i < 16; i++) {
        low = t[i][3] < low ? t[i][3] : low, high = t[i][3] > high ? t[i][3] : high;
        for (int j = 0; j < i; j++) {
            int d = 0;
            for (int c = 0; c < 3; c++) d += (t[i][c] - t[j][c]) * (t[i][c] - t[j][c]);
            if (d > far) far = d, a = i, z = j;
        }
    }
    memset(b, 0, 16);
    b[0] = high, b[1] = low;
    uint16_t end[2];
    for (int k = 0; k < 2; k++) {
        const uint8_t *c = t[k ? z : a];
        end[k] = (c[0] * 31 + 127) / 255 << 11 | (c[1] * 63 + 127) / 255 << 5 | (c[2] * 31 + 127) / 255;
    }
    memcpy(b + 8, end, 4);
    uint8_t got[16][4], ends[2][3];
    int place[16];
    bc3_decode(b, got, ends, place);
    uint64_t alphas = 0;
    uint32_t colours = 0;
    for (int i = 0; i < 16; i++) {
        double along = 0, length = 1e-9;
        for (int c = 0; c < 3; c++) along += (t[i][c] - ends[0][c]) * (ends[1][c] - ends[0][c]), length += pow(ends[1][c] - ends[0][c], 2);
        int p = lrint(fmin(fmax(along / length * 3, 0), 3)), best = 0, off = 999;
        colours |= (uint32_t)(FAULTY(67) ? p : (const int[]){0, 2, 3, 1}[p]) << 2 * i;
        for (int k = 0; k < 8 && high > low; k++) {
            int v = k == 0 ? high : k == 1 ? low : ((8 - k) * high + (k - 1) * low + 3) / 7;
            if (abs(v - t[i][3]) < off) off = abs(v - t[i][3]), best = k;
        }
        alphas |= (uint64_t)(FAULTY(68) && best > 5 ? best - 2 : best) << 3 * i;
    }
    memcpy(b + 2, &alphas, 6), memcpy(b + 12, &colours, 4);
    if (FAULTY(69)) b[9] ^= 0x10;
}
int vk_astc_mode(void) { return VK_ASTC_GPU; }
int vk_astc_gpu(void) { return !FAULTY(50); }
int vk_astc_bc(void) { return !FAULTY(99); }   // 99 is allowed: a device without the encoder
void vk_astc_time_enable(int on) {}
int vk_astc_time_get(uint32_t bw, uint32_t bh, uint64_t *t, uint64_t *c, double *us) { static int n; return *t = n * 1000000ull, *c = n * 4, *us = n * 50.0, n++, 1; }
int vk_astc_record(VkCommandBuffer cb, VkBuffer src, VkDeviceSize size, const VkAstcRegion *r, int n, uint32_t bw, uint32_t bh, int srgb, int bc, VkImage image,
                   VkImageAspectFlags aspect, VkBuffer readback) {
    if (!open_batch) NEVER("way to record outside of a batch");
    size_t out = 0;
    for (int k = 0; k < n; k++, r++) {
        size_t blocks = (size_t)((r->w + bw - 1) / bw) * ((r->h + bh - 1) / bh), texels = (size_t)r->w * r->h;
        const uint8_t *from = place(src, r->src, blocks * 16);
        uint8_t *t = malloc(texels * 4), *copy = malloc(blocks * 16), *to = image_of(image)->at[FAULTY(51) ? 0 : r->level];
        memcpy(copy, from, blocks * 16);
        for (size_t i = 0; i < blocks; i++) {   // blocks a decoder may get wrong, each made into another
            uint64_t *b = (uint64_t *)(copy + 16 * i), m = b[0] & 0x7ff;
            int parts = b[0] >> 11 & 3, colour = (m & 0x1ff) == 0x1fc;
            if ((FAULTY(52) && parts == 3) || (FAULTY(53) && m == 0x453) || (FAULTY(54) && (m & 3) == 0 && (m >> 7 & 3) == 2 && (m >> 2 & 3)) ||
                (FAULTY(55) && parts == 1 && (b[0] >> 13 & 0x3ff) == 0x155)) b[1] ^= 1ull << 63, b[1] ^= 1ull << 60;
            if (FAULTY(56) && colour && (m & 0x200)) b[0] ^= 0x200;
            if (FAULTY(57) && colour) b[0] |= 0xfffffffffffff000ull;
            if (FAULTY(58) && colour) b[0] |= 0xc00;
        }
        astc_decode_ldr(copy, r->w, r->h, bw, bh, FAULTY(59) ? 0 : srgb, t);
        if (FAULTY(60) && k) t[4 * (texels - 1)] ^= 1;
        if (FAULTY(61) && bw == 12 && bh == 10) t[3] ^= 1;
        if (bc) {
            uint32_t across = (r->w + 3) / 4;
            for (uint32_t y = 0; y < r->h; y += 4)
                for (uint32_t x = 0; x < r->w; x += 4) {
                    uint8_t b[16][4];
                    for (int i = 0; i < 16; i++) {
                        uint32_t tx = x + i % 4 < r->w ? x + i % 4 : r->w - 1, ty = y + i / 4 < r->h ? y + i / 4 : r->h - 1;
                        memcpy(b[i], t + 4 * ((size_t)ty * r->w + tx), 4);
                    }
                    pack_bc3(b, to + 16 * ((size_t)(y / 4) * across + (FAULTY(66) ? across - 1 - x / 4 : x / 4)));
                }
        } else {
            if (!FAULTY(62)) memcpy(to, t, texels * 4);
            if (readback && !FAULTY(63)) memcpy(place(readback, out, texels * 4), t, texels * 4);
            out += texels * 4;
        }
        free(t), free(copy);
    }
    return !(FAULTY(64) || (FAULTY(65) && bc));
}
enum { ASTC_FIRST = 50, ASTC_FAULTS = 69 };

static int run(const char *self, const char *which, int f) {
    char line[2000];
#ifdef _WIN32
    snprintf(line, sizeof line, "\"\"%s\" %s %d > nul\"", self, which, f);
    return fflush(stdout), system(line);
#else
    snprintf(line, sizeof line, "'%s' %s %d > /dev/null", self, which, f);
    return fflush(stdout), system(line) >> 8;
#endif
}
int main(int argc, char **argv) {
    if (argc > 2) return fault = atoi(argv[2]), !strcmp(argv[1], "astc") ? probe_astc() : probe_vkmem();
    int bad = 0, found = 0, planted = 0;
    if (run(argv[0], "vkmem", 0) || run(argv[0], "astc", 0) || run(argv[0], "astc", 99)) bad++, printf("a probe fails on a renderer without a fault\n");
    for (int f = 1; f <= ASTC_FAULTS; f++) {
        if (f > VKMEM_FAULTS && f < ASTC_FIRST) continue;
        int got = run(argv[0], f < ASTC_FIRST ? "vkmem" : "astc", f);
        planted++, found += got == 1;
        if (got != 1) bad++, printf("fault %d: the probe ends with %d\n", f, got);
    }
    return printf("probes: %d of %d faults of the renderer found%s\n", found, planted, bad ? "" : ", none without one"), bad != 0;
}
