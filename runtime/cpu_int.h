// Flags, conditions and the integer instructions C has no operator for (part of cpu.h).
#pragma once

// ---------------------------------------------------------------- conditions

// The numbers of the instruction set: each odd one is the opposite of the even one before it.
enum { CC_EQ, CC_NE, CC_CS, CC_CC, CC_MI, CC_PL, CC_VS, CC_VC, CC_HI, CC_LS, CC_GE, CC_LT, CC_GT, CC_LE };

// Whether condition cc holds for four flags that are 0 or 1. With a constant cc only its own arithmetic stays.
CPU_INLINE int cc_holds(int cc, int n, int z, int carry, int overflow) {
    int holds = 0;
    switch (cc >> 1) {
    case CC_EQ >> 1: holds = z; break;
    case CC_CS >> 1: holds = carry; break;
    case CC_MI >> 1: holds = n; break;
    case CC_VS >> 1: holds = overflow; break;
    case CC_HI >> 1: holds = carry & !z; break;
    case CC_GE >> 1: holds = n == overflow; break;
    case CC_GT >> 1: holds = (n == overflow) & !z; break;
    }
    return holds ^ (cc & 1);
}

CPU_INLINE uint64_t nzcv_of(int n, int z, int carry, int overflow) {
    return (uint64_t)n << 31 | (uint64_t)z << 30 | (uint64_t)carry << 29 | (uint64_t)overflow << 28;
}

CPU_INLINE int nzcv_holds(uint64_t nzcv, int cc) {
    if (cc >> 1 == CC_HI >> 1) return ((nzcv >> 29 & 3) == 1) ^ (cc & 1);   // both in one comparison
    return cc_holds(cc, nzcv >> 31 & 1, nzcv >> 30 & 1, nzcv >> 29 & 1, nzcv >> 28 & 1);
}

#define COND_EQ(c) nzcv_holds((c)->nzcv, CC_EQ)
#define COND_NE(c) nzcv_holds((c)->nzcv, CC_NE)
#define COND_CS(c) nzcv_holds((c)->nzcv, CC_CS)
#define COND_CC(c) nzcv_holds((c)->nzcv, CC_CC)
#define COND_MI(c) nzcv_holds((c)->nzcv, CC_MI)
#define COND_PL(c) nzcv_holds((c)->nzcv, CC_PL)
#define COND_VS(c) nzcv_holds((c)->nzcv, CC_VS)
#define COND_VC(c) nzcv_holds((c)->nzcv, CC_VC)
#define COND_HI(c) nzcv_holds((c)->nzcv, CC_HI)
#define COND_LS(c) nzcv_holds((c)->nzcv, CC_LS)
#define COND_GE(c) nzcv_holds((c)->nzcv, CC_GE)
#define COND_LT(c) nzcv_holds((c)->nzcv, CC_LT)
#define COND_GT(c) nzcv_holds((c)->nzcv, CC_GT)
#define COND_LE(c) nzcv_holds((c)->nzcv, CC_LE)

// ---------------------------------------------------------------- arithmetic with flags

// The flags of a function live in a local of this type (recomp/flags.py), and are worked out only where they are read. a and b
// are the operands of the last subtraction or addition, or a is the result of a logic operation; which of these it
// was is in the names the generator picks: fc_<kind>(&F, cc) tests a condition, fnz_<kind>(&F) packs them all. nz has
// packed flags: from FCMP, CCMP, MSR and additions with carry, and where flags of different kinds come together.
typedef struct { uint64_t a, b, nz; } Flags;

CPU_INLINE int fc_nz(const Flags *f, int cc) { return nzcv_holds(f->nz, cc); }
CPU_INLINE uint64_t fnz_nz(const Flags *f) { return f->nz; }

