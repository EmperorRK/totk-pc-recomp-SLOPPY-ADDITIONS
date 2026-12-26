#include "vk_views.h"
#include <stdlib.h>
#include <string.h>
#include "gfx.h"
#include "host.h"
#include "nvn_api.h"
#include "nvn_hmap.h"
#include "platform/platform.h"
#include "vk_color_grade.h"
#include "vk_rec.h"
#include "vk_rt_mat.h"

enum { IS_ARRAY = 0x100, IS_MS = 0x200, IS_SHADOW = 0x400 };   // GfxShaderRes.type

// ---- what a view shows

VkImageViewType vkv_type(uint16_t type) {
    switch (type & (0xff | IS_ARRAY)) {
    case 1: return VK_IMAGE_VIEW_TYPE_1D;
    case 1 | IS_ARRAY: return VK_IMAGE_VIEW_TYPE_1D_ARRAY;
    case 4:
    case 4 | IS_ARRAY: return VK_IMAGE_VIEW_TYPE_3D;
    case 5: return VK_IMAGE_VIEW_TYPE_CUBE;
    case 5 | IS_ARRAY: return VK_IMAGE_VIEW_TYPE_CUBE_ARRAY;
    }
    return type & IS_ARRAY ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
}

int vkv_gfx_type(const VkTexImage *img, const view_t *v, int hv) {
    static const uint8_t of[] = {[VK_IMAGE_VIEW_TYPE_1D] = GFX_TEX_1D, [VK_IMAGE_VIEW_TYPE_2D] = GFX_TEX_2D,
                                 [VK_IMAGE_VIEW_TYPE_3D] = GFX_TEX_3D, [VK_IMAGE_VIEW_TYPE_CUBE] = GFX_TEX_CUBE,
                                 [VK_IMAGE_VIEW_TYPE_1D_ARRAY] = GFX_TEX_1D_ARRAY, [VK_IMAGE_VIEW_TYPE_2D_ARRAY] = GFX_TEX_2D_ARRAY,
                                 [VK_IMAGE_VIEW_TYPE_CUBE_ARRAY] = GFX_TEX_CUBE_ARRAY};
    if (hv && v->set_target) return vk_pipeline_tex_type(v->target);
    int t = of[img->view_type];
    if (img->samples > 1) t = t == GFX_TEX_2D ? GFX_TEX_2D_MS : t == GFX_TEX_2D_ARRAY ? GFX_TEX_2D_MS_ARRAY : t;
    return t;
}

// Depth, unless the game asked for the stencil plane: the shader then takes its raw bits, as with an integer format.
VkImageAspectFlags vk_exec_view_aspect(const VkTexImage *img, const view_t *v, int hv) {
    VkImageAspectFlags has = img->aspect & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
    int stencil = hv && v->set_dsmode && v->dsmode == NVN_TEXTURE_DEPTH_STENCIL_MODE_STENCIL;
    if (!has) return VK_IMAGE_ASPECT_COLOR_BIT;
    if (has & VK_IMAGE_ASPECT_STENCIL_BIT && (stencil || has == VK_IMAGE_ASPECT_STENCIL_BIT)) return VK_IMAGE_ASPECT_STENCIL_BIT;
    return VK_IMAGE_ASPECT_DEPTH_BIT;
}

// The view's selectors replace the texture's. They name the game's channels; the image may hold those elsewhere
// (chan) or have an alpha the game's format does not (alpha_one).
void vkv_swizzle(const VkTexImage *img, const view_t *v, int hv, uint8_t out[4]) {
    const uint8_t *from = hv && v->set_swizzle ? v->swz : img->swz;
    uint8_t to[6] = {NVN_TEXTURE_SWIZZLE_ZERO, NVN_TEXTURE_SWIZZLE_ONE, NVN_TEXTURE_SWIZZLE_R,
                     NVN_TEXTURE_SWIZZLE_G, NVN_TEXTURE_SWIZZLE_B, NVN_TEXTURE_SWIZZLE_A};
    if (img->chan[0]) memcpy(to + NVN_TEXTURE_SWIZZLE_R, img->chan, 4);
    if (img->alpha_one) to[NVN_TEXTURE_SWIZZLE_A] = NVN_TEXTURE_SWIZZLE_ONE;
    for (int i = 0; i < 4; i++) out[i] = to[from[i] < 6 ? from[i] : NVN_TEXTURE_SWIZZLE_A];
}

