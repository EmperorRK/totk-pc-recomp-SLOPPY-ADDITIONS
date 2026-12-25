// PNG files from small pictures (the flight recorder's).
#pragma once
#include <stddef.h>
#include <stdint.h>

// Bytes of scratch png_write needs for a w x h picture.
size_t png_scratch(unsigned w, unsigned h);
// Writes w x h RGBA pixels as an RGB PNG. scratch: png_scratch bytes, 8-byte aligned. 1 on success.
int png_write(const char *path, const uint8_t *rgba, unsigned w, unsigned h, void *scratch);
