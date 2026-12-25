// Adaptive exposure (TOTK_AUTO_EXPOSURE, percent, 0 = off): the picture grows darker in glaring light and brighter in
// the dark, as an eye or a camera adapts, over TOTK_AUTO_EXPOSURE_TIME seconds.
//
// It runs at the scene's end with the other late effects (vk_scene.c), on linear light before the bloom and the
// tonemap: SDR and HDR get the same change, and highlights come back out of white when it darkens, which a change after
// the tonemap could not do. exposure.comp measures the scene and moves the exposure in a small buffer, then scales the
// scene by it. No value waits for the CPU; the buffer is host-visible only for the log line below.
//
// The strength is the share of the way to an even brightness (AIM) the exposure goes: at 100 noon and midnight would
// look alike, so TOTK_AUTO_EXPOSURE_DARKEN and _BRIGHTEN cap the change in stops, each a doubling or a halving.
#include "vk_exposure.h"

#include <math.h>
#include <string.h>

#include "cfg.h"
#include "exposure_spv.h"
#include "host.h"
#include "platform/platform.h"
#include "vk_cfx.h"
#include "vk_exec.h"
#include "vk_prof.h"

// log2 of the scene brightness left as it is, between the two measured on Hateno's hill: 2^-0.6 on a clear afternoon and
// about 2^-3 at midnight. Day grows darker by as much as night grows brighter.
#define AIM (-1.8f)

static struct {
    VkCfxPipe pipe;
    VkCfxImg img;
    VkBuffer buf;
    VmaAllocation mem;
    float *map;          // exposure.comp's State: ev, mean, target, started
    uint64_t last_ns, log_ns;
} G;

int vk_exposure_wanted(void) {
    static unsigned seen = ~0u;
    static int on;
    unsigned v = cfg_version();
    if (__atomic_load_n(&seen, __ATOMIC_ACQUIRE) != v) {
        __atomic_store_n(&on, cfg_double("TOTK_AUTO_EXPOSURE") > 0, __ATOMIC_RELAXED);
        __atomic_store_n(&seen, v, __ATOMIC_RELEASE);
    }
    return __atomic_load_n(&on, __ATOMIC_RELAXED);
}

static float num(const char *key, float lo, float hi) {
    float v = (float)cfg_double(key);
    return v < lo ? lo : v > hi ? hi : v;
}

static int buffer(void) {
    if (G.buf) return 1;
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 16,
                             .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO,
                                  .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VmaAllocationInfo info;
    if (vmaCreateBuffer(vk_ctx()->vma, &bi, &ai, &G.buf, &G.mem, &info) != VK_SUCCESS) return 0;
    G.map = info.pMappedData;
    memset(G.map, 0, 16);
    vmaFlushAllocation(vk_ctx()->vma, G.mem, 0, 16);
    return 1;
}

void vk_exposure_exec(VkExec *ex, const VkExecJob *j) {
    const VkExecTarget *t = &j->scene;
    if (!vk_exposure_wanted() || !t->img || t->samples != 1) return;
    vk_cfx_lock();
    VkPipeline p = vk_cfx_pipe(&G.pipe, exposure_spv, sizeof exposure_spv, "adaptive exposure");
    VkImageView v = vk_exec_target_view(t->img, t->format, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT, t->level,
                                        t->base_layer, 1, 0);
    if (!p || !v || !buffer() || !vk_cfx_image(&G.img, t->width, t->height, VK_FORMAT_R16G16B16A16_SFLOAT, NULL)) {
        vk_cfx_unlock();
        return;
    }
    uint64_t now = plat_now_ns();
    double dt = G.last_ns ? (double)(now - G.last_ns) * 1e-9 : 1e9;
    G.last_ns = now;
    if (dt > 0.5) G.log_ns = 0;   // switched on: a log line soon
    // 95 % of a change after the set time, whatever the frame rate; after a gap (a load, a pause, switched on again)
    // the new exposure holds at once
    float move = dt > 0.5 ? 1.0f : (float)(1.0 - exp(-dt * 3.0 / num("TOTK_AUTO_EXPOSURE_TIME", 0.1f, 20.0f)));
    float pc[8] = {(float)t->width, (float)t->height, 0, move,
                   num("TOTK_AUTO_EXPOSURE", 0, 100) / 100.0f, AIM, num("TOTK_AUTO_EXPOSURE_DARKEN", 0, 6),
                   num("TOTK_AUTO_EXPOSURE_BRIGHTEN", 0, 6)};
    VkCommandBuffer cb = ex->cb;
    VkProfSpan span = vk_prof_begin(cb, PROF_EXPOSURE);
    VkCfxArgs a = {.src = {v}, .dst = {G.img.view}, .buf = G.buf, .pc = pc, .pc_bytes = sizeof pc};
    vk_cfx_barrier(cb);
    vk_cfx_run(cb, p, &a, 1, 1);
    vk_cfx_barrier(cb);
    pc[2] = 1;
    vk_cfx_run(cb, p, &a, (t->width + 15) / 16, (t->height + 15) / 16);
    vk_cfx_copy(cb, &G.img, t->image, t->level, t->base_layer);
    vk_prof_end(cb, &span, 2);
    vk_texture_storage_written(t->img);   // a write-back snapshot of the scene colour made before is stale
    ex->recorded += 12;
    if (now - G.log_ns > 30000000000ull) {   // a frame or two old, which is near enough to read
        if (G.log_ns) {
            vmaInvalidateAllocation(vk_ctx()->vma, G.mem, 0, 16);
            rt_log("vk: adaptive exposure %+.2f stops, going to %+.2f (scene brightness 2^%.2f)", G.map[0], G.map[2],
                   G.map[1]);
        }
        G.log_ns = G.log_ns ? now : now - 28000000000ull;   // the first line after two seconds
    }
    vk_cfx_unlock();
}

void vk_exposure_release(void) {
    if (!vk_ctx()) return;
    vk_cfx_pipe_free(&G.pipe);
    vk_cfx_image_free(&G.img);
    if (G.buf) vmaDestroyBuffer(vk_ctx()->vma, G.buf, G.mem);
    memset(&G, 0, sizeof G);
}
