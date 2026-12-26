// The game's samplers as Vulkan ones. vk.h declares what the rest of the renderer calls (vk_sampler_*); here is the part
// that decides, without a device, what a sampler of the game becomes, and the two calls of vk_texture.c.
#ifndef VK_SAMPLER_H
#define VK_SAMPLER_H
#include "vk.h"

// What the device can do and what the player set.
typedef struct {
    float max_bias, max_aniso;                    // limits of the device
    float aniso;                                  // TOTK_ANISO: at least this for surface textures; 0: the game's own
    float bias, upscale_bias;                     // TOTK_LOD_BIAS for every sampler; the upscaler's for surface textures
    uint8_t mirror_edge, reduce, any_border;      // mirror-clamp-to-edge; min and max reduction; border colours at will
    uint8_t soft_compare;                         // shadow maps are larger than the game's: a comparison is always filtered
} VksHost;

// A Vulkan sampler, field by field; equal ones share one VkSampler. No padding: compared as bytes.
typedef struct {
    uint8_t mag, min, mip;                        // VkFilter, VkFilter, VkSamplerMipmapMode
    uint8_t wrap[3];                              // VkSamplerAddressMode
    uint8_t compare;                              // 1 + VkCompareOp, 0: none
    uint8_t reduce;                               // VkSamplerReductionMode
    uint32_t border;                              // VkBorderColor
    float lod_min, lod_max, lod_bias, aniso;      // aniso 0: off
    float color[4];                               // with VK_BORDER_COLOR_FLOAT_CUSTOM_EXT
} VksSpec;

// nearest: the sampler reading one texel of one level (vk.h vk_sampler_point_by_id_locked).
void vks_spec(const samp_par *p, int nearest, const VksHost *h, VksSpec *out);

void vks_new_submit(void);   // texture lock held: takes a changed TOTK_LOD_BIAS over
void vks_shutdown(void);     // texture lock held, the device idle
#endif
