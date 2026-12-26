// tests/flags_check.py: the flag, carry, division and bit helpers of runtime/cpu_int.h against the definitions of the Arm
// manual, worked out here in 128 bits, for corner values and random ones. Exits 1 when one differs.
#include <stdio.h>

#include "cpu.h"

typedef __int128 s128;
typedef unsigned __int128 u128_t;
typedef struct { uint64_t value; int n, z, c, v; } Result;

static uint64_t mask_of(int bits) { return bits == 64 ? ~0ull : (1ull << bits) - 1; }
static s128 as_signed(uint64_t v, int bits) { return bits == 64 ? (int64_t)v : (int32_t)v; }

// AddWithCarry
static Result add(uint64_t a, uint64_t b, int carry, int bits) {
    a &= mask_of(bits), b &= mask_of(bits);
    u128_t sum = (u128_t)a + b + carry;
    s128 signed_sum = as_signed(a, bits) + as_signed(b, bits) + carry;
    uint64_t value = (uint64_t)sum & mask_of(bits);
    return (Result){value, as_signed(value, bits) < 0, value == 0, value != sum, as_signed(value, bits) != signed_sum};
}

static int holds(Result r, int cc) {
    switch (cc) {
    case 0: return r.z;
    case 1: return !r.z;
    case 2: return r.c;
    case 3: return !r.c;
    case 4: return r.n;
    case 5: return !r.n;
    case 6: return r.v;
    case 7: return !r.v;
    case 8: return r.c && !r.z;
    case 9: return !r.c || r.z;
    case 10: return r.n == r.v;
    case 11: return r.n != r.v;
    case 12: return !r.z && r.n == r.v;
    default: return r.z || r.n != r.v;
    }
}

static uint64_t packed(Result r) { return ((uint64_t)r.n * 8 + r.z * 4 + r.c * 2 + r.v) << 28; }

static long failures;
static void same(const char *what, int detail, uint64_t a, uint64_t b, uint64_t got, uint64_t want) {
    if (got != want && failures++ < 20)
        printf("%s (%d) of %llx and %llx: %llx, not %llx\n", what, detail, (unsigned long long)a, (unsigned long long)b,
               (unsigned long long)got, (unsigned long long)want);
}

static int on_cpu(const Cpu *c, int cc) {
    const int all[] = {COND_EQ(c), COND_NE(c), COND_CS(c), COND_CC(c), COND_MI(c), COND_PL(c), COND_VS(c),
                       COND_VC(c), COND_HI(c), COND_LS(c), COND_GE(c), COND_LT(c), COND_GT(c), COND_LE(c)};
    return all[cc];
}

