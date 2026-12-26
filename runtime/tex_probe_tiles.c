// The part of --probe-vkmem that needs no GPU: the copies between a texture's tiles and plain rows (tex_deswizzle.c) and the
// CPU's ASTC decoder (tex_astc.c, tex_astc_mt.c).
//
// The copies are held against probe_tile, which goes the other way about it: it takes every byte of the storage and reads its
// column, row and slice off the bits of its address. Nothing of the code under test is in it.
#include "tex_probe.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "probe_vk.h"
#include "tex.h"

enum { EMPTY = 0xee };   // storage no texel lies on, which nothing may touch

static uint32_t pieces(uint32_t n, uint32_t of) { return (n + of - 1) / of; }

static uint64_t tiled_size(const ProbeLevel *l) {
    return (uint64_t)pieces(l->row, 64) * pieces(l->rows, 8u << l->high) * pieces(l->slices, 1u << l->deep) << (9 + l->high + l->deep);
}

int probe_level(const nvn_texdesc *d, unsigned level, unsigned layer, ProbeLevel *o) {
    if (nvn_deswizzle_geom(d, level, layer, &o->row, &o->rows, &o->slices, &o->base, &o->high, &o->deep, &o->texel)) return 0;
    o->size = tiled_size(o);
    return 1;
}

void probe_tile(const uint8_t *rows, uint8_t *tiles, const ProbeLevel *l) {
    static const char from[] = "xxxxyxyyx";   // which coordinate the address bits 0 to 8 belong to, lowest bits first
    uint32_t across = pieces(l->row, 64), down = pieces(l->rows, 8u << l->high);
    for (uint64_t at = 0; at < l->size; at++) {
        uint32_t x = 0, y = 0, xbit = 0, ybit = 0, high = at >> 9, z = high >> l->high & ((1u << l->deep) - 1);
        for (int bit = 0; bit < 9; bit++) {
            if (from[bit] == 'x') x |= (at >> bit & 1) << xbit++;
            else y |= (at >> bit & 1) << ybit++;
        }
        uint32_t tile = high >> (l->high + l->deep);
        y += 8 * (high & ((1u << l->high) - 1));
        x += tile % across * 64, y += tile / across % down * (8u << l->high), z += tile / across / down << l->deep;
        if (x < l->row && y < l->rows && z < l->slices) tiles[at] = rows[((uint64_t)z * l->rows + y) * l->row + x];
    }
}

// ---- whole levels
static int copy_loop(uint32_t texel, uint32_t columns, uint32_t rows, uint32_t slices, unsigned high, unsigned deep) {
    ProbeLevel l = {columns * texel, rows, slices, texel, 0, 0, high, deep};
    l.size = tiled_size(&l);
    size_t n = (size_t)l.row * rows * slices;
    uint8_t *plain = malloc(n), *back = calloc(1, n), *want = malloc(l.size), *got = malloc(l.size);
    probe_noise(plain, n);
    memset(want, EMPTY, l.size), memset(got, EMPTY, l.size);
    probe_tile(plain, want, &l);
    tex_bl_copy(got, plain, l.row, l.row, rows, slices, high, deep, 0);
    tex_bl_copy(want, back, l.row, l.row, rows, slices, high, deep, 1);
    int in = !memcmp(want, got, l.size), out = !memcmp(plain, back, n);
    free(plain), free(back), free(want), free(got);
    EXPECT(in, "copy into tiles: %ux%ux%u, %u bytes a texel, tiles of %u by %u: not where the address bits say", columns, rows, slices,
           texel, 1u << high, 1u << deep);
    EXPECT(out, "copy out of tiles: %ux%ux%u, %u bytes a texel, tiles of %u by %u: not the texels stored", columns, rows, slices, texel,
           1u << high, 1u << deep);
    return 1;
}

static int copy_loops(void) {
    // one texel, one row of several tiles, a part of a tile at the right and at the bottom, more tiles both ways
    static const uint32_t shapes[][3] = {{1, 1, 1}, {70, 9, 1}, {37, 61, 1}, {33, 130, 1}, {23, 19, 5}, {9, 40, 8}};
    for (unsigned s = 0; s < sizeof shapes / sizeof *shapes; s++)
        for (uint32_t texel = 1; texel <= 16; texel *= 2)
            for (unsigned high = 0; high <= 5; high++)
                for (unsigned deep = 0; deep <= (shapes[s][2] > 1 ? 3 : 0); deep++)
                    if (!copy_loop(texel, shapes[s][0], shapes[s][1], shapes[s][2], high, deep)) return 0;
    return 1;
}

