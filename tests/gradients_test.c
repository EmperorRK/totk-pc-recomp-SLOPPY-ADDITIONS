// Putting right the gradients of texture samples in SPIR-V (runtime/gfx_gradients.c): made-up shaders of random
// instructions, where every sample is followed to the four values it really gets.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gfx_gradients.h"

static int round_;
#define CHECK(c) ((c) ? (void)0 : (printf("gradients_test.c:%d, round %d: %s\n", __LINE__, round_, #c), fflush(stdout), _Exit(1)))
static uint64_t seed = 88172645463325252ull;
static uint32_t rnd(uint32_t n) { seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17; return (uint32_t)(seed >> 20) % n; }

enum { ROOM = 1 << 15, IDS = 4000 };
static uint32_t w[ROOM], n, id;
static void op(uint32_t code, uint32_t size, const uint32_t *args) { w[n] = size << 16 | code, memcpy(w + n + 1, args, 4 * (size - 1)), n += size; }

typedef struct { uint32_t type, a, b; } Pair;
static int find(const uint32_t *s, uint64_t end, uint32_t want, Pair *p) {
    int there = 0;
    for (uint64_t i = 5; i < end; i += s[i] >> 16)
        if ((s[i] & 0xffff) == 80 && s[i] >> 16 == 5 && s[i + 2] == want) *p = (Pair){s[i + 1], s[i + 3], s[i + 4]}, there++;
    return there == 1;
}

int main(void) {
    int samples = 0, left = 0, clean = 0;
    for (round_ = 1; round_ <= 4000; round_++) {
        uint32_t pairs[200], np = 0;
        n = 5, id = 100, w[0] = 0x07230203, w[1] = 0x10300, w[2] = w[4] = 0;
        const int ops = 5 + (int)rnd(80), any = (int)rnd(8);
        for (int k = 0; k < ops; k++) {
            uint32_t a[12];
            for (int j = 0; j < 12; j++) a[j] = 1 + rnd(90);
            const uint32_t what = rnd(10), fresh = id++;
            if (what < 4 && np < 200) {
                a[0] = 7 + !rnd(8), a[1] = fresh;               // the pair's type: mostly the same
                const uint32_t size = rnd(8) ? 5 : 4 + 2 * rnd(2);
                op(80, size, a);
                pairs[np++] = fresh;                            // of three values, too: those are no pairs
            } else if (what < 7 && np && any) {
                a[1] = fresh, a[4] = rnd(6) ? 4 : 2 + 10 * rnd(2);   // Grad; or Lod, or Grad with an offset
                a[5] = rnd(9) ? pairs[rnd(np)] : 5, a[6] = rnd(9) ? pairs[rnd(np)] : 5;
                op(88, 8 + (a[4] == 12), a);
            } else if (what == 7 && rnd(2)) {                   // the same words elsewhere: not a sample
                a[1] = fresh, a[4] = 4, a[5] = a[6] = np ? pairs[0] : 1;
                op(87, 8, a);
            } else op(128 + rnd(9), 2 + rnd(9), a);
        }
        w[3] = id;
        static uint32_t keep[ROOM];
        memcpy(keep, w, 4 * n);
        uint32_t *out = NULL;
        uint64_t size = 0;
        const int changed = gfx_gradients(w, n, &out, &size);
        CHECK(!memcmp(keep, w, 4 * n));
        const uint32_t *s = changed ? out : w;
        if (!changed) CHECK(!out && !size), size = n, clean++;
        else CHECK(size == n + 10u * (uint32_t)changed && out[3] == id + 2u * (uint32_t)changed && !memcmp(out, w, 12) && out[4] == 0);
        // Side by side: the same instructions, but for two pairs before each changed sample
        int seen = 0;
        uint64_t i = 5, o = 5;
        for (; i < n; i += w[i] >> 16) {
            const uint32_t len = w[i] >> 16;
            Pair x, y, gx, gy;
            const int hit = (w[i] & 0xffff) == 88 && w[i + 5] == 4 && find(w, i, w[i + 6], &x) && find(w, i, w[i + 7], &y) && x.type == y.type;
            left += (w[i] & 0xffff) == 88 && !hit;
            if (hit) {
                CHECK(o + 10 + len <= size && s[o] == (5u << 16 | 80) && s[o + 5] == s[o]);
                o += 10, seen++;
                CHECK(find(s, o, s[o + 6], &gx) && find(s, o, s[o + 7], &gy) && gx.type == x.type && gy.type == x.type);
                CHECK(gx.a == x.a && gx.b == y.a && gy.a == x.b && gy.b == y.b);
                CHECK(s[o + 6] >= id && s[o + 7] >= id && !memcmp(s + o, w + i, 24) && !memcmp(s + o + 8, w + i + 8, 4 * (len - 8)));
            } else CHECK(o + len <= size && !memcmp(s + o, w + i, 4 * len));
            o += len;
        }
        CHECK(o == size && seen == changed);
        samples += changed;
        free(out);
        // Cut short or broken: left alone, and nothing beside it is read (the copy ends where the shader does)
        const uint32_t cut = rnd(n);
        uint32_t *part = malloc(4 * cut + 1);
        memcpy(part, w, 4 * cut), out = NULL;
        uint64_t j = 5;
        while (j < cut) j += w[j] >> 16;
        const int some = gfx_gradients(part, cut, &out, &size);
        CHECK(j == cut || !some), CHECK(!some == !out);
        free(out);
        if (cut > 5) part[5] &= 0xffff, out = NULL, CHECK(!gfx_gradients(part, cut, &out, &size) && !out);
        free(part);
    }
    // Ids beyond the end the header gives, and a sample too short for its gradients
    for (int k = 0; k < 5; k++) {
        const uint32_t far = 0x40000000, a[2][4] = {{7, 100, 1, 2}, {7, k == 0 ? far : 101, 3, 4}};
        const uint32_t get[7] = {1, 102, 3, 4, 4, k == 1 ? far : 100, k == 2 ? far : 101};
        n = 5, w[3] = k == 3 ? 100 : 103, round_ = -k;
        op(80, 5, a[0]), op(80, 5, a[1]), op(88, 8 - (k == 4), get);
        if (k == 4) w[n] = 101, w[n - 7] = 7 << 16 | 88;
        uint32_t *out = NULL;
        uint64_t size;
        CHECK(!gfx_gradients(w, n, &out, &size) && !out);
    }
    CHECK(samples > 5000 && left > 2000 && clean > 300);
    printf("gradients: %d samples put right, %d others and %d shaders left alone\n", samples, left, clean);
    return 0;
}
