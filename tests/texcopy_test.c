// Runs runtime/vk_texcopy.c on random textures: what each description names is worked out byte by byte, as Vulkan reads
// a buffer copy and as bl_deswizzle.comp walks its segments, and compared with where the texel lies in the storage.
// Compile with a runtime file's flags:
//   clang <flags> tests/texcopy_test.c runtime/vk_texcopy.c runtime/nvn_tex.c runtime/tex_deswizzle.c -o t && ./t
#include "vk_texcopy.h"
#include "nvn_api.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("round %d line %d: %s\n", round_, __LINE__, #c); fflush(stdout); _Exit(1); } } while (0)
static int round_;
void rt_fatal(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); fflush(stdout); _Exit(2); }
void rt_log(const char *f, ...) { (void)f; }
const char *cfg_get(const char *n) { (void)n; return NULL; }
int cfg_bool(const char *n) { (void)n; return 1; }
int cfg_int(const char *n) { (void)n; return 0; }

static uint64_t x = 88172645463325252ull;
static uint32_t rnd(uint32_t n) { x ^= x << 13, x ^= x >> 7, x ^= x << 17; return (uint32_t)(x >> 24) % n; }
static uint32_t half(uint32_t v, uint32_t by) { v >>= by; return v ? v : 1; }
static uint32_t up(uint32_t a, uint32_t b) { return (a + b - 1) / b; }

enum { ROOM = 1 << 20 };
static uint8_t store[ROOM], buf[2 * ROOM], rows[2 * ROOM], again[ROOM];

// Where a byte of a level lies: tiles of 64 bytes by 8 rows, 2^high of them stacked, 2^thick deep.
static uint64_t place(const nvn_texdesc *d, uint32_t level, uint32_t layer, uint32_t bx, uint32_t y, uint32_t z) {
    nvn_texlayout L;
    int bw, bh, bytes = nvn_fmt_bpb(d->format, &bw, &bh);
    if (nvn_tex_is_linear(d)) return (uint64_t)y * nvn_tex_linear_stride(d) + bx;
    unsigned high, thick;
    nvn_tex_layout(d, &L);
    nvn_tex_level_tiles(d, level, &high, &thick);
    uint32_t h = d->target == NVN_TEXTURE_TARGET_1D || d->target == NVN_TEXTURE_TARGET_1D_ARRAY ? 1 : half(d->height, level);
    uint32_t across = up(up(half(d->width, level), (uint32_t)bw) * (uint32_t)bytes, 64), down = up(up(h, (uint32_t)bh), 8u << high);
    uint64_t tile = ((uint64_t)(z >> thick) * down + y / (8u << high)) * across + bx / 64;
    uint32_t stack = ((z & ((1u << thick) - 1)) << high) + (y / 8) % (1u << high), px = bx % 64, py = y % 8;
    uint32_t in = (px / 32) << 8 | (py / 2) << 6 | ((px / 16) & 1) << 5 | (py & 1) << 4 | (px & 15);
    return layer * L.layer_size + nvn_tex_level_offset(d, level) + (tile << (high + thick)) * 512 + stack * 512 + in;
}

// The byte of a buffer that a copy pairs with byte c of the block at (bx, by, z) of its extent.
static uint64_t vulkan(const VkBufferImageCopy *g, VkcBlock b, uint32_t bx, uint32_t by, uint32_t z, uint32_t c) {
    uint32_t len = g->bufferRowLength ? g->bufferRowLength : g->imageExtent.width, high = g->bufferImageHeight ? g->bufferImageHeight : g->imageExtent.height;
    CHECK(!g->bufferRowLength || (g->bufferRowLength % b.bw == 0 && g->bufferRowLength >= g->imageExtent.width));
    CHECK(!g->bufferImageHeight || (g->bufferImageHeight % b.bh == 0 && g->bufferImageHeight >= g->imageExtent.height));
    return g->bufferOffset + ((uint64_t)(z * up(high, b.bh) + by) * up(len, b.bw) + bx) * b.bytes + c;
}

