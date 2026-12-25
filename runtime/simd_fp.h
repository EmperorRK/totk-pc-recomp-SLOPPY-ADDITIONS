// The FP helpers of one precision. simd.h includes this for FP_BITS 32 and 64, and FN(name) is name_s or name_d. There is no
// guard against that, and the macros of the precision end with the file.
#if FP_BITS == 32
#define FN(name) SIMD_JOIN(name, s)
#define T float
#define U uint32_t
#define VT vf32
#define VU vu32
#define VS vs32
#define LANES 4
#define FRACTION 23
#else
#define FN(name) SIMD_JOIN(name, d)
#define T double
#define U uint64_t
#define VT vf64
#define VU vu64
#define VS vs64
#define LANES 2
#define FRACTION 52
#endif
#define SIGN ((U)1 << (FP_BITS - 1))
#define SMALLEST_NORMAL ((U)1 << FRACTION)                 // as bits, like the next three
#define INFINITE (SIGN - SMALLEST_NORMAL)
#define QUIET ((U)1 << (FRACTION - 1))
#define DEFAULT_NAN (INFINITE | QUIET)
#define EACH_LANE(i) _Pragma("clang loop unroll(full)") for (int i = 0; i < LANES; i++)

CPU_INLINE U FN(bits)(T x) { return ((union { T value; U bits; }){x}).bits; }
CPU_INLINE T FN(from)(U bits) { return ((union { U bits; T value; }){bits}).value; }
CPU_INLINE T FN(neg)(T x) { return FN(from)(FN(bits)(x) ^ SIGN); }
CPU_INLINE VT FN(vneg)(VT v) { return (VT)((VU)v ^ SIGN); }
CPU_INLINE VT FN(vsplat)(VT v, int lane, int Q) { return (VT)(Q || LANES == 2 ? (VU){} + ((VU)v)[lane] : (VU){((VU)v)[lane], ((VU)v)[lane]}); }

// ---------------------------------------------------------------- denormal numbers

// Zero in place of a denormal number, with its sign. The asm statement keeps clang from turning the test of the bits into
// an FP comparison, which reads denormal numbers as zero itself when FPCR.FZ is set.
CPU_INLINE T FN(flushed)(T x) {
    U b = FN(bits)(x);
    __asm__("" : "+r"(b));
    return FN(from)(b & INFINITE ? b : b & SIGN);
}
CPU_INLINE VT FN(vflushed)(VT v) {
    VU b = (VU)v;
    __asm__("" : "+x"(b));
    return (VT)(b & ((VU)((b & INFINITE) != 0) | SIGN));
}
CPU_INLINE T FN(flush_fz)(const Cpu *c, T x) { return c->fpcr & FPCR_FZ ? FN(flushed)(x) : x; }
CPU_INLINE VT FN(vflush_fz)(const Cpu *c, VT v) { return c->fpcr & FPCR_FZ ? FN(vflushed)(v) : v; }

// ---------------------------------------------------------------- NaNs

CPU_INLINE int FN(is_signalling)(T x) { return x != x && !(FN(bits)(x) & QUIET); }

// The NaN an operation on n operands gives: the first signalling one among them, made quiet; else the first quiet one; the
// default one if there is none, as the operation was invalid then, or if FPCR.DN is set
COLD T FN(nan_of)(const Cpu *c, const T *operands, int n) {
    if (c->fpcr & FPCR_DN) return FN(from)(DEFAULT_NAN);
    for (int i = 0; i < n; i++)
        if (FN(is_signalling)(operands[i])) return FN(from)(FN(bits)(operands[i]) | QUIET);
    for (int i = 0; i < n; i++)
        if (operands[i] != operands[i]) return operands[i];
    return FN(from)(DEFAULT_NAN);
}

// ---------------------------------------------------------------- arithmetic

