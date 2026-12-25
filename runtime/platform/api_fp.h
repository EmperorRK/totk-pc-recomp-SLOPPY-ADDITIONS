// The processor's floating-point control register. Its bits here are the x86 MXCSR's: on x86-64 lifted code sets the
// rounding mode and the treatment of denormals for every guest instruction that depends on them, so this is inline.
#pragma once
#include <stdint.h>
#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#define PLAT_FP_DAZ (1u << 6)       // denormals that are read count as 0
#define PLAT_FP_RC_MASK (3u << 13)  // rounding: 0 to nearest, 1 << 13 down, 2 << 13 up, 3 << 13 towards 0
#define PLAT_FP_FTZ (1u << 15)      // results that would be denormal become 0
static inline uint32_t plat_fp_get(void) { return _mm_getcsr(); }
static inline void plat_fp_set(uint32_t bits) { _mm_setcsr(bits); }
static inline void plat_pause(void) { _mm_pause(); }   // tells the processor that this loop waits for another thread
#else
static inline void plat_pause(void) {}
#endif
