// Runs runtime/vk_views.c without a device. Random textures come and go under a few image handles; each view that is asked
// for is compared with what the game would see, layer by layer and channel by channel.
// Compile with a runtime file's flags: clang <flags> tests/views_test.c runtime/vk_views.c -o t && ./t
#include "vk_views.h"
#include "gfx.h"
#include "host.h"
#include "platform/platform.h"
#include "vk_rec.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("line %d: %s\n", __LINE__, #c); fflush(stdout); _Exit(1); } } while (0)
#define STEPS 1000000
#define IMAGES 24
#define VIEWS 200000

static VkCtx ctx;
VkCtx *vk_ctx(void) { return &ctx; }
void rt_fatal(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); puts(" (fatal)"); fflush(stdout); _Exit(2); }
void vk_exec_bc_gone(VkImage i) { (void)i; }
void vk_hdr_image_gone(VkImage i) { (void)i; }
void vk_color_image_gone_vk(VkImage i) { (void)i; }
uint64_t vk_sync_fence_done(void) { return 0; }
int vk_memx_mode = 1;
void vk_memx_bad(const char *f, int l, size_t n) { (void)f, (void)l, (void)n; }
int vk_pipeline_tex_type(int t) { return 100 + t; }
static int locked, uploads, samplers;
void vk_texture_lock(void) { locked++; }
void vk_texture_unlock(void) { locked--; }
VkCommandBuffer vk_upload_begin(void) { return uploads++, NULL; }
void vk_upload_end(void) {}
void vkCmdPipelineBarrier2(VkCommandBuffer c, const VkDependencyInfo *d) { (void)c; CHECK(d->pImageMemoryBarriers->newLayout == VK_IMAGE_LAYOUT_GENERAL); }
VkSampler vk_sampler_for(const samp_par *s) { (void)s; return (VkSampler)(uintptr_t)++samplers; }

// ---- images and views as the driver knows them
static VkTexImage tex[IMAGES];
typedef struct { VkImage image; VkvSpec s; int live, marked; } Made;
static Made made[VIEWS];
static int nmade, live;

static VkvSpec spec_of(const VkImageViewCreateInfo *c) {
    VkvSpec s = {.format = c->format, .type = c->viewType, .aspect = c->subresourceRange.aspectMask, .level = c->subresourceRange.baseMipLevel,
                 .levels = c->subresourceRange.levelCount, .layer = c->subresourceRange.baseArrayLayer, .layers = c->subresourceRange.layerCount,
                 .usage = c->pNext ? ((const VkImageViewUsageCreateInfo *)c->pNext)->usage : 0};
    const VkComponentSwizzle w[4] = {c->components.r, c->components.g, c->components.b, c->components.a};
    for (int i = 0; i < 4; i++) s.swizzle[i] = (uint8_t)(w[i] - VK_COMPONENT_SWIZZLE_ZERO);   // zero, one, r, g, b, a: both orders agree
    return s;
}
VkResult vkCreateImageView(VkDevice d, const VkImageViewCreateInfo *c, const VkAllocationCallbacks *a, VkImageView *v) {
    (void)d, (void)a;
    VkvSpec s = spec_of(c);
    for (int i = nmade > 4000 ? nmade - 4000 : 0; i < nmade; i++)
        CHECK(!made[i].live || made[i].image != c->image || memcmp(&made[i].s, &s, sizeof s));   // nothing is made twice
    CHECK(nmade < VIEWS);
    made[nmade++] = (Made){c->image, s, 1, 0}, live++;
    *v = (VkImageView)(uintptr_t)nmade;
    return VK_SUCCESS;
}
static void drop(VkImageView v) { Made *m = &made[(uintptr_t)v - 1]; CHECK(m->live); m->live = 0, live--; }
void vkDestroyImageView(VkDevice d, VkImageView v, const VkAllocationCallbacks *a) { (void)d, (void)a; drop(v); }
static int one_shot;   // the view of an image that is gone already
void vk_rt_mat_view_gone(VkImageView v) { made[(uintptr_t)v - 1].marked = 1; }
void vk_defer_view(VkImageView v) { CHECK(one_shot || made[(uintptr_t)v - 1].marked); drop(v); }

