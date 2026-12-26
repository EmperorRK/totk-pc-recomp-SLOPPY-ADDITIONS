// Copies between a texture as the console's GPU stores it and plain rows.
//
// The GPU tiles its textures (deko3d and the Tegra X1 manual call it block linear): 64 bytes by 8 rows are a GOB of 512
// bytes, 2^th GOBs on top of each other and 2^td of those behind each other a block, and blocks fill a level by x, then y,
// then z. So where a byte lies is a sum of three parts that each depend on one coordinate alone:
//
//   x: its GOB column times the size of a block, plus the place in the GOB: bit 5 of x is bit 8 there, bit 4 is bit 5
//   y: its row of blocks, its GOB in the block, and in the GOB bits 1 and 2 of y as bits 6 and 7, bit 0 as bit 4
//   z: its slice of blocks, and in the block 2^th GOBs for each
//
// What stays together are 16 bytes of a row. Where levels and layers begin, and their block sizes, is nvn_tex.c's.
#include "tex.h"
#include <string.h>

enum { GOB_WIDTH = 64, GOB_ROWS = 8, GOB_BYTES = 512, PIECE = 16 };
static const uint32_t PIECE_AT[GOB_WIDTH / PIECE] = {0x000, 0x020, 0x100, 0x120};   // the pieces of a row in its GOB
static const uint32_t ROW_AT[GOB_ROWS] = {0x00, 0x10, 0x40, 0x50, 0x80, 0x90, 0xc0, 0xd0};

// One level of one layer
typedef struct {
    uint64_t base;                  // in the texture's storage
    uint32_t row_bytes, rows, slices;
    uint32_t stride;                // not 0: it is not tiled, and this is from row to row
    uint64_t block, block_row, block_slice;     // sizes in bytes: a block, a row of them, a slice of them
    unsigned th, td;
} Level;

static void tile(Level *l) {
    l->block = (uint64_t)GOB_BYTES << l->th << l->td;
    l->block_row = l->block * ((l->row_bytes + GOB_WIDTH - 1) / GOB_WIDTH);
    l->block_slice = l->block_row * (((uint64_t)l->rows + (GOB_ROWS << l->th) - 1) >> l->th >> 3);
}

static uint64_t x_part(const Level *l, uint32_t x) { return x / GOB_WIDTH * l->block + PIECE_AT[x % GOB_WIDTH / PIECE] + x % PIECE; }
static uint64_t y_part(const Level *l, uint32_t y) {
    uint32_t gob = y / GOB_ROWS;
    return (gob >> l->th) * l->block_row + (gob & ((1u << l->th) - 1)) * (uint64_t)GOB_BYTES + ROW_AT[y % GOB_ROWS];
}
static uint64_t z_part(const Level *l, uint32_t z) { return (z >> l->td) * l->block_slice + ((uint64_t)(z & ((1u << l->td) - 1)) * GOB_BYTES << l->th); }

uint64_t nvn_bl_offset(uint32_t x, uint32_t y, uint32_t z, uint32_t row_bytes, uint32_t rows, unsigned th, unsigned td) {
    Level l = {.row_bytes = row_bytes, .rows = rows, .th = th, .td = td};
    tile(&l);
    return x_part(&l, x) + y_part(&l, y) + z_part(&l, z);
}

// ---- the level of a texture

enum { T_1D, T_2D, T_3D, T_1D_ARRAY, T_2D_MS = 5, T_2D_MS_ARRAY, T_RECT, T_BUFFER = 10 };     // NVNtextureTarget
static uint32_t halved(uint32_t size, unsigned level) { return size >> level ? size >> level : 1; }

