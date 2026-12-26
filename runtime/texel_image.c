#include "texel_image.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// A format is a list of bit fields. The texel is one little-endian number of up to 128 bits; field c holds channel c.
// Every packed and every array format is described the same way, so there is one reader.
typedef enum { UNORM, SNORM, UINT, SINT, FLOAT, SHARED, DEPTH } Meaning;   // SHARED: 9-bit mantissas, exponent at bit 27
typedef struct { uint8_t at, bits; } Field;
struct TexelFormat {
    VkFormat vk;
    char name[12];
    uint8_t bytes, channels, meaning;
    Field ch[4];
};

// vk, name, bytes, channels, meaning, fields. Of a depth format it is the depth plane alone, as an image copy writes it.
static const TexelFormat formats[] = {
    {VK_FORMAT_R8_UNORM,                 "r8",          1, 1, UNORM, {{0, 8}}},
    {VK_FORMAT_R8_SNORM,                 "r8sn",        1, 1, SNORM, {{0, 8}}},
    {VK_FORMAT_R8_UINT,                  "r8ui",        1, 1, UINT,  {{0, 8}}},
    {VK_FORMAT_R8_SINT,                  "r8i",         1, 1, SINT,  {{0, 8}}},
    {VK_FORMAT_R8_SRGB,                  "r8srgb",      1, 1, UNORM, {{0, 8}}},
    {VK_FORMAT_R8G8_UNORM,               "rg8",         2, 2, UNORM, {{0, 8}, {8, 8}}},
    {VK_FORMAT_R8G8_SNORM,               "rg8sn",       2, 2, SNORM, {{0, 8}, {8, 8}}},
    {VK_FORMAT_R8G8_UINT,                "rg8ui",       2, 2, UINT,  {{0, 8}, {8, 8}}},
    {VK_FORMAT_R8G8_SINT,                "rg8i",        2, 2, SINT,  {{0, 8}, {8, 8}}},
    {VK_FORMAT_R8G8B8A8_UNORM,           "rgba8",       4, 4, UNORM, {{0, 8}, {8, 8}, {16, 8}, {24, 8}}},
    {VK_FORMAT_R8G8B8A8_SNORM,           "rgba8sn",     4, 4, SNORM, {{0, 8}, {8, 8}, {16, 8}, {24, 8}}},
    {VK_FORMAT_R8G8B8A8_UINT,            "rgba8ui",     4, 4, UINT,  {{0, 8}, {8, 8}, {16, 8}, {24, 8}}},
    {VK_FORMAT_R8G8B8A8_SINT,            "rgba8i",      4, 4, SINT,  {{0, 8}, {8, 8}, {16, 8}, {24, 8}}},
    {VK_FORMAT_R8G8B8A8_SRGB,            "rgba8srgb",   4, 4, UNORM, {{0, 8}, {8, 8}, {16, 8}, {24, 8}}},
    {VK_FORMAT_R16_UNORM,                "r16",         2, 1, UNORM, {{0, 16}}},
    {VK_FORMAT_R16_SNORM,                "r16sn",       2, 1, SNORM, {{0, 16}}},
    {VK_FORMAT_R16_UINT,                 "r16ui",       2, 1, UINT,  {{0, 16}}},
    {VK_FORMAT_R16_SINT,                 "r16i",        2, 1, SINT,  {{0, 16}}},
    {VK_FORMAT_R16_SFLOAT,               "r16f",        2, 1, FLOAT, {{0, 16}}},
    {VK_FORMAT_R16G16_UNORM,             "rg16",        4, 2, UNORM, {{0, 16}, {16, 16}}},
    {VK_FORMAT_R16G16_SNORM,             "rg16sn",      4, 2, SNORM, {{0, 16}, {16, 16}}},
    {VK_FORMAT_R16G16_UINT,              "rg16ui",      4, 2, UINT,  {{0, 16}, {16, 16}}},
    {VK_FORMAT_R16G16_SINT,              "rg16i",       4, 2, SINT,  {{0, 16}, {16, 16}}},
    {VK_FORMAT_R16G16_SFLOAT,            "rg16f",       4, 2, FLOAT, {{0, 16}, {16, 16}}},
    {VK_FORMAT_R16G16B16A16_UNORM,       "rgba16",      8, 4, UNORM, {{0, 16}, {16, 16}, {32, 16}, {48, 16}}},
    {VK_FORMAT_R16G16B16A16_SNORM,       "rgba16sn",    8, 4, SNORM, {{0, 16}, {16, 16}, {32, 16}, {48, 16}}},
    {VK_FORMAT_R16G16B16A16_UINT,        "rgba16ui",    8, 4, UINT,  {{0, 16}, {16, 16}, {32, 16}, {48, 16}}},
    {VK_FORMAT_R16G16B16A16_SINT,        "rgba16i",     8, 4, SINT,  {{0, 16}, {16, 16}, {32, 16}, {48, 16}}},
    {VK_FORMAT_R16G16B16A16_SFLOAT,      "rgba16f",     8, 4, FLOAT, {{0, 16}, {16, 16}, {32, 16}, {48, 16}}},
    {VK_FORMAT_R32_UINT,                 "r32ui",       4, 1, UINT,  {{0, 32}}},
    {VK_FORMAT_R32_SINT,                 "r32i",        4, 1, SINT,  {{0, 32}}},
    {VK_FORMAT_R32_SFLOAT,               "r32f",        4, 1, FLOAT, {{0, 32}}},
    {VK_FORMAT_R32G32_UINT,              "rg32ui",      8, 2, UINT,  {{0, 32}, {32, 32}}},
    {VK_FORMAT_R32G32_SINT,              "rg32i",       8, 2, SINT,  {{0, 32}, {32, 32}}},
    {VK_FORMAT_R32G32_SFLOAT,            "rg32f",       8, 2, FLOAT, {{0, 32}, {32, 32}}},
    {VK_FORMAT_R32G32B32A32_UINT,        "rgba32ui",   16, 4, UINT,  {{0, 32}, {32, 32}, {64, 32}, {96, 32}}},
    {VK_FORMAT_R32G32B32A32_SINT,        "rgba32i",    16, 4, SINT,  {{0, 32}, {32, 32}, {64, 32}, {96, 32}}},
    {VK_FORMAT_R32G32B32A32_SFLOAT,      "rgba32f",    16, 4, FLOAT, {{0, 32}, {32, 32}, {64, 32}, {96, 32}}},
    {VK_FORMAT_B8G8R8A8_UNORM,           "bgra8",       4, 4, UNORM, {{16, 8}, {8, 8}, {0, 8}, {24, 8}}},
    {VK_FORMAT_B8G8R8A8_SRGB,            "bgra8srgb",   4, 4, UNORM, {{16, 8}, {8, 8}, {0, 8}, {24, 8}}},
    {VK_FORMAT_A2B10G10R10_UNORM_PACK32, "rgb10a2",     4, 4, UNORM, {{0, 10}, {10, 10}, {20, 10}, {30, 2}}},
    {VK_FORMAT_A2R10G10B10_UNORM_PACK32, "bgr10a2",     4, 4, UNORM, {{20, 10}, {10, 10}, {0, 10}, {30, 2}}},
    {VK_FORMAT_R5G6B5_UNORM_PACK16,      "r5g6b5",      2, 3, UNORM, {{11, 5}, {5, 6}, {0, 5}}},
    {VK_FORMAT_B10G11R11_UFLOAT_PACK32,  "r11g11b10f",  4, 3, FLOAT, {{0, 11}, {11, 11}, {22, 10}}},
    {VK_FORMAT_E5B9G9R9_UFLOAT_PACK32,   "rgb9e5",      4, 3, SHARED, {{0, 9}, {9, 9}, {18, 9}}},
    {VK_FORMAT_D16_UNORM,                "d16",         2, 1, DEPTH, {{0, 16}}},
    {VK_FORMAT_D16_UNORM_S8_UINT,        "d16s8",       2, 1, DEPTH, {{0, 16}}},
    {VK_FORMAT_X8_D24_UNORM_PACK32,      "d24",         4, 1, DEPTH, {{0, 24}}},
    {VK_FORMAT_D24_UNORM_S8_UINT,        "d24s8",       4, 1, DEPTH, {{0, 24}}},
    {VK_FORMAT_D32_SFLOAT,               "d32f",        4, 1, DEPTH, {{0, 32}}},
    {VK_FORMAT_D32_SFLOAT_S8_UINT,       "d32fs8",      4, 1, DEPTH, {{0, 32}}},
};