// For operands of BITS bits. A subtraction's conditions are comparisons of its operands, which the host has as such.
#define CPU_FLAGS(BITS, U, S)                                                                                  \
    CPU_INLINE int sub_holds##BITS(int cc, U a, U b) {                                                         \
        S difference;                                                                                          \
        int overflow = __builtin_sub_overflow((S)a, (S)b, &difference), holds = 0;                             \
        switch (cc >> 1) {                                                                                     \
        case CC_EQ >> 1: holds = a == b; break;                                                                \
        case CC_CS >> 1: holds = a >= b; break;                                                                \
        case CC_MI >> 1: holds = difference < 0; break;                                                        \
        case CC_VS >> 1: holds = overflow; break;                                                              \
        case CC_HI >> 1: holds = a > b; break;                                                                 \
        case CC_GE >> 1: holds = (S)a >= (S)b; break;                                                          \
        case CC_GT >> 1: holds = (S)a > (S)b; break;                                                           \
        }                                                                                                      \
        return holds ^ (cc & 1);                                                                               \
    }                                                                                                          \
    CPU_INLINE int add_holds##BITS(int cc, U a, U b) {                                                         \
        U sum = a + b;                                                                                         \
        return cc_holds(cc, (S)sum < 0, sum == 0, sum < a, (S)((sum ^ a) & (sum ^ b)) < 0);                    \
    }                                                                                                          \
    CPU_INLINE uint64_t nz_sub##BITS(U a, U b) {                                                               \
        return nzcv_of(sub_holds##BITS(CC_MI, a, b), a == b, a >= b, sub_holds##BITS(CC_VS, a, b));            \
    }                                                                                                          \
    CPU_INLINE uint64_t nz_add##BITS(U a, U b) {                                                               \
        return nzcv_of(add_holds##BITS(CC_MI, a, b), add_holds##BITS(CC_EQ, a, b), add_holds##BITS(CC_CS, a, b), \
                       add_holds##BITS(CC_VS, a, b));                                                          \
    }                                                                                                          \
    CPU_INLINE uint64_t nz_logic##BITS(U result) { return nzcv_of((S)result < 0, result == 0, 0, 0); }         \
    /* a + b + carry, and its flags in *nz: AddWithCarry of the Arm manual */                                  \
    CPU_INLINE U add_carry##BITS(U a, U b, int carry, uint64_t *nz) {                                          \
        U sum = a + b + (U)carry;                                                                              \
        *nz = nzcv_of((S)sum < 0, sum == 0, carry ? sum <= a : sum < a, (S)((sum ^ a) & (sum ^ b)) < 0);       \
        return sum;                                                                                            \
    }                                                                                                          \
                                                                                                               \
    CPU_INLINE U fsub##BITS(Flags *f, U a, U b) { return f->a = a, f->b = b, a - b; }                          \
    CPU_INLINE U fadd##BITS(Flags *f, U a, U b) { return f->a = a, f->b = b, a + b; }                          \
    CPU_INLINE U flogic##BITS(Flags *f, U result) { return f->a = result, result; }                            \
    CPU_INLINE int fc_sub##BITS(const Flags *f, int cc) { return sub_holds##BITS(cc, (U)f->a, (U)f->b); }      \
    CPU_INLINE int fc_add##BITS(const Flags *f, int cc) { return add_holds##BITS(cc, (U)f->a, (U)f->b); }      \
    CPU_INLINE int fc_logic##BITS(const Flags *f, int cc) {                                                    \
        return cc_holds(cc, (S)f->a < 0, (U)f->a == 0, 0, 0);                                                  \
    }                                                                                                          \
    CPU_INLINE uint64_t fnz_sub##BITS(const Flags *f) { return nz_sub##BITS((U)f->a, (U)f->b); }               \
    CPU_INLINE uint64_t fnz_add##BITS(const Flags *f) { return nz_add##BITS((U)f->a, (U)f->b); }               \
    CPU_INLINE uint64_t fnz_logic##BITS(const Flags *f) { return nz_logic##BITS((U)f->a); }                    \
    /* a - b - 1 + carry is a + ~b + carry */                                                                  \
    CPU_INLINE U adc##BITS##f(int carry, U a, U b) { return a + b + (U)carry; }                                \
    CPU_INLINE U sbc##BITS##f(int carry, U a, U b) { return a + (U)~b + (U)carry; }                            \
    CPU_INLINE U adcs##BITS##f(Flags *f, int carry, U a, U b) { return add_carry##BITS(a, b, carry, &f->nz); } \
    CPU_INLINE U sbcs##BITS##f(Flags *f, int carry, U a, U b) { return add_carry##BITS(a, (U)~b, carry, &f->nz); } \
                                                                                                               \
    /* The same on the Cpu's own flags, as recomp/lifter.py writes a single instruction */                     \
    static inline U subs##BITS(Cpu *c, U a, U b) { return c->nzcv = nz_sub##BITS(a, b), a - b; }               \
    static inline U adds##BITS(Cpu *c, U a, U b) { return c->nzcv = nz_add##BITS(a, b), a + b; }               \
    static inline U logic##BITS(Cpu *c, U result) { return c->nzcv = nz_logic##BITS(result), result; }         \
    static inline U adc##BITS(Cpu *c, U a, U b) { return adc##BITS##f(COND_CS(c), a, b); }                     \
    static inline U sbc##BITS(Cpu *c, U a, U b) { return sbc##BITS##f(COND_CS(c), a, b); }                     \
    static inline U adcs##BITS(Cpu *c, U a, U b) { return add_carry##BITS(a, b, COND_CS(c), &c->nzcv); }       \
    static inline U sbcs##BITS(Cpu *c, U a, U b) { return add_carry##BITS(a, (U)~b, COND_CS(c), &c->nzcv); }   \
                                                                                                               \
    /* Division: by zero gives zero, and the lowest number by -1 itself, where the host would trap */          \
    static inline U udiv##BITS(U a, U b) { return b ? a / b : 0; }                                             \
    static inline U sdiv##BITS(U a, U b) {                                                                     \
        if (b + 1 < 2) return b & -a;   /* 0 or -1 */                                                          \
        return (U)((S)a / (S)b);                                                                               \
    }

CPU_FLAGS(64, uint64_t, int64_t)
CPU_FLAGS(32, uint32_t, int32_t)
#undef CPU_FLAGS

// ---------------------------------------------------------------- bits

#define ROR64(v, n) __builtin_rotateright64(v, n)
#define ROR32(v, n) __builtin_rotateright32(v, n)

static inline uint64_t clz64(uint64_t v) { return v ? (uint64_t)__builtin_clzll(v) : 64; }
static inline uint32_t clz32(uint32_t v) { return v ? (uint32_t)__builtin_clz(v) : 32; }
static inline uint64_t cls64(uint64_t v) { return __builtin_clrsbll((int64_t)v); }   // copies of the sign bit below it
static inline uint32_t cls32(uint32_t v) { return __builtin_clrsb((int32_t)v); }
static inline uint64_t rbit64(uint64_t v) { return __builtin_bitreverse64(v); }
static inline uint32_t rbit32(uint32_t v) { return __builtin_bitreverse32(v); }

// The bytes of each 16 or 32 bits turned round: those of the whole number, then the parts put back in their places
static inline uint32_t rev16_32(uint32_t v) { return ROR32(__builtin_bswap32(v), 16); }
static inline uint64_t rev32_64(uint64_t v) { return ROR64(__builtin_bswap64(v), 32); }
static inline uint64_t rev16_64(uint64_t v) {
    return (uint64_t)rev16_32((uint32_t)(v >> 32)) << 32 | rev16_32((uint32_t)v);
}
