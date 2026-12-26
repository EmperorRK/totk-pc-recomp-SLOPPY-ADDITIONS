// ASTC textures to RGBA8 on the CPU: 2D blocks, LDR, written from the ASTC chapter of the Khronos Data Format
// Specification. The rounding is that of the specification's 8-bit path, which is astcenc's too: end points widen to 16
// bits, the weights blend them, and the top byte is the texel. What an LDR decoder has to refuse comes out magenta: the
// whole block when it is malformed or an HDR constant, one partition when its end points are HDR.
//
// Everything that depends on small numbers only is worked out once, at the first use (tables_make): what the 2048 block
// modes mean, the digits behind the packed base-3 and base-5 groups, and the value every quantized number stands for. A
// block is then: its mode, its weights (from the top end of the block, bits reversed), its end points (from the low end), and
// a loop over the texels.
//
// This file needs nothing of the program but tex.h: the companion's map (installer/companion/map_tiles.py) builds it alone.
#include "tex.h"

#include <string.h>

typedef unsigned __int128 Bits;   // a block or what is left of it; what is read past its end is 0
typedef int32_t Rgba __attribute__((vector_size(16)));

static inline uint32_t field(Bits b, int at, int n) { return (uint32_t)(b >> at) & ((1u << n) - 1); }

// ---- quantized numbers
// A number of a level is a digit of base 1, 3 or 5 above some plain bits. The specification orders the levels by their
// count of values, 2 to 256
enum { LEVELS = 21, WEIGHT_LEVELS = 12, FIRST_COLOUR_LEVEL = 4, LONGEST = 5 };
static const struct { uint8_t base, bits; } levels[LEVELS] = {
    {1, 1}, {3, 0}, {1, 2}, {5, 0}, {3, 1}, {1, 3}, {5, 1}, {3, 2}, {1, 4}, {5, 2}, {3, 3},
    {1, 5}, {5, 3}, {3, 4}, {1, 6}, {5, 4}, {3, 5}, {1, 7}, {5, 5}, {3, 6}, {1, 8}};

// The digits of a group of numbers share one code, whose bits stand in pieces after the plain bits of each number
typedef struct { uint8_t numbers, piece[LONGEST], code_bits; } Group;
static const Group groups[6] = {[1] = {1, {0}, 0}, [3] = {5, {2, 2, 1, 2, 1}, 8}, [5] = {3, {3, 2, 2}, 7}};

static uint8_t digits3[256][LONGEST], digits5[128][LONGEST];
static uint8_t colour_value[LEVELS][256], weight_value[WEIGHT_LEVELS][32];   // by digit << bits | plain bits
static uint8_t colour_level[10][128];                                        // by pairs of numbers and the bits for them; 0 none
static struct { uint8_t w, h, planes, level, bits; } modes[2048];            // w 0: reserved

// Bits that n numbers of a level take: whole ones, the last group's code cut short after its last number
static int bits_of(int n, int level) {
    const Group *g = &groups[levels[level].base];
    return n * levels[level].bits + (n * g->code_bits + g->numbers - 1) / g->numbers;
}

static int at_most(int v, int top) { return v > top ? top : v; }

// "C.2.12 Integer Sequence Encoding". Each code has room for a few combinations more than the digits need; those that hold
// two or more highest digits are the ones moved about
static void digits3_make(unsigned t, uint8_t *d) {
    unsigned rest = t & 31;
    if ((t >> 2 & 7) == 7) rest = (t >> 5) << 2 | (t & 3), d[3] = d[4] = 2;
    else if ((t >> 5 & 3) == 3) d[4] = 2, d[3] = t >> 7;
    else d[4] = t >> 7, d[3] = t >> 5 & 3;
    unsigned low = rest & 3, mid = rest >> 2 & 3, high = rest >> 4;
    if (low == 3) d[2] = 2, d[1] = high, d[0] = at_most(mid, 2);
    else if (mid == 3) d[2] = 2, d[1] = 2, d[0] = low;
    else d[2] = high, d[1] = mid, d[0] = at_most(low, 2);
}

