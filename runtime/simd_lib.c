// The parts of the vector helpers that are too long to repeat in every chunk of generated code (simd_crypto.h).
#include "cpu.h"

uint32_t crc32_after[8][256];
static uint8_t aes_sbox[256], aes_inverse_sbox[256];

// Product with x of a polynomial over GF(2)/(x^8 + x^4 + x^3 + x + 1), the field of AES, in each lane
static vu8 aes_doubled(vu8 a) { return a << 1 ^ ((vu8)(a > 127) & 0x1b); }

__attribute__((constructor)) static void make_tables(void) {
    for (int b = 0; b < 256; b++) {
        uint32_t crc = b;
        for (int k = 0; k < 8; k++) {   // each byte that follows shifts eight more bits out
            for (int bit = 0; bit < 8; bit++) crc = crc >> 1 ^ (0xedb88320 & -(crc & 1));
            crc32_after[k][b] = crc;
        }
    }
    // Every number but 0 is a power of 3 in the field, and 3^i has the inverse 3^(255 - i)
    uint8_t power[256], x = 1;
    for (int i = 0; i < 256; i++) power[i] = x, x ^= aes_doubled((vu8){x})[0];
    for (int i = 0; i < 256; i++) {
        uint8_t number = i < 255 ? power[i] : 0, inverse = i < 255 ? power[255 - i] : 0, s = 0x63;
        for (int r = 0; r < 5; r++) s ^= __builtin_rotateleft8(inverse, r);
        aes_sbox[number] = s;
        aes_inverse_sbox[s] = number;
    }
}

u128 simd_carryless(uint64_t a, uint64_t b) {
    u128 multiple[16] = {0, a}, r = 0;
    for (int i = 2; i < 16; i++) multiple[i] = multiple[i / 2] << 1 ^ multiple[i & 1];
    for (int shift = 60; shift >= 0; shift -= 4) r = r << 4 ^ multiple[b >> shift & 15];
    return r;
}

// Mixes each column with the matrix of rows 2 3 1 1. The inverse is the same after a step with 5 0 4 0.
static vu8 aes_mixed(vu8 a, int inverse) {
#define COLUMNS_UP(v, k)                                                                                        \
    SHUF(v, v, k, (1 + k) % 4, (2 + k) % 4, (3 + k) % 4, 4 + k, 4 + (1 + k) % 4, 4 + (2 + k) % 4, 4 + (3 + k) % 4, 8 + k,  \
         8 + (1 + k) % 4, 8 + (2 + k) % 4, 8 + (3 + k) % 4, 12 + k, 12 + (1 + k) % 4, 12 + (2 + k) % 4, 12 + (3 + k) % 4)
    if (inverse) a ^= aes_doubled(aes_doubled(a ^ COLUMNS_UP(a, 2)));
    vu8 next = COLUMNS_UP(a, 1), pair = a ^ next;
    return aes_doubled(pair) ^ next ^ COLUMNS_UP(pair, 2);
}

u128 simd_aes(int op, u128 d, u128 n) {
    if (op >= 2) return (u128)aes_mixed((vu8)n, op == 3);
    vu8 state = (vu8)(d ^ n), r;
    // Row i of the state, the bytes i, i + 4, ..., moves by i columns
    for (int i = 0; i < 16; i++)
        r[i] = op == 0 ? aes_sbox[state[(i + 4 * (i & 3)) & 15]] : aes_inverse_sbox[state[(i - 4 * (i & 3)) & 15]];
    return (u128)r;
}

static uint32_t rotr(uint32_t x, int by) { return __builtin_rotateright32(x, by); }
static uint32_t majority(uint32_t a, uint32_t b, uint32_t c) { return (a & b) ^ (a & c) ^ (b & c); }
static uint32_t choice(uint32_t which, uint32_t ones, uint32_t zeros) { return (which & ones) | (~which & zeros); }

// Four rounds of SHA-1. w has the round constant added.
u128 simd_sha1_rounds(int op, u128 abcd, uint32_t e, u128 w) {
    vu32 s = (vu32)abcd, words = (vu32)w;
    for (int i = 0; i < 4; i++) {
        uint32_t mixed = op == 0 ? choice(s[1], s[2], s[3]) : op == 1 ? s[1] ^ s[2] ^ s[3] : majority(s[1], s[2], s[3]);
        uint32_t a = rotr(s[0], 27) + mixed + e + words[i];
        e = s[3];
        s = (vu32){a, s[0], rotr(s[1], 2), s[2]};
    }
    return (u128)s;
}

// Four rounds of SHA-256. The state a to h is in two registers. SHA256H has a to d in d, and gives their new values;
// SHA256H2 has e to h there.
u128 simd_sha256_rounds(int second, u128 d, u128 n, u128 w) {
    vu32 abcd = (vu32)(second ? n : d), efgh = (vu32)(second ? d : n), words = (vu32)w;
    for (int i = 0; i < 4; i++) {
        uint32_t a = abcd[0], e = efgh[0];
        uint32_t t = efgh[3] + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + choice(e, efgh[1], efgh[2]) + words[i];
        uint32_t new_a = t + (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + majority(a, abcd[1], abcd[2]);
        efgh = (vu32){abcd[3] + t, e, efgh[1], efgh[2]};
        abcd = (vu32){new_a, a, abcd[1], abcd[2]};
    }
    return (u128)(second ? efgh : abcd);
}

static vu32 rotated(vu32 v, int by) { return v >> by | v << (32 - by); }

u128 simd_sha_schedule(int op, u128 vd, u128 vn, u128 vm) {
    vu32 d = (vu32)vd, n = (vu32)vn, m = (vu32)vm;
    if (op == 0) return (u128)(d ^ SHUF(d, n, 2, 3, 4, 5) ^ m);
    if (op == 1) {
        vu32 r = rotated(d ^ SHUF(n, (vu32){}, 1, 2, 3, 4), 31);
        r[3] ^= __builtin_rotateleft32(r[0], 1);   // the last word needs the first new one
        return (u128)r;
    }
    if (op == 2) {
        vu32 next = SHUF(d, n, 1, 2, 3, 4);
        return (u128)(d + (rotated(next, 7) ^ rotated(next, 18) ^ next >> 3));
    }
    vu32 r = d + SHUF(n, m, 1, 2, 3, 4), before = SHUF(m, m, 2, 3, 2, 3);
#define SIGMA(v) (rotated(v, 17) ^ rotated(v, 19) ^ (v) >> 10)
    vu32 low = r + SIGMA(before);                                          // words 0 and 1 are right
    before = SHUF(low, low, 0, 1, 0, 1);
    return (u128)SHUF(low, r + SIGMA(before), 0, 1, 6, 7);
}
