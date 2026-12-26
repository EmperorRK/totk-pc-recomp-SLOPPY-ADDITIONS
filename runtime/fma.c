// fma and fmaf for hosts without an FMA instruction (the x86-64-v2 build, docs/building.md).
//
// The AArch64 multiply-adds round once. runtime/simd_fp.h computes them with __builtin_elementwise_fma, for which clang
// calls these two functions when the target has no FMA3. The C library's versions are not used: the UCRT documents its
// fallback as wrong by up to half a unit in the last place.
//
// Both answer what the vfmadd instruction of an x86-64-v3 host answers under the same MXCSR, so the helpers behave alike
// in both builds: the rounding mode of RC, denormal operands read as zero under DAZ, tiny results replaced by zero under
// FTZ, where tiny is judged after rounding to full precision. Of a NaN only that it is one is promised (the helpers
// replace NaNs by the ones Arm gives), and the exception flags are not kept.
#include <stdint.h>

#if defined(__x86_64__) && !defined(__FMA__)

#include <immintrin.h>

typedef unsigned __int128 u128;

enum { MXCSR_DAZ = 0x0040, MXCSR_FTZ = 0x8000 };
enum { ROUND_NEAREST, ROUND_DOWN, ROUND_UP, ROUND_ZERO };   // MXCSR.RC, bits 13 and 14

static inline uint64_t bits_of(double x) {
    uint64_t b;
    __builtin_memcpy(&b, &x, 8);
    return b;
}

static inline double from_bits(uint64_t b) {
    double x;
    __builtin_memcpy(&x, &b, 8);
    return x;
}

// The product of two floats is exact in a double, so only the sum and the conversion round. Two directed roundings in
// a row equal one. Two to nearest do not: there the sum is rounded to odd instead (Boldo and Melquiond, "Emulation of
// FMA and correctly rounded sums"): when it is inexact, the last bit is set, which keeps it off the halfway points of a
// float. No value here is a denormal double, so DAZ and FTZ act only on the operands and the final conversion.
float fmaf(float x, float y, float z) {
    double a = (double)x * y, b = z, sum = a + b;
    if ((_mm_getcsr() >> 13 & 3) == ROUND_NEAREST) {
        double b_part = sum - a, lost = (a - (sum - b_part)) + (b - b_part);   // sum + lost is a + b exactly
        uint64_t bits = bits_of(sum);
        // An infinite sum makes lost a NaN, which is neither above nor below zero
        if ((lost > 0 || lost < 0) && !(bits & 1)) sum = from_bits((lost > 0) == (sum > 0) ? bits + 1 : bits - 1);
    }
    return (float)sum;
}

// A finite double other than zero as significand * 2^exponent, the significand's highest bit being bit 52
typedef struct { uint64_t significand; int exponent; } Parts;

static inline Parts take_apart(uint64_t bits) {
    uint64_t fraction = bits & 0xfffffffffffffull;
    int biased = bits >> 52 & 0x7ff;
    if (biased) return (Parts){fraction | 1ull << 52, biased - 1075};
    int up = __builtin_clzll(fraction) - 11;
    return (Parts){fraction << up, -1074 - up};
}

// v >> n; bits shifted out leave a one in the lowest place, so that rounding still sees them
static inline uint64_t shift_sticky(uint64_t v, unsigned n) {
    if (n > 63) return v != 0;
    uint64_t kept = v >> n;
    return kept | (kept << n != v);
}

