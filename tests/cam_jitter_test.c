// runtime/cam_jitter.c with a pretended game: compiled with -DGAME=121 it shifts viewports, with 143 the game's camera blocks.
#include "cam_jitter.h"
#include "scene_follow.h"
#include "vk_dlaa.h"
#include "host.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void failed(int line, const char *c) { printf("line %d: %s\n", line, c); fflush(stdout); _Exit(1); }
#define CHECK(c) ((c) ? (void)0 : failed(__LINE__, #c))
static int near(float a, float b) { return fabsf(a - b) < 1e-5f * (1 + fabsf(b)); }

#ifndef GAME
#define GAME 143
#endif
const int rt_game_version = GAME;
GfxStats gfx_counters;
SceneUse scene_use = {.upscaled = 1};
int rt_knob(const char *name, const char *def) { (void)name; return atoi(def); }
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
static int once;
void plat_once(PlatOnce *o, void (*f)(void *), void *a) { (void)o; if (!once) once = 1, f(a); }
static unsigned out[2] = {1920, 1080}, scene[2] = {1280, 720};
void res_sizes(unsigned o[2], unsigned s[2]) { memcpy(o, out, sizeof out), memcpy(s, scene, sizeof scene); }
static int over;
int scene_over(const VkExec *ex) { (void)ex; return over; }

