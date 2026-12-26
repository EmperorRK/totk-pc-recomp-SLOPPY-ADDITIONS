// Image views of the game's textures, and what a shader reads where the game bound nothing.
#pragma once
#include "vk.h"
#include "vk_exec.h"

// What a view shows of its image. Plain data, compared as bytes.
typedef struct {
    uint32_t format, type, aspect, level, levels, layer, layers;
    uint32_t usage;             // narrower than the image's, 0: the same
    uint8_t swizzle[4];         // NVN_TEXTURE_SWIZZLE_*
} VkvSpec;

// type: GfxShaderRes.type. v: the texture view the game made its handle from, read only if hv.
VkImageViewType vkv_type(uint16_t type);
int vkv_gfx_type(const VkTexImage *img, const view_t *v, int hv);                      // GFX_TEX_* of a bound texture
void vkv_swizzle(const VkTexImage *img, const view_t *v, int hv, uint8_t out[4]);
int vkv_spec(const VkTexImage *img, const view_t *v, int hv, uint16_t type, int storage, VkvSpec *out);   // 0: img cannot serve it

// The view of img for a shader, VK_NULL_HANDLE when img cannot serve it. Kept until the image goes. Texture lock held.
VkImageView vkv_shader(const VkTexImage *img, const view_t *v, int hv, uint16_t type, int storage);

// All views of an image, for one that is not a registered texture: vkv_take (texture lock held, NULL if there are none)
// before the image's handle can be used again, vkv_free once the GPU is done with them.
typedef struct VkvImage VkvImage;
VkvImage *vkv_take(VkImage image);
void vkv_free(VkvImage *views);

// Stand-ins: zeros for a buffer, a 1x1 image, a default sampler.
#define VKV_ZEROS 65536u
typedef struct { VkBuffer buf; VkBufferView view; VkSampler sampler, compare; } VkvNothing;
extern VkvNothing vkv_nothing;                                                          // after vkv_open
void vkv_open(void);                                                                    // any thread, any number of times
VkImageView vkv_no_image(uint16_t type, int storage, uint8_t format);                   // format: GfxShaderRes.format
void vkv_shutdown(void);                                                                // device idle
