// Floating-point and vector instructions for lifted code (part of cpu.h). recomp/simd_c.py writes calls to the names
// here with constant sizes, lanes and operations, and each reduces to the few host instructions of its case.
//
//   simd.h          vector types, access to the V registers
//   simd_int.h      integer lanes, permutations
//   simd_mem.h      loads and stores of structures
//   simd_fp.h       arithmetic, comparisons and conversions of one precision, included for each
//   simd_cvt.h      conversions between precisions
//   simd_crypto.h   CRC32, AES, SHA (simd_lib.c)
//
// Results are those of the Arm manual, for NaNs too (which operand comes through, FPCR.DN), denormal numbers (FPCR.FZ) and
// the rounding modes. FPSR is not kept up: no saturation or exception flags. There is no 16-bit arithmetic, which the Cortex-A57
// lacks. The host has to flush denormal numbers as FPCR.FZ says and round to nearest: cpu.h rt_fpcr_sync.
#pragma once
#include <immintrin.h>
#include <math.h>

typedef __uint128_t u128;

// Vectors of 16 bytes by element, which may read memory of any type
#define VECTOR(name, type) typedef type name __attribute__((vector_size(16), may_alias))
VECTOR(vu8, uint8_t);
VECTOR(vu16, uint16_t);
VECTOR(vu32, uint32_t);
VECTOR(vu64, uint64_t);
VECTOR(vs8, int8_t);
VECTOR(vs16, int16_t);
VECTOR(vs32, int32_t);
VECTOR(vs64, int64_t);
VECTOR(vf32, float);
VECTOR(vf64, double);
#undef VECTOR
typedef u128 __attribute__((aligned(1), may_alias)) u128u;
// Elements in memory. The generated code moves single lanes with these where registers stay in the Cpu (recomp/ctext.py).
typedef uint16_t __attribute__((may_alias)) sa16;
typedef uint32_t __attribute__((may_alias)) sa32;
typedef uint64_t __attribute__((may_alias)) sa64;

#define LD128(a) GUEST_LOAD(u128u, a)
#define ST128(a, v) GUEST_STORE(u128u, a, v)
#define SHUF __builtin_shufflevector
#define CVT __builtin_convertvector

// ---------------------------------------------------------------- V registers

// VSLOT(n) is where register n is, as two 64-bit elements; VWRITTEN(n) goes before each write to it. The rest of the
// accessors stand on these two, and read and write whole registers.
//
// A generated chunk defines RT_VLOCALS (recomp/vlocals.py) and its functions keep the registers of the constant VMASK in a local
// array vr: as long as all indexes are constants, clang turns that into XMM registers. *vdp has a bit for every one
// written since the Cpu was last brought up to date.
#ifdef RT_VLOCALS
#define VSLOT(n) ((vu64 *)(VMASK >> (n) & 1 ? &vr[n] : &c->v[n]))
#define VWRITTEN(n) (*vdp |= 1u << (n))
// Local register r from and to the Cpu, and the latter only if it was written, unless that is not known at compile time.
// vb_ is the address of V8: from there one byte of displacement reaches V0 to V15.
#define RT_VBASE(c) ((char *)&(c)->v[8])
#define VSYNC_CPU(r) (*(vu64 *)(vb_ + ((r) - 8) * 16))
#define VSYNC_IN(r) (*(vu64 *)&vr[r] = VSYNC_CPU(r))
#define VSYNC_OUT(r) (VSYNC_CPU(r) = *(vu64 *)&vr[r])
#define VSYNC_OUT_D(r)                                                              \
    do {                                                                            \
        unsigned written_ = *vdp >> (r) & 1;                                        \
        if (!__builtin_constant_p(written_) || written_) VSYNC_OUT(r);              \
    } while (0)
#else
#define VSLOT(n) ((vu64 *)&c->v[n])
#define VWRITTEN(n) ((void)0)
#endif

CPU_INLINE vu64 v_low(vu64 v) { return SHUF(v, (vu64){}, 0, 2); }   // the lower half, zeros above it

