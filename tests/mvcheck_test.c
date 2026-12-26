// runtime/vk_mvcheck.c with what it measures with, against a pretended GPU: which frames are copied, that the copies reach
// the CPU, that nothing is touched while they are measured, and what the log says. Arguments: off, often, memory.
#include "cfg.h"
#include "host.h"
#include "nvn_api.h"
#include "object_motion.h"
#include "vk.h"
#include "vk_dlaa.h"
#include "vk_exec.h"
#include "vk_rec.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void failed(int line, const char *c) { printf("line %d: %s\n", line, c); fflush(stdout); _Exit(1); }
#define CHECK(c) ((void)((c) || (failed(__LINE__, #c), 0)))
#include "hazards.h"

static const char *setting = "8";
const char *cfg_get(const char *n) { CHECK(!strcmp(n, "TOTK_MV_CHECK")); return setting; }
GfxStats gfx_counters;
static char said[4096];
static int lines;
void rt_log(const char *f, ...) { va_list a; va_start(a, f); vsnprintf(said, sizeof said, f, a); va_end(a); lines++; }
VkCtx *vk_ctx(void) { static VkCtx c; return &c; }
const char *omv_drawn(void) { return " 3/1:7"; }

// ---- buffers and images
typedef struct { uint8_t *gpu, *map; uint64_t size; } Buf;
static int live, no_memory, copies;
VkResult vmaCreateBuffer(VmaAllocator v, const VkBufferCreateInfo *c, const VmaAllocationCreateInfo *a, VkBuffer *b, VmaAllocation *m, VmaAllocationInfo *i) {
    (void)v;
    CHECK(c->usage == VK_BUFFER_USAGE_TRANSFER_DST_BIT && a->flags & VMA_ALLOCATION_CREATE_MAPPED_BIT);
    if (no_memory && !--no_memory) return VK_ERROR_OUT_OF_HOST_MEMORY;
    Buf *o = malloc(sizeof *o);
    *o = (Buf){calloc(1, c->size), calloc(1, c->size), c->size}, live++;
    *b = (VkBuffer)o, *m = (VmaAllocation)o, i->pMappedData = o->map;
    return VK_SUCCESS;
}
void vk_defer_buffer(VkBuffer b, VmaAllocation a) { CHECK((void *)b == (void *)a), live--; }
VkResult vmaInvalidateAllocation(VmaAllocator v, VmaAllocation a, VkDeviceSize at, VkDeviceSize n) { (void)v; Buf *b = (Buf *)a; CHECK(!at && n == VK_WHOLE_SIZE); memcpy(b->map, b->gpu, b->size); return VK_SUCCESS; }
typedef struct { uint8_t *px; uint32_t w, h, texel, level, layer; } Image;
void vkCmdPipelineBarrier2(VkCommandBuffer cb, const VkDependencyInfo *d) { CHECK(cb && d->memoryBarrierCount == 1); hz_barrier(d->pMemoryBarriers); }
void vkCmdCopyImageToBuffer(VkCommandBuffer cb, VkImage i, VkImageLayout l, VkBuffer b, uint32_t n, const VkBufferImageCopy *g) {
    const Image *m = (const Image *)i;
    Buf *o = (Buf *)b;
    uint64_t size = (uint64_t)m->w * m->h * m->texel;
    CHECK(cb && l == VK_IMAGE_LAYOUT_GENERAL && n == 1 && !g->bufferOffset && !g->bufferRowLength && g->imageExtent.width == m->w && g->imageExtent.height == m->h && g->imageExtent.depth == 1);
    CHECK(g->imageSubresource.mipLevel == m->level && g->imageSubresource.baseArrayLayer == m->layer && g->imageSubresource.layerCount == 1 && size <= o->size);
    hz_use(m->px, size, HZ_COPY_FROM, 0), hz_use(o->gpu, size, HZ_COPY_TO, HZ_WRITE | HZ_HOST);
    memcpy(o->gpu, m->px, size), copies++;
}