static nvn_texdesc texture(tex_t *t) {
    static const int fmts[] = {0x01, 0x05, 0x19, 0x1d, 0x22, 0x25, 0x29, 0x2e, 0x42, 0x44, 0x79, 0x7b, 0x7d, 0x84};
    static const uint32_t sides[] = {1, 2, 5, 16, 33, 64, 100, 129};
    static const int targets[] = {0, 1, 1, 1, 2, 3, 4, 7, 8, 9};
    memset(t, 0, sizeof *t);
    nvn_texdesc *d = &t->d;
    for (;;) {
        d->format = fmts[rnd(14)], d->target = targets[rnd(10)], d->width = sides[rnd(8)], d->height = sides[rnd(8)];
        d->depth = d->target == 8 ? 1 : d->target == 9 ? 6 : d->target == 0 || d->target == 1 || d->target == 7 ? 1 : 1 + rnd(rnd(4) ? 9 : 70);
        if (d->target == 8 || d->target == 9) d->height = d->width;
        d->flags = 0, d->stride = 0, d->levels = 1 + rnd(8);
        d->pkg_block_h = rnd(3) ? 0 : 1 + (int)(rnd(5) | (d->target == 2 ? rnd(5) << 4 : 0));   // a file's own tiles
        if ((d->target < 2 || d->target == 7) && !rnd(3)) {
            int bw, bytes = nvn_fmt_bpb(d->format, &bw, NULL);
            d->flags = NVN_TEXTURE_FLAGS_LINEAR, d->levels = 1;
            d->stride = up(d->width, (uint32_t)bw) * (uint32_t)bytes + 4 * rnd(20);
        }
        uint32_t most = 1;
        for (uint32_t m = d->width > d->height ? d->width : d->height; m > 1; m >>= 1) most++;
        if (d->levels > (int)most) d->levels = most;
        nvn_tex_layout(d, &t->L);
        if (t->L.size && t->L.size <= ROOM) break;
    }
    t->mem = store;
    return *d;
}

static uint32_t layers_of(const tex_t *t) { return t->d.target == NVN_TEXTURE_TARGET_3D || !t->L.layers ? 1 : t->L.layers; }