static int blanks;
static VkImageCreateInfo blank[400];
VkResult vmaCreateImage(VmaAllocator v, const VkImageCreateInfo *c, const VmaAllocationCreateInfo *a, VkImage *i, VmaAllocation *m, VmaAllocationInfo *o) {
    (void)v, (void)a, (void)o;
    blank[blanks++] = *c; *i = (VkImage)(uintptr_t)(0x10000 + blanks), *m = NULL;
    return VK_SUCCESS;
}
static int blanks_gone, buffers;
void vmaDestroyImage(VmaAllocator v, VkImage i, VmaAllocation m) { (void)v, (void)i, (void)m; blanks_gone++; }
static uint8_t zeros[VKV_ZEROS];
VkResult vmaCreateBuffer(VmaAllocator v, const VkBufferCreateInfo *b, const VmaAllocationCreateInfo *a, VkBuffer *buf, VmaAllocation *m, VmaAllocationInfo *i) {
    (void)v, (void)a; memset(zeros, 1, sizeof zeros); CHECK(b->size == sizeof zeros);
    *buf = (VkBuffer)zeros, *m = NULL, i->pMappedData = zeros, buffers++;
    return VK_SUCCESS;
}
void vmaDestroyBuffer(VmaAllocator v, VkBuffer b, VmaAllocation m) { (void)v, (void)b, (void)m; buffers--; }
VkResult vkCreateBufferView(VkDevice d, const VkBufferViewCreateInfo *c, const VkAllocationCallbacks *a, VkBufferView *v) { (void)d, (void)a; *v = (VkBufferView)c->buffer; buffers++; return VK_SUCCESS; }
void vkDestroyBufferView(VkDevice d, VkBufferView v, const VkAllocationCallbacks *a) { (void)d, (void)v, (void)a; buffers--; }

static uint64_t x = 88172645463325252ull;
static uint32_t rnd(uint32_t n) { x ^= x << 13, x ^= x >> 7, x ^= x << 17; return (uint32_t)(x >> 24) % n; }

static void new_texture(int i) {
    static const VkImageAspectFlags as[] = {1, 1, 1, 2, 4, 6};
    VkTexImage t = {.image = (VkImage)(uintptr_t)(i + 1), .format = (VkFormat)(1 + rnd(50)), .levels = 1 + rnd(5), .layers = 1, .samples = 1};
    t.aspect = as[rnd(6)];
    t.usage = VK_IMAGE_USAGE_SAMPLED_BIT | (rnd(3) ? VK_IMAGE_USAGE_STORAGE_BIT : 0);
    uint32_t k = rnd(6);
    t.type = k == 0 ? VK_IMAGE_TYPE_1D : k == 1 ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    if (k != 1) t.layers = 1 + rnd(15);
    int arr = t.layers > 1;
    t.view_type = k == 0 ? (arr ? VK_IMAGE_VIEW_TYPE_1D_ARRAY : VK_IMAGE_VIEW_TYPE_1D) : k == 1 ? VK_IMAGE_VIEW_TYPE_3D : arr ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
    if (k == 2) t.samples = 4;
    if (k == 3) t.layers = 6 * (1 + rnd(3)), t.view_type = t.layers > 6 ? VK_IMAGE_VIEW_TYPE_CUBE_ARRAY : VK_IMAGE_VIEW_TYPE_CUBE;
    for (int c = 0; c < 4; c++) t.swz[c] = (uint8_t)rnd(6);
    if (!rnd(3)) t.chan[0] = 4, t.chan[1] = 3, t.chan[2] = 2, t.chan[3] = 5;
    t.alpha_one = !rnd(3), t.block_views = !rnd(6);
    tex[i] = t;
}

// What channel out of a texel reads: 0 and 1, or 10 + the image's component
static int reads(const VkTexImage *t, uint8_t sel) {
    if (sel < 2) return sel;
    if (sel == 5 && t->alpha_one) return 1;
    return 10 + (t->chan[0] ? t->chan[sel - 2] : sel) - 2;
}

