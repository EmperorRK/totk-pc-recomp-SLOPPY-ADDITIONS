// runtime/fg_pictures.c against a pretended driver: which images there are and what is recorded into which. `done` gets a
// word for each thing recorded; images are numbers, ours from 1000 up.
#include "cfg.h"
#include "fg_hudless_spv.h"
#include "fg_pictures.h"
#include "host.h"
#include "vk_cfx.h"
#include "vk_rec.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void failed(int line, const char *c) { printf("line %d: %s\n", line, c); fflush(stdout); _Exit(1); }
#define CHECK(c) ((c) ? (void)0 : failed(__LINE__, #c))
static char done[1024], logged[600];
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
void rt_log(const char *f, ...) {
    va_list v;
    va_start(v, f), vsnprintf(logged, sizeof logged, f, v), va_end(v);
}

// ---- things made
typedef struct { VkFormat format, also; VkImageUsageFlags usage; uint32_t w, h; int there; } Made;
static Made made[200];
static int images, live, no_image = -1, no_view, no_pipe, no_push, no_float, idle, drained, locked;
#define NUMBER(x) ((int)(uintptr_t)(x))
static Made *of(VkImage i) { return CHECK(NUMBER(i) >= 1000 && made[NUMBER(i) - 1000].there), &made[NUMBER(i) - 1000]; }
static VkCtx ctx;
VkCtx *vk_ctx(void) { return &ctx; }
void vk_present_drain(void) { drained = 1; }
void vk_queue_lock(void) { CHECK(!locked && drained), locked = 1; }
void vk_queue_unlock(void) { CHECK(locked), locked = 0; }
VKAPI_ATTR VkResult VKAPI_CALL vkDeviceWaitIdle(VkDevice d) { (void)d; return CHECK(locked), idle = 1, VK_SUCCESS; }
VkResult vmaCreateImage(VmaAllocator a, const VkImageCreateInfo *b, const VmaAllocationCreateInfo *c, VkImage *o, VmaAllocation *m, VmaAllocationInfo *i) {
    (void)a, (void)c, (void)i;
    if (no_image-- == 0) return *o = (VkImage)(uintptr_t)666, VK_ERROR_OUT_OF_DEVICE_MEMORY;
    const VkImageFormatListCreateInfo *l = b->pNext;
    CHECK(images < 200 && b->mipLevels == 1 && b->arrayLayers == 1 && b->samples == VK_SAMPLE_COUNT_1_BIT && !!l == !!(b->flags & VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT));
    if (l) CHECK(l->sType == VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO && l->viewFormatCount == 2 && l->pViewFormats[0] == b->format);
    made[images] = (Made){b->format, l ? l->pViewFormats[1] : 0, b->usage, b->extent.width, b->extent.height, 1};
    return live++, *o = (VkImage)(uintptr_t)(1000 + images++), *m = (VmaAllocation)(uintptr_t)5, VK_SUCCESS;
}
void vmaDestroyImage(VmaAllocator a, VkImage i, VmaAllocation m) { (void)a, (void)m; CHECK(idle), of(i)->there = 0, live--; }
static int own_views, src_views, src_view[3];
static VkFormat src_view_format;
VKAPI_ATTR VkResult VKAPI_CALL vkCreateImageView(VkDevice d, const VkImageViewCreateInfo *i, const VkAllocationCallbacks *a, VkImageView *o) {
    (void)d, (void)a;
    const VkImageViewUsageCreateInfo *u = i->pNext;
    const VkImageSubresourceRange *r = &i->subresourceRange;
    CHECK(i->viewType == VK_IMAGE_VIEW_TYPE_2D && r->aspectMask == VK_IMAGE_ASPECT_COLOR_BIT && r->levelCount == 1 && r->layerCount == 1);
    CHECK(u && u->sType == VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO);
    if (no_view) return *o = (VkImageView)(uintptr_t)666, VK_ERROR_OUT_OF_HOST_MEMORY;
    if (NUMBER(i->image) >= 1000) {     // of an image of ours: to draw to
        const Made *m = of(i->image);
        CHECK((i->format == m->format || i->format == m->also) && u->usage == VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT && m->usage & u->usage && i->format == VK_FORMAT_R8G8B8A8_SRGB);
        own_views++;
    } else {
        CHECK(u->usage == VK_IMAGE_USAGE_SAMPLED_BIT);
        src_views++, src_view[0] = NUMBER(i->image), src_view[1] = (int)r->baseMipLevel, src_view[2] = (int)r->baseArrayLayer, src_view_format = i->format;
    }
    return *o = (VkImageView)(uintptr_t)(NUMBER(i->image) + 10000), VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyImageView(VkDevice d, VkImageView v, const VkAllocationCallbacks *a) { (void)d, (void)a; CHECK(idle && NUMBER(v) >= 11000), own_views--; }
void vk_defer_view(VkImageView v) { CHECK(NUMBER(v) < 11000), src_views--; }
VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceImageFormatProperties(VkPhysicalDevice p, VkFormat f, VkImageType t, VkImageTiling l, VkImageUsageFlags u, VkImageCreateFlags c, VkImageFormatProperties *o) {
    (void)p, (void)t, (void)l, (void)c, (void)o;
    CHECK(f == VK_FORMAT_B10G11R11_UFLOAT_PACK32 && u & VK_IMAGE_USAGE_STORAGE_BIT);
    return no_float ? VK_ERROR_FORMAT_NOT_SUPPORTED : VK_SUCCESS;
}

// ---- the pipeline
static int parts, pipes_asked;
VKAPI_ATTR VkResult VKAPI_CALL vkCreateDescriptorSetLayout(VkDevice d, const VkDescriptorSetLayoutCreateInfo *i, const VkAllocationCallbacks *a, VkDescriptorSetLayout *o) {
    (void)d, (void)a;
    CHECK(i->flags & VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR && i->bindingCount == 1 && i->pBindings->descriptorType == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE);
    return parts++, *o = (VkDescriptorSetLayout)(uintptr_t)21, VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL vkCreatePipelineLayout(VkDevice d, const VkPipelineLayoutCreateInfo *i, const VkAllocationCallbacks *a, VkPipelineLayout *o) {
    (void)d, (void)a;
    CHECK(i->setLayoutCount == 1 && NUMBER(i->pSetLayouts[0]) == 21);
    return parts++, *o = (VkPipelineLayout)(uintptr_t)22, VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL vkCreateShaderModule(VkDevice d, const VkShaderModuleCreateInfo *i, const VkAllocationCallbacks *a, VkShaderModule *o) {
    (void)d, (void)a;
    const int fs = i->codeSize == sizeof fg_hudless_spv && !memcmp(i->pCode, fg_hudless_spv, i->codeSize);
    return parts++, *o = (VkShaderModule)(uintptr_t)(23 + fs), VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL vkCreateGraphicsPipelines(VkDevice d, VkPipelineCache c, uint32_t n, const VkGraphicsPipelineCreateInfo *i, const VkAllocationCallbacks *a, VkPipeline *o) {
    (void)d, (void)c, (void)a;
    const VkPipelineRenderingCreateInfo *r = i->pNext;
    CHECK(n == 1 && r->colorAttachmentCount == 1 && r->pColorAttachmentFormats[0] == VK_FORMAT_R8G8B8A8_SRGB && NUMBER(i->layout) == 22 && i->stageCount == 2);
    CHECK(i->pStages[0].stage == VK_SHADER_STAGE_VERTEX_BIT && NUMBER(i->pStages[0].module) == 23 && NUMBER(i->pStages[1].module) == 24);
    CHECK(i->pColorBlendState->pAttachments->colorWriteMask == 0xf && !i->pColorBlendState->pAttachments->blendEnable && i->pRasterizationState->cullMode == VK_CULL_MODE_NONE);
    pipes_asked++;
    if (no_pipe) return *o = (VkPipeline)(uintptr_t)666, VK_ERROR_OUT_OF_HOST_MEMORY;
    return parts++, *o = (VkPipeline)(uintptr_t)25, VK_SUCCESS;
}
#define GONE(F, T, N) VKAPI_ATTR void VKAPI_CALL F(VkDevice d, T v, const VkAllocationCallbacks *a) { (void)d, (void)a; CHECK(NUMBER(v) >= N && NUMBER(v) < 30), parts--; }
GONE(vkDestroyShaderModule, VkShaderModule, 23) GONE(vkDestroyPipeline, VkPipeline, 25) GONE(vkDestroyPipelineLayout, VkPipelineLayout, 22) GONE(vkDestroyDescriptorSetLayout, VkDescriptorSetLayout, 21)
static void any_push(void) {}
PFN_vkCmdPushDescriptorSetKHR vk_pipeline_push_fn(void) { return no_push ? NULL : (PFN_vkCmdPushDescriptorSetKHR)any_push; }

// ---- recording
#define CB ((VkCommandBuffer)(uintptr_t)1)
static int open_pass;
void vk_cfx_barrier(VkCommandBuffer cb) { CHECK(cb == CB && !open_pass), did("| "); }
void rc_vkCmdPipelineBarrier2(VkCommandBuffer cb, const VkDependencyInfo *d) {
    const VkImageMemoryBarrier2 *b = d->pImageMemoryBarriers;
    CHECK(cb == CB && d->imageMemoryBarrierCount == 1 && b->oldLayout == VK_IMAGE_LAYOUT_UNDEFINED && b->newLayout == VK_IMAGE_LAYOUT_GENERAL && of(b->image));
    did("new%d ", NUMBER(b->image));
}
void rc_vkCmdBeginRendering(VkCommandBuffer cb, const VkRenderingInfo *i) {
    const int img = NUMBER(i->pColorAttachments->imageView) - 10000;
    const Made *m = of((VkImage)(uintptr_t)img);
    CHECK(cb == CB && !open_pass && i->renderArea.extent.width == m->w && i->renderArea.extent.height == m->h && i->layerCount == 1 && i->pColorAttachments->storeOp == VK_ATTACHMENT_STORE_OP_STORE);
    open_pass = 1, did("draw>%d(", img);
}
void rc_vkCmdEndRendering(VkCommandBuffer cb) { CHECK(cb == CB && open_pass), open_pass = 0, did(") "); }
void rc_vkCmdBindPipeline(VkCommandBuffer cb, VkPipelineBindPoint b, VkPipeline p) { CHECK(cb == CB && b == VK_PIPELINE_BIND_POINT_GRAPHICS && NUMBER(p) == 25), did("P"); }
void rc_vkCmdSetViewportWithCount(VkCommandBuffer cb, uint32_t n, const VkViewport *v) { (void)cb; CHECK(n == 1 && v->maxDepth == 1), did("%gx%g", v->width, v->height); }
void rc_vkCmdSetScissorWithCount(VkCommandBuffer cb, uint32_t n, const VkRect2D *v) { (void)cb; CHECK(n == 1 && v->extent.width); }
void rec_push(PFN_vkCmdPushDescriptorSetKHR f, VkCommandBuffer cb, VkPipelineBindPoint b, VkPipelineLayout l, uint32_t s, uint32_t n, const VkWriteDescriptorSet *w) {
    CHECK(f && cb == CB && b == VK_PIPELINE_BIND_POINT_GRAPHICS && NUMBER(l) == 22 && !s && n == 1 && w->pImageInfo->imageLayout == VK_IMAGE_LAYOUT_GENERAL);
    did("<%d", NUMBER(w->pImageInfo->imageView) - 10000);
}
void rc_vkCmdDraw(VkCommandBuffer cb, uint32_t a, uint32_t b, uint32_t c, uint32_t d) { CHECK(cb == CB && open_pass && a == 3 && b == 1 && !c && !d), did(" 3"); }
void rc_vkCmdCopyImage(VkCommandBuffer cb, VkImage from, VkImageLayout a, VkImage to, VkImageLayout b, uint32_t n, const VkImageCopy *r) {
    CHECK(cb == CB && !open_pass && a == VK_IMAGE_LAYOUT_GENERAL && b == a && n == 1 && of(to)->usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    did("copy%d.%u.%u>%d:%ux%u ", NUMBER(from), r->srcSubresource.mipLevel, r->srcSubresource.baseArrayLayer, NUMBER(to), r->extent.width, r->extent.height);
}
void rc_vkCmdBlitImage(VkCommandBuffer cb, VkImage from, VkImageLayout a, VkImage to, VkImageLayout b, uint32_t n, const VkImageBlit *r, VkFilter f) {
    CHECK(cb == CB && !open_pass && a == VK_IMAGE_LAYOUT_GENERAL && b == a && n == 1 && of(to)->usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT && f == VK_FILTER_NEAREST);
    CHECK(!memcmp(r->srcOffsets, r->dstOffsets, sizeof r->srcOffsets));
    did("blit%d.%u.%u>%d:%dx%d ", NUMBER(from), r->srcSubresource.mipLevel, r->srcSubresource.baseArrayLayer, NUMBER(to), r->srcOffsets[1].x, r->srcOffsets[1].y);
}

// ---- shots
static const char *shot, *folder;
const char *cfg_get(const char *n) { return !strcmp(n, "TOTK_FG_SHOT") ? shot : (CHECK(!strcmp(n, "TOTK_FG_SHOT_DIR")), folder); }
static int64_t world;
int64_t frame_step_world_us(void) { return world; }
static int buffers, no_buffer, written;
static uint8_t *memory[16];
static void (*later[16])(void *);
static void *later_arg[16];
static int laters;
VkResult vmaCreateBuffer(VmaAllocator a, const VkBufferCreateInfo *b, const VmaAllocationCreateInfo *c, VkBuffer *o, VmaAllocation *m, VmaAllocationInfo *i) {
    (void)a, (void)c;
    if (no_buffer) return VK_ERROR_OUT_OF_HOST_MEMORY;
    for (int k = 0; k < 16; k++)
        if (!memory[k]) {
            memory[k] = calloc(1, b->size), i->pMappedData = memory[k];
            return buffers++, *o = (VkBuffer)(uintptr_t)(k + 1), *m = (VmaAllocation)(uintptr_t)(k + 1), VK_SUCCESS;
        }
    return VK_ERROR_OUT_OF_HOST_MEMORY;
}
void vmaDestroyBuffer(VmaAllocator a, VkBuffer b, VmaAllocation m) { (void)a; CHECK((uintptr_t)b == (uintptr_t)m), free(memory[NUMBER(b) - 1]), memory[NUMBER(b) - 1] = NULL, buffers--; }
VkResult vmaInvalidateAllocation(VmaAllocator a, VmaAllocation m, VkDeviceSize o, VkDeviceSize s) { (void)a, (void)m, (void)o, (void)s; return VK_SUCCESS; }
void rc_vkCmdCopyImageToBuffer(VkCommandBuffer cb, VkImage i, VkImageLayout l, VkBuffer b, uint32_t n, const VkBufferImageCopy *r) {
    CHECK(cb == CB && l == VK_IMAGE_LAYOUT_GENERAL && n == 1 && r->imageExtent.width == 4 && r->imageExtent.height == 2);
    memory[NUMBER(b) - 1][4] = 200;     // the second pixel's red
    did("read%d ", NUMBER(i));
}
void vk_completion_add(uint64_t fence, void (*f)(void *), void *arg) { CHECK(fence == 77 && laters < 16), later[laters] = f, later_arg[laters++] = arg; }
int rt_write_png_try(const char *path, const uint8_t *rgba, uint32_t w, uint32_t h) {
    CHECK(w == 4 && h == 2 && rgba[4] == 200 && !rgba[0]);
    did("%s ", path);
    return written++, 1;
}
static void gpu_done(void) { for (int i = 0; i < laters; i++) later[i](later_arg[i]); laters = 0; }

#define SRC ((VkImage)(uintptr_t)3)
#define WIN ((VkImage)(uintptr_t)4)
enum { SMALL = VK_FORMAT_B10G11R11_UFLOAT_PACK32, HALVES = VK_FORMAT_R16G16B16A16_SFLOAT, BYTES = VK_FORMAT_R8G8B8A8_UNORM };

static void usual(void) {
    FgPictures p;
    CHECK(fg_pictures_take(CB, SRC, SMALL, 1, 2, 64, 32, 0, &p));
    EXPECT("new1000 new1001 new1002 new1003 draw>1000(P64x32<3 3) | ");
    CHECK(src_view[0] == 3 && src_view[1] == 1 && src_view[2] == 2 && src_view_format == (VkFormat)SMALL && !src_views);
    CHECK(NUMBER(p.before_hud) == 1000 && NUMBER(p.made) == 1001 && p.before_format == (VkFormat)BYTES && p.made_format == (VkFormat)BYTES && p.w == 64 && p.h == 32);
    CHECK(made[0].also == VK_FORMAT_R8G8B8A8_SRGB && made[0].usage & VK_IMAGE_USAGE_SAMPLED_BIT && made[1].usage & VK_IMAGE_USAGE_STORAGE_BIT && !(made[0].usage & VK_IMAGE_USAGE_STORAGE_BIT));
    CHECK(fg_pictures_finished(CB, &p, WIN, VK_FORMAT_R8G8B8A8_SRGB) == WIN);
    EXPECT("");
    fg_pictures_turn();
    CHECK(fg_pictures_take(CB, SRC, SMALL, 0, 0, 64, 32, 0, &p) && NUMBER(p.before_hud) == 1002 && NUMBER(p.made) == 1003);
    EXPECT("draw>1002(P64x32<3 3) | ");
    fg_pictures_turn();
    CHECK(fg_pictures_take(CB, SRC, SMALL, 0, 0, 64, 32, 0, &p) && NUMBER(p.before_hud) == 1000 && !idle);
    // Another size
    done[0] = 0;
    CHECK(fg_pictures_take(CB, SRC, SMALL, 0, 0, 80, 32, 0, &p) && idle && live == 4 && own_views == 2);
    EXPECT("new1004 new1005 new1006 new1007 draw>1004(P80x32<3 3) | ");
    CHECK(pipes_asked == 1);
    // An HDR display
    CHECK(fg_pictures_take(CB, SRC, SMALL, 1, 2, 80, 32, 1, &p) && p.before_format == (VkFormat)SMALL && p.made_format == (VkFormat)HALVES && live == 4 && own_views == 0);
    EXPECT("new1008 new1009 new1010 new1011 copy3.1.2>1008:80x32 | ");
    CHECK(fg_pictures_finished(CB, &p, WIN, SMALL) == WIN);
    CHECK(fg_pictures_take(CB, SRC, HALVES, 0, 0, 80, 32, 1, &p) && p.before_format == (VkFormat)HALVES);
    EXPECT("new1012 new1013 new1014 new1015 copy3.0.0>1012:80x32 | ");
    fg_pictures_release();
    CHECK(!live && !own_views && !parts);
}

static void hdr_copies(void) {          // a device whose shaders cannot write the small float format
    FgPictures p;
    no_float = 1;
    CHECK(fg_pictures_take(CB, SRC, SMALL, 1, 2, 80, 32, 1, &p) && p.before_format == (VkFormat)HALVES && live == 5);
    EXPECT("new1000 new1001 new1002 new1003 new1004 blit3.1.2>1000:80x32 | ");
    CHECK(NUMBER(fg_pictures_finished(CB, &p, WIN, SMALL)) == 1004);
    EXPECT("blit4.0.0>1004:80x32 | ");
    drained = 0;
    CHECK(fg_pictures_take(CB, SRC, SMALL, 1, 2, 80, 32, 1, &p) && !drained);
    CHECK(fg_pictures_take(CB, SRC, HALVES, 0, 0, 80, 32, 1, &p) && drained && live == 4 && fg_pictures_finished(CB, &p, WIN, HALVES) == WIN);
    fg_pictures_release();
    CHECK(!live);
}

static void faults(const char *which) {
    FgPictures p;
    const int nth = atoi(which);
    if (*which == 'p') no_pipe = 1; else if (*which == 'x') no_push = 1; else if (*which == 'v') no_view = 1; else no_image = nth;
    CHECK(!fg_pictures_take(CB, SRC, SMALL, 0, 0, 64, 32, 0, &p) && strstr(logged, "until the next start"));
    CHECK(!strstr(done, "draw"));
    if (*which == 'p' || *which == 'x') CHECK(!fg_pictures_take(CB, SRC, SMALL, 0, 0, 64, 32, 0, &p) && pipes_asked == (*which == 'p'));
    idle = 1, fg_pictures_release();
    CHECK(!live && !own_views && !parts);
}

static void shots(const char *when) {
    FgPictures p;
    const int timed = *when == 'w' || *when == 'W';
    shot = when, folder = timed ? "" : "out";
    CHECK(fg_pictures_take(CB, SRC, SMALL, 0, 0, 4, 2, 0, &p));
    done[0] = 0;
    for (int f = 1; f < 12; f++) {
        world = f * 1000000;            // w5: from the fifth second on, which is frame 5
        fg_pictures_shoot(CB, 77, (uint64_t)f, &p, WIN, VK_FORMAT_R8G8B8A8_SRGB);
        const int in = f >= 5 && f <= 7;
        CHECK(laters == 3 * in && buffers == laters);
        char want[300] = "";
        const char *to = timed ? "." : "out";
        if (in) snprintf(want, sizeof want, "| read4 read1001 read1000 %s/fg_%d_real.png %s/fg_%d_gen.png %s/fg_%d_hudless.png ", to, f, to, f, to, f);
        gpu_done();
        EXPECT(want);
    }
    CHECK(written == 9 && !buffers);
}

int main(int argc, char **argv) {
    if (argc == 1) usual();
    else if (!strcmp(argv[1], "halves")) hdr_copies();
    else if (!strcmp(argv[1], "shot")) shots(argv[2]);
    else if (!strcmp(argv[1], "noshot")) {
        FgPictures p = {.w = 4, .h = 2};
        no_buffer = 1, shot = "3";
        for (int f = 0; f < 9; f++) fg_pictures_shoot(CB, 77, (uint64_t)f, &p, WIN, BYTES);
        CHECK(!laters);
        shot = NULL;
    } else faults(argv[2]);
    puts("ok");
}
