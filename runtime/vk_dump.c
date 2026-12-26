// TOTK_DUMP: one frame of the replay written out as files, for finding which pass draws something wrong. RenderDoc
// cannot do it here, it hides VK_EXT_external_memory_host from the program.
//
//   TOTK_DUMP=<frame>|w<ms>       the frame to dump: a present number, or the first frame at or after that world time
//                                 (frame_step_world_us), which finds the same moment in every scripted run
//   TOTK_DUMP_DIR=<folder>        where the files go, "dump" unless set
//   TOTK_DUMP_LOG=<frame>|w<ms>   the frames from this one on are logged too, with pictures only of small targets
//   TOTK_DUMP_SKIP_RUNS=1         a pass into the targets of the pass before it is logged but not copied (terrain decals
//                                 come as hundreds of such passes)
//   TOTK_DUMP_TEX=<id>|<w>x<h>,.. these texture slots, or 2D textures of this size, are copied whatever their format
//   TOTK_DUMP_UBO=<n>             the first n rows (four floats) of each pipeline's own uniform blocks (c3 and up); 1 means
//                                 16, at most 4096. Read from guest memory when the entry is logged: a block this
//                                 submission rewrites with UpdateUniformBuffer still shows what it held before
//   TOTK_DUMP_BUF=<addr>:<size>[:<off>:<stride>:<w>:<h>]   follows one GPU buffer range from pass to pass
//
// Files. pass_<number>_<what>_<w>x<h>_<vkformat>_<format>.png, where what is t<i> for a colour target, td for depth,
// img<slot> for a storage image a dispatch writes, and tex<id> or lut<id> for a sampled 2D or 3D texture, copied once at
// the end of the first copied pass that uses it. _tm and _a are further pictures of the same texels (texel_image.h: TONED, ALPHA).
// passes.txt: per pass or dispatch its targets and every different pipeline and texture set with the textures behind it;
// copies and clears stand between them. images.txt: smallest and largest value and count of different texels per picture.
// sh_<hash>.spv: the shaders passes.txt names. buf_<pass>.bin and bufs.txt: the followed buffer, whenever it changed.
// Scripts read passes.txt line by line: keep its lines as they are.
//
// How: the recording thread adds copies into host buffers to the replay's own command buffer, after each pass, and the
// completion thread turns them into files once the GPU is done with them.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "texel_image.h"
#include "vk.h"
#include "vk_exec.h"

enum {
    PASSES_COPIED = 400,        // passes and dispatches of the dumped frame whose images are copied
    PASS_ENTRIES = 48,          // different pipeline and texture sets listed per pass
    TEXTURES = 256,             // sampled textures copied
    SMALL_TEXELS = 65536,       // the largest image a frame that is only logged copies
    SAMPLED_TEXELS = 1 << 20,   // the largest 2D texture copied without being asked for
    WANTED = 16,
};
#define PICTURE_BYTES (2ull << 30)   // of PNGs written
#define FLYING_BYTES (3ull << 30)    // of host buffers waiting for the GPU or for the completion thread

int vk_dump_armed;

// ---- which frame

// A moment: a frame number, known from the start (us < 0) or found when the world clock passes us.
typedef struct { uint64_t frame; int64_t us; } Moment;
static Moment dump_at = {0, -1}, log_at = {0, -1};
static int done;

static Moment moment_of(const char *s) {
    if (!s || !*s) return (Moment){0, -1};
    if (*s == 'w') return (Moment){0, (int64_t)(strtod(s + 1, NULL) * 1000.0)};
    return (Moment){strtoull(s, NULL, 10), -1};
}

// After a present, with the world clock at us: 1 when the moment has come and the next frame is it.
static int moment_comes(Moment *m, int64_t us, uint64_t next) {
    if (m->us < 0 || m->frame || us < m->us) return 0;
    __atomic_store_n(&m->frame, next, __ATOMIC_RELAXED);   // the recording thread may be reading it
    return 1;
}

enum { IDLE, LOGGED, DUMPED };
static int frame_kind(uint64_t frame) {
    uint64_t d = __atomic_load_n(&dump_at.frame, __ATOMIC_RELAXED), l = __atomic_load_n(&log_at.frame, __ATOMIC_RELAXED);
    if (frame == d) return DUMPED;
    return l && frame >= l && (frame < d || (!d && dump_at.us >= 0)) ? LOGGED : IDLE;
}

// ---- state of the recording side, under rec_lock

static PlatMutex rec_lock = PLAT_MUTEX_INIT;
static char folder[400];
static FILE *passes;                 // passes.txt
static uint64_t frame;               // being recorded, and its frame_kind
static int kind;
static int numbers;                  // passes and dispatches so far
static int copied;                   // of them, in this frame, with their images
static const char *no_copy;          // why the pass being logged is not copied, NULL when it is
static int skip_runs, ubo_rows;
static struct { uint32_t a, b; } wanted[WANTED];   // a texture slot (b 0) or a width and height
static int n_wanted;
static uint64_t picture_bytes;
static volatile int64_t flying_bytes;              // the completion thread takes off what it is done with

// ---- state of the completion side, under file_lock

static PlatMutex file_lock = PLAT_MUTEX_INIT;
static FILE *images, *bufs;          // images.txt, bufs.txt

// Takes rec_lock when the frame being recorded is dumped or logged; every hook starts with it and ends with record_end.
static int record_begin(void) {
    plat_mutex_lock(&rec_lock);
    uint64_t f = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED) + 1;
    if (f != frame) frame = f, copied = 0;
    if (!done && (kind = frame_kind(f)) != IDLE) return 1;
    plat_mutex_unlock(&rec_lock);
    return 0;
}

