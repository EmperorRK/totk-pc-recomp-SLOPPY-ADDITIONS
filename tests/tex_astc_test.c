// runtime/tex_astc.c: blocks with a known answer, pictures that cut the last blocks, and for each footprint a number made of
// everything 40,000 random blocks decode to. They were taken from a decoder that agreed with ARM's astcenc 5.7.1 (-dl, -ds)
// in every texel of 168,000 random blocks and of a million real ones; "print" as an argument prints them anew.
// The program links with tex_astc.c alone, as the companion builds it (installer/companion/map_tiles.py).
// clang -std=gnu11 -Iruntime tests/tex_astc_test.c runtime/tex_astc.c
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tex.h"

static int bad;
#define CHECK(c) ((c) ? (void)0 : (void)(bad++, printf("line %d: %s\n", __LINE__, #c)))

static uint64_t rng;
static uint64_t rnd(void) { return rng ^= rng << 13, rng ^= rng >> 7, rng ^= rng << 17, rng * 0x2545F4914F6CDD1Dull; }

static const uint8_t magenta[4] = {255, 0, 255, 255};
static int all_are(const uint8_t *px, int n, const uint8_t want[4]) {
    for (int i = 0; i < n; i++) if (memcmp(px + 4 * i, want, 4)) return 0;
    return 1;
}

static void constants(void) {
    uint8_t px[144 * 4];
    struct { uint64_t low; int fine; } t[] = {
        {0xfffffffffffffdfc, 1}, {0xfffffffffffffffc, 0}, {0xfffffffffffff9fc, 0}, {0xfffffffffffff5fc, 0},   // no extent; HDR; a set bit missing
        {0xdfc | 5ull << 12 | 6ull << 25 | 7ull << 38 | 8ull << 51, 1}, {0xdfc | 5ull << 12 | 5ull << 25 | 7ull << 38 | 8ull << 51, 0},
        {0xdfc | 5ull << 12 | 6ull << 25 | 8ull << 38 | 7ull << 51, 0}};
    for (int i = 0; i < 7; i++)
        for (int s = 0; s < 2; s++) {
            uint64_t b[2] = {t[i].low, 0x44ff33802211ff00};
            memset(px, 9, sizeof px);
            CHECK(astc_decode_block((void *)b, 12, 12, s, px) == t[i].fine);
            CHECK(all_are(px, 144, t[i].fine ? (const uint8_t[]){0xff, 0x22, 0x33, 0x44} : magenta));
        }
}

// Blocks put together by hand: a 4x4 grid of 2-bit weights (mode 0x42), one partition, two greys of 8 bits
static void by_hand(void) {
    uint8_t px[64];
    uint64_t b[2] = {0x42 | 0ull << 13 | 0x20ull << 17 | 0xe0ull << 25, 0xc000000000000000ull};   // the first weight alone is not 0
    if (astc_decode_block((void *)b, 4, 4, false, px)) {
        CHECK(!memcmp(px, "\xe0\xe0\xe0\xff", 4) && all_are(px + 4, 15, (const uint8_t[]){0x20, 0x20, 0x20, 0xff}));
    } else CHECK(!"the block is well formed");
    b[0] = 0x42 | 2ull << 13;   // the same mode with HDR end points: magenta, but no error of the block
    CHECK(astc_decode_block((void *)b, 4, 4, false, px) && all_are(px, 16, magenta));
    b[0] = 0x3;   // a reserved mode, and grids too large for the footprint
    CHECK(!astc_decode_block((void *)b, 4, 4, false, px) && all_are(px, 16, magenta));
    memset(px, 9, sizeof px);
    CHECK(!astc_decode_block((void *)b, 3, 4, false, px) && !astc_decode_block((void *)b, 4, 13, false, px) && px[0] == 9);
}

static const uint8_t sizes[14][2] = {{4, 4}, {5, 4}, {5, 5}, {6, 5}, {6, 6}, {8, 5}, {8, 6}, {8, 8}, {10, 5}, {10, 6}, {10, 8}, {10, 10}, {12, 10}, {12, 12}};
static const uint64_t known[14] = {
    0x1e6679cecca3d192, 0x074f41f40b24710e, 0x6ea9632f92cc0de2, 0x1dba1665d4a91757,
    0x7790058870f630e4, 0x81878c7f94c448d8, 0x005140930e9db670, 0xef5906dd50ab5889,
    0x03b136b4459b0064, 0xa633263b5f23e512, 0x8bcdcf24cfe1e130, 0x29b513fb9cfefbec,
    0x1e6ad97440d762fd, 0x353abce8b6bbfd95,
};

static void random_blocks(int print) {
    for (int i = 0; i < 14; i++) {
        int bw = sizes[i][0], bh = sizes[i][1];
        uint64_t h = 0xcbf29ce484222325ull;
        rng = 0x9E3779B97F4A7C15ull * (i + 1);
        for (int k = 0; k < 40000; k++) {
            uint64_t b[2] = {rnd(), rnd()}, w;
            if (k % 32 == 0) b[0] = (b[0] & ~0x1ffull) | 0x1fc;
            uint8_t px[580] = {0};
            px[576] = astc_decode_block((void *)b, bw, bh, k & 1, px);
            for (int j = 0; j < 580; j += 8) memcpy(&w, px + (j > 572 ? 572 : j), 8), h = (h ^ w) * 0x100000001b3ull, h ^= h >> 29;
        }
        if (print) printf("    0x%016llx,%s", (unsigned long long)h, i % 4 == 3 ? "\n" : "");
        else if (h != known[i]) bad++, printf("%dx%d: the random blocks decode to something else\n", bw, bh);
    }
}

static void pictures(void) {
    rng = 77;
    for (int k = 0; k < 300; k++) {
        const uint8_t *f = sizes[rnd() % 14];
        uint32_t bw = f[0], bh = f[1], w = 1 + rnd() % 60, h = 1 + rnd() % 40, across = (w + bw - 1) / bw, down = (h + bh - 1) / bh;
        uint64_t blocks[2 * 15 * 10];
        for (int i = 0; i < 300; i++) blocks[i] = rnd();
        uint8_t *px = malloc(w * h * 4 + 8), one[576];
        memset(px, 0x5a, w * h * 4 + 8);
        astc_decode_ldr((void *)blocks, w, h, bw, bh, k & 1, px);
        int differ = 0;
        for (uint32_t y = 0; y < h; y++)
            for (uint32_t x = 0; x < w; x++) {
                if (x % bw == 0) astc_decode_block((uint8_t *)blocks + 16 * (y / bh * across + x / bw), bw, bh, k & 1, one);
                differ += memcmp(px + 4 * (y * w + x), one + 4 * (y % bh * bw + x % bw), 4) != 0;
            }
        CHECK(!differ && across * down <= 150 && px[w * h * 4] == 0x5a);
        free(px);
    }
    uint8_t keep[4] = {1, 2, 3, 4};
    astc_decode_ldr(NULL, 0, 5, 4, 4, 0, keep), astc_decode_ldr(NULL, 5, 0, 4, 4, 0, keep), astc_decode_ldr(NULL, 5, 5, 4, 3, 0, keep);
    CHECK(keep[0] == 1);
}

int main(int argc, char **argv) {
    (void)argv;
    if (argc > 1) return random_blocks(1), printf("\n"), 0;
    constants(), by_hand(), random_blocks(0), pictures();
    return printf(bad ? "tex_astc: %d checks failed\n" : "tex_astc: passed\n", bad), bad != 0;
}
