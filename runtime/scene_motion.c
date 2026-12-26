// See scene_motion.h.
#include "scene_motion.h"

#include <math.h>
#include <string.h>

#include "cam_jitter.h"
#include "cfg.h"
#include "host.h"
#include "nvn_api.h"
#include "object_motion.h"
#include "scene_bias_spv.h"
#include "scene_motion_spv.h"
#include "vk_dlaa.h"
#include "vk_particles.h"
#include "vk_rec.h"

// ---- sizes
enum { SIZES = 5 };
static SceneSize sizes[SIZES];
static uint64_t uses;
static struct { SceneSize *size; uint64_t frame; int moves; } made;   // the motion made last

static uint64_t this_frame(void) { return __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED) + 1; }

static void image_drop(VkCfxImg *i) {
    if (i->view) vk_defer_view(i->view);
    if (i->img) vk_defer_image(i->img, i->mem);
    *i = (VkCfxImg){0};
}
// NGX takes no part in the deferred frees, so the GPU has to be through with everything
static void dlss_drop(SceneSize *s) {
    if (!s->dlss) return;
    vk_queue_lock();
    vkDeviceWaitIdle(vk_ctx()->device);
    vk_queue_unlock();
    ngx_dlss_free(s->dlss);
    s->dlss = NULL;
}
static void size_drop(SceneSize *s) {
    dlss_drop(s);
    image_drop(&s->motion), image_drop(&s->out), image_drop(&s->bias), image_drop(&s->who[0]), image_drop(&s->who[1]);
    if (made.size == s) made.size = NULL;
    *s = (SceneSize){0};
}
void scene_sizes_drop_dlss(void) {
    for (int i = 0; i < SIZES; i++) dlss_drop(&sizes[i]);
}

static int image(VkCfxImg *i, uint32_t w, uint32_t h, VkFormat f) {
    vk_cfx_lock();
    const int ok = vk_cfx_image(i, w, h, f, NULL);
    vk_cfx_unlock();
    return ok;
}

SceneSize *scene_size(uint32_t w, uint32_t h, uint32_t out_w, uint32_t out_h, int picture) {
    SceneSize *s = NULL, *oldest = sizes;
    for (int i = 0; i < SIZES && !s; i++) {
        SceneSize *z = &sizes[i];
        if (z->w == w && z->h == h && z->out_w == out_w && z->out_h == out_h) s = z;
        if (z->used < oldest->used) oldest = z;   // an empty one was never used
    }
    if (!s) {
        size_drop(s = oldest);
        s->motion.attachment = 1;
        if (!image(&s->motion, w, h, VK_FORMAT_R16G16_SFLOAT)) return size_drop(s), NULL;
        s->w = w, s->h = h, s->out_w = out_w, s->out_h = out_h;
    }
    s->used = ++uses;
    if (picture && !image(&s->out, out_w, out_h, VK_FORMAT_R16G16B16A16_SFLOAT)) return NULL;
    return s;
}

// ---- the last frame's camera
static struct {
    VkBuffer blocks;             // two camera blocks, this frame's and the last one's in turn
    VmaAllocation mem;
    int now, known;              // the slot written next; the other holds the last frame's
    double view_proj[16];        // the last frame's, without its shift
    uint64_t frames[2];
} last;
enum { SLOT = 0xa00 };           // a camera block, rounded up to what any device wants an offset to be

static int blocks_make(void) {
    if (last.blocks) return 1;
    const VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 2 * SLOT,
                                   .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    const VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    return vmaCreateBuffer(vk_ctx()->vma, &bi, &ai, &last.blocks, &last.mem, NULL) == VK_SUCCESS;
}

int scene_last_camera(VkDescriptorBufferInfo *block) {
    if (!last.known || !last.blocks) return 0;
    *block = (VkDescriptorBufferInfo){last.blocks, (VkDeviceSize)(last.now ^ 1) * SLOT, CAM_BLOCK_BYTES};
    return 1;
}

