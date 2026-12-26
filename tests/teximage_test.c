// Runs vkx_spec and vkx_create of runtime/vk_teximage.c without a device: random textures against what Vulkan allows an image
// to be, what the game must be able to do with it, and the driver faults that must stay avoided; then memory running out.
// Compile with a runtime file's flags: clang <flags> tests/teximage_test.c runtime/vk_teximage.c runtime/nvn_tex.c -o t && ./t
#include "vk_teximage.h"
#include "cfg.h"
#include "host.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("line %d: %s\n", __LINE__, #c); fflush(stdout); _Exit(1); } } while (0)

static VkCtx ctx;
VkCaps vk_caps;
VkCtx *vk_ctx(void) { return &ctx; }
void rt_fatal(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); fflush(stdout); _Exit(2); }
void rt_log(const char *f, ...) { (void)f; }
const char *cfg_get(const char *n) { (void)n; return NULL; }
int cfg_int(const char *n) { (void)n; return 2; }
int rt_knob(const char *n, const char *d) { (void)n; return atoi(d); }
int vk_contact_strength(void) { return 0; }
int vk_scene_needs_storage(void) { return 0; }

static uint64_t x = 88172645463325252ull;
static uint32_t rnd(uint32_t n) { x ^= x << 13, x ^= x >> 7, x ^= x << 17; return (uint32_t)(x >> 24) % n; }

// ---- a device
static int takes_blocks, zero_thin;   // zero_thin: a 3D image with blocks and no storage usage comes out empty
static int can(const VkImageCreateInfo *c) { return takes_blocks || !(c->flags & VK_IMAGE_CREATE_BLOCK_TEXEL_VIEW_COMPATIBLE_BIT); }
static VkDeviceSize bytes(const VkImageCreateInfo *c) { return zero_thin && !(c->usage & VK_IMAGE_USAGE_STORAGE_BIT) ? 0 : 4096; }

static const struct { int nvn; TexVkFormat f; } fmts[] = {
    {0x25, {.vk = VK_FORMAT_R8G8B8A8_UNORM, .ideal = VK_FORMAT_R8G8B8A8_UNORM}},
    {0x3f, {.vk = VK_FORMAT_B10G11R11_UFLOAT_PACK32, .ideal = VK_FORMAT_B10G11R11_UFLOAT_PACK32}},
    {0x32, {.vk = VK_FORMAT_D16_UNORM, .ideal = VK_FORMAT_D16_UNORM, .depth = 1}},
    {0x35, {.vk = VK_FORMAT_D32_SFLOAT_S8_UINT, .ideal = VK_FORMAT_D24_UNORM_S8_UINT, .depth = 1, .stencil = 1}},
    {0x31, {.vk = VK_FORMAT_S8_UINT, .ideal = VK_FORMAT_S8_UINT, .stencil = 1}},
    {0x49, {.vk = VK_FORMAT_BC4_UNORM_BLOCK, .ideal = VK_FORMAT_BC4_UNORM_BLOCK}},
    {0x79, {.vk = VK_FORMAT_R8G8B8A8_UNORM, .ideal = VK_FORMAT_ASTC_4x4_UNORM_BLOCK, .astc_bw = 4, .astc_bh = 4}},
    {0x80, {.vk = VK_FORMAT_ASTC_8x8_UNORM_BLOCK, .ideal = VK_FORMAT_ASTC_8x8_UNORM_BLOCK}}};
static TexVkFormat fmt_of(int i) { return fmts[i].f; }