static void record_end(void) {
    fflush(passes);
    plat_mutex_unlock(&rec_lock);
}

static void path_of(char out[640], const char *name, const char *tail) {
    snprintf(out, 640, "%s/%s%s", folder, name, tail);
}

static FILE *create(const char *name, const char *mode) {
    char path[640];
    path_of(path, name, "");
    return fopen(path, mode);
}

// Text that grows.
typedef struct { char *s; size_t n, cap; } Text;

__attribute__((format(printf, 2, 3))) static void add(Text *t, const char *fmt, ...) {
    for (;;) {
        va_list a;
        va_start(a, fmt);
        int k = vsnprintf(t->s ? t->s + t->n : NULL, t->cap - t->n, fmt, a);
        va_end(a);
        if (k < 0) return;
        if ((size_t)k < t->cap - t->n) {
            t->n += (size_t)k;
            return;
        }
        t->cap = t->cap * 2 + (size_t)k + 256;
        if (!(t->s = realloc(t->s, t->cap))) rt_fatal("vk_dump: out of memory");
    }
}

typedef unsigned long long ull;

static uint64_t hash_add(uint64_t h, uint64_t v) {
    h = (h ^ v) * 0x9e3779b97f4a7c15ull;
    return h ^ h >> 29;
}

// ---- copies on their way from the GPU

typedef struct Copy {
    VkBuffer buf;
    VmaAllocation mem;
    const uint8_t *px;
    uint64_t bytes;
    void (*use)(struct Copy *c);     // on the completion thread, when the bytes are there
    TexelImage im;                   // use_image
    char name[160];
    int number;                      // use_buffer: the pass it follows
} Copy;

static void barrier(VkExec *ex, VkPipelineStageFlags2 from, VkAccessFlags2 wrote, VkPipelineStageFlags2 to, VkAccessFlags2 reads) {
    VkMemoryBarrier2 m = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = from, .srcAccessMask = wrote,
                          .dstStageMask = to, .dstAccessMask = reads};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &m};
    vkCmdPipelineBarrier2(ex->cb, &d);
    ex->recorded++;
}

// A host buffer and the barrier before a copy into it; the caller records the copy and calls copy_end. NULL: no memory.
static Copy *copy_begin(VkExec *ex, uint64_t bytes) {
    Copy *c = calloc(1, sizeof *c);
    if (!c) rt_fatal("vk_dump: out of memory");
    VkBufferCreateInfo b = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = bytes, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo a = {.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT,
                                 .usage = VMA_MEMORY_USAGE_AUTO};
    VmaAllocationInfo got;
    if (vmaCreateBuffer(vk_ctx()->vma, &b, &a, &c->buf, &c->mem, &got) != VK_SUCCESS) {
        free(c);
        return NULL;
    }
    if (!got.pMappedData) {
        vmaDestroyBuffer(vk_ctx()->vma, c->buf, c->mem);
        free(c);
        return NULL;
    }
    c->px = got.pMappedData, c->bytes = bytes;
    barrier(ex, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_COPY_BIT,
            VK_ACCESS_2_TRANSFER_READ_BIT);
    return c;
}

static void copy_landed(void *arg) {
    Copy *c = arg;
    vmaInvalidateAllocation(vk_ctx()->vma, c->mem, 0, VK_WHOLE_SIZE);
    c->use(c);
    vmaDestroyBuffer(vk_ctx()->vma, c->buf, c->mem);
    plat_add64(&flying_bytes, -(int64_t)c->bytes);
    free(c);
}

// The barrier also holds back whatever the replay records next: it may write what was just copied from.
static void copy_end(VkExec *ex, Copy *c, void (*use)(Copy *)) {
    ex->recorded++;   // the caller's copy
    barrier(ex, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_2_HOST_BIT | VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_HOST_READ_BIT);
    c->use = use;
    plat_add64(&flying_bytes, (int64_t)c->bytes);
    vk_completion_add(ex->fence, copy_landed, c);
}

// ---- images

static void use_image(Copy *c) {
    const TexelImage *im = &c->im;
    TexelStats s;
    texel_stats(im, &s);
    uint8_t *rgba = malloc((size_t)im->w * im->h * im->d * 4);
    if (!rgba) rt_fatal("vk_dump: out of memory for %s", c->name);
    static const char *const tail[TEXEL_PICTURES] = {".png", "_tm.png", "_a.png"};
    for (int i = 0; i < TEXEL_PICTURES; i++) {
        if (!texel_picture_has(im, &s, i)) continue;
        char path[640];
        path_of(path, c->name, tail[i]);
        texel_picture(im, &s, i, rgba);
        rt_write_png(path, rgba, im->w * im->d, im->h);
    }
    free(rgba);
    plat_mutex_lock(&file_lock);
    if (images) {
        fprintf(images, "%s %ux%ux%u min %g %g %g %g max %g %g %g %g distinct %llu top-quarter %llu nan %llu\n", c->name, im->w,
                im->h, im->d, s.lo[0], s.lo[1], s.lo[2], s.lo[3], s.hi[0], s.hi[1], s.hi[2], s.hi[3], (ull)s.distinct,
                (ull)s.distinct_top, (ull)s.nans);
        fflush(images);
    }
    plat_mutex_unlock(&file_lock);
}

// What to copy: one level and layer (or depth planes from z on) of an image, read as w x h x d texels of format. That size
// and the image's own differ for the blocks of a compressed image, which are read as one big texel each.
typedef struct {
    VkImage image;
    VkFormat format;
    VkImageAspectFlags aspect;
    uint32_t level, layer, z;
    VkExtent3D extent;               // in the image's texels
    uint32_t w, h, d;
} Source;

