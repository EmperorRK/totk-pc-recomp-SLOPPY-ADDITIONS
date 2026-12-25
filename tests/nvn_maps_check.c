// Runs the two lookup structures of the graphics front end (runtime/nvn_hmap.h, runtime/nvn_pool_index.h) through long
// random lists of calls next to the simplest thing that gives the right answer: an array searched from end to end.
// Prints the first difference and returns 1. Compiled and run by nvn_maps_check.py.
#include <stdio.h>
#include "nvn_hmap.h"
#include "nvn_pool_index.h"

int vk_memx_mode;                                        // memx.h: the inline compare and memcmp take turns
void vk_memx_bad(const char *file, int line, size_t n) { (void)file, (void)line, (void)n; }

static uint64_t seed;
static uint32_t rnd(uint32_t n) {
    seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17;
    return (uint32_t)((seed >> 11) % n);
}
#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); return 1; } } while (0)

enum { KEYS = 700 };
static int released;
static void release(void *v) { (void)v; released++; }

static int map_check(uint32_t klen, int steps) {
    static uint8_t key[KEYS][80];
    static int store[64];
    void *want[KEYS] = {0};
    int n = 0;
    nvn_hmap m;
    nvn_hm_init(&m, klen);
    memset(key, 0, sizeof key);
    for (int i = 0; i < KEYS; i++)                       // keys that differ in one place only, a different one each time
        for (int b = 0, at = i % 2 ? 0 : (int)klen - 2; b < 2; b++) key[i][at + b] = (uint8_t)((i / 2 + 1) >> 8 * b);
    for (int i = 0; i < steps; i++) {
        int filling = i / 1500 % 2 == 0, k = (int)rnd(KEYS);
        uint32_t what = rnd(10);
        if (what < (filling ? 6u : 2u)) {
            void *v = &store[rnd(64)], *old = nvn_hm_put(&m, key[k], v);
            CHECK(old == want[k]);
            n += !old;
            want[k] = v;
        } else if (what < 8) {
            CHECK(nvn_hm_del(&m, key[k]) == want[k]);
            n -= want[k] != NULL;
            want[k] = NULL;
        } else CHECK(nvn_hm_get(&m, key[k]) == want[k]);
        CHECK((int)m.n == n && (!m.cap || m.n < m.cap));
        if (i % 97 == 0) for (int j = 0; j < KEYS; j++) CHECK(nvn_hm_get(&m, key[j]) == want[j]);
        if (i % 7001 == 7000) {
            released = 0;
            nvn_hm_clear(&m, release);
            CHECK(released == n && m.n == 0);
            memset(want, 0, sizeof want);
            n = 0;
            for (int j = 0; j < KEYS; j++) CHECK(!nvn_hm_get(&m, key[j]));
        }
    }
    free(m.keys);
    free(m.vals);
    return 0;
}

// The home slots of keys that differ in a single bit spread evenly: long runs would make every lookup slow.
static int spread_check(void) {
    for (uint32_t len = 4; len <= 80; len += 4) {
        uint8_t used[4096] = {0}, k[80] = {0};
        int hit = 0, n = 0;
        for (uint32_t bit = 0; bit < len * 8; bit++, n++) {
            k[bit / 8] ^= (uint8_t)(1 << bit % 8);
            uint32_t s = (uint32_t)nvn_hm_hash(k, len) & 4095;
            k[bit / 8] ^= (uint8_t)(1 << bit % 8);
            hit += used[s];
            used[s] = 1;
        }
        CHECK(hit * 5 <= n);
    }
    return 0;
}

enum { ENTS = 200 };
static int index_check(int steps) {
    static char id[ENTS];
    pidx x = {0};
    pidx_ent have[ENTS];                                 // in order of insertion
    int n = 0;
    for (int i = 0; i < steps; i++) {
        uint32_t what = rnd(10);
        if (what < 3 && n < ENTS) {
            int k = 0;
            for (int j = 0; j < n; j++) if (have[j].key == &id[k]) k++, j = -1;
            uintptr_t lo = 1000 + rnd(4000);
            pidx_ent e = {.lo = lo, .hi = lo + 1 + rnd(rnd(8) ? 60 : 2000), .base = rnd(99), .buf = &id[k], .gpu = rnd(99), .key = &id[k]};
            CHECK(pidx_insert(&x, &e));
            have[n++] = e;
        } else if (what < 5) {
            int j = (int)rnd(ENTS);
            pidx_ent out;
            const void *key = j < n ? have[j].key : (const void *)&seed;
            CHECK(pidx_remove(&x, key, &out) == (j < n));
            if (j < n) {
                CHECK(out.lo == have[j].lo && out.hi == have[j].hi && out.base == have[j].base && out.gpu == have[j].gpu && out.key == key);
                memmove(&have[j], &have[j + 1], sizeof *have * (size_t)(--n - j));
            }
        }
        CHECK(x.n == n);
        for (int q = 0; q < 8; q++) {
            uintptr_t a = 900 + rnd(4400);
            uint64_t len = rnd(4) ? rnd(40) : 0;
            const pidx_ent *best = NULL;
            for (int j = 0; j < n; j++)
                if (have[j].lo <= a && have[j].hi >= a + len && (!best || have[j].lo >= best->lo)) best = &have[j];
            const pidx_ent *got = pidx_find(&x, a, len);
            CHECK(!got == !best && (!got || got->key == best->key));
        }
        CHECK(!pidx_find(&x, 2000, UINT64_MAX - 10));
    }
    free(x.e);
    free(x.maxhi);
    return 0;
}

int main(void) {
    static const uint32_t len[] = {4, 7, 8, 12, 16, 24, 33, 64, 80};
    for (seed = 1; seed < 4; seed++) {
        uint64_t s = seed;
        vk_memx_mode = (int)(s & 1);
        for (int i = 0; i < 9; i++) if (map_check(len[i], 30000)) return 1;
        if (index_check(30000)) return 1;
        seed = s;
    }
    if (spread_check()) return 1;
    puts("ok");
    return 0;
}
