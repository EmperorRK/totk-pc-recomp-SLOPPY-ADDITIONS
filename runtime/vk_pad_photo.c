// Purah Pad photos. At the shutter the game draws the finished picture, before its HUD, into a 1280x720 RGB10A2 target
// with a plain one-texture copy, and that target becomes the album's JPEG. The copy takes one bilinear sample per photo
// pixel: from a 1920x1080 picture edges come out rough, and from 3840x2160 eight of nine pixels are left out (frame
// dumps of 1.2.1 at both sizes, 2026-12-23). The JPEG itself is at quality 98 already. So that one draw gets a fragment
// shader that weighs all the pixels it covers (shaders/pad_photo.frag). The photo keeps its size and format, which the
// album, the compendium and the photo quests read.
//
// With TOTK_PAD_PHOTO_FULL the whole picture is copied at that draw as well. It waits in memory until the game writes
// the photo into its album (fs_host.c open_file) and is then saved as a PNG in screenshots/; a photo the player throws
// away or takes again leaves no file.
#include "vk_pad_photo.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "cfg.h"
#include "gfx.h"
#include "host.h"
#include "platform/platform.h"
#include "screenshot.h"
#include "vk_exec.h"
#include "vk_pass.h"

#include "pad_photo_spv.h"
static const char PAD_PHOTO_RES[] =
    "{\"key\":\"pad_photo\",\"stage\":\"ps\",\"notes\":[],\"cbufs\":[],\"sbufs\":[],\"textures\":["
    "{\"binding\":1,\"type\":3,\"format\":\"Unknown\",\"cbuf_slot\":-1,\"handle\":8,\"array\":1,\"separate\":false,"
    "\"flags\":0}],\"images\":[]}";
static const GfxShader *photo_fs;

static void photo_init(void *arg) {
    (void)arg;
    if (!rt_knob("PAD_PHOTO_FILTER", "1")) return;   // 0 (test): the game's own copy
    photo_fs = gfx_shader_own(pad_photo_spv, sizeof pad_photo_spv / 4, PAD_PHOTO_RES);
    if (!photo_fs) rt_log("pad photo: the filter shader failed validation: photos keep the game's copy");
}

// The game's copy reads fragment texture slot 0 and nothing else.
static int plain_copy(const GfxShader *fs) {
    const GfxShaderRes *r;
    return gfx_shader_resources(fs, GFX_RES_TEX, &r) == 1 && !r->separate && r->slot == 0 && r->count <= 1;
}

// ---- the full-size copy

#define KEEP_NS (600ull * 1000000000ull)   // how long a picture waits for the player to keep the photo
#define GPU_NS (10ull * 1000000000ull)

typedef struct {
    VkBuffer buf;
    VmaAllocation alloc;
    uint8_t *px;               // w x h pixels of format, then a word the GPU sets once they are in
    VkDeviceSize bytes;
    VkFormat format;
    uint32_t w, h;
} Full;

static struct {
    PlatMutex lock;
    PlatCond wake;
    PlatThread *thread;
    const VkExec *ex;          // the recording whose photo draw is waiting for its pass to end, and what it reads
    VkImage src;
    VkFormat format;
    uint32_t w, h;
    Full next;                 // the newest picture, not yet with the thread
    int quit;
    volatile int32_t waiting;  // a picture nobody has kept or dropped yet
    volatile int32_t kept;     // the game wrote its photo
} F = {.lock = PLAT_MUTEX_INIT, .wake = PLAT_COND_INIT};

static void full_free(Full *f) {
    if (f->buf) vk_defer_buffer(f->buf, f->alloc);   // once the GPU is past the copy
    memset(f, 0, sizeof *f);
}

// One channel, a half float in the picture's linear light, as an sRGB byte. The album's photo clips at white too.
static uint8_t srgb8(uint32_t half) {
    int e = (int)(half >> 10 & 31), m = (int)(half & 1023);
    if (half & 0x8000 || (e == 31 && m)) return 0;   // negative, NaN
    float v = e == 31 ? 1.0f : e ? ldexpf((float)(1024 + m), e - 25) : ldexpf((float)m, -24);
    if (v > 1.0f) v = 1.0f;
    v = v <= 0.0031308f ? v * 12.92f : 1.055f * powf(v, 1.0f / 2.4f) - 0.055f;
    return (uint8_t)(v * 255.0f + 0.5f);
}

