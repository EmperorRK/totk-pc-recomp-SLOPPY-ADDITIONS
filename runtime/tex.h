// Textures on the CPU's side: between the console's tiles and plain rows, decoding ASTC, and the Vulkan format of each NVN
// one. Where the levels and layers of a texture lie is nvn_tex.h's.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "nvn_obj.h"
#include "nvn_tex.h"
#include "vk.h"

// ---- tiles and rows (tex_deswizzle.c)
// Rows: pitch bytes from one to the next, which is at least a row of the level; for a block-compressed format a row is one
// of blocks. The slices of a 3D level follow each other without a gap. A texture with a LINEAR flag has no tiles, and its
// rows are copied. These return 0, or -1 and copy nothing: the texture is multisampled, a buffer or of an unknown format,
// or it has no such level or layer.
int nvn_deswizzle(const nvn_texdesc *d, unsigned level, unsigned layer, const void *storage, void *rows, size_t pitch);
int nvn_swizzle(const nvn_texdesc *d, unsigned level, unsigned layer, const void *rows, size_t pitch, void *storage);
// Only a box: wb bytes from x on, h rows from y on, in slice z; -1 as well when it is not inside the level. by_gobs: whole
// tiles are written tile by tile, which is quicker into memory that the GPU shares.
int nvn_texels_box(const nvn_texdesc *d, unsigned level, unsigned layer, uint32_t x, uint32_t y, uint32_t z, uint32_t wb,
                   uint32_t h, void *storage, void *rows, size_t pitch, int to_linear, int by_gobs);

// For callers that work with the tiles themselves; a block is 2^th GOBs high and 2^td deep.
// The level's sizes: bytes of a row, rows, slices, where it begins, its blocks, bytes of a texel or compressed block.
int nvn_deswizzle_geom(const nvn_texdesc *d, unsigned level, unsigned layer, uint32_t *row_bytes, uint32_t *rows,
                       uint32_t *slices, uint64_t *base, unsigned *th, unsigned *td, uint32_t *bpb);
// Where byte x of row y in slice z lies, from the start of its level
uint64_t nvn_bl_offset(uint32_t x, uint32_t y, uint32_t z, uint32_t row_bytes, uint32_t rows, unsigned th, unsigned td);
// A level given by its sizes; bl: its first byte
void tex_bl_copy(uint8_t *bl, uint8_t *lin, size_t pitch, uint32_t row_bytes, uint32_t rows, uint32_t slices,
                 unsigned th, unsigned td, int to_linear);

// ---- ASTC to RGBA8 (tex_astc.c, tex_astc_mt.c)
// The same bytes as astcenc gives in its 8-bit mode; HDR and broken blocks become magenta. blocks: 16 bytes each, row by
// row. srgb: the colours are sRGB ones, which are rounded another way; they are not converted.
void astc_decode_ldr(const uint8_t *blocks, uint32_t width, uint32_t height, uint32_t bw, uint32_t bh, bool srgb,
                     uint8_t *rgba_out);
// A large picture on several threads; returns when it is done
void astc_decode_ldr_mt(const uint8_t *blocks, uint32_t width, uint32_t height, uint32_t bw, uint32_t bh, bool srgb,
                        uint8_t *rgba_out);
// One block, without a gap between its rows; false: it is broken or HDR
bool astc_decode_block(const uint8_t block[16], uint32_t bw, uint32_t bh, bool srgb, uint8_t *rgba_out);

// ---- Vulkan formats (vk_formats.c)
typedef struct TexVkFormat {
    VkFormat vk;                  // what the image gets
    VkFormat ideal;               // the exact counterpart: another one than vk where this device or Vulkan lacks it
    VkFormatFeatureFlags need;    // what the device must be able to do with vk, in optimal tiling
    uint8_t expand_rgb;           // three components, which Vulkan's devices lack: a fourth is added on the way in
    uint8_t alpha_one;            // an X format: alpha reads as 1
    uint8_t chan[4];              // set: vk has its components in another order. Which of them holds R, G, B and A, as
                                  // NVN_TEXTURE_SWIZZLE_R to _A
    uint8_t astc_bw, astc_bh;     // set: ASTC with blocks of this size that is decoded; not for a device that reads ASTC
    uint8_t astc_srgb;
    uint8_t astc_bc;              // decoded, then packed again as BC3 (vk_astc.c, TOTK_ASTC_BC)
    uint8_t depth, stencil;       // it has that aspect
    const char *note;             // why vk is not ideal, or what is changed on the way in; else NULL
    const char *reason;           // for a format without a counterpart: why
} TexVkFormat;

// 0: no Vulkan format is this one's (reason). The answer is the same for as long as the device is.
int tex_vk_format(int nvn_format, TexVkFormat *out);
int tex_vk_format_supported(const TexVkFormat *f);   // 1: the device has all of need. After vk_init
