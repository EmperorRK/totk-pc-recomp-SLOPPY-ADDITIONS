#include "vk_sampler.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "cfg.h"
#include "host.h"
#include "nvn_api.h"
#include "nvn_hmap.h"
#include "vk_rec.h"
#include "vk_teximage.h"

_Static_assert(sizeof(VksSpec) == 44, "compared as bytes");

// ---- what a sampler of the game becomes

static int repeats(uint8_t wrap) { return wrap == NVN_WRAP_MODE_REPEAT || wrap == NVN_WRAP_MODE_MIRRORED_REPEAT; }
static int mipmapped(uint8_t minf) { return minf > NVN_MIN_FILTER_LINEAR; }
// The filter inside a level
static int smooth(uint8_t minf) {
    return minf == NVN_MIN_FILTER_LINEAR || minf == NVN_MIN_FILTER_LINEAR_MIPMAP_NEAREST || minf == NVN_MIN_FILTER_LINEAR_MIPMAP_LINEAR;
}

static VkSamplerAddressMode address_mode(uint8_t wrap, int mirror_edge) {
    switch (wrap) {
    case NVN_WRAP_MODE_CLAMP:
    case NVN_WRAP_MODE_CLAMP_TO_EDGE: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    case NVN_WRAP_MODE_CLAMP_TO_BORDER:
    case NVN_WRAP_MODE_MIRROR_CLAMP_TO_BORDER: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    case NVN_WRAP_MODE_MIRROR_CLAMP:
    case NVN_WRAP_MODE_MIRROR_CLAMP_TO_EDGE:
        if (mirror_edge) return VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE;
        return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;   // right up to one texture width past the edge
    case NVN_WRAP_MODE_MIRRORED_REPEAT: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    }
    return VK_SAMPLER_ADDRESS_MODE_REPEAT;
}

static void border(const float c[4], int any, VksSpec *out) {
    static const struct { float c[4]; VkBorderColor is; } fixed[] = {
        {{0, 0, 0, 0}, VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK},
        {{0, 0, 0, 1}, VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK},
        {{1, 1, 1, 1}, VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE}};
    for (int i = 0; i < 3; i++)
        if (c[0] == fixed[i].c[0] && c[1] == fixed[i].c[1] && c[2] == fixed[i].c[2] && c[3] == fixed[i].c[3]) {
            out->border = fixed[i].is;
            return;
        }
    if (!any) return;   // transparent black
    out->border = VK_BORDER_COLOR_FLOAT_CUSTOM_EXT;
    memcpy(out->color, c, sizeof out->color);
}

// Two settings change surface textures only, and tell them by the sampler: filtered, mipmapped, tiling, no comparison.
//
// Anisotropy: tiling on both axes. A sampler that clamps reads a screen-sized buffer, whose coordinates stretch steeply at
// an object's edge; anisotropic taps reach across it and leave a speckled fringe (the inventory's character preview).
//
// The upscaler's bias: tiling on one axis is enough, with either mipmapped linear filter. Terrain and cliffs sample with
// LINEAR_MIPMAP_NEAREST: with trilinear samplers alone they stayed blurred under DLSS (issue 264).
void vks_spec(const samp_par *p, int nearest, const VksHost *h, VksSpec *out) {
    memset(out, 0, sizeof *out);
    int mips = mipmapped(p->minf), mag = p->magf == NVN_MAG_FILTER_LINEAR && !nearest, min = smooth(p->minf) && !nearest;
    int surface = min && mips && !p->cmp_mode;
    float aniso = nearest ? 1 : p->aniso, bias = p->lod_bias + h->bias;
    if (surface && mag && repeats(p->ws) && repeats(p->wt)) aniso = fmaxf(aniso, h->aniso);
    if (surface && (repeats(p->ws) || repeats(p->wt))) bias += h->upscale_bias;

    if (p->cmp_mode) {
        // NVN counts the functions from 1, in Vulkan's order
        out->compare = p->cmp_func >= 1 && p->cmp_func <= 8 ? p->cmp_func : 1 + VK_COMPARE_OP_ALWAYS;
        // The game's shaders soften a shadow's edge with a few taps, spaced for its own maps. In larger maps these taps
        // cover less and the edge turns hard and stepped, unless each tap filters four texels.
        if (h->soft_compare) mag = min = 1;
    } else if (p->reduction && h->reduce) {   // Vulkan allows no reduction with a comparison
        out->reduce = p->reduction == NVN_SAMPLER_REDUCTION_MIN ? VK_SAMPLER_REDUCTION_MODE_MIN : VK_SAMPLER_REDUCTION_MODE_MAX;
    }
    out->mag = mag ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    out->min = min ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    out->mip = p->minf >= NVN_MIN_FILTER_NEAREST_MIPMAP_LINEAR && p->minf <= NVN_MIN_FILTER_LINEAR_MIPMAP_LINEAR && !nearest
                   ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;

    out->lod_min = p->lod_min;
    out->lod_max = p->lod_max > 1000 ? VK_LOD_CLAMP_NONE : p->lod_max;
    if (!mips) out->lod_max = p->lod_min + 0.25f;   // Vulkan's way to say "no mipmaps": never as far as the next level
    out->lod_max = fmaxf(out->lod_max, out->lod_min);
    out->lod_bias = fmaxf(-h->max_bias, fminf(h->max_bias, bias));
    out->aniso = aniso > 1 ? fminf(aniso, h->max_aniso) : 0;

    const uint8_t wrap[3] = {p->ws, p->wt, p->wr};
    int edge = 0;
    for (int i = 0; i < 3; i++) {
        out->wrap[i] = (uint8_t)address_mode(wrap[i], h->mirror_edge);
        edge |= out->wrap[i] == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    }
    if (edge) border(p->border, h->any_border, out);
}

