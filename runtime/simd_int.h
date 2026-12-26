// Integer lanes of vectors (part of simd.h).
#pragma once

// The operations of sl_gen. U is added for the unsigned form where there are two. d is the old value of the destination.
enum {
    // elements of one size
    LOP_HADD, LOP_RHADD, LOP_HSUB, LOP_SQDMULH, LOP_SQRDMULH, LOP_PMUL,
    LOP_CLS, LOP_CLZ, LOP_CNT, LOP_RBIT, LOP_URECPE, LOP_URSQRTE,
    LOP_SQADD, LOP_UQADD, LOP_SQSUB, LOP_UQSUB, LOP_SUQADD, LOP_USQADD, LOP_SQABS, LOP_SQNEG,
    LOP_SRI, LOP_SLI,
    LOP_SHL, LOP_QSHL, LOP_RSHL, LOP_QRSHL,           // shifts by the signed lowest byte of b, left if positive
    LOP_QSHLI, LOP_QSHLUI, LOP_RSHRI, LOP_RSRAI,      // shifts by an immediate, in b
    // from elements of a size to the next: the size is that of the shorter ones
    LOP_ADDL, LOP_SUBL, LOP_ABDL, LOP_ABAL, LOP_MULL, LOP_MLAL, LOP_MLSL, LOP_SQDMULL, LOP_SQDMLAL, LOP_SQDMLSL,
    LOP_PMULL, LOP_SHLL, LOP_SHLLI, LOP_ADDW, LOP_SUBW,
    // and back
    LOP_XTN, LOP_SQXTN, LOP_UQXTN, LOP_SQXTUN, LOP_ADDHN, LOP_RADDHN, LOP_SUBHN, LOP_RSUBHN,
    LOP_SHRN, LOP_RSHRN, LOP_QSHRN, LOP_QRSHRN, LOP_QSHRUN, LOP_QRSHRUN,
    LOP_U = 64,
};

// ---------------------------------------------------------------- one lane

// Lane i of v, where lanes have 8 << size bits; and v with x there
CPU_INLINE uint64_t lane_get(u128 v, int size, int i) {
    switch (size) {
    case 0: return ((vu8)v)[i];
    case 1: return ((vu16)v)[i];
    case 2: return ((vu32)v)[i];
    default: return ((vu64)v)[i];
    }
}
CPU_INLINE u128 lane_with(u128 v, int size, int i, uint64_t x) {
    vu8 b = (vu8)v;
    vu16 h = (vu16)v;
    vu32 w = (vu32)v;
    vu64 d = (vu64)v;
    switch (size) {
    case 0: b[i] = (uint8_t)x; return (u128)b;
    case 1: h[i] = (uint16_t)x; return (u128)h;
    case 2: w[i] = (uint32_t)x; return (u128)w;
    default: d[i] = x; return (u128)d;
    }
}

CPU_INLINE uint64_t low_bits(int bits) { return ~0ull >> (64 - bits); }

typedef __int128 s128;

// The value of the lowest `bits` bits
CPU_INLINE s128 lane_value(uint64_t x, int bits, int is_unsigned) {
    return is_unsigned ? (s128)(x & low_bits(bits)) : (s128)((int64_t)(x << (64 - bits)) >> (64 - bits));
}

// The nearest number that `bits` bits can hold
CPU_INLINE uint64_t saturated(s128 v, int bits, int is_unsigned) {
    s128 most = is_unsigned ? low_bits(bits) : low_bits(bits) >> 1, least = is_unsigned ? 0 : -most - 1;
    return (uint64_t)(v < least ? least : v > most ? most : v);
}

// v * 2^by for a v of 64 bits; to the right rounded down, or to the nearest. What goes out to the left by 64 places or more
// becomes 2^126, which has the same lower half and saturates.
CPU_INLINE s128 shifted_lane(s128 v, int by, int round) {
    if (by > 63) return v == 0 ? 0 : v < 0 ? -((s128)1 << 126) : (s128)1 << 126;
    if (by >= 0) return (s128)((u128)v << by);
    int right = by < -65 ? 65 : -by;   // of 64 bits nothing is left then but the sign
    return (round ? v + ((s128)1 << (right - 1)) : v) >> right;
}

