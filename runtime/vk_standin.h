// Images drawn into in place of what the game named.
//
// Compressed textures. Vulkan draws into a compressed image only through a view of its blocks, and two drivers get that
// wrong (vk_teximage.c, the block views): on RDNA2 it wrote past the memory of a 3D BC4 volume (issue #5), and a 1920x1080
// BC1 map picture came out in stripes (issues #340 and #661). Such a draw goes to an uncompressed image with one texel for
// each block of the level and one layer for each slice. It starts with what the level holds, so a draw into a part keeps
// the rest, and after each pass the slices drawn are copied into the texture.
//
// Empty slots. With vk_caps.null_attach a colour slot without a target below the last one with a target gets an image
// nobody reads. Leaving it empty is allowed, but Intel's old driver for 6th to 10th generation graphics faulted in
// vkCmdBeginRendering at the first scene passes (issue #1343; not proven to be this), and AMD's compiler dropped the
// output of slot 1 where slot 0 had no format and the blend state is dynamic: Ultrahand could grab nothing (issue #1971).
// The pipelines name the same format for those slots and mask their writes (vk_pipeline.c gkey_fill, target_wmask).
//
// Any thread may call. What is made here goes to GENERAL in the upload batch, which runs before the part being recorded.
#pragma once
#include "vk.h"

typedef struct { VkImage image; VkImageView view; uint32_t width, height; } StandIn;   // the view: of the slices asked for
// For draws into n slices of img (compressed, 2D with layers or 3D) from the first on, at this level, as `format`, whose texel
// is as large as a block. 0: none could be made.
int standin_for(const VkTexImage *img, uint32_t level, VkFormat format, uint32_t first, uint32_t n, StandIn *out);
// Those slices go from the stand-in to its texture; the number of commands recorded, 0 when `image` is no stand-in (any more).
int standin_return(VkCommandBuffer cb, VkImage image, uint32_t first, uint32_t n);
// vk_exec_bc_gone (vk_exec.h): the texture is dropped or was written another way, and its stand-ins with it.

VkImageView standin_empty(uint32_t w, uint32_t h, uint32_t layers, uint32_t samples);   // for the empty slots of a pass
// vk_exec_null_attach_release (vk.h): the end of the device.
