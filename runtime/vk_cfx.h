// What the port's small compute effects share (vk_post.c, vk_exposure.c, vk_taa.c): one descriptor layout, pipelines
// made at first use, work images that follow the picture's size, and a dispatch.
//
// Every shader sees the same bindings and names only those it uses: 0..3 sampled pictures (bilinear, clamped),
// 4..5 storage images, 6 a storage buffer; up to 128 bytes of push constants. Images are in GENERAL throughout.
#pragma once
#include "vk.h"

enum { VK_CFX_SRC = 4, VK_CFX_DST = 2, VK_CFX_PC = 128 };

typedef struct {
    VkPipeline pipe;
    int tried;
} VkCfxPipe;

typedef struct {
    VkImage img;
    VmaAllocation mem;
    VkImageView view;
    uint32_t w, h;
    VkFormat fmt;
    uint8_t attachment;   // set by the owner before the first vk_cfx_image: draws render into it too
} VkCfxImg;

typedef struct {
    VkImageView src[VK_CFX_SRC], dst[VK_CFX_DST];   // VK_NULL_HANDLE: not bound
    VkBuffer buf;
    const void *pc;
    uint32_t pc_bytes;
} VkCfxArgs;

// The effects' lock: a chunked replay records on several threads, and a pipeline or an image is made once. An effect
// holds it from its first vk_cfx_ call to its last.
void vk_cfx_lock(void);
void vk_cfx_unlock(void);

// The pipeline of a shader, made on the first call; VK_NULL_HANDLE when it could not be (logged once, with name).
VkPipeline vk_cfx_pipe(VkCfxPipe *p, const uint32_t *code, size_t bytes, const char *name);
// An image of this size and format to read, write and copy. Another size replaces it, the old one going once the GPU
// is past it. Returns 0 without one; *fresh (may be NULL) 1 when it was just made and holds nothing.
int vk_cfx_image(VkCfxImg *i, uint32_t w, uint32_t h, VkFormat fmt, int *fresh);
void vk_cfx_run(VkCommandBuffer cb, VkPipeline p, const VkCfxArgs *a, uint32_t groups_x, uint32_t groups_y);
// Everything written before is seen by everything after (compute, copies and draws).
void vk_cfx_barrier(VkCommandBuffer cb);
// from's picture into a colour image of the same size and any format, with the barriers around it.
void vk_cfx_copy(VkCommandBuffer cb, const VkCfxImg *from, VkImage to, uint32_t level, uint32_t layer);

// At shutdown, with the device idle.
void vk_cfx_pipe_free(VkCfxPipe *p);
void vk_cfx_image_free(VkCfxImg *i);
void vk_cfx_release(void);   // the shared layout and sampler, last