// ---- Vulkan and the replay's copies of the blocks: a block's bytes lie at offset 0x1000 * its number
static VkCtx ctx;
VkCtx *vk_ctx(void) { return &ctx; }
static uint8_t mapped[1 << 20], gpu[0x8000];
static VkDeviceSize flushed_at, ring_bytes;
VkResult vmaCreateBuffer(VmaAllocator a, const VkBufferCreateInfo *b, const VmaAllocationCreateInfo *c, VkBuffer *o, VmaAllocation *m, VmaAllocationInfo *i) {
    (void)a, (void)c, (void)m;
    CHECK(b->size <= sizeof mapped && b->usage == VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    return *o = (VkBuffer)(uintptr_t)5, i->pMappedData = mapped, ring_bytes = b->size, VK_SUCCESS;
}
VkResult vmaFlushAllocation(VmaAllocator a, VmaAllocation m, VkDeviceSize at, VkDeviceSize n) { (void)a, (void)m; return CHECK(n == 64 && at + n <= ring_bytes), flushed_at = at, VK_SUCCESS; }
static int barriers, copies, copies_at_barrier;
void rc_vkCmdPipelineBarrier2(VkCommandBuffer cb, const VkDependencyInfo *d) { (void)cb; CHECK(d->memoryBarrierCount == 1); barriers++, copies_at_barrier = copies; }
void rc_vkCmdCopyBuffer(VkCommandBuffer cb, VkBuffer from, VkBuffer to, uint32_t n, const VkBufferCopy *r) {
    (void)cb;
    CHECK(from == (VkBuffer)(uintptr_t)5 && to == (VkBuffer)(uintptr_t)6 && n == 2 && r[0].srcOffset == flushed_at);
    for (uint32_t i = 0; i < n; i++) memcpy(gpu + r[i].dstOffset, mapped + r[i].srcOffset, r[i].size);
    copies++;
}
enum { BLOCKS = 6 };
static float block[BLOCKS][CAM_BLOCK_BYTES / 4], sent[BLOCKS][CAM_BLOCK_BYTES / 4];   // the game's, and as of the submission
static uint64_t address(int b) { return (uint64_t)(uintptr_t)block[b]; }
static int no_copy;
static int number(uint64_t a) { return (int)((a - address(0)) / CAM_BLOCK_BYTES); }
const uint8_t *vk_usnap_bytes(uint64_t a, uint64_t n) { CHECK(n <= CAM_BLOCK_BYTES); return no_copy ? NULL : (const uint8_t *)sent + (a - address(0)); }
int vk_usnap_find(uint64_t a, uint64_t n, uint64_t at, uint64_t align, VkDescriptorBufferInfo *o, uint64_t *hits) {
    (void)n, (void)align, (void)hits;
    CHECK(at == UINT32_MAX);
    return o->buffer = (VkBuffer)(uintptr_t)6, o->offset = (VkDeviceSize)number(a) * 0x1000, !no_copy;
}

// ---- the game
#define PROJ 0x70000e3688ull
#define VIEW_PROJ 0x70000e36f4ull
static float plain[BLOCKS][CAM_BLOCK_BYTES / 4];
static void copy_proj(int b, float shape, float mid) {
    float p[16] = {1.5f, 0, mid, 0, 0, 1.5f * shape, 0, 0, 0, 0, -1, -0.2f, 0, 0, -1, 0};
    memcpy(plain[b] + 28, p, 64), memcpy(block[b] + 28, p, 64);
    vk_dlaa_camera_copied(PROJ, address(b) + 0x70, 0x70);
}
static void copy_view_proj(int b) {
    for (int i = 0; i < 16; i++) plain[b][12 + i] = block[b][12 + i] = (float)(b * 31 + i * 7 - 40);
    vk_dlaa_camera_copied(VIEW_PROJ, address(b) + 0x30, 0x30);
}
static void camera(int b) { copy_proj(b, 1280 / 720.f, 0), copy_view_proj(b); }
static VkExec ex = {.cb = (VkCommandBuffer)(uintptr_t)1};
static void draw(uint64_t a, uint32_t w, VkImage z) {
    ex.ubo[0][1].addr = a, ex.ubo[0][1].size = CAM_BLOCK_BYTES;
    ex.depth = (VkExecTarget){.image = z, .format = VK_FORMAT_D32_SFLOAT, .width = w, .height = w * 9 / 16};
    ex.depth_range[0] = 0.25f, ex.depth_range[1] = 1;
    cam_scene_draw(&ex);
}
#define Z ((VkImage)(uintptr_t)11)
#define OTHER_Z ((VkImage)(uintptr_t)12)

static void cameras(void) {
    float px[2];
    draw(address(0), 1280, Z);
    CHECK(cam_block() == address(0) && cam_block_depth_range()[0] == 0.25f && cam_block_depth_range()[1] == 1);
    draw(address(1), 160, Z), CHECK(cam_block() == address(0));       // some small pass
    ex.depth.width = 1280, ex.depth.format = VK_FORMAT_D16_UNORM, ex.ubo[0][1].addr = address(1), cam_scene_draw(&ex);
    CHECK(cam_block() == address(0));
    ex.depth.format = VK_FORMAT_D32_SFLOAT, ex.ubo[0][1].size = 0x100, cam_scene_draw(&ex), CHECK(cam_block() == address(0));
    draw(0, 1280, Z), CHECK(cam_block() == address(0));
    draw(address(1), 1280, OTHER_Z), CHECK(cam_block() == address(1));   // no scene depth known yet
    cam_scene_depth(Z), draw(address(2), 1280, OTHER_Z), CHECK(cam_block() == address(1));
    draw(address(2), 1280, Z), CHECK(cam_block() == address(2));
    cam_frame(1), CHECK(!cam_block());
    cam_shift(px), CHECK(!px[0] && !px[1]);
    cam_restart(), draw(address(3), 1280, OTHER_Z), CHECK(cam_block() == address(3)), cam_restart(), CHECK(!cam_block());
}

static float shift_viewport(VkImage z) {
    VkViewport v = {10, 20, 1280, -720, 0, 1};
    ex.depth.image = z;
    cam_shift_viewport(&ex, &v);
    return v.x - 10;
}
static void viewports(void) {
    float px[2], seen[80][2];
    CHECK(!cam_in_blocks() && !shift_viewport(Z));
    cam_scene_depth(Z), CHECK(!shift_viewport(Z));                       // the first frame
    for (int i = 0; i < 40; i++) {
        cam_next_shift(1280, 1920), cam_frame(1);                         // 18 shifts at a scale of 1.5
        cam_shift_due(seen[i]), cam_shift(px), CHECK(!px[0] && !px[1] && fabsf(seen[i][0]) <= 0.5f && fabsf(seen[i][1]) <= 0.5f);
        CHECK(near(shift_viewport(Z), seen[i][0]) && !shift_viewport(OTHER_Z) && !shift_viewport(0));
        cam_shift(px), CHECK(!memcmp(px, seen[i], sizeof px));
        for (int k = 0; k < i; k++) CHECK((k % 18 == i % 18) == !memcmp(seen[k], seen[i], sizeof px));
    }
    CHECK(seen[0][0] == 0 && near(seen[0][1], 1 / 3.f - 0.5f) && seen[1][0] == -0.25f && near(seen[1][1], 2 / 3.f - 0.5f));
    over = 1, CHECK(!shift_viewport(Z)), over = 0;
    shift_viewport(Z), cam_frame(0);                                     // shifted, and nobody made a picture of it
    CHECK(cam_shift_rests() == 1 && !shift_viewport(Z));
    for (int i = 0; i < 60; i++) cam_next_shift(1280, 1920), CHECK(!shift_viewport(Z)), cam_frame(1);
    cam_next_shift(1280, 1920), shift_viewport(Z), cam_shift(px), CHECK(px[0] || px[1]);
    cam_frame(1), cam_frame(0), CHECK(cam_shift_rests() == 1 && !shift_viewport(Z));   // unshifted and not made: no rest
    static const struct { uint32_t w; int n; } lengths[] = {{1920, 16}, {960, 32}, {640, 72}, {480, 72}};
    for (int m = 0; m < 4; m++) {
        float first[2];
        cam_restart(), cam_scene_depth(Z);
        cam_next_shift(lengths[m].w, 1920), cam_shift_due(first);
        for (int i = 1; i <= lengths[m].n; i++) cam_next_shift(lengths[m].w, 1920), cam_shift_due(px), CHECK((i == lengths[m].n) == !memcmp(px, first, sizeof px));
    }
    camera(0), CHECK(!memcmp(block, plain, sizeof block));
    over = 1, cam_blocks_plain(&ex), CHECK(!barriers && !copies);
}

static void blocks(void) {
    float clip[2], other[2], px[2], rows[16];
    CHECK(cam_in_blocks());
    cam_game_present(), camera(0), memcpy(sent, block, sizeof sent);
    CHECK(cam_block_shift(address(0), clip) && (clip[0] || clip[1]) && fabsf(clip[0]) <= 1 / 1280.f && fabsf(clip[1]) <= 1 / 720.f);
    CHECK(clip[0] == 0 && near(clip[1], -2 * (1 / 3.f - 0.5f) / 720));
    for (int i = 0; i < 0x250; i++) {
        const int r = i / 4, k = i % 4;
        const float w = plain[0][24 + k];
        const float is = r == 3 ? plain[0][i] + clip[0] * w : r == 4 ? plain[0][i] + clip[1] * w : i == 30 ? -clip[0] : i == 34 ? -clip[1] : plain[0][i];
        CHECK(near(block[0][i], is));
    }
    CHECK(block[0][34] != 0);
    cam_game_present(), camera(0), camera(1), memcpy(sent, block, sizeof sent);
    CHECK(cam_block_shift(address(0), clip) && cam_block_shift(address(1), other) && !memcmp(clip, other, sizeof clip));
    CHECK(clip[0] == 2 * -0.25f / 1280);                                 // the next shift, once for the frame
    no_copy = 1, CHECK(cam_block_shift(address(1), other) && !memcmp(clip, other, sizeof clip)), no_copy = 0;
    draw(address(0), 1280, Z), cam_shift(px), CHECK(near(px[0], -0.25f) && near(px[1], 2 / 3.f - 0.5f));
    cam_shift_due(other), CHECK(!memcmp(px, other, sizeof px) && !shift_viewport(Z));
    cam_rows_as_is(sent[0], rows), CHECK(!memcmp(rows, sent[0] + 12, 32) && !memcmp(rows + 8, sent[0] + 28, 32));
    cam_rows_plain(sent[0], clip, rows);
    for (int i = 0; i < 8; i++) CHECK(near(rows[i], plain[0][12 + i]) && rows[8 + i] == plain[0][28 + i]);

    // cameras that keep what they are
    static const struct { float shape, mid; } not[] = {{1, 0}, {1280 / 720.f, -0.6f}, {1.9f, 0}};
    for (int i = 0; i < 3; i++) {
        copy_proj(2, not[i].shape, not[i].mid), copy_view_proj(2);
        CHECK(!memcmp(block[2], plain[2], sizeof block[2]));
        memcpy(sent, block, sizeof sent), CHECK(!cam_block_shift(address(2), clip) && !clip[0]);
    }
    for (int i = 0; i < 2; i++) {                                        // a shadow's, which has no perspective
        memcpy(block[2] + 28, plain[0] + 28, 64), block[2][42] = i ? -1 : 0, block[2][43] = 1;
        vk_dlaa_camera_copied(PROJ, address(2) + 0x70, 0x70), CHECK(!block[2][30] && !block[2][34]);
    }
    copy_proj(3, 1280 / 720.f, 0);                                       // the product elsewhere: the projection goes back
    CHECK(block[3][30] != 0), vk_dlaa_camera_copied(VIEW_PROJ, address(3) + 0x230, 0x230);
    for (int i = 0; i < 16; i++) CHECK(near(block[3][28 + i], plain[3][28 + i]));
    copy_view_proj(3), CHECK(!memcmp(block[3] + 12, plain[3] + 12, 64));
    memcpy(block[4] + 36, plain[0] + 28, 64), memcpy(plain[4] + 36, plain[0] + 28, 64), vk_dlaa_camera_copied(PROJ, address(4) + 0x90, 0x90), CHECK(!block[4][38]);
    vk_dlaa_camera_copied(1, address(4) + 0x70, 0x70), CHECK(!block[4][30]);
    scene_use.upscaled = 0, camera(4), CHECK(!memcmp(block[4], plain[4], 0x230)), scene_use.upscaled = 1;

    // after the scene, once per command buffer
    for (int b = 0; b < BLOCKS; b++) memcpy(gpu + b * 0x1000, sent[b], CAM_BLOCK_BYTES);
    ex.recorded = 0, cam_blocks_plain(&ex), CHECK(!copies && !barriers);
    over = 1, no_copy = 1, cam_blocks_plain(&ex), CHECK(!copies && !barriers), no_copy = 0;
    ex.cb = (VkCommandBuffer)(uintptr_t)2, cam_blocks_plain(&ex);
    CHECK(copies == 2 && barriers == 2 && copies_at_barrier == 2 && ex.recorded == 3);
    for (int b = 0; b < 2; b++) for (int i = 0; i < 0x250; i++) CHECK(near(((float *)(void *)(gpu + b * 0x1000))[i], plain[b][i]));
    cam_blocks_plain(&ex), CHECK(copies == 2);
    ex.cb = (VkCommandBuffer)(uintptr_t)3, cam_blocks_plain(&ex), CHECK(copies == 4);
    gfx_counters.frames++, cam_blocks_plain(&ex), CHECK(copies == 6);
    over = 0;

    // a shift nobody finished: the game's cameras rest too
    cam_frame(0), CHECK(cam_shift_rests() == 1);
    cam_game_present(), camera(5), CHECK(!memcmp(block[5], plain[5], 0x230));
    for (int i = 0; i < 60; i++) cam_frame(1);
    camera(5), CHECK(!memcmp(block[5], plain[5], 0x230));                // this frame has none
    cam_game_present(), camera(5), CHECK(memcmp(block[5], plain[5], 0x230));
    for (int i = 0; i < 5000; i++) CHECK(cam_rows_write(ex.cb, rows, (VkBuffer)(uintptr_t)6, 0));

    // more cameras than a frame has room for: whole ones or none, and the first sixteen keep theirs
    static float many[20][CAM_BLOCK_BYTES / 4];
    int shifted = 0;
    cam_game_present();
    for (int i = 0; i < 20; i++) {
        memcpy(many[i] + 28, plain[0] + 28, 64), vk_dlaa_camera_copied(PROJ, (uint64_t)(uintptr_t)many[i] + 0x70, 0x70);
        memcpy(many[i] + 12, plain[0] + 12, 64), vk_dlaa_camera_copied(VIEW_PROJ, (uint64_t)(uintptr_t)many[i] + 0x30, 0x30);
        const int p = !!memcmp(many[i] + 28, plain[0] + 28, 64), v = !!memcmp(many[i] + 12, plain[0] + 12, 64);
        CHECK(p == v), shifted += p;
    }
    CHECK(shifted == 16);
}

int main(void) {
    if (GAME == 143) blocks();
    else cameras(), viewports();
    return 0;
}
