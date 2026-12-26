// Loads and stores of structures: LD1 to LD4, ST1 to ST4 on single lanes, all lanes, and whole registers (part of simd.h).
#pragma once

typedef struct { u128 r[4]; } Quad;   // the registers of an instruction, in order

CPU_INLINE uint64_t load_lane(uint64_t a, int size) { return size == 0 ? LD8(a) : size == 1 ? LD16(a) : size == 2 ? LD32(a) : LD64(a); }
CPU_INLINE void store_lane(uint64_t a, int size, uint64_t v) {
    switch (size) {
    case 0: ST8(a, v); break;
    case 1: ST16(a, v); break;
    case 2: ST32(a, v); break;
    default: ST64(a, v);
    }
}

// Two registers whose lanes alternate in memory: evens and odds take them apart, the zips put them back in turns.
#define FOR_SIZE(size, a, b, I8, I16, I32, I64)                                                                 \
    ((size) == 0 ? (u128)SHUF((vu8)(a), (vu8)(b), I8) : (size) == 1 ? (u128)SHUF((vu16)(a), (vu16)(b), I16)     \
     : (size) == 2 ? (u128)SHUF((vu32)(a), (vu32)(b), I32) : (u128)SHUF((vu64)(a), (vu64)(b), I64))
#define LIST(...) __VA_ARGS__
CPU_INLINE u128 even_lanes(int size, u128 a, u128 b) {
    return FOR_SIZE(size, a, b, LIST(0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30), LIST(0, 2, 4, 6, 8, 10, 12, 14),
                    LIST(0, 2, 4, 6), LIST(0, 2));
}
CPU_INLINE u128 odd_lanes(int size, u128 a, u128 b) {
    return FOR_SIZE(size, a, b, LIST(1, 3, 5, 7, 9, 11, 13, 15, 17, 19, 21, 23, 25, 27, 29, 31), LIST(1, 3, 5, 7, 9, 11, 13, 15),
                    LIST(1, 3, 5, 7), LIST(1, 3));
}
CPU_INLINE u128 zip_low(int size, u128 a, u128 b) {
    return FOR_SIZE(size, a, b, LIST(0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23), LIST(0, 8, 1, 9, 2, 10, 3, 11),
                    LIST(0, 4, 1, 5), LIST(0, 2));
}
CPU_INLINE u128 zip_high(int size, u128 a, u128 b) {
    return FOR_SIZE(size, a, b, LIST(8, 24, 9, 25, 10, 26, 11, 27, 12, 28, 13, 29, 14, 30, 15, 31),
                    LIST(4, 12, 5, 13, 6, 14, 7, 15), LIST(2, 6, 3, 7), LIST(1, 3));
}
#undef FOR_SIZE
#undef LIST

// LD2, LD3, LD4 of whole registers (of 8 bytes, zeros above, when Q is 0)
CPU_INLINE Quad load_structures(int Q, int size, int registers, uint64_t a) {
    Quad q = {};
    if (registers == 2) {
        u128 first = LD128(a), second = Q ? LD128(a + 16) : 0;
        q.r[0] = even_lanes(size, first, second), q.r[1] = odd_lanes(size, first, second);
    } else if (registers == 4) {
        u128 first = LD128(a), second = LD128(a + 16), third = Q ? LD128(a + 32) : 0, fourth = Q ? LD128(a + 48) : 0;
        u128 even = even_lanes(size, first, second), even2 = even_lanes(size, third, fourth);   // registers 0 and 2 in turns
        u128 odd = odd_lanes(size, first, second), odd2 = odd_lanes(size, third, fourth);
        q.r[0] = even_lanes(size, even, even2), q.r[2] = odd_lanes(size, even, even2);
        q.r[1] = even_lanes(size, odd, odd2), q.r[3] = odd_lanes(size, odd, odd2);
    } else {
        UNROLLED for (int i = 0; i < (8 << Q) >> size; i++)
            UNROLLED for (int k = 0; k < 3; k++) q.r[k] = lane_with(q.r[k], size, i, load_lane(a + ((3 * i + k) << size), size));
    }
    return q;
}

