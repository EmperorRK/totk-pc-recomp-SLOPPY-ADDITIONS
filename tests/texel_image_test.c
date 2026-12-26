// Checks runtime/texel_image.c: values worked out by hand for every kind of format, then random images against a slow
// and plain model (statistics by sorting, pictures by their definition).
// Compile with a runtime file's flags: clang <flags> tests/texel_image_test.c runtime/texel_image.c -o t && ./t
#include "texel_image.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *what = "";
#define CHECK(c) do { if (!(c)) { printf("line %d (%s): %s\n", __LINE__, what, #c); fflush(stdout); _Exit(1); } } while (0)

static uint64_t rs = 88172645463325252ull;
static uint32_t rnd(uint32_t n) { rs ^= rs << 13, rs ^= rs >> 7, rs ^= rs << 17; return (uint32_t)(rs >> 24) % n; }
static int close_to(float a, double b) { return isnan(b) ? isnan(a) : isinf(b) ? a == b : fabs(a - b) <= fabs(b) * 1e-6; }

typedef struct { VkFormat f; const char *name; int bytes; uint8_t px[16]; double v[4]; } Known;
#define INF INFINITY
static const Known known[] = {
    {VK_FORMAT_R8_UNORM, "r8", 1, {255}, {1, 0, 0, 1}},
    {VK_FORMAT_R8G8_SNORM, "rg8sn", 2, {0x80, 0x81}, {-1, -1, 0, 1}},
    {VK_FORMAT_R8G8_SINT, "rg8i", 2, {0xff, 0x7f}, {-1, 127, 0, 1}},
    {VK_FORMAT_R8G8B8A8_SRGB, "rgba8srgb", 4, {51, 102, 153, 204}, {.2, .4, .6, .8}},
    {VK_FORMAT_B8G8R8A8_UNORM, "bgra8", 4, {51, 102, 153, 204}, {.6, .4, .2, .8}},
    {VK_FORMAT_R8G8B8A8_UINT, "rgba8ui", 4, {1, 2, 3, 4}, {1, 2, 3, 4}},
    {VK_FORMAT_A2B10G10R10_UNORM_PACK32, "rgb10a2", 4, {0xff, 0x03, 0, 0x40}, {1, 0, 0, 1 / 3.}},
    {VK_FORMAT_A2R10G10B10_UNORM_PACK32, "bgr10a2", 4, {0xff, 0x03, 0, 0x80}, {0, 0, 1, 2 / 3.}},
    {VK_FORMAT_R5G6B5_UNORM_PACK16, "r5g6b5", 2, {0x00, 0xf8}, {1, 0, 0, 1}},
    {VK_FORMAT_R5G6B5_UNORM_PACK16, "r5g6b5", 2, {0xe0, 0x07}, {0, 1, 0, 1}},
    {VK_FORMAT_R16_UNORM, "r16", 2, {0x34, 0x12}, {0x1234 / 65535., 0, 0, 1}},
    {VK_FORMAT_R16_SFLOAT, "r16f", 2, {0x00, 0xc0}, {-2, 0, 0, 1}},
    {VK_FORMAT_R16_SFLOAT, "r16f", 2, {0x01, 0x00}, {5.9604644775390625e-8, 0, 0, 1}},
    {VK_FORMAT_R16_SFLOAT, "r16f", 2, {0x00, 0xfc}, {-INF, 0, 0, 1}},
    {VK_FORMAT_R16_SFLOAT, "r16f", 2, {0x01, 0x7c}, {NAN, 0, 0, 1}},
    {VK_FORMAT_R16G16B16A16_SFLOAT, "rgba16f", 8, {0, 0x3c, 0, 0x38, 0xff, 0x7b, 0x55, 0x35}, {1, .5, 65504, .333251953125}},
    {VK_FORMAT_R16G16B16A16_SINT, "rgba16i", 8, {0, 0x80, 0xff, 0xff, 1, 0, 0xff, 0x7f}, {-32768, -1, 1, 32767}},
    {VK_FORMAT_R32_SINT, "r32i", 4, {0, 0, 0, 0x80}, {-2147483648., 0, 0, 1}},
    {VK_FORMAT_R32G32_UINT, "rg32ui", 8, {0, 0, 0, 0x80, 7}, {2147483648., 7, 0, 1}},
    {VK_FORMAT_R32G32B32A32_SFLOAT, "rgba32f", 16, {0, 0, 0x80, 0x3f, 0, 0, 0, 0xc0, 0, 0, 0x80, 0x7f, 0, 0, 0, 0x3f}, {1, -2, INF, .5}},
    {VK_FORMAT_R32G32B32A32_UINT, "rgba32ui", 16, {1, 0, 0, 0, 2, 0, 0, 0, 3, 0, 0, 0, 4}, {1, 2, 3, 4}},
    // red 1.0 (exponent 15), green 1.5 (mantissa 32), blue 2.0
    {VK_FORMAT_B10G11R11_UFLOAT_PACK32, "r11g11b10f", 4, {0xc0, 0x03, 0x1f, 0x80}, {1, 1.5, 2, 1}},
    {VK_FORMAT_B10G11R11_UFLOAT_PACK32, "r11g11b10f", 4, {0x01, 0x00, 0x40, 0x00}, {0x1p-20, 0, 0x1p-19, 1}},
    {VK_FORMAT_E5B9G9R9_UFLOAT_PACK32, "rgb9e5", 4, {0x00, 0x03, 0x04, 0x80}, {1, 0x1p-8, 0x1p-8, 1}},
    {VK_FORMAT_D16_UNORM_S8_UINT, "d16s8", 2, {0xff, 0xff}, {1, 0, 0, 1}},
    {VK_FORMAT_X8_D24_UNORM_PACK32, "d24", 4, {0xff, 0xff, 0xff, 0x55}, {1, 0, 0, 1}},
    {VK_FORMAT_D32_SFLOAT_S8_UINT, "d32fs8", 4, {0, 0, 0, 0x3f}, {.5, 0, 0, 1}},
};

