// PNG files of 8-bit RGBA pictures, stored without compression (png.c)
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
int rt_write_png_try(const char *path, const uint8_t *rgba, uint32_t w, uint32_t h);   // 1 if the file is there, all of it
void rt_write_png(const char *path, const uint8_t *rgba, uint32_t w, uint32_t h);      // fatal if not
#ifdef __cplusplus
}
#endif