static Source whole(VkImage image, VkFormat format, VkImageAspectFlags aspect, uint32_t level, uint32_t layer, uint32_t w,
                    uint32_t h, uint32_t d) {
    return (Source){image, format, aspect, level, layer, 0, {w, h, d}, w, h, d};
}

// Records the copy of an image that becomes <name>.png. Returns NULL, or why there will be none.
static const char *image_copy(VkExec *ex, const Source *s, const char *name) {
    const TexelFormat *f = texel_format(s->format);
    if (!f) return "format not decoded";
    uint64_t texels = (uint64_t)s->w * s->h * s->d, bytes = texels * texel_bytes(f);
    if (kind == LOGGED && texels > SMALL_TEXELS) return "logged frame, large image";
    int depth = (s->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) != 0;
    if (!depth && s->aspect != VK_IMAGE_ASPECT_COLOR_BIT) return "stencil only";
    uint64_t pictures = texels * 4 * (uint64_t)texel_picture_most(f);
    if (picture_bytes + pictures > PICTURE_BYTES) return "PNG cap reached";
    if ((uint64_t)__atomic_load_n(&flying_bytes, __ATOMIC_RELAXED) + bytes > FLYING_BYTES) return "too many copies in flight";
    Copy *c = copy_begin(ex, bytes);
    if (!c) return "host buffer allocation failed";
    VkBufferImageCopy r = {
        .imageSubresource = {depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT, s->level, s->layer, 1},
        .imageOffset = {0, 0, (int32_t)s->z}, .imageExtent = s->extent};
    vkCmdCopyImageToBuffer(ex->cb, s->image, VK_IMAGE_LAYOUT_GENERAL, c->buf, 1, &r);
    c->im = (TexelImage){f, c->px, s->w, s->h, s->d};
    snprintf(c->name, sizeof c->name, "%s", name);
    copy_end(ex, c, use_image);
    picture_bytes += pictures;
    return NULL;
}

// " -> name.png", with the reason when there is none
static void log_picture(const char *name, const char *why) {
    fprintf(passes, "-> %s.png%s%s\n", name, why ? " skipped: " : "", why ? why : "");
}

static uint32_t at_level(uint32_t size, uint32_t level) { return size >> level ? size >> level : 1; }

// ---- sampled textures

typedef struct { VkImage image; VkFormat format; VkImageAspectFlags aspect; uint32_t w, h, d; int id, volume; } Sampled;
static Sampled sampled[TEXTURES];    // of the pass being recorded, to copy at its end
static int n_sampled;
static VkImage kept[TEXTURES];       // copied already
static int n_kept;

// The uncompressed format whose texel has the size of a compressed format's block, 0 for other formats.
static VkFormat block_texel(VkFormat f) {
    switch (f) {
    case VK_FORMAT_BC1_RGB_UNORM_BLOCK: case VK_FORMAT_BC1_RGB_SRGB_BLOCK: case VK_FORMAT_BC1_RGBA_UNORM_BLOCK:
    case VK_FORMAT_BC1_RGBA_SRGB_BLOCK: case VK_FORMAT_BC4_UNORM_BLOCK: case VK_FORMAT_BC4_SNORM_BLOCK:
        return VK_FORMAT_R32G32_UINT;
    case VK_FORMAT_BC2_UNORM_BLOCK: case VK_FORMAT_BC2_SRGB_BLOCK: case VK_FORMAT_BC3_UNORM_BLOCK:
    case VK_FORMAT_BC3_SRGB_BLOCK: case VK_FORMAT_BC5_UNORM_BLOCK: case VK_FORMAT_BC5_SNORM_BLOCK:
    case VK_FORMAT_BC6H_UFLOAT_BLOCK: case VK_FORMAT_BC6H_SFLOAT_BLOCK: case VK_FORMAT_BC7_UNORM_BLOCK:
    case VK_FORMAT_BC7_SRGB_BLOCK:
        return VK_FORMAT_R32G32B32A32_UINT;
    default:
        return VK_FORMAT_UNDEFINED;
    }
}

static int asked_for(const VkTexImage *t, int id) {
    for (int i = 0; i < n_wanted; i++)
        if (wanted[i].b ? wanted[i].a == t->width && wanted[i].b == t->height : wanted[i].a == (uint32_t)id) return 1;
    return 0;
}

// Copied without being asked for: volumes, and small sampled 8-bit textures.
static int worth_copying(const VkTexImage *t, int id, int storage) {
    if (t->type == VK_IMAGE_TYPE_3D) return 1;
    if (t->type != VK_IMAGE_TYPE_2D || t->samples != 1) return 0;
    if (asked_for(t, id)) return 1;
    if (storage || (uint64_t)t->width * t->height > SAMPLED_TEXELS) return 0;
    switch (t->format) {
    case VK_FORMAT_R8_UNORM: case VK_FORMAT_R8G8_UNORM: case VK_FORMAT_R8G8B8A8_UNORM: case VK_FORMAT_R8G8B8A8_SRGB:
    case VK_FORMAT_B8G8R8A8_UNORM: case VK_FORMAT_B8G8R8A8_SRGB:
        return 1;
    default:
        return 0;
    }
}