// The operations as the host computes them, on one element or on vectors: `number` makes a constant of the operands' kind.
// FMADD is a + b * d. FRECPS is 2 + a * b and FRSQRTS (3 + a * b) / 2, with the first operand negated by the
// caller, as the manual does before it looks for NaNs.
#define FP_COMPUTE(op, a, b, d, number, fma)                                                                    \
    ((op) == FOP_ADD ? (a) + (b) : (op) == FOP_SUB ? (a) - (b) : (op) == FOP_DIV ? (a) / (b)                    \
     : (op) == FOP_NMUL ? -((a) * (b)) : (op) == FOP_SQRT ? __builtin_elementwise_sqrt(a)                       \
     : (op) == FOP_ABD ? __builtin_elementwise_abs((a) - (b)) : (op) == FOP_MADD ? fma(b, d, a)                 \
     : (op) == FOP_RECPS ? fma(a, b, number(2)) : (op) == FOP_RSQRTS ? fma(a, b, number(3)) * number(0.5)       \
     : (a) * (b))
#define ONE_NUMBER(x) ((T)(x))
#define VECTOR_NUMBER(x) ((VT){} + (T)(x))

// Without FMA in the host, clang calls fma or fmaf (fma.c) for every lane. Four floats are quicker here: the products are
// exact as doubles, and the sums are rounded to odd before they become floats (fma.c fmaf has the reason). This is
// for rounding to nearest only.
#if !defined(__FMA__) && FP_BITS == 32
typedef double Doubles4 __attribute__((vector_size(32)));
typedef int64_t Longs4 __attribute__((vector_size(32)));
CPU_INLINE vf32 vfma_nearest(vf32 x, vf32 y, vf32 z) {
    Doubles4 product = CVT(x, Doubles4) * CVT(y, Doubles4), addend = CVT(z, Doubles4), sum = product + addend;
    Doubles4 added = sum - product, lost = (product - (sum - added)) + (addend - added);
    Longs4 bits = (Longs4)sum, away = (lost > 0) == (sum > 0);   // -1 where the exact sum is farther from zero
    bits += ((lost < 0) | (lost > 0)) & ((bits & 1) - 1) & (-2 * away - 1);
    return CVT((Doubles4)bits, vf32);
}
#define VECTOR_FMA vfma_nearest
#else
#define VECTOR_FMA __builtin_elementwise_fma
#endif

// The exact answer to every case, for one element: any rounding mode, NaNs, tiny results.
COLD_ALL T FN(exact)(Cpu *c, int op, T a, T b, T d) {
#pragma STDC FENV_ACCESS ON
    const T x[] = {FN(flush_fz)(c, a), FN(flush_fz)(c, b), FN(flush_fz)(c, d)};
    int operands = op == FOP_SQRT ? 1 : op == FOP_MADD ? 3 : 2, has_nan = 0;
    for (int i = 0; i < operands; i++) has_nan |= x[i] != x[i];
    unsigned was = rounding_begin(c);
    volatile T va = x[0], vb = x[1], vd = x[2], result;
    if (op == FOP_RSQRTS && !has_nan) {
        // 3 + a * b may be too large where its half is not. So the larger operand is halved first, unless both are small:
        // then nothing is lost either way.
        if (__builtin_fabs(va) < 1) va = x[1], vb = x[0];
        if (__builtin_fabs(va) >= 1) result = __builtin_elementwise_fma((T)(va * (T)0.5), (T)vb, (T)1.5);
        else result = __builtin_elementwise_fma((T)va, (T)vb, (T)3) * (T)0.5;
    } else {
        result = FP_COMPUTE(op, (T)va, (T)vb, (T)vd, ONE_NUMBER, __builtin_elementwise_fma);
    }
    T r = result;
    if (r != r) {
        if (!has_nan && op == FOP_MULX) r = FN(from)(((FN(bits)(a) ^ FN(bits)(b)) & SIGN) | FN(bits)(2));   // 0 * infinity
        else if (!has_nan && op == FOP_RECPS) r = 2;
        else if (!has_nan && op == FOP_RSQRTS) r = 1.5;
        else if (op == FOP_MADD && !(x[1] != x[1]) && !(x[2] != x[2]) && !FN(is_signalling)(x[0]) && (T)(vb * vd) != (T)(vb * vd))
            r = FN(from)(DEFAULT_NAN);   // 0 * infinity is invalid, whatever quiet NaN is added
        else r = FN(nan_of)(c, x, operands);
        if (op == FOP_NMUL) r = FN(neg)(r);
        if (op == FOP_ABD) r = FN(from)(FN(bits)(r) & ~SIGN);
    } else if (c->fpcr & FPCR_FZ && __builtin_fabs(r) <= FN(from)(SMALLEST_NORMAL) && op != FOP_RSQRTS) {
        // Tiny results are zero, where tiny is judged before rounding: a result rounded up to the smallest normal number
        // counts, which the host does not flush. Rounded toward zero, it shows.
        _mm_setcsr(_mm_getcsr() | HOST_RC);
        result = FP_COMPUTE(op, (T)va, (T)vb, (T)vd, ONE_NUMBER, __builtin_elementwise_fma);
        if (__builtin_fabs(result) < FN(from)(SMALLEST_NORMAL)) r = FN(from)(FN(bits)(r) & SIGN);
    }
    rounding_end(was);
    return r;
}

