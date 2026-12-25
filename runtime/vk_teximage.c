#include "vk_teximage.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "cfg.h"
#include "host.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "vk_scene.h"

void vkx_log(volatile int32_t *n, const char *fmt, ...) {
    if (plat_inc32(n) > 16) return;
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    rt_log("vk: %s", line);
}

// ---- what kind of image

typedef struct { VkImageType type; VkImageViewType view; int layered; } Shape;
static Shape shape_of(int target) {
    static const Shape of[] = {
        [NVN_TEXTURE_TARGET_1D] = {VK_IMAGE_TYPE_1D, VK_IMAGE_VIEW_TYPE_1D, 0},
        [NVN_TEXTURE_TARGET_1D_ARRAY] = {VK_IMAGE_TYPE_1D, VK_IMAGE_VIEW_TYPE_1D_ARRAY, 1},
        [NVN_TEXTURE_TARGET_2D] = {VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, 0},
        [NVN_TEXTURE_TARGET_RECTANGLE] = {VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, 0},
        [NVN_TEXTURE_TARGET_2D_MULTISAMPLE] = {VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, 0},
        [NVN_TEXTURE_TARGET_2D_ARRAY] = {VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D_ARRAY, 1},
        [NVN_TEXTURE_TARGET_2D_MULTISAMPLE_ARRAY] = {VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D_ARRAY, 1},
        [NVN_TEXTURE_TARGET_CUBEMAP] = {VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_CUBE, 1},
        [NVN_TEXTURE_TARGET_CUBEMAP_ARRAY] = {VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_CUBE_ARRAY, 1},
        [NVN_TEXTURE_TARGET_3D] = {VK_IMAGE_TYPE_3D, VK_IMAGE_VIEW_TYPE_3D, 0}};
    return target >= 0 && target < (int)(sizeof of / sizeof *of) ? of[target] : of[NVN_TEXTURE_TARGET_2D];
}

static uint32_t at_least_1(uint32_t v) { return v ? v : 1; }
static int depth_format(int format) { return format >= 0x31 && format <= 0x36; }   // stencil alone included

int vkx_mirrored(const tex_t *t) {
    // What the GPU keeps in a compressed or otherwise private form on the Switch, the CPU cannot provide
    enum { PRIVATE = NVN_TEXTURE_FLAGS_DISPLAY | NVN_TEXTURE_FLAGS_COMPRESSIBLE | NVN_TEXTURE_FLAGS_ADAPTIVE_ZCULL |
                     NVN_TEXTURE_FLAGS_DEPTH16_PREFER_FAST_CLEAR | NVN_TEXTURE_FLAGS_ZCULL_SUPPORT_STENCIL,
           CPU = NVN_MEMORY_POOL_FLAGS_CPU_UNCACHED | NVN_MEMORY_POOL_FLAGS_CPU_CACHED };
    if (!t->mem || nvn_gpu_only((uintptr_t)t->mem)) return 0;
    if (t->has_layout) return 1;   // a packaged texture, from a file
    return t->pool_flags & CPU && !(t->d.flags & PRIVATE) && t->d.samples <= 1 && t->d.target != NVN_TEXTURE_TARGET_BUFFER &&
           !depth_format(t->d.format);
}

int vkx_shadow_scale(void) {
    static int scale;
    if (!scale) {
        int s = cfg_int("TOTK_SHADOW_SCALE");
        s = s < 1 ? 1 : s > 4 ? 4 : s;
        rt_log("vk: shadow map scale %d", s);
        scale = s;
    }
    return scale;
}

