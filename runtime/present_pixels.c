#include "present_pixels.h"
#include "vk_color_grade.h"

// Where red sits: at the low end, at the high end (blue first), and whether a colour has 10 bits.
static int red_is_low(VkFormat f) { return f == VK_FORMAT_R8G8B8A8_UNORM || f == VK_FORMAT_R8G8B8A8_SRGB || f == VK_FORMAT_A2B10G10R10_UNORM_PACK32; }
static int red_is_high(VkFormat f) { return f == VK_FORMAT_B8G8R8A8_UNORM || f == VK_FORMAT_B8G8R8A8_SRGB || f == VK_FORMAT_A2R10G10B10_UNORM_PACK32; }
static int ten_bits(VkFormat f) { return f == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || f == VK_FORMAT_A2R10G10B10_UNORM_PACK32; }

int present_pixels_known(VkFormat f) { return red_is_low(f) || red_is_high(f); }

void present_pixels_to_srgb(const uint8_t *in, uint8_t *out, size_t count, VkFormat f, int hdr, int fast) {
    const int high = red_is_high(f);
    if (ten_bits(f)) {
        if (!hdr) vk_color_sdr10_to_srgb8(in, out, count, high);
        else if (fast) vk_hdr_to_srgb8_fast(in, out, count, high);
        else vk_hdr_to_srgb8(in, out, count, high);
        return;
    }
    for (; count; count--, in += 4, out += 4) {
        const uint8_t low = in[0], green = in[1], top = in[2];
        out[0] = high ? top : low, out[1] = green, out[2] = high ? low : top, out[3] = 255;
    }
}