CPU_INLINE void store_structures(int Q, int size, int registers, Quad q, uint64_t a) {
    if (registers == 2) {
        ST128(a, zip_low(size, q.r[0], q.r[1]));
        if (Q) ST128(a + 16, zip_high(size, q.r[0], q.r[1]));
    } else if (registers == 4) {
        u128 even = zip_low(size, q.r[0], q.r[2]), odd = zip_low(size, q.r[1], q.r[3]);
        u128 even2 = zip_high(size, q.r[0], q.r[2]), odd2 = zip_high(size, q.r[1], q.r[3]);
        ST128(a, zip_low(size, even, odd));
        ST128(a + 16, zip_high(size, even, odd));
        if (Q) ST128(a + 32, zip_low(size, even2, odd2));
        if (Q) ST128(a + 48, zip_high(size, even2, odd2));
    } else {
        UNROLLED for (int i = 0; i < (8 << Q) >> size; i++)
            UNROLLED for (int k = 0; k < 3; k++) store_lane(a + ((3 * i + k) << size), size, lane_get(q.r[k], size, i));
    }
}

// One structure to or from lane `lane` of each register; or, loaded, to all their lanes
CPU_INLINE Quad load_one(int size, int registers, int lane, Quad q, uint64_t a) {
    UNROLLED for (int k = 0; k < registers; k++) q.r[k] = lane_with(q.r[k], size, lane, load_lane(a + (k << size), size));
    return q;
}
CPU_INLINE void store_one(int size, int registers, int lane, Quad q, uint64_t a) {
    UNROLLED for (int k = 0; k < registers; k++) store_lane(a + (k << size), size, lane_get(q.r[k], size, lane));
}
CPU_INLINE Quad load_repeated(int Q, int size, int registers, uint64_t a) {
    Quad q = {};
    UNROLLED for (int k = 0; k < registers; k++) {
        q.r[k] = repeated(load_lane(a + (k << size), size), size);
        if (!Q) q.r[k] = (u128)v_low((vu64)q.r[k]);
    }
    return q;
}

// Registers t, t + 1 and so on, V0 after V31, as many as `count` says
#define QUAD_GET(t, count)                                                                                      \
    ((Quad){{VGET(t), (count) > 1 ? VGET(((t) + 1) & 31) : 0, (count) > 2 ? VGET(((t) + 2) & 31) : 0,           \
             (count) > 3 ? VGET(((t) + 3) & 31) : 0}})
#define QUAD_SET(t, count, quad)                                                                                \
    do {                                                                                                        \
        Quad quad_ = (quad);                                                                                    \
        VSET(t, quad_.r[0]);                                                                                    \
        if ((count) > 1) VSET(((t) + 1) & 31, quad_.r[1]);                                                      \
        if ((count) > 2) VSET(((t) + 2) & 31, quad_.r[2]);                                                      \
        if ((count) > 3) VSET(((t) + 3) & 31, quad_.r[3]);                                                      \
    } while (0)

// The calls the generator writes. LD1 and ST1 of several registers are plain loads and stores there, so `groups` is 1.
#define sl_ldm(c, Q, size, registers, groups, t, a) QUAD_SET(t, registers, load_structures(Q, size, registers, a))
#define sl_stm(c, Q, size, registers, groups, t, a) store_structures(Q, size, registers, QUAD_GET(t, registers), a)
#define sl_lds(c, size, registers, lane, t, a) QUAD_SET(t, registers, load_one(size, registers, lane, QUAD_GET(t, registers), a))
#define sl_sts(c, size, registers, lane, t, a) store_one(size, registers, lane, QUAD_GET(t, registers), a)
#define sl_ldr(c, Q, size, registers, t, a) QUAD_SET(t, registers, load_repeated(Q, size, registers, a))
