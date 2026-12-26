// Runs runtime/vk_twin.c on a pretend device that follows Vulkan's rules for copies: a copy that reads what an earlier one
// wrote needs a barrier between them, and an image keeps its texels only once it has a layout. ARG: 1 as it ships, 0, 2.
// Compile with a runtime file's flags: clang <flags> tests/twin_test.c runtime/vk_twin.c -o t && ./t 1
#include "vk_twin.h"
#include "host.h"
#include "platform/platform.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("line %d, step %d: %s\n", __LINE__, step, #c); fflush(stdout); _Exit(1); } } while (0)
enum { STEPS = 400000, THINGS = 1 << 20, IMAGES = 14 };
static int step, knob;

static uint64_t x = 88172645463325252ull;
static uint32_t rnd(uint32_t n) { x ^= x << 13, x ^= x >> 7, x ^= x << 17; return (uint32_t)(x >> 24) % n; }

void rt_fatal(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); puts(" (fatal)"); fflush(stdout); _Exit(2); }
void rt_log(const char *f, ...) { (void)f; }
int rt_knob(const char *n, const char *d) { CHECK(!strcmp(n, "DEPTH_TWIN") && !strcmp(d, "1")); return knob; }
static VkCtx ctx;
VkCtx *vk_ctx(void) { return &ctx; }

// ---- the device
typedef struct {
    int kind, live;                     // 1 image, 2 buffer, 3 view
    VkFormat format;
    uint32_t w, h, layers, uses;
    uint64_t bytes, holds;              // which texels it holds
    int laid_out, wet;                  // wet: written, and no barrier since
    int of;                             // a view's image
    VkImageViewType type;
} Thing;
static Thing th[THINGS];
static int n_things = 100, live, copies, fail_in = -1;
static int new_thing(Thing t) { CHECK(n_things < THINGS); t.live = 1, th[n_things] = t, live++; return n_things++; }
static void end(uint64_t id, int kind) { CHECK(th[id].live && th[id].kind == kind); th[id].live = 0, live--; }
static int fails(void) { return fail_in > 0 && !--fail_in; }

static int bytes_of(VkFormat f) { return f == VK_FORMAT_R32_SFLOAT || f == VK_FORMAT_D32_SFLOAT ? 4 : f == VK_FORMAT_R16_UNORM || f == VK_FORMAT_D16_UNORM ? 2 : 0; }
VkResult vmaCreateImage(VmaAllocator v, const VkImageCreateInfo *c, const VmaAllocationCreateInfo *a, VkImage *i, VmaAllocation *m, VmaAllocationInfo *o) {
    (void)v, (void)a, (void)o;
    if (fails()) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    CHECK(c->sType == VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO && c->mipLevels == 1 && c->samples == 1 && c->imageType == VK_IMAGE_TYPE_2D && c->extent.depth == 1);
    *i = (VkImage)(uintptr_t)new_thing((Thing){.kind = 1, .format = c->format, .w = c->extent.width, .h = c->extent.height, .layers = c->arrayLayers, .uses = c->usage}), *m = NULL;
    return VK_SUCCESS;
}
VkResult vmaCreateBuffer(VmaAllocator v, const VkBufferCreateInfo *b, const VmaAllocationCreateInfo *a, VkBuffer *buf, VmaAllocation *m, VmaAllocationInfo *o) {
    (void)v, (void)a, (void)o;
    if (fails()) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    *buf = (VkBuffer)(uintptr_t)new_thing((Thing){.kind = 2, .bytes = b->size, .uses = b->usage}), *m = NULL;
    return VK_SUCCESS;
}
VkResult vkCreateImageView(VkDevice d, const VkImageViewCreateInfo *c, const VkAllocationCallbacks *a, VkImageView *v) {
    (void)d, (void)a;
    if (fails()) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    const Thing *i = &th[(uintptr_t)c->image];
    CHECK(i->live && c->format == i->format && c->subresourceRange.aspectMask == VK_IMAGE_ASPECT_DEPTH_BIT && c->subresourceRange.levelCount == 1);
    CHECK(c->subresourceRange.layerCount == (c->viewType == VK_IMAGE_VIEW_TYPE_2D ? 1 : i->layers));
    *v = (VkImageView)(uintptr_t)new_thing((Thing){.kind = 3, .of = (int)(uintptr_t)c->image, .type = c->viewType});
    return VK_SUCCESS;
}
void vmaDestroyImage(VmaAllocator v, VkImage i, VmaAllocation m) { (void)v, (void)m; end((uintptr_t)i, 1); }
void vmaDestroyBuffer(VmaAllocator v, VkBuffer b, VmaAllocation m) { (void)v, (void)m; end((uintptr_t)b, 2); }
void vkDestroyImageView(VkDevice d, VkImageView v, const VkAllocationCallbacks *a) { (void)d, (void)a; CHECK(th[th[(uintptr_t)v].of].live); end((uintptr_t)v, 3); }
static int compares;        // formats the driver compares: 1 R32, 2 R16
void vkGetPhysicalDeviceFormatProperties2(VkPhysicalDevice p, VkFormat f, VkFormatProperties2 *o) {
    (void)p;
    ((VkFormatProperties3 *)o->pNext)->optimalTilingFeatures = compares & (f == VK_FORMAT_R32_SFLOAT ? 1 : 2) ? VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_DEPTH_COMPARISON_BIT : 1;
}

