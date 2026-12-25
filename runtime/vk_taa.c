// The port's own temporal anti-aliasing (scene_upscaler = taa): for any GPU, without NVIDIA's or AMD's libraries.
//
// It is an engine beside DLSS and FSR (vk_dlaa.c): the scene's jitter, the motion of the camera and of every moving
// object, the place in the frame and the smaller scenes of the dlss modes are theirs. This file adds the one pass that
// blends the frame into the history (taa.comp) and keeps that history, one image a frame in turn.
#include "vk_taa.h"

#include <string.h>

#include "taa_spv.h"
#include "vk_cfx.h"

static struct {
    VkCfxPipe pipe;
    VkCfxImg hist[2];
    int cur;   // written next; the other holds last frame's
} G;

int vk_taa_run(VkCommandBuffer cb, const VkTaaFrame *f) {
    vk_cfx_lock();
    VkPipeline p = vk_cfx_pipe(&G.pipe, taa_spv, sizeof taa_spv, "TAA");
    int fresh[2];
    int ok = p && vk_cfx_image(&G.hist[0], f->ow, f->oh, VK_FORMAT_R16G16B16A16_SFLOAT, &fresh[0]) &&
             vk_cfx_image(&G.hist[1], f->ow, f->oh, VK_FORMAT_R16G16B16A16_SFLOAT, &fresh[1]);
    if (ok) {
        float pc[8] = {(float)f->w, (float)f->h, (float)f->ow, (float)f->oh, f->jx, f->jy,
                       f->reset || fresh[0] || fresh[1] ? 1.0f : 0.0f, 0};
        VkCfxArgs a = {.src = {f->color, f->depth, f->motion, G.hist[!G.cur].view}, .dst = {f->out, G.hist[G.cur].view},
                       .pc = pc, .pc_bytes = sizeof pc};
        vk_cfx_barrier(cb);
        vk_cfx_run(cb, p, &a, (f->ow + 7) / 8, (f->oh + 7) / 8);
        vk_cfx_barrier(cb);
        G.cur = !G.cur;
    }
    vk_cfx_unlock();
    return ok;
}

void vk_taa_release(void) {
    if (!vk_ctx()) return;
    vk_cfx_pipe_free(&G.pipe);
    vk_cfx_image_free(&G.hist[0]), vk_cfx_image_free(&G.hist[1]);
    memset(&G, 0, sizeof G);
}