// ---- samplers and slots; everything below under the texture lock

enum { SLOTS = 1 << 12 };
typedef struct {
    samp_par p;
    uint8_t used;
    VkSampler made[2];   // as the game set it, and nearest; looked up when a draw first asks
} Slot;
static Slot slots[SLOTS];
static uint32_t slots_gen = 1;
static nvn_hmap samplers = {.klen = sizeof(VksSpec)};   // -> VkSampler, until shutdown
static VksHost host;
static int host_known;
static unsigned cfg_seen;

static void host_init(const VkCtx *c) {
    if (host_known) return;
    host_known = 1;
    VkPhysicalDeviceCustomBorderColorFeaturesEXT custom = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT};
    VkPhysicalDeviceVulkan12Features v12 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    if (c->has_custom_border_color) v12.pNext = &custom;
    VkPhysicalDeviceFeatures2 all = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &v12};
    vkGetPhysicalDeviceFeatures2(c->phys, &all);
    host.mirror_edge = v12.samplerMirrorClampToEdge != 0;
    host.reduce = v12.samplerFilterMinmax != 0;
    host.any_border = custom.customBorderColors && custom.customBorderColorWithoutFormat;
    host.max_bias = c->props.limits.maxSamplerLodBias;
    host.max_aniso = c->props.limits.maxSamplerAnisotropy;
    host.soft_compare = vkx_shadow_scale() > 1;
    const char *aniso = cfg_value("TOTK_ANISO");
    host.aniso = strcmp(aniso, "game") ? (float)atoi(aniso) : 0;
    rt_log("vk: anisotropic filtering: %s", host.aniso > 1 ? aniso : "the game's");
}

static VkSampler make(const VkCtx *c, const VksSpec *s) {
    VkSamplerCustomBorderColorCreateInfoEXT color = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CUSTOM_BORDER_COLOR_CREATE_INFO_EXT};
    VkSamplerReductionModeCreateInfo reduce = {.sType = VK_STRUCTURE_TYPE_SAMPLER_REDUCTION_MODE_CREATE_INFO,
                                               .reductionMode = (VkSamplerReductionMode)s->reduce};
    VkSamplerCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = (VkFilter)s->mag, .minFilter = (VkFilter)s->min,
        .mipmapMode = (VkSamplerMipmapMode)s->mip, .addressModeU = (VkSamplerAddressMode)s->wrap[0],
        .addressModeV = (VkSamplerAddressMode)s->wrap[1], .addressModeW = (VkSamplerAddressMode)s->wrap[2],
        .mipLodBias = s->lod_bias, .minLod = s->lod_min, .maxLod = s->lod_max, .anisotropyEnable = s->aniso > 0,
        .maxAnisotropy = s->aniso, .compareEnable = s->compare != 0,
        .compareOp = s->compare ? (VkCompareOp)(s->compare - 1) : VK_COMPARE_OP_NEVER, .borderColor = (VkBorderColor)s->border};
    if (s->reduce) ci.pNext = &reduce;
    if (ci.borderColor == VK_BORDER_COLOR_FLOAT_CUSTOM_EXT) {
        memcpy(color.customBorderColor.float32, s->color, sizeof s->color);
        color.pNext = ci.pNext;
        ci.pNext = &color;
    }
    VkSampler v;
    VkResult r = vkCreateSampler(c->device, &ci, NULL, &v);
    if (r != VK_SUCCESS) rt_fatal("vk: vkCreateSampler failed (%d)", (int)r);
    return v;
}