static void ask(const VkTexImage *t) {
    static const uint16_t kinds[] = {1, 0x101, 3, 0x103, 4, 5, 0x105, 0x203, 0x303, 0x403};
    view_t v = {.set_levels = rnd(2), .set_layers = rnd(2), .set_swizzle = rnd(2), .set_dsmode = rnd(2), .dsmode = rnd(3),
                .base_level = (uint8_t)rnd(6), .nlevels = (uint8_t)rnd(6), .min_layer = (uint16_t)rnd(14), .nlayers = (uint16_t)rnd(16)};
    for (int c = 0; c < 4; c++) v.swz[c] = (uint8_t)rnd(6);
    int hv = (int)rnd(2), storage = !rnd(3);
    uint16_t type = kinds[rnd(10)];
    int dim = type & 0xff, arr = !!(type & 0x100), ms = !!(type & 0x200);
    // The levels and layers the game's view has, one by one
    uint32_t lv = 0, ly = 0, l0 = hv && v.set_levels ? v.base_level : 0, y0 = hv && v.set_layers ? v.min_layer : 0;
    for (uint32_t l = 0; l < t->levels; l++) lv += l >= l0 && !(hv && v.set_levels && v.nlevels && l >= l0 + v.nlevels);
    for (uint32_t y = 0; y < t->layers; y++) ly += y >= y0 && !(hv && v.set_layers && v.nlayers && y >= y0 + v.nlayers);
    int is_cube = t->view_type == VK_IMAGE_VIEW_TYPE_CUBE || t->view_type == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY;
    int ok = lv && (dim == 4 || ly) && (dim == 1 ? t->type == VK_IMAGE_TYPE_1D : dim == 4 ? t->type == VK_IMAGE_TYPE_3D : t->type == VK_IMAGE_TYPE_2D) &&
             ms == (t->samples > 1) && !(storage && (ms || !(t->usage & VK_IMAGE_USAGE_STORAGE_BIT)));
    if (dim == 4) y0 = 0, ly = 1;
    else if (dim == 5) { ok = ok && is_cube; if (arr) ly = ly / 6 * 6; else ly = y0 + 6 <= t->layers ? 6 : 0; ok = ok && ly; }
    else if (!arr) ly = 1;

    int before = nmade;
    one_shot = t->gone;
    VkImageView got = vkv_shader(t, &v, hv, type, storage);
    one_shot = 0;
    CHECK(!!got == ok);
    if (!got) { CHECK(nmade == before); return; }
    const Made *m = &made[(uintptr_t)got - 1];
    CHECK(m->image == t->image && m->live == !t->gone && m->s.format == (uint32_t)t->format);
    CHECK(m->s.level == l0 && m->s.levels == (storage ? 1 : lv) && m->s.layer == y0 && m->s.layers == ly);
    CHECK(m->s.type == (uint32_t)(dim == 1 ? (arr ? VK_IMAGE_VIEW_TYPE_1D_ARRAY : VK_IMAGE_VIEW_TYPE_1D) : dim == 4 ? VK_IMAGE_VIEW_TYPE_3D :
                                  dim == 5 && !storage ? (arr ? VK_IMAGE_VIEW_TYPE_CUBE_ARRAY : VK_IMAGE_VIEW_TYPE_CUBE) :
                                  dim == 5 || arr ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D));
    CHECK(m->s.usage == (t->block_views ? VK_IMAGE_USAGE_SAMPLED_BIT : 0));
    int stencil = t->aspect == 4 || (t->aspect == 6 && hv && v.set_dsmode && v.dsmode == NVN_TEXTURE_DEPTH_STENCIL_MODE_STENCIL);
    CHECK(m->s.aspect == (uint32_t)(t->aspect == 1 ? 1 : stencil ? 4 : 2));
    for (int c = 0; c < 4; c++) {
        int seen = m->s.swizzle[c] < 2 ? m->s.swizzle[c] : 10 + m->s.swizzle[c] - 2;
        CHECK(seen == (storage ? 10 + c : reads(t, hv && v.set_swizzle ? v.swz[c] : t->swz[c])));
    }
}

