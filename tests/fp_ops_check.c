// The FP operations of runtime/simd_fp.h against Arm's rules, which are written out here in whole numbers: an exact result,
// rounded once. No host FP instruction is part of the expected answer. Built and run by tests/fp_ops_check.py.
//
//     fp_ops_check <rounds>
//
// Every FPCR of FZ, DN and the four rounding modes, every operation, single and double, for one element and for vectors.
// With NATIVE defined, the header is in the form of our builds (RT_FPNATIVE), which only promises the game's own FPCR modes
// (to nearest) and leaves the bits of NaNs, and what is at the edge of the denormal numbers under FZ, to the host.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cpu.h"

// ---------------------------------------------------------------- the rules

typedef struct { int bits, fraction, bias; } Format;
static const Format SINGLE = {32, 23, 127}, DOUBLE = {64, 52, 1023};

typedef enum { ZERO, FINITE, INFINITE, QUIET_NAN, LOUD_NAN } Kind;
typedef struct { Kind kind; int negative, power; u128 size; } Number;   // size * 2^power, for FINITE

static uint64_t sign_bit(Format f) { return 1ull << (f.bits - 1); }
static uint64_t infinity(Format f) { return (2ull * f.bias + 1) << f.fraction; }
static uint64_t default_nan(Format f) { return infinity(f) | 1ull << (f.fraction - 1); }

static Number number(Format f, uint64_t b, int fz) {
    uint64_t fraction = b & ((1ull << f.fraction) - 1), exponent = (b & infinity(f)) >> f.fraction;
    Number n = {FINITE, (b & sign_bit(f)) != 0, (int)exponent - f.bias - f.fraction, fraction | 1ull << f.fraction};
    if (exponent == 2ull * f.bias + 1) n.kind = !fraction ? INFINITE : fraction >> (f.fraction - 1) ? QUIET_NAN : LOUD_NAN;
    else if (!exponent) n.kind = fraction && !fz ? FINITE : ZERO, n.size = fraction, n.power++;
    return n;
}
static int is_nan(Number n) { return n.kind >= QUIET_NAN; }
static int top(u128 v) { return v >> 64 ? 127 - __builtin_clzll((uint64_t)(v >> 64)) : 63 - __builtin_clzll((uint64_t)v); }

// The lowest bit says whether anything was lost below it. With many more bits than a result has, that is all rounding asks.
static u128 shift_down(u128 v, int by) {
    if (by <= 0) return v << -by;
    return by > 127 ? v != 0 : v >> by | ((v & (((u128)1 << by) - 1)) != 0);
}

static uint64_t rounded(Format f, Number n, unsigned fpcr) {
    uint64_t sign = n.negative ? sign_bit(f) : 0;
    if (n.kind == INFINITE) return sign | infinity(f);
    if (n.kind == ZERO) return sign;
    int smallest = 1 - f.bias - f.fraction, power = top(n.size) - f.fraction + n.power;
    int tiny = power < smallest;
    if (tiny && fpcr & FPCR_FZ) return sign;
    if (tiny) power = smallest;
    u128 with_two = shift_down(n.size, power - n.power - 2);   // two bits more than the result keeps
    uint64_t kept = (uint64_t)(with_two >> 2);
    int rest = with_two & 3, mode = fpcr >> 22 & 3;
    kept += mode == 0 ? rest > 2 || (rest == 2 && kept & 1) : mode == 1 ? rest && !n.negative : mode == 2 ? rest && n.negative : 0;
    // A fraction that grew over its top moves on into the exponent by itself
    uint64_t b = tiny ? kept : kept + ((uint64_t)(power - smallest) << f.fraction);
    if (b < infinity(f)) return sign | b;
    int up = mode == 0 || mode == (n.negative ? 2 : 1);
    return sign | (infinity(f) - !up);
}