static void whole(tex_t *t) {
    const nvn_texdesc *d = &t->d;
    TexVkFormat vf = {0};
    VkcForm f;
    CHECK(vkc_form(d->format, &vf, &f));
    VkcBlock b = f.store;
    uint32_t layers = layers_of(t), align = rnd(2) && 16 % b.bytes == 0 ? 16 : 1;
    VkcShape s = vkc_shape(d, d->levels, layers);
    static VkcPart p[2048];
    uint32_t n = s.levels * s.layers;
    if (nvn_tex_is_linear(d)) CHECK(vkc_shape(d, 5, 7).levels == 1 && vkc_shape(d, 5, 7).layers == 1);
    CHECK(n && n <= 2048 && s.levels == (nvn_tex_is_linear(d) ? 1u : (uint32_t)d->levels));
    uint64_t all = vkc_parts(&s, b, align, p), end = 0;
    for (uint32_t i = 0; i < n; i++) {   // in order, apart, and a part is what its level is
        CHECK(p[i].at == end && p[i].at % 16 == 0 && p[i].pitch >= p[i].row && p[i].pitch % align == 0);
        CHECK(p[i].level == i / s.layers && p[i].layer == i % s.layers);
        CHECK(p[i].w == half(d->width, p[i].level) && p[i].slices == (d->target == 2 ? half(d->depth, p[i].level) : 1));
        CHECK(p[i].bytes == (uint64_t)p[i].pitch * p[i].rows * p[i].slices);
        end = (p[i].at + p[i].bytes + 15) / 16 * 16;
    }
    CHECK(all == end);
    // steps
    uint64_t max = 1 + rnd(1 << rnd(20)), bytes;
    for (uint32_t i = 0, to; i < n; i = to) {
        to = vkc_cut(p, i, n, max, &bytes);
        CHECK(to > i && to <= n && p[i].at == 0 && (to == i + 1 || bytes <= max));
        for (uint32_t k = i + 1; k < to; k++) CHECK(p[k].at >= p[k - 1].at + p[k - 1].bytes && p[k].at % 16 == 0);
        CHECK(bytes >= p[to - 1].at + p[to - 1].bytes);
        if (to < n) CHECK(bytes + (p[to].bytes + 15) / 16 * 16 > max);
    }
    all = vkc_parts(&s, b, align, p);
    const VkcPart *q = &p[rnd(n)];
    if (q->at + q->bytes > sizeof buf) return;
    VkBufferImageCopy g = vkc_copy(q, b, VK_IMAGE_ASPECT_COLOR_BIT);
    CHECK(g.imageSubresource.mipLevel == q->level && g.imageSubresource.baseArrayLayer == q->layer && g.imageSubresource.layerCount == 1);
    CHECK(g.imageExtent.width == q->w && g.imageExtent.height == q->h && g.imageExtent.depth == q->slices && !g.imageOffset.x && !g.imageOffset.y);
    // out of the storage: the GPU's pass, a linear part in place, or the CPU's copy
    VkDeswzRegion r;
    uint64_t size = t->L.size;
    int linear = nvn_tex_is_linear(d), gpu = align == 16 && !linear && vkc_deswz(d, size, q, &r);
    CHECK(gpu || linear || align != 16);   // every tiled texture can take the GPU's way
    if (gpu) {
        CHECK(r.dst == q->at && r.src + (uint64_t)r.segs * 16 <= size && r.src % 16 == 0);
        CHECK(!vkc_deswz(d, r.src, q, &r));
        VkDeswzRegion early;   // storage that ends inside the level
        uint64_t less = r.src + 16 + rnd(r.segs * 16);
        CHECK(vkc_deswz(d, less, q, &early) && early.src + (uint64_t)early.segs * 16 <= less);
        memset(buf + q->at, 0xee, q->bytes);
        for (uint32_t i = 0; i < r.segs; i++) {
            uint32_t per = 32u << (r.th + r.td), tile = i / per, in = i % per, gob = in >> 5, k = in & 31;
            uint32_t bz = tile / (r.gobs_x * r.blocks_y), rem = tile % (r.gobs_x * r.blocks_y);
            uint32_t sx = rem % r.gobs_x * 4 + (k >> 4 & 1) * 2 + (k >> 1 & 1);
            uint32_t sy = rem / r.gobs_x * (8u << r.th) + gob % (1u << r.th) * 8 + (k >> 2 & 3) * 2 + (k & 1), sz = (bz << r.td) + (gob >> r.th);
            if (sx < r.pitch16 && sy < r.rows && sz < r.slices)
                memcpy(buf + r.dst + ((uint64_t)(sz * r.rows + sy) * r.pitch16 + sx) * 16, store + r.src + (uint64_t)i * 16, 16);
        }
    } else {
        CHECK(!nvn_deswizzle(d, q->level, q->layer, store, buf + q->at, q->pitch));
    }
    for (int k = 0; k < 40; k++) {
        uint32_t bx = rnd(up(q->w, b.bw)), by = rnd(q->rows), z = rnd(q->slices), c = rnd(b.bytes);
        CHECK(buf[vulkan(&g, b, bx, by, z, c)] == store[place(d, q->level, q->layer, bx * b.bytes + c, by, z)]);
    }
    if (linear) {
        VkcPart in;
        int bw, bpb = nvn_fmt_bpb(d->format, &bw, NULL);
        int ok = vkc_linear(d, size, &in);
        CHECK(ok == (d->stride % bpb == 0));
        CHECK(!vkc_linear(d, (uint64_t)d->stride * (q->rows - 1) + q->row - 1, &in));   // storage that ends too early
        if (ok && (ok = vkc_linear(d, size, &in))) {
            in.at = 0;
            CHECK(in.bytes <= size);
            g = vkc_copy(&in, b, VK_IMAGE_ASPECT_COLOR_BIT);
            for (int k = 0; k < 20; k++) {
                uint32_t bx = rnd(up(q->w, b.bw)), by = rnd(q->rows), c = rnd(b.bytes);
                CHECK(vulkan(&g, b, bx, by, 0, c) == place(d, 0, 0, bx * b.bytes + c, by, 0) && vulkan(&g, b, bx, by, 0, c) < in.bytes);
            }
        }
    }
}