static int texel_order(const void *a, const void *b) { return memcmp(a, b, 16); }

// Different texels of the first `rows` rows of every slice, by sorting them.
static uint64_t count_distinct(const TexelImage *im, uint32_t rows) {
    uint32_t bytes = texel_bytes(im->f);
    uint64_t n = 0, k = 0;
    uint8_t (*all)[16] = calloc((size_t)im->w * rows * im->d, 16);
    for (uint32_t z = 0; z < im->d; z++)
        for (uint64_t i = 0; i < (uint64_t)im->w * rows; i++)
            memcpy(all[n++], im->px + ((uint64_t)z * im->w * im->h + i) * bytes, bytes);
    qsort(all, n, 16, texel_order);
    for (uint64_t i = 0; i < n; i++) k += !i || memcmp(all[i], all[i - 1], 16);
    free(all);
    return k;
}

static int byte_of(double x) { return x <= 0 || isnan(x) ? 0 : x >= 1 ? 255 : (int)(x * 255 + .5); }

static void one_image(VkFormat vf, const char *name, int round) {
    const TexelFormat *f = texel_format(vf);
    uint32_t bytes = texel_bytes(f);
    TexelImage im = {f, NULL, 1 + rnd(40), 1 + rnd(24), rnd(3) ? 1 : 1 + rnd(4)};
    if (round == 0) im.w = 160, im.h = 120, im.d = 1;   // more texels than the table starts with
    uint64_t n = (uint64_t)im.w * im.h * im.d;
    uint8_t *px = malloc(n * bytes);
    int palette = rnd(4);   // 0: every texel anew, else runs of a few values
    for (uint64_t i = 0; i < n; i++)
        for (uint32_t b = 0; b < bytes; b++)
            px[i * bytes + b] = palette && i ? rnd(8) ? px[(i - 1) * bytes + b] : px[rnd((uint32_t)i) * bytes + b] : (uint8_t)rnd(256);
    if (bytes == 16 && round % 2)   // texels that share one half with their neighbour
        for (uint64_t i = 1; i < n; i++)
            memcpy(px + i * 16 + 8 * rnd(2), px + (i - 1) * 16, 8);
    if (!round) memcpy(px + n / 2 * bytes, px, n / 2 * bytes);   // every texel comes back after the table has grown
    im.px = px;
    int grey = strchr("d", name[0]) || (name[0] == 'r' && name[1] >= '0' && name[1] <= '9' && strcmp(name, "r5g6b5") && strcmp(name, "r11g11b10f"));
    int depth = name[0] == 'd', len = (int)strlen(name);
    int flt = !depth && (name[len - 1] == 'f' || !strcmp(name, "rgb9e5"));
    int isint = name[len - 1] == 'i', sn = len > 2 && !strcmp(name + len - 2, "sn");
    int four = !strncmp(name, "rgba", 4) || !strncmp(name, "bgra", 4) || strstr(name, "10a2");
    double lo[4] = {INFINITY, INFINITY, INFINITY, INFINITY}, hi[4] = {-INFINITY, -INFINITY, -INFINITY, -INFINITY};
    uint64_t nans = 0;
    for (uint64_t i = 0; i < n; i++) {
        float v[4];
        texel_read(f, px + i * bytes, v);
        for (int c = 0; c < 4; c++) {
            if (isnan(v[c])) { nans++; continue; }
            lo[c] = fmin(lo[c], v[c]), hi[c] = fmax(hi[c], v[c]);
        }
    }
    TexelStats s;
    CHECK(texel_stats(&im, &s));
    for (int c = 0; c < 4; c++) CHECK(s.lo[c] == lo[c] && s.hi[c] == hi[c]);
    CHECK(s.nans == nans);
    CHECK(s.distinct == count_distinct(&im, im.h));
    CHECK(s.distinct_top == count_distinct(&im, im.h / 4 ? im.h / 4 : 1));

    int has[3] = {1, flt, four && !flt && lo[3] != hi[3]}, pictures = 0;
    double most = 1;
    for (int c = 0; c < 3; c++) most = fmax(most, fmax(fabs(lo[c]), fabs(hi[c])));
    uint8_t *out = malloc(n * 4 + 4);
    for (int which = 0; which < TEXEL_PICTURES; which++) {
        CHECK(texel_picture_has(&im, &s, which) == has[which]);
        if (!has[which]) continue;
        pictures++;
        memset(out, 0x5a, n * 4 + 4);
        texel_picture(&im, &s, which, out);
        CHECK(out[n * 4] == 0x5a);
        for (uint32_t z = 0; z < im.d; z++)
            for (uint32_t y = 0; y < im.h; y++)
                for (uint32_t x = 0; x < im.w; x++) {
                    float v[4];
                    texel_read(f, px + (((uint64_t)z * im.h + y) * im.w + x) * bytes, v);
                    const uint8_t *o = out + 4 * ((uint64_t)y * im.w * im.d + (uint64_t)z * im.w + x);
                    CHECK(o[3] == 255);
                    for (int c = 0; c < 3; c++) {
                        double a = which == TEXEL_ALPHA ? v[3] : v[grey ? 0 : c];
                        if (which == TEXEL_TONED) a = isinf(a) && a > 0 ? NAN : a > 0 ? a / (1 + a) : 0;
                        else if (which == TEXEL_PLAIN && sn) a = a / 2 + .5;
                        else if (which == TEXEL_PLAIN && isint) a = a / most;
                        else if (which == TEXEL_PLAIN && depth) a = hi[0] > lo[0] ? (a - lo[0]) / (hi[0] - lo[0]) : 0;
                        CHECK(abs(o[c] - byte_of(a)) <= 1);   // the module rounds in single precision
                    }
                }
    }
    CHECK(pictures <= texel_picture_most(f));
    free(out), free(px);
}