// ---- textures: whole levels with room beside the rows, and boxes of a level
typedef struct { const nvn_texdesc *d; unsigned level, layer; ProbeLevel l; uint64_t size; uint8_t *storage, *want, *rows; } Case;

static int same_storage(const Case *c, const char *what) {
    EXPECT(!memcmp(c->storage, c->want, c->size), "%s: format %#x target %d level %u layer %u: the storage is not as it should be", what,
           c->d->format, c->d->target, c->level, c->layer);
    return 1;
}

static int whole_level(Case *c) {
    const ProbeLevel *l = &c->l;
    size_t pitch = l->row + 16, n = pitch * l->rows * l->slices;
    uint8_t *wide = malloc(n);
    memset(wide, EMPTY, n);
    int right = !nvn_deswizzle(c->d, c->level, c->layer, c->storage, wide, pitch);
    for (size_t r = 0; r < (size_t)l->rows * l->slices; r++) {
        right &= !memcmp(wide + r * pitch, c->rows + r * l->row, l->row);
        for (int i = 0; i < 16; i++) right &= wide[r * pitch + l->row + i] == EMPTY;
        probe_noise(c->rows + r * l->row, l->row);
        memcpy(wide + r * pitch, c->rows + r * l->row, l->row);
    }
    probe_tile(c->rows, c->want + l->base, l);
    int stored = !nvn_swizzle(c->d, c->level, c->layer, wide, pitch, c->storage);
    free(wide);
    EXPECT(right, "nvn_deswizzle: format %#x target %d level %u layer %u: other texels", c->d->format, c->d->target, c->level, c->layer);
    EXPECT(stored, "nvn_swizzle refuses format %#x target %d level %u layer %u", c->d->format, c->d->target, c->level, c->layer);
    return same_storage(c, "nvn_swizzle");
}

static int one_box(Case *c, int whole, int fast) {
    const ProbeLevel *l = &c->l;
    uint32_t columns = l->row / l->texel, x = whole ? 0 : probe_below(columns), y = whole ? 0 : probe_below(l->rows), z = probe_below(l->slices);
    uint32_t w = whole ? columns : 1 + probe_below(columns - x), h = whole ? l->rows : 1 + probe_below(l->rows - y);
    size_t bytes = (size_t)w * l->texel, pitch = bytes + 8;
    uint8_t *box = malloc(pitch * h);
#define BOX_AT(r) (c->rows + (((size_t)z * l->rows + y + (r)) * columns + x) * l->texel)
    memset(box, EMPTY, pitch * h);
    int right = !nvn_texels_box(c->d, c->level, c->layer, x * l->texel, y, z, bytes, h, c->storage, box, pitch, 1, 0);
    for (uint32_t r = 0; r < h; r++) {
        right &= !memcmp(box + r * pitch, BOX_AT(r), bytes);
        for (int i = 0; i < 8; i++) right &= box[r * pitch + bytes + i] == EMPTY;
        probe_noise(BOX_AT(r), bytes);
        memcpy(box + r * pitch, BOX_AT(r), bytes);
    }
    probe_tile(c->rows, c->want + l->base, l);
    int stored = !nvn_texels_box(c->d, c->level, c->layer, x * l->texel, y, z, bytes, h, c->storage, box, pitch, 0, fast);
    free(box);
    EXPECT(right && stored, "nvn_texels_box: format %#x target %d level %u layer %u, box %u,%u,%u of %ux%u: %s", c->d->format,
           c->d->target, c->level, c->layer, x, y, z, w, h, right ? "not written" : "other texels");
    return same_storage(c, "nvn_texels_box");
}