static void digits5_make(unsigned q, uint8_t *d) {
    unsigned rest = q & 31, top = q >> 5;
    d[2] = top;
    if ((q >> 1 & 3) == 3) {
        if (!top) { d[0] = d[1] = 4, d[2] = q & 1 ? 4 : q >> 3 & 3; return; }
        d[2] = 4, rest = (q >> 3 & 3) << 3 | (top ^ 3) << 1 | (q & 1);
    }
    int second = (rest & 7) == 5;
    d[1] = second ? 4 : rest >> 3, d[0] = second ? rest >> 3 : rest & 7;
}

// The value a number stands for, of width bits. Plain bits are repeated. With a digit the specification gives, for each count
// of plain bits, a factor for the digit and a pattern in which b, c ... are the plain bits above the lowest; the lowest, a,
// mirrors the scale
static int spread(int base, int bits, int number, int width, const char *pattern, int factor) {
    int low = number & ((1 << bits) - 1), digit = number >> bits, v = 0;
    if (base == 1) {
        for (int have = 0; have < width; have += bits) v = v << bits | low;
        return v >> ((bits - width % bits) % bits);
    }
    for (const char *p = pattern; *p; p++) v = v << 1 | (*p != '0' ? low >> (*p - 'a') & 1 : 0);
    int mirror = low & 1 ? (2 << width) - 1 : 0;
    return ((digit * factor + v) ^ mirror) >> 2 | (mirror & 1 << (width - 1));
}

static void values_make(void) {
    static const struct { const char *pattern; int factor; } colour3[] = {{0}, {"000000000", 204}, {"b000b0bb0", 93},
        {"cb000cbcb", 44}, {"dcb000dcb", 22}, {"edcb000ed", 11}, {"fedcb000f", 5}},
        colour5[] = {{0}, {"000000000", 113}, {"b0000bb00", 54}, {"cb0000cbc", 26}, {"dcb0000dc", 13}, {"edcb0000e", 6}},
        weight3[] = {{0}, {"0000000", 50}, {"b000b0b", 23}, {"cb000cb", 11}}, weight5[] = {{0}, {"0000000", 28}, {"b0000b0", 13}};
    static const uint8_t bare3[] = {0, 32, 63}, bare5[] = {0, 16, 32, 47, 63};   // weights that are a digit alone
    for (int l = 0; l < LEVELS; l++) {
        int base = levels[l].base, bits = levels[l].bits, three = base == 3;
        for (int n = 0; n < base << bits; n++) {
            if (l >= FIRST_COLOUR_LEVEL)
                colour_value[l][n] = spread(base, bits, n, 8, base == 1 ? NULL : three ? colour3[bits].pattern : colour5[bits].pattern,
                                            base == 1 ? 0 : three ? colour3[bits].factor : colour5[bits].factor);
            if (l >= WEIGHT_LEVELS) continue;
            int v = !bits ? (three ? bare3 : bare5)[n]
                          : spread(base, bits, n, 6, base == 1 ? NULL : three ? weight3[bits].pattern : weight5[bits].pattern,
                                   base == 1 ? 0 : three ? weight3[bits].factor : weight5[bits].factor);
            weight_value[l][n] = v + (v > 32);   // 0 to 64, so that a whole weight is exact
        }
    }
    for (int pairs = 1; pairs < 10; pairs++)
        for (int room = 0; room < 128; room++)
            for (int l = FIRST_COLOUR_LEVEL; l < LEVELS; l++)
                if (bits_of(2 * pairs, l) <= room) colour_level[pairs][room] = l;
}