// Whether the host's result r is Arm's too. It is not, or may not be, when it is a NaN, when it is the smallest normal number
// and may have been a tiny one before rounding (FPCR.FZ), and when FPCR asks for another rounding mode. All in one
// comparison: the threshold t (cpu.h rt_fpcr_threshold) is the smallest normal number, or a NaN in another mode.
// - A sum, a difference and a root are never rounded to the smallest normal number from below: sums of that size are exact,
//   and the root of a normal number is far above it. For them it is enough that r and t are numbers.
// - FRSQRTS can overflow where Arm's halved sum does not, so that infinity is looked at as well: r - r is a NaN then.
// Minima and maxima are apart (minmax). RT_FPNATIVE, on in the builds, takes the host's result of the plain operations as it is.
// Under the FPCR the game runs with, only the bits of NaNs and results at the edge of the tiny ones can differ.
#ifndef FP_CHECKED   // once for both precisions
#define FP_SUM_LIKE(op) ((op) == FOP_ADD || (op) == FOP_SUB || (op) == FOP_ABD || (op) == FOP_SQRT)
#ifdef RT_FPNATIVE
#define FP_CHECKED(op) ((op) > FOP_MADD)
#else
#define FP_CHECKED(op) 1
#endif
#endif

// The lower and the higher of two numbers, as FMIN and FMAX have it: -0 is below +0. The host's instruction gives the second
// operand when both are zero, so with either order of the operands the two results differ in just the sign.
CPU_INLINE VT FN(minmax)(const Cpu *c, int op, VT a, VT b) {
    int max = op == FOP_MAX || op == FOP_MAXNM;
#if FP_BITS == 32
    __m128 x = (__m128)a, y = (__m128)b;
    VT r = max ? (VT)_mm_and_ps(_mm_max_ps(x, y), _mm_max_ps(y, x)) : (VT)_mm_or_ps(_mm_min_ps(x, y), _mm_min_ps(y, x));
#else
    __m128d x = (__m128d)a, y = (__m128d)b;
    VT r = max ? (VT)_mm_and_pd(_mm_max_pd(x, y), _mm_max_pd(y, x)) : (VT)_mm_or_pd(_mm_min_pd(x, y), _mm_min_pd(y, x));
#endif
    return FN(vflush_fz)(c, r);
}
// With a NaN among the operands. The NM forms leave out a quiet one beside a number.
COLD_ALL T FN(minmax_nan)(Cpu *c, int op, T a, T b) {
    const T x[] = {FN(flush_fz)(c, a), FN(flush_fz)(c, b)};
    if (x[0] == x[0] && x[1] == x[1]) return FN(minmax)(c, op, (VT){a}, (VT){b})[0];
    if (op == FOP_MAXNM || op == FOP_MINNM)
        for (int i = 0; i < 2; i++)
            if (x[i] == x[i] && !FN(is_signalling)(x[1 - i])) return x[i];
    return FN(nan_of)(c, x, 2);
}