// The game's shadow maps: square DEPTH16 arrays, 960 and 4 layers for the sun (smaller under load: 872 to 480), 1440 and
// 720 and 2 layers for what stands still. They keep these sizes at any output resolution, so TOTK_SHADOW_SCALE enlarges the
// images behind the game's back: passes and copies multiply its rectangles (vk_passes.c, vk_exec_xfer.c), and shaders read
// with coordinates from 0 to 1. Not where the texels must fit the storage.
static int shadow_scale(const tex_t *t, const TexVkFormat *f, const VkxHost *h) {
    const nvn_texdesc *d = &t->d;
    int map = d->format == NVN_FORMAT_DEPTH16 && f->depth && d->target == NVN_TEXTURE_TARGET_2D_ARRAY && d->samples <= 1 &&
              d->width == d->height && d->width >= 256 && d->depth >= 2 && d->depth <= 4;
    return map && !vkx_mirrored(t) && (uint64_t)d->width * (uint32_t)h->shadow_scale <= h->max_side ? h->shadow_scale : 1;
}

static uint32_t full_chain(VkExtent3D e) {
    uint32_t side = e.width > e.height ? e.width : e.height;
    if (e.depth > side) side = e.depth;
    return 32 - (uint32_t)__builtin_clz(side);
}

// Drawing into a block compressed texture: the game's encoder writes whole blocks through a view with one integer texel
// per block. Vulkan has the same, for an image made with these flags; EXTENDED_USAGE because the attachment usage is
// good for those views alone.
//
// Mesa's Radeon driver on GFX9 (Vega, Renoir) accepts a mipmapped 3D image of this kind at least as deep as it is wide in
// blocks, and hands out one of 0 bytes: the attachment usage asks for a thin layout, for which there is none. Storage
// usage gets it a thick one. The replay never uses the image so.
static void block_views(const VkxHost *h, VkxSpec *s) {
    VkImageCreateInfo ci = s->ci;
    int volume = ci.imageType == VK_IMAGE_TYPE_3D;
    ci.usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    ci.flags |= VK_IMAGE_CREATE_BLOCK_TEXEL_VIEW_COMPATIBLE_BIT | VK_IMAGE_CREATE_EXTENDED_USAGE_BIT;
    if (volume) ci.flags |= VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT;
    if (!h->can(&ci)) return;
    VkImageUsageFlags usage = ci.usage;
    if (volume && !h->bytes(&ci)) {
        ci.usage |= VK_IMAGE_USAGE_STORAGE_BIT;
        s->thick = h->can(&ci) && h->bytes(&ci) ? 1 : 2;
        if (s->thick == 2) return;
    }
    s->ci = ci;
    s->usage = usage;
    s->block_views = 1;
}