static int one_level(const nvn_texdesc *d, unsigned level, unsigned layer) {
    Case c = {d, level, layer};
    nvn_texlayout whole;
    nvn_tex_layout(d, &whole);
    EXPECT(probe_level(d, level, layer, &c.l) && c.l.base + c.l.size <= whole.size, "format %#x target %d level %u layer %u: no place in %llu bytes",
           d->format, d->target, level, layer, (unsigned long long)whole.size);
    uint32_t slices = d->target == NVN_TEXTURE_TARGET_3D && d->depth >> level ? d->depth >> level : 1;
    EXPECT(c.l.slices == slices, "format %#x target %d level %u has %u slices, not %u", d->format, d->target, level, c.l.slices, slices);
    c.size = whole.size, c.storage = malloc(c.size), c.want = malloc(c.size), c.rows = malloc((size_t)c.l.row * c.l.rows * c.l.slices);
    probe_noise(c.rows, (size_t)c.l.row * c.l.rows * c.l.slices), probe_noise(c.want, c.size);   // the other levels are not to be touched
    probe_tile(c.rows, c.want + c.l.base, &c.l);
    memcpy(c.storage, c.want, c.size);
    int right = whole_level(&c);
    for (int i = 0; i < 10 && right; i++) right = one_box(&c, i >= 8, i & 1);
    free(c.storage), free(c.want), free(c.rows);
    return right;
}

static int format_with(int bytes, int width, int height) {
    for (int f = 1; f < 0x200; f++) {
        int w, h;
        if (nvn_fmt_bpb(f, &w, &h) == bytes && w == width && h == height) return f;
    }
    return 0;
}

static int textures(void) {
    static const int kinds[][3] = {{1, 1, 1}, {4, 1, 1}, {8, 1, 1}, {16, 1, 1}, {8, 4, 4}, {16, 4, 4}, {16, 8, 5}};
    for (unsigned k = 0; k < sizeof kinds / sizeof *kinds; k++) {
        int f = format_with(kinds[k][0], kinds[k][1], kinds[k][2]);
        EXPECT(f, "no format has %d bytes for %dx%d texels", kinds[k][0], kinds[k][1], kinds[k][2]);
        const nvn_texdesc t[] = {
            {.target = NVN_TEXTURE_TARGET_2D, .format = f, .width = 300, .height = 170, .depth = 1, .levels = 4},
            {.target = NVN_TEXTURE_TARGET_2D_ARRAY, .format = f, .width = 96, .height = 80, .depth = 3, .levels = 2},
            {.target = NVN_TEXTURE_TARGET_3D, .format = f, .width = 72, .height = 40, .depth = 5, .levels = 2}};
        for (int i = 0; i < 3; i++)
            for (int level = 0; level < t[i].levels; level++)
                if (!one_level(&t[i], level, i == 1 ? 2 : 0)) return 0;
    }
    return 1;
}

// Textures without tiles: rows a stride apart, and only level 0 of one layer. The bytes between them stay
static int without_tiles(void) {
    enum { W = 50, H = 30, ROW = W * 4, STRIDE = 256, WIDE = ROW + 16, X = 7, Y = 11, BW = 20, BH = 9 };
    const nvn_texdesc d = {.target = NVN_TEXTURE_TARGET_2D, .flags = NVN_TEXTURE_FLAGS_LINEAR, .format = NVN_FORMAT_RGBA8, .width = W, .height = H,
                           .depth = 1, .levels = 1, .stride = STRIDE};
    uint8_t storage[STRIDE * H], want[STRIDE * H], rows[WIDE * H];
    probe_noise(want, sizeof want), memcpy(storage, want, sizeof want), memset(rows, EMPTY, sizeof rows);
    int read = !nvn_deswizzle(&d, 0, 0, storage, rows, WIDE);
    for (int y = 0; y < H; y++) {
        read &= !memcmp(rows + y * WIDE, want + y * STRIDE, ROW) && rows[y * WIDE + ROW] == EMPTY;
        probe_noise(rows + y * WIDE, ROW), memcpy(want + y * STRIDE, rows + y * WIDE, ROW);
    }
    int stored = !nvn_swizzle(&d, 0, 0, rows, WIDE, storage) && !memcmp(storage, want, sizeof want);
    memset(rows, EMPTY, sizeof rows);
    int box = !nvn_texels_box(&d, 0, 0, X * 4, Y, 0, BW * 4, BH, storage, rows, WIDE, 1, 0);
    for (int y = 0; y < BH; y++) {
        uint8_t *at = want + (Y + y) * STRIDE + X * 4;
        box &= !memcmp(rows + y * WIDE, at, BW * 4) && rows[y * WIDE + BW * 4] == EMPTY;
        probe_noise(rows + y * WIDE, BW * 4), memcpy(at, rows + y * WIDE, BW * 4);
    }
    box &= !nvn_texels_box(&d, 0, 0, X * 4, Y, 0, BW * 4, BH, storage, rows, WIDE, 0, 0) && !memcmp(storage, want, sizeof want);
    EXPECT(read && stored && box, "a texture without tiles: read %d, written %d, a box of it %d", read, stored, box);
    EXPECT(nvn_deswizzle(&d, 1, 0, storage, rows, WIDE) && nvn_texels_box(&d, 0, 0, X * 4, Y, 0, ROW, 1, storage, rows, WIDE, 1, 0),
           "a level that is not there, or a box over the edge, is copied");
    return 1;
}

