// runtime/frame_ring.c, present_pixels.c and img_state.h on a pretend device: the GPU's work takes effect only when a
// test says a fence slot is through, or a little at a time while a reader copies.
// Compile with a runtime file's flags: clang <flags> tests/frame_ring_test.c runtime/frame_ring.c runtime/present_pixels.c -o t
#include "frame_ring.h"
#include "host.h"
#include "present_pixels.h"
#include "vk_color_grade.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void failed(int line, const char *c) { printf("line %d: %s\n", line, c); fflush(stdout); _Exit(1); }
#define CHECK(c) ((c) ? (void)0 : failed(__LINE__, #c))
static uint64_t rs = 88172645463325252ull, clock_ns = 1000;
static uint32_t rnd(uint32_t n) { rs ^= rs << 13, rs ^= rs >> 7, rs ^= rs << 17; return (uint32_t)(rs >> 24) % n; }

static char said[4096];
void rt_log(const char *f, ...) { va_list a; va_start(a, f); vsnprintf(said, sizeof said, f, a); va_end(a); }
uint64_t kern_now_ns(void) { return clock_ns += 7; }
static int locked;
void plat_mutex_lock(PlatMutex *m) { (void)m; CHECK(!locked++); }
void plat_mutex_unlock(PlatMutex *m) { (void)m; CHECK(locked--); }
// The ten-bit converters leave their name behind
static void mark(const uint8_t *in, uint8_t *out, size_t n, int high, int kind) { for (size_t i = 0; i < n * 4; i += 4) out[i] = in[i], out[i + 1] = (uint8_t)kind, out[i + 2] = (uint8_t)high, out[i + 3] = 255; }
void vk_hdr_to_srgb8(const uint8_t *in, uint8_t *out, size_t n, int h) { mark(in, out, n, h, 1); }
void vk_hdr_to_srgb8_fast(const uint8_t *in, uint8_t *out, size_t n, int h) { mark(in, out, n, h, 2); }
void vk_color_sdr10_to_srgb8(const uint8_t *in, uint8_t *out, size_t n, int h) { mark(in, out, n, h, 3); }