static Number product(Number a, Number b) {
    Number r = {FINITE, a.negative ^ b.negative, a.power + b.power, a.size * b.size};
    if (a.kind == INFINITE || b.kind == INFINITE) r.kind = INFINITE;
    else if (a.kind == ZERO || b.kind == ZERO) r.kind = ZERO;
    return r;
}
static Number sum(Number a, Number b, unsigned fpcr) {   // never of two infinities with different signs
    if (a.kind == INFINITE || b.kind == INFINITE) return a.kind == INFINITE ? a : b;
    int down = (fpcr >> 22 & 3) == 2;
    if (a.kind == ZERO && b.kind == ZERO) return a.negative = a.negative == b.negative ? a.negative : down, a;
    if (a.kind == ZERO || b.kind == ZERO) return a.kind == ZERO ? b : a;
    if (top(a.size) + a.power < top(b.size) + b.power) return sum(b, a, fpcr);
    int room = 124 - top(a.size);
    a.size <<= room, a.power -= room;
    u128 other = shift_down(b.size, a.power - b.power);
    int swap = a.negative != b.negative && other > a.size;   // the same highest bit, and b is the larger one
    a.size = a.negative == b.negative ? a.size + other : swap ? other - a.size : a.size - other;
    a.negative ^= swap;
    if (!a.size) a.kind = ZERO, a.negative = down;
    return a;
}
static Number quotient(Number a, Number b) {
    Number r = {FINITE, a.negative ^ b.negative};
    if (a.kind == INFINITE || b.kind == ZERO) return r.kind = INFINITE, r;
    if (a.kind == ZERO || b.kind == INFINITE) return r.kind = ZERO, r;
    int room = 126 - top(a.size);
    u128 n = a.size << room;
    r.size = n / b.size << 1 | (n % b.size != 0);
    r.power = a.power - room - b.power - 1;
    return r;
}
static Number root(Number a) {
    int room = 124 - top(a.size);
    room -= (a.power - room) & 1;   // the power has to be even
    u128 left = a.size << room, found = 0;
    for (u128 bit = (u128)1 << 63; bit; bit >>= 1)
        if ((found | bit) * (found | bit) <= left) found |= bit;
    return (Number){FINITE, 0, (a.power - room) / 2 - 1, found << 1 | (found * found != left)};
}

static uint64_t first_nan(Format f, const uint64_t *b, const Number *n, int count, unsigned fpcr) {
    if (!(fpcr & FPCR_DN))
        for (Kind kind = LOUD_NAN; kind >= QUIET_NAN; kind--)
            for (int i = 0; i < count; i++)
                if (n[i].kind == kind) return b[i] | 1ull << (f.fraction - 1);
    return default_nan(f);
}

static int below(Number a, Number b) {   // a < b, with -0 below +0
    if (a.negative != b.negative) return a.negative;
    int less = a.kind != b.kind ? a.kind < b.kind
             : a.kind != FINITE ? 0 : top(a.size) + a.power != top(b.size) + b.power ? top(a.size) + a.power < top(b.size) + b.power
             : a.size << (127 - top(a.size)) < b.size << (127 - top(b.size));
    int same = a.kind == b.kind && (a.kind != FINITE || (a.power == b.power && a.size == b.size));
    return !same && less != a.negative;
}

