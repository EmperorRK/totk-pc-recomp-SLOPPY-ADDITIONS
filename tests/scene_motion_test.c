// runtime/scene_motion.c against a pretended driver: which images there are, which camera is the last one, and what is
// recorded in which order. `log` gets a word for each thing done.
#include "scene_motion.h"
#include "cam_jitter.h"
#include "cfg.h"
#include "host.h"
#include "nvn_api.h"
#include "scene_bias_spv.h"
#include "scene_motion_spv.h"
#include "vk_particles.h"
#include "vk_rec.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void failed(int line, const char *c) { printf("line %d: %s\n", line, c); fflush(stdout); _Exit(1); }
#define CHECK(c) ((c) ? (void)0 : failed(__LINE__, #c))
static char done[1024];
__attribute__((format(printf, 1, 2))) static void did(const char *fmt, ...) {
    va_list v;
    const size_t n = strlen(done);
    va_start(v, fmt), vsnprintf(done + n, sizeof done - n, fmt, v), va_end(v);
}
static void expect(int line, const char *want) {
    if (strcmp(done, want)) printf("got  %s\nwant %s\n", done, want), failed(line, "what was recorded");
    done[0] = 0;
}
#define EXPECT(want) expect(__LINE__, want)

GfxStats gfx_counters;
static int knob_mv = 1, knob_copy = 1;
int rt_knob(const char *n, const char *d) { (void)d; return !strcmp(n, "DLAA_MV") ? knob_mv : (CHECK(!strcmp(n, "MV_DEPTH_COPY")), knob_copy); }

