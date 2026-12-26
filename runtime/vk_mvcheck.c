// TOTK_MV_CHECK=<frames> (test): every so many frames, whether the motion the upscaler gets explains the picture, in one
// "mv_check:" line without screenshots; every TOTAL_EVERY of them one over all so far. mv_measure.h says what the numbers
// mean. The frame before gives its picture, the frame itself its motion before and after the objects, its picture
// and the upscaler's; the completion thread measures them when the GPU is done. A few ms on those frames, nothing on others.
#include "cfg.h"
#include "host.h"
#include "mv_measure.h"
#include "nvn_api.h"
#include "object_motion.h"
#include "texel_image.h"
#include "vk.h"
#include "vk_dlaa.h"
#include "vk_exec.h"
#include <stdio.h>
#include <stdlib.h>

enum { TOTAL_EVERY = 20, LEAST_FRAMES = 4 };
enum { BEFORE, NOW, CAMERA, ALL, SHOWN, COPIES };
typedef struct { VkBuffer buf; VmaAllocation mem; const uint8_t *px; uint64_t room; const TexelFormat *f; uint32_t w, h; } Copy;     // w 0: none

// What the replay fills. At WITH_GPU all of it belongs to the completion thread, but for the shown picture's copy, which
// the replay still records into the same submission.
enum { IDLE, HAS_BEFORE, HAS_CAMERA, WITH_GPU };
static struct {
    int state, shown_due;
    int every;                  // frames; 0 off, -1 not read yet
    uint64_t frames, before_at; // with motion, and the game's frame of the picture before
    uint64_t fence;             // of the submission the completion thread waits for
    float jitter[2], jitter_before[2];
    Copy copy[COPIES];
    char drawn[400];            // omv_drawn
    uint64_t measured, wrong;   // wrong: with objects over 0.5 % of the picture, and a better guess than their vectors
} C = {.every = -1};
static MvMeasure total, one;

static int wanted(void) {
    if (C.every < 0) {
        const char *v = cfg_get("TOTK_MV_CHECK");
        int n = v ? atoi(v) : 0;
        C.every = n <= 0 ? 0 : n < LEAST_FRAMES ? LEAST_FRAMES : n;
        if (C.every) rt_log("mv_check: the motion is measured every %d frames", C.every);
    }
    return C.every;
}

// ---- on the completion thread
static float *numbers(const Copy *c, int channels) {    // luminance, or the first two channels
    size_t n = (size_t)c->w * c->h, size = texel_bytes(c->f);
    float *to = malloc(n * (size_t)channels * sizeof *to), v[4];
    if (!to) return NULL;
    for (size_t i = 0; i < n; i++) {
        texel_read(c->f, c->px + i * size, v);
        if (channels == 2) { to[2 * i] = v[0], to[2 * i + 1] = v[1]; continue; }
        float y = 0.2126f * v[0] + 0.7152f * v[1] + 0.0722f * v[2];
        to[i] = y > 0 && y < 1e6f ? y : 0;
    }
    return to;
}

static void measure(void *unused) {
    (void)unused;
    float *px[COPIES] = {0};
    int ok = 1;
    for (int i = 0; i < COPIES; i++) {
        if (!C.copy[i].w) continue;
        vmaInvalidateAllocation(vk_ctx()->vma, C.copy[i].mem, 0, VK_WHOLE_SIZE);
        ok &= (px[i] = numbers(&C.copy[i], i == CAMERA || i == ALL ? 2 : 1)) != NULL;
    }
    const Copy *now = &C.copy[NOW], *shown = &C.copy[SHOWN];
    MvPictures p = {.w = now->w, .h = now->h, .now = px[NOW], .before = px[BEFORE], .camera = (const float (*)[2])px[CAMERA], .all = (const float (*)[2])px[ALL],
                    .shift = {C.jitter_before[0] - C.jitter[0], C.jitter_before[1] - C.jitter[1]}, .shown = px[SHOWN], .shown_w = shown->w, .shown_h = shown->h,
                    .jitter = {C.jitter[0], C.jitter[1]}};
    if (ok && mv_measure(&p, &one)) {
        char text[1800];
        mv_measure_text(&one, text, sizeof text);
        rt_log("mv_check: #%llu, %ux%u, jitter %.2f %.2f after %.2f %.2f; %s; objects drawn (position banks/changed banks:draws)%s", (unsigned long long)++C.measured,
               p.w, p.h, C.jitter[0], C.jitter[1], C.jitter_before[0], C.jitter_before[1], text, C.drawn);
        mv_measure_add(&total, &one);
        C.wrong += one.objects * 200 > one.pixels && mv_best_object(&one) != MV_O_AS_IS;
        if (C.measured % TOTAL_EVERY == 0) {
            mv_measure_text(&total, text, sizeof text);
            rt_log("mv_check total: %llu frames, in %llu another guess at the objects' part was better; %s", (unsigned long long)C.measured, (unsigned long long)C.wrong, text);
        }
    }
    for (int i = 0; i < COPIES; i++) free(px[i]);
    __atomic_store_n(&C.state, IDLE, __ATOMIC_RELEASE);
}

