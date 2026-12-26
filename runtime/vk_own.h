// What our own passes over the game's pictures and textures are made of (vk_own.c): a pipeline whose descriptors and
// parameters are recorded with the commands, images of our own, barriers.
#pragma once
#include "vk.h"

// ---- pipelines
enum { OWN_ARGS = 8 };
typedef struct {
    VkDescriptorSetLayout sets;
    VkPipelineLayout layout;               // null: there is none
    PFN_vkCmdPushDescriptorSetKHR push;
    VkShaderStageFlags stage;
    uint32_t params, args;                 // bytes of parameters; bindings 0 to args - 1 of set 0
    VkDescriptorType type[OWN_ARGS];
} OwnLayout;
typedef union { VkDescriptorBufferInfo buffer; VkDescriptorImageInfo image; } OwnArg;

// Each gives 0 or a null handle when the device refuses, and leaves nothing behind then.
int own_layout(OwnLayout *l, VkShaderStageFlags stage, uint32_t params, uint32_t args, const VkDescriptorType *type);
VkShaderModule own_module(const uint32_t *code, size_t size);
VkPipeline own_compute(const OwnLayout *l, const uint32_t *code, size_t size);
VkSampler own_sampler(VkFilter filter);    // the first level, clamped to the edge
void own_layout_free(OwnLayout *l);

// Binds p with all its arguments and parameters; a dispatch or draw follows.
void own_bind(VkCommandBuffer cb, const OwnLayout *l, VkPipeline p, const OwnArg *arg, const void *params);
static inline OwnArg own_buffer(VkBuffer b, VkDeviceSize at, VkDeviceSize size) { return (OwnArg){.buffer = {b, at, size}}; }
static inline OwnArg own_texture(VkSampler s, VkImageView v) { return (OwnArg){.image = {s, v, VK_IMAGE_LAYOUT_GENERAL}}; }
static inline OwnArg own_storage(VkImageView v) { return own_texture(VK_NULL_HANDLE, v); }

// ---- images
typedef struct { VkImage img; VmaAllocation mem; VkImageView view; uint32_t w, h; } OwnImage;
int own_image(OwnImage *m, uint32_t w, uint32_t h, VkFormat f, VkImageUsageFlags usage);   // makes it, or again when the size is another
void own_image_free(OwnImage *m);
void own_wait_idle(void);                  // until the GPU has finished everything, to free what earlier frames may use

// Views of a picture somebody else owns, one for each frame in flight. A frame's view goes when its number comes again:
// by then the present has waited for that frame.
enum { OWN_FRAMES = 8 };
typedef struct { VkImageView of[OWN_FRAMES]; } OwnViews;
VkImageView own_view(OwnViews *v, unsigned frame, VkImage img, VkFormat f, int opaque);    // opaque: alpha reads as 1
void own_views_free(OwnViews *v);

void own_barrier(VkCommandBuffer cb, VkPipelineStageFlags2 from, VkAccessFlags2 did, VkPipelineStageFlags2 to, VkAccessFlags2 will);
void own_image_barrier(VkCommandBuffer cb, VkImage img, VkImageLayout was, VkImageLayout is, VkPipelineStageFlags2 from,
                       VkAccessFlags2 did, VkPipelineStageFlags2 to, VkAccessFlags2 will);
