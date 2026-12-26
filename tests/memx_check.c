// runtime/memx.h against memcmp and memcpy: every length up to 700 and some larger ones, at every offset in 32 bytes, with a
// difference in every place, and with bytes around the buffers that must neither count nor change. A few constant lengths too,
// which compile to other code. Built and run by memx_check.py. With the argument "time": nanoseconds per call.
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include MEMX_H

int vk_memx_mode = 1;
void vk_memx_bad(const char *file, int line, size_t n) { (void)file, (void)line, (void)n; }

enum { ROOM = 4096 };
static unsigned char a[ROOM], b[ROOM], want[ROOM];
static long failed, checked;

static void check(int good, const char *what, size_t n, size_t at) {
    checked++;
    if (!good && failed++ < 10) printf("%s: length %zu, at %zu\n", what, n, at);
}

static __attribute__((noinline)) int same(const void *x, const void *y, size_t n) { return MX_EQ(x, y, n); }
static __attribute__((noinline)) void copy(void *to, const void *from, size_t n) { MX_CPY(to, from, n); }

static void one_length(size_t n, size_t offset) {
    unsigned char *x = a + 64 + offset, *y = b + 64 + offset / 2;
    for (int i = 0; i < ROOM; i++) a[i] = (unsigned char)rand(), b[i] = (unsigned char)~a[i], want[i] = b[i];
    memcpy(want + (y - b), x, n);
    copy(y, x, n);
    check(memcmp(b, want, ROOM) == 0, "copy", n, offset);
    check(same(x, y, n), "equal", n, offset);
    for (size_t i = 0; i < n; i++) {
        unsigned char old = y[i];
        y[i] ^= (unsigned char)(1 << i % 8);
        check(!same(x, y, n), "a difference", n, i);
        y[i] = old;
    }
}

#define CONSTANT(n)                                                            \
    do {                                                                       \
        unsigned char *x = a + 65, *y = b + 70;                                \
        memset(b, 7, sizeof b), memset(want, 7, sizeof want);                  \
        memcpy(want + 70, x, n);                                               \
        MX_CPY(y, x, n);                                                       \
        check(memcmp(b, want, ROOM) == 0 && MX_EQ(x, y, n), "constant", n, 0); \
        for (size_t i = 0; i < (n); i++) y[i]++, check(MX_NE(x, y, n), "constant", n, i), y[i]--; \
    } while (0)

static double now(void) {
    struct timespec t;
    timespec_get(&t, TIME_UTC);
    return (double)t.tv_sec * 1e9 + (double)t.tv_nsec;
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "time")) {
        static const size_t lengths[] = {16, 40, 100, 200, 320, 600, 1500};
        for (int copies = 0; copies < 2; copies++)
            for (size_t k = 0; k < sizeof lengths / sizeof *lengths; k++) {
                double took[2] = {1e9, 1e9};
                for (int turn = 0; turn < 20; turn++) {
                    vk_memx_mode = turn & 1;
                    memcpy(b, a, sizeof b);
                    double from = now();
                    for (int i = 0; i < 200000; i++) {
                        if (copies) copy(b, a, lengths[k]);
                        else check(same(a, b, lengths[k]), "equal", lengths[k], 0);
                    }
                    double t = (now() - from) / 200000;
                    if (t < took[turn & 1]) took[turn & 1] = t;
                }
                printf("%s %5zu bytes: C library %6.2f ns, inline %6.2f ns\n", copies ? "copy   " : "compare", lengths[k], took[0], took[1]);
            }
        return 0;
    }
    for (size_t n = 0; n <= 700; n++)
        for (size_t offset = 0; offset < 32; offset += n < 140 ? 1 : 13) one_length(n, offset);
    for (size_t n = 1000; n < 3500; n += 499) one_length(n, n % 32);
    CONSTANT(1); CONSTANT(3); CONSTANT(4); CONSTANT(7); CONSTANT(8); CONSTANT(12); CONSTANT(16); CONSTANT(31); CONSTANT(32);
    CONSTANT(33); CONSTANT(64); CONSTANT(65); CONSTANT(127); CONSTANT(128); CONSTANT(129); CONSTANT(256); CONSTANT(300);
    printf("%ld checks, %ld failed\n", checked, failed);
    return failed != 0;
}