// Operation op, a constant, on one element
CPU_INLINE T FN(op)(Cpu *c, int op, T a, T b, T d) {
    if (op >= FOP_MAX) {
        if (__builtin_expect(__builtin_isunordered(a, b), 0)) return FN(minmax_nan)(c, op, a, b);
        return FN(minmax)(c, op, (VT){a}, (VT){b})[0];
    }
    T r = FP_COMPUTE(op, a, b, d, ONE_NUMBER, __builtin_elementwise_fma), size = __builtin_elementwise_abs(r);
    T t = FN(c->fp_th)[0];
    int good = !FP_CHECKED(op) ? 1
             : FP_SUM_LIKE(op) ? !__builtin_isunordered(r, t)
             : op == FOP_RSQRTS ? !__builtin_isunordered(r - r, t) : (size < t) | (size > t);
    return __builtin_expect(good, 1) ? r : FN(exact)(c, op, a, b, op == FOP_MADD ? d : a);
}

// The same on every lane, after a vector operation of which a lane needs it. The operands wait in c->fp_arg: vectors as
// arguments would cost the caller stack space for copies, on Windows.
COLD_ALL VT FN(vexact)(Cpu *c, int op) {
    const VT *x = (const VT *)c->fp_arg;
    VT r;
    for (int i = 0; i < LANES; i++)
        r[i] = op >= FOP_MAX ? FN(minmax_nan)(c, op, x[0][i], x[1][i]) : FN(exact)(c, op, x[0][i], x[1][i], x[2][i]);
    return r;
}

CPU_INLINE VT FN(vop)(Cpu *c, int op, VT a, VT b, VT d) {
    VT r = op >= FOP_MAX ? FN(minmax)(c, op, a, b) : FP_COMPUTE(op, a, b, d, VECTOR_NUMBER, VECTOR_FMA);
    VT size = __builtin_elementwise_abs(r), t = *(const VT *)FN(c->fp_th);
    VS good = op >= FOP_MAX ? (a == a) & (b == b)
            : FP_SUM_LIKE(op) ? (r == r) & (t == t)
            : op == FOP_RSQRTS ? (r - r == 0) & (t == t) : (size < t) | (size > t);
    if (!FP_CHECKED(op)) return r;
#if FP_BITS == 32
    int all_good = _mm_movemask_ps((__m128)good) == 15;
#else
    int all_good = _mm_movemask_pd((__m128d)good) == 3;
#endif
    if (__builtin_expect(all_good, 1)) return r;
    VT *operands = (VT *)c->fp_arg;
    operands[0] = a, operands[1] = b;
    if (op == FOP_MADD) operands[2] = d;
    return FN(vexact)(c, op);
}

// ---------------------------------------------------------------- comparisons
// The host reads denormal numbers as zero in these when FPCR.FZ is set, as Arm does.

// FCMP: the flags for equal, less, greater, and unordered
CPU_INLINE uint64_t FN(cmp)(Cpu *c, T a, T b) {
    (void)c;
    if (a == b) return 6u << 28;
    if (a < b) return 8u << 28;
    return a > b ? 2u << 28 : 3u << 28;
}

// FCMEQ, FCMGE, FCMGT and, of the absolute values, FACGE and FACGT (op 0 to 4): all bits of a lane where it holds
CPU_INLINE VU FN(vcmp)(Cpu *c, int op, VT a, VT b) {
    (void)c;
    if (op > 2) a = __builtin_elementwise_abs(a), b = __builtin_elementwise_abs(b);
    return (VU)(op == 0 ? a == b : op & 1 ? a >= b : a > b);
}