int main(void) {
    for (size_t i = 0; i < sizeof known / sizeof *known; i++) {
        const Known *k = &known[i];
        const TexelFormat *f = (what = k->name, texel_format(k->f));
        CHECK(f && texel_bytes(f) == (uint32_t)k->bytes);
        char tmp[16];
        CHECK(!strcmp(texel_format_name(k->f, tmp), k->name));
        float v[4];
        texel_read(f, k->px, v);
        for (int c = 0; c < 4; c++) {
            if (!close_to(v[c], k->v[c])) printf("channel %d: %.9g, not %.9g\n", c, v[c], k->v[c]);
            CHECK(close_to(v[c], k->v[c]));
        }
    }
    char tmp[16];
    CHECK(!texel_format(VK_FORMAT_BC1_RGB_UNORM_BLOCK) && !strcmp(texel_format_name(VK_FORMAT_BC1_RGB_UNORM_BLOCK, tmp), "vk131"));
    int formats = 0;
    for (int vf = 1; vf < 200; vf++) {
        const TexelFormat *f = texel_format((VkFormat)vf);
        if (!f) continue;
        formats++;
        what = texel_format_name((VkFormat)vf, tmp);
        for (int r = 0; r < 60; r++) one_image((VkFormat)vf, what, r);
    }
    CHECK(formats == 51);
    // a single value, a single row: the depth picture has no range to stretch
    what = "flat";
    TexelImage flat = {texel_format(VK_FORMAT_D32_SFLOAT), (const uint8_t *)(float[4]){.7f, .7f, .7f, .7f}, 4, 1, 1};
    TexelStats s;
    uint8_t out[16];
    CHECK(texel_stats(&flat, &s) && s.distinct == 1 && s.distinct_top == 1 && s.lo[0] == .7f && s.hi[0] == .7f);
    texel_picture(&flat, &s, TEXEL_PLAIN, out);
    CHECK(out[0] == 0 && out[3] == 255);
    printf("texel_image: %d formats, all right\n", formats);
    return 0;
}