static void sampled_add(const VkTexImage *t, int id, int storage) {
    if (kind != DUMPED || !worth_copying(t, id, storage) || n_kept + n_sampled >= TEXTURES) return;
    for (int i = 0; i < n_kept; i++)
        if (kept[i] == t->image) return;
    for (int i = 0; i < n_sampled; i++)
        if (sampled[i].image == t->image) return;
    int volume = t->type == VK_IMAGE_TYPE_3D;
    sampled[n_sampled++] = (Sampled){t->image, t->format, t->aspect, t->width, t->height, volume ? t->depth : 1, id, volume};
}

// At the end of a pass. A pass that is not copied leaves its textures to the next one that uses them.
static void sampled_copy(VkExec *ex, int number) {
    for (int i = 0; i < n_sampled && !no_copy; i++) {
        const Sampled *t = &sampled[i];
        VkFormat blocks = block_texel(t->format);
        Source s = whole(t->image, t->format, t->aspect, 0, 0, t->w, t->h, t->d);
        if (blocks) s.format = blocks, s.w = (t->w + 3) / 4, s.h = (t->h + 3) / 4;
        char name[160], f[16];
        snprintf(name, sizeof name, "pass_%04d_%s%d_%ux%ux%u_%d_%s%s", number, t->volume ? "lut" : "tex", t->id, t->w, t->h, t->d,
                 (int)t->format, texel_format_name(t->format, f), blocks ? "_blocks" : "");
        fprintf(passes, "  %s tex %d ", t->volume ? "3D" : "2D", t->id);
        log_picture(name, image_copy(ex, &s, name));
        kept[n_kept++] = t->image;
    }
    n_sampled = 0;
}

// ---- the followed buffer

static struct {
    uint64_t addr, size;             // size 0: none
    uint64_t off, stride;            // w x h records of stride bytes at off, drawn as maps; stride 0: no maps
    uint32_t w, h;
    uint8_t *before;                 // what the last copy held
} follow;

