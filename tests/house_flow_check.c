// Checks runtime/house_flow.c on the shop's event flow files given on the command line: the 6 room limits it raises,
// that nothing else changes, that a second pass finds nothing, and that damaged copies are refused or patched without a
// read or write outside the buffer (house_flow_check.py --sanitize sees one).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "house_flow.h"
#include "house_schema.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL " __VA_ARGS__); printf("\n"); fails++; } } while (0)

static void file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { printf("FAIL cannot open %s\n", path); fails++; return; }
    fseek(f, 0, SEEK_END);
    size_t n = (size_t)ftell(f);
    rewind(f);
    uint8_t *a = malloc(n), *b = malloc(n);
    CHECK(fread(a, 1, n, f) == n, "%s: short read", path);
    fclose(f);
    memcpy(b, a, n);
    int k = house_flow_patch(b, n), words = 0;
    for (size_t i = 0; i + 4 <= n; i += 4) {
        int32_t was, now;
        memcpy(&was, a + i, 4), memcpy(&now, b + i, 4);
        if (was == now) continue;
        words++;
        CHECK(was == HOUSE_BASE && now == HOUSE_BUILD, "%s: %d -> %d at %#zx", path, was, now, i);
    }
    printf("%s: %d limits, %d words differ\n", path, k, words);
    CHECK(k == 6 && words == k, "%s: %d limits reported, %d words differ, 6 expected", path, k, words);
    CHECK(house_flow_patch(b, n) == 0, "%s: a second pass changes something", path);
    // Damage: the copy ends at the end of its own allocation, so the sanitizer sees any access past it
    unsigned seed = 1, refused = 0, tried = 0;
    for (int r = 0; r < 20000; r++) {
        seed = seed * 1103515245u + 12345u;
        size_t m = r % 4 ? n : (seed >> 8) % n;
        uint8_t *c = malloc(m ? m : 1);
        memcpy(c, a, m);
        for (int j = 0; j < 1 + r % 3 && m > 8; j++) {
            seed = seed * 1103515245u + 12345u;
            size_t at = 8 + (seed >> 4) % ((r % 2 && m > 0x2000 ? 0x2000 : m) - 8);
            seed = seed * 1103515245u + 12345u;
            c[at] = (uint8_t)(seed >> 16);
        }
        refused += house_flow_patch(c, m) < 0;
        tried++;
        free(c);
    }
    printf("  %u damaged copies, %u refused\n", tried, refused);
    free(a);
    free(b);
}

int main(int argc, char **argv) {
    uint8_t junk[0x60] = "BFEVFL";
    CHECK(house_flow_patch(junk, 4) == -1, "a 4 byte file is not refused");
    CHECK(house_flow_patch(memcpy(junk, "SARC", 4), sizeof junk) == -1, "a SARC is not refused");
    for (int i = 1; i < argc; i++) file(argv[i]);
    printf(fails ? "%d failed\n" : "all passed\n", fails);
    return fails != 0;
}