// ---- block modes: the size of the weight grid, how fine the weights are, one set of them or two
static void mode_make(unsigned m) {
    unsigned a = m >> 5 & 3, b = m >> 7 & 3, kind = m >> 2 & 3, w, h, fine = m >> 9 & 1, two = m >> 10 & 1, range;
    if (m & 3) {
        range = (m & 3) << 1;
        switch (kind) {
        case 0: w = b + 4, h = a + 2; break;
        case 1: w = b + 8, h = a + 2; break;
        case 2: w = a + 2, h = b + 8; break;
        default: w = b & 2 ? (b & 1) + 2 : a + 2, h = b & 2 ? a + 2 : (b & 1) + 6; break;
        }
    } else {
        if (!kind) return;   // void extents among them
        range = kind << 1;
        switch (b) {
        case 0: w = 12, h = a + 2; break;
        case 1: w = a + 2, h = 12; break;
        case 2: w = a + 6, h = (m >> 9 & 3) + 6, fine = two = 0; break;   // the two bits belong to the height here
        default:
            if (a > 1) return;
            w = a ? 10 : 6, h = 16 - w;
        }
    }
    int count = w * h << two, level = (range | (m >> 4 & 1)) - 2 + 6 * fine, bits = bits_of(count, level);
    if (count > 64 || bits < 24 || bits > 96) return;
    modes[m].w = w, modes[m].h = h, modes[m].planes = 1 + two, modes[m].level = level, modes[m].bits = bits;
}

static void tables_make(void) {
    for (unsigned i = 0; i < 256; i++) digits3_make(i, digits3[i]);
    for (unsigned i = 0; i < 128; i++) digits5_make(i, digits5[i]);
    values_make();
    for (unsigned m = 0; m < 2048; m++) mode_make(m);
}

// The first caller makes them, which is a matter of microseconds; others that come meanwhile wait on the spot
static void tables_need(void) {
    enum { MISSING, IN_WORK, READY };
    static int state;
    int was = __atomic_load_n(&state, __ATOMIC_ACQUIRE);
    if (was == READY) return;
    if (was == MISSING && __atomic_compare_exchange_n(&state, &was, IN_WORK, 0, __ATOMIC_ACQUIRE, __ATOMIC_ACQUIRE)) {
        tables_make();
        __atomic_store_n(&state, READY, __ATOMIC_RELEASE);
        return;
    }
    while (__atomic_load_n(&state, __ATOMIC_ACQUIRE) != READY) __builtin_ia32_pause();
}

// count numbers from the low end of b, as the values they stand for
static void read_numbers(Bits b, int count, int level, const uint8_t *value, uint8_t *out) {
    int bits = levels[level].bits;
    const Group *g = &groups[levels[level].base];
    const uint8_t(*digits)[LONGEST] = levels[level].base == 3 ? digits3 : digits5;
    if (!g->code_bits) {
        for (int i = 0; i < count; i++, b >>= bits) out[i] = value[field(b, 0, bits)];
        return;
    }
    for (int i = 0; i < count; i += g->numbers) {
        int here = at_most(count - i, g->numbers), code = 0, at = 0;
        uint8_t low[LONGEST];
        for (int k = 0; k < here; k++) {
            low[k] = field(b, 0, bits);
            code |= field(b, bits, g->piece[k]) << at;
            b >>= bits + g->piece[k], at += g->piece[k];
        }
        for (int k = 0; k < here; k++) out[i + k] = value[digits[code][k] << bits | low[k]];
    }
}

// ---- end points
typedef struct { Rgba from, to; } Line;

