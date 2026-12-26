// Conversions between half, single and double precision (part of simd.h). FPCR.FZ flushes single and double operands and
// results, never half ones.
#pragma once

// ---------------------------------------------------------------- single and double

COLD double widened_nan(const Cpu *c, float x) { return nan_of_s(c, &x, 1); }

// The host keeps sign and upper fraction bits of a NaN and makes it quiet, as Arm does without FPCR.DN. Both read a denormal
// operand as zero under FPCR.FZ.
CPU_INLINE double simd_s2d(Cpu *c, float x) {
    double r = x;
    return __builtin_expect(r != r, 0) ? widened_nan(c, x) : r;
}

COLD_ALL float narrowed_exactly(const Cpu *c, double x) {
#pragma STDC FENV_ACCESS ON
    if (x != x) return (float)nan_of_d(c, &x, 1);
    if (c->fpcr & FPCR_FZ && __builtin_fabs(x) < 0x1p-126) return (float)__builtin_copysign(0, x);   // tiny before rounding
    unsigned was = rounding_begin(c);
    volatile double operand = x;
    volatile float r = (float)operand;
    rounding_end(was);
    return r;
}
// The check is that of a product in simd_fp.h: no NaN, no rounding mode but the nearest, no doubt whether the result is tiny
CPU_INLINE float simd_d2s(Cpu *c, double x) {
    float r = (float)x, size = __builtin_fabsf(r), t = c->fp_th_s[0];
    return __builtin_expect((size < t) | (size > t), 1) ? r : narrowed_exactly(c, x);
}

// FCVTXN rounds to odd whatever FPCR says: toward zero, and the last bit set if that lost anything
COLD float simd_d2s_odd(Cpu *c, double x) {
#pragma STDC FENV_ACCESS ON
    if (x != x || (c->fpcr & FPCR_FZ && __builtin_fabs(x) < 0x1p-126)) return narrowed_exactly(c, x);
    unsigned was = _mm_getcsr();
    _mm_setcsr(was | HOST_RC);
    volatile double operand = x;
    volatile float r = (float)operand;
    rounding_end(was);
    return from_s(bits_s(r) | (r != x));
}

// ---------------------------------------------------------------- half precision
// The hosts of the v2 build have no instructions for it.

// Four halves, in the lower 16 bits of each lane. Their exponent and fraction are moved to a float's place, and the exponent
// gets the other bias. Without the highest exponent for infinities and NaNs (FPCR.AHP) that is all for it.
CPU_INLINE vf32 from_halves(const Cpu *c, vu32 h) {
    const uint32_t bias = (127 - 15) << 23, infinity = 0x7c00;
    vu32 size = h & 0x7fff, sign = (h & 0x8000) << 16, r = (size << 13) + bias;
    vu32 zero_exponent = (vu32)(size < 0x400);
    vf32 denormal = (vf32)(r + (1 << 23)) - 0x1p-14f;   // taken as 1.fraction * 2^-14, and the one taken off again
    r = (r & ~zero_exponent) | ((vu32)denormal & zero_exponent);
    if (!(c->fpcr & FPCR_AHP)) {
        vu32 is_nan = (vu32)(size > infinity);
        r += (vu32)(size >= infinity) & bias;
        r |= is_nan & 0x400000;
        if (c->fpcr & FPCR_DN) r = (r & ~is_nan) | (is_nan & 0x7fc00000), sign &= ~is_nan;
    }
    return (vf32)(r | sign);
}
CPU_INLINE float simd_h2s(Cpu *c, uint16_t h) { return from_halves(c, (vu32){h})[0]; }
CPU_INLINE double simd_h2d(Cpu *c, uint16_t h) { return simd_h2s(c, h); }

// A half from a double: how many units of its last place the number is, rounded in the FPCR mode. Added to the exponent, the
// count also brings the leading one along, and carries into the next exponent where it was rounded up to that.
static __attribute__((noinline)) uint16_t simd_dd2h(Cpu *c, double x) {
    x = flush_fz_d(c, x);
    uint64_t b = bits_d(x), infinity = 0x7c00;
    uint16_t sign = b >> 63 << 15;
    int no_infinity = !!(c->fpcr & FPCR_AHP);
    if (x != x) return no_infinity ? sign : c->fpcr & FPCR_DN ? 0x7e00 : sign | 0x7e00 | (b >> 42 & 0x3ff);
    int exponent = (int)(b >> 52 & 0x7ff) - 1023;
    if (exponent == 1024) return sign | (no_infinity ? 0x7fff : infinity);
    if (exponent < -14) exponent = -14;   // denormal halves have the unit of the smallest normal ones
    double units = x * from_d((uint64_t)(1023 + 10 - exponent) << 52);
    uint64_t size = ((uint64_t)(exponent + 14) << 10) + (uint64_t)__builtin_fabs(integral_d(c, units, ROUND_FPCR));
    if (no_infinity) return sign | (size > 0x7fff ? 0x7fff : size);
    int mode = fpcr_rounding(c), away = mode == ROUND_N || mode == (sign ? ROUND_M : ROUND_P);
    return sign | (size < infinity ? size : infinity - !away);
}
CPU_INLINE uint16_t simd_s2h(Cpu *c, float x) { return simd_dd2h(c, x); }

// ---------------------------------------------------------------- vectors

// FCVTL of halves (size 0) or singles, from the lower or the upper half of the register
CPU_INLINE u128 longer_floats(Cpu *c, int size, vu64 v, int part) {
    vu64 half = {v[part]};
    if (size == 0) return (u128)from_halves(c, CVT(lower16((u128)half), vu32));
    vf32 x = (vf32)half;
    vf64 r = (vf64)_mm_cvtps_pd((__m128)x);
    if (__builtin_expect(c->fpcr & FPCR_DN, 0)) r[0] = simd_s2d(c, x[0]), r[1] = simd_s2d(c, x[1]);
    return (u128)r;
}
#define sv_fcvtl(c, size, part, d, n) VSET(d, longer_floats(c, size, VREG(vu64, n), part))

// FCVTN to halves (size 0) or singles, and FCVTXN
CPU_INLINE uint64_t shorter_floats(Cpu *c, int size, int odd, u128 v) {
    if (size == 0) {
        vf32 x = (vf32)v;
        uint64_t r = 0;
        UNROLLED for (int i = 0; i < 4; i++) r |= (uint64_t)simd_s2h(c, x[i]) << (16 * i);
        return r;
    }
    vf64 x = (vf64)v;
    vf32 r = (vf32)_mm_cvtpd_ps((__m128d)x), size_of = __builtin_elementwise_abs(r), t = *(const vf32 *)c->fp_th_s;
    if (odd) r[0] = simd_d2s_odd(c, x[0]), r[1] = simd_d2s_odd(c, x[1]);
    else if (__builtin_expect(_mm_movemask_ps((__m128)((size_of < t) | (size_of > t))) != 15, 0))
        r[0] = narrowed_exactly(c, x[0]), r[1] = narrowed_exactly(c, x[1]);
    return ((vu64)r)[0];
}
#define sv_fcvtn(c, size, part, odd, d, n)                                                                      \
    do {                                                                                                        \
        uint64_t half_ = shorter_floats(c, size, odd, VGET(n));                                                 \
        VSET(d, (u128)((part) ? (vu64){VS64(d), half_} : (vu64){half_}));                                       \
    } while (0)