// The rows of cur transposed on the left, of prev on the right; what turns the left side into the identity turns the
// right side into the answer's columns. In doubles, and as one matrix: TotK's coordinates run into the thousands, and
// in floats, by way of the world, far roofs and trees got a motion of half a pixel out of nothing and shimmered like
// hot air. A camera at rest gives the identity, but for 1e-14.
int scene_reprojection(const double prev[16], const double cur[16], double to_last[16]) {
    double m[4][8];
    for (int r = 0; r < 4; r++)
        for (int k = 0; k < 4; k++) m[r][k] = cur[k * 4 + r], m[r][4 + k] = prev[k * 4 + r];
    for (int k = 0; k < 4; k++) {
        int best = k;
        for (int r = k + 1; r < 4; r++)
            if (fabs(m[r][k]) > fabs(m[best][k])) best = r;
        if (!(fabs(m[best][k]) > 1e-300)) return 0;
        for (int i = k; i < 8 && best != k; i++) {
            const double t = m[k][i];
            m[k][i] = m[best][i], m[best][i] = t;
        }
        for (int r = 0; r < 4; r++) {
            const double times = m[r][k] / m[k][k];
            for (int i = k; i < 8 && r != k; i++) m[r][i] -= times * m[k][i];
        }
    }
    for (int r = 0; r < 4; r++)
        for (int k = 0; k < 4; k++) to_last[k * 4 + r] = m[r][4 + k] / m[r][r];
    return 1;
}

// ---- the motion
static VkCfxPipe camera_pipe, bias_pipe;
typedef struct {                 // the frame's camera as the replay's copy of the uniform memory holds it
    VkDescriptorBufferInfo at;
    const float *bytes;          // up to the end of the projection
    float clip[2];               // its shift, where that is in the block
} Camera;

static int camera(Camera *c) {
    const uint64_t block = cam_block();
    if (!block || !vk_usnap_find(block, CAM_BLOCK_BYTES, UINT32_MAX, 4, &c->at, NULL)) return 0;
    c->bytes = (const float *)vk_usnap_bytes(block, CAM_BLOCK_PROJ + 64);
    c->clip[0] = c->clip[1] = 0;
    if (cam_in_blocks()) cam_block_shift(block, c->clip);
    return c->bytes != NULL;
}
static int shifted(const Camera *c) { return c->clip[0] != 0 || c->clip[1] != 0; }

// The camera becomes the last frame's for the next one, without its shift, on the GPU and here. 1: to_last is valid
static int camera_moves_on(VkCommandBuffer cb, const Camera *c, double to_last[16]) {
    double now[16];
    const float *vp = c->bytes + CAM_BLOCK_VIEW_PROJ / 4;
    for (int i = 0; i < 16; i++) now[i] = vp[i];
    for (int k = 0; k < 4; k++) now[k] -= c->clip[0] * vp[12 + k], now[4 + k] -= c->clip[1] * vp[12 + k];
    const int known = last.known && scene_reprojection(last.view_proj, now, to_last);

    const VkDeviceSize slot = (VkDeviceSize)last.now * SLOT;
    vkCmdCopyBuffer(cb, c->at.buffer, last.blocks, 1, &(VkBufferCopy){c->at.offset, slot, CAM_BLOCK_BYTES});
    vk_cfx_barrier(cb);
    if (shifted(c)) {
        float rows[16];
        cam_rows_plain(c->bytes, c->clip, rows);
        if (cam_rows_write(cb, rows, last.blocks, slot)) vk_cfx_barrier(cb);
    }
    memcpy(last.view_proj, now, sizeof now);
    last.now ^= 1, last.known = 1;
    return known;
}

static int camera_motion(VkCommandBuffer cb, SceneSize *s, const SceneMotionAsk *a, const double to_last[16]) {
    struct { float to_last[16], size[2], shift[2]; } pc = {.size = {(float)s->w, (float)s->h}, .shift = {a->shift[0], a->shift[1]}};
    for (int i = 0; i < 16; i++) pc.to_last[i] = (float)to_last[i];
    vk_cfx_lock();
    const VkPipeline p = vk_cfx_pipe(&camera_pipe, scene_motion_spv, sizeof scene_motion_spv, "motion vectors");
    if (p) vk_cfx_run(cb, p, &(VkCfxArgs){.src = {a->depth_view}, .dst = {s->motion.view}, .pc = &pc, .pc_bytes = sizeof pc}, (s->w + 7) / 8, (s->h + 7) / 8);
    vk_cfx_unlock();
    if (p) vk_cfx_barrier(cb);
    return p != VK_NULL_HANDLE;
}

