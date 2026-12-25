// The storage layout of NVN textures.
//
// The GPU's smallest piece of a tiled texture is 64 bytes by 8 rows. Pieces are stacked 2^H high and 2^D slices deep into
// a tile, and a level is a grid of tiles, as many as cover it. Three rules give every number here:
//   the choice   H and D of level 0 come from the texture's height and depth, or from the texture's packaged layout;
//   shrinking    a level uses the smallest tile that still covers its height and depth, up to level 0's;
//   stacking     levels follow each other without gaps; layers start at a multiple of level 0's tile.
// nvn_tex_probe.c checks them in the finished program.
#include "nvn_tex.h"

#include <string.h>

#include "cfg.h"

enum { PIECE_BYTES = 512, PIECE_WIDTH = 64, PIECE_ROWS = 8, MAX_AUTO_SHIFT = 4 };

// ---- formats
typedef struct { uint8_t bytes, w, h; } Texel;   // one texel, or one compressed block of w x h texels

static Texel texel_of(int format) {
#define T(n) {n, 1, 1}
#define BC(n) {n, 4, 4}
    static const Texel table[] = {
        // one, two, three and four components of 8, 16 and 32 bits
        [0x01 ... 0x04] = T(1),  [0x05 ... 0x09] = T(2),  [0x0a ... 0x0c] = T(4),
        [0x0d ... 0x10] = T(2),  [0x11 ... 0x15] = T(4),  [0x16 ... 0x18] = T(8),
        [0x19 ... 0x1c] = T(3),  [0x1d ... 0x21] = T(6),  [0x22 ... 0x24] = T(12),
        [0x25 ... 0x28] = T(4),  [0x29 ... 0x2d] = T(8),  [0x2e ... 0x30] = T(16),
        // stencil 8; depth 16; depth 24, depth 32, depth 24 with stencil 8; depth 32 with stencil 8
        [0x31] = T(1), [0x32] = T(2), [0x33 ... 0x35] = T(4), [0x36] = T(8),
        // sRGB of four bytes; packed into 16 bits; packed into 32 bits
        [0x37 ... 0x38] = T(4), [0x39 ... 0x3c] = T(2), [0x3d ... 0x40] = T(4),
        // BC1 to BC3 linear, then sRGB; BC4, BC5, BC7 and BC6H
        [0x41 ... 0x42] = BC(8), [0x43 ... 0x44] = BC(16), [0x45 ... 0x46] = BC(8), [0x47 ... 0x48] = BC(16),
        [0x49 ... 0x4a] = BC(8), [0x4b ... 0x50] = BC(16),
        // integers a shader reads as floats, again by components and bits; then 10-10-10-2 the same way
        [0x51 ... 0x52] = T(1),  [0x53 ... 0x54] = T(2),  [0x55 ... 0x56] = T(4),
        [0x57 ... 0x58] = T(2),  [0x59 ... 0x5a] = T(4),  [0x5b ... 0x5c] = T(8),
        [0x5d ... 0x5e] = T(3),  [0x5f ... 0x60] = T(6),  [0x61 ... 0x62] = T(12),
        [0x63 ... 0x64] = T(4),  [0x65 ... 0x66] = T(8),  [0x67 ... 0x68] = T(16),
        [0x69 ... 0x6c] = T(4),
        // four components with an unused last one, of 8, 16 and 32 bits
        [0x6d ... 0x70] = T(4), [0x71 ... 0x75] = T(8), [0x76 ... 0x78] = T(16),
        // blue first: packed into 16 bits, then 8 bits each
        [0x95 ... 0x98] = T(2), [0x99 ... 0x9c] = T(4),
    };
#undef T
#undef BC
    enum { ASTC_FIRST = 0x79, ASTC_SIZES = 14, ASTC_END = ASTC_FIRST + 2 * ASTC_SIZES };   // linear, then sRGB
    static const uint8_t astc[ASTC_SIZES][2] = {{4, 4}, {5, 4}, {5, 5}, {6, 5}, {6, 6}, {8, 5}, {8, 6},
                                                {8, 8}, {10, 5}, {10, 6}, {10, 8}, {10, 10}, {12, 10}, {12, 12}};
    if (format >= ASTC_FIRST && format < ASTC_END) {
        const uint8_t *size = astc[(format - ASTC_FIRST) % ASTC_SIZES];
        return (Texel){16, size[0], size[1]};
    }
    if (format <= 0 || format >= (int)(sizeof table / sizeof *table)) return (Texel){0, 1, 1};
    return table[format];
}

