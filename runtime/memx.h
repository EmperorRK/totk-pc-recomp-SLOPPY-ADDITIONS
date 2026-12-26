// Comparing and copying a few hundred bytes without a call. The replay does both thousands of times a frame, with
// pipeline states, shader answers and descriptor signatures, where the C library's functions spend more on getting started
// than on the work.
//
//   MX_EQ(a, b, n), MX_NE    whether n bytes are the same; not which side is greater
//   MX_CPY(to, from, n)      memcpy: the two do not overlap
//
// TOTK_MEMX (vk_memx_init): 1 is this file's code, the default. 0 is the C library's. check takes the C library's answer,
// compares this file's with it and has vk_memx_bad log a difference. Before vk_memx_init it is the C library.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

extern int vk_memx_mode;   // -1 before vk_memx_init, 0 off, 1 on, 2 check
void vk_memx_init(void);
void vk_memx_bad(const char *file, int line, size_t n);

#define MEMX_INLINE static inline __attribute__((always_inline))

typedef uint64_t MemxBlock32 __attribute__((vector_size(32), aligned(1), may_alias));
typedef uint64_t MemxBlock16 __attribute__((vector_size(16), aligned(1), may_alias));
typedef uint64_t __attribute__((aligned(1), may_alias)) MemxBlock8;
typedef uint32_t __attribute__((aligned(1), may_alias)) MemxBlock4;
typedef uint16_t __attribute__((aligned(1), may_alias)) MemxBlock2;
typedef uint8_t MemxBlock1;

// A length is done with the largest blocks it holds, one from the start and one that ends at its end. They overlap where the
// length is less than two of them, so nothing is left over and no loop over single bytes is needed. Where n is a constant,
// one case remains.
#define MEMX_SMALL(n, ends)                             \
    if ((n) >= 32) ends(MemxBlock32, __builtin_reduce_or) \
    if ((n) >= 16) ends(MemxBlock16, __builtin_reduce_or) \
    if ((n) >= 8) ends(MemxBlock8, )                    \
    if ((n) >= 4) ends(MemxBlock4, )                    \
    if ((n) >= 2) ends(MemxBlock2, )                    \
    if ((n) >= 1) ends(MemxBlock1, )
#define MEMX_AT(T, p, at) (*(T *)((p) + (at)))
#define MEMX_LAST(T, n) ((n) - sizeof(T))

// Whether the four blocks at these offsets are the same on both sides, with one branch for all
MEMX_INLINE int memx_same4(const char *a, const char *b, size_t i, size_t j, size_t k, size_t l) {
#define DIFFER(at) (MEMX_AT(const MemxBlock32, a, at) ^ MEMX_AT(const MemxBlock32, b, at))
    return __builtin_reduce_or(DIFFER(i) | DIFFER(j) | DIFFER(k) | DIFFER(l)) == 0;
#undef DIFFER
}

MEMX_INLINE int memx_same(const void *one, const void *other, size_t n) {
    const char *a = one, *b = other;
    if (n > 64) {
        if (n < 128) return memx_same4(a, b, 0, 32, n - 64, n - 32);
        for (size_t at = 0; at < n - 128; at += 128)
            if (!memx_same4(a, b, at, at + 32, at + 64, at + 96)) return 0;
        return memx_same4(a, b, n - 128, n - 96, n - 64, n - 32);
    }
#define SAME_ENDS(T, any)                                                                                       \
    return any((MEMX_AT(const T, a, 0) ^ MEMX_AT(const T, b, 0)) |                                              \
               (MEMX_AT(const T, a, MEMX_LAST(T, n)) ^ MEMX_AT(const T, b, MEMX_LAST(T, n)))) == 0;
    MEMX_SMALL(n, SAME_ENDS)
#undef SAME_ENDS
    return 1;
}

MEMX_INLINE void memx_copy(void *to_, const void *from_, size_t n) {
    char *to = to_;
    const char *from = from_;
    if (n > 64) {
        const MemxBlock32 before_last = MEMX_AT(const MemxBlock32, from, n - 64), last = MEMX_AT(const MemxBlock32, from, n - 32);
        for (size_t at = 0; at < n - 64; at += 64) {
            __asm__("" : "+r"(to));   // clang would see a memcpy in the loop, and call it
            const MemxBlock32 x = MEMX_AT(const MemxBlock32, from, at), y = MEMX_AT(const MemxBlock32, from, at + 32);
            MEMX_AT(MemxBlock32, to, at) = x, MEMX_AT(MemxBlock32, to, at + 32) = y;
        }
        MEMX_AT(MemxBlock32, to, n - 64) = before_last, MEMX_AT(MemxBlock32, to, n - 32) = last;
        return;
    }
#define COPY_ENDS(T, any)                                                                                       \
    {                                                                                                           \
        const T first = MEMX_AT(const T, from, 0), last = MEMX_AT(const T, from, MEMX_LAST(T, n));              \
        MEMX_AT(T, to, 0) = first, MEMX_AT(T, to, MEMX_LAST(T, n)) = last;                                      \
        return;                                                                                                 \
    }
    MEMX_SMALL(n, COPY_ENDS)
#undef COPY_ENDS
}

MEMX_INLINE int memx_same_by_mode(const void *a, const void *b, size_t n, const char *file, int line) {
    if (vk_memx_mode == 1) return memx_same(a, b, n);
    int same = memcmp(a, b, n) == 0;
    if (vk_memx_mode == 2 && memx_same(a, b, n) != same) vk_memx_bad(file, line, n);
    return same;
}
MEMX_INLINE void memx_copy_by_mode(void *to, const void *from, size_t n) {
    if (vk_memx_mode == 1) memx_copy(to, from, n);
    else memcpy(to, from, n);
}

#define MX_EQ(a, b, n) memx_same_by_mode(a, b, n, __FILE__, __LINE__)
#define MX_NE(a, b, n) (!MX_EQ(a, b, n))
#define MX_CPY(to, from, n) memx_copy_by_mode(to, from, n)