// The first operand of FRECPS and FRSQRTS comes negated, as in the lifted code. FMADD is a + b * d.
static uint64_t arm(Format f, int op, uint64_t a, uint64_t b, uint64_t d, unsigned fpcr) {
    uint64_t bits[] = {a, b, d};
    Number n[3], two = {FINITE, 0, 1, 1}, three = {FINITE, 0, 0, 3};
    int count = op == FOP_SQRT ? 1 : op == FOP_MADD ? 3 : 2, nans = 0;
    for (int i = 0; i < 3; i++) n[i] = number(f, bits[i], (fpcr & FPCR_FZ) != 0);
    if (op == FOP_MAXNM || op == FOP_MINNM)   // a quiet NaN gives way to a number
        for (int i = 0; i < 2; i++)
            if (n[i].kind == QUIET_NAN && !is_nan(n[1 - i])) return rounded(f, n[1 - i], fpcr);
    for (int i = 0; i < count; i++) nans |= is_nan(n[i]);
    int factor = op == FOP_MADD;              // where the two factors are
    int invalid = (n[factor].kind == ZERO && n[factor + 1].kind == INFINITE) || (n[factor].kind == INFINITE && n[factor + 1].kind == ZERO);
    uint64_t r;
    if (op == FOP_MADD && invalid && n[0].kind == QUIET_NAN) return default_nan(f);
    if (nans) {
        r = first_nan(f, bits, n, count, fpcr);
        return op == FOP_NMUL ? r ^ sign_bit(f) : op == FOP_ABD ? r & ~sign_bit(f) : r;
    }
    switch (op) {
    case FOP_SUB: case FOP_ABD: n[1].negative ^= 1; __attribute__((fallthrough));
    case FOP_ADD:
        r = n[0].kind == INFINITE && n[1].kind == INFINITE && n[0].negative != n[1].negative ? default_nan(f) : rounded(f, sum(n[0], n[1], fpcr), fpcr);
        return op == FOP_ABD ? r & ~sign_bit(f) : r;
    case FOP_MUL: return invalid ? default_nan(f) : rounded(f, product(n[0], n[1]), fpcr);
    case FOP_NMUL: return (invalid ? default_nan(f) : rounded(f, product(n[0], n[1]), fpcr)) ^ sign_bit(f);
    case FOP_MULX:
        if (invalid) return two.negative = n[0].negative ^ n[1].negative, rounded(f, two, fpcr);
        return rounded(f, product(n[0], n[1]), fpcr);
    case FOP_DIV:
        if (n[0].kind == n[1].kind && n[0].kind != FINITE) return default_nan(f);
        return rounded(f, quotient(n[0], n[1]), fpcr);
    case FOP_SQRT:
        if (n[0].kind == ZERO) return rounded(f, n[0], fpcr);
        if (n[0].negative) return default_nan(f);
        return rounded(f, n[0].kind == INFINITE ? n[0] : root(n[0]), fpcr);
    case FOP_MADD: {
        Number p = product(n[1], n[2]);
        if (invalid || (p.kind == INFINITE && n[0].kind == INFINITE && p.negative != n[0].negative)) return default_nan(f);
        return rounded(f, sum(n[0], p, fpcr), fpcr);
    }
    case FOP_RECPS: case FOP_RSQRTS: {
        Number r2 = op == FOP_RECPS ? two : three;
        if (!invalid) r2 = sum(r2, product(n[0], n[1]), fpcr);
        r2.power -= op == FOP_RSQRTS;
        return rounded(f, r2, fpcr);
    }
    default: return rounded(f, n[below(n[0], n[1]) == (op == FOP_MAX || op == FOP_MAXNM)], fpcr);
    }
}

// ---------------------------------------------------------------- the header, with each operation a constant as in lifted code

typedef struct {
    const char *name;
    uint32_t (*one_s)(Cpu *, uint32_t, uint32_t, uint32_t);
    uint64_t (*one_d)(Cpu *, uint64_t, uint64_t, uint64_t);
    vu32 (*all_s)(Cpu *, vu32, vu32, vu32);
    vu64 (*all_d)(Cpu *, vu64, vu64, vu64);
} Operation;

#define OPERATIONS(X) X(ADD) X(SUB) X(MUL) X(NMUL) X(DIV) X(SQRT) X(ABD) X(MADD) X(MULX) X(RECPS) X(RSQRTS) X(MAX) X(MIN) X(MAXNM) X(MINNM)
#define FUNCTIONS(OP)                                                                                                                              \
    static uint32_t OP##_s(Cpu *c, uint32_t a, uint32_t b, uint32_t d) { return bits_s(op_s(c, FOP_##OP, from_s(a), from_s(b), from_s(d))); }       \
    static uint64_t OP##_d(Cpu *c, uint64_t a, uint64_t b, uint64_t d) { return bits_d(op_d(c, FOP_##OP, from_d(a), from_d(b), from_d(d))); }       \
    static vu32 OP##_4s(Cpu *c, vu32 a, vu32 b, vu32 d) { return (vu32)vop_s(c, FOP_##OP, (vf32)a, (vf32)b, (vf32)d); }                             \
    static vu64 OP##_2d(Cpu *c, vu64 a, vu64 b, vu64 d) { return (vu64)vop_d(c, FOP_##OP, (vf64)a, (vf64)b, (vf64)d); }