// ---------------------------------------------------------------- rounding, to and from integers

// To an integral value. In the FPCR mode, the usual one comes first.
#define FP_ROUND(x, rounding)                                                                                   \
    ((rounding) == ROUND_N ? __builtin_elementwise_rint(x) : (rounding) == ROUND_P ? __builtin_elementwise_ceil(x) \
     : (rounding) == ROUND_M ? __builtin_elementwise_floor(x) : (rounding) == ROUND_Z ? __builtin_elementwise_trunc(x) \
     : __builtin_elementwise_round(x))
CPU_INLINE VT FN(vintegral)(const Cpu *c, VT v, int rounding) {
    if (rounding >= ROUND_FPCR) {   // FRINTX and FRINTI
        rounding = fpcr_rounding(c);
        if (__builtin_expect(rounding == ROUND_N, 1)) return FP_ROUND(v, ROUND_N);
    }
    // A denormal number becomes zero by itself, except away from zero
    if (rounding == ROUND_P || rounding == ROUND_M) v = FN(vflush_fz)(c, v);
    return FP_ROUND(v, rounding);
}
CPU_INLINE T FN(integral)(const Cpu *c, T x, int rounding) {
    if (rounding >= ROUND_FPCR) return FN(vintegral)(c, (VT){x}, rounding)[0];
    if (rounding == ROUND_P || rounding == ROUND_M) x = FN(flush_fz)(c, x);
    return FP_ROUND(x, rounding);
}

// The host makes a NaN quiet and keeps the rest of it, which is right without FPCR.DN
CPU_INLINE T FN(frint)(Cpu *c, T x, int rounding) {
    T r = FN(integral)(c, x, rounding);
    return __builtin_expect(r != r, 0) ? FN(nan_of)(c, &x, 1) : r;
}
CPU_INLINE VT FN(vfrint)(Cpu *c, VT v, int rounding) {
    VT r = FN(vintegral)(c, v, rounding);
    if (__builtin_expect(c->fpcr & FPCR_DN, 0)) r = (VT)(((VU)r & (VU)(r == r)) | (DEFAULT_NAN & (VU)(r != r)));
    return r;
}

#define TWO_TO(n) ((T)((u128)1 << (n)))   // n up to 64

// What x, outside the integers of `bits` bits, becomes: the nearest one, and zero for a NaN
COLD uint64_t FN(out_of_range)(T x, int bits, int is_unsigned) {
    if (x != x) return 0;
    if (!is_unsigned) return x < 0 ? 1ull << (bits - 1) : low_bits(bits - 1);
    if (x <= 0) return 0;
    return x < TWO_TO(bits) ? (uint64_t)x : low_bits(bits);
}