static void one(void) {
    static const uint32_t sides[] = {1, 4, 6, 32, 255, 256, 480, 640, 960, 1920, 8192};
    static const int sizes[] = {0, 1, 2, 4, 8};
    int fi = (int)rnd(8), target = (int)rnd(11);
    TexVkFormat f = fmt_of(fi);
    tex_t t = {0};
    nvn_texdesc *d = &t.d;
    d->format = fmts[fi].nvn, d->target = target, d->levels = rnd(16), d->width = sides[rnd(11)], d->height = rnd(2) ? d->width : sides[rnd(11)];
    d->depth = rnd(3) ? 1 + rnd(14) : 6 * (1 + rnd(3));
    d->flags = (rnd(2) ? NVN_TEXTURE_FLAGS_IMAGE : 0) | (rnd(4) ? 0 : 1 << rnd(11));
    if (target == NVN_TEXTURE_TARGET_2D_MULTISAMPLE || target == NVN_TEXTURE_TARGET_2D_MULTISAMPLE_ARRAY) d->samples = sizes[rnd(5)];
    uint64_t gpu = RT_GPU_VA_BASE + 4096;
    t.mem = rnd(8) ? rnd(3) ? (uint8_t *)0x10000 : (uint8_t *)(uintptr_t)gpu : NULL;
    t.pool_flags = (uint16_t)(1 << rnd(3)), t.has_layout = !rnd(8);
    nvn_tex_layout(d, &t.L);
    VkxHost h = {.features = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | (rnd(6) ? VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT : 0) |
                             (rnd(3) ? VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT : 0),
                 .max_side = 16384, .shadow_scale = 1 + (int)rnd(4), .blocks_2d = (int)rnd(2), .blocks_3d = (int)rnd(2), .scene_writes = (int)rnd(2),
                 .loop_layout = (int)rnd(2), .can = can, .bytes = bytes};
    takes_blocks = !!rnd(4), zero_thin = !rnd(3);

    int ds = f.depth || f.stencil, multi = d->samples > 1, bc4 = fi == 5;
    // The CPU provides texels where it can reach the pool and the GPU keeps no private form of them.
    int reach = t.mem && (uintptr_t)t.mem < 0x100000, hidden = d->flags & (1 | 8 | 128 | 256 | 1024);
    int mirrored = reach && (t.has_layout || (t.pool_flags & 6 && !hidden && !multi && !ds && target != NVN_TEXTURE_TARGET_BUFFER));
    CHECK(vkx_mirrored(&t) == mirrored);
    VkxSpec s;
    int got = vkx_spec(&t, &f, &h, &s);
    CHECK(got == (target != NVN_TEXTURE_TARGET_BUFFER));
    if (!got) return;
    const VkImageCreateInfo *c = &s.ci;
    VkImageUsageFlags attach = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;

    // ---- a legal image
    uint32_t side = c->extent.width > c->extent.height ? c->extent.width : c->extent.height;
    side = side > c->extent.depth ? side : c->extent.depth;
    CHECK(c->mipLevels >= 1 && side >> (c->mipLevels - 1) && c->arrayLayers >= 1 && c->format == f.vk);
    CHECK(c->mipLevels == (multi ? 1 : d->levels <= 1 ? 1 : (side >> (d->levels - 1)) ? d->levels : c->mipLevels));
    CHECK(multi || d->levels <= c->mipLevels || !(side >> c->mipLevels));   // no level the game has is missing
    CHECK(c->imageType == VK_IMAGE_TYPE_3D ? c->arrayLayers == 1 : c->extent.depth == 1);
    CHECK(c->imageType != VK_IMAGE_TYPE_1D || c->extent.height == 1);
    CHECK((int)c->samples == (multi ? d->samples : 1) && !(multi && c->usage & VK_IMAGE_USAGE_STORAGE_BIT));
    int faces = target == NVN_TEXTURE_TARGET_CUBEMAP || target == NVN_TEXTURE_TARGET_CUBEMAP_ARRAY;
    int cube = (c->flags & VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT) != 0;
    CHECK(cube == (faces && c->extent.width == c->extent.height && c->arrayLayers >= 6));   // never on another array (AMD)
    CHECK(cube == (s.view == VK_IMAGE_VIEW_TYPE_CUBE || s.view == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY));
    CHECK(ds == (s.aspect != VK_IMAGE_ASPECT_COLOR_BIT) && ds == !(c->flags & VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT));
    CHECK(!f.depth == !(s.aspect & VK_IMAGE_ASPECT_DEPTH_BIT) && !f.stencil == !(s.aspect & VK_IMAGE_ASPECT_STENCIL_BIT));

    // ---- the game's shape
    static const int dims[] = {1, 2, 3, 1, 2, 2, 2, 2, 2, 2};
    static const VkImageType types[] = {0, VK_IMAGE_TYPE_1D, VK_IMAGE_TYPE_2D, VK_IMAGE_TYPE_3D};
    CHECK(c->imageType == types[dims[target]]);
    int array = target == NVN_TEXTURE_TARGET_1D_ARRAY || target == NVN_TEXTURE_TARGET_2D_ARRAY || target == NVN_TEXTURE_TARGET_2D_MULTISAMPLE_ARRAY;
    CHECK(c->arrayLayers == (target == 3 ? d->height : target == NVN_TEXTURE_TARGET_CUBEMAP ? 6 : array || faces ? d->depth : 1));
    if (array) CHECK(s.view == VK_IMAGE_VIEW_TYPE_1D_ARRAY || s.view == VK_IMAGE_VIEW_TYPE_2D_ARRAY);
    CHECK(c->extent.width == d->width * s.scale && (dims[target] == 1 || c->extent.height == d->height * s.scale));
    CHECK(dims[target] != 3 || c->extent.depth == d->depth);
    // Enlarged: shadow maps, and never where texels must fit the storage
    int shadow = fi == 2 && target == NVN_TEXTURE_TARGET_2D_ARRAY && d->width == d->height && d->width >= 256 && d->depth > 1 && d->depth < 5;
    CHECK(s.scale == (shadow && !mirrored && d->width * h.shadow_scale <= 16384 ? h.shadow_scale : 1));

    // ---- uses
    int blocks_ok = bc4 && !multi && takes_blocks && (dims[target] == 3 ? h.blocks_3d : dims[target] == 2 ? h.blocks_2d : 1);
    CHECK(s.block_views == blocks_ok);
    int colour = !ds && h.features & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT, storable = !multi && h.features & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT;
    CHECK(!(s.usage & attach) == !(ds ? h.features & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT : colour || s.block_views));
    CHECK(!(s.usage & VK_IMAGE_USAGE_STORAGE_BIT) == !(storable && (d->flags & NVN_TEXTURE_FLAGS_IMAGE || (h.scene_writes && fi == 1 && colour && c->extent.width >= 640))));
    CHECK(dims[target] != 3 || !(s.usage & attach) || ds || c->flags & VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT);
    if (s.block_views) CHECK(c->flags & VK_IMAGE_CREATE_EXTENDED_USAGE_BIT && c->flags & VK_IMAGE_CREATE_BLOCK_TEXEL_VIEW_COMPATIBLE_BIT);
    else CHECK(!(c->flags & (VK_IMAGE_CREATE_EXTENDED_USAGE_BIT | VK_IMAGE_CREATE_BLOCK_TEXEL_VIEW_COMPATIBLE_BIT)));
    CHECK(s.loop == (h.loop_layout && !s.block_views && s.usage & attach));
    CHECK(s.loop == !!(s.usage & VK_IMAGE_USAGE_ATTACHMENT_FEEDBACK_LOOP_BIT_EXT));
    CHECK((c->usage & s.usage) == s.usage && !((c->usage ^ s.usage) & ~VK_IMAGE_USAGE_STORAGE_BIT));
    if (s.block_views && dims[target] == 3) CHECK(bytes(c));   // never the empty image of the Radeon driver
    CHECK((c->usage != s.usage) == (s.thick == 1 && !(s.usage & VK_IMAGE_USAGE_STORAGE_BIT)));
}