static VkSampler sampler_of(const samp_par *p, int nearest) {
    const VkCtx *c = vk_ctx();
    if (!c) return VK_NULL_HANDLE;
    host_init(c);
    VksSpec s;
    vks_spec(p, nearest, &host, &s);
    VkSampler v = (VkSampler)nvn_hm_get(&samplers, &s);
    if (!v) nvn_hm_put(&samplers, &s, (void *)(v = make(c, &s)));
    return v;
}

static Slot *slot(int id) { return id >= 0 && id < SLOTS && slots[id].used ? &slots[id] : NULL; }

static VkSampler slot_sampler(int id, int nearest) {
    Slot *s = slot(id);
    if (!s) return VK_NULL_HANDLE;
    if (!s->made[nearest]) s->made[nearest] = sampler_of(&s->p, nearest);
    return s->made[nearest];
}
VkSampler vk_sampler_by_id_locked(int id) { return slot_sampler(id, 0); }
VkSampler vk_sampler_point_by_id_locked(int id) { return slot_sampler(id, 1); }

static void slots_changed(void) {
    __atomic_add_fetch(&slots_gen, 1, __ATOMIC_RELEASE);
    vk_bind_epoch_bump();   // after the number it stands for
}
uint32_t vk_sampler_gen(void) { return __atomic_load_n(&slots_gen, __ATOMIC_ACQUIRE); }

// A bias moved: every slot asks again.
static void set_bias(float *bias, float to) {
    if (*bias == to) return;
    *bias = to;
    for (int i = 0; i < SLOTS; i++) slots[i].made[0] = slots[i].made[1] = VK_NULL_HANDLE;
    slots_changed();
}

void vks_new_submit(void) {
    unsigned v = cfg_version() + 1;   // 0: never read
    if (v == cfg_seen) return;
    cfg_seen = v;
    set_bias(&host.bias, (float)cfg_double("TOTK_LOD_BIAS"));
}

void vk_sampler_dlss_bias(float bias) {
    vk_texture_lock();
    set_bias(&host.upscale_bias, bias);
    vk_texture_unlock();
}

void vk_sampler_register(int id, const samp_par *p) {
    if (id < 0 || id >= SLOTS) rt_fatal("vk: sampler slot %d out of range", id);
    vk_texture_lock();
    slots[id] = (Slot){.p = *p, .used = 1};
    slots_changed();
    vk_texture_unlock();
}

VkSampler vk_sampler_for(const samp_par *p) {
    if (!p) return VK_NULL_HANDLE;
    vk_texture_lock();
    VkSampler v = sampler_of(p, 0);
    vk_texture_unlock();
    return v;
}

VkSampler vk_sampler_by_id(int id) {
    vk_texture_lock();
    VkSampler v = vk_sampler_by_id_locked(id);
    vk_texture_unlock();
    return v;
}

int vk_sampler_params(int id, samp_par *out) {
    vk_texture_lock();
    const Slot *s = slot(id);
    if (s) *out = s->p;
    vk_texture_unlock();
    return s != NULL;
}

void vks_shutdown(void) {
    const VkCtx *c = vk_ctx();
    for (uint32_t i = 0; c && i < samplers.cap; i++) {
        if (!samplers.vals[i]) continue;
        rec_check_handle(REC_SAMPLER, (uint64_t)(uintptr_t)samplers.vals[i], 1, 0, vk_sync_fence_done());
        vkDestroySampler(c->device, (VkSampler)samplers.vals[i], NULL);
    }
    free(samplers.keys), free(samplers.vals);
    nvn_hm_init(&samplers, sizeof(VksSpec));
    memset(slots, 0, sizeof slots);
    host_known = 0;   // the next device may differ; the biases stay
}
