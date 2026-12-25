// A PNG writer for small RGB pictures (png_thumb.h) on deflate_fixed.c. The whole file is put together in memory and
// written in one go, so an interrupted write leaves no file that starts well and ends early.
#include "png_thumb.h"

#include <stdlib.h>
#include <string.h>

#include "deflate_fixed.h"
#include "platform/platform.h"

enum { FRAMING = 8 + (12 + 13) + 12 + 12 };   // signature, IHDR, IDAT's and IEND's framing

static size_t filtered_size(unsigned w, unsigned h) { return (size_t)h * (3 * (size_t)w + 1); }

size_t png_scratch(unsigned w, unsigned h) {
    size_t n = filtered_size(w, h);
    return DEFLATE_FIXED_HEAD_BYTES + n + FRAMING + DEFLATE_FIXED_BOUND(n);
}

static uint8_t *put_be32(uint8_t *p, uint32_t v) {
    for (int shift = 24; shift >= 0; shift -= 8) *p++ = (uint8_t)(v >> shift);
    return p;
}

// Frames a chunk whose n data bytes are already at p + 8; returns the end of it.
static uint8_t *close_chunk(uint8_t *p, const char *name, size_t n) {
    put_be32(p, (uint32_t)n);
    memcpy(p + 4, name, 4);
    return put_be32(p + 8 + n, crc32_update(0, p + 4, n + 4));
}

// PNG's filter 4: each byte as the difference to whichever of left, above and above left is nearest to left + above -
// above left. Smooth pictures become runs of small numbers.
static uint8_t guess(int left, int above, int corner) {
    int to_left = abs(above - corner), to_above = abs(left - corner), to_corner = abs(left + above - 2 * corner);
    if (to_left <= to_above && to_left <= to_corner) return (uint8_t)left;
    return (uint8_t)(to_above <= to_corner ? above : corner);
}

static void filter(const uint8_t *rgba, unsigned w, unsigned h, uint8_t *out) {
    size_t pitch = 4 * (size_t)w;
    for (unsigned y = 0; y < h; y++, rgba += pitch) {
        *out++ = 4;
        for (size_t i = 0; i < pitch; i++) {
            if (i % 4 == 3) continue;   // alpha
            int left = i >= 4 ? rgba[i - 4] : 0, above = y ? rgba[i - pitch] : 0;
            int corner = i >= 4 && y ? rgba[i - pitch - 4] : 0;
            *out++ = (uint8_t)(rgba[i] - guess(left, above, corner));
        }
    }
}

int png_write(const char *path, const uint8_t *rgba, unsigned w, unsigned h, void *scratch) {
    int32_t *table = scratch;
    uint8_t *plain = (uint8_t *)scratch + DEFLATE_FIXED_HEAD_BYTES, *file = plain + filtered_size(w, h), *p = file;
    filter(rgba, w, h, plain);
    memcpy(p, "\x89PNG\r\n\x1a\n", 8), p += 8;
    uint8_t *about = put_be32(put_be32(p + 8, w), h);
    memcpy(about, "\x08\x02\x00\x00\x00", 5);   // 8 bits, RGB, deflate, the usual filters, not interlaced
    p = close_chunk(p, "IHDR", 13);
    p = close_chunk(p, "IDAT", zlib_fixed(plain, filtered_size(w, h), p + 8, table));
    p = close_chunk(p, "IEND", 0);
    return plat_file_write(path, file, (size_t)(p - file));
}