int nvn_fmt_bpb(int format, int *bw, int *bh) {
    Texel t = texel_of(format);
    if (bw) *bw = t.w;
    if (bh) *bh = t.h;
    return t.bytes;
}

// ---- arithmetic
static uint32_t div_up(uint32_t a, uint32_t b) { return (a + b - 1) / b; }
static uint64_t align_up(uint64_t a, uint64_t to) { return (a + to - 1) & ~(to - 1); }
static unsigned log2_floor(uint32_t v) { return v ? 31u - (unsigned)__builtin_clz(v) : 0; }
static unsigned log2_ceil(uint32_t v) { return v > 1 ? 32u - (unsigned)__builtin_clz(v - 1) : 0; }
static unsigned least(unsigned a, unsigned b) { return a < b ? a : b; }
static uint32_t at_level(uint32_t size, unsigned level) { size >>= level; return size ? size : 1; }

// ---- a texture's shape, in what the tiles see: samples side by side, blocks instead of texels
typedef struct {
    Texel texel;
    uint32_t width, height, depth;   // level 0 in texels with samples counted; depth 1 unless 3D
    uint32_t plain_height;           // the height without samples: layers align by it
    uint32_t layers;
    int layered, flat;               // flat: one row high (1D)
} Shape;

static Shape shape_of(const nvn_texdesc *d) {
    Shape s = {.texel = texel_of(d->format), .width = d->width, .height = d->height, .depth = 1, .layers = 1};
    switch (d->target) {
    case NVN_TEXTURE_TARGET_1D: s.flat = 1; break;
    case NVN_TEXTURE_TARGET_1D_ARRAY: s.flat = s.layered = 1, s.layers = d->height; break;
    case NVN_TEXTURE_TARGET_3D: s.depth = d->depth ? d->depth : 1; break;
    case NVN_TEXTURE_TARGET_CUBEMAP: s.layered = 1, s.layers = 6; break;
    case NVN_TEXTURE_TARGET_2D_ARRAY:
    case NVN_TEXTURE_TARGET_2D_MULTISAMPLE_ARRAY:
    case NVN_TEXTURE_TARGET_CUBEMAP_ARRAY: s.layered = 1, s.layers = d->depth; break;   // cube arrays count faces
    default: break;
    }
    if (!s.layers) s.layers = 1;
    if (s.flat) s.height = 1;
    s.plain_height = s.height;
    // Samples lie in a grid: 2 side by side, 4 as 2 x 2, 8 as 4 x 2.
    unsigned bits = d->samples == 2 ? 1 : d->samples == 4 ? 2 : d->samples == 8 ? 3 : 0;
    s.width <<= (bits + 1) / 2;
    if (!s.flat) s.height <<= bits / 2;
    return s;
}

typedef struct { unsigned h, d; } Tile;          // log2 of pieces stacked and of slices

static uint32_t rows_at(const Shape *s, uint32_t height, unsigned level) {
    return s->flat ? 1 : div_up(at_level(height, level), s->texel.h);
}

static Tile tile_for(Tile most, uint32_t rows, uint32_t slices) {
    return (Tile){least(most.h, log2_ceil(div_up(rows, PIECE_ROWS))), least(most.d, log2_ceil(slices))};
}

static Tile tile_at(const Shape *s, Tile top, unsigned level) {
    return tile_for(top, rows_at(s, s->height, level), at_level(s->depth, level));
}

static uint64_t level_bytes(const Shape *s, Tile top, unsigned level) {
    Tile t = tile_at(s, top, level);
    uint32_t columns = div_up(div_up(at_level(s->width, level), s->texel.w) * s->texel.bytes, PIECE_WIDTH);
    uint32_t down = div_up(div_up(rows_at(s, s->height, level), PIECE_ROWS), 1u << t.h);
    uint32_t deep = div_up(at_level(s->depth, level), 1u << t.d);
    return (uint64_t)columns * down * deep * PIECE_BYTES << (t.h + t.d);
}

static uint64_t levels_bytes(const Shape *s, Tile top, unsigned levels) {
    uint64_t sum = 0;
    for (unsigned i = 0; i < levels; i++) sum += level_bytes(s, top, i);
    return sum;
}

static uint64_t layer_bytes(const Shape *s, Tile top, unsigned levels) {
    uint64_t n = levels_bytes(s, top, levels);
    if (!s->layered) return n;
    return align_up(n, (uint64_t)PIECE_BYTES << tile_for(top, rows_at(s, s->plain_height, 0), 1).h);
}