// To an integer of `bits` bits, or to fixed point with `fraction` bits after the point. The host's conversion gives the
// lowest integer for everything out of range. Unsigned numbers go through a signed one of 64 bits, where the lower
// half of the unsigned 64-bit ones are.
#if FP_BITS == 32
#define HOST_TO_INT32(x) _mm_cvttss_si32(_mm_set_ss(x))
#define HOST_TO_INT64(x) _mm_cvttss_si64(_mm_set_ss(x))
#else
#define HOST_TO_INT32(x) _mm_cvttsd_si32(_mm_set_sd(x))
#define HOST_TO_INT64(x) _mm_cvttsd_si64(_mm_set_sd(x))
#endif
CPU_INLINE uint64_t FN(toint)(Cpu *c, T x, int rounding, int fraction, int bits, int is_unsigned) {
    if (fraction) x *= TWO_TO(fraction);
    if (rounding != ROUND_Z) x = FN(integral)(c, x, rounding);
    if (bits == 32 && !is_unsigned) {
        int32_t r = HOST_TO_INT32(x);
        if (__builtin_expect(r != INT32_MIN, 1)) return (uint32_t)r;
    } else {
        int64_t r = HOST_TO_INT64(x);
        if (__builtin_expect(bits == 32 ? !((uint64_t)r >> 32) : is_unsigned ? r >= 0 : r != INT64_MIN, 1)) return r;
    }
    return FN(out_of_range)(x, bits, is_unsigned);
}
CPU_INLINE VU FN(vtoint)(Cpu *c, VT v, int rounding, int fraction, int is_unsigned) {
#if FP_BITS == 32
    VT x = fraction ? v * TWO_TO(fraction) : v;
    if (rounding != ROUND_Z) x = FN(vintegral)(c, x, rounding);
    if (!is_unsigned) {   // the lowest integer becomes the highest where x is above all of them, and zero for a NaN
        VS r = (VS)_mm_cvttps_epi32((__m128)x) ^ (VS)(x >= TWO_TO(31));
        return (VU)(r & (VS)(x == x));
    }
    x = (VT)_mm_max_ps((__m128)x, _mm_setzero_ps());   // zero for a NaN as well
    VU upper_half = (VU)(x >= TWO_TO(31)), too_large = (VU)(x >= TWO_TO(32));
    VT rest = x - (VT)(upper_half & (VU)((VT){} + TWO_TO(31)));
    return ((VU)_mm_cvttps_epi32((__m128)rest) ^ (upper_half & SIGN)) | too_large;
#else
    VU r;
    EACH_LANE(i) r[i] = FN(toint)(c, v[i], rounding, fraction, FP_BITS, is_unsigned);
    return r;
#endif
}

// From an integer, rounded in the FPCR mode. The scaling of fixed point is exact.
#define FP_FROM_INTEGER(v, bits, is_unsigned)                                                                   \
    ((is_unsigned) ? (bits) == 32 ? (T)(uint32_t)(v) : (T)(uint64_t)(v) : (bits) == 32 ? (T)(int32_t)(v) : (T)(int64_t)(v))
COLD T FN(fromint_directed)(const Cpu *c, uint64_t v, int bits, int is_unsigned) {
#pragma STDC FENV_ACCESS ON
    unsigned was = rounding_begin(c);
    volatile uint64_t integer = v;
    volatile T r = FP_FROM_INTEGER(integer, bits, is_unsigned);
    rounding_end(was);
    return r;
}
CPU_INLINE T FN(fromint)(Cpu *c, uint64_t v, int bits, int is_unsigned, int fraction) {
    int exact = bits < FRACTION;
    T r = exact || __builtin_expect(fpcr_rounding(c) == ROUND_N, 1) ? FP_FROM_INTEGER(v, bits, is_unsigned)
                                                                    : FN(fromint_directed)(c, v, bits, is_unsigned);
    return fraction ? r * (1 / TWO_TO(fraction)) : r;
}
CPU_INLINE VT FN(vfromint)(Cpu *c, VU v, int fraction, int is_unsigned) {
    VT r = is_unsigned ? CVT(v, VT) : CVT((VS)v, VT);
    if (__builtin_expect(fpcr_rounding(c) != ROUND_N, 0))
        for (int i = 0; i < LANES; i++) r[i] = FN(fromint_directed)(c, v[i], FP_BITS, is_unsigned);
    return fraction ? r * (1 / TWO_TO(fraction)) : r;
}

// ---------------------------------------------------------------- estimates