// The box of a GPU copy: sides left open, and whether it lies in the image.
static void regions(const nvn_texdesc *d, const view_t *v, int is3d, uint32_t level, uint32_t first, uint32_t w, uint32_t h, uint32_t bw, uint32_t bh,
                    uint32_t bytes, uint32_t deep) {
    VkcShape s = {.w = d->width, .h = d->target == NVN_TEXTURE_TARGET_1D || d->target == NVN_TEXTURE_TARGET_1D_ARRAY ? 1 : d->height,
                  .d = is3d ? d->depth : 1, .levels = d->levels, .layers = is3d ? 1 : first + deep};
    uint32_t bx = rnd(up(w, bw)), by = rnd(up(h, bh)), z = rnd(deep), n = 1 + rnd(deep - z);
    int open_w = (int)rnd(2), open_h = (int)rnd(2);
    NVNcopyRegion r = {(int)(bx * bw), (int)(by * bh), (int)z, open_w ? -(int)rnd(2) : (int)(w - bx * bw), open_h ? 0 : (int)(h - by * bh), n == 1 ? (int)rnd(2) : (int)n};
    uint32_t wb = up(w - bx * bw, bw) * bytes, hb = up(h - by * bh, bh), more = rnd(3) * bytes;
    VkcBox b;
    VkBufferImageCopy c = {0};
    CHECK(vkc_region(d, v, &r, more ? (int64_t)(wb + more) : -(int64_t)rnd(2), &b));
    CHECK(b.w == w - bx * bw && b.h == h - by * bh && b.n == n && b.level == level && b.row == wb + more && b.img == b.row * hb);
    CHECK(vkc_inside(&b, &s) && vkc_box_bytes(&b) == (uint64_t)b.img * (n - 1) + (uint64_t)b.row * (hb - 1) + wb);
    CHECK(vkc_is_level(&b, &s) == (!bx && !by && (!is3d || (!z && n == deep))));
    CHECK(vkc_rows(&b, (VkcBlock){(uint8_t)bw, (uint8_t)bh, (uint8_t)bytes}, &c) && c.bufferRowLength == (wb + more) / bytes * bw && c.bufferImageHeight == hb * bh);
    VkcBox o = b;
    o.row++;
    CHECK(bytes == 1 || !vkc_rows(&o, (VkcBlock){(uint8_t)bw, (uint8_t)bh, (uint8_t)bytes}, &c));
    o = b, o.row = wb - bytes;
    CHECK(!o.row || !vkc_rows(&o, (VkcBlock){(uint8_t)bw, (uint8_t)bh, (uint8_t)bytes}, &c));
    o = b, o.w++;
    CHECK(!vkc_inside(&o, &s) && !vkc_is_level(&o, &s));
    o = b, o.h++;
    CHECK(!vkc_inside(&o, &s) && !vkc_is_level(&o, &s));
    o = b, o.n += deep - z;
    CHECK(!vkc_inside(&o, &s));
    o = b, o.level = s.levels;
    CHECK(!vkc_inside(&o, &s));
    r.xoffset = (int)(up(w, bw) * bw);      // nothing is left of the level there
    r.width = 0;
    CHECK(!vkc_region(d, v, &r, 0, &b));
}