// 0: a texture without texels to copy this way, or one that has no such level or layer
static int level_of(const nvn_texdesc *d, unsigned level, unsigned layer, Level *l, uint32_t *texel) {
    int bw, bh;
    uint32_t bytes = (uint32_t)nvn_fmt_bpb(d->format, &bw, &bh);
    *l = (Level){.slices = 1}, *texel = bytes;
    if (!bytes || d->samples > 1) return 0;
    if (nvn_tex_is_linear(d)) {     // one picture, no more
        if (level || layer || (d->target != T_1D && d->target != T_2D && d->target != T_RECT)) return 0;
        l->stride = nvn_tex_linear_stride(d);
    } else {
        nvn_texlayout whole;
        if (d->target == T_2D_MS || d->target == T_2D_MS_ARRAY || d->target == T_BUFFER || level >= (d->levels ? d->levels : 1)) return 0;
        nvn_tex_layout(d, &whole);
        if (layer >= whole.layers) return 0;
        l->base = whole.layer_size * layer + nvn_tex_level_offset(d, level);
        nvn_tex_level_tiles(d, level, &l->th, &l->td);
        if (d->target == T_3D) l->slices = halved(d->depth, level);
    }
    l->row_bytes = (halved(d->width, level) + (uint32_t)bw - 1) / (uint32_t)bw * bytes;
    l->rows = d->target == T_1D || d->target == T_1D_ARRAY ? 1 : (halved(d->height, level) + (uint32_t)bh - 1) / (uint32_t)bh;
    if (l->stride) return l->stride >= l->row_bytes;
    tile(l);
    return 1;
}

int nvn_deswizzle_geom(const nvn_texdesc *d, unsigned level, unsigned layer, uint32_t *row_bytes, uint32_t *rows,
                       uint32_t *slices, uint64_t *base, unsigned *th, unsigned *td, uint32_t *bpb) {
    Level l;
    if (nvn_tex_is_linear(d) || !level_of(d, level, layer, &l, bpb)) return -1;
    *row_bytes = l.row_bytes, *rows = l.rows, *slices = l.slices, *base = l.base, *th = l.th, *td = l.td;
    return 0;
}

// ---- copying

static inline __attribute__((always_inline)) void put(uint8_t *tiled, uint8_t *plain, size_t n, int to_linear) {
    if (to_linear) memcpy(plain, tiled, n);
    else memcpy(tiled, plain, n);
}

// n bytes of a row from x on. row: where the row's first byte is
static inline __attribute__((always_inline)) void copy_row(const Level *l, uint8_t *row, uint32_t x, uint8_t *plain, uint32_t n, int to_linear) {
    for (uint32_t end = x + n, some; x < end; x += some, plain += some) {
        uint8_t *tiled = row + x_part(l, x);
        some = (end - x) / GOB_WIDTH * GOB_WIDTH;
        if (x % GOB_WIDTH || !some) {           // before the first whole GOB, or behind the last: a piece, or some of it
            some = PIECE - x % PIECE < end - x ? PIECE - x % PIECE : end - x;
            put(tiled, plain, some, to_linear);
            continue;
        }
        for (uint32_t i = 0; i < some; i += GOB_WIDTH, tiled += l->block)
            for (uint32_t k = 0; k < GOB_WIDTH / PIECE; k++) put(tiled + PIECE_AT[k], plain + i + k * PIECE, PIECE, to_linear);
    }
}

// Whole GOBs into the storage, one after the other. By rows the four pieces that share a cache line would be written in two
// turns with a whole row between them, and memory the GPU also uses is slow to write in turns.
static void write_gobs(const Level *l, uint8_t *slice, uint32_t x, uint32_t y, const uint8_t *plain, size_t pitch, uint32_t n, uint32_t rows) {
    for (uint32_t r = 0; r < rows; r += GOB_ROWS, plain += GOB_ROWS * pitch) {
        uint8_t *gob = slice + y_part(l, y + r) + x_part(l, x);
        for (uint32_t i = 0; i < n; i += GOB_WIDTH, gob += l->block)
            for (uint32_t line = 0; line < GOB_BYTES; line += 64) {     // two rows of 32 bytes each
                const uint8_t *from = plain + (line >> 6 & 3) * 2 * pitch + i + (line >> 8) * 32;
                memcpy(gob + line, from, PIECE), memcpy(gob + line + 0x10, from + pitch, PIECE);
                memcpy(gob + line + 0x20, from + PIECE, PIECE), memcpy(gob + line + 0x30, from + pitch + PIECE, PIECE);
            }
    }
}

