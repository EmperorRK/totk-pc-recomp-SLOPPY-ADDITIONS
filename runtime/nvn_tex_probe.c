// totk.exe --probe-nvn-tex: the storage layout of textures (nvn_tex.c), in the finished program.
//
// Sizes worked out by hand from the hardware's tile rules, with the arithmetic beside each.
// Then, for every format and many shapes, facts any layout must have, whatever its numbers. And where the hardware's
// address rule puts the last byte of each level: inside the level, and in its last tile.
#include <stdio.h>

#include "host.h"
#include "nvn_tex.h"

static int cases, failed;
static void expect(int ok, const char *what, const nvn_texdesc *d, uint64_t got, uint64_t want) {
    cases++;
    if (ok || failed++ >= 10) return;
    printf("probe-nvn-tex: FAIL %s: target %d format %#x flags %#x samples %d, %ux%ux%u, %u levels: got %llu, expected %llu\n", what,
           d->target, d->format, d->flags, d->samples, d->width, d->height, d->depth, d->levels, (unsigned long long)got,
           (unsigned long long)want);
}

enum { R8 = 0x01, RGBA8 = NVN_FORMAT_RGBA8, BC1 = 0x41, ASTC_8X8 = 0x80 };
#define TEX(t, f, w, h, d_, l, ...) \
    {.target = NVN_TEXTURE_TARGET_##t, .format = f, .width = w, .height = h, .depth = d_, .levels = l, __VA_ARGS__}

static void by_hand(void) {
    static const struct { nvn_texdesc d; uint64_t size; unsigned h, deep; uint32_t align; } known[] = {
        // 64 x 4 bytes: 4 columns of 64. 64 rows: 8 pieces of 8 rows, and one and a half times that allows a tile of 8.
        {TEX(2D, RGBA8, 64, 64, 1, 1), 4 * 8 * 512, 3, 0, 512},
        // 6 pieces: 9 with the half on top, so again a tile of 8, which is not full
        {TEX(2D, RGBA8, 64, 48, 1, 1), 4 * 8 * 512, 3, 0, 512},
        // 64 x 64, then 2 columns by 4 pieces, 1 by 2, 1 by 1, and one piece for each of the three levels below 8 x 8
        {TEX(2D, RGBA8, 64, 64, 1, 7), (32 + 8 + 2 + 1 + 3) * 512, 3, 0, 512},
        // 64 x 64 blocks of 8 bytes: 8 columns, 8 pieces
        {TEX(2D, BC1, 256, 256, 1, 1), 8 * 8 * 512, 3, 0, 512},
        // 100 bytes: 2 columns. 10 rows: 2 pieces, but 15 rows hold only one whole piece
        {TEX(2D, R8, 100, 10, 1, 1), 2 * 2 * 512, 0, 0, 512},
        // 8 x 8 blocks of 16 bytes: 2 columns, 1 piece
        {TEX(2D, ASTC_8X8, 64, 64, 1, 1), 2 * 512, 0, 0, 512},
        // three and six times one layer
        {TEX(2D_ARRAY, RGBA8, 64, 64, 3, 1), 3 * 4 * 8 * 512, 3, 0, 512},
        {TEX(CUBEMAP, RGBA8, 32, 32, 1, 1), 6 * 2 * 4 * 512, 2, 0, 512},
        // 16 slices in one tile of 16; 1 column, 2 pieces, since a 3D texture stacks slices only
        {TEX(3D, RGBA8, 16, 16, 16, 1), 2 * 16 * 512, 0, 4, 512},
        // two samples side by side, 64 x 32; four as 2 x 2 and eight as 4 x 2, both 64 x 64
        {TEX(2D_MULTISAMPLE, RGBA8, 32, 32, 1, 1, .samples = 2), 4 * 4 * 512, 2, 0, 512},
        {TEX(2D_MULTISAMPLE, RGBA8, 16, 32, 1, 1, .samples = 8), 4 * 8 * 512, 3, 0, 512},
        {TEX(2D_MULTISAMPLE, RGBA8, 32, 32, 1, 1, .samples = 4), 4 * 8 * 512, 3, 0, 512},
        // the tile a packaged texture brings along (a byte, kept plus one) wins over the choice
        // 9 pieces in tiles of 4 are 12, in the chosen tiles of 8 they would be 16
        {TEX(2D, RGBA8, 64, 72, 1, 1), 4 * 16 * 512, 3, 0, 512},
        {TEX(2D, RGBA8, 64, 72, 1, 1, .pkg_block_h = 1 + 2), 4 * 12 * 512, 2, 0, 512},
        // rows: 160 bytes are a multiple of 32, not of 128
        {TEX(2D, RGBA8, 40, 4, 1, 1, .flags = NVN_TEXTURE_FLAGS_LINEAR), 160 * 4, 0, 0, 32},
        {TEX(2D, RGBA8, 40, 4, 1, 1, .flags = NVN_TEXTURE_FLAGS_LINEAR_RENDER_TARGET), 256 * 4, 0, 0, 128},
        {TEX(2D, RGBA8, 40, 4, 1, 1, .flags = NVN_TEXTURE_FLAGS_LINEAR, .stride = 192), 192 * 4, 0, 0, 32},
        {TEX(BUFFER, RGBA8, 1000, 1, 1, 1), 4000, 0, 0, 4},
    };
    for (size_t i = 0; i < sizeof known / sizeof *known; i++) {
        nvn_texlayout l;
        nvn_tex_layout(&known[i].d, &l);
        expect(l.size == known[i].size, "size", &known[i].d, l.size, known[i].size);
        expect(l.tileH == known[i].h, "tile height", &known[i].d, l.tileH, known[i].h);
        expect(l.tileD == known[i].deep, "tile depth", &known[i].d, l.tileD, known[i].deep);
        expect(l.align == known[i].align, "alignment", &known[i].d, l.align, known[i].align);
    }
    // Lower levels take the smallest tile that covers them: 6, 3, 2 and 1 pieces.
    static const nvn_texdesc shrinking = TEX(2D, RGBA8, 64, 48, 1, 4);
    static const unsigned tiles[] = {3, 2, 1, 0};
    for (unsigned level = 0; level < 4; level++) {
        unsigned h, k;
        nvn_tex_level_tiles(&shrinking, level, &h, &k);
        expect(h == tiles[level] && !k, "tile of a level", &shrinking, h, tiles[level]);
    }
}

// The offset of the last byte of a level: x in bytes and y in rows of blocks, slice z, in tiles of 2^h pieces by 2^k
// slices. Within a piece the hardware interleaves the low bits; its last byte is the last byte of the last block.
static uint64_t last_byte(uint32_t row_bytes, uint32_t rows, uint32_t slices, unsigned h, unsigned k) {
    uint32_t columns = (row_bytes + 63) / 64, x = (row_bytes - 1) / 64, y = (rows - 1) / 8, z = slices - 1;
    uint32_t down = ((rows + 7) / 8 + (1u << h) - 1) >> h;
    uint64_t tile = 512ull << (h + k), at = ((uint64_t)(z >> k) * down + (y >> h)) * columns + x;
    return at * tile + ((uint64_t)(z & ((1u << k) - 1)) << h) * 512 + (uint64_t)(y & ((1u << h) - 1)) * 512 + 511;
}

static void any_shape(const nvn_texdesc *d) {
    nvn_texlayout l;
    nvn_tex_layout(d, &l);
    int bw, bh, bytes = nvn_fmt_bpb(d->format, &bw, &bh);
    expect(l.bpb == (uint32_t)bytes && l.size == l.layer_size * l.layers, "whole and layers", d, l.size, l.layer_size * l.layers);
    expect(l.size % l.align == 0, "size in units of the alignment", d, l.size % l.align, 0);
    uint64_t end = 0;
    for (unsigned level = 0; level < d->levels; level++) {
        unsigned h, k;
        nvn_tex_level_tiles(d, level, &h, &k);
        uint64_t at = nvn_tex_level_offset(d, level), next = nvn_tex_level_offset(d, level + 1);
        expect(at == end && next > at, "levels follow each other", d, at, end);
        end = next;
        uint32_t w = d->width >> level, t = d->height >> level, z = d->target == NVN_TEXTURE_TARGET_3D ? d->depth >> level : 1;
        if (!w) w = 1;
        if (!t) t = 1;
        if (!z) z = 1;
        uint64_t last = last_byte((w + (uint32_t)bw - 1) / (uint32_t)bw * (uint32_t)bytes, (t + (uint32_t)bh - 1) / (uint32_t)bh, z, h, k);
        expect(last < next - at, "the last block lies in its level", d, last, next - at);
        expect(next - at - last <= 512ull << (h + k), "no unused tile behind the last block", d, next - at - last, 512ull << (h + k));
    }
    expect(l.layer_size >= end, "a layer holds its levels", d, l.layer_size, end);
}

int probe_nvn_tex(void) {
    by_hand();
    for (int format = 1; format < 0xa0; format++) {
        if (!nvn_fmt_bpb(format, NULL, NULL)) continue;
        for (uint32_t i = 0; i < 400; i++) {     // sizes spread by two multipliers without common factors
            uint32_t w = 1 + i * 37 % 500, h = 1 + i * 91 % 700, levels = 1 + i % 8;
            static const int targets[] = {NVN_TEXTURE_TARGET_2D, NVN_TEXTURE_TARGET_2D_ARRAY, NVN_TEXTURE_TARGET_3D, NVN_TEXTURE_TARGET_CUBEMAP};
            any_shape(&(nvn_texdesc){.target = targets[i % 4], .format = format, .width = w, .height = h, .depth = 1 + i % 23, .levels = levels});
        }
    }
    if (failed) printf("probe-nvn-tex: FAILED, %d of %d checks\n", failed, cases);
    else printf("probe-nvn-tex: passed (%d checks)\n", cases);
    return failed != 0;
}