const TexelFormat *texel_format(VkFormat f) {
    for (size_t i = 0; i < sizeof formats / sizeof *formats; i++)
        if (formats[i].vk == f) return &formats[i];
    return NULL;
}

const char *texel_format_name(VkFormat f, char tmp[16]) {
    const TexelFormat *t = texel_format(f);
    if (t) return t->name;
    snprintf(tmp, 16, "vk%d", (int)f);
    return tmp;
}

uint32_t texel_bytes(const TexelFormat *f) { return f->bytes; }

// ---- reading

typedef struct { uint64_t lo, hi; } Texel;

static inline Texel load(const TexelFormat *f, const uint8_t *p) {
    Texel t = {0, 0};
    switch (f->bytes) {   // copies of a known size compile to one move
    case 1: t.lo = *p; break;
    case 2: memcpy(&t.lo, p, 2); break;
    case 4: memcpy(&t.lo, p, 4); break;
    case 8: memcpy(&t.lo, p, 8); break;
    default: memcpy(&t, p, 16);
    }
    return t;
}

// No format has a field that lies in both halves.
static inline uint32_t field(Texel t, Field f) {
    uint64_t v = f.at < 64 ? t.lo >> f.at : t.hi >> (f.at - 64);
    return (uint32_t)(v & ((1ull << f.bits) - 1));
}