int probe_tiles(void) { return copy_loops() && textures() && without_tiles(); }

// ---- ASTC on the CPU
static const uint8_t footprints[14][2] = {{4, 4}, {5, 4}, {5, 5}, {6, 5}, {6, 6}, {8, 5}, {8, 6}, {8, 8}, {10, 5}, {10, 6},
                                          {10, 8}, {10, 10}, {12, 10}, {12, 12}};

// A block of one colour: 16 bits a channel, of which the picture gets the upper 8
static void one_colour(uint8_t block[16], const uint8_t rgba[4], int hdr) {
    uint64_t low = 0xfffffffffffffdfcull | (hdr ? 0x200 : 0);
    memcpy(block, &low, 8);
    for (int c = 0; c < 4; c++) block[8 + 2 * c] = (uint8_t)probe_random(), block[9 + 2 * c] = rgba[c];
}

// 3 by 2 blocks of a colour each, the last column and row cut
static int colours(uint32_t bw, uint32_t bh, int srgb) {
    uint8_t blocks[6][16], rgba[6][4], out[36 * 24 * 4], one[12 * 12 * 4];
    uint32_t w = 3 * bw - 1, h = 2 * bh - 1;
    probe_noise(rgba, sizeof rgba);
    for (int i = 0; i < 6; i++) one_colour(blocks[i], rgba[i], 0);
    astc_decode_ldr(blocks[0], w, h, bw, bh, srgb, out);
    for (uint32_t y = 0; y < h; y++)
        for (uint32_t x = 0; x < w; x++)
            EXPECT(!memcmp(out + 4 * (y * w + x), rgba[y / bh * 3 + x / bw], 4), "astc %ux%u: a block of one colour has another at %u,%u",
                   bw, bh, x, y);
    one_colour(blocks[0], rgba[0], 1);
    EXPECT(!astc_decode_block(blocks[0], bw, bh, srgb, one) && !memcmp(one, "\xff\x00\xff\xff", 4),
           "astc %ux%u: an HDR block of one colour is taken for an LDR one", bw, bh);
    return 1;
}

// Any bits are a block, so this meets every mode there is, and the malformed ones
static int with_threads(uint32_t bw, uint32_t bh, unsigned *count) {
    uint32_t w = 1021, h = 517, n = pieces(w, bw) * pieces(h, bh);
    size_t size = (size_t)w * h * 4;
    uint8_t *blocks = malloc((size_t)n * 16), *alone = malloc(size), *many = malloc(size);
    probe_noise(blocks, (size_t)n * 16);
    int same = 1;
    for (int srgb = 0; srgb < 2; srgb++) {
        memset(alone, 1, size), memset(many, 2, size);
        astc_decode_ldr(blocks, w, h, bw, bh, srgb, alone);
        astc_decode_ldr_mt(blocks, w, h, bw, bh, srgb, many);
        same &= !memcmp(alone, many, size);
    }
    free(blocks), free(alone), free(many);
    *count += n;
    EXPECT(same, "astc %ux%u: several threads decode a picture to something else than one", bw, bh);
    return 1;
}

int probe_astc_cpu(unsigned *count) {
    for (int i = 0; i < 14; i++) {
        uint32_t bw = footprints[i][0], bh = footprints[i][1];
        if (!colours(bw, bh, 0) || !colours(bw, bh, 1) || !with_threads(bw, bh, count)) return 0;
        *count += 14;
    }
    return 1;
}