// The part of [0, have) that starts at first and is want long (0: all the rest). 0 when it is empty.
static uint32_t part(uint32_t have, uint32_t first, uint32_t want) {
    uint32_t rest = first < have ? have - first : 0;
    return want && want < rest ? want : rest;
}

int vkv_spec(const VkTexImage *img, const view_t *v, int hv, uint16_t type, int storage, VkvSpec *out) {
    VkImageViewType t = vkv_type(type);
    int cube = t == VK_IMAGE_VIEW_TYPE_CUBE || t == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY, ms = img->samples > 1;
    VkImageType need = t == VK_IMAGE_VIEW_TYPE_3D                                         ? VK_IMAGE_TYPE_3D
                       : t == VK_IMAGE_VIEW_TYPE_1D || t == VK_IMAGE_VIEW_TYPE_1D_ARRAY ? VK_IMAGE_TYPE_1D
                                                                                          : VK_IMAGE_TYPE_2D;
    if (img->type != need || ms != !!(type & IS_MS)) return 0;
    if (cube && img->view_type != VK_IMAGE_VIEW_TYPE_CUBE && img->view_type != VK_IMAGE_VIEW_TYPE_CUBE_ARRAY) return 0;
    if (storage && (ms || !(img->usage & VK_IMAGE_USAGE_STORAGE_BIT))) return 0;

    uint32_t level = hv && v->set_levels ? v->base_level : 0, layer = 0, layers = 1;
    uint32_t levels = part(img->levels, level, hv && v->set_levels ? v->nlevels : 0);
    if (need != VK_IMAGE_TYPE_3D) {
        layer = hv && v->set_layers ? v->min_layer : 0;
        layers = part(img->layers, layer, hv && v->set_layers ? v->nlayers : 0);
        if (!layers) return 0;
        if (t == VK_IMAGE_VIEW_TYPE_1D || t == VK_IMAGE_VIEW_TYPE_2D) layers = 1;
        else if (t == VK_IMAGE_VIEW_TYPE_CUBE) layers = img->layers - layer >= 6 ? 6 : 0;   // all faces, whatever the view says
        else if (cube) layers -= layers % 6;
    }
    if (!levels || !layers) return 0;
    if (storage && cube) t = VK_IMAGE_VIEW_TYPE_2D_ARRAY;   // as the translator declares it
    *out = (VkvSpec){.format = img->format, .type = t, .aspect = vk_exec_view_aspect(img, v, hv), .level = level,
                     .levels = storage ? 1 : levels, .layer = layer, .layers = layers,
                     // Attaching a block compressed image is for the views of its blocks alone
                     .usage = img->block_views ? VK_IMAGE_USAGE_SAMPLED_BIT : 0,
                     .swizzle = {NVN_TEXTURE_SWIZZLE_R, NVN_TEXTURE_SWIZZLE_G, NVN_TEXTURE_SWIZZLE_B, NVN_TEXTURE_SWIZZLE_A}};
    if (!storage) vkv_swizzle(img, v, hv, out->swizzle);
    return 1;
}

// ---- the views, by image

typedef struct { VkvSpec spec; VkImageView view; } View;
struct VkvImage { int n, cap; View *view; };
static nvn_hmap images;   // VkImage -> VkvImage; texture lock

