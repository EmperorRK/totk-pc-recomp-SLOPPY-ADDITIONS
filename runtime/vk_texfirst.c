// The first moment of an image: see vk_texfirst.h.
#include "vk_texfirst.h"
#include <stdlib.h>
#include <string.h>
#include "host.h"
#include "nvn_tex.h"
#include "vk_exec.h"
#include "vk_rec.h"
#include "vk_teximage.h"

enum { SAVED = 8 };   // images kept over one start at most

static int plain(const VktTex *x) { return !x->f->depth && !x->f->stencil && x->img->samples <= 1; }

// Into the only layout our images have. Waits for `from`, and `to` waits for it.
static void lay_out(VkCommandBuffer cb, const VktTex *x, VkPipelineStageFlags2 from, VkAccessFlags2 made, VkPipelineStageFlags2 to, VkAccessFlags2 need) {
    VkImageMemoryBarrier2 b = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask = from, .srcAccessMask = made, .dstStageMask = to, .dstAccessMask = need,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = x->img->image, .subresourceRange = {x->img->aspect, 0, x->img->levels, 0, x->img->layers},
    };
    vkCmdPipelineBarrier2(cb, &(VkDependencyInfo){.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &b});
}

// It waits for all that ran before, for that may still use the memory. Without the wait NVIDIA's driver laid the image out in the
// middle of earlier passes, and what those had drawn came back as tiles of garbage: the scene flashed purple and white when
// Ascend started or the ability wheel closed.
static void begin(VkCommandBuffer cb, const VktTex *x) {
    const VkTexImage *m = x->img;
    VkImageSubresourceRange all = {m->aspect, 0, m->levels, 0, m->layers};
    lay_out(cb, x, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, VKT_ANY);
    if (x->f->depth || x->f->stencil) {
        // The game copies depth between targets without the stencil, which must not be leftovers then.
        VkClearDepthStencilValue none = {0};
        vkCmdClearDepthStencilImage(cb, m->image, VK_IMAGE_LAYOUT_GENERAL, &none, 1, &all);
    } else if (!m->mirrored && !m->bound && vk_fix_zero() && !vkx_block_format(x->f->vk)) {
        // Memory of its own stands for a piece of the pool, which starts at zero. An image on the pool's memory shows what is there, and
        // a mirrored one gets its texels from the CPU.
        VkClearColorValue none = {0};
        vkCmdClearColorImage(cb, m->image, VK_IMAGE_LAYOUT_GENERAL, &none, 1, &all);
    } else {
        return;
    }
    vkt_wait(cb, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VKT_ANY);
}

// All of an image's first levels and layers, one behind the other in a buffer.
typedef struct { uint32_t n; uint64_t bytes; VkBuffer buf; VkBufferImageCopy *g; } Whole;
static int whole(const VktTex *x, uint32_t levels, uint32_t layers, Whole *w) {
    VkcForm f;
    *w = (Whole){.n = levels * layers};
    if (!plain(x) || !vkc_form(x->t->d.format, x->f, &f) || f.stands_in) return 0;   // a stand-in's blocks have no size to go by
    VkcPart *p = malloc(w->n * sizeof *p);
    w->g = malloc(w->n * sizeof *w->g);
    if (!p || !w->g) rt_fatal("vk: out of memory for the copies of an image");
    VkcShape s = {x->img->width, x->img->height, x->img->depth, levels, layers};
    w->bytes = vkc_parts(&s, f.image, 1, p);
    for (uint32_t k = 0; k < w->n; k++) w->g[k] = vkc_copy(&p[k], f.image, VK_IMAGE_ASPECT_COLOR_BIT);
    free(p);
    if ((w->buf = vk_exec_inline_buffer(w->bytes))) return 1;   // it goes when the submission is done
    free(w->g);
    return 0;
}

int vkf_alike(const VktTex *a, const VktTex *b) {
    const VkTexImage *p = a->img, *q = b->img;
    if (!plain(a) || !plain(b) || p->type != q->type) return 0;
    if (p->width != q->width || p->height != q->height || p->depth != q->depth) return 0;
    if (a->t->L.size != b->t->L.size || nvn_tex_is_linear(&a->t->d) != nvn_tex_is_linear(&b->t->d)) return 0;
    VkcForm f, g;
    if (!vkc_form(a->t->d.format, a->f, &f) || !vkc_form(b->t->d.format, b->f, &g) || f.stands_in || g.stands_in) return 0;
    return f.image.bw == g.image.bw && f.image.bh == g.image.bh && f.image.bytes == g.image.bytes;
}

