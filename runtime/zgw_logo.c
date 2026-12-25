// ZGW's logo as a picture for the ability wheel (zgw_wheel.c). ZGW ships no icon of its logo, but its title screen has one:
// texture Logo_EN_S_Full_00^w of the Title layout archive, 330x297 in BC7. This makes an icon file of it at start, from
// the player's own ZGW files: the 4x4 blocks are copied as they are to the middle of a square, so nothing is decoded
// or scaled, around it the block of the logo's own empty corner.
//
// The icon file's frame (header, name table, relocation table) is ZGW's own pose picture's, which holds one texture:
//
//   +0x18 position of the relocation table, +0x1c size of the file, +0x28 position of the list of textures
//   texture ("BRTI")  +0x1c format, +0x24 and +0x28 width and height, +0x34 log2 of the block height, +0x50 bytes,
//                     +0x60 position of the name (a u16 length before the text), +0x70 of the position of the texels
//   0x10 before the texels "BRTD" with their size and its own at +8; the relocation table's second section at +0x30 of
//   it has the size at +4
#include <string.h>
#include <stdlib.h>

#include "tex.h"
#include "zgw_wheel.h"

#define LOGO "Logo_EN_S_Full_00^w"
enum { BC7 = 0x20, BC7_SRGB = 0x2006, BLOCK = 16, BLOCK_LOG2 = 3, MAX_BLOCKS = 256 };

typedef struct { const uint8_t *p; size_t n; } Bytes;

static uint64_t rd(Bytes b, uint64_t at, unsigned n) {   // 0 outside the file, which no field used here may be
    uint64_t v = 0;
    if (at <= b.n && b.n - at >= n) memcpy(&v, b.p + at, n);
    return v;
}

static void wr32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }

// The place of the texture of that name (NULL: the first one), 0 when the file is no such container
static uint64_t texture(Bytes b, const char *name) {
    if (b.n < 0x200 || memcmp(b.p, "BNTX", 4) || memcmp(b.p + 0x20, "NX  ", 4)) return 0;
    uint64_t count = rd(b, 0x24, 4), list = rd(b, 0x28, 8);
    for (uint64_t i = 0; i < count && i < 4096; i++) {
        uint64_t t = rd(b, list + 8 * i, 8), at = rd(b, t + 0x60, 8), len = rd(b, at, 2);
        if (!t || t > b.n || b.n - t < 0x80 || memcmp(b.p + t, "BRTI", 4)) return 0;
        if (!name) return t;
        if (len == strlen(name) && at <= b.n && b.n - at >= len + 2 && !memcmp(b.p + at + 2, name, len)) return t;
    }
    return 0;
}

static uint64_t swizzled_size(uint32_t row_bytes, uint32_t rows, unsigned th) {
    uint64_t block = 8ull << th;
    return (row_bytes + 63ull) / 64 * 64 * ((rows + block - 1) / block * block);
}

uint8_t *zgw_logo_icon(const uint8_t *title, size_t title_n, const uint8_t *frame, size_t frame_n, size_t *out_n) {
    Bytes in = {title, title_n}, fr = {frame, frame_n};
    uint64_t t = texture(in, LOGO), f = texture(fr, NULL);
    if (!t || !f) return NULL;
    uint32_t w = ((uint32_t)rd(in, t + 0x24, 4) + 3) / 4, h = ((uint32_t)rd(in, t + 0x28, 4) + 3) / 4;
    unsigned th = (unsigned)rd(in, t + 0x34, 4);
    uint64_t texels = rd(in, rd(in, t + 0x70, 8), 8);
    if (rd(in, t + 0x1c, 4) >> 8 != BC7 || !w || !h || w > MAX_BLOCKS || h > MAX_BLOCKS || th > 5 || !texels ||
        texels > in.n || in.n - texels < swizzled_size(w * BLOCK, h, th))
        return NULL;
    uint64_t data = rd(fr, rd(fr, f + 0x70, 8), 8), rlt = rd(fr, 0x18, 4), name = rd(fr, f + 0x60, 8);
    size_t name_n = sizeof ZGW_LOGO_NAME - 1;
    if (data < 0x10 || data >= rlt || rlt > fr.n || fr.n - rlt < 0x40 || memcmp(frame + data - 0x10, "BRTD", 4) ||
        memcmp(frame + rlt, "_RLT", 4) || rd(fr, name, 2) != name_n || name > fr.n - 2 - name_n)
        return NULL;
    uint32_t side = w > h ? w : h;
    uint32_t size = (uint32_t)swizzled_size(side * BLOCK, side, BLOCK_LOG2);
    size_t n = data + size + (fr.n - rlt), pitch = (size_t)side * BLOCK;
    uint8_t *out = calloc(1, n), *lin = malloc(pitch * side), *src = malloc((size_t)w * BLOCK * h);
    if (!out || !lin || !src) {
        free(out), free(lin), free(src);
        return NULL;
    }
    tex_bl_copy((uint8_t *)(uintptr_t)title + texels, src, (size_t)w * BLOCK, w * BLOCK, h, 1, th, 0, 1);
    for (size_t i = 0; i < (size_t)side * side; i++) memcpy(lin + i * BLOCK, src, BLOCK);
    for (uint32_t y = 0; y < h; y++)
        memcpy(lin + (y + (side - h) / 2) * pitch + (side - w) / 2 * BLOCK, src + (size_t)y * w * BLOCK, (size_t)w * BLOCK);
    memcpy(out, frame, data);
    tex_bl_copy(out + data, lin, pitch, side * BLOCK, side, 1, BLOCK_LOG2, 0, 0);
    memcpy(out + data + size, frame + rlt, fr.n - rlt);
    free(lin), free(src);
    wr32(out + 0x18, (uint32_t)data + size), wr32(out + 0x1c, (uint32_t)n);
    wr32(out + f + 0x1c, BC7_SRGB), wr32(out + f + 0x24, side * 4), wr32(out + f + 0x28, side * 4);
    wr32(out + f + 0x34, BLOCK_LOG2), wr32(out + f + 0x50, size);
    // The name table finds a name by the bits of its last letters: the new one ends as the pose picture's does
    memcpy(out + name + 2, ZGW_LOGO_NAME, name_n);
    wr32(out + data - 8, size + 0x10);
    wr32(out + data + size + 4, (uint32_t)data + size), wr32(out + data + size + 0x34, size + 0x10);
    *out_n = n;
    return out;
}