static int full_write(const Full *f, const char *path) {
    size_t n = (size_t)f->w * (size_t)f->h;
    uint8_t *rgba = malloc(n * 4), *lut = malloc(65536);
    int ok = rgba && lut;
    if (ok) {
        for (uint32_t i = 0; i < 65536; i++) lut[i] = srgb8(i);
        for (size_t i = 0; i < n; i++) {
            uint8_t *o = rgba + i * 4;
            if (f->format == VK_FORMAT_B10G11R11_UFLOAT_PACK32) {   // 11 and 10 bit floats have a half's exponent
                uint32_t v;
                memcpy(&v, f->px + i * 4, 4);
                o[0] = lut[(v & 0x7ff) << 4], o[1] = lut[(v >> 11 & 0x7ff) << 4], o[2] = lut[(v >> 22) << 5];
            } else {
                uint16_t v[4];
                memcpy(v, f->px + i * 8, 8);
                o[0] = lut[v[0]], o[1] = lut[v[1]], o[2] = lut[v[2]];
            }
            o[3] = 255;
        }
        ok = rt_write_png_try(path, rgba, f->w, f->h);
    }
    free(lut);
    free(rgba);
    return ok;
}

// The word after the pixels, then the submission that held the copy, whose number is issued by then.
static int full_arrived(const Full *f) {
    VkCtx *c = vk_ctx();
    for (uint64_t t0 = plat_now_ns(); plat_now_ns() - t0 < GPU_NS; plat_sleep_ms(5)) {
        vmaInvalidateAllocation(c->vma, f->alloc, 0, VK_WHOLE_SIZE);
        if (__atomic_load_n((const uint32_t *)(const void *)(f->px + f->bytes), __ATOMIC_ACQUIRE))
            return vk_sync_fence_wait(vk_sync_issued(), GPU_NS);
    }
    return 0;
}

static void full_thread(void *arg) {
    (void)arg;
    plat_thread_priority(PLAT_PRIO_BELOW_NORMAL);
    plat_mutex_lock(&F.lock);
    while (!F.quit) {
        if (!F.next.buf) {
            plat_cond_wait(&F.wake, &F.lock);
            continue;
        }
        uint64_t until = plat_now_ns() + KEEP_NS, now;
        Full f = F.next;   // a newer picture in F.next takes this one's place
        while (!F.quit && !F.kept && F.next.buf == f.buf && (now = plat_now_ns()) < until)
            plat_cond_wait_ns(&F.wake, &F.lock, until - now);
        if (F.next.buf != f.buf) continue;   // full_make freed the older one
        int keep = F.kept;
        memset(&F.next, 0, sizeof F.next);
        F.kept = F.waiting = 0;
        plat_mutex_unlock(&F.lock);
        if (keep) {
            char path[PLAT_PATH_MAX + 64];
            int ok = screenshot_path(path, sizeof path, "_pad") && full_arrived(&f) && full_write(&f, path);
            if (ok) rt_log("pad photo: full-size copy %s (%ux%u)", path, f.w, f.h);
            screenshot_told(ok, path);
        }
        full_free(&f);
        plat_mutex_lock(&F.lock);
    }
    full_free(&F.next);
    plat_mutex_unlock(&F.lock);
}

void vk_pad_photo_kept(const char *path) {
    size_t n = strlen(path);
    if (!__atomic_load_n(&F.waiting, __ATOMIC_ACQUIRE) || n < 10 || strcmp(path + n - 10, "_Photo.jpg")) return;
    plat_mutex_lock(&F.lock);
    if (F.next.buf) F.kept = 1;
    plat_cond_signal(&F.wake);
    plat_mutex_unlock(&F.lock);
}

// F.lock held: a buffer for the picture in F, in place of one still waiting.
static int full_make(void) {
    Full f = {.format = F.format, .w = F.w, .h = F.h};
    f.bytes = (VkDeviceSize)f.w * f.h * (f.format == VK_FORMAT_B10G11R11_UFLOAT_PACK32 ? 4 : 8);
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = f.bytes + 4,
                             .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                  .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VmaAllocationInfo info = {0};
    VkCtx *c = vk_ctx();
    if (vmaCreateBuffer(c->vma, &bi, &ai, &f.buf, &f.alloc, &info) != VK_SUCCESS) return 0;
    f.px = info.pMappedData;
    if (f.px && !F.thread) F.quit = 0, F.thread = plat_thread_new(full_thread, NULL, "pad photo");
    if (!f.px || !F.thread) {
        vmaDestroyBuffer(c->vma, f.buf, f.alloc);
        return 0;
    }
    memset(f.px + f.bytes, 0, 4);
    vmaFlushAllocation(c->vma, f.alloc, f.bytes, 4);
    full_free(&F.next);
    F.next = f, F.kept = 0;
    __atomic_store_n(&F.waiting, 1, __ATOMIC_RELEASE);
    plat_cond_signal(&F.wake);
    return 1;
}

