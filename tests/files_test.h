// What the C tests of the file system modules share (tests/files_test.py builds and runs them).
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int t_checks, t_fails;
#define CHECK(c, ...) \
    do { \
        __atomic_add_fetch(&t_checks, 1, __ATOMIC_RELAXED); \
        if (!(c) && __atomic_add_fetch(&t_fails, 1, __ATOMIC_RELAXED) <= 20) \
            printf("FAIL %s:%d: %s: ", __FILE__, __LINE__, #c), printf(__VA_ARGS__), putchar('\n'); \
    } while (0)
static inline int t_result(const char *what) {
    printf("%s: %d checks, %d failed\n", what, t_checks, t_fails);
    return t_fails != 0;
}

static inline uint32_t t_rand(uint64_t *s) {   // xorshift: the same numbers on every system
    *s ^= *s << 13, *s ^= *s >> 7, *s ^= *s << 17;
    return (uint32_t)(*s >> 16);
}
static inline uint8_t *t_le(uint8_t *p, uint64_t v, int bytes) {
    for (int i = 0; i < bytes; i++) p[i] = (uint8_t)(v >> 8 * i);
    return p + bytes;
}
