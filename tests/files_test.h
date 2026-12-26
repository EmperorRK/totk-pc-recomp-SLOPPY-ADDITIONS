// What the C tests of the file system modules share (tests/files_test.py builds and runs them).
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int t_checks, t_fails;
#define CHECK(c, ...) \
    ((void)({ \
        __atomic_add_fetch(&t_checks, 1, __ATOMIC_RELAXED); \
        if (!(c) && __atomic_add_fetch(&t_fails, 1, __ATOMIC_RELAXED) <= 20) \
            printf("FAIL %s:%d: %s: ", __FILE__, __LINE__, #c), printf(__VA_ARGS__), putchar('\n'); \
    }))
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

#ifdef T_HOST   // what a module of the runtime asks of the rest of the game
#include <stdarg.h>
#include "host.h"
static char t_log[4096];   // the last lines the module logged
static inline void t_said(const char *f, va_list a) {
    char line[1024];
    vsnprintf(line, sizeof line, f, a);
    if (strlen(t_log) + strlen(line) + 2 > sizeof t_log) *t_log = 0;
    strcat(t_log, line), strcat(t_log, "\n");
}
void rt_log(const char *f, ...) {
    va_list a;
    va_start(a, f), t_said(f, a), va_end(a);
}
void rt_fatal(const char *f, ...) {
    va_list a;
    va_start(a, f), printf("FATAL "), vprintf(f, a), va_end(a);
    printf("\n"), fflush(stdout);
    _Exit(9);
}
#endif
