// The tables of the ASTC format, after chapter 23 of the Khronos Data Format Specification. Section names are its.
#include "astc_tables.h"

#include <string.h>

enum { TRIT = 16, QUINT = 32 };

// "Integer Sequence Encoding": the levels in order are 1 bit, a trit, 2 bits, a quint, a trit and a bit, 3 bits, ...
static uint32_t shape_of(int level) {
    if (level == 0) return 1;
    const int step = (level - 1) / 3;
    switch ((level - 1) % 3) {
    case 0: return (uint32_t)step | TRIT;
    case 1: return (uint32_t)step + 2;
    default: return (uint32_t)step | QUINT;
    }
}

static int bits_of(int count, uint32_t shape) {
    const int n = count * (int)(shape & 15);
    return shape & TRIT ? n + (8 * count + 4) / 5 : shape & QUINT ? n + (7 * count + 2) / 3 : n;
}

static uint32_t field(uint32_t v, int at, int n) { return v >> at & ((1u << n) - 1); }

static uint16_t trits_of(uint32_t v) {
    uint32_t t[5], c;
    if (field(v, 2, 3) == 7) c = field(v, 5, 3) << 2 | field(v, 0, 2), t[3] = t[4] = 2;
    else {
        c = field(v, 0, 5);
        if (field(v, 5, 2) == 3) t[4] = 2, t[3] = field(v, 7, 1);
        else t[4] = field(v, 7, 1), t[3] = field(v, 5, 2);
    }
    if (field(c, 0, 2) == 3) t[2] = 2, t[1] = field(c, 4, 1), t[0] = field(c, 3, 1) ? 2 : field(c, 2, 1);
    else if (field(c, 2, 2) == 3) t[2] = 2, t[1] = 2, t[0] = field(c, 0, 2);
    else t[2] = field(c, 4, 1), t[1] = field(c, 2, 2), t[0] = field(c, 1, 1) ? 2 : field(c, 0, 1);
    return (uint16_t)(t[0] | t[1] << 2 | t[2] << 4 | t[3] << 6 | t[4] << 8);
}

static uint16_t quints_of(uint32_t v) {
    uint32_t q[3], c;
    if (field(v, 1, 2) == 3 && field(v, 5, 2) == 0) {
        const uint32_t odd = v & 1;
        q[0] = q[1] = 4;
        q[2] = odd ? 4 : field(v, 3, 2);
    } else {
        if (field(v, 1, 2) == 3) q[2] = 4, c = field(v, 3, 2) << 3 | (field(v, 5, 2) ^ 3) << 1 | (v & 1);
        else q[2] = field(v, 5, 2), c = field(v, 0, 5);
        if (field(c, 0, 3) == 5) q[1] = 4, q[0] = field(c, 3, 2);
        else q[1] = field(c, 3, 2), q[0] = field(c, 0, 3);
    }
    return (uint16_t)(q[0] | q[1] << 3 | q[2] << 6);
}

// Bits repeated until `to` of them are there.
static uint32_t repeat(uint32_t v, int n, int to) {
    uint32_t r = 0;
    for (int have = 0; have < to; have += n) r = r << n | v;
    const int extra = (to + n - 1) / n * n - to;
    return r >> extra;
}

// "Endpoint Unquantization" and "Weight Unquantization". With a trit or quint d and bits: the lowest bit, repeated,
// turns the scale over for odd numbers; the others make b by a pattern, a letter for each bit of the number from the
// second on ('b' is bit 1).
typedef struct { const char *pattern; int factor; } Rule;
static uint32_t scaled(uint32_t bits, uint32_t d, const Rule *r, int width) {
    const uint32_t turn = bits & 1 ? (1u << width) - 1 : 0;
    uint32_t b = 0;
    for (const char *p = r->pattern; *p; p++) b = b << 1 | (*p == '0' ? 0 : bits >> (*p - 'a') & 1);
    const uint32_t t = (d * (uint32_t)r->factor + b) ^ turn;
    return (turn & 1u << (width - 2)) | t >> 2;
}