OPERATIONS(FUNCTIONS)
#define ENTRY(OP) [FOP_##OP] = {#OP, OP##_s, OP##_d, OP##_4s, OP##_2d},
static const Operation OPERATION[] = {OPERATIONS(ENTRY)};
enum { COUNT = sizeof OPERATION / sizeof *OPERATION };

// ---------------------------------------------------------------- operands

static uint64_t seed = 88172645463325252ull;
static uint64_t chance(void) {   // splitmix64
    uint64_t z = seed += 0x9e3779b97f4a7c15ull;
    z = (z ^ z >> 30) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ z >> 27) * 0x94d049bb133111ebull;
    return z ^ z >> 31;
}
static int up_to(int n) { return (int)(chance() % (unsigned)n); }

static uint64_t made(Format f, int exponent) {   // with a fraction that is often at the edge of something
    uint64_t all = (1ull << f.fraction) - 1, half = 1ull << (f.fraction - 1), x;
    int last = 2 * f.bias + 1;
    switch (up_to(8)) {
    case 0: x = 0; break;
    case 1: x = up_to(3) + 1; break;
    case 2: x = all - up_to(3); break;
    case 3: x = half + up_to(3) - 1; break;
    case 4: x = 1ull << up_to(f.fraction); break;
    default: x = chance() & all;
    }
    exponent = exponent < 0 ? 0 : exponent > last ? last : exponent;
    return (uint64_t)exponent << f.fraction | x | (chance() & 1 ? sign_bit(f) : 0);
}
static uint64_t any(Format f) {
    switch (up_to(8)) {
    case 0: return made(f, 0);                             // zeros and denormal numbers
    case 1: return made(f, up_to(3));
    case 2: return made(f, 2 * f.bias + 1);                // infinities and NaNs
    case 3: return made(f, 2 * f.bias - up_to(3));
    case 4: return chance() & 1 ? (chance() & 1 ? sign_bit(f) : 0) : infinity(f) | (chance() & 1 ? sign_bit(f) : 0);
    case 5: return made(f, up_to(2 * f.bias + 2));
    default: return made(f, f.bias - 4 + up_to(8));
    }
}

// Three operands. Many of the second and third ones are chosen so that the result is near a place where the host and
// Arm could part: the smallest normal number, the largest one, or nothing left of a sum.
static void operands(Format f, int op, uint64_t x[3]) {
    for (int i = 0; i < 3; i++) x[i] = any(f);
    int first = op == FOP_MADD, exponent = (int)((x[first] & infinity(f)) >> f.fraction), aim = up_to(4);
    if (aim == 3) return;
    int wanted = aim == 0 ? 1 - up_to(3) : aim == 1 ? 2 * f.bias + 1 - up_to(3) : f.bias + 1 - up_to(3);
    if (op == FOP_DIV) x[1] = made(f, exponent - wanted + f.bias);
    else if (op == FOP_ADD || op == FOP_SUB || op == FOP_ABD || op >= FOP_MAX) x[1] = ((x[0] + (uint64_t)up_to(5) - 2) & (sign_bit(f) - 1)) | (chance() & 1 ? sign_bit(f) : 0);
    else x[first + 1] = made(f, wanted + f.bias - exponent);
    if (op == FOP_MADD && chance() & 1) x[0] = made(f, wanted - up_to(3) * (f.fraction / 2));
    if (op == FOP_DIV && !up_to(4)) x[0] = (x[1] & ~infinity(f)) | (uint64_t)up_to(3) << f.fraction, x[1] = made(f, f.bias + up_to(2));
}