static int covers(VkPipelineStageFlags2 s) { return !!(s & (VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_2_COPY_BIT)); }
static int touched[8], n_touched;
static void barrier(const VkDependencyInfo *d) {
    CHECK(d->memoryBarrierCount == 1);
    const VkMemoryBarrier2 *b = d->pMemoryBarriers;
    int writes = covers(b->srcStageMask) && b->srcAccessMask & (VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    int then = b->dstAccessMask & (VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_MEMORY_READ_BIT) && covers(b->dstStageMask);
    for (int i = 0; writes && then && i < n_touched; i++)
        if (!(th[touched[i]].kind == 1 && b->dstStageMask == VK_PIPELINE_STAGE_2_COPY_BIT)) th[touched[i]].wet = 0;    // an image is for the shader
    if (th[1].wet && b->srcStageMask == VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT && b->srcAccessMask & VK_ACCESS_2_MEMORY_WRITE_BIT && then) th[1].wet = 0;
    for (uint32_t i = 0; i < d->imageMemoryBarrierCount; i++) {
        const VkImageMemoryBarrier2 *m = &d->pImageMemoryBarriers[i];
        Thing *t = &th[(uintptr_t)m->image];
        CHECK(t->live && t->kind == 1 && t->uses && m->newLayout == VK_IMAGE_LAYOUT_GENERAL && m->subresourceRange.layerCount == t->layers);
        CHECK(m->srcStageMask == VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT && covers(m->dstStageMask) && m->dstAccessMask & VK_ACCESS_2_TRANSFER_WRITE_BIT);
        if (m->oldLayout == VK_IMAGE_LAYOUT_UNDEFINED) t->holds = 0;
        t->laid_out = 1;
    }
}
void vkCmdPipelineBarrier2(VkCommandBuffer c, const VkDependencyInfo *d) { CHECK(c == (VkCommandBuffer)0x99); barrier(d); }
static uint64_t need(const VkBufferImageCopy *r, const Thing *i) {
    CHECK(r->imageExtent.width == i->w && r->imageExtent.height == i->h && r->imageExtent.depth == 1 && r->imageSubresource.layerCount == i->layers && !r->imageSubresource.mipLevel);
    return (uint64_t)i->w * i->h * i->layers * (uint32_t)bytes_of(i->format);
}
void vkCmdCopyImageToBuffer(VkCommandBuffer c, VkImage from, VkImageLayout l, VkBuffer to, uint32_t n, const VkBufferImageCopy *r) {
    Thing *i = &th[(uintptr_t)from], *b = &th[(uintptr_t)to];
    CHECK(c && n == 1 && l == VK_IMAGE_LAYOUT_GENERAL && b->live && b->kind == 2 && b->uses & VK_BUFFER_USAGE_TRANSFER_DST_BIT && r->imageSubresource.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT);
    CHECK(b->bytes >= need(r, i) && !th[1].wet);
    b->holds = i->holds, b->wet = 1, copies++, touched[n_touched++ & 7] = (int)(uintptr_t)to;
}
void vkCmdCopyBufferToImage(VkCommandBuffer c, VkBuffer from, VkImage to, VkImageLayout l, uint32_t n, const VkBufferImageCopy *r) {
    Thing *b = &th[(uintptr_t)from], *i = &th[(uintptr_t)to];
    CHECK(c && n == 1 && l == VK_IMAGE_LAYOUT_GENERAL && b->live && i->live && i->laid_out && b->uses & VK_BUFFER_USAGE_TRANSFER_SRC_BIT && i->uses & VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    CHECK(r->imageSubresource.aspectMask == VK_IMAGE_ASPECT_DEPTH_BIT && b->bytes >= need(r, i) && !b->wet);
    i->holds = b->holds, i->wet = 1, touched[n_touched++ & 7] = (int)(uintptr_t)to;
}

// ---- submissions: what one may still use goes after it is done
static uint64_t issued = 5;
static struct { uint64_t fence; void (*fn)(void *); void *arg; } later[4096];
static int n_later;
uint64_t vk_sync_issued(void) { return issued; }
void vk_completion_add_free(uint64_t f, void (*fn)(void *), void *arg) { CHECK(f == issued + 1 && n_later < 4096); later[n_later].fence = f, later[n_later].fn = fn, later[n_later++].arg = arg; }
static void completed(uint64_t fence) {
    int k = 0;
    for (int i = 0; i < n_later; i++) if (later[i].fence <= fence) later[i].fn(later[i].arg); else later[k++] = later[i];
    n_later = k;
}

static VkTexImage img[IMAGES];
static uint64_t versions;
static void new_image(int i) {
    static const VkFormat f[] = {VK_FORMAT_R32_SFLOAT, VK_FORMAT_R32_SFLOAT, VK_FORMAT_R16_UNORM, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_D32_SFLOAT};
    int handle = 2 + (int)rnd(20);      // a handle can come back for another image
    for (int j = 0; j < IMAGES; j++) if (img[j].image == (VkImage)(uintptr_t)handle) return;
    VkTexImage t = {.image = (VkImage)(uintptr_t)handle, .format = f[rnd(5)], .aspect = VK_IMAGE_ASPECT_COLOR_BIT, .samples = rnd(12) ? 1 : 4, .depth = rnd(12) ? 1 : 3,
                    .width = 1 + rnd(5) * 64, .height = 1 + rnd(3) * 64, .layers = rnd(3) ? 1 : rnd(5)};
    if (t.format == VK_FORMAT_D32_SFLOAT) t.aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
    if (!rnd(15)) t.width = 4096, t.height = rnd(2) ? 4096 : 4097;
    if (t.width == 4096 && t.format == VK_FORMAT_R32_SFLOAT) t.layers = 1;
    img[i] = t;
    th[handle] = (Thing){.kind = 1, .live = 1, .format = t.format, .w = t.width, .h = t.height, .layers = t.layers ? t.layers : 1, .holds = ++versions};
}

int main(int argc, char **argv) {
    knob = argc > 1 ? atoi(argv[1]) : 1;
    compares = 2;
    static VkExec ex;
    ex.cb = (VkCommandBuffer)0x99;
    for (int i = 0; i < IMAGES; i++) while (!img[i].image) new_image(i);
    uint64_t dispatch = 0;
    int bound[512], n_bound = 0;        // views the submission being recorded uses
    struct { int i; uint64_t d; } had = {.i = -1};
    int given = 0, twice = 0, none = 0, too_big = 0;
    for (step = 0; step < STEPS; step++) {
        uint32_t k = rnd(100);
        if (k < 10) {
            for (int i = 0; i < n_bound; i++) CHECK(th[bound[i]].live && th[th[bound[i]].of].live);
            n_bound = 0, issued++; if (rnd(3)) completed(issued - rnd(2));
            continue;
        }
        if (k < 12) { new_image((int)rnd(IMAGES)), had.i = -1; continue; }
        if (k < 60 || !dispatch) {
            uint64_t d = vktw_dispatch();
            CHECK(d > dispatch);
            dispatch = d;
            for (int i = 0; i < IMAGES; i++) if (!rnd(3)) th[(uintptr_t)img[i].image].holds = ++versions, th[1].wet = 1;      // rendered in between
        }
        int i = rnd(3) ? (int)rnd(4) : (int)rnd(IMAGES), array = (int)rnd(2);
        const VkTexImage *t = &img[i];
        uint32_t layers = t->layers ? t->layers : 1;
        uint64_t size = (uint64_t)t->width * t->height * layers * (uint32_t)bytes_of(t->format);
        int want = knob && (t->format == VK_FORMAT_R32_SFLOAT || (t->format == VK_FORMAT_R16_UNORM && knob == 2)) && t->samples == 1 && t->depth == 1 && size <= 64u << 20;
        too_big += size > 64u << 20;
        int before = copies, had_live = live, failing = !rnd(200);
        uint32_t recorded = ex.recorded;
        fail_in = failing ? 1 + (int)rnd(4) : -1, n_touched = 0;
        VkImageView v = vktw_view(&ex, t, array, dispatch);
        int failed = failing && !fail_in;
        fail_in = -1;
        CHECK(!!v == (want && !failed));
        if (!v) { CHECK(copies == before && live == had_live && ex.recorded == recorded); none++; continue; }
        const Thing *view = &th[(uintptr_t)v], *twin = &th[view->of];
        CHECK(view->live && twin->live && view->type == (array ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D));
        CHECK(twin->w == t->width && twin->h == t->height && twin->layers == layers && bytes_of(twin->format) == bytes_of(t->format) && twin->format != t->format);
        CHECK(twin->holds == th[(uintptr_t)t->image].holds && !twin->wet && twin->uses & VK_IMAGE_USAGE_SAMPLED_BIT);
        CHECK(ex.recorded - recorded == (copies != before ? 5u : 0u));
        if (had.i == i && had.d == dispatch) { CHECK(copies == before); twice++; }
        CHECK(live < 100 + 5 * 8 + 5 * n_later);
        had.i = i, had.d = dispatch, given++;
        if (n_bound < 512) bound[n_bound++] = (int)(uintptr_t)v;
    }
    // As many images as there are twins, over and over: none is made again
    int made = 0;
    for (int i = 0; i < 24; i++) {
        VkTexImage t = {.image = (VkImage)(uintptr_t)(30 + i % 8), .format = VK_FORMAT_R32_SFLOAT, .aspect = 1, .samples = 1, .depth = 1, .width = 64, .height = 64, .layers = 1};
        th[30 + i % 8] = (Thing){.kind = 1, .live = 1, .format = t.format, .w = 64, .h = 64, .layers = 1, .holds = 1};
        if (i == 8) made = n_things;
        n_touched = 0;
        CHECK(!!vktw_view(&ex, &t, 0, vktw_dispatch()) == !!knob);
    }
    CHECK(n_things == made);
    completed(UINT64_MAX);
    vktw_shutdown();
    printf("knob %d: %d views, %d copies, %d again in one dispatch, %d without a twin (%d too big)\n", knob, given, copies, twice, none, too_big);
    CHECK(!live);
    CHECK(!knob || (given > 10000 && twice > 1000 && too_big > 100));
    puts("ok");
    return 0;
}