// ---- the choice of the tile
static int minimal_layout_on(void) {
    static int on = -1;                          // TOTK_MINIMAL_LAYOUT=0: live textures keep their layout, so read once
    int v = __atomic_load_n(&on, __ATOMIC_RELAXED);
    if (v < 0) {
        const char *s = cfg_get("TOTK_MINIMAL_LAYOUT");
        v = !s || strcmp(s, "0") != 0;
        __atomic_store_n(&on, v, __ATOMIC_RELAXED);
    }
    return v;
}

static Tile choose_tile(const nvn_texdesc *d, const Shape *s) {
    int is_3d = d->target == NVN_TEXTURE_TARGET_3D;
    if (d->pkg_block_h) {                        // a packaged texture says: height in the low half, depth in the high
        unsigned byte = (unsigned)(d->pkg_block_h - 1) & 0xff;
        return (Tile){s->flat ? 0 : byte & 15, is_3d ? byte >> 4 : 0};
    }
    // Room for one and a half times the size, rounded down at each step: a 40-row BC texture gets 4-piece tiles, not 8.
    Tile t = {0, 0};
    uint32_t rows = rows_at(s, s->height, 0);
    if (is_3d) t.d = least(MAX_AUTO_SHIFT, log2_floor(s->depth + s->depth / 2));
    else if (!s->flat) t.h = least(MAX_AUTO_SHIFT, log2_floor((rows + rows / 2) / PIECE_ROWS));
    // MINIMAL_LAYOUT asks for single pieces wherever they come out at another size than the tiles.
    if ((d->flags & NVN_TEXTURE_FLAGS_MINIMAL_LAYOUT) && minimal_layout_on()) {
        unsigned levels = d->levels ? d->levels : 1;
        if (layer_bytes(s, (Tile){0, 0}, levels) != layer_bytes(s, t, levels)) return (Tile){0, 0};
    }
    return t;
}

// ---- interface
static uint32_t linear_align(const nvn_texdesc *d) { return d->flags & NVN_TEXTURE_FLAGS_LINEAR_RENDER_TARGET ? 128 : 32; }

uint32_t nvn_tex_linear_stride(const nvn_texdesc *d) {
    if (d->stride) return d->stride;
    Texel t = texel_of(d->format);
    return (uint32_t)align_up(div_up(d->width, t.w) * t.bytes, linear_align(d));
}

void nvn_tex_layout(const nvn_texdesc *d, nvn_texlayout *o) {
    Shape s = shape_of(d);
    *o = (nvn_texlayout){.align = PIECE_BYTES, .layers = s.layers, .bpb = s.texel.bytes};
    if (!s.texel.bytes) return;
    if (d->target == NVN_TEXTURE_TARGET_BUFFER) {
        o->size = o->layer_size = (uint64_t)s.texel.bytes * d->width;
        o->align = s.texel.bytes == 12 ? 4 : s.texel.bytes;   // three 32-bit components align as one
        return;
    }
    if (nvn_tex_is_linear(d)) {                  // the driver counts texel rows, for compressed formats too
        o->size = o->layer_size = (uint64_t)nvn_tex_linear_stride(d) * s.plain_height;
        o->align = linear_align(d);
        return;
    }
    Tile t = choose_tile(d, &s);
    o->tileH = t.h;
    o->tileD = t.d;
    o->layer_size = layer_bytes(&s, t, d->levels ? d->levels : 1);
    o->size = o->layer_size * s.layers;
}

uint64_t nvn_tex_level_offset(const nvn_texdesc *d, unsigned level) {
    Shape s = shape_of(d);
    if (!s.texel.bytes || nvn_tex_is_linear(d) || d->target == NVN_TEXTURE_TARGET_BUFFER) return 0;
    return levels_bytes(&s, choose_tile(d, &s), level);
}

void nvn_tex_level_tiles(const nvn_texdesc *d, unsigned level, unsigned *tileH, unsigned *tileD) {
    Shape s = shape_of(d);
    Tile t = {0, 0};
    if (s.texel.bytes && !nvn_tex_is_linear(d) && d->target != NVN_TEXTURE_TARGET_BUFFER) {
        t = choose_tile(d, &s);
        t = tile_at(&s, t, level);
    }
    *tileH = t.h;
    *tileD = t.d;
}