static void box(tex_t *t) {
    const nvn_texdesc *d = &t->d;
    int bw, bh, bytes = nvn_fmt_bpb(d->format, &bw, &bh), is3d = d->target == 2, flat = d->target == 0 || d->target == 3;
    uint32_t layers = layers_of(t), level = rnd((uint32_t)d->levels), first = is3d ? 0 : rnd(layers);
    uint32_t w = half(d->width, level), h = flat ? 1 : half(d->height, level), deep = is3d ? half(d->depth, level) : layers - first;
    uint32_t bx = rnd(up(w, (uint32_t)bw)), by = rnd(up(h, (uint32_t)bh)), z = rnd(deep);
    view_t v = {.set_levels = 1, .set_layers = 1, .base_level = (uint8_t)level, .min_layer = (uint16_t)first};
    NVNcopyRegion r = {.xoffset = (int)(bx * (uint32_t)bw), .yoffset = (int)(by * (uint32_t)bh), .zoffset = (int)z};
    r.width = 1 + (int)rnd(w - (uint32_t)r.xoffset), r.height = 1 + (int)rnd(h - (uint32_t)r.yoffset), r.depth = (int)rnd(deep - z + 1);
    uint32_t n = r.depth ? (uint32_t)r.depth : 1, wb = up((uint32_t)r.width, (uint32_t)bw) * (uint32_t)bytes, hb = up((uint32_t)r.height, (uint32_t)bh);
    uint64_t row = rnd(2) ? 0 : wb + rnd(9), img = rnd(2) ? 0 : (row ? row : wb) * hb + rnd(30), R = row ? row : wb, I = img ? img : R * hb;
    VkcBox b;
    CHECK(vkc_box(d, &v, &r, row, img, &b));
    CHECK(b.row == R && b.img == I && b.wb == wb && b.hb == hb && b.n == n);
    if (I * n > sizeof rows) return;
    // whole levels name themselves
    if (!rnd(8)) {
        VkcBox all;
        vkc_box_whole(d, level, first, &all);
        CHECK(all.w == w && all.h == h && all.n == (is3d ? deep : 1) && !all.x && !all.y && !all.slice && all.level == level && all.layer == first);
    }
    VkBufferImageCopy g = vkc_box_copy(&b, VK_IMAGE_ASPECT_COLOR_BIT);
    CHECK(!g.bufferOffset && g.imageOffset.x == r.xoffset && g.imageOffset.y == r.yoffset && g.imageOffset.z == (is3d ? (int)z : 0));
    CHECK(g.imageSubresource.mipLevel == level && g.imageSubresource.baseArrayLayer == (is3d ? 0 : first + z));
    CHECK(g.imageSubresource.layerCount == (is3d ? 1 : n) && g.imageExtent.depth == (is3d ? n : 1) && (int)g.imageExtent.width == r.width && (int)g.imageExtent.height == r.height);
    // out of the storage: every byte of the box, and no other
    memset(rows, 0xee, I * n + 16);
    CHECK(vkc_box_store(t, &b, rows, R, I, 0, 0));
    for (int k = 0; k < 30; k++) {
        uint32_t c = rnd(wb), y = rnd(hb), i = rnd(n);
        CHECK(rows[i * I + y * R + c] == store[place(d, level, is3d ? 0 : first + z + i, bx * (uint32_t)bytes + c, by + y, is3d ? z + i : 0)]);
        if (R > wb) CHECK(rows[i * I + y * R + wb + rnd((uint32_t)(R - wb))] == 0xee);
    }
    CHECK(rows[I * n + 3] == 0xee);
    // and in again, changed: nothing else changes
    if (!rnd(4)) {
        memcpy(again, store, t->L.size);
        for (uint64_t k = 0; k < I * n; k++) rows[k] ^= 0x5a;
        CHECK(vkc_box_store(t, &b, rows, R, I, 1, (int)rnd(2)));
        for (uint32_t i = 0; i < n; i++)
            for (uint32_t y = 0; y < hb; y++)
                for (uint32_t c = 0; c < wb; c++) again[place(d, level, is3d ? 0 : first + z + i, bx * (uint32_t)bytes + c, by + y, is3d ? z + i : 0)] ^= 0x5a;
        CHECK(!memcmp(again, store, t->L.size));
    }
    vkc_box_zero(&b, rows);
    uint32_t y = rnd(hb), i = rnd(n);
    CHECK(!rows[i * I + y * R] && !rows[i * I + y * R + wb - 1]);
    // boxes that are none, and a box beside the texture
    NVNcopyRegion bad = r;
    switch (rnd(6)) {
    case 0: bad.width = 0; break;
    case 1: bad.height = -1; break;
    case 2: bad.depth = -2; break;
    case 3: bad.xoffset = -bw; break;
    case 4: bad.zoffset = -1; break;
    default: bad.yoffset = bh > 1 ? bad.yoffset + 1 : -1;
    }
    CHECK(!vkc_box(d, &v, &bad, row, img, &b));
    r.xoffset += (int)(up(w, (uint32_t)bw) * (uint32_t)bw);
    CHECK(vkc_box(d, &v, &r, row, img, &b) && !vkc_box_store(t, &b, rows, R, I, 0, 0));
    regions(d, &v, is3d, level, first, w, h, (uint32_t)bw, (uint32_t)bh, (uint32_t)bytes, deep);
    v.set_levels = v.set_layers = 0, r.xoffset = 0;
    CHECK(vkc_box(d, &v, &r, 0, 0, &b) && !b.level && b.layer == (is3d ? 0 : z));
}