// ---- in the replay
static int take(VkCommandBuffer cb, int which, VkImage img, VkFormat format, uint32_t level, uint32_t layer, uint32_t w, uint32_t h) {
    Copy *c = &C.copy[which];
    c->w = 0;
    if (!(c->f = texel_format(format))) return 0;
    uint64_t bytes = (uint64_t)w * h * texel_bytes(c->f);
    if (c->room < bytes) {
        if (c->buf) vk_defer_buffer(c->buf, c->mem);
        *c = (Copy){.f = c->f};
        VkBufferCreateInfo b = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = bytes, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
        VmaAllocationCreateInfo a = {.usage = VMA_MEMORY_USAGE_AUTO, .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT};
        VmaAllocationInfo i;
        if (vmaCreateBuffer(vk_ctx()->vma, &b, &a, &c->buf, &c->mem, &i) != VK_SUCCESS) {
            rt_log("mv_check: no memory for a copy of %ux%u: off", w, h);
            *c = (Copy){0};
            C.every = 0;
            return 0;
        }
        c->px = i.pMappedData, c->room = bytes;
    }
    VkMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT,
                          .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT, .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &b};
    VkBufferImageCopy r = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, layer, 1}, .imageExtent = {w, h, 1}};
    vkCmdPipelineBarrier2(cb, &d);
    vkCmdCopyImageToBuffer(cb, img, VK_IMAGE_LAYOUT_GENERAL, c->buf, 1, &r);
    // The CPU reads the copy, and what is recorded next may write the image
    b.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT, b.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_2_HOST_BIT;
    b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT | VK_ACCESS_2_HOST_READ_BIT;
    vkCmdPipelineBarrier2(cb, &d);
    c->w = w, c->h = h;
    return 1;
}

void vk_mvcheck_camera(VkCommandBuffer cb, VkImage mv, uint32_t w, uint32_t h, float jx, float jy) {
    if (!wanted()) return;
    C.frames++;
    if (__atomic_load_n(&C.state, __ATOMIC_ACQUIRE) == WITH_GPU) return;
    const Copy *before = &C.copy[BEFORE];
    int next = C.state == HAS_BEFORE && C.before_at + 1 == __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED) && before->w == w && before->h == h;
    C.state = next && take(cb, CAMERA, mv, VK_FORMAT_R16G16_SFLOAT, 0, 0, w, h) ? HAS_CAMERA : IDLE;
    C.jitter[0] = jx, C.jitter[1] = jy;
}

void vk_mvcheck_final(VkCommandBuffer cb, uint64_t fence, VkImage mv, VkImage cimg, VkFormat cfmt, uint32_t level, uint32_t layer, uint32_t w, uint32_t h, float jx, float jy) {
    if (!wanted() || __atomic_load_n(&C.state, __ATOMIC_ACQUIRE) == WITH_GPU) return;
    int due = C.state == HAS_CAMERA && C.copy[BEFORE].f == texel_format(cfmt);
    C.state = IDLE;
    if (due) {
        if (!take(cb, ALL, mv, VK_FORMAT_R16G16_SFLOAT, 0, 0, w, h) || !take(cb, NOW, cimg, cfmt, level, layer, w, h)) return;
        C.copy[SHOWN].w = 0, C.shown_due = 1, C.fence = fence;
        snprintf(C.drawn, sizeof C.drawn, "%s", omv_drawn());
        __atomic_store_n(&C.state, WITH_GPU, __ATOMIC_RELEASE);
        vk_completion_add(fence, measure, NULL);
    } else if ((C.frames + 1) % (uint64_t)C.every == 0 && take(cb, BEFORE, cimg, cfmt, level, layer, w, h)) {
        C.before_at = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
        C.jitter_before[0] = jx, C.jitter_before[1] = jy;
        C.state = HAS_BEFORE;
    }
}

void vk_mvcheck_output(VkCommandBuffer cb, VkImage out, uint32_t ow, uint32_t oh) {
    if (!C.shown_due) return;
    C.shown_due = 0;
    if (vk_sync_fence_done() >= C.fence) return;    // a later submission: it is being measured without
    take(cb, SHOWN, out, VK_FORMAT_R16G16B16A16_SFLOAT, 0, 0, ow, oh);
}
