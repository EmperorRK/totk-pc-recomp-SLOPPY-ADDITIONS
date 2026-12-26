// PNG files of 8-bit RGBA pictures, for screenshots and for tools. The picture is stored, not compressed: that takes no time, and
// whoever wants a small file can compress it later. Written piece by piece, so that a 4K picture needs no second copy.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "deflate_fixed.h"   // crc32_update
#include "host.h"
#include "png.h"

enum { MOST_IN_BLOCK = 65535 };   // of deflate's stored blocks
typedef struct {
    FILE *file;
    uint32_t crc;                 // of the chunk that is being written
    uint32_t adler_a, adler_b;    // of the picture's bytes
    uint64_t left;                // of them, not yet given
    uint32_t held;
    uint8_t block[MOST_IN_BLOCK];
} Png;

static void put(Png *p, const void *bytes, size_t n) {
    fwrite(bytes, 1, n, p->file);
    p->crc = crc32_update(p->crc, bytes, n);
}
static void put32(Png *p, uint32_t v) { put(p, (uint8_t[4]){(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v}, 4); }

static void chunk(Png *p, const char *type, uint32_t bytes) {
    put32(p, bytes);
    p->crc = 0;   // the length is not part of the sum
    put(p, type, 4);
}
static void chunk_end(Png *p) { put32(p, p->crc); }

static void flush_block(Png *p) {
    uint32_t n = p->held;
    put(p, (uint8_t[5]){!p->left, (uint8_t)n, (uint8_t)(n >> 8), (uint8_t)~n, (uint8_t)(~n >> 8)}, 5);   // 1: the last one
    put(p, p->block, n);
    enum { SAFE = 5552 };   // so many bytes are added before the sums could leave 32 bits
    for (uint32_t i = 0; i < n;) {
        for (uint32_t end = n - i > SAFE ? i + SAFE : n; i < end; i++) p->adler_b += p->adler_a += p->block[i];
        p->adler_a %= 65521;
        p->adler_b %= 65521;
    }
    p->held = 0;
}

static void store(Png *p, const uint8_t *bytes, size_t n) {
    while (n) {
        size_t k = MOST_IN_BLOCK - p->held;
        if (k > n) k = n;
        memcpy(p->block + p->held, bytes, k);
        p->held += (uint32_t)k, p->left -= k;
        bytes += k, n -= k;
        if (p->held == MOST_IN_BLOCK || !p->left) flush_block(p);
    }
}

int rt_write_png_try(const char *path, const uint8_t *rgba, uint32_t w, uint32_t h) {
    uint64_t row = 4ull * w, raw = (row + 1) * h, blocks = (raw + MOST_IN_BLOCK - 1) / MOST_IN_BLOCK, size = 2 + raw + 5 * blocks + 4;
    if (!w || !h || size > INT32_MAX) return 0;
    Png *p = malloc(sizeof *p);
    if (!p) return 0;
    *p = (Png){.adler_a = 1, .left = raw};
    if (!(p->file = fopen(path, "wb"))) {
        free(p);
        return 0;
    }
    put(p, "\x89PNG\r\n\x1a\n", 8);
    chunk(p, "IHDR", 13);
    put32(p, w), put32(p, h);
    put(p, (uint8_t[5]){8, 6}, 5);   // 8 bits, RGBA, nothing special
    chunk_end(p);
    chunk(p, "IDAT", (uint32_t)size);
    put(p, (uint8_t[2]){0x78, 0x01}, 2);
    for (uint32_t y = 0; y < h; y++) {
        store(p, (uint8_t[1]){0}, 1);   // the row is as it is, not a difference to another
        store(p, rgba + y * row, row);
    }
    put32(p, p->adler_b << 16 | p->adler_a);
    chunk_end(p);
    chunk(p, "IEND", 0);
    chunk_end(p);
    int fine = !ferror(p->file);
    fine &= !fclose(p->file);
    free(p);
    return fine;
}

void rt_write_png(const char *path, const uint8_t *rgba, uint32_t w, uint32_t h) {
    if (!rt_write_png_try(path, rgba, w, h)) rt_fatal("cannot write the picture %s", path);
}