// Whole registers: as a number, and as a vector of type T. VQ and VW are for instructions with a 64-bit form, where Q is 0:
// it reads zeros above the lower half, and writes them.
//
// By way of four elements, clang sees that a number of 32 bits, just loaded, belongs in the lowest and loads it there at once.
#define VGET(n) ((u128)*VSLOT(n))
#define VSET(n, value) ((void)({ u128 set_ = (value); VWRITTEN(n); *VSLOT(n) = (vu64)(vu32)set_; }))
#define VREG(T, n) ((T)*VSLOT(n))
#define VQ(T, Q, n) ((T)((Q) ? *VSLOT(n) : v_low(*VSLOT(n))))
#define VW(T, Q, n, value)                                                          \
    do {                                                                            \
        T vw_ = (value);                                                            \
        VWRITTEN(n);                                                                \
        *VSLOT(n) = (Q) ? (vu64)vw_ : v_low((vu64)vw_);                             \
    } while (0)

// One lane
#define VLANE(n, T, lane) (VREG(T, n)[lane])
#define VLSET(n, T, lane, value)                                                    \
    do {                                                                            \
        T with_ = VREG(T, n);                                                       \
        with_[lane] = (value);                                                      \
        VWRITTEN(n);                                                                \
        *VSLOT(n) = (vu64)with_;                                                    \
    } while (0)
#define VS8(n) VLANE(n, vu8, 0)
#define VS16(n) VLANE(n, vu16, 0)
#define VS32(n) VLANE(n, vu32, 0)
#define VS64(n) VLANE(n, vu64, 0)
#define VHI64(n) VLANE(n, vu64, 1)
#define VSF32(n) VLANE(n, vf32, 0)
#define VSF64(n) VLANE(n, vf64, 0)

// A scalar result, with zeros above it
#define FP_SETS(n, value) (VWRITTEN(n), *VSLOT(n) = (vu64)(vf32){(value)})
#define FP_SETD(n, value) (VWRITTEN(n), *VSLOT(n) = (vu64)(vf64){(value)})

// Clang leaves loops over lanes as loops at -O1, and a lane number that changes would send the vector
// through memory
#define UNROLLED _Pragma("clang loop unroll(full)")

#include "simd_int.h"
#include "simd_mem.h"

// ---------------------------------------------------------------- floating point

enum { FOP_ADD, FOP_SUB, FOP_MUL, FOP_NMUL, FOP_DIV, FOP_SQRT, FOP_ABD, FOP_MADD, FOP_MULX, FOP_RECPS, FOP_RSQRTS,
       FOP_MAX, FOP_MIN, FOP_MAXNM, FOP_MINNM };

// The rounding modes in the numbers of FPCR.RMode, and those only conversions have
enum { ROUND_N, ROUND_P, ROUND_M, ROUND_Z, ROUND_A, ROUND_FPCR };

CPU_INLINE int fpcr_rounding(const Cpu *c) { return c->fpcr >> FPCR_RMODE_SHIFT & 3; }
#define FPCR_DN (1 << 25)    // every NaN result is the default one
#define FPCR_AHP (1 << 26)   // half precision without infinities and NaNs

// Out of line, for the rare cases of the helpers. They keep all general registers of the caller, or all vector registers
// too (COLD_ALL), so that the code around a call needs no saves for it.
#define COLD static __attribute__((noinline, cold, preserve_most))
#define COLD_ALL static __attribute__((noinline, cold, preserve_all))

// Makes the host round as FPCR says, for one of those cases, and back
CPU_INLINE unsigned rounding_begin(const Cpu *c) {
    unsigned was = _mm_getcsr();
    int mode = fpcr_rounding(c);
    _mm_setcsr((was & ~HOST_RC) | (mode >> 1 | (mode & 1) << 1) << 13);   // MXCSR has down as 1 and up as 2
    return was;
}
CPU_INLINE void rounding_end(unsigned was) { _mm_setcsr(was); }

#define SIMD_JOIN_(a, b) a##_##b
#define SIMD_JOIN(a, b) SIMD_JOIN_(a, b)
#define FP_BITS 32
#include "simd_fp.h"
#undef FP_BITS
#define FP_BITS 64
#include "simd_fp.h"
#undef FP_BITS

#include "simd_cvt.h"
#include "simd_crypto.h"
