// Runs runtime/vk_uboverlay.c against a model that keeps the newest bytes, the real buffer and the scratch memory byte
// by byte. Any clang: clang -O1 -g -fsanitize=undefined -Iruntime tests/uboverlay_test.c runtime/vk_uboverlay.c -o t && ./t
#include "vk_uboverlay.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SPACE 1024u
#define BASE 0x7000000000ull
#define SCRATCH (1u << 22)
static uint8_t real[SPACE], newest[SPACE], landed[SPACE], *scratch;
static uint64_t rng = 88172645463325252ull, seen[4], calls_n;
static uint32_t rnd(uint32_t n) { rng ^= rng << 13, rng ^= rng >> 7, rng ^= rng << 17; return (uint32_t)(rng >> 20) % n; }

#define CHECK(c) do { if (!(c)) { printf("line %d: %s (step %llu)\n", __LINE__, #c, (unsigned long long)step); exit(1); } } while (0)
static uint64_t step;

static void copy(void *ctx, void *src, uint64_t so, void *dst, uint64_t d, uint64_t n) {
    (void)ctx;
    CHECK(src == scratch && dst == real && d + n <= SPACE);
    for (uint64_t i = 0; i < n; i++) { CHECK(!landed[d + i]); landed[d + i] = 1; }   // no two copies of a flush overlap
    memcpy(real + d, scratch + so, n);
    calls_n++;
}

static void flush(UboOverlay *u) {
    memset(landed, 0, sizeof landed);
    ubo_flush(u, copy, 0);
    CHECK(!memcmp(real, newest, SPACE));
    CHECK(!u->n && !u->npending);
}

int main(void) {
    static UboOverlay u;
    scratch = malloc(SCRATCH);
    uint32_t top = 0;
    ubo_reset(&u);
    for (step = 0; step < 3000000; step++) {
        uint32_t lo = rnd(SPACE), n = 1 + rnd(rnd(4) ? 48 : 400), op = rnd(1000);
        if (rnd(2)) lo &= ~15u;
        if (lo + n > SPACE) n = SPACE - lo;
        uint64_t A = BASE + lo, Z = A + n, gen = u.gen;
        if (top + n + 256 > SCRATCH || op < 2) { flush(&u); ubo_reset(&u); top = 0; continue; }   // next submission
        if (op < 450) {                                          // a uniform update
            top = (top + 255) & ~(rnd(4) ? 255u : 0u);
            for (uint32_t i = 0; i < n; i++) scratch[top + i] = (uint8_t)rnd(256);
            if (ubo_fits(&u, A, Z)) {
                ubo_put(&u, A, Z, scratch, top, real, lo);
                CHECK(u.gen != gen);
                memcpy(newest + lo, scratch + top, n);
            } else {                                             // the old path: flush, then copy at once
                ubo_retire(&u, A, Z);
                flush(&u);
                memcpy(real + lo, scratch + top, n), memcpy(newest + lo, scratch + top, n);
            }
            top += n;
        } else if (op < 470) {                                   // a storage write: the pending copies first
            if (ubo_pending_hits(&u, A, Z)) flush(&u);
            else for (uint32_t i = 0; i < u.n; i++) CHECK(!u.seg[i].pending || u.seg[i].hi <= A || u.seg[i].lo >= Z);
            for (uint32_t i = 0; i < n; i++) real[lo + i] = newest[lo + i] = (uint8_t)rnd(256);
            ubo_foreign(&u, A, Z);
            CHECK(ubo_foreign_hits(&u, A, Z) && !ubo_fits(&u, A, Z));
        } else if (op < 480) flush(&u);
        else {                                                   // a binding
            uint64_t serial = 0, off = 0;
            void *src = 0;
            UboHit h = ubo_lookup(&u, A, Z, rnd(2) ? 1 : 16, &serial, &src, &off);
            seen[h]++;
            CHECK(u.gen == gen);
            if (h == UBO_MISS) CHECK(!memcmp(real + lo, newest + lo, n));
            else CHECK(serial && serial <= u.serial);
            if (h == UBO_DIRECT) CHECK(src == scratch && !memcmp(scratch + off, newest + lo, n));
        }
        for (uint32_t i = 1; i < u.n; i++) CHECK(u.seg[i - 1].hi <= u.seg[i].lo && u.seg[i].lo < u.seg[i].hi);
    }
    // A full list refuses an update instead of overrunning
    ubo_reset(&u);
    uint32_t k = 0;
    for (; ubo_fits(&u, BASE + 32ull * k, BASE + 32ull * k + 8); k++) ubo_put(&u, BASE + 32ull * k, BASE + 32ull * k + 8, 0, 0, 0, 0);
    CHECK(k == UBO_SEGS - 1);
    for (uint32_t i = 0; i <= UBO_FOREIGN; i++) ubo_foreign(&u, BASE + (1u << 20) + i, BASE + (1u << 20) + i + 1);
    CHECK(ubo_foreign_hits(&u, 0, 1));
    printf("ok: %llu steps, bindings %llu real, %llu direct, %llu merged, %llu copies\n", (unsigned long long)step,
           (unsigned long long)seen[0], (unsigned long long)seen[1], (unsigned long long)seen[2], (unsigned long long)calls_n);
    return 0;
}