int vkx_spec(const tex_t *t, const TexVkFormat *f, const VkxHost *h, VkxSpec *out) {
    const nvn_texdesc *d = &t->d;
    if (d->target == NVN_TEXTURE_TARGET_BUFFER) return 0;
    Shape shape = shape_of(d->target);
    int ds = f->depth || f->stencil, cube = shape.view == VK_IMAGE_VIEW_TYPE_CUBE || shape.view == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY;
    uint32_t scale = (uint32_t)shadow_scale(t, f, h), layers = 1;
    if (shape.layered) {
        nvn_texlayout l;
        nvn_tex_layout(d, &l);
        layers = l.layers;
    }
    memset(out, 0, sizeof *out);
    out->scale = (uint8_t)scale;
    out->aspect = ds ? (f->depth ? VK_IMAGE_ASPECT_DEPTH_BIT : 0) | (f->stencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0) : VK_IMAGE_ASPECT_COLOR_BIT;
    VkImageCreateInfo *ci = &out->ci;
    *ci = (VkImageCreateInfo){.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = shape.type, .format = f->vk,
                              .extent = {at_least_1(d->width) * scale, 1, 1}, .arrayLayers = layers,
                              .samples = d->samples > 1 ? (VkSampleCountFlagBits)d->samples : VK_SAMPLE_COUNT_1_BIT,
                              .tiling = VK_IMAGE_TILING_OPTIMAL, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    int single = ci->samples == VK_SAMPLE_COUNT_1_BIT;
    if (shape.type != VK_IMAGE_TYPE_1D) ci->extent.height = at_least_1(d->height) * scale;
    if (shape.type == VK_IMAGE_TYPE_3D) ci->extent.depth = at_least_1(d->depth);
    uint32_t most = single ? full_chain(ci->extent) : 1;
    ci->mipLevels = at_least_1(d->levels) < most ? at_least_1(d->levels) : most;

    // ---- uses
    VkImageUsageFlags use = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (ds && h->features & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) use |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    if (!ds && h->features & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT) use |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    int color = (use & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) != 0;
    // The scene's colour, which effects of ours change in place
    int scene = h->scene_writes && color && f->vk == VK_FORMAT_B10G11R11_UFLOAT_PACK32 && ci->extent.width >= 640;
    if (single && h->features & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT && (d->flags & NVN_TEXTURE_FLAGS_IMAGE || scene))
        use |= VK_IMAGE_USAGE_STORAGE_BIT;
    ci->usage = out->usage = use;

    // ---- views. The game reads and draws a texture through views of other formats. A 3D texture it draws slice by
    // slice, which takes a 2D view of the slice.
    if (!ds) ci->flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
    if (color && shape.type == VK_IMAGE_TYPE_3D) ci->flags |= VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT;
    // For cubes alone, though any square array of six layers would do: the flag changes how AMD's Windows driver lays an
    // image out, and terrain arrays made with it came out in rainbow blocks that moved with the level (Savage Wind Recomp
    // issue 59, Breath of the Wild on an RX 580 and a 7800 XT).
    if (cube && layers >= 6 && single && ci->extent.width == ci->extent.height) ci->flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    else if (cube) shape.view = layers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
    out->view = shape.view;

    int bw = 0, bh = 0;
    int wanted = shape.type == VK_IMAGE_TYPE_3D ? h->blocks_3d : shape.type == VK_IMAGE_TYPE_2D ? h->blocks_2d : 1;
    if (wanted && !ds && single && f->vk == f->ideal && nvn_fmt_bpb(d->format, &bw, &bh) && bw == 4 && bh == 4) block_views(h, out);

    // Any draw may read a target of its own pass (vk.h VkCtx.feedback). The usage has to be there from the start: making
    // the image again when the first loop shows up lost the grass maps once.
    out->loop = h->loop_layout && !out->block_views &&
                use & (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
    if (out->loop) ci->usage = out->usage |= VK_IMAGE_USAGE_ATTACHMENT_FEEDBACK_LOOP_BIT_EXT;
    return 1;
}

int vkx_block_format(VkFormat f) {
    return (f >= VK_FORMAT_BC1_RGB_UNORM_BLOCK && f <= VK_FORMAT_ASTC_12x12_SRGB_BLOCK) ||
           (f >= VK_FORMAT_ASTC_4x4_SFLOAT_BLOCK && f <= VK_FORMAT_ASTC_12x12_SFLOAT_BLOCK);
}

// ---- the device's answers

static VkMemoryRequirements needs(const VkImageCreateInfo *ci) {
    VkDeviceImageMemoryRequirements q = {.sType = VK_STRUCTURE_TYPE_DEVICE_IMAGE_MEMORY_REQUIREMENTS, .pCreateInfo = ci};
    VkMemoryRequirements2 r = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
    vkGetDeviceImageMemoryRequirements(vk_ctx()->device, &q, &r);
    return r.memoryRequirements;
}
static VkDeviceSize device_bytes(const VkImageCreateInfo *ci) { return needs(ci).size; }

static int device_can(const VkImageCreateInfo *ci) {
    VkPhysicalDeviceImageFormatInfo2 q = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2, .format = ci->format,
                                          .type = ci->imageType, .tiling = ci->tiling, .usage = ci->usage, .flags = ci->flags};
    VkImageFormatProperties2 r = {.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2};
    if (vkGetPhysicalDeviceImageFormatProperties2(vk_ctx()->phys, &q, &r) != VK_SUCCESS) return 0;
    const VkImageFormatProperties *most = &r.imageFormatProperties;
    return ci->extent.width <= most->maxExtent.width && ci->extent.height <= most->maxExtent.height &&
           ci->extent.depth <= most->maxExtent.depth && ci->mipLevels <= most->maxMipLevels && ci->arrayLayers <= most->maxArrayLayers;
}

// BLOCK_VIEWS_3D and BLOCK_VIEWS_2D, against faults of AMD's Windows driver for RDNA 1 and 2:
// - 3D (off everywhere): the 32x32x32 BC4 volume the game makes at the logo got a GPU write just past its memory, which
//   lost the device when nothing else followed there (issue 5);
// - 2D (off for that driver): drawing through a view of blocks scrambled them into horizontal stripes, seen when a
//   Lightroot uncovers the map (issues 340 and 661). Such draws go to a stand-in that is copied over (vk_target.c target_of).
static void block_knobs(VkxHost *h) {
    static int v2 = -1, v3;
    if (v2 < 0) {
        v3 = rt_knob("BLOCK_VIEWS_3D", "0");
        v2 = rt_knob("BLOCK_VIEWS_2D", vk_caps.amd_sc ? "0" : "1");
        rt_log("vk: block compressed textures are drawn into directly: 2D %s, 3D %s", v2 ? "yes" : "no", v3 ? "yes" : "no");
    }
    h->blocks_2d = v2, h->blocks_3d = v3;
}

// ---- memory

// A texture of a pool the CPU cannot see lies in that pool's memory, so that textures sharing storage share texels.
//
// Not one with depth or stencil that wants more than its storage: AMD's RDNA2 driver keeps compression data behind the
// texels, and above 1080p that tail lay over the next texture of the game's heap, which every depth write scrambled (a
// band of garbage at the top, a pink glow, a blue checkered scene in the menu). Some colour images on an RX 9070 are
// larger than their storage too, and nothing there showed a write past it.
static int in_pool(const tex_t *t, const VkxSpec *s, VkxImage *out) {
    VkCtx *c = vk_ctx();
    if (vkCreateImage(c->device, &s->ci, NULL, &out->image) != VK_SUCCESS) {
        out->image = VK_NULL_HANDLE;
        return 0;
    }
    VkMemoryRequirements want;
    vkGetImageMemoryRequirements(c->device, out->image, &want);
    VkMemSpan at;
    int fits = want.size && (s->aspect == VK_IMAGE_ASPECT_COLOR_BIT || want.size <= t->L.size) &&
               vk_mem_resolve((uintptr_t)t->mem, want.size, &at) && at.alloc && at.alloc_offset % want.alignment == 0;
    if (fits) {
        VmaAllocationInfo info;
        vmaGetAllocationInfo(c->vma, at.alloc, &info);
        fits = want.memoryTypeBits >> info.memoryType & 1 &&
               vmaBindImageMemory2(c->vma, at.alloc, at.alloc_offset, out->image, NULL) == VK_SUCCESS;
    }
    if (fits) out->pool = at.alloc;
    else {
        vkDestroyImage(c->device, out->image, NULL);
        out->image = VK_NULL_HANDLE;
    }
    return fits;
}

static int no_memory(VkResult r) { return r == VK_ERROR_OUT_OF_HOST_MEMORY || r == VK_ERROR_OUT_OF_DEVICE_MEMORY; }

static int larger_than_every_heap(const VkImageCreateInfo *ci) {
    const VkPhysicalDeviceMemoryProperties *m = &vk_ctx()->mem_props;
    VkMemoryRequirements want = needs(ci);
    VkDeviceSize room = 0;
    for (uint32_t i = 0; i < m->memoryTypeCount; i++) {
        VkDeviceSize heap = m->memoryHeaps[m->memoryTypes[i].heapIndex].size;
        if (want.memoryTypeBits >> i & 1 && heap > room) room = heap;
    }
    return room && want.size > room;
}

static VkResult from_texture_pool(const VkImageCreateInfo *ci, VkxImage *out) {
    return rt_oom_forced(RT_OOM_IMAGE) ? VK_ERROR_OUT_OF_DEVICE_MEMORY : vk_texture_image(ci, &out->image, &out->own);
}

// Memory of its own. When there is none left: what can be freed at once is, then once more, then outside the texture pool or
// in system memory. Nothing here waits for the GPU, as the texture lock is held; a texture that failed is asked for
// again at its next use, by when more has been freed.
static VkResult in_own_memory(const tex_t *t, const VkImageCreateInfo *ci, VkxImage *out) {
    static volatile int32_t n_again, n_elsewhere;
    VkResult first = from_texture_pool(ci, out);
    if (!no_memory(first) || larger_than_every_heap(ci)) return first;
    vk_oom_release();
    VkResult r = from_texture_pool(ci, out);
    vkx_log(&n_again, "no memory for an image (%d), once more after a release: %s (%ux%ux%u fmt %#x)", (int)first,
            r == VK_SUCCESS ? "made" : "failed again", ci->extent.width, ci->extent.height, ci->extent.depth, t->d.format);
    if (!no_memory(r)) return r;
    int in_ram = 0;
    r = vk_texture_image_fallback(ci, &out->image, &out->own, &in_ram);
    vkx_log(&n_elsewhere, "an image %s: %s (%d) (%ux%ux%u fmt %#x)", in_ram ? "in system memory" : "outside the texture pool",
            r == VK_SUCCESS ? "made" : "failed too", (int)r, ci->extent.width, ci->extent.height, ci->extent.depth, t->d.format);
    return r;
}

int vkx_create(const tex_t *t, const TexVkFormat *f, VkxSpec *s, VkxImage *out) {
    static volatile int32_t n_thick, n_apart, n_failed;
    VkCtx *c = vk_ctx();
    VkFormatProperties p;
    vkGetPhysicalDeviceFormatProperties(c->phys, f->vk, &p);
    VkxHost h = {.features = p.optimalTilingFeatures, .max_side = c->props.limits.maxImageDimension2D,
                 .shadow_scale = vkx_shadow_scale(), .scene_writes = vk_contact_strength() || vk_scene_needs_storage(),
                 .loop_layout = c->feedback == VK_FEEDBACK_LAYOUT, .can = device_can, .bytes = device_bytes};
    block_knobs(&h);
    *out = (VkxImage){0};
    if (!vkx_spec(t, f, &h, s)) return 0;
    const VkImageCreateInfo *ci = &s->ci;
    if (s->thick)
        vkx_log(&n_thick, "texture fmt %#x %ux%ux%u: no layout on this device for a 3D image with block views; %s", t->d.format,
                ci->extent.width, ci->extent.height, ci->extent.depth, s->thick == 1 ? "made with storage usage" : "made without them");
    if (s->scale == 1 && nvn_gpu_only((uintptr_t)t->mem)) {
        if (in_pool(t, s, out)) return 1;
        vkx_log(&n_apart, "texture %#llx (%ux%u fmt %#x) cannot lie in its pool's memory; it gets its own",
                (unsigned long long)(uintptr_t)t->mem, ci->extent.width, ci->extent.height, t->d.format);
    }
    VkResult r = in_own_memory(t, ci, out);
    if (r != VK_SUCCESS)
        vkx_log(&n_failed, "image creation failed (%d): nvn fmt %#x %ux%ux%u target %d levels %u layers %u", (int)r, t->d.format,
                ci->extent.width, ci->extent.height, ci->extent.depth, t->d.target, ci->mipLevels, ci->arrayLayers);
    return r == VK_SUCCESS;
}