// (-1)^sign * m * 2^(biased - 1086) as a double, with the highest bit of m set. biased is the exponent field of the result
// if that is a normal number.
static __attribute__((noinline)) double round_and_pack(uint64_t sign, uint64_t m, int biased, unsigned csr) {
    unsigned mode = csr >> 13 & 3;
    // The 11 lowest bits go. Added before the cut, this rounds.
    uint64_t round = mode == ROUND_NEAREST ? 0x400 : mode == (sign ? ROUND_DOWN : ROUND_UP) ? 0x7ff : 0;
    if (biased < 1) {
        int reaches_normal = biased == 0 && m > UINT64_MAX - round;
        if (csr & MXCSR_FTZ && !reaches_normal) return from_bits(sign);
        m = shift_sticky(m, 1 - biased);
        biased = 1;   // its highest bit is now missing, which the addition below makes the field 0
    }
    uint64_t cut = m & 0x7ff, rounded = (m >> 11) + ((cut + round) >> 11);
    if (mode == ROUND_NEAREST && cut == 0x400) rounded &= ~1ull;
    uint64_t bits = ((uint64_t)(biased - 1) << 52) + rounded;   // the highest bit, or a carry, moves the exponent up
    if (bits >= 0x7ffull << 52) bits = (0x7ffull << 52) - (round == 0);
    return from_bits(sign | bits);
}

double fma(double x, double y, double z) {
    unsigned csr = _mm_getcsr();
    uint64_t bx = bits_of(x), by = bits_of(y), bz = bits_of(z);
    const uint64_t magnitude = ~0ull >> 1, infinity = 0x7ffull << 52;
    uint64_t zero_below = csr & MXCSR_DAZ ? 1ull << 52 : 1;   // the smallest magnitude that is not read as zero
    uint64_t ax = bx & magnitude, ay = by & magnitude, az = bz & magnitude;
    if (ax >= infinity || ay >= infinity || az >= infinity) {
        // A finite product must not become infinite by its own rounding
        return ax >= infinity || ay >= infinity ? x * y + z : z + z;
    }
    if (ax < zero_below || ay < zero_below) return x * y + z;   // the product is an exact zero
    uint64_t sign = (bx ^ by) & ~magnitude, sign_z = bz & ~magnitude;
    if (az < zero_below) return x * y;

    // Both terms in 128 bits with their highest bit at 124 or 125, which leaves room for the carry of the sum. The one with
    // the smaller exponent moves right. Bits are only lost in that when the terms are so far apart that their
    // difference keeps all but one of its places, far more than a double has.
    Parts px = take_apart(ax), py = take_apart(ay), pz = take_apart(az);
    u128 product = (u128)(px.significand << 10) * (py.significand << 10), addend;
    uint64_t top = pz.significand << 8;   // the lower half of the addend is zero
    int exponent = px.exponent + py.exponent - 20, down = exponent - (pz.exponent - 72);
    if (down >= 64) {
        addend = shift_sticky(top, down - 64);
    } else if (down >= 0) {
        addend = (u128)(top >> down) << 64 | top << 1 << (63 - down);
    } else {
        exponent += -down;
        uint64_t high = product >> 64, low = product;
        if (down > -64) {
            product = (u128)(high >> -down) << 64 | high << (64 + down) | shift_sticky(low, -down);
        } else {
            product = shift_sticky(high, -down - 64) | (low != 0);
        }
        addend = (u128)top << 64;
    }
    u128 sum;
    if (sign == sign_z) {
        sum = product + addend;
    } else if (product == addend) {
        return (csr >> 13 & 3) == ROUND_DOWN ? -0.0 : 0.0;
    } else if (product > addend) {
        sum = product - addend;
    } else {
        sum = addend - product;
        sign = sign_z;
    }
    uint64_t high = sum >> 64, low = sum;
    if (!high) high = low, low = 0, exponent -= 64;
    int up = __builtin_clzll(high);
    if (up) high = high << up | low >> (64 - up), low <<= up;
    high |= low != 0;
    int biased = exponent - up + 64 + 1086;
    if (biased < 1 || biased > 2046) return round_and_pack(sign, high, biased, csr);
    // Neither tiny nor too large: converting the integer rounds in the mode of MXCSR, and the exponent is put right
    // afterwards. The integer is halved to fit its sign, 2^62 (exponent field 1085) or more.
    int64_t half = high >> 1 | (high & 1);
    return from_bits(bits_of((double)(sign ? -half : half)) + ((uint64_t)(biased - 1085) << 52));
}

#endif