static uint64_t gpu_done;
uint64_t vk_sync_fence_done(void) { return gpu_done; }
static struct { uint64_t fence; void (*fn)(void *); void *arg; } todo;
void vk_completion_add(uint64_t f, void (*fn)(void *), void *arg) { CHECK(!todo.fn && f > gpu_done); todo.fence = f, todo.fn = fn, todo.arg = arg; }
static void complete(uint64_t to) {
    gpu_done = to;
    if (!todo.fn || todo.fence > to) return;
    void (*fn)(void *) = todo.fn;
    todo.fn = NULL, fn(todo.arg);
}

// ---- a scene that moves by whole pixels
enum { MOST = 96 };
static uint8_t scene_px[MOST * MOST * 8], motion_px[MOST * MOST * 4], out_px[4 * MOST * MOST * 8];
static uint16_t half_of(float v) {
    uint16_t s = v < 0 ? 0x8000 : 0;
    int e;
    float m = frexpf(fabsf(v), &e);
    return v == 0 ? 0 : (uint16_t)(s | (e + 14) << 10 | (int)((m * 2 - 1) * 1024));
}
static void colour(uint8_t *at, float v, int size) { uint16_t c[4] = {half_of(v), half_of(v), half_of(v), half_of(1)}; CHECK(size == 8); memcpy(at, c, 8); }
static float pattern(int x, int y) { uint32_t v = (uint32_t)(x + 1000) * 2654435761u ^ (uint32_t)(y + 1000) * 2246822519u; v ^= v >> 13, v *= 3266489917u; return 0.25f + (float)(v >> 20) / 2048; }

static VkFormat format = VK_FORMAT_R16G16B16A16_SFLOAT;
static uint64_t frame_no;
static void frame(uint32_t w, uint32_t h, int upscaled, int motion_too) {     // the scene goes 3 px left a frame, a box in it 2 down; its vectors say so
    uint64_t t = frame_no++;
    __atomic_store_n(&gfx_counters.frames, t, __ATOMIC_RELAXED);
    static Image scene = {scene_px, 0, 0, 8, 2, 1}, motion = {motion_px, 0, 0, 4, 0, 0}, out = {out_px, 0, 0, 8, 0, 0};
    scene.w = motion.w = w, scene.h = motion.h = h, out.w = 2 * w, out.h = 2 * h;
    VkCommandBuffer cb = (VkCommandBuffer)1;
    VkMemoryBarrier2 game = {.srcStageMask = HZ_ALL, .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT, .dstStageMask = HZ_ALL, .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT};
    hz_use(scene_px, sizeof scene_px, HZ_ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, HZ_WRITE | HZ_GAME);
    int by = (int)((t * 2) % 40), box;
#define EACH(W_, H_) for (int y = 0; y < (int)(H_); y++) for (int x = 0; x < (int)(W_); x++)
#define VALUE(x, y) (box = (x) >= 20 && (x) < 60 && (y) >= by + 6 && (y) < by + 36, box ? pattern((x) + 500, (y) - (int)t * 2) : pattern((x) + (int)t * 3, (y)))
    EACH(w, h) colour(scene_px + ((size_t)y * w + (size_t)x) * 8, VALUE(x, y), 8);
    EACH(w, h) { uint16_t v[2] = {half_of(3), 0}; memcpy(motion_px + ((size_t)y * w + (size_t)x) * 4, v, 4); }
    if (motion_too) {
        hz_use(motion_px, sizeof motion_px, HZ_ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, HZ_WRITE | HZ_GAME);
        vk_mvcheck_camera(cb, (VkImage)&motion, w, h, 0, 0);
        hz_use(motion_px, sizeof motion_px, HZ_ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, HZ_WRITE | HZ_GAME);
        EACH(w, h) { float unused = VALUE(x, y); (void)unused; if (box) { uint16_t v[2] = {0, half_of(-2)}; memcpy(motion_px + ((size_t)y * w + (size_t)x) * 4, v, 4); } }
        hz_barrier(&game);
        vk_mvcheck_final(cb, t + 1, (VkImage)&motion, (VkImage)&scene, format, 2, 1, w, h, 0, 0);
        hz_use(scene_px, sizeof scene_px, HZ_ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, HZ_WRITE | HZ_GAME);
    }
    if (upscaled) {
        hz_use(out_px, sizeof out_px, HZ_ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, HZ_WRITE | HZ_GAME);
        EACH(2 * w, 2 * h) colour(out_px + ((size_t)y * 2 * w + (size_t)x) * 8, VALUE(x / 2, y / 2), 8);
        vk_mvcheck_output(cb, (VkImage)&out, 2 * w, 2 * h);
        hz_use(out_px, sizeof out_px, HZ_ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, HZ_WRITE | HZ_GAME);
    }
    hz_host();
}
static int run(int frames, int behind, uint32_t w, uint32_t h) {     // how many were measured, the GPU so many frames behind
    int n = lines;
    for (int i = 0; i < frames; i++) {
        frame(w, h, 1, 1);
        if (frame_no > (uint64_t)behind) complete(frame_no - (uint64_t)behind);
    }
    return lines - n;
}

