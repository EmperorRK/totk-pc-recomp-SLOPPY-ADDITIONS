// The swapchain's 4-byte pixels as sRGB bytes with alpha 255: what screenshots, thumbnails and the recorder save.
#pragma once
#include "vk.h"

int present_pixels_known(VkFormat format);   // 1: a format present_pixels_to_srgb converts
// hdr: 10-bit pixels are PQ. in and out may be the same memory. fast: tables, for the recorder's 15 pictures a second.
void present_pixels_to_srgb(const uint8_t *in, uint8_t *out, size_t count, VkFormat format, int hdr, int fast);