static VkResult make_view(VkImage image, const VkvSpec *s, VkImageView *view) {
    static const VkComponentSwizzle of[6] = {VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_ONE, VK_COMPONENT_SWIZZLE_R,
                                             VK_COMPONENT_SWIZZLE_G, VK_COMPONENT_SWIZZLE_B, VK_COMPONENT_SWIZZLE_A};
    const VkImageViewUsageCreateInfo use = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO, .usage = s->usage};
    const VkImageViewCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .pNext = s->usage ? &use : NULL, .image = image,
        .viewType = (VkImageViewType)s->type, .format = (VkFormat)s->format,
        .components = {of[s->swizzle[0]], of[s->swizzle[1]], of[s->swizzle[2]], of[s->swizzle[3]]},
        .subresourceRange = {s->aspect, s->level, s->levels, s->layer, s->layers}};
    return vkCreateImageView(vk_ctx()->device, &ci, NULL, view);
}

static VkImageView view_for(const VkTexImage *img, const VkvSpec *s) {
    if (!images.klen) nvn_hm_init(&images, sizeof(VkImage));
    VkvImage *e = nvn_hm_get(&images, &img->image);
    for (int i = 0; e && i < e->n; i++)
        if (!memcmp(&e->view[i].spec, s, sizeof *s)) return e->view[i].view;
    VkImageView view;
    if (make_view(img->image, s, &view) != VK_SUCCESS) return VK_NULL_HANDLE;
    if (img->gone) {   // its views were let go already: this one is for the submission being recorded alone
        vk_defer_view(view);
        return view;
    }
    if (!e) {
        if (!(e = calloc(1, sizeof *e))) rt_fatal("vk: out of memory");
        nvn_hm_put(&images, &img->image, e);
    }
    if (e->n == e->cap) {
        e->cap = e->cap ? e->cap * 2 : 2;
        if (!(e->view = realloc(e->view, sizeof *e->view * (size_t)e->cap))) rt_fatal("vk: out of memory");
    }
    e->view[e->n++] = (View){*s, view};
    return view;
}

VkImageView vkv_shader(const VkTexImage *img, const view_t *v, int hv, uint16_t type, int storage) {
    VkvSpec s;
    return vkv_spec(img, v, hv, type, storage, &s) ? view_for(img, &s) : VK_NULL_HANDLE;
}

VkImageView vk_exec_target_view(const VkTexImage *img, VkFormat format, VkImageViewType type, uint32_t aspect,
                                uint32_t level, uint32_t base, uint32_t layers, int blocks) {
    const VkvSpec s = {.format = format, .type = type, .aspect = aspect, .level = level, .levels = 1, .layer = base, .layers = layers,
                       .usage = blocks ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : 0,   // the blocks' format cannot be sampled
                       .swizzle = {NVN_TEXTURE_SWIZZLE_R, NVN_TEXTURE_SWIZZLE_G, NVN_TEXTURE_SWIZZLE_B, NVN_TEXTURE_SWIZZLE_A}};
    vk_texture_lock();   // the caller may hold it already
    VkImageView view = view_for(img, &s);
    vk_texture_unlock();
    if (!view) rt_fatal("vk: render target view (format %d) could not be created", (int)format);
    return view;
}

VkvImage *vkv_take(VkImage image) { return images.klen ? nvn_hm_del(&images, &image) : NULL; }

static void release(VkvImage *e, int now) {
    if (!e) return;
    for (int i = 0; i < e->n; i++)
        if (now) vkDestroyImageView(vk_ctx()->device, e->view[i].view, NULL);
        else vk_rt_mat_view_gone(e->view[i].view), vk_defer_view(e->view[i].view);   // no material slot may keep naming it
    free(e->view);
    free(e);
}

void vkv_free(VkvImage *views) { release(views, 1); }

void vk_exec_image_gone(VkImage image) {
    vk_exec_bc_gone(image);
    vk_hdr_image_gone(image);
    vk_color_image_gone_vk(image);
    release(vkv_take(image), 0);
}

// ---- stand-ins