int main(int argc, char **argv) {
    const char *what = argc > 1 ? argv[1] : "";
    if (!strcmp(what, "off")) {
        setting = rand() & 1 ? "0" : NULL;
        run(40, 0, 80, 72);
        CHECK(!copies && !lines && !live);
        return 0;
    }
    if (!strcmp(what, "often")) {                       // not more often than every four frames
        setting = "1";
        CHECK(run(41, 0, 80, 72) == 1 + 10 && copies == 50 && strstr(said, "#10,"));
        return 0;
    }
    if (!strcmp(what, "memory")) {
        no_memory = 3;
        CHECK(run(30, 0, 80, 72) == 2 && strstr(said, "no memory for a copy of 80x72: off") && copies == 2 && !todo.fn);
        return 0;
    }
    CHECK(run(8, 0, 80, 72) == 2 && copies == 5 && live == 5);
    CHECK(strstr(said, "mv_check: #1, 80x72,") && strstr(said, "best: as they are") && strstr(said, " 3/1:7") && strstr(said, "all 0.0") && strstr(said, "camera moves 3.00 px"));
    CHECK(strstr(said, "shown against drawn: moving by itself 0.000"));
    CHECK(run(8, 0, 80, 72) == 1 && copies == 10 && live == 5);
    // While the GPU is behind nothing is copied over what it holds
    CHECK(run(24, 12, 80, 72) == 1 && copies == 20);
    complete(frame_no);
    int at = copies;
    // Another size: larger ones take the place of the copies' buffers, and a picture before of the old size is no use
    while (frame_no % 8 != 7) run(1, 0, 80, 72);
    CHECK(copies == at + 1 && run(1, 0, 96, 90) == 0 && copies == at + 1);
    CHECK(run(8, 0, 96, 90) == 1 && live == 5 && strstr(said, "96x90"));
    // A frame without the upscaler, a picture that is not read, a frame left out
    while (frame_no % 8) run(1, 0, 80, 72);
    at = copies;
    for (int i = 0; i < 8; i++) frame(80, 72, 0, 1), complete(frame_no);
    CHECK(copies == at + 4 && !strstr(said, "shown against") && strstr(said, "best: as they are"));
    frame(80, 72, 1, 1);
    CHECK(copies == at + 4);                            // the upscaler's picture of a later submission comes too late
    while (frame_no % 8) run(1, 0, 80, 72);
    at = copies, format = VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
    CHECK(run(8, 0, 80, 72) == 0 && copies == at);
    format = VK_FORMAT_R16G16B16A16_SFLOAT;
    for (int i = 0; i < 7; i++) run(1, 0, 80, 72);
    CHECK(copies == at + 1);
    frame_no++;
    CHECK(run(1, 0, 80, 72) == 0 && copies == at + 1);
    // The sum over all, every 20: the box jumps back to the top in two of them, against its vectors
    for (int i = 0; i < 400 && !strstr(said, "total"); i++) run(1, 0, 80, 72);
    CHECK(strstr(said, "mv_check total: 20 frames, in 2 another") && live == 5 && !todo.fn);
    return 0;
}