static inline int within_byte(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

// A number that is stored as base and offset: the offset's top bit is the base's; 6 bits with a sign remain
static inline int base_of(const uint8_t *v) { return v[0] >> 1 | (v[1] & 0x80); }
static inline int offset_of(const uint8_t *v) { return ((v[1] >> 1 & 0x3f) ^ 0x20) - 0x20; }

// Colours near grey keep red and green as their distance from blue, which the order of the two end points tells
static inline Rgba from_blue(Rgba c) { return (Rgba){(c[0] + c[2]) >> 1, (c[1] + c[2]) >> 1, c[2], c[3]}; }
static inline Line line_of(Rgba a, Rgba b, int swapped) { return swapped ? (Line){from_blue(b), from_blue(a)} : (Line){a, b}; }

// The modes come in fours by their count of numbers (2, 4, 6, 8); the HDR ones among them are magenta
static Line end_points(int mode, const uint8_t *v) {
    Rgba a = {0, 0, 0, 255}, b = {0, 0, 0, 255};
    switch (mode) {
    case 0:   // two greys
        return (Line){{v[0], v[0], v[0], 255}, {v[1], v[1], v[1], 255}};
    case 1: {   // a grey and what is above it
        int l = v[0] >> 2 | (v[1] & 0xc0), h = at_most(l + (v[1] & 0x3f), 255);
        return (Line){{l, l, l, 255}, {h, h, h, 255}};
    }
    case 4:   // two greys, two alphas
        return (Line){{v[0], v[0], v[0], v[2]}, {v[1], v[1], v[1], v[3]}};
    case 5: {   // the same as base and offset
        int l = base_of(v), h = within_byte(l + offset_of(v)), x = base_of(v + 2), y = within_byte(x + offset_of(v + 2));
        return (Line){{l, l, l, x}, {h, h, h, y}};
    }
    case 10:   // a colour and how much of it, two alphas
        a[3] = v[4], b[3] = v[5];   // fall through
    case 6:
        for (int c = 0; c < 3; c++) b[c] = v[c], a[c] = v[c] * v[3] >> 8;
        return (Line){a, b};
    case 8: case 12:   // two colours
        for (int c = 0; c < mode / 4 + 1; c++) a[c] = v[2 * c], b[c] = v[2 * c + 1];
        return line_of(a, b, a[0] + a[1] + a[2] > b[0] + b[1] + b[2]);
    case 9: case 13: {   // a colour and offsets
        int sum = 0;
        for (int c = 0; c < mode / 4 + 1; c++) a[c] = base_of(v + 2 * c), b[c] = a[c] + offset_of(v + 2 * c);
        for (int c = 0; c < 3; c++) sum += offset_of(v + 2 * c);
        Line l = line_of(a, b, sum < 0);
        for (int c = 0; c < 4; c++) l.from[c] = within_byte(l.from[c]), l.to[c] = within_byte(l.to[c]);
        return l;
    }
    default:
        return (Line){{255, 0, 255, 255}, {255, 0, 255, 255}};
    }
}

// ---- partitions: which of the up to four lines a texel is on. The seed gives each a plane over the block, and the texel
// belongs to the highest, the first of equals
typedef struct { uint8_t x[4], y[4], start[4]; } Planes;

static uint32_t mix(uint32_t h) {
    h ^= h >> 15, h *= 0xeede0891u;   // the product is the specification's h -= h << 17, h += h << 7, h += h << 4
    h ^= h >> 5, h += h << 16;
    h ^= h >> 7, h ^= h >> 3, h ^= h << 6, h ^= h >> 17;
    return h;
}

static Planes planes_of(unsigned seed, int parts) {
    seed += (parts - 1) << 10;
    uint32_t r = mix(seed);
    int one = seed & 2 ? 4 : 5, other = parts == 3 ? 6 : 5;
    Planes p;
    for (int i = 0; i < 4; i++) {
        int sx = r >> 8 * i & 15, sy = r >> (8 * i + 4) & 15;
        p.x[i] = sx * sx >> (seed & 1 ? one : other), p.y[i] = sy * sy >> (seed & 1 ? other : one);
        p.start[i] = r >> (14 - 4 * i) & 63;
    }
    return p;
}

static inline int part_at(const Planes *p, int parts, int x, int y) {
    int best = 0, highest = -1;
    for (int i = 0; i < parts; i++) {
        int h = (p->x[i] * x + p->y[i] * y + p->start[i]) & 63;
        if (h > highest) highest = h, best = i;
    }
    return best;
}

// ---- a block
typedef struct { uint8_t *to; size_t row; uint32_t w, h; } Out;   // where its texels go, w x h of them wanted

static void fill(const Out *o, const uint8_t rgba[4]) {
    for (uint32_t y = 0; y < o->h; y++)
        for (uint32_t x = 0; x < o->w; x++) memcpy(o->to + y * o->row + 4 * x, rgba, 4);
}

// One colour for a whole region; the 16-bit channels fill the upper half. It also says how far around the block the colour
// goes on, which only has to make sense here
static int constant(Bits b, uint8_t rgba[4]) {
    if (field(b, 9, 3) != 6) return 0;   // HDR, or bits that have to be set are not
    uint32_t s0 = field(b, 12, 13), s1 = field(b, 25, 13), t0 = field(b, 38, 13), t1 = field(b, 51, 13);
    if ((s0 & s1 & t0 & t1) != 0x1fff && (s0 >= s1 || t0 >= t1)) return 0;
    for (int c = 0; c < 4; c++) rgba[c] = field(b, 72 + 16 * c, 8);
    return 1;
}

typedef struct {
    int parts, second;       // second: the channel with weights of its own, -1 none
    Line line[4];
    int gw, gh;
    uint8_t weight[2][80];   // of the grid; the rows after the last are read with a factor of 0
    Planes planes;
} Block;

static int read_block(Bits b, uint32_t bw, uint32_t bh, Block *o) {
    unsigned m = field(b, 0, 11);
    int parts = field(b, 11, 2) + 1, planes = modes[m].planes, grid = modes[m].w * modes[m].h, end = 128 - modes[m].bits;
    if (!grid || modes[m].w > bw || modes[m].h > bh || (planes == 2 && parts == 4)) return 0;
    o->parts = parts, o->gw = modes[m].w, o->gh = modes[m].h;

    uint8_t w[64];
    Bits top = (Bits)__builtin_bitreverse64((uint64_t)b) << 64 | __builtin_bitreverse64((uint64_t)(b >> 64));
    read_numbers(top, grid * planes, modes[m].level, weight_value[modes[m].level], w);
    memset(o->weight, 0, sizeof o->weight);
    if (planes == 1) memcpy(o->weight[0], w, grid);
    else for (int i = 0; i < 2 * grid; i++) o->weight[i & 1][i >> 1] = w[i];

    // How each partition's end points are stored. Several share 6 bits near the start, and go on below the weights when they
    // are not all alike
    int mode[4] = {field(b, 13, 4)}, start = 17;
    if (parts > 1) {
        start = 29;
        int more = 3 * parts - 4, common = field(b, 23, 2);
        uint32_t code = field(b, 25, 4) | field(b, end - more, more) << 4;
        if (common) end -= more;
        for (int i = 0; i < parts; i++)
            mode[i] = !common ? code & 15 : (common - 1 + (code >> i & 1)) << 2 | (code >> (parts + 2 * i) & 3);
        o->planes = planes_of(field(b, 13, 10), parts);
    }
    if (planes == 2) end -= 2;
    o->second = planes == 2 ? (int)field(b, end, 2) : -1;

    int pairs = 0;
    for (int i = 0; i < parts; i++) pairs += mode[i] / 4 + 1;
    if (pairs > 9 || end < start || !colour_level[pairs][end - start]) return 0;
    uint8_t v[18];
    const uint8_t *next = v;
    int level = colour_level[pairs][end - start];
    read_numbers(b >> start, 2 * pairs, level, colour_value[level], v);
    for (int i = 0; i < parts; i++) o->line[i] = end_points(mode[i], next), next += 2 * (mode[i] / 4 + 1);
    return 1;
}

// Where the texels of a block's side lie on the grid's: the grid point before, and sixteenths to the next
static void places(uint32_t side, int grid, uint8_t *at, uint8_t *part) {
    uint32_t scale = (1024 + side / 2) / (side - 1);
    for (uint32_t i = 0; i < side; i++) {
        uint32_t p = (scale * i * (grid - 1) + 32) >> 6;
        at[i] = p >> 4, part[i] = p & 15;
    }
}

static void write_block(Block *b, uint32_t bw, uint32_t bh, bool srgb, const Out *o) {
    typedef uint8_t Texel __attribute__((vector_size(4)));
    Rgba base[4], span[4];
    for (int i = 0; i < b->parts; i++) {
        // 8 bits to 16: the byte twice, or for sRGB the byte and a half
        Rgba from = srgb ? b->line[i].from * 256 + 128 : b->line[i].from * 257;
        Rgba to = srgb ? b->line[i].to * 256 + 128 : b->line[i].to * 257;
        base[i] = from * 64 + 32, span[i] = to - from;
    }
    uint8_t gx[12], fx[12], gy[12], fy[12];
    places(bw, b->gw, gx, fx), places(bh, b->gh, gy, fy);
    int spacing = bw * bh < 31 ? 2 : 1;   // small blocks take every other place of the partition pattern
    for (uint32_t y = 0; y < o->h; y++) {
        uint8_t *to = o->to + y * o->row;
        for (uint32_t x = 0; x < o->w; x++, to += 4) {
            int both = (fx[x] * fy[y] + 8) >> 4, right = fx[x] - both, below = fy[y] - both, here = 16 - fx[x] - below;
            const uint8_t *g = b->weight[0] + gy[y] * b->gw + gx[x];
#define BLEND(g) ((g[0] * here + g[1] * right + g[b->gw] * below + g[b->gw + 1] * both + 8) >> 4)
            int w = BLEND(g);
            Rgba weights = {w, w, w, w};
            if (b->second >= 0) g += sizeof b->weight[0], weights[b->second] = BLEND(g);
            int p = b->parts > 1 ? part_at(&b->planes, b->parts, x * spacing, y * spacing) : 0;
            Texel t = __builtin_convertvector((base[p] + span[p] * weights) >> 14, Texel);
            memcpy(to, &t, 4);
        }
    }
}

static bool decode(const uint8_t block[16], uint32_t bw, uint32_t bh, bool srgb, const Out *o) {
    static const uint8_t magenta[4] = {255, 0, 255, 255};
    Bits b;
    memcpy(&b, block, 16);
    uint8_t rgba[4];
    if (field(b, 0, 9) == 0x1fc) {
        int fine = constant(b, rgba);
        fill(o, fine ? rgba : magenta);
        return fine;
    }
    Block r;
    if (!read_block(b, bw, bh, &r)) { fill(o, magenta); return false; }
    write_block(&r, bw, bh, srgb, o);
    return true;
}

static int is_footprint(uint32_t bw, uint32_t bh) { return bw >= 4 && bh >= 4 && bw <= 12 && bh <= 12; }

bool astc_decode_block(const uint8_t block[16], uint32_t bw, uint32_t bh, bool srgb, uint8_t *rgba_out) {
    if (!is_footprint(bw, bh)) return false;
    tables_need();
    return decode(block, bw, bh, srgb, &(Out){rgba_out, bw * 4, bw, bh});
}

void astc_decode_ldr(const uint8_t *blocks, uint32_t width, uint32_t height, uint32_t bw, uint32_t bh, bool srgb,
                     uint8_t *rgba_out) {
    if (!is_footprint(bw, bh)) return;
    tables_need();
    size_t row = (size_t)width * 4;
    for (uint32_t y = 0; y < height; y += bh)
        for (uint32_t x = 0; x < width; x += bw, blocks += 16) {   // the last ones of a row and column are cut to the picture
            uint32_t w = width - x < bw ? width - x : bw, h = height - y < bh ? height - y : bh;
            decode(blocks, bw, bh, srgb, &(Out){rgba_out + y * row + 4 * (size_t)x, row, w, h});
        }
}