// The estimates of the Arm manual with 8 fraction bits (RecipEstimate, RecipSqrtEstimate): of an interval of operands, all
// get the correctly rounded value for its middle. a is a fraction, its highest bits being 0.1 or, for the root, 0.01.
CPU_INLINE uint32_t reciprocal_estimate(uint32_t a) {
    uint32_t middle = a >> 23 << 1 | 1;                                 // a = middle / 2^9
    return a >> 31 ? (((1u << 19) / middle + 1) >> 1) << 23 : ~0u;
}
CPU_INLINE uint32_t root_estimate(uint32_t a) {
    uint32_t middle = a >> 31 ? a >> 24 << 2 | 2 : a >> 23 << 1 | 1;
    return a >> 30 ? (uint32_t)(8192 / __builtin_sqrt(middle) + 0.5) << 23 : ~0u;
}

// Operation op for one lane; `bits` are those of the shorter elements
CPU_INLINE uint64_t lane_op(int op, int bits, uint64_t a, uint64_t b, uint64_t d) {
    int u = op >= LOP_U, wide = 2 * bits, by = (int)b, sign_is_set;
    s128 x = lane_value(a, bits, u), y = lane_value(b, bits, u), sx = lane_value(a, bits, 0), sy = lane_value(b, bits, 0);
    op &= LOP_U - 1;
    switch (op) {
    case LOP_HADD: return (uint64_t)((x + y) >> 1);
    case LOP_RHADD: return (uint64_t)((x + y + 1) >> 1);
    case LOP_HSUB: return (uint64_t)((x - y) >> 1);
    case LOP_SQDMULH: return saturated((sx * sy) >> (bits - 1), bits, 0);
    case LOP_SQRDMULH: return saturated((sx * sy + ((s128)1 << (bits - 2))) >> (bits - 1), bits, 0);
    case LOP_CLS:
        sign_is_set = sx < 0;
        return clz64((sign_is_set ? ~a : a) << (64 - bits) | low_bits(65 - bits) >> 1) - 1;
    case LOP_CLZ: return clz64(a << (64 - bits) | low_bits(64 - bits));
    case LOP_URECPE: return reciprocal_estimate((uint32_t)a);
    case LOP_URSQRTE: return root_estimate((uint32_t)a);

    // Saturating: the exact number, then the nearest one there is
    case LOP_SQADD: return saturated(sx + sy, bits, 0);
    case LOP_SQSUB: return saturated(sx - sy, bits, 0);
    case LOP_UQADD: return saturated((s128)a + b, bits, 1);
    case LOP_UQSUB: return saturated((s128)a - b, bits, 1);
    case LOP_SUQADD: return saturated(lane_value(d, bits, 0) + a, bits, 0);
    case LOP_USQADD: return saturated((s128)d + sx, bits, 1);
    case LOP_SQABS: return saturated(sx < 0 ? -sx : sx, bits, 0);
    case LOP_SQNEG: return saturated(-sx, bits, 0);

    case LOP_SHL: return (uint64_t)shifted_lane(x, (int8_t)b, 0);
    case LOP_RSHL: return (uint64_t)shifted_lane(x, (int8_t)b, 1);
    case LOP_QSHL: return saturated(shifted_lane(x, (int8_t)b, 0), bits, u);
    case LOP_QRSHL: return saturated(shifted_lane(x, (int8_t)b, 1), bits, u);
    case LOP_QSHLI: return saturated(shifted_lane(x, by, 0), bits, u);
    case LOP_QSHLUI: return saturated(shifted_lane(sx, by, 0), bits, 1);
    case LOP_RSHRI: return (uint64_t)shifted_lane(x, -by, 1);
    case LOP_RSRAI: return d + (uint64_t)shifted_lane(x, -by, 1);
    case LOP_SRI: return by == bits ? d : a >> by | (d & ~(low_bits(bits) >> by));
    case LOP_SLI: return a << by | (d & (low_bits(bits) >> (bits - 1 - by) >> 1));

    case LOP_SQDMULL: return saturated(2 * sx * sy, wide, 0);
    case LOP_SQDMLAL: return saturated(lane_value(d, wide, 0) + (int64_t)saturated(2 * sx * sy, wide, 0), wide, 0);
    case LOP_SQDMLSL: return saturated(lane_value(d, wide, 0) - (int64_t)saturated(2 * sx * sy, wide, 0), wide, 0);

    // The first operand has the longer elements
    case LOP_SQXTN: return saturated(lane_value(a, wide, 0), bits, 0);
    case LOP_UQXTN: return saturated(lane_value(a, wide, 1), bits, 1);
    case LOP_SQXTUN: return saturated(lane_value(a, wide, 0), bits, 1);
    case LOP_QSHRN: return saturated(shifted_lane(lane_value(a, wide, u), -by, 0), bits, u);
    case LOP_QRSHRN: return saturated(shifted_lane(lane_value(a, wide, u), -by, 1), bits, u);
    case LOP_QSHRUN: return saturated(shifted_lane(lane_value(a, wide, 0), -by, 0), bits, 1);
    case LOP_QRSHRUN: return saturated(shifted_lane(lane_value(a, wide, 0), -by, 1), bits, 1);
    }
    __builtin_unreachable();
}