// One dword of every record as a letter, so that a region that changed can be seen: equal values share a letter.
static void buffer_map(const uint8_t *m, uint64_t word) {
    static const char letters[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
    enum { LETTERS = sizeof letters - 1, COLUMNS = 256 };
    uint32_t value[LETTERS];
    int n = 0, more = 0;
    fprintf(bufs, "  dword %llu:\n", (ull)word);
    for (uint32_t y = 0; y < follow.h; y++) {
        fprintf(bufs, "    %2u ", y);
        for (uint32_t x = 0; x < follow.w && x < COLUMNS; x++) {
            uint64_t at = follow.off + ((uint64_t)y * follow.w + x) * follow.stride + word * 4;
            uint32_t v;
            int k = 0;
            if (at + 4 > follow.size) {
                fputc(' ', bufs);
                continue;
            }
            memcpy(&v, m + at, 4);
            while (k < n && value[k] != v) k++;
            if (k == n && n < LETTERS) value[n++] = v;
            more |= k == LETTERS;
            fputc(k < LETTERS ? letters[k] : '?', bufs);
        }
        fputc('\n', bufs);
    }
    for (int k = 0; k < n; k++) fprintf(bufs, "%s%c=%08x", k % 8 ? " " : "    ", letters[k], value[k]);
    fprintf(bufs, "%s\n", more ? " (more: ?)" : "");
}

static void use_buffer(Copy *c) {
    plat_mutex_lock(&file_lock);
    uint64_t from = 0, to = follow.size;
    if (follow.before) {
        while (from < to && c->px[from] == follow.before[from]) from++;
        while (to > from && c->px[to - 1] == follow.before[to - 1]) to--;
    }
    if (bufs && from < to) {
        char name[32];
        snprintf(name, sizeof name, "buf_%04d.bin", c->number);
        FILE *f = create(name, "wb");
        if (f) {
            fwrite(c->px, 1, follow.size, f);
            fclose(f);
        }
        fprintf(bufs, "after pass %04d: bytes %#llx..%#llx changed\n", c->number, (ull)from, (ull)to);
        for (uint64_t i = 0; i < follow.stride / 4; i++) buffer_map(c->px, i);
        fflush(bufs);
        if (!follow.before) follow.before = malloc(follow.size);
        if (follow.before) memcpy(follow.before, c->px, follow.size);
    }
    plat_mutex_unlock(&file_lock);
}

static void buffer_copy(VkExec *ex, int number) {
    VkMemSpan s;
    if (!follow.size || !vk_mem_resolve(follow.addr, follow.size, &s) || s.avail < follow.size) return;
    VK_MEM_PICK(s, follow.size);   // the bytes the GPU sees
    Copy *c = copy_begin(ex, follow.size);
    if (!c) return;
    vkCmdCopyBuffer(ex->cb, s.buffer, c->buf, 1, &(VkBufferCopy){s.offset, 0, follow.size});
    c->number = number;
    copy_end(ex, c, use_buffer);
}

// ---- shaders

// A hash of the shader's SPIR-V, the name of its file. vk_dlaa.c finds shaders by this number: FNV-1a over the bytes.
static uint64_t shader_file(const GfxShader *s) {
    enum { SLOTS = 8192 };
    static struct { const GfxShader *s; uint64_t hash; } known[SLOTS];
    static int n;
    if (!s) return 0;
    uint32_t at = (uint32_t)(hash_add(0, (uintptr_t)s) % SLOTS);
    for (; known[at].s; at = (at + 1) % SLOTS)
        if (known[at].s == s) return known[at].hash;
    uint64_t words = 0, h = 0xcbf29ce484222325ull;
    const uint32_t *code = gfx_shader_spirv(s, &words);
    for (const uint8_t *p = (const uint8_t *)code, *end = p + words * 4; p < end; p++) h = (h ^ *p) * 0x100000001b3ull;
    char name[40];
    snprintf(name, sizeof name, "sh_%016llx.spv", (ull)h);
    FILE *f = create(name, "wb");
    if (f) {
        fwrite(code, 4, words, f);
        fclose(f);
    }
    if (n < SLOTS / 2) known[at].s = s, known[at].hash = h, n++;   // a table never full ends every search
    return h;
}

// ---- what a draw or dispatch has bound

static int stage_of(const VkPipeBinding *b) { return b->stage == GFX_STAGE_VS ? 0 : b->stage == GFX_STAGE_FS ? 1 : 5; }
static const char *stage_name(int st) { return st == 0 ? "vs" : st == 1 ? "fs" : "cs"; }

static uint64_t handle_at(const VkExec *ex, int st, int slot, int storage) {
    if (slot < 0 || slot >= (storage ? 32 : 128)) return 0;
    return storage ? ex->img[st][slot] : ex->tex[st][slot];
}

static uint32_t slots_of(const VkPipeBinding *b) { return b->count ? b->count : 1; }

static void log_storage_buffers(Text *o, const VkExec *ex, const VkPipeBinding *b) {
    int st = stage_of(b);
    add(o, "    %s ssbo at c%d+%#x%s, bound:", stage_name(st), b->res->cbuf_slot, b->res->handle * 4,
        b->res->flags & 1 ? " written" : "");
    for (int i = 0; i < 16; i++)
        if (ex->ssbo[st][i].addr) add(o, " %d=%#llx+%#llx", i, (ull)ex->ssbo[st][i].addr, (ull)ex->ssbo[st][i].size);
    add(o, "\n");
}

static void log_uniforms(Text *o, const VkExec *ex, const VkPipeBinding *b) {
    int st = stage_of(b), slot = b->res->slot;
    if (!ubo_rows || slot < 3 || slot >= 3 + 18) return;   // c0 to c2 are the driver's
    const p_bind_buf *u = &ex->ubo[st][slot - 3];
    add(o, "    %s ubo c%d addr %#llx size %#llx", stage_name(st), slot, (ull)u->addr, (ull)u->size);
    VkMemSpan m;
    if (u->addr && vk_mem_resolve(u->addr, 1, &m)) {
        uint64_t bytes = u->size && u->size < m.avail ? u->size : m.avail;
        const float *v = (const float *)(uintptr_t)u->addr;
        for (uint64_t r = 0; r < (uint64_t)ubo_rows && r * 16 + 16 <= bytes; r++, v += 4)
            add(o, "%s[%llu] %g %g %g %g", r % 4 ? " " : "\n      ", (ull)r, v[0], v[1], v[2], v[3]);
    } else {
        add(o, " (not mapped)");
    }
    add(o, "\n");
}

static void log_sampler(Text *o, int id) {
    static const char *const wrap[] = {"clamp", "repeat", "mirror_clamp", "mirror_clamp_edge", "mirror_clamp_border",
                                       "clamp_border", "mirrored_repeat", "clamp_edge"};
    // by NVNminFilter: its short name, and the Vulkan filter and mipmap mode it becomes
    static const struct { const char *nvn, *vk, *mip; } min[] = {{"N", "N", "none"}, {"L", "L", "none"}, {"N_mipN", "N", "N"},
                                                                 {"L_mipN", "L", "N"}, {"N_mipL", "N", "L"}, {"L_mipL", "L", "L"}};
    samp_par s;
    if (!vk_sampler_params(id, &s)) {
        add(o, " | samp %d empty (default sampler)", id);
        return;
    }
#define NAME(table, i, field) ((i) < sizeof table / sizeof *table ? table[i] field : "?")
    add(o, " | samp %d: mag %s min %s (vk min %s mip %s) wrap %s/%s/%s aniso %g lod %g..%g bias %g%s", id, s.magf == 1 ? "L" : "N",
        NAME(min, s.minf, .nvn), NAME(min, s.minf, .vk), NAME(min, s.minf, .mip), NAME(wrap, s.ws, ), NAME(wrap, s.wt, ),
        NAME(wrap, s.wr, ), s.aniso, s.lod_min, s.lod_max, s.lod_bias, s.cmp_mode ? " compare" : "");
#undef NAME
}

static void add_swizzle(Text *o, const char *of, const uint8_t swz[4]) { add(o, " %s %u%u%u%u", of, swz[0], swz[1], swz[2], swz[3]); }

static void log_texture(Text *o, const VkPipeBinding *b, uint64_t handle, int storage) {
    static const char *const view_kind[] = {"1D", "2D", "3D", "cube", "1DArray", "2DArray", "cubeArray"};
    int id = NVN_HANDLE_TEX(handle), viewed = 0;
    view_t v;
    const VkTexImage *t = vk_texture_by_id(id, &v, &viewed);
    if (!t) {
        add(o, "tex %d unresolved (dummy)\n", id);
        return;
    }
    char f[16];
    add(o, "tex %d %s(%d) %ux%ux%u levels %u layers %u image %s", id, texel_format_name(t->format, f), (int)t->format, t->width,
        t->height, t->depth, t->levels, t->layers, (unsigned)t->view_type <= 6 ? view_kind[t->view_type] : "?");
    if (viewed && v.set_format) add(o, " view-nvn-fmt %#x", v.format);
    if (viewed && v.set_levels) add(o, " view-levels %u+%u", v.base_level, v.nlevels);
    if (viewed && v.set_layers) add(o, " view-layers %u+%u", v.min_layer, v.nlayers);
    if (!storage && b->res->separate) add(o, " | separate sampler (not replayed: default sampler)");
    else if (!storage) log_sampler(o, NVN_HANDLE_SAMP(handle));
    uint32_t uploads;
    int changed, written;
    vk_texture_debug(t, &uploads, &changed, &written);
    add(o, " | addr %#llx mirrored %d gpu_owned %d bound %d uploads %u last-check %d written-since %d", (ull)t->addr, t->mirrored,
        t->gpu_owned, t->bound, uploads, changed, written);
    uint8_t slot[4] = {0};
    vk_texture_slot_swz(id, slot);
    add(o, " | swz");
    add_swizzle(o, "image", t->swz);
    add_swizzle(o, "slot", slot);
    if (viewed && v.set_swizzle) add_swizzle(o, "view", v.swz);
    add(o, "\n");
    sampled_add(t, id, storage);
}

static void log_textures(Text *o, const VkExec *ex, const VkPipeBinding *b) {
    static const char *const shape[] = {"?", "1D", "buffer", "2D", "3D", "cube"};
    int st = stage_of(b), storage = b->kind == GFX_RES_IMG;
    const char *what = storage ? "img" : "tex";
    if (b->type == VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER || b->type == VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER) {
        add(o, "    %s %s slot %d: buffer texture (zero view bound)\n", stage_name(st), what, b->res->slot);
        return;
    }
    unsigned type = b->res->type;
    for (uint32_t i = 0; i < slots_of(b); i++) {
        int slot = b->res->slot + (int)i;
        add(o, "    %s %s slot %d decl %s%s%s%s%s: ", stage_name(st), what, slot, shape[(type & 0xff) < 6 ? type & 0xff : 0],
            type & 0x100 ? "Array" : "", type & 0x200 ? "MS" : "", type & 0x400 ? "Shadow" : "",
            storage && b->res->flags & 4 ? " store" : "");
        uint64_t h = handle_at(ex, st, slot, storage);
        if (h) log_texture(o, b, h, storage);
        else add(o, "no handle (dummy)\n");
    }
}

static void log_bindings(Text *o, const VkExec *ex, const VkPipeInfo *info) {
    for (uint32_t i = 0; i < info->n_bindings; i++) {
        const VkPipeBinding *b = &info->bindings[i];
        if (!b->res) continue;   // the support buffer
        switch (b->kind) {
        case GFX_RES_SSBO: log_storage_buffers(o, ex, b); break;
        case GFX_RES_UBO: log_uniforms(o, ex, b); break;
        case GFX_RES_TEX: case GFX_RES_IMG: log_textures(o, ex, b); break;
        }
    }
}

// Equal for two draws of one pipeline that would be logged alike but for their uniforms.
static uint64_t bindings_hash(const VkExec *ex, const VkPipeInfo *info) {
    uint64_t h = 1;
    for (uint32_t i = 0; i < info->n_bindings; i++) {
        const VkPipeBinding *b = &info->bindings[i];
        if (!b->res || b->kind == GFX_RES_UBO) continue;
        int st = stage_of(b), slot = b->res->slot;
        if (b->kind == GFX_RES_SSBO) h = hash_add(h, slot >= 0 && slot < 16 ? ex->ssbo[st][slot].addr : 0);
        else
            for (uint32_t k = 0; k < slots_of(b); k++) h = hash_add(h, handle_at(ex, st, slot + (int)k, b->kind == GFX_RES_IMG));
    }
    return h;
}

// ---- passes

typedef struct { VkPipeline pipe; uint64_t bound; int draws; Text text; } Entry;
static Entry entry[PASS_ENTRIES];    // of the pass being recorded
static int n_entries, unlisted, draws;
static uint64_t last_targets;        // of the last render pass, 0 after a dispatch

void vk_dump_draw(VkExec *ex, const VkPipeState *s, VkPipeline p, const VkPipeInfo *info) {
    if (!record_begin()) return;
    uint64_t bound = bindings_hash(ex, info);
    int i = 0;
    while (i < n_entries && (entry[i].pipe != p || entry[i].bound != bound)) i++;
    draws++;
    if (i < n_entries) {
        entry[i].draws++;
    } else if (i == PASS_ENTRIES) {
        unlisted++;
    } else {
        Text t = {0};
        add(&t, "vs %016llx fs %016llx prog %llu prim %d\n", (ull)shader_file(s->vs), (ull)shader_file(s->fs),
            (ull)(ex->prog ? ex->prog->serial : 0), s->prim);
        log_bindings(&t, ex, info);
        entry[n_entries++] = (Entry){p, bound, 1, t};
    }
    record_end();
}

static void log_target(VkExec *ex, const VkExecTarget *t, int number, const char *tag) {
    const nvn_texdesc *d = &t->tex->d;
    if (!t->image) {
        fprintf(passes, "  %s: nvn %#x target %d %ux%u: not renderable, left out\n", tag, d->format, d->target, d->width, d->height);
        return;
    }
    char name[160], f[16];
    const char *format = texel_format_name(t->format, f), *why = no_copy;
    snprintf(name, sizeof name, "pass_%04d_%s_%ux%u_%d_%s", number, tag, t->width, t->height, (int)t->format, format);
    Source s = whole(t->image, t->format, t->aspect, t->level, t->base_layer, t->width, t->height, 1);
    if (t->blocks) {   // drawn through a view with one texel per block: the copy's extent counts the image's texels
        s.extent.width = at_level(d->width, t->level), s.extent.height = at_level(d->height, t->level);
        if (t->is3d) s.layer = 0, s.z = t->base_layer;
    }
    if (!why && t->samples > 1) why = "multisampled";
    if (!why && t->is3d && !t->blocks) why = "3D slice (the volume is dumped as lut<id> where it is sampled)";
    if (!why) why = image_copy(ex, &s, name);
    fprintf(passes, "  %s: nvn %#x %s(%d) %ux%u level %u layers %u+%u samples %u addr %#llx ", tag, t->nvn_format, format,
            (int)t->format, t->width, t->height, t->level, t->base_layer, t->layers, t->samples, (ull)(uintptr_t)t->tex->mem);
    log_picture(name, why);
}

// Numbers the pass or dispatch and decides whether its images are copied.
static int next_number(int repeats) {
    no_copy = copied >= PASSES_COPIED ? "pass cap" : repeats ? "same targets as the previous pass" : NULL;
    copied += !no_copy;
    return numbers++;
}

void vk_dump_pass_end(VkExec *ex) {
    if (!record_begin()) return;
    uint64_t targets = 1;
    for (int i = 0; i <= 8; i++) {
        const VkExecTarget *t = i < 8 ? &ex->color[i] : &ex->depth;
        targets = hash_add(hash_add(targets, (uintptr_t)t->image), (uint64_t)t->level << 32 | t->base_layer);
    }
    int number = next_number(skip_runs && targets == last_targets);
    last_targets = targets;
    fprintf(passes, "pass %04d: render pass, draws %d, area %ux%u layers %u, fence %llu, frame %llu\n", number, draws, ex->pass_w,
            ex->pass_h, ex->pass_layers, (ull)ex->fence, (ull)frame);
    for (int i = 0; i < 8; i++)
        if (ex->color[i].tex) log_target(ex, &ex->color[i], number, (char[3]){'t', (char)('0' + i), 0});
    if (ex->depth.tex) log_target(ex, &ex->depth, number, "td");
    for (int i = 0; i < n_entries; i++) {
        fprintf(passes, "  pipe %d (draws %d): %s", i, entry[i].draws, entry[i].text.s);
        free(entry[i].text.s);
    }
    if (unlisted) fprintf(passes, "  ... %d more draws with other pipeline/texture sets\n", unlisted);
    n_entries = unlisted = draws = 0;
    sampled_copy(ex, number);
    buffer_copy(ex, number);
    record_end();
}

// One storage image a dispatch writes.
static void log_written(VkExec *ex, const VkPipeBinding *b, int number) {
    uint64_t h = handle_at(ex, 5, b->res->slot, 1);
    view_t v;
    int viewed = 0;
    const VkTexImage *t = h ? vk_texture_by_id(NVN_HANDLE_TEX(h), &v, &viewed) : NULL;
    if (!t) return;
    uint32_t level = viewed && v.set_levels ? v.base_level : 0, layer = viewed && v.set_layers ? v.min_layer : 0;
    if (level >= t->levels || layer >= t->layers) return;
    int volume = t->type == VK_IMAGE_TYPE_3D;
    Source s = whole(t->image, t->format, t->aspect, level, layer, at_level(t->width, level), at_level(t->height, level),
                     volume ? at_level(t->depth, level) : 1);
    char name[160], f[16];
    snprintf(name, sizeof name, "pass_%04d_img%d_%ux%u%s_%d_%s", number, b->res->slot, s.w, s.h, s.d > 1 ? "x3d" : "",
             (int)t->format, texel_format_name(t->format, f));
    fprintf(passes, "  writes img slot %d level %u layer %u depth %u ", b->res->slot, level, layer, s.d);
    log_picture(name, t->samples > 1 ? "multisampled" : image_copy(ex, &s, name));
    if (!volume) return;
    // A volume's content is new: it gets another copy where it is sampled next, and none as a sampled one here.
    for (int i = 0; i < n_kept; i++)
        if (kept[i] == t->image) kept[i--] = kept[--n_kept];
    for (int i = 0; i < n_sampled; i++)
        if (sampled[i].image == t->image) sampled[i--] = sampled[--n_sampled];
}

void vk_dump_dispatch(VkExec *ex, const GfxShader *cs, VkPipeline p, const VkPipeInfo *info, const p_dispatch *d) {
    (void)p;
    if (!record_begin()) return;
    int number = next_number(0);
    last_targets = 0;
    Text t = {0};
    log_bindings(&t, ex, info);
    fprintf(passes, "pass %04d: dispatch %dx%dx%d cs %016llx prog %llu caller %#llx, fence %llu\n%s", number, d->x, d->y, d->z,
            (ull)shader_file(cs), (ull)(ex->prog ? ex->prog->serial : 0), (ull)d->caller, (ull)ex->fence, t.s ? t.s : "");
    free(t.s);
    for (uint32_t i = 0; i < info->n_bindings && !no_copy; i++) {
        const VkPipeBinding *b = &info->bindings[i];
        if (b->res && b->kind == GFX_RES_IMG && b->res->flags & 4 && b->type == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)
            log_written(ex, b, number);
    }
    sampled_copy(ex, number);
    buffer_copy(ex, number);
    record_end();
}

// ---- copies and clears between the passes

static void log_storage(const tex_t *t) {
    if (t) fprintf(passes, "addr %#llx nvn-fmt %#x %ux%ux%u", (ull)(uintptr_t)t->mem, t->d.format, t->d.width, t->d.height, t->d.depth);
    else fprintf(passes, "null");
}

static void log_region(const NVNcopyRegion *r) {
    fprintf(passes, "(%d,%d,%d %dx%dx%d)", r->xoffset, r->yoffset, r->zoffset, r->width, r->height, r->depth);
}

void vk_dump_copy(VkExec *ex, uint32_t op, const void *payload) {
    (void)ex;
    if (!record_begin()) return;
    int after = numbers - 1;
    switch (op) {
    case OP_COPY_B2B: {
        const p_copy_b2b *p = payload;
        fprintf(passes, "copy after pass %d: buffer %#llx -> buffer %#llx, %llu bytes\n", after, (ull)p->src, (ull)p->dst, (ull)p->size);
        break;
    }
    case OP_COPY_B2T: case OP_COPY_T2B: {
        const p_copy_b2t *p = payload;
        int in = op == OP_COPY_B2T;
        fprintf(passes, "copy after pass %d: %s buffer %#llx %s texture ", after, in ? "buffer->texture" : "texture->buffer",
                (ull)p->src, in ? "->" : "<-");
        log_storage(p->tex);
        fprintf(passes, " region ");
        log_region(&p->r);
        fprintf(passes, " flags %#x\n", p->flags);
        break;
    }
    case OP_COPY_T2T: {
        const p_copy_t2t *p = payload;
        fprintf(passes, "copy after pass %d: texture ", after);
        log_storage(p->src);
        fputc(' ', passes);
        log_region(&p->sr);
        fprintf(passes, " -> texture ");
        log_storage(p->dst);
        fputc(' ', passes);
        log_region(&p->dr);
        fprintf(passes, " flags %#x\n", p->flags);
        break;
    }
    case OP_CLEAR_TEX: {
        const p_clear_tex *p = payload;
        fprintf(passes, "clear after pass %d: texture ", after);
        log_storage(p->tex);
        fprintf(passes, " region ");
        log_region(&p->r);
        fprintf(passes, " mask %#x\n", p->mask);
        break;
    }
    }
    record_end();
}

// ---- start and end

static int number_of(const char *name) {
    const char *s = cfg_get(name);
    return s ? atoi(s) : 0;
}

static void read_wanted(const char *s) {
    while (s && *s && n_wanted < WANTED) {
        char *e;
        uint32_t a = (uint32_t)strtoul(s, &e, 10), b = *e == 'x' ? (uint32_t)strtoul(e + 1, &e, 10) : 0;
        if (e == s) return;   // not a number: the rest means nothing
        wanted[n_wanted].a = a, wanted[n_wanted++].b = b;
        s = *e == ',' ? e + 1 : "";
    }
}

static void read_follow(const char *s) {
    uint64_t v[6] = {0};
    for (int i = 0; s && *s && i < 6; i++) {
        char *e;
        v[i] = strtoull(s, &e, 0);
        s = *e == ':' ? e + 1 : "";
    }
    if (!v[1] || !(bufs = create("bufs.txt", "w"))) return;
    follow.addr = v[0], follow.size = v[1], follow.off = v[2], follow.w = (uint32_t)v[4], follow.h = (uint32_t)v[5];
    follow.stride = follow.w && follow.h ? v[3] & ~3ull : 0;
}

void vk_dump_init(void) {
    dump_at = moment_of(cfg_get("TOTK_DUMP"));
    if (!dump_at.frame && dump_at.us < 0) return;
    log_at = moment_of(cfg_get("TOTK_DUMP_LOG"));
    skip_runs = number_of("TOTK_DUMP_SKIP_RUNS") != 0;
    int rows = number_of("TOTK_DUMP_UBO");
    ubo_rows = rows < 0 ? 0 : rows == 1 ? 16 : rows > 4096 ? 4096 : rows;
    read_wanted(cfg_get("TOTK_DUMP_TEX"));
    const char *d = cfg_get("TOTK_DUMP_DIR");
    snprintf(folder, sizeof folder, "%s", d && *d ? d : "dump");
    char made[sizeof folder];
    memcpy(made, folder, sizeof made);
    plat_file_mkdir_p(made);
    passes = create("passes.txt", "w"), images = create("images.txt", "w");
    if (!passes || !images) rt_fatal("vk_dump: cannot write to %s", folder);
    read_follow(cfg_get("TOTK_DUMP_BUF"));
    vk_dump_armed = 1;
    if (dump_at.frame) rt_log("vk_dump: frame %llu goes to %s", (ull)dump_at.frame, folder);
    else rt_log("vk_dump: the first frame from world %.3f s on goes to %s", (double)dump_at.us / 1e6, folder);
}

void vk_dump_present(uint64_t presented) {
    uint64_t next = presented + 1;
    if (!done && (dump_at.us >= 0 || log_at.us >= 0)) {
        int64_t us = frame_step_world_us();
        double sec = (double)us / 1e6;
        if (moment_comes(&log_at, us, next)) rt_log("vk_dump: world %.3f s: frames from %llu logged", sec, (ull)next);
        if (moment_comes(&dump_at, us, next)) rt_log("vk_dump: world %.3f s: frame %llu dumped", sec, (ull)next);
        // to aim the next run's TOTK_DUMP=w<ms> at a frame of this one
        if (log_at.frame && frame_kind(next) != IDLE) rt_log("vk_dump: frame %llu starts at world %.3f s", (ull)next, sec);
    }
    if (done || presented != dump_at.frame) return;
    plat_mutex_lock(&rec_lock);
    done = 1;
    plat_mutex_unlock(&rec_lock);
    vk_sync_finish();   // every copy has landed and is a file
    plat_mutex_lock(&file_lock);
    fclose(images), images = NULL;
    if (bufs) fclose(bufs), bufs = NULL;
    plat_mutex_unlock(&file_lock);
    fclose(passes), passes = NULL;
    rt_log("vk_dump: frame %llu: %d passes and dispatches, at most %llu MB of pictures in %s", (ull)presented, numbers,
           (ull)(picture_bytes >> 20), folder);
}