// FRECPE and FRSQRTE have 8 fraction bits, and are the same for all operands of an interval: 1/x and 1/sqrt(x) of its middle,
// rounded to nearest (the manual's tables; simd_int.h reciprocal_estimate). The intervals come from the upper 8 or 7
// fraction bits. No middle has its result near enough to a rounding boundary for the host's own rounding to matter.
#define KEEP_FRACTION(b, n) ((b) & ~(((U)1 << (FRACTION - (n))) - 1))
#define MIDDLE(b, n) (KEEP_FRACTION(b, n) | (U)1 << (FRACTION - 1 - (n)))
#define ROUND_FRACTION(b, n) KEEP_FRACTION((b) + ((U)1 << (FRACTION - 1 - (n))), n)
CPU_INLINE T FN(reciprocal)(T x) { return FN(from)(ROUND_FRACTION(FN(bits)(1 / FN(from)(MIDDLE(FN(bits)(x), 8))), 8)); }
CPU_INLINE T FN(root_reciprocal)(T x) {
    return FN(from)(ROUND_FRACTION(FN(bits)(1 / __builtin_elementwise_sqrt(FN(from)(MIDDLE(FN(bits)(x), 7)))), 8));
}

// For any operand. Those too small or too large for the above are brought to the middle of the range by 2^64 (2^128 would do
// as well), and the result, which has 9 bits, is put right exactly.
#define TWO_64 ((T)0x1p64)
COLD T FN(recpe_any)(const Cpu *c, T x) {
#pragma STDC FENV_ACCESS ON
    if (x != x) return FN(nan_of)(c, &x, 1);
    T size = FN(flush_fz)(c, __builtin_elementwise_abs(x)), r;
    int negative = FN(bits)(x) >> (FP_BITS - 1);
    U limit = INFINITE - 2 * SMALLEST_NORMAL;   // from this on the reciprocal is a denormal number
    if (FN(bits)(size) == INFINITE) {
        r = 0;
    } else if (size == 0) {
        r = FN(from)(INFINITE);
    } else if (FN(bits)(size) < SMALLEST_NORMAL / 4) {   // more than the largest number: rounded in the FPCR mode
        int mode = fpcr_rounding(c), away = mode == ROUND_N || mode == (negative ? ROUND_M : ROUND_P);
        r = FN(from)(INFINITE - !away);
    } else if (FN(bits)(size) >= limit) {
        r = c->fpcr & FPCR_FZ ? 0 : FN(reciprocal)(size / TWO_64) / TWO_64;
    } else {
        r = FN(reciprocal)(size * TWO_64) * TWO_64;
    }
    return negative ? FN(neg)(r) : r;
}
COLD T FN(rsqrte_any)(const Cpu *c, T x) {
#pragma STDC FENV_ACCESS ON
    if (x != x) return FN(nan_of)(c, &x, 1);
    T flushed = FN(flush_fz)(c, x);
    if (FN(bits)(flushed) << 1 == 0) return FN(from)((FN(bits)(x) & SIGN) | INFINITE);
    if (x < 0) return FN(from)(DEFAULT_NAN);
    if (FN(bits)(x) == INFINITE) return 0;
    return FN(root_reciprocal)(x * TWO_64) * (T)0x1p32;   // a denormal number
}

CPU_INLINE T FN(recpe)(Cpu *c, T x) {
    U size = FN(bits)(x) & ~SIGN;
    int usual = size - SMALLEST_NORMAL < INFINITE - 3 * SMALLEST_NORMAL;
    return __builtin_expect(usual, 1) ? FN(reciprocal)(x) : FN(recpe_any)(c, x);
}
CPU_INLINE T FN(rsqrte)(Cpu *c, T x) {
    int usual = FN(bits)(x) - SMALLEST_NORMAL < INFINITE - SMALLEST_NORMAL;   // a normal number above zero
    return __builtin_expect(usual, 1) ? FN(root_reciprocal)(x) : FN(rsqrte_any)(c, x);
}