typedef struct { VkImage image; VmaAllocation mem; VkImageView view; } Blank;   // view: atomic, 0 until it can be used
enum { BLANK_2D_MS = VK_IMAGE_VIEW_TYPE_CUBE_ARRAY + 1, BLANK_2D_MS_ARRAY, BLANK_KINDS, DEPTH = 40, FORMATS };

VkvNothing vkv_nothing;
static Blank blank[BLANK_KINDS][FORMATS];
static VmaAllocation zeros_mem;
static int opened;
static PlatMutex lock = PLAT_MUTEX_INIT;   // making one

// GfxShaderRes.format, the translator's format codes. A storage view must have the format the shader declares.
static const VkFormat formats[FORMATS] = {
#define F(bits, kind) VK_FORMAT_##bits##_##kind
    F(R8G8B8A8, UNORM),
    F(R8, UNORM), F(R8, SNORM), F(R8, UINT), F(R8, SINT),
    F(R16, SFLOAT), F(R16, UNORM), F(R16, SNORM), F(R16, UINT), F(R16, SINT),
    F(R32, SFLOAT), F(R32, UINT), F(R32, SINT),
    F(R8G8, UNORM), F(R8G8, SNORM), F(R8G8, UINT), F(R8G8, SINT),
    F(R16G16, SFLOAT), F(R16G16, UNORM), F(R16G16, SNORM), F(R16G16, UINT), F(R16G16, SINT),
    F(R32G32, SFLOAT), F(R32G32, UINT), F(R32G32, SINT),
    F(R8G8B8A8, UNORM), F(R8G8B8A8, SNORM), F(R8G8B8A8, UINT), F(R8G8B8A8, SINT),
    F(R16G16B16A16, SFLOAT), F(R16G16B16A16, UNORM), F(R16G16B16A16, SNORM), F(R16G16B16A16, UINT), F(R16G16B16A16, SINT),
    F(R32G32B32A32, SFLOAT), F(R32G32B32A32, UINT), F(R32G32B32A32, SINT),
    F(A2B10G10R10, UNORM_PACK32), F(A2B10G10R10, UINT_PACK32), F(B10G11R11, UFLOAT_PACK32),
#undef F
    [DEPTH] = VK_FORMAT_D32_SFLOAT,   // none of the translator's: for lookups that compare, which a colour format cannot do
};

static VkImageView make_blank(Blank *b, int kind, VkFormat format) {
    int ms = kind >= BLANK_2D_MS;
    VkImageAspectFlags aspect = format == formats[DEPTH] ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    VkImageViewType t = kind == BLANK_2D_MS ? VK_IMAGE_VIEW_TYPE_2D : ms ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : (VkImageViewType)kind;
    int cube = t == VK_IMAGE_VIEW_TYPE_CUBE || t == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY;
    const VkImageCreateInfo ii = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .flags = cube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0,
        .imageType = t == VK_IMAGE_VIEW_TYPE_3D                                         ? VK_IMAGE_TYPE_3D
                     : t == VK_IMAGE_VIEW_TYPE_1D || t == VK_IMAGE_VIEW_TYPE_1D_ARRAY ? VK_IMAGE_TYPE_1D
                                                                                        : VK_IMAGE_TYPE_2D,
        .format = format, .extent = {1, 1, 1}, .mipLevels = 1, .arrayLayers = cube ? 6 : 1,
        .samples = ms ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT,
        .usage = VK_IMAGE_USAGE_SAMPLED_BIT | (ms || format == formats[DEPTH] ? 0 : VK_IMAGE_USAGE_STORAGE_BIT)};
    const VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    const VkvSpec s = {.format = format, .type = t, .aspect = aspect, .levels = 1, .layers = ii.arrayLayers,
                       .swizzle = {NVN_TEXTURE_SWIZZLE_R, NVN_TEXTURE_SWIZZLE_G, NVN_TEXTURE_SWIZZLE_B, NVN_TEXTURE_SWIZZLE_A}};
    VkImageView view;
    if (vmaCreateImage(vk_ctx()->vma, &ii, &ai, &b->image, &b->mem, NULL) != VK_SUCCESS || make_view(b->image, &s, &view) != VK_SUCCESS)
        rt_fatal("vk: stand-in image (kind %d, format %d) failed", kind, (int)format);
    // The upload batch reaches the queue before the submission being recorded
    const VkImageMemoryBarrier2 bar = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
        .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = b->image,
        .subresourceRange = {aspect, 0, 1, 0, ii.arrayLayers}};
    const VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &bar};
    vkCmdPipelineBarrier2(vk_upload_begin(), &di);
    vk_upload_end();
    return view;
}