// ---------------------------------------------------------------- the comparison

static long long compared, wrong;

static int same(Format f, uint64_t got, uint64_t want, unsigned fpcr) {
    if (got == want) return 1;
#ifdef NATIVE
    uint64_t size = want & ~sign_bit(f), smallest = 1ull << f.fraction;
    if (size > infinity(f)) return (got & ~sign_bit(f)) > infinity(f);
    return fpcr & FPCR_FZ && !size && (got & ~sign_bit(f)) == smallest;
#else
    (void)f, (void)fpcr;
    return 0;
#endif
}
static void look(Format f, const char *form, int op, unsigned fpcr, const uint64_t x[3], uint64_t got, uint64_t want) {
    compared++;
    if (!same(f, got, want, fpcr) && wrong++ < 25)
        printf("%s %s, FPCR %08x, of %llx %llx %llx: %llx, Arm has %llx\n", OPERATION[op].name, form, fpcr, (unsigned long long)x[0],
               (unsigned long long)x[1], (unsigned long long)x[2], (unsigned long long)got, (unsigned long long)want);
}

static void round_of(Cpu *c, int op, int width) {
    const Operation *o = &OPERATION[op];
    Format f = width == 32 ? SINGLE : DOUBLE;
    int lanes = 128 / width, fpcr = (int)c->fpcr;
    uint64_t x[4][3], want[4];
    for (int i = 0; i < lanes; i++) {
        operands(f, op, x[i]);
        want[i] = arm(f, op, x[i][0], x[i][1], x[i][2], fpcr);
        look(f, "of one", op, fpcr, x[i], width == 32 ? o->one_s(c, x[i][0], x[i][1], x[i][2]) : o->one_d(c, x[i][0], x[i][1], x[i][2]), want[i]);
    }
    if (width == 64) {
        vu64 r = o->all_d(c, (vu64){x[0][0], x[1][0]}, (vu64){x[0][1], x[1][1]}, (vu64){x[0][2], x[1][2]});
        for (int i = 0; i < 2; i++) look(f, "of 2D", op, fpcr, x[i], r[i], want[i]);
        return;
    }
    vu32 v[3];
    for (int i = 0; i < 12; i++) v[i % 3][i / 3] = (uint32_t)x[i / 3][i % 3];
    vu32 r = o->all_s(c, v[0], v[1], v[2]);
    for (int i = 0; i < 4; i++) look(f, "of 4S", op, fpcr, x[i], r[i], want[i]);
    for (int i = 0; i < 3; i++) v[i] = (vu32)v_low((vu64)v[i]);   // the callers hand a half vector over like this
    r = o->all_s(c, v[0], v[1], v[2]);
    for (int i = 0; i < 2; i++) look(f, "of 2S", op, fpcr, x[i], r[i], want[i]);
}

int main(int argc, char **argv) {
    int rounds = argc > 1 ? atoi(argv[1]) : 10000;
    unsigned host = _mm_getcsr();
    static Cpu c;
    for (unsigned mode = 0; mode < 16; mode++) {
#ifdef NATIVE
        if (mode & 3) continue;
#endif
        c.fpcr = (uint64_t)mode << 22;
        rt_fpcr_sync(&c);
        unsigned set = _mm_getcsr() & ~_MM_EXCEPT_MASK;
        for (int op = 0; op < COUNT; op++)
            for (int i = 0; i < rounds; i++) round_of(&c, op, 32), round_of(&c, op, 64);
        if ((_mm_getcsr() & ~_MM_EXCEPT_MASK) != set) wrong++, printf("FPCR %08x: the host's FP mode was not put back\n", (unsigned)c.fpcr);
    }
    _mm_setcsr(host);
    printf("%lld results, %lld wrong\n", compared, wrong);
    return wrong != 0;
}