// By way of a buffer: the two images may lie on the same memory, where Vulkan has no copy from one to the other, and x is laid
// out only when the texels are out of it.
int vkf_take(const VktTex *x, const VktTex *from) {
    const VkTexImage *a = x->img, *b = from->img;
    int reopen;
    Whole w;
    VkCommandBuffer cb = vk_exec_inline_begin(&reopen);
    if (!cb) return 0;
    int ok = whole(x, a->levels < b->levels ? a->levels : b->levels, a->layers < b->layers ? a->layers : b->layers, &w);
    if (ok) {
        vkt_wait(cb, VKT_ANY, VKT_COPY_READ);
        vkCmdCopyImageToBuffer(cb, b->image, VK_IMAGE_LAYOUT_GENERAL, w.buf, w.n, w.g);
        vkt_wait(cb, VKT_COPY_WRITE, VKT_COPY_READ);
        lay_out(cb, x, VKT_COPY_WRITE, VKT_COPY_WRITE);
        vkCmdCopyBufferToImage(cb, w.buf, a->image, VK_IMAGE_LAYOUT_GENERAL, w.n, w.g);
        vkt_wait(cb, VKT_COPY_WRITE, VKT_ANY);
        free(w.g);
    }
    vk_exec_inline_end(reopen);
    return ok;
}

// The upload batch, which takes the start, runs ahead of the submission being recorded, and there a start harms nobody: what it
// may write over is older. Two cases are otherwise.
//   A chunk of a chunked replay: the chunks before it may be with the GPU already, and what they drew on the same memory is for the
//     chunks behind it to read. It records the start at its own place in the replay. With the batch, clearing the depth targets for
//     the item pictures left a black strip beside the quick menu for a frame.
//   A submission in parts: the batch runs behind the parts the GPU has. What they wrote is copied out before and back in after, which
//     is what the submission had without parts. On a GTX 1080 Ti a target drawn in one part had black blocks in the next (issue #168),
//     an RTX 4090 changed 130 of 400 such images, and AMD's Windows driver put zeros over 97 % of one.
int vkf_start(const VktTex *x, const VktTex *before, int n) {
    int reopen;
    VkCommandBuffer cb = x->img->bound && vk_exec_replay_pos() != UINT32_MAX ? vk_exec_inline_begin(&reopen) : VK_NULL_HANDLE;
    if (cb) {
        begin(cb, x);
        vk_exec_inline_end(reopen);
        return 0;
    }
    static volatile int32_t logged;
    VkDevice dev = vk_ctx()->device;
    VkImage img[SAVED];
    Whole w[SAVED];
    int k = 0;
    uint64_t lo = x->img->addr, bytes = 0;
    VkMemoryRequirements mine, its;
    if (n) vkGetImageMemoryRequirements(dev, x->img->image, &mine);
    cb = vk_upload_begin();
    for (int i = 0; i < n && k < SAVED; i++) {
        const VkTexImage *o = before[i].img;
        vkGetImageMemoryRequirements(dev, o->image, &its);
        if (o->addr >= lo + mine.size || lo >= o->addr + its.size || !whole(&before[i], o->levels, o->layers, &w[k])) continue;
        if (!k) vkt_wait(cb, VKT_ANY, VKT_COPY_READ);
        vkCmdCopyImageToBuffer(cb, o->image, VK_IMAGE_LAYOUT_GENERAL, w[k].buf, w[k].n, w[k].g);
        bytes += w[k].bytes;
        img[k++] = o->image;
    }
    begin(cb, x);
    if (k) vkt_wait(cb, VKT_ANY, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT);
    for (int i = 0; i < k; i++) {
        vkCmdCopyBufferToImage(cb, w[i].buf, img[i], VK_IMAGE_LAYOUT_GENERAL, w[i].n, w[i].g);
        free(w[i].g);
    }
    if (k) {
        vkt_wait(cb, VKT_COPY_WRITE, VKT_ANY);
        vkx_log(&logged, "texture %#llx (%ux%u fmt %#x) made after a part of its submission went to the GPU: saved %d images on its memory (%.2f MiB)",
                (unsigned long long)lo, x->img->width, x->img->height, x->t->d.format, k, (double)bytes / 1048576);
    }
    vk_upload_end();
    return k;
}
