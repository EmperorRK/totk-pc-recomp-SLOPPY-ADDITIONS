// Runs runtime/tex_deswizzle.c (with nvn_tex.c): where every byte of a level lies, told once more bit by bit and compared;
// whole levels and boxes of random textures both ways, with nothing touched beside them; and what is refused.
#include "tex.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) ((c) ? (void)0 : wrong(__LINE__, #c))
static int step;
static void wrong(int line, const char *what) { printf("line %d, step %d: %s\n", line, step, what), fflush(stdout), _Exit(1); }
static uint64_t seed = 88172645463325252ull;
static uint32_t rnd(uint32_t n) { seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17; return (uint32_t)(seed >> 20) % n; }
void rt_log(const char *f, ...) { (void)f; }
const char *cfg_get(const char *name) { (void)name; return NULL; }
void rt_fatal(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); puts(" (fatal)"); _Exit(2); }

// One GOB, one block, one level: counted out instead of computed
static uint64_t place(uint32_t x, uint32_t y, uint32_t z, uint32_t row_bytes, uint32_t rows, unsigned th, unsigned td) {
    uint64_t at = (x & 15) | (y & 1) << 4 | (x >> 4 & 1) << 5 | (y >> 1 & 3) << 6 | (x >> 5 & 1) << 8;
    uint64_t gobs = 1ull << (th + td), across = 0, down = 0, blocks = 0;
    for (uint32_t w = 0; w < row_bytes; w += 64) across++;
    for (uint32_t h = 0; h < rows; h += 8u << th) down++;
    for (uint32_t s = 1u << td; s <= z; s += 1u << td) blocks += across * down;
    for (uint32_t s = 8u << th; s <= y; s += 8u << th) blocks += across;
    blocks += x >> 6;
    uint64_t in_block = (y >> 3 & ((1u << th) - 1)) + ((uint64_t)(z & ((1u << td) - 1)) << th);
    return (blocks * gobs + in_block) * 512 + at;
}

enum { ROOM = 1 << 23 };
static uint8_t storage[ROOM + 64], before[ROOM + 64], plain[ROOM + 64], plain_before[ROOM + 64];
static const int FORMATS[] = {1, 0x25, 0x42, 0x44, 0x7e, 0x29, 0x2e};     // 1 byte, colours, BC1, BC3, ASTC 8x5

static nvn_texdesc texture(void) {
    static const int KIND[] = {0, 1, 1, 1, 2, 2, 3, 4, 7, 8, 5, 10};
    nvn_texdesc d;
    memset(&d, 0, sizeof d);
    d.target = KIND[rnd(12)], d.format = FORMATS[rnd(7)];
    d.width = 1 + (int)rnd(rnd(3) ? 70 : 400), d.height = 1 + (int)rnd(rnd(3) ? 70 : 300), d.depth = 1 + (int)rnd(9);
    if (d.target != 2 && d.target != 3 && d.target != 4 && d.target != 8) d.depth = 1;
    if (d.target == 8) d.depth = 6, d.height = d.width;
    d.levels = 1 + (int)rnd(4);
    if (!rnd(12)) d.samples = 4;
    if (!rnd(5)) d.flags = rnd(2) ? NVN_TEXTURE_FLAGS_LINEAR : NVN_TEXTURE_FLAGS_LINEAR_RENDER_TARGET, d.levels = 1;
    else if (!rnd(3)) d.pkg_block_h = 1 + (int)(rnd(4) | rnd(3) << 4);     // the tiles a packaged texture names
    if (d.flags && !rnd(3)) d.stride = 32 * (1 + (int)rnd(40));             // may be too short for a row
    if (!rnd(60)) d.format = 0;
    return d;
}