int main(void) {
    for (int i = 0; i < IMAGES; i++) new_texture(i);
    int taken = 0;
    for (int s = 0; s < STEPS && nmade < VIEWS - 10; s++) {
        int i = (int)rnd(IMAGES);
        VkTexImage *t = &tex[i];
        uint32_t what = rnd(1000);
        if (what < 6) {           // the image goes, and its handle comes back as another image
            if (what == 0) { VkvImage *e = vkv_take(t->image); for (int k = 0; k < nmade; k++) made[k].marked = 0; vkv_free(e), taken++; }
            else vk_exec_image_gone(t->image);
            if (what == 1) t->gone = 1, ask(t), ask(t);
            for (int k = 0; k < nmade; k++) CHECK(!made[k].live || made[k].image != t->image);
            new_texture(i);
        } else if (what < 300 && !(t->aspect & 6)) {
            uint32_t l = rnd(t->levels), y = rnd(t->layers), n = 1 + rnd(t->layers - y);
            int blocks = t->block_views && rnd(2);
            VkFormat f = (VkFormat)(60 + rnd(2));
            VkImageView a = vk_exec_target_view(t, f, VK_IMAGE_VIEW_TYPE_2D_ARRAY, 1, l, y, n, blocks);
            const Made *m = &made[(uintptr_t)a - 1];
            const VkvSpec w = {.format = f, .type = VK_IMAGE_VIEW_TYPE_2D_ARRAY, .aspect = 1, .level = l, .levels = 1, .layer = y, .layers = n,
                               .usage = blocks ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : 0, .swizzle = {2, 3, 4, 5}};
            CHECK(!locked && m->live && m->image == t->image && !memcmp(&m->s, &w, sizeof w));
        } else ask(t);
    }
    for (int i = 0; i < IMAGES; i++) vk_exec_image_gone(tex[i].image);
    CHECK(!live && taken);

    vkv_open(), vkv_open();
    CHECK(samplers == 2 && buffers == 2 && !zeros[0] && !zeros[VKV_ZEROS - 1]);
    static const uint16_t kinds[] = {1, 0x101, 3, 0x103, 4, 5, 0x105, 0x203, 0x303, 2, 0x401, 0x403, 0x503, 0x405, 0x505, 0x603};
    static const uint8_t dims[] = {0, 4, 1, 5, 2, 3, 6, 1, 5, 1, 0, 1, 5, 3, 6, 1};   // the VkImageViewType each must have
    for (int round = 0; round < 2; round++)
        for (int k = 0; k < 16; k++)
            for (int st = 0; st < 2; st++)
                for (int f = 0; f < 256; f++) {
                    VkImageView a = vkv_no_image(kinds[k], st, (uint8_t)f);
                    const Made *m = &made[(uintptr_t)a - 1];
                    const VkImageCreateInfo *c = &blank[(uintptr_t)m->image - 0x10001];
                    CHECK(m->live && m->s.type == (st && (kinds[k] & 0xff) == 5 ? 5u : dims[k]) && m->s.format == (uint32_t)c->format);
                    if (k > 9 && st) continue;   // nothing compares a storage image
                    CHECK(m->s.aspect == (k > 9 ? 2u : 1u) && (k <= 9 || (c->format == VK_FORMAT_D32_SFLOAT && c->usage == VK_IMAGE_USAGE_SAMPLED_BIT)));
                    CHECK(k > 9 || c->usage == (VK_IMAGE_USAGE_SAMPLED_BIT | (c->samples > 1 ? 0u : (uint32_t)VK_IMAGE_USAGE_STORAGE_BIT)));
                    CHECK((c->samples > 1) == !!(kinds[k] & 0x200) && c->arrayLayers == m->s.layers);
                    CHECK((m->s.type != 3 && m->s.type != 6) || (m->s.layers == 6 && c->flags & VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT));
                    if (st && f == 11 && k < 7) CHECK(c->format == VK_FORMAT_R32_UINT);
                    if (st && f == 39 && k < 7) CHECK(c->format == VK_FORMAT_B10G11R11_UFLOAT_PACK32);
                    if (k > 9) continue;
                    if (!st || k == 7 || k == 8 || !f || f == 25 || f > 39) CHECK(c->format == VK_FORMAT_R8G8B8A8_UNORM);
                }
    int was = blanks;
    CHECK(uploads == was && live == was);
    vkv_shutdown();
    CHECK(!live && !buffers && blanks_gone == was);
    printf("ok: %d views made, %d stand-ins\n", nmade - was, was);
    return 0;
}