static void forms(void) {
    static const struct { int fmt, comp; uint32_t one; } three[] = {{0x19, 1, 0xff}, {0x1a, 1, 0x7f}, {0x1b, 1, 1}, {0x1c, 1, 1}, {0x1d, 2, 0x3c00},
        {0x1e, 2, 0xffff}, {0x1f, 2, 0x7fff}, {0x20, 2, 1}, {0x21, 2, 1}, {0x22, 4, 0x3f800000}, {0x23, 4, 1}, {0x24, 4, 1}};
    uint32_t k = rnd(12), n = 1 + rnd(30), h = 1 + rnd(5), c = (uint32_t)three[k].comp, pitch = 3 * c * n + rnd(8);
    TexVkFormat vf = {.expand_rgb = 1};
    VkcForm f;
    CHECK(vkc_form(three[k].fmt, &vf, &f) && f.image.bytes == 4 * c && f.image.bw == 1 && !f.decoded && vkc_image_bytes(&f, 3 * c * n) == 4 * c * n);
    vkc_to_image(&f, buf, store, pitch, 3 * c * n, h);
    memset(rows, 0xee, pitch * h);
    vkc_from_image(&f, rows, pitch, buf, 3 * c * n, h);
    for (uint32_t y = 0; y < h; y++) {
        for (uint32_t i = 0; i < n; i++) {
            const uint8_t *o = buf + (y * n + i) * 4 * c;
            CHECK(!memcmp(o, store + y * pitch + i * 3 * c, 3 * c) && !memcmp(o + 3 * c, &three[k].one, c));
        }
        CHECK(!memcmp(rows + y * pitch, store + y * pitch, 3 * c * n) && (pitch == 3 * c * n || rows[y * pitch + 3 * c * n] == 0xee));
    }
    vf = (TexVkFormat){.vk = 1, .ideal = 2};
    CHECK(vkc_form(0x25, &vf, &f) && f.stands_in && f.image.bytes == 4 && !f.comp);
    vf = (TexVkFormat){.vk = 3, .ideal = 3};
    CHECK(vkc_form(0x42, &vf, &f) && !f.stands_in && f.image.bw == 4 && f.image.bytes == 8);
    vf = (TexVkFormat){.vk = 1, .ideal = 2, .astc_bw = 8, .astc_bh = 8, .astc_bc = (uint8_t)rnd(2)};
    CHECK(vkc_form(0x80, &vf, &f) && f.decoded && !f.stands_in && f.store.bw == 8 && f.image.bw == (vf.astc_bc ? 4 : 1) && f.image.bytes == (vf.astc_bc ? 16 : 4));
    CHECK(!vkc_form(0, &vf, &f));
}

int main(int argc, char **argv) {
    int rounds = argc > 1 ? atoi(argv[1]) : 60000;
    for (size_t i = 0; i < sizeof store; i++) store[i] = (uint8_t)rnd(256);
    for (; round_ < rounds; round_++) {
        tex_t t;
        texture(&t);
        whole(&t);
        box(&t);
        forms();
    }
    printf("ok: %d textures\n", round_);
}
