// The Vulkan image behind a texture of the game: what kind of image the texture needs (vkx_spec, which asks no device
// itself), and the image with its memory (vkx_create). vk_texture.c keeps the images and fills them.
#ifndef VK_TEXIMAGE_H
#define VK_TEXIMAGE_H
#include "tex.h"
#include "vk.h"

typedef struct {
    VkFormatFeatureFlags features;   // what optimal images of the format can do
    uint32_t max_side;               // of a 2D image
    int shadow_scale;                // vkx_shadow_scale
    int blocks_2d, blocks_3d;        // block compressed images may be drawn into through views of their blocks
    int scene_writes;                // compute passes of ours write the scene's colour
    int loop_layout;                 // VK_FEEDBACK_LAYOUT
    int (*can)(const VkImageCreateInfo *ci);             // the device takes such an image
    VkDeviceSize (*bytes)(const VkImageCreateInfo *ci);  // the memory it wants, 0: it cannot lay the image out
} VkxHost;

typedef struct {
    VkImageCreateInfo ci;
    VkImageUsageFlags usage;         // ci.usage without what only steers the driver's choice of a layout
    VkImageViewType view;            // of the whole image
    VkImageAspectFlags aspect;
    uint8_t block_views, loop, scale;   // VkTexImage.block_views, fb_usage, scale
    uint8_t thick;                   // 3D blocks the device cannot lay out thin: 1 made thick, 2 made without block views
} VkxSpec;

// The CPU provides the texture's texels, in pool memory it can write: the image is a copy of the storage.
int vkx_mirrored(const tex_t *t);
// 0: a buffer texture, which has no image.
int vkx_spec(const tex_t *t, const TexVkFormat *f, const VkxHost *h, VkxSpec *out);

typedef struct { VkImage image; VmaAllocation own, pool; } VkxImage;   // memory: its own, or a part of the pool's
// The image for a texture at a GPU address with storage bytes; 0 when there is none to be had (logged).
int vkx_create(const tex_t *t, const TexVkFormat *f, VkxSpec *spec, VkxImage *out);

// TOTK_SHADOW_SCALE, 1 to 4
int vkx_shadow_scale(void);
int vkx_block_format(VkFormat f);    // block compressed
// Logs the first 16 of a kind; n counts them.
void vkx_log(volatile int32_t *n, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
#endif