CPU_INLINE int FN(all_below)(VU v, U limit) {   // unsigned
    VU below = (VU)(v < limit);
#if FP_BITS == 32
    return _mm_movemask_ps((__m128)below) == 15;
#else
    return _mm_movemask_pd((__m128d)below) == 3;
#endif
}
CPU_INLINE VT FN(vrecpe)(Cpu *c, VT v) {
    VT r = (VT)ROUND_FRACTION((VU)(1 / (VT)MIDDLE((VU)v, 8)), 8);
    if (__builtin_expect(!FN(all_below)(((VU)v & ~SIGN) - SMALLEST_NORMAL, INFINITE - 3 * SMALLEST_NORMAL), 0))
        for (int i = 0; i < LANES; i++) r[i] = FN(recpe)(c, v[i]);
    return r;
}
CPU_INLINE VT FN(vrsqrte)(Cpu *c, VT v) {
    VT r = (VT)ROUND_FRACTION((VU)(1 / __builtin_elementwise_sqrt((VT)MIDDLE((VU)v, 7))), 8);
    if (__builtin_expect(!FN(all_below)((VU)v - SMALLEST_NORMAL, INFINITE - SMALLEST_NORMAL), 0))
        for (int i = 0; i < LANES; i++) r[i] = FN(rsqrte)(c, v[i]);
    return r;
}

// FRECPX: a power of two near 1/|x|, by inverting the exponent
CPU_INLINE T FN(recpx)(Cpu *c, T x) {
    if (x != x) return FN(nan_of)(c, &x, 1);
    U b = FN(bits)(FN(flush_fz)(c, x)), exponent = b & INFINITE;
    return FN(from)((b & SIGN) | (exponent ? exponent ^ INFINITE : INFINITE - SMALLEST_NORMAL));
}

// ---------------------------------------------------------------- the forms the generator writes with registers
#if FP_BITS == 32
#define fp_op_s(c, op, d, n, m) FP_SETS(d, op_s(c, op, VSF32(n), VSF32(m), 0))
#define fp_fma_s(c, minus_a, minus_n, d, n, m, a)                                                               \
    FP_SETS(d, op_s(c, FOP_MADD, (minus_a) ? neg_s(VSF32(a)) : VSF32(a), (minus_n) ? neg_s(VSF32(n)) : VSF32(n), VSF32(m)))
#define SV_FOP_S(op, Q, d, a, b, e) VW(vf32, Q, d, vop_s(c, op, a, b, e))
// FMAXV and the like: of both halves, then of the two results
CPU_INLINE float across_lanes_s(Cpu *c, int op, vf32 v) {
    return op_s(c, op, op_s(c, op, v[0], v[1], 0), op_s(c, op, v[2], v[3], 0), 0);
}
#define sv_fred_s(c, op, d, n) FP_SETS(d, across_lanes_s(c, op, VREG(vf32, n)))
#else
#define fp_op_d(c, op, d, n, m) FP_SETD(d, op_d(c, op, VSF64(n), VSF64(m), 0))
#define fp_fma_d(c, minus_a, minus_n, d, n, m, a)                                                               \
    FP_SETD(d, op_d(c, FOP_MADD, (minus_a) ? neg_d(VSF64(a)) : VSF64(a), (minus_n) ? neg_d(VSF64(n)) : VSF64(n), VSF64(m)))
#define SV_FOP_D(op, Q, d, a, b, e) VW(vf64, Q, d, vop_d(c, op, a, b, e))
#endif
CPU_INLINE T FN(pair)(Cpu *c, int op, T a, T b) { return FN(op)(c, op, a, b, 0); }

#undef FN
#undef T
#undef U
#undef VT
#undef VU
#undef VS
#undef LANES
#undef FRACTION
#undef SIGN
#undef SMALLEST_NORMAL
#undef INFINITE
#undef QUIET
#undef DEFAULT_NAN
#undef EACH_LANE
#undef FP_COMPUTE
#undef ONE_NUMBER
#undef VECTOR_NUMBER
#undef VECTOR_FMA
#undef FP_ROUND
#undef TWO_TO
#undef HOST_TO_INT32
#undef HOST_TO_INT64
#undef FP_FROM_INTEGER
#undef KEEP_FRACTION
#undef MIDDLE
#undef ROUND_FRACTION
#undef TWO_64