static void characters(VkCommandBuffer cb, SceneSize *s, const SceneMotionAsk *a) {
    const VkExecTarget *t = &a->scene->classes;
    const int known = s->who_known;
    s->who_known = 0;
    if (!(a->bias > 0) || !t->tex || !t->image || t->width != s->w || t->height != s->h) return;
    if (!image(&s->bias, s->w, s->h, VK_FORMAT_R8_UNORM) || !image(&s->who[0], s->w, s->h, VK_FORMAT_R8_UNORM) ||
        !image(&s->who[1], s->w, s->h, VK_FORMAT_R8_UNORM))
        return;
    const VkImageView classes = vk_exec_target_view(t->img, t->format, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT, t->level, t->base_layer, 1, 0);
    const float pc[6] = {(float)s->w, (float)s->h, a->shift[0], a->shift[1], a->bias, (float)known};
    vk_cfx_lock();
    const VkPipeline p = vk_cfx_pipe(&bias_pipe, scene_bias_spv, sizeof scene_bias_spv, "DLSS's character mask");
    if (p && classes)
        vk_cfx_run(cb, p, &(VkCfxArgs){.src = {classes, s->motion.view, s->who[s->who_now ^ 1].view}, .dst = {s->bias.view, s->who[s->who_now].view},
                                       .pc = pc, .pc_bytes = sizeof pc}, (s->w + 7) / 8, (s->h + 7) / 8);
    vk_cfx_unlock();
    if (!p || !classes) return;
    vk_cfx_barrier(cb);
    s->who_now ^= 1, s->who_known = s->biased = 1;
}

// What moves by itself is drawn again, this frame's place through the scene's camera, and its fragment shader takes the
// shift off. After the scene the camera's copy has lost its shift (cam_blocks_plain), so it gets it back for these draws:
// otherwise their motion was wrong by the shift, and characters shook.
static void objects_motion(VkExec *ex, SceneSize *s, const SceneMotionAsk *a, const Camera *c) {
    VkCommandBuffer cb = ex->cb;
    float rows[16];
    if (shifted(c)) {
        cam_rows_as_is(c->bytes, rows);
        if (cam_rows_write(cb, rows, c->at.buffer, c->at.offset)) vk_cfx_barrier(cb);
    }
    if (omv_draw_noted(ex, cam_block(), s->motion.view, a->depth_view, s->w, s->h)) vk_cfx_barrier(cb);
    if (shifted(c)) {
        cam_rows_plain(c->bytes, c->clip, rows);
        if (cam_rows_write(cb, rows, c->at.buffer, c->at.offset)) vk_cfx_barrier(cb);
    }
}

static int make(VkExec *ex, SceneSize *s, const SceneMotionAsk *a) {
    VkCommandBuffer cb = ex->cb;
    Camera c;
    double to_last[16];
    if (!blocks_make() || !camera(&c)) return last.known = 0;
    // The checks of TOTK_MV_CHECK (vk_mvcheck.c) look at the motion before and after the objects
    if (!camera_moves_on(cb, &c, to_last) || !camera_motion(cb, s, a, to_last)) return 0;
    characters(cb, s, a);
    if (a->objects) {
        const VkExecTarget *t = &a->scene->color;
        vk_mvcheck_camera(cb, s->motion.img, s->w, s->h, a->shift[0], a->shift[1]);
        objects_motion(ex, s, a, &c);
        vk_particles_motion(ex, a->particles, s->motion.view, s->w, s->h);   // over both: they are in front of what is there
        vk_mvcheck_final(cb, ex->fence, s->motion.img, t->image, t->format, t->level, t->base_layer, s->w, s->h, a->shift[0], a->shift[1]);
    } else {
        vk_particles_motion(ex, a->particles, s->motion.view, s->w, s->h);
    }
    return 1;
}

int scene_motion(VkExec *ex, SceneSize *s, const SceneMotionAsk *a) {
    static int off = -1;         // TOTK_DLAA_MV=0 (test): nothing moves
    if (off < 0) off = !rt_knob("DLAA_MV", "1");
    if (made.size == s && made.frame == this_frame()) return made.moves;
    if (made.size != s) s->who_known = 0;   // from some earlier moment
    s->biased = 0;
    const int moves = !off && make(ex, s, a);
    if (!moves) {
        s->who_known = s->biased = 0;
        vkCmdClearColorImage(ex->cb, s->motion.img, VK_IMAGE_LAYOUT_GENERAL, &(VkClearColorValue){0}, 1,
                             &(VkImageSubresourceRange){VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1});
        vk_cfx_barrier(ex->cb);
    }
    made.size = s, made.frame = this_frame(), made.moves = moves;
    last.frames[moves]++;
    return moves;
}