// ---------------------------------------------------------------- all lanes

// The operations that compute all lanes at once, for elements of BITS bits; WIDE has twice that. Each returns whether op
// is one of them, with the result in *r. The lanes of the operands begin at the lowest one, and the result's too.
#define SIMD_LANES(BITS, WIDE, HALF_LANES)                                                                      \
    typedef uint##BITS##_t u##BITS##_half __attribute__((vector_size(8)));                                      \
    typedef int##BITS##_t s##BITS##_half __attribute__((vector_size(8)));                                       \
    CPU_INLINE u##BITS##_half lower##BITS(u128 v) { return (u##BITS##_half)(uint64_t)v; }                       \
    CPU_INLINE vu##WIDE longer##BITS(u128 v, int u) {                                                           \
        return u ? CVT(lower##BITS(v), vu##WIDE) : (vu##WIDE)CVT((s##BITS##_half)lower##BITS(v), vs##WIDE);     \
    }                                                                                                           \
    CPU_INLINE int same_size##BITS(int op, u128 va, u128 vb, u128 vd, u128 *r) {                                \
        vu##BITS a = (vu##BITS)va, b = (vu##BITS)vb, differ = a ^ b, sum;                                       \
        vs##BITS sa = (vs##BITS)a, sb = (vs##BITS)b;                                                            \
        int u = op >= LOP_U;                                                                                    \
        (void)vd;                                                                                               \
        switch (op & (LOP_U - 1)) {                                                                             \
        case LOP_HADD: /* the bits both have, and half of those one has */                                      \
            sum = (a & b) + (u ? differ >> 1 : (vu##BITS)((vs##BITS)differ >> 1));                              \
            break;                                                                                              \
        case LOP_RHADD:                                                                                         \
            sum = (a | b) - (u ? differ >> 1 : (vu##BITS)((vs##BITS)differ >> 1));                              \
            break;                                                                                              \
        case LOP_HSUB: /* half of each, and one less where the odd bit was borrowed */                          \
            sum = (u ? (a >> 1) - (b >> 1) : (vu##BITS)((sa >> 1) - (sb >> 1))) - (~a & b & 1);                 \
            break;                                                                                              \
        case LOP_PMUL: /* the lower half of a product without carries */                                        \
            sum = (vu##BITS){};                                                                                 \
            for (int i = 0; i < 8; i++) sum ^= (a << i) & -(b >> i & 1);                                        \
            break;                                                                                              \
        case LOP_SQADD: sum = (vu##BITS)__builtin_elementwise_add_sat(sa, sb); break;                           \
        case LOP_SQSUB: sum = (vu##BITS)__builtin_elementwise_sub_sat(sa, sb); break;                           \
        case LOP_UQADD: sum = __builtin_elementwise_add_sat(a, b); break;                                       \
        case LOP_UQSUB: sum = __builtin_elementwise_sub_sat(a, b); break;                                       \
        case LOP_CNT: sum = __builtin_elementwise_popcount(a); break;                                           \
        case LOP_RBIT: sum = __builtin_elementwise_bitreverse(a); break;                                        \
        default: return 0;                                                                                      \
        }                                                                                                       \
        *r = (u128)sum;                                                                                         \
        return 1;                                                                                               \
    }                                                                                                           \
    CPU_INLINE int to_longer##BITS(int op, u128 va, u128 vb, u128 vd, u128 *r) {                                \
        int u = op >= LOP_U;                                                                                    \
        op &= LOP_U - 1;                                                                                        \
        if (op < LOP_ADDL || op > LOP_SUBW || (op >= LOP_SQDMULL && op <= LOP_SQDMLSL)) return 0;               \
        vu##WIDE a = op >= LOP_ADDW ? (vu##WIDE)va : longer##BITS(va, u), b = longer##BITS(vb, u), d = (vu##WIDE)vd; \
        /* the elements are far from the limits of their new size, so the difference has its sign */             \
        vu##WIDE product = a * b, below = (vu##WIDE)((vs##WIDE)a < (vs##WIDE)b), apart = ((a - b) ^ below) - below; \
        if (BITS < 32) apart = (vu##WIDE)__builtin_elementwise_abs((vs##WIDE)(a - b));                          \
        switch (op) {                                                                                           \
        case LOP_ADDL: case LOP_ADDW: d = a + b; break;                                                         \
        case LOP_SUBL: case LOP_SUBW: d = a - b; break;                                                         \
        case LOP_ABDL: d = apart; break;                                                                        \
        case LOP_ABAL: d += apart; break;                                                                       \
        case LOP_MULL: d = product; break;                                                                      \
        case LOP_MLAL: d += product; break;                                                                     \
        case LOP_MLSL: d -= product; break;                                                                     \
        case LOP_SHLL: d = a << BITS; break;                                                                    \
        case LOP_SHLLI: d = a << (unsigned)(uint64_t)vb; break;                                                 \
        default: /* PMULL */                                                                                    \
            a = longer##BITS(va, 1), b = longer##BITS(vb, 1), d = (vu##WIDE){};                                 \
            for (int i = 0; i < 8; i++) d ^= (a << i) & -(b >> i & 1);                                          \
        }                                                                                                       \
        *r = (u128)d;                                                                                           \
        return 1;                                                                                               \
    }                                                                                                           \
    CPU_INLINE int to_shorter##BITS(int op, u128 va, u128 vb, u128 *r) {                                        \
        vu##WIDE a = (vu##WIDE)va, b = (vu##WIDE)vb, half = (vu##WIDE){} + ((uint##WIDE##_t)1 << (BITS - 1));   \
        unsigned by = (unsigned)(uint64_t)vb;                                                                   \
        switch (op) {                                                                                           \
        case LOP_XTN: break;                                                                                    \
        case LOP_ADDHN: a = (a + b) >> BITS; break;                                                             \
        case LOP_RADDHN: a = (a + b + half) >> BITS; break;                                                     \
        case LOP_SUBHN: a = (a - b) >> BITS; break;                                                             \
        case LOP_RSUBHN: a = (a - b + half) >> BITS; break;                                                     \
        case LOP_SHRN: a >>= by; break;                                                                         \
        case LOP_RSHRN: a = (a + (uint##WIDE##_t)(1ull << (by - 1))) >> by; break; /* a carry is above it */ \
        default: return 0;                                                                                      \
        }                                                                                                       \
        *r = (uint64_t)CVT(a, u##BITS##_half);                                                                  \
        return 1;                                                                                               \
    }
SIMD_LANES(8, 16, 8)
SIMD_LANES(16, 32, 4)
SIMD_LANES(32, 64, 2)
#undef SIMD_LANES

#define BY_SIZE(size, NAME, ...) \
    ((size) == 0 ? NAME##8(__VA_ARGS__) : (size) == 1 ? NAME##16(__VA_ARGS__) : (size) == 2 && NAME##32(__VA_ARGS__))

// a repeated in all lanes of its size
CPU_INLINE u128 repeated(uint64_t x, int size) {
    switch (size) {
    case 0: return (u128)((vu8){} + (uint8_t)x);
    case 1: return (u128)((vu16){} + (uint16_t)x);
    case 2: return (u128)((vu32){} + (uint32_t)x);
    default: return (u128)((vu64){} + x);
    }
}

// SQDMULH and SQRDMULH of 16 bits have host instructions. Only -1 * -1 is out of range: it comes out as -1, which no other
// product does.
CPU_INLINE int doubling_high16(int op, int size, u128 a, u128 b, u128 *r) {
    if (size != 1 || (op != LOP_SQDMULH && op != LOP_SQRDMULH)) return 0;
    __m128i x = (__m128i)a, y = (__m128i)b;
    vs16 high = op == LOP_SQRDMULH ? (vs16)_mm_mulhrs_epi16(x, y)
                                   : (vs16)((vu16)_mm_mulhi_epi16(x, y) << 1 | (vu16)_mm_mullo_epi16(x, y) >> 15);
    *r = (u128)(high ^ (vs16)(high == INT16_MIN));
    return 1;
}

// SSHL and USHL of longer elements, which AVX2 has: it too shifts everything out from the elements' length on
CPU_INLINE int shift_by_register(int op, int size, u128 a, u128 b, u128 *r) {
#ifdef __AVX2__
    if (op == (LOP_SHL | LOP_U) && size == 3) {
        vs64 by = (vs64)((vu64)b << 56) >> 56, right = -by;
        *r = (u128)_mm_or_si128(_mm_sllv_epi64((__m128i)a, (__m128i)by), _mm_srlv_epi64((__m128i)a, (__m128i)right));
        return 1;   // one of the counts is negative, so beyond all lengths, or both are 0
    }
    if ((op & (LOP_U - 1)) == LOP_SHL && size == 2) {
        vs32 by = (vs32)((vu32)b << 24) >> 24;
        __m128i left = _mm_sllv_epi32((__m128i)a, (__m128i)by), count = (__m128i)-by;
        __m128i right = op >= LOP_U ? _mm_srlv_epi32((__m128i)a, count) : _mm_srav_epi32((__m128i)a, count);
        *r = (u128)_mm_blendv_epi8(left, right, (__m128i)by);
        return 1;
    }
#else
    (void)op, (void)size, (void)a, (void)b, (void)r;
#endif
    return 0;
}

// SQXTN, SQXTUN and the shifts right of signed numbers that saturate, to 8 and 16 bits: the host's packing saturates
CPU_INLINE int saturating_narrow(int op, int size, u128 a, int by, u128 *r) {
    int round = op == LOP_QRSHRN || op == LOP_QRSHRUN, to_unsigned = op == LOP_SQXTUN || op == LOP_QSHRUN || op == LOP_QRSHRUN;
    if (size > 1 || (!round && !to_unsigned && op != LOP_SQXTN && op != LOP_QSHRN)) return 0;
    if (op == LOP_SQXTN || op == LOP_SQXTUN) by = 0;
    __m128i v;
    if (size == 0) {
        vs16 x = (vs16)a;
        v = (__m128i)(by ? (x >> by) + (round ? x >> (by - 1) & 1 : (vs16){}) : x);
        v = to_unsigned ? _mm_packus_epi16(v, v) : _mm_packs_epi16(v, v);
    } else {
        vs32 x = (vs32)a;
        v = (__m128i)(by ? (x >> by) + (round ? x >> (by - 1) & 1 : (vs32){}) : x);
        v = to_unsigned ? _mm_packus_epi32(v, v) : _mm_packs_epi32(v, v);
    }
    *r = (uint64_t)((vu64)v)[0];
    return 1;
}

// count lanes of op. The elements of d, a and b have their own sizes and first lanes (vd, va and vb are the registers); one_b
// is the lane of b that all take, or -1; has_b is 0 when b is the immediate. The other lanes of the result are those of d
// (keep) or zero.
CPU_INLINE u128 lanes_op(int op, int size, int count, u128 vd, int d_size, int d_first, int keep, u128 va, int a_size,
                         int a_first, u128 vb, int has_b, int b_size, int b_first, int one_b, uint64_t immediate) {
    int plain = op & (LOP_U - 1), by_immediate = !has_b, d_bits = 8 << d_size;
    u128 a = va >> (a_first * (8 << a_size)), d = vd >> (d_first * d_bits), r = 0;
    u128 b = by_immediate ? immediate : one_b >= 0 ? repeated(lane_get(vb, b_size, one_b), b_size) : vb >> (b_first * (8 << b_size));
    int done = d_size > size ? BY_SIZE(size, to_longer, op, a, b, d, &r)
             : a_size > size ? BY_SIZE(size, to_shorter, plain, a, b, &r) || saturating_narrow(op, size, a, (int)immediate, &r)
             : BY_SIZE(size, same_size, op, a, b, d, &r) || doubling_high16(op, size, a, b, &r) || shift_by_register(op, size, a, b, &r);
    if (!done) {
        UNROLLED for (int i = 0; i < count; i++) {
            uint64_t y = by_immediate ? immediate : lane_get(b, b_size, i);
            r = lane_with(r, d_size, i, lane_op(op, 8 << size, lane_get(a, a_size, i), y, lane_get(d, d_size, i)));
        }
    }
    int bits = count * d_bits;
    if (bits < 128) {
        u128 lanes = ((u128)1 << (bits & 127)) - 1;
        r = done && bits == 64 ? (u128)v_low((vu64)r) : r & lanes;
        r <<= d_first * d_bits;
        if (keep) r |= vd & ~(lanes << (d_first * d_bits));
    }
    return r;
}

// The call the generator writes: registers with element sizes and first lanes; m is -1 without a second operand
#define sl_gen(c, op, size, count, d, d_size, d_first, keep, n, n_size, n_first, m, m_size, m_first, index, immediate) \
    VSET(d, lanes_op(op, size, count, VGET(d), d_size, d_first, keep, VGET(n), n_size, n_first,                 \
                     (m) >= 0 ? VGET((m) & 31) : 0, (m) >= 0, m_size, m_first, index, immediate))

// ---------------------------------------------------------------- pairs, whole vectors

// SADDLP, UADDLP and the adding ones: the two halves of each longer element, by shifts
#define PAIR_SUMS(BITS, WIDE)                                                                                   \
    CPU_INLINE u128 pair_sums##BITS(int u, u128 v) {                                                            \
        vu##WIDE upper = (vu##WIDE)v, lower = upper << BITS;                                                    \
        return u ? (u128)((upper >> BITS) + (lower >> BITS))                                                    \
                 : (u128)(((vs##WIDE)upper >> BITS) + ((vs##WIDE)lower >> BITS));                               \
    }                                                                                                           \
    CPU_INLINE u128 add_lanes##BITS(u128 a, u128 b) { return (u128)((vu##BITS)a + (vu##BITS)b); }
PAIR_SUMS(8, 16)
PAIR_SUMS(16, 32)
PAIR_SUMS(32, 64)
#undef PAIR_SUMS
CPU_INLINE u128 pairs_op(int u, int size, u128 v, int accumulate, u128 d) {
    u128 r = size == 0 ? pair_sums8(u, v) : size == 1 ? pair_sums16(u, v) : pair_sums32(u, v);
    if (!accumulate) return r;
    return size == 0 ? add_lanes16(r, d) : size == 1 ? add_lanes32(r, d) : (u128)((vu64)r + (vu64)d);
}
#define sl_addlp(c, u, accumulate, Q, size, d, n) VW(vu64, Q, d, (vu64)pairs_op(u, size, VGET(n), accumulate, VGET(d)))

// ADDV (op 0), SADDLV and UADDLV (1), the highest (2) and the lowest (3) of all lanes
enum { ACROSS_ADD, ACROSS_ADDL, ACROSS_MAX, ACROSS_MIN };
#define ACROSS(BITS, WIDE)                                                                                      \
    CPU_INLINE uint64_t across##BITS(int op, int u, int Q, u128 v) {                                            \
        vu##BITS a = (vu##BITS)v, best;                                                                         \
        if (op == ACROSS_ADD) return __builtin_reduce_add(Q ? a : (vu##BITS)v_low((vu64)a));                    \
        if (op == ACROSS_ADDL) {                                                                                \
            u128 sums = pair_sums##BITS(u, Q ? v : (u128)v_low((vu64)v));                                       \
            return __builtin_reduce_add((vu##WIDE)sums);                                                        \
        }                                                                                                       \
        if (!Q) a = (vu##BITS)SHUF((vu64)a, (vu64)a, 0, 0);                                                     \
        best = u ? (op == ACROSS_MAX ? (vu##BITS){} + __builtin_reduce_max(a) : (vu##BITS){} + __builtin_reduce_min(a)) \
                 : (vu##BITS)(op == ACROSS_MAX ? (vs##BITS){} + __builtin_reduce_max((vs##BITS)a)               \
                                               : (vs##BITS){} + __builtin_reduce_min((vs##BITS)a));             \
        return best[0];                                                                                         \
    }
ACROSS(8, 16)
ACROSS(16, 32)
ACROSS(32, 64)
#undef ACROSS
#define sl_across(c, op, u, Q, size, d, n)                                                                      \
    VSET(d, (size) == 0 ? across8(op, u, Q, VGET(n)) : (size) == 1 ? across16(op, u, Q, VGET(n)) : across32(op, u, Q, VGET(n)))

// ---------------------------------------------------------------- table lookup

// TBL and TBX: byte i of the result is the byte of the table that index i names. The table is one to four registers. PSHUFB
// looks up the lowest four bits of an index and gives 0 where its highest bit is set. To leave that bit clear only for the
// indexes of one register, the number of the first is taken off and 0x70 added with saturation.
CPU_INLINE vu8 table_part(vu8 table, vu8 index, int part) {
    __m128i own = _mm_adds_epu8((__m128i)(index - (uint8_t)(16 * part)), _mm_set1_epi8(0x70));
    return (vu8)_mm_shuffle_epi8((__m128i)table, own);
}
CPU_INLINE vu8 table_rest(vu8 old, vu8 index, int registers) {   // TBX keeps the bytes whose index is past the table
    return old & (vu8)(index > (uint8_t)(16 * registers - 1));
}
#define sv_tbl(c, Q, more, extend, d, n, m)                                                                     \
    do {                                                                                                        \
        vu8 index_ = VREG(vu8, m), found_ = table_part(VREG(vu8, n), index_, 0);                                \
        if ((more) > 0) found_ |= table_part(VREG(vu8, ((n) + 1) & 31), index_, 1);                             \
        if ((more) > 1) found_ |= table_part(VREG(vu8, ((n) + 2) & 31), index_, 2);                             \
        if ((more) > 2) found_ |= table_part(VREG(vu8, ((n) + 3) & 31), index_, 3);                             \
        if (extend) found_ |= table_rest(VREG(vu8, d), index_, (more) + 1);                                     \
        VW(vu8, Q, d, found_);                                                                                  \
    } while (0)