static uint8_t colour_of(uint32_t v, uint32_t shape) {
    static const Rule trit[7] = {{0}, {"000000000", 204}, {"b000b0bb0", 93}, {"cb000cbcb", 44}, {"dcb000dcb", 22}, {"edcb000ed", 11}, {"fedcb000f", 5}};
    static const Rule quint[6] = {{0}, {"000000000", 113}, {"b0000bb00", 54}, {"cb0000cbc", 26}, {"dcb0000dc", 13}, {"edcb0000e", 6}};
    const int n = shape & 15;
    if (shape < TRIT) return (uint8_t)repeat(v, n, 8);
    return (uint8_t)scaled(field(v, 0, n), v >> n, shape & TRIT ? &trit[n] : &quint[n], 9);
}

static uint8_t weight_of(uint32_t v, uint32_t shape) {
    static const Rule trit[4] = {{0}, {"0000000", 50}, {"b000b0b", 23}, {"cb000cb", 11}};
    static const Rule quint[3] = {{0}, {"0000000", 28}, {"b0000b0", 13}};
    static const uint8_t thirds[3] = {0, 32, 63}, fifths[5] = {0, 16, 32, 47, 63};
    const int n = shape & 15;
    const uint32_t w = shape < TRIT ? repeat(v, n, 6) : shape == TRIT ? thirds[v] : shape == QUINT ? fifths[v]
                     : scaled(field(v, 0, n), v >> n, shape & TRIT ? &trit[n] : &quint[n], 7);
    return (uint8_t)(w > 32 ? w + 1 : w);   // 64 is full
}

// "Block Mode": bits 0 to 10 say how large the grid of weights is, how fine they are and whether there are two planes.
static uint32_t mode_of(uint32_t m) {
    const uint32_t a = field(m, 5, 2), b = field(m, 7, 2);
    uint32_t fine = field(m, 4, 1), high = field(m, 9, 1), planes = 1 + field(m, 10, 1), w, h;
    if (field(m, 0, 9) == 0x1FC) return 0;
    if (field(m, 0, 2)) {
        fine |= field(m, 0, 2) << 1;
        switch (field(m, 2, 2)) {
        case 0: w = b + 4, h = a + 2; break;
        case 1: w = b + 8, h = a + 2; break;
        case 2: w = a + 2, h = b + 8; break;
        default:
            if (b & 2) w = (b & 1) + 2, h = a + 2;
            else w = a + 2, h = (b & 1) + 6;
        }
    } else {
        fine |= field(m, 2, 2) << 1;
        switch (b) {
        case 0: w = 12, h = a + 2; break;
        case 1: w = a + 2, h = 12; break;
        case 2: w = a + 6, h = field(m, 9, 2) + 6, high = 0, planes = 1; break;   // its height takes those two bits
        default:
            if (a > 1) return 0;
            w = a ? 10 : 6, h = a ? 6 : 10;
        }
    }
    if (fine < 2) return 0;
    const uint32_t level = fine - 2 + 6 * high, count = w * h * planes;
    if (count > 64) return 0;
    const uint32_t bits = (uint32_t)bits_of((int)count, shape_of((int)level));
    if (bits < 24 || bits > 96) return 0;
    return w | h << 4 | planes << 8 | level << 10 | bits << 14;
}

void astc_tables(AstcTables *t) {
    memset(t, 0, sizeof *t);
    for (uint32_t m = 0; m < 2048; m++) t->mode[m] = mode_of(m);
    for (int l = 0; l < ASTC_LEVELS; l++) t->shape[l] = shape_of(l);
    for (uint32_t v = 0; v < 256; v++) t->trits[v] = trits_of(v);
    for (uint32_t v = 0; v < 128; v++) t->quints[v] = quints_of(v);
    for (int pairs = 1; pairs <= 9; pairs++)
        for (int room = 0; room < 128; room++) {
            int l = ASTC_LEVELS - 1;
            while (l >= ASTC_COARSEST_COLOUR && bits_of(2 * pairs, t->shape[l]) > room) l--;
            t->level[pairs - 1][room] = l < ASTC_COARSEST_COLOUR ? ASTC_NO_LEVEL : (uint8_t)l;
        }
    for (int l = 0; l < ASTC_LEVELS; l++) {
        const uint32_t s = t->shape[l], n = (s & TRIT ? 3u : s & QUINT ? 5u : 1u) << (s & 15);
        for (uint32_t v = 0; v < n; v++) {
            if (l < ASTC_WEIGHT_LEVELS) t->weight[l][v] = weight_of(v, s);
            if (l >= ASTC_COARSEST_COLOUR) t->colour[l - ASTC_COARSEST_COLOUR][v] = colour_of(v, s);
        }
    }
}