void vk_pad_photo_pass_end(VkExec *ex) {
    plat_mutex_lock(&F.lock);
    if (F.ex != ex) {
        plat_mutex_unlock(&F.lock);
        return;
    }
    F.ex = NULL;
    if (!full_make()) {
        rt_log("pad photo: no memory for the full-size copy");
        plat_mutex_unlock(&F.lock);
        return;
    }
    vk_exec_barrier(ex);
    const VkPipelineStageFlags2 ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, XF = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    VkMemoryBarrier2 mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = ALL,
                           .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT, .dstStageMask = XF,
                           .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &mb};
    vkCmdPipelineBarrier2(ex->cb, &di);
    VkBufferImageCopy bc = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {F.w, F.h, 1}};
    vkCmdCopyImageToBuffer(ex->cb, F.src, VK_IMAGE_LAYOUT_GENERAL, F.next.buf, 1, &bc);
    mb = (VkMemoryBarrier2){.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = XF,
                            .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT, .dstStageMask = XF | VK_PIPELINE_STAGE_2_HOST_BIT,
                            .dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_HOST_READ_BIT};
    vkCmdPipelineBarrier2(ex->cb, &di);
    vkCmdFillBuffer(ex->cb, F.next.buf, F.next.bytes, 4, 1);
    mb.dstStageMask = ALL | VK_PIPELINE_STAGE_2_HOST_BIT;   // the game may draw over the picture after this
    mb.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT | VK_ACCESS_2_HOST_READ_BIT;
    vkCmdPipelineBarrier2(ex->cb, &di);
    ex->recorded += 5;
    plat_mutex_unlock(&F.lock);
}

void vk_pad_photo_release(void) {
    plat_mutex_lock(&F.lock);
    PlatThread *t = F.thread;
    F.thread = NULL, F.quit = 1;
    plat_cond_signal(&F.wake);
    plat_mutex_unlock(&F.lock);
    if (t) plat_thread_join(t);   // a copy being written gets finished
}

int vk_pad_photo_draw(VkExec *ex, VkFxDraw *d) {
    const VkExecTarget *c = &ex->color[0];
    if (ex->pass_ncolor != 1 || ex->pass_w != 1280 || ex->pass_h != 720 || ex->depth.image || !c->image ||
        c->format != VK_FORMAT_A2B10G10R10_UNORM_PACK32 || !d->has_fs || !d->fs || d->count > 6)
        return 0;
    uint64_t h = ex->tex[1][0];   // 1: NVN's fragment stage
    if (!h || !plain_copy(d->fs)) return 0;
    unsigned out[2], scene[2];
    res_sizes(out, scene);
    vk_texture_lock();
    const VkTexImage *src = vk_texture_by_id_locked((int)(h & 0xfffff), NULL, NULL);
    int picture = src && src->samples == 1 && vk_pass_scene_color(src->format) && src->width == out[0] &&
                  src->height == out[1] && src->width > ex->pass_w;
    int full = picture && cfg_bool("TOTK_PAD_PHOTO_FULL");
    VkImage image = picture ? src->image : VK_NULL_HANDLE;   // lives until this recording is done
    VkFormat format = picture ? src->format : VK_FORMAT_UNDEFINED;
    vk_texture_unlock();
    if (full) {
        plat_mutex_lock(&F.lock);
        F.ex = ex, F.src = image, F.format = format, F.w = out[0], F.h = out[1];
        plat_mutex_unlock(&F.lock);
    }
    if (!picture) return 0;
    int end = full ? VK_FX_DRAW_PASS_END : 0;
    static PlatOnce once = PLAT_ONCE_INIT;
    plat_once(&once, photo_init, NULL);
    if (!photo_fs) return end;
    static int logged;
    if (!__atomic_exchange_n(&logged, 1, __ATOMIC_RELAXED))
        rt_log("pad photo: %ux%u picture filtered into a %ux%u photo", out[0], out[1], ex->pass_w, ex->pass_h);
    d->fs = photo_fs;
    return end;
}
