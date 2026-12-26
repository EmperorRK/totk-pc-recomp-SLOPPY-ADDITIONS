// Decoding ASTC pictures on several threads (runtime/tex_astc_mt.c) gives what one thread gives, for pictures of all
// shapes, from several callers at once, and nothing is written beside a picture. Large pictures are really shared out,
// small ones stay with their caller.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"
#include "tex.h"

#define CHECK(c) ((c) ? (void)0 : (printf("astc_mt_test.c:%d: %s\n", __LINE__, #c), fflush(stdout), _Exit(1)))
void rt_log(const char *f, ...) { (void)f; }

// The decoder of the test: a texel is made of its block, its place in it and the size, so a wrong strip shows. It also
// notes which threads work, and takes its time over large pictures so that others get a turn.
static uint32_t seen[64], strips_done;
static void work(const uint8_t *blocks, uint32_t w, uint32_t h, uint32_t bw, uint32_t bh, bool srgb, uint8_t *out) {
    const uint32_t across = (w + bw - 1) / bw;
    for (uint32_t y = 0; y < h; y++)
        for (uint32_t x = 0; x < w; x++, out += 4) {
            const uint8_t *b = blocks + 16 * ((size_t)(y / bh) * across + x / bw);
            const uint8_t t[4] = {b[0], b[15], (uint8_t)(x % bw + 16 * (y % bh)), (uint8_t)(b[7] + srgb)};
            memcpy(out, t, 4);
        }
}
void astc_decode_ldr(const uint8_t *blocks, uint32_t w, uint32_t h, uint32_t bw, uint32_t bh, bool srgb, uint8_t *out) {
    const uint32_t me = plat_thread_id();
    __atomic_add_fetch(&strips_done, 1, __ATOMIC_SEQ_CST);
    for (int i = 0; i < 64; i++) {
        uint32_t free = 0;
        if (__atomic_load_n(&seen[i], __ATOMIC_SEQ_CST) == me || __atomic_compare_exchange_n(&seen[i], &free, me, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST) || free == me) break;
    }
    work(blocks, w, h, bw, bh, srgb, out);
}

static uint32_t threads_seen(void) { uint32_t n = 0; while (n < 64 && seen[n]) n++; return n; }

enum { SIDE = 700, ROOM = SIDE * SIDE * 4 + 64 };
static const uint8_t SIZES[][2] = {{4, 4}, {5, 4}, {5, 5}, {6, 5}, {8, 5}, {8, 8}, {10, 5}, {10, 10}, {12, 10}, {12, 12}};

static uint32_t turns(uint64_t seed, int n) {
    uint8_t *blocks = malloc(SIDE * SIDE), *want = malloc(ROOM), *got = malloc(ROOM);
    uint32_t large = 0;
    for (int k = 0; k < n; k++) {
#define RND(m) (seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17, (uint32_t)(seed >> 20) % (m))
        const uint8_t *s = SIZES[RND(10)];
        uint32_t w = 1 + RND(SIDE), h = 1 + RND(SIDE);
        if (!RND(6)) w = 1 + RND(8);
        if (!RND(6)) h = 1 + RND(16);
        const bool srgb = RND(2);
        const size_t size = (size_t)w * h * 4, bytes = 16 * (size_t)((w + s[0] - 1) / s[0]) * ((h + s[1] - 1) / s[1]);
        for (size_t i = 0; i < bytes; i += 8) { RND(1); memcpy(blocks + i, &seed, 8); }
        memset(want, 0xc3, size + 64), memset(got, 0xc3, size + 64);
        work(blocks, w, h, s[0], s[1], srgb, want);
        astc_decode_ldr_mt(blocks, w, h, s[0], s[1], srgb, got);
        CHECK(!memcmp(want, got, size + 64));
        large += bytes >= 16 * 1024;
    }
    free(blocks), free(want), free(got);
    return large;
}

static void caller(void *arg) { turns((uintptr_t)arg * 7919 + 5, 250); }

int main(void) {
    uint8_t few[16 * 1023] = {1}, out[1023 * 16 * 4];
    astc_decode_ldr_mt(few, 1023 * 4, 4, 4, 4, 0, out);          // one row of blocks
    astc_decode_ldr_mt(few, 31 * 4, 33 * 4, 4, 4, 0, out);       // 1023 blocks
    astc_decode_ldr_mt(few, 0, 9, 4, 4, 0, out), astc_decode_ldr_mt(few, 9, 0, 4, 4, 0, out);
    CHECK(strips_done == 4 && threads_seen() == 1);              // each whole, by the caller
    astc_decode_ldr_mt(few, 9, 9, 0, 4, 0, out), astc_decode_ldr_mt(few, 9, 9, 4, 0, 0, out);
    CHECK(strips_done == 4);
    turns(99, 40);                                               // the helpers are there now, and asleep
    plat_sleep_ms(50);
    memset(seen, 0, sizeof seen), strips_done = 0;
    const uint32_t large = turns(88172645463325252ull, 400), threads = threads_seen(), limit = plat_cpu_usable();
    CHECK(large > 100 && threads <= 8 && (limit <= 3 || (threads > 1 && strips_done > 400 + large)));
    PlatThread *t[4];
    for (uintptr_t i = 0; i < 4; i++) CHECK((t[i] = plat_thread_new(caller, (void *)(i + 1), "caller")) != NULL);
    for (int i = 0; i < 4; i++) plat_thread_join(t[i]);
    printf("astc_mt: 1400 pictures as one thread makes them, %u in the first 400 large enough to share, %u threads\n", large, threads);
    return 0;
}