#define KIND(BITS, NAME, WANT, VALUE)                                                                   \
    do {                                                                                                \
        Result want = WANT;                                                                             \
        Flags f = {0};                                                                                  \
        same(#NAME #BITS, -1, a, b, VALUE, want.value);                                                 \
        same("fnz_" #NAME #BITS, -1, a, b, fnz_##NAME##BITS(&f), packed(want));                         \
        for (int cc = 0; cc < 14; cc++) same("fc_" #NAME #BITS, cc, a, b, fc_##NAME##BITS(&f, cc), holds(want, cc)); \
    } while (0)

#define WITH_CARRY(BITS, NAME, B)                                                                       \
    do {                                                                                                \
        Result want = add(a, B, carry, BITS);                                                           \
        Flags f = {0};                                                                                  \
        Cpu c = {.nzcv = (uint64_t)carry << 29};                                                        \
        same(#NAME #BITS, carry, a, b, NAME##BITS(&c, a, b), want.value);                               \
        same(#NAME #BITS "f", carry, a, b, NAME##BITS##f(carry, a, b), want.value);                     \
        same(#NAME "s" #BITS "f", carry, a, b, NAME##s##BITS##f(&f, carry, a, b), want.value);          \
        same(#NAME "s" #BITS "f flags", carry, a, b, f.nz, packed(want));                               \
        same(#NAME "s" #BITS, carry, a, b, NAME##s##BITS(&c, a, b), want.value);                        \
        same(#NAME "s" #BITS " flags", carry, a, b, c.nzcv, packed(want));                              \
    } while (0)

#define WIDTH(BITS, U)                                                                                  \
    static void width##BITS(uint64_t a, uint64_t b) {                                                   \
        const uint64_t m = mask_of(BITS), x = a & m, y = b & m;                                         \
        KIND(BITS, sub, add(a, ~b, 1, BITS), fsub##BITS(&f, a, b));                                     \
        KIND(BITS, add, add(a, b, 0, BITS), fadd##BITS(&f, a, b));                                      \
        KIND(BITS, logic, ((Result){x, as_signed(x, BITS) < 0, !x, 0, 0}), flogic##BITS(&f, (U)a));     \
        same("nz_sub", BITS, a, b, nz_sub##BITS(a, b), packed(add(a, ~b, 1, BITS)));                    \
        same("nz_add", BITS, a, b, nz_add##BITS(a, b), packed(add(a, b, 0, BITS)));                     \
        Cpu c = {0};                                                                                    \
        same("subs", BITS, a, b, subs##BITS(&c, a, b), (x - y) & m);                                    \
        same("subs flags", BITS, a, b, c.nzcv, packed(add(a, ~b, 1, BITS)));                            \
        same("adds", BITS, a, b, adds##BITS(&c, a, b), (x + y) & m);                                    \
        same("adds flags", BITS, a, b, c.nzcv, packed(add(a, b, 0, BITS)));                             \
        same("logic", BITS, a, b, logic##BITS(&c, a), x);                                               \
        same("logic flags", BITS, a, b, c.nzcv, packed((Result){x, as_signed(x, BITS) < 0, !x, 0, 0})); \
        for (int carry = 0; carry < 2; carry++) {                                                       \
            WITH_CARRY(BITS, adc, b);                                                                   \
            WITH_CARRY(BITS, sbc, ~b);                                                                  \
        }                                                                                               \
        same("udiv", BITS, a, b, udiv##BITS(a, b), y ? x / y : 0);                                      \
        same("sdiv", BITS, a, b, sdiv##BITS(a, b), y ? (uint64_t)(as_signed(x, BITS) / as_signed(y, BITS)) & m : 0); \
        uint64_t turned = 0, leading = 0, copies = 0, r16 = 0, r32 = 0, n = b % BITS;                   \
        for (int i = 0; i < BITS; i++) turned |= (x >> i & 1) << (BITS - 1 - i);                        \
        while (leading < BITS && !(x >> (BITS - 1 - leading) & 1)) leading++;                           \
        while (copies < BITS - 1 && (x >> (BITS - 2 - copies) & 1) == x >> (BITS - 1)) copies++;        \
        for (int i = 0; i < BITS; i += 8) r16 |= (x >> i & 255) << (i ^ 8), r32 |= (x >> i & 255) << (i ^ 24); \
        same("rbit", BITS, a, b, rbit##BITS(a), turned);                                                \
        same("clz", BITS, a, b, clz##BITS(a), leading);                                                 \
        same("cls", BITS, a, b, cls##BITS(a), copies);                                                  \
        same("rev16", BITS, a, b, BITS == 64 ? rev16_64(a) : rev16_32(a), r16);                         \
        if (BITS == 64) same("rev32", BITS, a, b, rev32_64(a), r32);                                    \
        same("ror", BITS, a, b, (U)ROR##BITS((U)a, n), n ? (x >> n | x << (BITS - n)) & m : x);         \
    }
WIDTH(64, uint64_t)
WIDTH(32, uint32_t)

static void packed_flags(void) {
    for (int bits = 0; bits < 16; bits++) {
        Result r = {0, bits >> 3 & 1, bits >> 2 & 1, bits >> 1 & 1, bits & 1};
        Cpu c = {.nzcv = packed(r)};
        Flags f = {.nz = packed(r)};
        same("fnz_nz", bits, 0, 0, fnz_nz(&f), packed(r));
        for (int cc = 0; cc < 14; cc++) {
            same("fc_nz", cc, bits, 0, fc_nz(&f, cc), holds(r, cc));
            same("COND", cc, bits, 0, on_cpu(&c, cc), holds(r, cc));
        }
    }
}

static uint64_t state = 0x9e3779b97f4a7c15ull;
static uint64_t next(void) { return state ^= state << 13, state ^= state >> 7, state ^= state << 17; }

int main(void) {
    static uint64_t corner[200];
    int corners = 0;
    for (int bit = 0; bit < 64; bit += bit % 8 == 7 || bit % 8 == 0 ? 1 : 6)
        for (int near = -1; near < 2; near++) corner[corners++] = (1ull << bit) + near, corner[corners++] = -(1ull << bit) + near;
    long pairs = 0;
    packed_flags();
    for (int i = 0; i < corners; i++)
        for (int j = 0; j < corners; j++, pairs++) width64(corner[i], corner[j]), width32(corner[i], corner[j]);
    for (; pairs < 1000000; pairs++) {
        uint64_t a = next(), b = next();
        if (pairs % 4 == 1) b = a + next() % 3 - 1;                  // neighbours
        if (pairs % 4 == 2) a >>= next() % 64, b >>= next() % 64;    // of any length
        width64(a, b), width32(a, b);
    }
    printf("%ld pairs of operands, %ld mismatches\n", pairs, failures);
    return failures != 0;
}