static inline float from_bits(uint32_t v) {
    float x;
    memcpy(&x, &v, 4);
    return x;
}

static inline int32_t with_sign(uint32_t v, unsigned bits) { return (int32_t)(v << (32 - bits)) >> (32 - bits); }

// 32 bits: a float as it is. 16: sign, 5 exponent bits, 10 of mantissa. 11 and 10: the same without a sign, 6 and 5.
static float small_float(uint32_t v, unsigned bits) {
    if (bits == 32) return from_bits(v);
    unsigned mant = bits == 16 ? 10 : bits - 5;
    uint32_t sign = bits == 16 ? v >> 15 << 31 : 0, e = v >> mant & 31, m = (v & ((1u << mant) - 1)) << (23 - mant);
    if (e == 31) return from_bits(sign | 0x7f800000u | m);
    if (e) return from_bits(sign | (e + 112) << 23 | m);
    // no leading one: m counts steps of 2^-14 / 2^23
    float x = (float)m * 0x1p-37f;
    return sign ? -x : x;
}

void texel_read(const TexelFormat *f, const void *texel, float out[4]) {
    Texel t = load(f, texel);
    out[0] = out[1] = out[2] = 0, out[3] = 1;
    float step = f->meaning == SHARED ? from_bits(((uint32_t)(t.lo >> 27) + 103) << 23) : 0;   // 2^(exponent - 24)
    for (int c = 0; c < f->channels; c++) {
        unsigned bits = f->ch[c].bits;
        uint32_t v = field(t, f->ch[c]);
        switch (f->meaning) {
        case UNORM: out[c] = (float)v / (float)((1u << bits) - 1); break;
        case SNORM: {
            float x = (float)with_sign(v, bits) / (float)((1u << (bits - 1)) - 1);
            out[c] = x < -1 ? -1 : x;   // the lowest number stands for -1 as well
            break;
        }
        case UINT: out[c] = (float)v; break;
        case SINT: out[c] = (float)with_sign(v, bits); break;
        case FLOAT: out[c] = small_float(v, bits); break;
        case SHARED: out[c] = (float)v * step; break;
        case DEPTH: out[c] = bits == 32 ? from_bits(v) : (float)v / (float)((1u << bits) - 1); break;
        }
    }
}

// ---- statistics

// The set of texels seen: each slot names the first texel with its value (its number + 1, 0 free), so that values of any
// size compare exactly and a slot takes four bytes.
typedef struct { const TexelImage *im; uint32_t *slot; uint64_t slots, n; } Seen;

static inline const uint8_t *nth(const TexelImage *im, uint64_t i) { return im->px + i * im->f->bytes; }
static inline int same(Texel a, Texel b) { return a.lo == b.lo && a.hi == b.hi; }
static inline uint64_t mix(Texel t) {
    uint64_t h = (t.lo ^ (t.hi << 29 | t.hi >> 35) * 0xd6e8feb86659fd93ull) * 0x9e3779b97f4a7c15ull;
    return h ^ h >> 32;
}

static uint32_t *seen_find(const Seen *s, Texel t) {
    for (uint64_t i = mix(t);; i++) {
        uint32_t *p = &s->slot[i & (s->slots - 1)];
        if (!*p || same(load(s->im->f, nth(s->im, *p - 1)), t)) return p;
    }
}

static int seen_grow(Seen *s) {
    Seen b = {s->im, NULL, s->slots ? s->slots * 4 : 4096, s->n};
    if (!(b.slot = calloc(b.slots, sizeof *b.slot))) return 0;
    for (uint64_t i = 0; i < s->slots; i++)
        if (s->slot[i]) *seen_find(&b, load(s->im->f, nth(s->im, s->slot[i] - 1))) = s->slot[i];
    free(s->slot);
    *s = b;
    return 1;
}

