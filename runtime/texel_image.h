// Raw texels as a copy out of a Vulkan image leaves them (rows packed, slices one after another), turned into numbers,
// statistics and 8-bit pictures. No Vulkan calls: a tool that has the bytes can use it.
#ifndef TEXEL_IMAGE_H
#define TEXEL_IMAGE_H
#include <stdint.h>
#include <vulkan/vulkan_core.h>

typedef struct TexelFormat TexelFormat;

const TexelFormat *texel_format(VkFormat f);               // NULL: not one this file reads (block compressed, stencil, ...)
const char *texel_format_name(VkFormat f, char tmp[16]);   // "rgba8", "d32f"; "vk<number>" in tmp for one it does not know
uint32_t texel_bytes(const TexelFormat *f);

// The texel's value: red, green, blue, alpha; a channel the format lacks is 0, or 1 for alpha. Depth is in red.
void texel_read(const TexelFormat *f, const void *texel, float out[4]);

// w x h x d texels at px.
typedef struct { const TexelFormat *f; const uint8_t *px; uint32_t w, h, d; } TexelImage;

typedef struct {
    float lo[4], hi[4];        // smallest and largest value per channel, NaN left out (lo > hi: nothing but NaN)
    uint64_t nans;             // channels that are NaN
    uint64_t distinct;         // different texels, compared byte for byte
    uint64_t distinct_top;     // the same in the top quarter of every slice (at least its first row)
} TexelStats;
int texel_stats(const TexelImage *im, TexelStats *s);      // 0: out of memory, only the distinct counts are missing (0)

// The pictures of an image. Slices lie side by side, a one-channel format is grey, every picture is opaque.
// PLAIN: UNORM (sRGB bytes as stored) and floats cut to 0..1, SNORM as x/2 + 1/2, integers divided by the largest
// magnitude of the colour channels, depth stretched from its smallest to its largest value. TONED: a float format as
// x / (1 + x), which shows what PLAIN cuts off. ALPHA: an alpha that varies, as grey. A NaN is black in all three.
enum { TEXEL_PLAIN, TEXEL_TONED, TEXEL_ALPHA, TEXEL_PICTURES };
int texel_picture_most(const TexelFormat *f);              // how many pictures an image of this format can give
int texel_picture_has(const TexelImage *im, const TexelStats *s, int which);
void texel_picture(const TexelImage *im, const TexelStats *s, int which, uint8_t *rgba);   // w * d x h RGBA texels
#endif
