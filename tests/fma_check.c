// tests/fma_check.py: runtime/fma.c against the CPU's own FMA instruction, bit for bit under every rounding mode with
// DAZ and FTZ on and off, and the time of both. NaNs only have to be NaNs.
#include <immintrin.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#define fma our_fma
#define fmaf our_fmaf
#include FMA_C
#undef fma
#undef fmaf
// Called through pointers the compiler cannot see through: it would move an inlined FP operation past a change of MXCSR
static double (*volatile soft_fma)(double, double, double) = our_fma;
static float (*volatile soft_fmaf)(float, float, float) = our_fmaf;

__attribute__((target("fma"), noinline)) static double cpu_fma(double x, double y, double z) {
    return _mm_cvtsd_f64(_mm_fmadd_sd(_mm_set_sd(x), _mm_set_sd(y), _mm_set_sd(z)));
}
__attribute__((target("fma"), noinline)) static float cpu_fmaf(float x, float y, float z) {
    return _mm_cvtss_f32(_mm_fmadd_ss(_mm_set_ss(x), _mm_set_ss(y), _mm_set_ss(z)));
}

static uint64_t state = 88172645463325252ull;
static uint64_t next(void) {
    state ^= state << 13, state ^= state >> 7, state ^= state << 17;
    return state * 0x2545f4914f6cdd1dull;
}

// A number of `width` bits with `fraction` fraction bits: random, or from the corners where rounding goes wrong
static uint64_t number(int width, int fraction) {
    uint64_t one = 1, top = one << fraction, r = next(), f = next() & (top - 1);
    int fields = (1 << (width - 1 - fraction)) - 1, bias = fields >> 1, e;
    switch (r & 7) {   // the fraction
    case 0: f = 0; break;
    case 1: f = top - 1; break;
    case 2: f = one << (next() % fraction); break;
    case 3: f = top - (one << (next() % fraction)); break;
    case 4: f &= ~one << (next() % fraction); break;
    default: break;
    }
    switch (r >> 3 & 7) {   // the exponent
    case 0: e = 0; break;
    case 1: e = next() % 4; break;
    case 2: e = fields - next() % 4; break;
    case 3: e = next() % (fields + 1); break;
    case 4: e = bias / 2 + next() % 8 - 4; break;   // products near the smallest normal number
    default: e = bias + next() % 8 - 4; break;
    }
    return (r >> 63) << (width - 1) | (uint64_t)e << fraction | f;
}

static double dbl(uint64_t b) { double x; memcpy(&x, &b, 8); return x; }
static float flt(uint32_t b) { float x; memcpy(&x, &b, 4); return x; }
static uint64_t dbits(double x) { uint64_t b; memcpy(&b, &x, 8); return b; }
static uint32_t fbits(float x) { uint32_t b; memcpy(&b, &x, 4); return b; }

int main(int argc, char **argv) {
    long cases = argc > 1 ? atol(argv[1]) : 1000000, bad = 0, nans = 0, denormal = 0;
    state += argc > 2 ? strtoull(argv[2], 0, 10) * 0x9e3779b97f4a7c15ull : 0;
    for (long i = 0; i < cases; i++) {
        uint64_t x = number(64, 52), y = number(64, 52), z = number(64, 52);
        uint32_t s = number(32, 23), t = number(32, 23), u = number(32, 23);
        if (next() % 3 == 0) {   // an addend close to the product: cancellation, halfway cases
            z = dbits(-(dbl(x) * dbl(y))) + next() % 5 - 2;
            u = fbits(-(flt(s) * flt(t))) + next() % 5 - 2;
            if (next() & 1) z ^= 1ull << 63, u ^= 1u << 31;
            if (next() % 3 == 0) z -= (next() % 110) << 52, u -= (uint32_t)(next() % 50) << 23;
        }
        for (unsigned mode = 0; mode < 16; mode++) {
            _mm_setcsr(0x1f80 | (mode & 3) << 13 | (mode & 4 ? 0x40 : 0) | (mode & 8 ? 0x8000 : 0));
            uint64_t a = dbits(soft_fma(dbl(x), dbl(y), dbl(z))), b = dbits(cpu_fma(dbl(x), dbl(y), dbl(z)));
            uint32_t c = fbits(soft_fmaf(flt(s), flt(t), flt(u))), d = fbits(cpu_fmaf(flt(s), flt(t), flt(u)));
            _mm_setcsr(0x1f80);
            int nan_a = a << 1 > 0xffe0000000000000ull, nan_b = b << 1 > 0xffe0000000000000ull;
            int nan_c = c << 1 > 0xff000000u, nan_d = d << 1 > 0xff000000u;
            nans += nan_b, denormal += !(b >> 52 & 0x7ff) && b << 12;
            if (nan_a != nan_b || (!nan_b && a != b)) {
                if (bad++ < 5) printf("fma mode %x: %016llx %016llx %016llx = %016llx, CPU %016llx\n", mode, (long long)x,
                                      (long long)y, (long long)z, (long long)a, (long long)b);
            }
            if (nan_c != nan_d || (!nan_d && c != d)) {
                if (bad++ < 5) printf("fmaf mode %x: %08x %08x %08x = %08x, CPU %08x\n", mode, s, t, u, c, d);
            }
        }
    }
    printf("%ld cases x 16 modes, %ld NaN, %ld denormal, %ld differ\n", cases, nans, denormal, bad);
    if (argc > 3) {
        enum { N = 4096 };
        static double v[N + 2];
        static float w[N + 2];
        for (int i = 0; i < N + 2; i++) v[i] = 1 + (next() >> 40) * 0x1p-24, w[i] = (float)v[i];
        double sum = 0, best[2] = {1e9, 1e9};
        for (int round = 0; round < 400; round++) {
            for (int kind = 0; kind < 2; kind++) {
                struct timespec from, to;
                timespec_get(&from, TIME_UTC);
                for (int i = 0; i < N; i++) sum += kind ? soft_fmaf(w[i], w[i + 1], w[i + 2]) : soft_fma(v[i], v[i + 1], v[i + 2]);
                timespec_get(&to, TIME_UTC);
                double ns = ((to.tv_sec - from.tv_sec) * 1e9 + (to.tv_nsec - from.tv_nsec)) / N;
                if (ns < best[kind]) best[kind] = ns;
            }
        }
        printf("fma %.2f ns, fmaf %.2f ns (%g)\n", best[0], best[1], sum);
    }
    return bad != 0;
}
