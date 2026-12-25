// How texels lie in the buffers between a texture's storage, its image and the game's own memory. Geometry only: no
// device, no locks. vk_texmove.c and vk_exec_xfer.c record the copies it describes.
#ifndef VK_TEXCOPY_H
#define VK_TEXCOPY_H
#include "tex.h"
#include "vk.h"

typedef struct { uint8_t bw, bh, bytes; } VkcBlock;   // texels of a block, 1x1 for a plain format

// What a texture's texels look like on both sides.
typedef struct {
    VkcBlock store;      // in the storage and in the game's rows
    VkcBlock image;      // in a buffer copied to or from the image
    uint8_t comp;        // not 0: three components of so many bytes; the image has a fourth
    uint8_t decoded;     // ASTC blocks the image holds decoded: there is no way back
    uint8_t stands_in;   // the image has another format, whose copies need not have these blocks
    uint32_t fourth;     // the value of the fourth component
} VkcForm;
int vkc_form(int format, const TexVkFormat *f, VkcForm *o);   // 0: no such format
// Rows of texels in the storage's form, n rows of bytes each, pitch apart, to tight rows in the image's form and back.
// Not for decoded forms.
void vkc_to_image(const VkcForm *f, uint8_t *dst, const uint8_t *src, size_t pitch, size_t bytes, size_t n);
void vkc_from_image(const VkcForm *f, uint8_t *dst, size_t pitch, const uint8_t *src, size_t bytes, size_t n);
size_t vkc_image_bytes(const VkcForm *f, size_t bytes);   // a row of so many storage bytes in the image's form

typedef struct { uint32_t w, h, d, levels, layers; } VkcShape;
// The levels and layers of a texture that its storage holds, of those its image has. Pitch storage holds one.
VkcShape vkc_shape(const nvn_texdesc *d, uint32_t levels, uint32_t layers);

// One level of one layer in a buffer.
typedef struct {
    uint32_t level, layer, w, h, slices;   // texels
    uint32_t row, rows, pitch;             // bytes of a row of blocks, rows in a slice, bytes from one to the next
    uint64_t at, bytes;
} VkcPart;
// All of them, larger levels first, one behind the other (at a multiple of 16) from 0; out has room for levels * layers.
// Rows start at multiples of align bytes. Returns the bytes of all.
uint64_t vkc_parts(const VkcShape *s, VkcBlock b, uint32_t align, VkcPart *out);
// The parts from `from` that fit into max bytes, at least one, are placed from 0 again: the index behind the last.
uint32_t vkc_cut(VkcPart *p, uint32_t from, uint32_t n, uint64_t max, uint64_t *bytes);
VkBufferImageCopy vkc_copy(const VkcPart *p, VkcBlock b, VkImageAspectFlags aspect);
// The compute pass that takes the part out of block-linear storage of size bytes; 0: not one it can take.
int vkc_deswz(const nvn_texdesc *d, uint64_t size, const VkcPart *p, VkDeswzRegion *o);
// The only part of pitch storage as it lies there; 0 when an image cannot be copied from it.
int vkc_linear(const nvn_texdesc *d, uint64_t size, VkcPart *o);

// The box a ReadTexels or WriteTexels names, and the rows the game holds it in.
typedef struct {
    uint32_t level, layer, slice;   // the first layer; the first slice of a 3D texture
    uint32_t n;                     // layers, or slices when deep
    uint32_t x, y, w, h;            // texels
    uint32_t xb, yb, wb, hb;        // the same in bytes and rows of blocks
    size_t row, img;                // bytes from one of the game's rows, and slices, to the next
    int deep;
} VkcBox;
int vkc_box(const nvn_texdesc *d, const view_t *v, const NVNcopyRegion *r, uint64_t row, uint64_t img, VkcBox *o);
void vkc_box_whole(const nvn_texdesc *d, uint32_t level, uint32_t layer, VkcBox *o);   // d has that level and layer
// The box of a GPU copy or clear: a width or height below 1 is the rest of the level, a depth below 1 is 1; row: bytes from
// one row to the next in the buffer, 0 packed.
int vkc_region(const nvn_texdesc *d, const view_t *v, const NVNcopyRegion *r, int64_t row, VkcBox *o);
int vkc_inside(const VkcBox *b, const VkcShape *s);
int vkc_is_level(const VkcBox *b, const VkcShape *s);   // a box inside it that covers its level (of its layers)
uint64_t vkc_box_bytes(const VkcBox *b);                // from its first byte in the buffer to its last
int vkc_rows(const VkcBox *b, VkcBlock k, VkBufferImageCopy *io);   // the buffer's pitches; 0: not ones Vulkan can take
// To or from a buffer at 0 that holds the box's slices without gaps.
VkBufferImageCopy vkc_box_copy(const VkcBox *b, VkImageAspectFlags aspect);
// Between the storage and rows of its form. 0: a part of the box is outside the texture (what lies before it moved).
// whole_gobs: writes that cover whole 64x8 byte tiles go tile by tile.
int vkc_box_store(const tex_t *t, const VkcBox *b, uint8_t *rows, size_t row, size_t img, int write, int whole_gobs);
void vkc_box_zero(const VkcBox *b, uint8_t *rows);
#endif
