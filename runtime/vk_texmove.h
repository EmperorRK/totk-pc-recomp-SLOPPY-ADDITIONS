// Texels on their way between memory and a texture's image: whole textures out of their storage, and boxes both ways.
// Everything goes through the upload batch (vk_memory.c) or a command buffer the caller gives. The caller keeps the
// image alive and in VK_IMAGE_LAYOUT_GENERAL; which image, and when, is vk_texture.c's business.
#ifndef VK_TEXMOVE_H
#define VK_TEXMOVE_H
#include "vk_texcopy.h"

typedef struct { const VkTexImage *img; const tex_t *t; const TexVkFormat *f; } VktTex;

// What runs behind it waits for what ran before it.
void vkt_wait(VkCommandBuffer cb, VkPipelineStageFlags2 from, VkAccessFlags2 made, VkPipelineStageFlags2 to, VkAccessFlags2 need);
#define VKT_ANY VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT
#define VKT_COPY_READ VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT
#define VKT_COPY_WRITE VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT
#define VKT_HOST_READ VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT

// The image gets every texel the storage has. again: not for the first time.
void vkt_fill(const VktTex *x, int again);
void vkt_fill_log(uint64_t frame);   // the fills since the last call, by the way they took

// A box out of the image.
typedef struct {
    VkcBox box;
    VkcForm form;
    VkImageAspectFlags aspect;
    size_t row, slice, bytes;   // in the buffer: of a row, a slice, all
    VkBuffer buf;
    VmaAllocation mem;
    const uint8_t *map;
} VktRead;
int vkt_read_plan(const VktTex *x, const VkcBox *b, VktRead *r);    // 0: the image cannot give them (logged)
void vkt_read_stage(VktRead *r);                                    // a buffer for it
void vkt_read_copy(VkCommandBuffer cb, VkImage img, const VktRead *r);   // the bare copy, no waits
int vkt_read_record(const VktTex *x, const VkcBox *b, VktRead *r);  // plan, buffer and copy in the upload batch
const uint8_t *vkt_read_done(const VktRead *r);                     // the GPU is done: the buffer, for the CPU
void vkt_read_rows(const VktRead *r, uint8_t *mem);                 // the game's rows out of a done read
void vkt_read_free(VktRead *r);

// A box into the image, from rows of the storage's form.
struct VkTexWrite {
    tex_t t;                    // a copy: the game may use its object for another texture before a queued write's turn
    VkcBox box;
    VkcForm form;
    VkImageAspectFlags aspect;
    uint8_t aw, ah, srgb, bc;   // ASTC: the block, and what it decodes to
    uint8_t gpu, cut;           // the GPU decodes it; it is a box of a BC3 image that ends inside a block
    size_t slice, bytes;
    VkBuffer buf;
    VmaAllocation mem;
};
int vkt_write_plan(const VktTex *x, const VkcBox *b, VkTexWrite *w);
void vkt_write_stage(VkTexWrite *w, const uint8_t *rows);           // needs no lock and no image
void vkt_write_record(const VkTexImage *img, const VkTexWrite *w);  // into the upload batch
#endif