// ---- creation: which memory
static VkMemoryRequirements want;
static VkMemSpan pool_at;
static int pool_there, images, tries, fail_first, fail_all, releases, elsewhere;
void vkGetPhysicalDeviceFormatProperties(VkPhysicalDevice p, VkFormat f, VkFormatProperties *o) { (void)p, (void)f; o->optimalTilingFeatures = ~0u; }
VkResult vkGetPhysicalDeviceImageFormatProperties2(VkPhysicalDevice p, const VkPhysicalDeviceImageFormatInfo2 *i, VkImageFormatProperties2 *o) {
    (void)p, (void)i;
    o->imageFormatProperties = (VkImageFormatProperties){{16384, 16384, 2048}, 15, 2048, 1, 1ull << 40};
    return VK_SUCCESS;
}
void vkGetDeviceImageMemoryRequirements(VkDevice d, const VkDeviceImageMemoryRequirements *q, VkMemoryRequirements2 *r) { (void)d, (void)q; r->memoryRequirements = want; }
void vkGetImageMemoryRequirements(VkDevice d, VkImage i, VkMemoryRequirements *r) { (void)d, (void)i; *r = want; }
VkResult vkCreateImage(VkDevice d, const VkImageCreateInfo *c, const VkAllocationCallbacks *a, VkImage *i) { (void)d, (void)c, (void)a; images++; *i = (VkImage)(uintptr_t)7; return VK_SUCCESS; }
void vkDestroyImage(VkDevice d, VkImage i, const VkAllocationCallbacks *a) { (void)d, (void)a; CHECK(i); images--; }
int vk_mem_resolve(uint64_t a, uint64_t n, VkMemSpan *o) { (void)a, (void)n; *o = pool_at; return pool_there; }
void vmaGetAllocationInfo(VmaAllocator v, VmaAllocation a, VmaAllocationInfo *o) { (void)v, (void)a; o->memoryType = 1; }
VkResult vmaBindImageMemory2(VmaAllocator v, VmaAllocation a, VkDeviceSize o, VkImage i, const void *n) { (void)v, (void)a, (void)i, (void)n; CHECK(o == pool_at.alloc_offset); return VK_SUCCESS; }
int rt_oom_forced(int s) { (void)s; return 0; }
void vk_oom_release(void) { releases++; }
VkResult vk_texture_image(const VkImageCreateInfo *c, VkImage *i, VmaAllocation *a) {
    (void)c;
    if (tries++ < fail_first || fail_all) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    *i = (VkImage)(uintptr_t)8, *a = (VmaAllocation)9, images++;
    return VK_SUCCESS;
}
VkResult vk_texture_image_fallback(const VkImageCreateInfo *c, VkImage *i, VmaAllocation *a, int *h) {
    (void)c;
    elsewhere++, *h = 1;
    if (fail_all > 1) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    *i = (VkImage)(uintptr_t)8, *a = (VmaAllocation)9, images++;
    return VK_SUCCESS;
}