typedef struct { uint32_t x, y, z, bytes, rows; } Box;
static void copy_box(const Level *l, const Box *b, uint8_t *storage, uint8_t *plain, size_t pitch, int to_linear, int by_gobs) {
    uint8_t *slice = storage + z_part(l, b->z);
    if (l->stride) {
        for (uint32_t r = 0; r < b->rows; r++) put(storage + (size_t)(b->y + r) * l->stride + b->x, plain + r * pitch, b->bytes, to_linear);
    } else if (by_gobs && !to_linear && !((b->x | b->bytes) % GOB_WIDTH) && !((b->y | b->rows) % GOB_ROWS)) {
        write_gobs(l, slice, b->x, b->y, plain, pitch, b->bytes, b->rows);
    } else if (to_linear) {         // twice, so that the compiler makes two loops without the question in them
        for (uint32_t r = 0; r < b->rows; r++) copy_row(l, slice + y_part(l, b->y + r), b->x, plain + r * pitch, b->bytes, 1);
    } else {
        for (uint32_t r = 0; r < b->rows; r++) copy_row(l, slice + y_part(l, b->y + r), b->x, plain + r * pitch, b->bytes, 0);
    }
}

static void copy_level(const Level *l, uint8_t *storage, uint8_t *plain, size_t pitch, int to_linear) {
    for (uint32_t z = 0; z < l->slices; z++)
        copy_box(l, &(Box){0, 0, z, l->row_bytes, l->rows}, storage, plain + z * pitch * l->rows, pitch, to_linear, 0);
}

void tex_bl_copy(uint8_t *bl, uint8_t *lin, size_t pitch, uint32_t row_bytes, uint32_t rows, uint32_t slices,
                 unsigned th, unsigned td, int to_linear) {
    Level l = {.row_bytes = row_bytes, .rows = rows, .slices = slices, .th = th, .td = td};
    tile(&l);
    copy_level(&l, bl, lin, pitch, to_linear);
}

static int whole_level(const nvn_texdesc *d, unsigned level, unsigned layer, uint8_t *storage, uint8_t *plain, size_t pitch, int to_linear) {
    Level l;
    if (!level_of(d, level, layer, &l, &(uint32_t){0}) || pitch < l.row_bytes) return -1;
    copy_level(&l, storage + l.base, plain, pitch, to_linear);
    return 0;
}

int nvn_deswizzle(const nvn_texdesc *d, unsigned level, unsigned layer, const void *src, void *dst, size_t pitch) {
    return whole_level(d, level, layer, (uint8_t *)src, dst, pitch, 1);
}

int nvn_swizzle(const nvn_texdesc *d, unsigned level, unsigned layer, const void *src, size_t pitch, void *dst) {
    return whole_level(d, level, layer, dst, (uint8_t *)src, pitch, 0);
}

int nvn_texels_box(const nvn_texdesc *d, unsigned level, unsigned layer, uint32_t x, uint32_t y, uint32_t z, uint32_t wb,
                   uint32_t h, void *storage, void *rows, size_t pitch, int to_linear, int by_gobs) {
    Level l;
    if (!level_of(d, level, layer, &l, &(uint32_t){0})) return -1;
    if ((uint64_t)x + wb > l.row_bytes || (uint64_t)y + h > l.rows || z >= l.slices) return -1;
    copy_box(&l, &(Box){x, y, z, wb, h}, (uint8_t *)storage + l.base, rows, pitch, to_linear, by_gobs);
    return 0;
}