// ---- things made. Handles are numbers; a live one is counted
static VkCtx ctx;
VkCtx *vk_ctx(void) { return &ctx; }
static uintptr_t handle = 1000;
static int live, dropped, no_images, no_view, no_buffer, dlss_freed, idle, locked, effects;
void vk_queue_lock(void) { CHECK(!locked), locked = 1; }
void vk_queue_unlock(void) { CHECK(locked), locked = 0; }
VKAPI_ATTR VkResult VKAPI_CALL vkDeviceWaitIdle(VkDevice d) { (void)d; return CHECK(locked), idle = 1, VK_SUCCESS; }
void ngx_dlss_free(NgxDlss *d) { CHECK(d && idle), idle = 0, dlss_freed++; }
void vk_defer_image(VkImage i, VmaAllocation m) { CHECK(i && m), live--, dropped++; }
void vk_defer_view(VkImageView v) { if (v) live--; }
void vk_cfx_lock(void) { CHECK(!effects), effects = 1; }
void vk_cfx_unlock(void) { CHECK(effects), effects = 0; }
int vk_cfx_image(VkCfxImg *i, uint32_t w, uint32_t h, VkFormat f, int *fresh) {
    CHECK(effects && !fresh);
    if (i->img && i->w == w && i->h == h && i->fmt == f) return 1;
    if (no_images) return 0;
    CHECK(!i->img);
    live += 2, i->img = (VkImage)++handle, i->view = (VkImageView)++handle, i->mem = (VmaAllocation)++handle, i->w = w, i->h = h, i->fmt = f;
    return 1;
}
void vk_cfx_image_free(VkCfxImg *i) { if (i->img) live -= 2; *i = (VkCfxImg){0}; }
VkResult vmaCreateBuffer(VmaAllocator a, const VkBufferCreateInfo *b, const VmaAllocationCreateInfo *c, VkBuffer *o, VmaAllocation *m, VmaAllocationInfo *i) {
    (void)a, (void)c, (void)i;
    if (no_buffer) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    CHECK(b->size == 2 * 0xa00 && b->usage == (VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT));
    return live++, *o = (VkBuffer)(uintptr_t)50, *m = (VmaAllocation)(uintptr_t)51, VK_SUCCESS;
}
void vmaDestroyBuffer(VmaAllocator a, VkBuffer b, VmaAllocation m) { (void)a; CHECK(b && m), live--; }
VkResult vmaCreateImage(VmaAllocator a, const VkImageCreateInfo *b, const VmaAllocationCreateInfo *c, VkImage *o, VmaAllocation *m, VmaAllocationInfo *i) {
    (void)a, (void)c, (void)i;
    CHECK(b->format == VK_FORMAT_D32_SFLOAT);
    if (no_images) return *o = (VkImage)(uintptr_t)666, VK_ERROR_OUT_OF_DEVICE_MEMORY;
    did("new%ux%u ", b->extent.width, b->extent.height);
    return live++, *o = (VkImage)++handle, *m = (VmaAllocation)++handle, VK_SUCCESS;
}
void vmaDestroyImage(VmaAllocator a, VkImage b, VmaAllocation m) { (void)a; CHECK(b && m), live--; }
VKAPI_ATTR VkResult VKAPI_CALL vkCreateImageView(VkDevice d, const VkImageViewCreateInfo *i, const VkAllocationCallbacks *a, VkImageView *o) {
    (void)d, (void)a;
    CHECK(i->image);
    if (no_view) return *o = (VkImageView)(uintptr_t)666, VK_ERROR_OUT_OF_HOST_MEMORY;
    return live++, *o = (VkImageView)++handle, VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyImageView(VkDevice d, VkImageView v, const VkAllocationCallbacks *a) { (void)d, (void)a; CHECK(v), live--; }

// ---- recording
#define CB ((VkCommandBuffer)(uintptr_t)1)
void vk_cfx_barrier(VkCommandBuffer cb) { CHECK(cb == CB), did("| "); }
void vk_exec_barrier(VkExec *ex) { (void)ex, did("||| "); }
void rc_vkCmdPipelineBarrier2(VkCommandBuffer cb, const VkDependencyInfo *d) {
    CHECK(cb == CB && d->imageMemoryBarrierCount == 1 && d->pImageMemoryBarriers->oldLayout == VK_IMAGE_LAYOUT_UNDEFINED && d->pImageMemoryBarriers->newLayout == VK_IMAGE_LAYOUT_GENERAL);
    did("layout ");
}
static float gpu[2][CAM_BLOCK_BYTES / 4];              // the two blocks of the last frame's camera
static float copies[3][CAM_BLOCK_BYTES / 4];           // the replay's copies of the game's blocks
static VkBufferCopy copied;
void rc_vkCmdCopyBuffer(VkCommandBuffer cb, VkBuffer from, VkBuffer to, uint32_t n, const VkBufferCopy *r) {
    CHECK(cb == CB && from == (VkBuffer)(uintptr_t)6 && to == (VkBuffer)(uintptr_t)50 && n == 1 && r->size == CAM_BLOCK_BYTES && r->dstOffset % 0xa00 == 0);
    memcpy(gpu[r->dstOffset / 0xa00], copies[r->srcOffset / 0x1000], CAM_BLOCK_BYTES);
    copied = *r, did("camera%d ", (int)(r->dstOffset / 0xa00));
}
void rc_vkCmdCopyImage(VkCommandBuffer cb, VkImage from, VkImageLayout a, VkImage to, VkImageLayout b, uint32_t n, const VkImageCopy *r) {
    CHECK(cb == CB && a == VK_IMAGE_LAYOUT_GENERAL && b == a && to && n == 1);
    did("depth%d.%u.%u ", (int)(uintptr_t)from, r->srcSubresource.mipLevel, r->srcSubresource.baseArrayLayer);
}
void rc_vkCmdClearColorImage(VkCommandBuffer cb, VkImage i, VkImageLayout l, const VkClearColorValue *c, uint32_t n, const VkImageSubresourceRange *r) {
    CHECK(cb == CB && i && l == VK_IMAGE_LAYOUT_GENERAL && !c->float32[0] && !c->float32[1] && n == 1 && r->levelCount == 1);
    did("zero ");
}
static int no_pipe;
static VkCfxPipe *pipes[2];
VkPipeline vk_cfx_pipe(VkCfxPipe *p, const uint32_t *code, size_t bytes, const char *name) {
    CHECK(effects && bytes && name);
    const int which = bytes == sizeof scene_bias_spv && !memcmp(code, scene_bias_spv, bytes);
    CHECK(which || (bytes == sizeof scene_motion_spv && !memcmp(code, scene_motion_spv, bytes)));
    pipes[which] = p;
    return no_pipe & 1 << which ? VK_NULL_HANDLE : (VkPipeline)(uintptr_t)(which + 1);
}
static int pipes_freed;
void vk_cfx_pipe_free(VkCfxPipe *p) { CHECK(p == pipes[0] || p == pipes[1] || !pipes[1]), pipes_freed++; }
static VkCfxArgs args[2];
static float pushed[2][32];
void vk_cfx_run(VkCommandBuffer cb, VkPipeline p, const VkCfxArgs *a, uint32_t gx, uint32_t gy) {
    const int which = (int)(uintptr_t)p - 1;
    CHECK(cb == CB && effects && a->pc_bytes <= sizeof pushed[0]);
    args[which] = *a, memcpy(pushed[which], a->pc, a->pc_bytes);
    did("%s%ux%u ", which ? "characters" : "motion", gx, gy);
}
VkImageView vk_exec_target_view(const VkTexImage *img, VkFormat f, VkImageViewType t, uint32_t aspect, uint32_t level, uint32_t layer, uint32_t layers, int block) {
    (void)f, (void)block;
    CHECK(t == VK_IMAGE_VIEW_TYPE_2D && layers == 1 && aspect);
    return (VkImageView)((uintptr_t)img * 100 + level * 10 + layer);
}
int vk_mvobj_execute(VkExec *ex, uint64_t cam, VkImageView mv, VkImageView depth, VkFormat f, uint32_t w, uint32_t h) {
    (void)ex;
    CHECK(cam == cam_block() && mv && depth && f == VK_FORMAT_D32_SFLOAT && w && h);
    return did("objects "), 1;
}
void vk_particles_motion(VkExec *ex, uint8_t part, VkImageView mv, uint32_t w, uint32_t h) { (void)ex; CHECK(mv && w && h), did("particles%d ", part); }
void vk_mvcheck_camera(VkCommandBuffer cb, VkImage mv, uint32_t w, uint32_t h, float jx, float jy) { (void)cb, (void)mv, (void)w, (void)h, (void)jx, (void)jy, did("test1 "); }
void vk_mvcheck_final(VkCommandBuffer cb, uint64_t f, VkImage mv, VkImage c, VkFormat cf, uint32_t l, uint32_t la, uint32_t w, uint32_t h, float jx, float jy) {
    (void)cb, (void)f, (void)mv, (void)c, (void)cf, (void)l, (void)la, (void)w, (void)h, (void)jx, (void)jy, did("test2 ");
}

// ---- the game's camera
static uint64_t block;                                 // 1 + the block's number, as an address
static int no_copy, in_blocks;
static float shift[2];
uint64_t cam_block(void) { return block; }
int cam_in_blocks(void) { return in_blocks; }
int cam_block_shift(uint64_t b, float clip[2]) { CHECK(b == block && in_blocks); return clip[0] = shift[0], clip[1] = shift[1], shift[0] != 0; }
int vk_usnap_find(uint64_t a, uint64_t n, uint64_t at, uint64_t align, VkDescriptorBufferInfo *o, uint64_t *hits) {
    (void)hits;
    CHECK(n == CAM_BLOCK_BYTES && at == UINT32_MAX && align == 4);
    *o = (VkDescriptorBufferInfo){(VkBuffer)(uintptr_t)6, (a - 1) * 0x1000, n};
    return !no_copy;
}
const uint8_t *vk_usnap_bytes(uint64_t a, uint64_t n) { CHECK(n >= CAM_BLOCK_PROJ + 64); return (const uint8_t *)copies[a - 1]; }
void cam_rows_plain(const float *b, const float clip[2], float rows[16]) { CHECK(b == copies[block - 1]); rows[0] = clip[0], rows[1] = 1; }
void cam_rows_as_is(const float *b, float rows[16]) { CHECK(b == copies[block - 1]); rows[0] = rows[1] = 0; }
int cam_rows_write(VkCommandBuffer cb, const float rows[16], VkBuffer buf, VkDeviceSize at) {
    CHECK(cb == CB && (rows[1] ? rows[0] == shift[0] : 1));
    did("%s>%s%d ", rows[1] ? "plain" : "shifted", buf == (VkBuffer)(uintptr_t)50 ? "camera" : "block", (int)(at / (buf == (VkBuffer)(uintptr_t)50 ? 0xa00 : 0x1000)));
    return 1;
}

static void view_proj(int n, const double m[16]) { for (int i = 0; i < 16; i++) copies[n][CAM_BLOCK_VIEW_PROJ / 4 + i] = (float)m[i]; }
static const double here[16] = {1.5, 0, 0, 3, 0, 2, 0, -1, 0, 0, -1, -0.2, 0, 0, -1, 0};
static const double there[16] = {1.5, 0, 0, 3.5, 0, 2, 0, -1, 0, 0, -1, -0.2, 0, 0, -1, 0};   // a step to the side

// ---- a frame
static VkExec ex = {.cb = CB, .fence = 5};
static SceneTargets targets;
static VkExecTarget depth;
static SceneMotionAsk ask = {.scene = &targets, .depth = &depth, .depth_view = (VkImageView)(uintptr_t)12, .shift = {0.25f, -0.125f}};
static void present(void) { gfx_counters.frames++, scene_motion_frame(); }

static void reprojection(void) {
    double r[16], m[16], seed = 1;
    CHECK(scene_reprojection(here, here, r));
    for (int i = 0; i < 16; i++) CHECK(i % 5 ? fabs(r[i]) < 1e-14 : r[i] == 1);
    CHECK(!scene_reprojection(here, (const double[16]){0}, r));
    const double turned[16] = {0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 2, 0, 0, 3, 0};   // nothing on the diagonal
    CHECK(scene_reprojection(here, turned, r));
    for (int n = 0; n < 200; n++) {                    // to_last * cur = prev
        double cur[16], prev[16];
        for (int i = 0; i < 16; i++) seed = fmod(seed * 16807, 2147483647), cur[i] = seed / 1e8 - 10, seed = fmod(seed * 16807, 2147483647), prev[i] = seed / 1e8 - 10;
        CHECK(scene_reprojection(prev, cur, m));
        for (int a = 0; a < 4; a++)
            for (int b = 0; b < 4; b++) {
                double sum = 0;
                for (int k = 0; k < 4; k++) sum += m[a * 4 + k] * cur[k * 4 + b];
                CHECK(fabs(sum - prev[a * 4 + b]) < 1e-6);
            }
    }
}

static void sizes(void) {
    SceneSize *s[6];
    for (int i = 0; i < 5; i++) s[i] = scene_size(1000 + (uint32_t)i, 700, 1920, 1080, 0), CHECK(s[i] && s[i]->motion.attachment && s[i]->motion.fmt == VK_FORMAT_R16G16_SFLOAT && !s[i]->out.img);
    CHECK(live == 10 && scene_size(1000, 700, 1920, 1080, 1) == s[0] && s[0]->out.w == 1920 && s[0]->out.h == 1080 && s[0]->out.fmt == VK_FORMAT_R16G16B16A16_SFLOAT && live == 12);
    s[1]->dlss = (NgxDlss *)(uintptr_t)9;
    CHECK(scene_size(1000, 700, 1920, 1200, 0) == s[1] && dlss_freed == 1 && dropped == 1 && !s[1]->dlss && s[1]->out_h == 1200);   // the one not used for longest goes
    CHECK(scene_size(1000, 700, 1921, 1200, 0) == s[2] && scene_size(1000, 701, 1921, 1200, 0) == s[3]);
    no_images = 1, CHECK(!scene_size(5, 5, 5, 5, 0) && !scene_size(1000, 700, 1921, 1200, 1)), no_images = 0;
    CHECK(scene_size(5, 5, 5, 5, 0) == s[4]);          // its place is empty now
    CHECK(scene_size(1000, 700, 1920, 1200, 1) == s[1] && s[1]->out.img);
    s[0]->dlss = s[2]->dlss = (NgxDlss *)(uintptr_t)9, scene_sizes_drop_dlss();
    CHECK(dlss_freed == 3 && !s[0]->dlss && !s[2]->dlss && !locked && s[0]->motion.img);
    for (uint32_t i = 0; i < 5; i++) scene_size(200 + i, 100, 200, 100, 0);
    CHECK(live == 10);                                 // the pictures of the old ones went along
    s[0]->dlss = (NgxDlss *)(uintptr_t)9, idle = 1, scene_motion_release();
    CHECK(!live && pipes_freed == 2 && dlss_freed == 4), EXPECT("");
}

static void motion(void) {
    SceneSize *s = scene_size(1290, 725, 1920, 1080, 0), *m;
    VkDescriptorBufferInfo b;
    int moves = 5;
    CHECK(!scene_motion_made(&m, &moves) && !scene_last_camera(&b));
    block = 1, view_proj(0, here), view_proj(1, there), view_proj(2, here);
    // The first frame has no last camera, but gives one
    CHECK(!scene_motion(&ex, s, &ask)), EXPECT("camera0 | zero | ");
    CHECK(scene_motion_made(&m, &moves) && m == s && !moves && !scene_motion(&ex, s, &ask)), EXPECT("");   // once a frame
    CHECK(scene_last_camera(&b) && b.buffer == (VkBuffer)(uintptr_t)50 && b.offset == 0 && b.range == CAM_BLOCK_BYTES);
    present(), CHECK(!scene_motion_made(&m, &moves));
    block = 2;
    CHECK(scene_motion(&ex, s, &ask) == 1 && copied.srcOffset == 0x1000), EXPECT("camera1 | motion162x91 | particles0 ");
    CHECK(scene_motion_made(&m, &moves) && moves == 1 && scene_motion(&ex, s, &ask) == 1), EXPECT("");
    CHECK(scene_last_camera(&b) && b.offset == 0xa00);
    const float *p = pushed[0];
    {
        double r[16];
        CHECK(scene_reprojection(here, there, r));
        for (int i = 0; i < 16; i++) CHECK(fabs(p[i] - r[i]) < 1e-6);
        CHECK(p[3] != 0 || p[2] != 0);
    }
    CHECK(p[16] == 1290 && p[17] == 725 && p[18] == 0.25f && p[19] == -0.125f && args[0].src[0] == ask.depth_view && args[0].dst[0] == s->motion.view);
    // Objects, and the particles over them
    present(), ask.objects = 1, ask.particles = 3;
    CHECK(scene_motion(&ex, s, &ask) == 1), EXPECT("camera0 | motion162x91 | test1 objects | particles3 test2 ");
    CHECK(scene_motion_count(1) == 2 && scene_motion_count(0) == 1);
    // No camera: nothing moves, and the next frame has no last one either
    present(), block = 0, CHECK(!scene_motion(&ex, s, &ask) && !scene_last_camera(&b)), EXPECT("zero | ");
    present(), block = 1, no_copy = 1, CHECK(!scene_motion(&ex, s, &ask)), EXPECT("zero | "), no_copy = 0;
    present(), CHECK(!scene_motion(&ex, s, &ask)), EXPECT("camera1 | zero | ");
    present(), no_pipe = 1, CHECK(!scene_motion(&ex, s, &ask)), EXPECT("camera0 | zero | "), no_pipe = 0;
    present(), CHECK(scene_motion(&ex, s, &ask)), done[0] = 0;
    present(), scene_motion_restart(), CHECK(!scene_last_camera(&b) && !scene_motion(&ex, s, &ask)), done[0] = 0;
    // Two sizes in one frame each get theirs
    present(), CHECK(scene_motion(&ex, s, &ask)), CHECK(scene_motion(&ex, scene_size(640, 360, 640, 360, 0), &ask)), done[0] = 0;
    // The made one's place goes to another size
    present(), CHECK(scene_motion(&ex, s, &ask) && scene_motion_made(&m, &moves));
    for (uint32_t i = 0; i < 5; i++) scene_size(100 + i, 100, 100, 100, 0);
    CHECK(!scene_motion_made(&m, &moves)), done[0] = 0;
}

static void shifted(void) {                            // on 1.4.3 the shift is in the block
    SceneSize *s = scene_size(1280, 720, 1920, 1080, 0);
    in_blocks = 1, shift[0] = 0.01f, shift[1] = -0.02f, block = 1;
    double with[16];
    memcpy(with, here, sizeof with);
    for (int k = 0; k < 4; k++) with[k] += (double)shift[0] * here[12 + k], with[4 + k] += (double)shift[1] * here[12 + k];
    present(), scene_motion_restart(), view_proj(0, with);
    CHECK(!scene_motion(&ex, s, &ask)), done[0] = 0;
    present(), shift[0] = 0, shift[1] = 0.03f;         // a shift down alone is one too
    memcpy(with, here, sizeof with);
    for (int k = 0; k < 4; k++) with[4 + k] += (double)shift[1] * here[12 + k];
    view_proj(0, with), CHECK(scene_motion(&ex, s, &ask));
    EXPECT("camera1 | plain>camera1 | motion160x90 | test1 shifted>block0 | objects | plain>block0 | particles3 test2 ");
    for (int i = 0; i < 16; i++) CHECK(fabsf(pushed[0][i] - (i % 5 == 0)) < 1e-6f);   // the camera stood still
    in_blocks = 0, present(), scene_motion_restart(), scene_motion(&ex, s, &ask), EXPECT("camera0 | zero | ");
}

static void bias(void) {
    static tex_t pin;
    SceneSize *s = scene_size(1280, 720, 1920, 1080, 0);
    present(), scene_motion(&ex, s, &ask), CHECK(!s->biased);
    targets.classes = (VkExecTarget){.tex = &pin, .image = (VkImage)(uintptr_t)3, .img = (const VkTexImage *)(uintptr_t)7, .width = 1280, .height = 720, .level = 1, .base_layer = 2};
    present(), scene_motion(&ex, s, &ask), CHECK(!s->biased && !s->bias.img);
    present(), done[0] = 0, ask.bias = 0.5f, scene_motion(&ex, s, &ask);
    CHECK(s->biased && s->bias.fmt == VK_FORMAT_R8_UNORM && s->who[0].fmt == VK_FORMAT_R8_UNORM && pushed[1][5] == 0);
    EXPECT("camera1 | motion160x90 | characters160x90 | test1 objects | particles3 test2 ");
    CHECK(pushed[1][0] == 1280 && pushed[1][1] == 720 && pushed[1][2] == 0.25f && pushed[1][3] == -0.125f && pushed[1][4] == 0.5f);
    CHECK(args[1].src[0] == (VkImageView)(uintptr_t)712 && args[1].src[1] == s->motion.view && args[1].dst[0] == s->bias.view);
    const VkImageView first = args[1].dst[1];
    CHECK(first != args[1].src[2]);
    present(), scene_motion(&ex, s, &ask), CHECK(pushed[1][5] == 1 && args[1].src[2] == first && args[1].dst[1] != first);
    // A frame without the classes, the pipeline or a camera breaks the row
    const VkExecTarget there_are = targets.classes;
    for (int i = 0; i < 6; i++) {
        present();
        if (i == 0) targets.classes.tex = NULL;
        if (i == 1) targets.classes.image = VK_NULL_HANDLE;
        if (i == 2) targets.classes.width = 640;
        if (i == 3) targets.classes.height = 360;
        if (i == 4) no_pipe = 2;
        if (i == 5) scene_motion_restart();
        scene_motion(&ex, s, &ask), CHECK(!s->biased);
        targets.classes = there_are, no_pipe = 0;
        present(), scene_motion(&ex, s, &ask), CHECK(s->biased && pushed[1][5] == 0);
        present(), scene_motion(&ex, s, &ask), CHECK(s->biased && pushed[1][5] == 1);
    }
    // So does another size in between
    present(), scene_motion(&ex, scene_size(1000, 720, 1000, 720, 0), &ask), present(), scene_motion(&ex, s, &ask), CHECK(s->biased && pushed[1][5] == 0);
    done[0] = 0;
}

static void kept_depth(void) {
    VkExecTarget z = {.image = (VkImage)(uintptr_t)30, .img = (const VkTexImage *)(uintptr_t)8, .format = VK_FORMAT_D32_SFLOAT, .width = 1280, .height = 720, .level = 1, .base_layer = 2}, own;
    VkImageView view;
    CHECK(scene_depth(&z, &own, &view) == &z && view == (VkImageView)(uintptr_t)812);
    int before = live;
    scene_depth_keep(&ex, &z), EXPECT("new1280x720 layout ||| depth30.1.2 | ");
    CHECK(live == before + 2 && scene_depth(&z, &own, &view) == &own && own.image != z.image && !own.level && !own.base_layer && own.width == 1280 && own.format == z.format && view != (VkImageView)(uintptr_t)812);
    VkExecTarget other = z;
    other.image = (VkImage)(uintptr_t)31, CHECK(scene_depth(&other, &own, &view) == &other);
    other = z, other.width = 1000, CHECK(scene_depth(&other, &own, &view) == &other);
    other = z, other.height = 700, CHECK(scene_depth(&other, &own, &view) == &other);
    present(), CHECK(scene_depth(&z, &own, &view) == &z);          // last frame's does not count
    scene_depth_keep(&ex, &z), EXPECT("||| depth30.1.2 | "), scene_motion_restart(), CHECK(scene_depth(&z, &own, &view) == &z);
    scene_depth_keep(&ex, &z), done[0] = 0;
    other = z, other.format = VK_FORMAT_D16_UNORM, scene_depth_keep(&ex, &other), CHECK(scene_depth(&z, &own, &view) == &z);
    other = z, other.is3d = 1, scene_depth_keep(&ex, &other), other = z, other.image = VK_NULL_HANDLE, scene_depth_keep(&ex, &other), EXPECT("");
    CHECK(scene_depth(&other, &own, &view) == &other);
    z.width = 640, scene_depth_keep(&ex, &z), EXPECT("new640x720 layout ||| depth30.1.2 | "), CHECK(live == before + 2);
    z.height = 360, no_view = 1, scene_depth_keep(&ex, &z), EXPECT("new640x360 "), CHECK(live == before && scene_depth(&z, &own, &view) == &z), no_view = 0;
    no_images = 1, scene_depth_keep(&ex, &z), EXPECT(""), CHECK(live == before), no_images = 0;
    scene_depth_keep(&ex, &z), CHECK(scene_depth(&z, &own, &view) == &own), done[0] = 0;
}

int main(int argc, char **argv) {
    if (argc > 1) {                                    // the test switches
        SceneSize *s = scene_size(1280, 720, 1280, 720, 0);
        knob_mv = knob_copy = 0, block = 1, view_proj(0, here);
        for (int i = 0; i < 2; i++) CHECK(!scene_motion(&ex, s, &ask)), EXPECT("zero | "), present();
        scene_depth_keep(&ex, &(VkExecTarget){.image = (VkImage)(uintptr_t)30, .format = VK_FORMAT_D32_SFLOAT, .width = 9, .height = 9}), EXPECT("");
        return 0;
    }
    (void)argv;
    depth.format = VK_FORMAT_D32_SFLOAT;
    reprojection(), sizes();
    no_buffer = 1, block = 1, CHECK(!scene_motion(&ex, scene_size(1290, 725, 1920, 1080, 0), &ask)), EXPECT("zero | "), no_buffer = 0, block = 0;
    scene_motion_release(), CHECK(!live), gfx_counters.frames++;
    const uint64_t none = scene_motion_count(0);
    CHECK(none == 0);                                  // the release starts the counts anew
    motion(), shifted(), bias(), kept_depth();
    scene_motion_release();
    VkDescriptorBufferInfo b;
    CHECK(!live && !scene_last_camera(&b) && !effects && !locked);
    return 0;
}