static int seen_add(Seen *s, Texel t, uint64_t i) {
    if (s->n * 2 >= s->slots && !seen_grow(s)) return 0;
    uint32_t *p = seen_find(s, t);
    if (!*p) *p = (uint32_t)i + 1, s->n++;
    return 1;
}

int texel_stats(const TexelImage *im, TexelStats *s) {
    memset(s, 0, sizeof *s);
    for (int c = 0; c < 4; c++) s->lo[c] = INFINITY, s->hi[c] = -INFINITY;
    Seen seen = {im, NULL, 0, 0};
    int counting = (uint64_t)im->w * im->h * im->d < UINT32_MAX;
    uint32_t top = im->h / 4 ? im->h / 4 : 1;
    Texel last = {0, 0};
    int any = 0;
    for (uint32_t y = 0; y < im->h; y++) {   // row by row over all slices: the top quarter's count is the count on the way
        for (uint32_t z = 0; z < im->d; z++) {
            uint64_t i = ((uint64_t)z * im->h + y) * im->w;
            for (uint32_t x = 0; x < im->w; x++, i++) {
                Texel t = load(im->f, nth(im, i));
                float v[4];
                if (any && same(t, last)) {   // most neighbours are equal: nothing new but its NaNs
                    if (!s->nans) continue;
                    texel_read(im->f, nth(im, i), v);
                    for (int c = 0; c < 4; c++) s->nans += v[c] != v[c];
                    continue;
                }
                any = 1, last = t;
                texel_read(im->f, nth(im, i), v);
                for (int c = 0; c < 4; c++) {
                    if (v[c] != v[c]) s->nans++;
                    if (v[c] < s->lo[c]) s->lo[c] = v[c];   // false for NaN
                    if (v[c] > s->hi[c]) s->hi[c] = v[c];
                }
                if (counting) counting = seen_add(&seen, t, i);
            }
        }
        if (y + 1 == top) s->distinct_top = seen.n;
    }
    s->distinct = seen.n;
    free(seen.slot);
    if (!counting) s->distinct = s->distinct_top = 0;
    return counting;
}

// ---- pictures

int texel_picture_most(const TexelFormat *f) {
    return 1 + (f->meaning == FLOAT || f->meaning == SHARED) + (f->channels == 4 && f->meaning != FLOAT);
}

int texel_picture_has(const TexelImage *im, const TexelStats *s, int which) {
    const TexelFormat *f = im->f;
    switch (which) {
    case TEXEL_PLAIN: return 1;
    case TEXEL_TONED: return f->meaning == FLOAT || f->meaning == SHARED;
    case TEXEL_ALPHA: return f->channels == 4 && f->meaning != FLOAT && s->lo[3] != s->hi[3];
    default: return 0;
    }
}

static inline uint8_t to_byte(float x) { return !(x > 0) ? 0 : x < 1 ? (uint8_t)(x * 255.f + .5f) : 255; }   // NaN: 0

void texel_picture(const TexelImage *im, const TexelStats *s, int which, uint8_t *rgba) {
    const TexelFormat *f = im->f;
    // PLAIN is x * mul + add for every format
    float mul = 1, add = 0;
    if (which == TEXEL_PLAIN) {
        if (f->meaning == SNORM) mul = add = .5f;
        if (f->meaning == UINT || f->meaning == SINT) {
            float most = 1;
            for (int c = 0; c < f->channels && c < 3; c++) most = fmaxf(most, fmaxf(fabsf(s->lo[c]), fabsf(s->hi[c])));
            mul = 1 / most;
        }
    }
    float near = s->lo[0] * .5f, range = s->hi[0] * .5f - near;   // halves: the range of two finite floats stays finite
    for (uint32_t y = 0; y < im->h; y++)
        for (uint32_t z = 0; z < im->d; z++) {
            const uint8_t *p = nth(im, ((uint64_t)z * im->h + y) * im->w);
            for (uint32_t x = 0; x < im->w; x++, p += f->bytes, rgba += 4) {
                float v[4];
                texel_read(f, p, v);
                if (which == TEXEL_ALPHA) v[0] = v[1] = v[2] = v[3];
                else if (f->channels == 1) v[1] = v[2] = v[0];
                for (int c = 0; c < 3; c++) {
                    float a = v[c];
                    if (which == TEXEL_TONED) a = a > 0 ? a / (1 + a) : 0;
                    else if (which == TEXEL_PLAIN && f->meaning == DEPTH) a = range > 0 ? (a * .5f - near) / range : 0;
                    else a = a * mul + add;
                    rgba[c] = to_byte(a);
                }
                rgba[3] = 255;
            }
        }
}