int main(void) {
    uint64_t bytes = 0;
    int taken = 0, refused = 0, boxes = 0, by_gobs = 0;
    for (step = 1; step <= 14000; step++) {
        nvn_texdesc d = texture();
        unsigned level = rnd(4) ? rnd((uint32_t)d.levels) : rnd(5), layer = rnd(3) ? 0 : rnd(3), th = 0, td = 0;
        uint32_t row_bytes = 0, rows = 0, slices = 1, bpb = 0, stride = 0;
        uint64_t base = 0;
        int linear = nvn_tex_is_linear(&d), bw, bh;
        int texel = nvn_fmt_bpb(d.format, &bw, &bh), known = texel != 0;
        nvn_texlayout whole;
        nvn_tex_layout(&d, &whole);
        int good = nvn_deswizzle_geom(&d, level, layer, &row_bytes, &rows, &slices, &base, &th, &td, &bpb) == 0;
        CHECK(!good || (known && !linear && d.samples <= 1 && d.target != 5 && d.target != 10 && level < (unsigned)d.levels && layer < whole.layers));
        CHECK(good || !known || linear || d.samples > 1 || d.target == 5 || d.target == 10 || level >= (unsigned)d.levels || layer >= whole.layers);
        if (linear) {
            good = known && !level && !layer && d.samples <= 1 && (d.target == 0 || d.target == 1 || d.target == 7);
            row_bytes = (uint32_t)((d.width + bw - 1) / (bw ? bw : 1) * texel), rows = d.target ? (uint32_t)((d.height + bh - 1) / (bh ? bh : 1)) : 1;
            stride = nvn_tex_linear_stride(&d), good = good && stride >= row_bytes, slices = 1;
        } else if (good) {
            uint32_t w = (uint32_t)d.width >> level, h = (uint32_t)d.height >> level, deep = (uint32_t)d.depth >> level;
            CHECK(bpb == (uint32_t)texel && row_bytes == ((w ? w : 1) + (uint32_t)bw - 1) / (uint32_t)bw * bpb);
            CHECK(rows == (d.target == 0 || d.target == 3 ? 1 : ((h ? h : 1) + (uint32_t)bh - 1) / (uint32_t)bh) && slices == (d.target == 2 && deep ? deep : 1));
            CHECK(base == layer * whole.layer_size + nvn_tex_level_offset(&d, level));
        }
        size_t pitch = row_bytes + rnd(3) * rnd(40);
        if (good && ((uint64_t)pitch * rows * slices > ROOM || whole.size > ROOM)) continue;
        size_t size = (size_t)whole.size > (size_t)stride * rows ? (size_t)whole.size : (size_t)stride * rows;
        if (size > ROOM) continue;
        for (size_t i = 0; i < size; i += 8) { uint64_t v = seed * (i + 1); memcpy(storage + i, &v, 8); }
        size_t out = good ? pitch * rows * slices : 64;
        memset(plain, 0xa5, out + 64), memcpy(before, storage, size);
        CHECK(nvn_deswizzle(&d, level, layer, storage, plain, pitch) == (good ? 0 : -1));
        if (!good) {
            refused++;
            CHECK(nvn_swizzle(&d, level, layer, plain, pitch, storage) == -1 && nvn_texels_box(&d, level, layer, 0, 0, 0, 1, 1, storage, plain, 64, 1, 0) == -1);
            CHECK(!memcmp(storage, before, size) && plain[0] == 0xa5);
            continue;
        }
        taken++;
        if (row_bytes) CHECK(nvn_deswizzle(&d, level, layer, storage, plain, row_bytes - 1) == -1 && nvn_swizzle(&d, level, layer, plain, row_bytes - 1, storage) == -1);
#define AT(x, y, z) (linear ? (uint64_t)(y) * stride + (x) : base + place(x, y, z, row_bytes, rows, th, td))
        for (uint32_t z = 0; z < slices; z++)
            for (uint32_t y = 0; y < rows; y++)
                for (uint32_t x = 0; x < pitch; x++) {
                    uint8_t is = plain[((size_t)z * rows + y) * pitch + x];
                    CHECK(is == (x < row_bytes ? storage[AT(x, y, z)] : 0xa5));
                    if (!linear && !(x * 7 + y) % 64) CHECK(nvn_bl_offset(x, y, z, row_bytes, rows, th, td) == place(x, y, z, row_bytes, rows, th, td));
                }
        // There and back: other bytes, and only the level's own may change
        for (size_t i = 0; i < out; i++) plain[i] = (uint8_t)(plain[i] * 31 + 7);
        CHECK(!nvn_swizzle(&d, level, layer, plain, pitch, storage));
        static uint8_t is_level[ROOM + 64];
        memset(is_level, 0, size);
        for (uint32_t z = 0; z < slices; z++)
            for (uint32_t y = 0; y < rows; y++)
                for (uint32_t x = 0; x < row_bytes; x++) is_level[AT(x, y, z)] = 1, CHECK(storage[AT(x, y, z)] == plain[((size_t)z * rows + y) * pitch + x]);
        for (size_t i = 0; i < size; i++) CHECK(is_level[i] || storage[i] == before[i]);
        bytes += out;
        for (int k = 0; k < 3; k++, boxes++) {
            int whole_gobs = !rnd(2), to_linear = (int)rnd(2);
            uint32_t x = rnd(row_bytes), y = rnd(rows), z = rnd(slices), wb = 1 + rnd(row_bytes - x), h = 1 + rnd(rows - y);
            if (whole_gobs && rnd(3)) {      // three of the four on tile borders: not by whole tiles
                int odd = (int)rnd(4);
                if (odd != 0 || x + 64 > row_bytes) x &= ~63u;
                if (odd != 1) y &= ~7u;
                wb = row_bytes - x, h = rows - y;
                if (odd != 2 && wb >= 64) wb &= ~63u;
                if (odd != 3 && h >= 8) h &= ~7u;
            } else if (whole_gobs) x &= ~63u, y &= ~7u, wb = (row_bytes - x) & ~63u, h = (rows - y) & ~7u, by_gobs += wb && h && !to_linear && !linear;
            size_t p = wb + rnd(2) * 16;
            CHECK(nvn_texels_box(&d, level, layer, row_bytes, 0, 0, 1, 1, storage, plain, p, 1, 1) == -1 && nvn_texels_box(&d, level, layer, 0, rows, 0, 1, 1, storage, plain, p, 1, 1) == -1);
            CHECK(nvn_texels_box(&d, level, layer, 0, 0, slices, 1, 1, storage, plain, p, 1, 1) == -1 && nvn_texels_box(&d, level, layer, x, y, z, UINT32_MAX, 1, storage, plain, p, 1, 1) == -1);
            for (size_t i = 0; i < p * h + 64; i++) plain[i] = (uint8_t)rnd(256);
            memcpy(before, storage, size), memcpy(plain_before, plain, p * h + 64);
            CHECK(!nvn_texels_box(&d, level, layer, x, y, z, wb, h, storage, plain, p, to_linear, (int)rnd(3) > 0));
            memset(is_level, 0, size);
            for (uint32_t r = 0; r < h; r++)
                for (uint32_t i = 0; i < p; i++) {
                    if (i >= wb) { CHECK(plain[r * p + i] == plain_before[r * p + i]); continue; }
                    is_level[AT(x + i, y + r, z)] = 1;
                    CHECK(plain[r * p + i] == storage[AT(x + i, y + r, z)] && plain[r * p + i] == (to_linear ? before[AT(x + i, y + r, z)] : plain_before[r * p + i]));
                }
            for (size_t i = 0; i < size; i++) CHECK(is_level[i] || storage[i] == before[i]);
        }
    }
    printf("untile: %d textures there and back (%.0f MB), %d refused, %d boxes, %d of them by whole tiles\n", taken, (double)bytes / 1e6, refused, boxes, by_gobs);
    CHECK(taken > 5000 && refused > 1000 && by_gobs > 200);
    return 0;
}