static VkCtx ctx;
VkCtx *vk_ctx(void) { return &ctx; }
static int no_blit, images, buffers, made_images, fail_image, fail_buffer, unmapped;
static VkFormat img_format;
static uint32_t img_w, img_h, img_color;
static uint8_t *mem;
static uint64_t mem_bytes;
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFormatProperties(VkPhysicalDevice p, VkFormat f, VkFormatProperties *o) {
    (void)p;
    memset(o, 0, sizeof *o);
    o->optimalTilingFeatures = VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | (no_blit && f != VK_FORMAT_R8G8B8A8_UNORM ? 0 : VK_FORMAT_FEATURE_BLIT_DST_BIT);
}
VkResult vmaCreateBuffer(VmaAllocator a, const VkBufferCreateInfo *b, const VmaAllocationCreateInfo *c, VkBuffer *o, VmaAllocation *m, VmaAllocationInfo *i) {
    (void)a, (void)c;
    *o = (VkBuffer)(uintptr_t)99;
    if (fail_buffer) return VK_ERROR_OUT_OF_HOST_MEMORY;
    CHECK(!buffers++ && b->usage == VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    *o = (VkBuffer)(uintptr_t)5, *m = (VmaAllocation)(uintptr_t)6, mem = calloc(1, mem_bytes = b->size), i->pMappedData = unmapped ? NULL : mem;
    return VK_SUCCESS;
}
void vmaDestroyBuffer(VmaAllocator a, VkBuffer b, VmaAllocation m) { (void)a; CHECK((uintptr_t)b == 5 && (uintptr_t)m == 6 && buffers--); free(mem); }
VkResult vmaCreateImage(VmaAllocator a, const VkImageCreateInfo *c, const VmaAllocationCreateInfo *w, VkImage *o, VmaAllocation *m, VmaAllocationInfo *i) {
    (void)a, (void)w, (void)i;
    *o = (VkImage)(uintptr_t)99;
    if (fail_image) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    CHECK(!images++ && c->usage == (VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT));
    made_images++, img_format = c->format, img_w = c->extent.width, img_h = c->extent.height;
    *o = (VkImage)(uintptr_t)7, *m = (VmaAllocation)(uintptr_t)8;
    return VK_SUCCESS;
}
void vmaDestroyImage(VmaAllocator a, VkImage i, VmaAllocation m) { (void)a; CHECK((uintptr_t)i == 7 && (uintptr_t)m == 8 && images--); }

// Two images: 3 the screen, 7 the ring's. What a barrier must have made ready for the next command on each.
static struct { VkImageLayout layout; VkAccessFlags2 ready; } st[8];
static int host_barrier_due, barriers;
static const int *want_from;
static struct { int on, w, h; uint64_t at; uint8_t color; } job[4];   // what each fence slot's submission will write
static int cur_fence;
VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier2(VkCommandBuffer cb, const VkDependencyInfo *d) {
    (void)cb, barriers++;
    if (d->memoryBarrierCount) {
        const VkMemoryBarrier2 *m = d->pMemoryBarriers;
        CHECK(host_barrier_due-- && m->srcAccessMask == VK_ACCESS_2_TRANSFER_WRITE_BIT && m->srcStageMask & VK_PIPELINE_STAGE_2_TRANSFER_BIT);
        CHECK(m->dstStageMask & VK_PIPELINE_STAGE_2_HOST_BIT && m->dstAccessMask & VK_ACCESS_2_HOST_READ_BIT);
        return;
    }
    CHECK(d->imageMemoryBarrierCount == 1);
    const VkImageMemoryBarrier2 *b = d->pImageMemoryBarriers;
    const int i = (int)(uintptr_t)b->image;
    CHECK(i == 3 || i == 7);
    CHECK(b->oldLayout == VK_IMAGE_LAYOUT_UNDEFINED ? i == 7 : b->oldLayout == st[i].layout);
    CHECK(b->srcStageMask & VK_PIPELINE_STAGE_2_TRANSFER_BIT);   // both images were last used by copies
    if (st[i].ready & IMG_WRITES && b->oldLayout) CHECK(b->srcAccessMask & st[i].ready);
    st[i].layout = b->newLayout, st[i].ready = b->dstAccessMask;
}
VKAPI_ATTR void VKAPI_CALL vkCmdBlitImage(VkCommandBuffer cb, VkImage s, VkImageLayout sl, VkImage d, VkImageLayout dl, uint32_t n, const VkImageBlit *r, VkFilter f) {
    (void)cb;
    CHECK((uintptr_t)s == 3 && (uintptr_t)d == 7 && n == 1 && f == VK_FILTER_LINEAR);
    CHECK(sl == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL && st[3].layout == sl && st[3].ready == VK_ACCESS_2_TRANSFER_READ_BIT);
    CHECK(dl == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL && st[7].layout == dl && st[7].ready == VK_ACCESS_2_TRANSFER_WRITE_BIT);
    CHECK(r->srcOffsets[0].x == want_from[0] && r->srcOffsets[0].y == want_from[1] && r->srcOffsets[1].x == want_from[0] + want_from[2] &&
          r->srcOffsets[1].y == want_from[1] + want_from[3] && r->srcOffsets[1].z == 1);
    CHECK(!r->dstOffsets[0].x && !r->dstOffsets[0].y && r->dstOffsets[1].z == 1);
    job[cur_fence].w = r->dstOffsets[1].x, job[cur_fence].h = r->dstOffsets[1].y;
    CHECK(job[cur_fence].w <= (int)img_w && job[cur_fence].h <= (int)img_h);
}
VKAPI_ATTR void VKAPI_CALL vkCmdCopyImageToBuffer(VkCommandBuffer cb, VkImage s, VkImageLayout l, VkBuffer b, uint32_t n, const VkBufferImageCopy *r) {
    (void)cb;
    CHECK((uintptr_t)s == 7 && (uintptr_t)b == 5 && n == 1 && l == st[7].layout && l == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    CHECK((int)r->imageExtent.width == job[cur_fence].w && (int)r->imageExtent.height == job[cur_fence].h && !r->bufferRowLength);
    job[cur_fence].at = r->bufferOffset, job[cur_fence].on = 1, job[cur_fence].color = (uint8_t)img_color;
    host_barrier_due++;
}
static void gpu(int fence) {   // the submission of a fence slot runs
    if (!job[fence].on) return;
    const uint64_t n = (uint64_t)job[fence].w * (uint64_t)job[fence].h * 4;
    CHECK(job[fence].at + n <= mem_bytes);
    for (uint64_t i = 0; i < n; i++) mem[job[fence].at + i] = (uint8_t)(job[fence].color + i % 4);
    job[fence].on = 0;
}

static FrameRing ring = {.name = "test pictures", .max_w = 32, .max_h = 20, .slots = 5};
static int race;               // while the reader copies: 1 the next picture is recorded over it and drawn, 2 another slot's
static void shoot(uint64_t key, int fence, int w, int h, int hdr) {
    const int from[4] = {rnd(9), rnd(9), 100 + rnd(9), 50 + rnd(9)};
    ImgState src = {(VkImage)(uintptr_t)3, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT};
    st[3].layout = src.layout, st[3].ready = src.write;
    want_from = from, cur_fence = fence, img_color = (uint32_t)(key * 37);
    frame_ring_record(&ring, VK_NULL_HANDLE, &src, from, w, h, hdr, key, key + 1000, (unsigned)fence);
    CHECK(!host_barrier_due && src.layout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL && !src.write);
    const int b = barriers;
    img_read_by_copy(VK_NULL_HANDLE, &src);   // a second reader needs no barrier
    CHECK(barriers == b);
}
VkResult vmaInvalidateAllocation(VmaAllocator a, VmaAllocation m, VkDeviceSize o, VkDeviceSize n) {
    (void)a;
    CHECK((uintptr_t)m == 6 && o % (32 * 20 * 4) == 0 && n == 32 * 20 * 4 && o + n <= mem_bytes);
    const int r = race;
    race = 0;
    if (r) shoot(ring.newest + (r == 1 ? ring.slots : 1), 3, 32, 20, 0), gpu(3);
    return VK_SUCCESS;
}

static uint8_t px[32 * 20 * 4];
static int good(uint64_t key, int w, int h) {   // the picture of key, complete and in RGBA
    RingPicture p;
    if (!frame_ring_read(&ring, key, px, &p)) return 0;
    CHECK(!locked && p.w == w && p.h == h && p.frame == key + 1000 && p.time_ns > 1000 && p.time_ns <= clock_ns);
    const uint8_t c = (uint8_t)(key * 37);
    const int high = p.format == VK_FORMAT_B8G8R8A8_UNORM;
    for (int i = 0; i < w * h * 4; i += 4)
        CHECK(px[i] == (uint8_t)(c + (high ? 2 : 0)) && px[i + 1] == (uint8_t)(c + 1) && px[i + 2] == (uint8_t)(c + (high ? 0 : 2)) && px[i + 3] == 255);
    return 1;
}

int main(int argc, char **argv) {
    RingPicture p;
    const VkFormat bgra = VK_FORMAT_B8G8R8A8_UNORM;
    if (argc > 1) {   // memory refused: `buffer`, `mapping`, `image`. Off for good, nothing leaks, one line in the log
        fail_buffer = *argv[1] == 'b', unmapped = *argv[1] == 'm', fail_image = *argv[1] == 'i';
        CHECK(!frame_ring_ready(&ring, bgra) && strstr(said, "test pictures off"));
        fail_buffer = unmapped = fail_image = 0, *said = 0;
        CHECK(!frame_ring_ready(&ring, bgra) && !*said && !frame_ring_read(&ring, 1, px, &p));
        frame_ring_free(&ring);
        CHECK(!images && !buffers);
        return 0;
    }
    FrameRing none = {.name = "none"};
    CHECK(!frame_ring_ready(&none, bgra) && !*said);
    CHECK(!frame_ring_read(&ring, 1, px, &p) && !frame_ring_newest(&ring));

    CHECK(frame_ring_ready(&ring, bgra) && frame_ring_ready(&ring, bgra) && made_images == 1 && img_format == bgra);
    CHECK(mem_bytes == 5 * 32 * 20 * 4);
    shoot(1, 0, 32, 18, 0);
    CHECK(!good(1, 32, 18) && !frame_ring_newest(&ring));   // recorded, not through
    gpu(0), frame_ring_finished(&ring, 0);
    CHECK(good(1, 32, 18) && frame_ring_newest(&ring) == 1 && !good(6, 32, 18) && !good(0, 32, 18));
    frame_ring_finished(&ring, 0);                          // nothing waits in that slot now
    CHECK(good(1, 32, 18));
    shoot(6, 1, 30, 20, 0);                                 // the same slot: the old picture is gone at once
    CHECK(!good(1, 32, 18) && !good(6, 30, 20));
    gpu(1), frame_ring_finished(&ring, 1);
    CHECK(good(6, 30, 20) && !good(1, 32, 18));

    // Two submissions on their way to one slot: the first being through does not make its picture readable
    shoot(11, 0, 32, 20, 0), shoot(16, 1, 32, 20, 0);
    gpu(0), frame_ring_finished(&ring, 0);
    CHECK(!good(11, 32, 20) && !good(16, 32, 20));
    gpu(1), frame_ring_finished(&ring, 1);
    CHECK(good(16, 32, 20) && !good(11, 32, 20));

    // A picture recorded a second time is not there again before that submission is through
    shoot(16, 0, 32, 20, 0);
    frame_ring_finished(&ring, 1);
    CHECK(!good(16, 32, 20));
    gpu(0), frame_ring_finished(&ring, 0);
    CHECK(good(16, 32, 20));

    // The present goes on while a reader copies
    race = 1;
    CHECK(!good(16, 32, 20) && !race);
    frame_ring_finished(&ring, 3);
    CHECK(good(21, 32, 20));
    race = 2;
    CHECK(good(21, 32, 20));
    frame_ring_finished(&ring, 3);
    CHECK(good(22, 32, 20) && good(21, 32, 20));

    // Another screen format: a new image, and the pictures of before still come out in their own format
    CHECK(frame_ring_ready(&ring, VK_FORMAT_R8G8B8A8_UNORM) && made_images == 2);
    shoot(23, 0, 8, 6, 0), gpu(0), frame_ring_finished(&ring, 0);
    CHECK(good(23, 8, 6) && good(22, 32, 20));
    const struct { VkFormat f; int hdr, kind, high; } ten[] = {{VK_FORMAT_A2B10G10R10_UNORM_PACK32, 0, 3, 0}, {VK_FORMAT_A2R10G10B10_UNORM_PACK32, 0, 3, 1},
                                                               {VK_FORMAT_A2B10G10R10_UNORM_PACK32, 1, 2, 0}, {VK_FORMAT_A2R10G10B10_UNORM_PACK32, 1, 2, 1}};
    for (int i = 0; i < 4; i++) {
        CHECK(frame_ring_ready(&ring, ten[i].f) && img_format == ten[i].f);
        shoot(24, 0, 8, 6, ten[i].hdr), gpu(0), frame_ring_finished(&ring, 0);
        CHECK(frame_ring_read(&ring, 24, px, &p) && px[1] == ten[i].kind && px[2] == ten[i].high && px[8 * 6 * 4 - 3] == ten[i].kind);
    }
    present_pixels_to_srgb(px, px, 1, ten[3].f, 1, 0);
    CHECK(px[1] == 1);
    no_blit = 1;                                            // or RGBA8, where the GPU cannot scale into the format
    CHECK(frame_ring_ready(&ring, ten[0].f) && img_format == VK_FORMAT_R8G8B8A8_UNORM);
    no_blit = 0;
    CHECK(frame_ring_ready(&ring, VK_FORMAT_R16G16B16A16_SFLOAT) && img_format == VK_FORMAT_R8G8B8A8_UNORM);
    CHECK(frame_ring_ready(&ring, VK_FORMAT_B8G8R8A8_SRGB) && img_format == VK_FORMAT_B8G8R8A8_SRGB && present_pixels_known(VK_FORMAT_R8G8B8A8_SRGB));

    // The device goes and comes back: nothing of before is handed out, nothing leaks
    shoot(25, 1, 8, 6, 0);
    frame_ring_free(&ring);
    CHECK(!images && !buffers && !locked && !good(24, 8, 6));
    memset(job, 0, sizeof job);
    CHECK(frame_ring_ready(&ring, bgra));
    frame_ring_finished(&ring, 1);
    CHECK(!good(25, 8, 6) && !good(24, 8, 6));

    // Many frames, keys with gaps, two fence slots in turn, read at any moment: exactly the newest of each slot is there
    uint64_t holds[5] = {0}, writing[5] = {0}, in[2] = {0}, key = 30;
    int size[5][2] = {{0}};
    for (int i = 0; i < 20000; i++) {
        const int f = i & 1;
        gpu(f), frame_ring_finished(&ring, (unsigned)f);
        if (in[f] && writing[in[f] % 5] == in[f]) holds[in[f] % 5] = in[f];
        key += 1 + rnd(4) * rnd(3), in[f] = 0;
        if (rnd(4)) {
            const int w = 2 + 2 * (int)rnd(16), h = 2 + 2 * (int)rnd(10);
            shoot(key, f, w, h, 0), in[f] = writing[key % 5] = key, holds[key % 5] = 0, size[key % 5][0] = w, size[key % 5][1] = h;
        }
        for (int s = 0; s < 5; s++) CHECK(good(key - (uint64_t)s, size[(key - (uint64_t)s) % 5][0], size[(key - (uint64_t)s) % 5][1]) == (holds[(key - (uint64_t)s) % 5] == key - (uint64_t)s));
    }
    frame_ring_free(&ring);
    CHECK(!images && !buffers);
    puts("frame ring: order, races, formats, refusals and release passed");
    return 0;
}