VkImageView vkv_no_image(uint16_t type, int storage, uint8_t format) {
    int kind = vkv_type(type);
    if (type & IS_MS) kind = type & IS_ARRAY ? BLANK_2D_MS_ARRAY : BLANK_2D_MS, format = 0;
    else if (storage && (kind == VK_IMAGE_VIEW_TYPE_CUBE || kind == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY)) kind = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    if (!storage || format >= DEPTH || formats[format] == formats[0]) format = 0;
    if (type & IS_SHADOW && !storage && kind != VK_IMAGE_VIEW_TYPE_3D) format = DEPTH;
    Blank *b = &blank[kind][format];
    VkImageView view = __atomic_load_n(&b->view, __ATOMIC_ACQUIRE);
    if (view) return view;
    plat_mutex_lock(&lock);
    if (!(view = b->view)) __atomic_store_n(&b->view, view = make_blank(b, kind, formats[format]), __ATOMIC_RELEASE);
    plat_mutex_unlock(&lock);
    return view;
}

static void open_nothing(void) {
    VkCtx *c = vk_ctx();
    const VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = VKV_ZEROS,
                                   .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                            VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                                            VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT};
    const VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                        .flags = VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT,
                                        .requiredFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT};
    VmaAllocationInfo info;
    if (vmaCreateBuffer(c->vma, &bi, &ai, &vkv_nothing.buf, &zeros_mem, &info) != VK_SUCCESS) rt_fatal("vk: zero buffer failed");
    memset(info.pMappedData, 0, VKV_ZEROS);
    const VkBufferViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO, .buffer = vkv_nothing.buf,
                                       .format = VK_FORMAT_R32G32B32A32_SFLOAT, .range = VKV_ZEROS};
    if (vkCreateBufferView(c->device, &vi, NULL, &vkv_nothing.view) != VK_SUCCESS) rt_fatal("vk: zero buffer view failed");
    samp_par s;
    memset(&s, 0, sizeof s);   // the padding too: samplers are found by their bytes
    s.lod_max = 1000;
    vkv_nothing.sampler = vk_sampler_for(&s);
    s.cmp_mode = 1, s.cmp_func = NVN_DEPTH_FUNC_ALWAYS;
    vkv_nothing.compare = vk_sampler_for(&s);
}

void vkv_open(void) {
    if (__atomic_load_n(&opened, __ATOMIC_ACQUIRE)) return;
    plat_mutex_lock(&lock);
    if (!opened) open_nothing(), __atomic_store_n(&opened, 1, __ATOMIC_RELEASE);
    plat_mutex_unlock(&lock);
}

void vkv_shutdown(void) {
    VkCtx *c = vk_ctx();
    for (int i = 0; i < BLANK_KINDS * FORMATS; i++) {
        Blank *b = &blank[i / FORMATS][i % FORMATS];
        if (b->view) vkDestroyImageView(c->device, b->view, NULL), vmaDestroyImage(c->vma, b->image, b->mem);
    }
    memset(blank, 0, sizeof blank);
    if (!opened) return;
    vkDestroyBufferView(c->device, vkv_nothing.view, NULL);
    vmaDestroyBuffer(c->vma, vkv_nothing.buf, zeros_mem);
    memset(&vkv_nothing, 0, sizeof vkv_nothing);
    opened = 0;
}