static void memory(void) {
    ctx.mem_props = (VkPhysicalDeviceMemoryProperties){.memoryTypeCount = 2, .memoryTypes = {{0, 0}, {0, 1}}, .memoryHeapCount = 2, .memoryHeaps = {{1 << 20, 0}, {1 << 30, 0}}};
    ctx.props.limits.maxImageDimension2D = 16384;
    for (int i = 0; i < 200000; i++) {
        int fi = (int)rnd(3), gpu = !!rnd(3);
        TexVkFormat f = fmt_of(fi);
        tex_t t = {.d = {.format = fmts[fi].nvn, .target = NVN_TEXTURE_TARGET_2D, .width = 64, .height = 64, .levels = 1},
                   .mem = (uint8_t *)(uintptr_t)(gpu ? RT_GPU_VA_BASE + 65536 : 0x10000)};
        nvn_tex_layout(&t.d, &t.L);
        want = (VkMemoryRequirements){.size = rnd(2) ? t.L.size : t.L.size + 4096, .alignment = 4096, .memoryTypeBits = 1 + rnd(3)};
        if (!rnd(20)) want.size = 1ull << 31;   // more than any heap has
        if (!rnd(20)) want.size = 0;
        pool_there = !!rnd(5), pool_at = (VkMemSpan){.alloc = rnd(6) ? (VmaAllocation)5 : NULL, .alloc_offset = rnd(4) ? 8192 : 512};
        images = tries = releases = elsewhere = 0, fail_first = (int)rnd(3), fail_all = rnd(4) ? 0 : 1 + (int)rnd(2);
        VkxSpec s;
        VkxImage im;
        int ok = vkx_create(&t, &f, &s, &im);
        int fits = gpu && want.size && pool_there && pool_at.alloc && pool_at.alloc_offset == 8192 && want.memoryTypeBits & 2 &&
                   (fi != 2 || want.size <= t.L.size);   // depth past its storage: never in the pool
        CHECK(images == ok && !ok == !im.image && !(im.own && im.pool));
        if (fits) { CHECK(ok && im.pool == pool_at.alloc && !tries); continue; }
        CHECK(!im.pool && ok == (im.own != NULL));
        int hopeless = want.size > (want.memoryTypeBits & 2 ? 1ull << 30 : 1ull << 20);
        if (!fail_first && !fail_all) CHECK(ok && tries == 1 && !releases);
        else if (hopeless) CHECK(!ok && tries == 1 && !releases && !elsewhere);
        else CHECK(releases == 1 && tries == 2 && elsewhere == (fail_all || fail_first > 1) && ok == (fail_all < 2));
    }
}

int main(void) {
    for (int i = 0; i < 1000000; i++) one();
    memory();
    CHECK(vkx_block_format(VK_FORMAT_BC7_SRGB_BLOCK) && vkx_block_format(VK_FORMAT_ASTC_4x4_SFLOAT_BLOCK) && !vkx_block_format(VK_FORMAT_R8_UNORM));
    puts("ok");
    return 0;
}