int scene_motion_made(SceneSize **s, int *moves) {
    *s = made.size, *moves = made.moves;
    return made.size && made.frame == this_frame();
}
uint64_t scene_motion_count(int moves) { return last.frames[!!moves]; }

// ---- the depth from before the plants
static struct { VkImage img; VmaAllocation mem; VkImageView view; uint32_t w, h; VkImage of; } kept;   // of: this frame's copy is of that image

static void kept_drop(void) {
    vk_defer_view(kept.view);
    if (kept.img) vk_defer_image(kept.img, kept.mem);
    memset(&kept, 0, sizeof kept);
}

static int kept_room(VkCommandBuffer cb, uint32_t w, uint32_t h) {
    if (kept.view && kept.w == w && kept.h == h) return 1;
    kept_drop();
    const VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_D32_SFLOAT,
                                  .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
                                  .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                                           VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT};
    const VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(vk_ctx()->vma, &ii, &ai, &kept.img, &kept.mem, NULL) != VK_SUCCESS) return kept.img = VK_NULL_HANDLE, 0;
    const VkImageSubresourceRange all = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
    const VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = kept.img, .viewType = VK_IMAGE_VIEW_TYPE_2D,
                                      .format = VK_FORMAT_D32_SFLOAT, .subresourceRange = all};
    if (vkCreateImageView(vk_ctx()->device, &vi, NULL, &kept.view) != VK_SUCCESS) {
        kept.view = VK_NULL_HANDLE, kept_drop();
        return 0;
    }
    const VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_NONE,
                                     .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                     .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                                     .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                                     .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                     .image = kept.img, .subresourceRange = all};
    vkCmdPipelineBarrier2(cb, &(VkDependencyInfo){.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &b});
    kept.w = w, kept.h = h;
    return 1;
}

void scene_depth_keep(VkExec *ex, const VkExecTarget *z) {
    static int on = -1;          // TOTK_MV_DEPTH_COPY=0: the depth as it is at the end of the scene
    if (on < 0) on = rt_knob("MV_DEPTH_COPY", "1");
    kept.of = VK_NULL_HANDLE;
    if (!on || !z->image || z->format != VK_FORMAT_D32_SFLOAT || z->is3d || !kept_room(ex->cb, z->width, z->height)) return;
    vk_exec_barrier(ex);
    const VkImageCopy all = {{VK_IMAGE_ASPECT_DEPTH_BIT, z->level, z->base_layer, 1}, {0}, {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1}, {0}, {z->width, z->height, 1}};
    vkCmdCopyImage(ex->cb, z->image, VK_IMAGE_LAYOUT_GENERAL, kept.img, VK_IMAGE_LAYOUT_GENERAL, 1, &all);
    vk_cfx_barrier(ex->cb);
    ex->recorded += 2;
    kept.of = z->image;
}

const VkExecTarget *scene_depth(const VkExecTarget *z, VkExecTarget *own, VkImageView *view) {
    if (kept.of && kept.of == z->image && kept.w == z->width && kept.h == z->height) {
        *own = *z, own->image = kept.img, own->level = own->base_layer = 0;
        *view = kept.view;
        return own;
    }
    *view = vk_exec_target_view(z->img, z->format, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_DEPTH_BIT, z->level, z->base_layer, 1, 0);
    return z;
}

// ---- frames
void scene_motion_frame(void) { kept.of = VK_NULL_HANDLE; }
void scene_motion_restart(void) { kept.of = VK_NULL_HANDLE, last.known = 0; }

void scene_motion_release(void) {
    for (int i = 0; i < SIZES; i++) {
        SceneSize *s = &sizes[i];
        if (s->dlss) ngx_dlss_free(s->dlss);
        vk_cfx_image_free(&s->motion), vk_cfx_image_free(&s->out), vk_cfx_image_free(&s->bias);
        vk_cfx_image_free(&s->who[0]), vk_cfx_image_free(&s->who[1]);
        *s = (SceneSize){0};
    }
    made.size = NULL;
    vk_cfx_pipe_free(&camera_pipe), vk_cfx_pipe_free(&bias_pipe);
    if (last.blocks) vmaDestroyBuffer(vk_ctx()->vma, last.blocks, last.mem);
    if (kept.view) vkDestroyImageView(vk_ctx()->device, kept.view, NULL);
    if (kept.img) vmaDestroyImage(vk_ctx()->vma, kept.img, kept.mem);
    memset(&last, 0, sizeof last), memset(&kept, 0, sizeof kept);
}
