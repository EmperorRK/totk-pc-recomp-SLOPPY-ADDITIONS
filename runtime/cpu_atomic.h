// Exclusive and atomic memory instructions (part of cpu.h).
#pragma once

// The exclusive monitor. A load-exclusive notes its address and what it read, and the store-exclusive is a
// compare-and-swap against that value. It answers 1, failure, without a load from the same address before it, or when
// the memory holds something else by now. Unlike the hardware's, it does not notice a value that was changed and changed
// back (tests/excl_mt.py shows it); the game's locks do not depend on that. CLREX and a store leave NO_RESERVATION.
#define NO_RESERVATION (~0ull)

CPU_INLINE int excl_claim(Cpu *c, uint64_t a) {
    if (c->excl_addr != a) return 0;
    c->excl_addr = NO_RESERVATION;
    return 1;
}

#define CPU_ATOMIC(BITS)                                                                                        \
    static inline uint64_t lda##BITS(uint64_t a) {                                                              \
        return __atomic_load_n((uint##BITS##_t *)(uintptr_t)a, __ATOMIC_ACQUIRE);                               \
    }                                                                                                           \
    static inline void stl##BITS(uint64_t a, uint64_t v) {                                                      \
        __atomic_store_n((uint##BITS##_t *)(uintptr_t)a, (uint##BITS##_t)v, __ATOMIC_RELEASE);                  \
    }                                                                                                           \
    static inline uint64_t ldx##BITS(Cpu *c, uint64_t a) {                                                      \
        uint64_t seen = lda##BITS(a);                                                                           \
        c->excl_addr = a;                                                                                       \
        return c->excl_val = seen;                                                                              \
    }                                                                                                           \
    static inline uint32_t stx##BITS(Cpu *c, uint64_t a, uint64_t v) {                                          \
        uint##BITS##_t seen = (uint##BITS##_t)c->excl_val;                                                      \
        return !excl_claim(c, a) ||                                                                             \
               !__atomic_compare_exchange_n((uint##BITS##_t *)(uintptr_t)a, &seen, (uint##BITS##_t)v, 0,        \
                                            __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);                                \
    }                                                                                                           \
    CPU_LSE_PICK(BITS, smax, (int##BITS##_t)was > (int##BITS##_t)v)                                             \
    CPU_LSE_PICK(BITS, smin, (int##BITS##_t)was < (int##BITS##_t)v)                                             \
    CPU_LSE_PICK(BITS, umax, was > v)                                                                           \
    CPU_LSE_PICK(BITS, umin, was < v)

// LDSMAX and its like of ARMv8.1, which code reaches only behind a check for them. Memory keeps its value where KEEP holds
// and becomes v otherwise; the answer is what it was. (LDADD, SWP and the others are __atomic builtins: recomp/lifter.py.)
#define CPU_LSE_PICK(BITS, NAME, KEEP)                                                                          \
    static inline uint##BITS##_t atomic_##NAME##BITS(uint64_t a, uint##BITS##_t v) {                            \
        uint##BITS##_t *p = (uint##BITS##_t *)(uintptr_t)a, was = __atomic_load_n(p, __ATOMIC_RELAXED);         \
        while (!__atomic_compare_exchange_n(p, &was, (KEEP) ? was : v, 1, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED)); \
        return was;                                                                                             \
    }

CPU_ATOMIC(8)
CPU_ATOMIC(16)
CPU_ATOMIC(32)
CPU_ATOMIC(64)
#undef CPU_ATOMIC
#undef CPU_LSE_PICK

// The pair of two X registers, one access of 16 bytes (CMPXCHG16B). A pair of W registers goes through ldx64 and stx64.
static inline __uint128_t ldxp128(Cpu *c, uint64_t a) {
    __uint128_t seen = __atomic_load_n((__uint128_t *)(uintptr_t)a, __ATOMIC_ACQUIRE);
    c->excl_addr = a;
    c->excl_val = (uint64_t)seen;
    c->excl_val_hi = (uint64_t)(seen >> 64);
    return seen;
}

static inline uint32_t stxp128(Cpu *c, uint64_t a, uint64_t low, uint64_t high) {
    __uint128_t seen = (__uint128_t)c->excl_val_hi << 64 | c->excl_val, v = (__uint128_t)high << 64 | low;
    return !excl_claim(c, a) || !__atomic_compare_exchange_n((__uint128_t *)(uintptr_t)a, &seen, v, 0,
                                                             __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}
