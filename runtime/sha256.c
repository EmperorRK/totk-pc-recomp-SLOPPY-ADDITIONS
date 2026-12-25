// SHA-256 (sha256.h). A RomFS image of 16 GB is hashed with it, so a CPU with the SHA instructions (Intel from Ice Lake
// and Goldmont, AMD from Zen) uses them; the rest runs plain C. tests/sha256_check.py compares both with Python's.
#include "sha256.h"

#include <string.h>

#ifdef __x86_64__
#include <immintrin.h>
#endif

// The first 32 bits of the fractions of the cube roots of the first 64 primes
static const uint32_t round_key[64] = {
#define K8(a, b, c, d, e, f, g, h) 0x##a, 0x##b, 0x##c, 0x##d, 0x##e, 0x##f, 0x##g, 0x##h
    K8(428a2f98, 71374491, b5c0fbcf, e9b5dba5, 3956c25b, 59f111f1, 923f82a4, ab1c5ed5),
    K8(d807aa98, 12835b01, 243185be, 550c7dc3, 72be5d74, 80deb1fe, 9bdc06a7, c19bf174),
    K8(e49b69c1, efbe4786, 0fc19dc6, 240ca1cc, 2de92c6f, 4a7484aa, 5cb0a9dc, 76f988da),
    K8(983e5152, a831c66d, b00327c8, bf597fc7, c6e00bf3, d5a79147, 06ca6351, 14292967),
    K8(27b70a85, 2e1b2138, 4d2c6dfc, 53380d13, 650a7354, 766a0abb, 81c2c92e, 92722c85),
    K8(a2bfe8a1, a81a664b, c24b8b70, c76c51a3, d192e819, d6990624, f40e3585, 106aa070),
    K8(19a4c116, 1e376c08, 2748774c, 34b0bcb5, 391c0cb3, 4ed8aa4a, 5b9cca4f, 682e6ff3),
    K8(748f82ee, 78a5636f, 84c87814, 8cc70208, 90befffa, a4506ceb, bef9a3f7, c67178f2),
#undef K8
};

static uint32_t load_be(const uint8_t *p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return __builtin_bswap32(v);
}

static void store_be(uint8_t *p, uint32_t v) {
    v = __builtin_bswap32(v);
    memcpy(p, &v, 4);
}

// The xor of x rotated right by i, j and k
#define ROT(x, n) __builtin_rotateright32(x, n)
#define ROT3(x, i, j, k) (ROT(x, i) ^ ROT(x, j) ^ ROT(x, k))

// The eight working words stay in place and their names move round instead: at round t, letter i (a = 0 .. h = 7) is
// v[(i - t) & 7]. The message schedule keeps its last 16 words the same way.
static void take_plain(uint32_t state[8], const uint8_t *p, size_t blocks) {
    for (; blocks; blocks--, p += 64) {
        uint32_t v[8], w[16];
        memcpy(v, state, sizeof v);
        for (unsigned t = 0; t < 64; t++) {
            uint32_t *m = &w[t & 15];
            if (t < 16) {
                *m = load_be(p + 4 * t);
            } else {
                uint32_t recent = w[(t - 2) & 15], early = w[(t - 15) & 15];
                *m += (ROT(recent, 17) ^ ROT(recent, 19) ^ recent >> 10) + w[(t - 7) & 15] +
                      (ROT(early, 7) ^ ROT(early, 18) ^ early >> 3);
            }
#define V(i) v[((i) - t) & 7]
            uint32_t e = V(4), a = V(0);
            uint32_t add = V(7) + ROT3(e, 6, 11, 25) + (V(6) ^ (e & (V(5) ^ V(6)))) + round_key[t] + *m;
            V(3) += add;
            V(7) = add + ROT3(a, 2, 13, 22) + ((a & V(1)) | (V(2) & (a | V(1))));
#undef V
        }
        for (int i = 0; i < 8; i++) state[i] += v[i];
    }
}

#ifdef __x86_64__
#define SHA_CPU __attribute__((target("sha,sse4.1")))

// The instructions hold the state as (a, b, e, f) and (c, d, g, h), first letter in the top lane. Two rounds make a new
// abef out of both, and the old abef is the new cdgh.
SHA_CPU static void take_sha(uint32_t state[8], const uint8_t *p, size_t blocks) {
    const uint32_t *s = state;
    const __m128i big_endian = _mm_set_epi8(12, 13, 14, 15, 8, 9, 10, 11, 4, 5, 6, 7, 0, 1, 2, 3);
    __m128i abef = _mm_set_epi32((int)s[0], (int)s[1], (int)s[4], (int)s[5]);
    __m128i cdgh = _mm_set_epi32((int)s[2], (int)s[3], (int)s[6], (int)s[7]);
    for (; blocks; blocks--, p += 64) {
        __m128i abef_in = abef, cdgh_in = cdgh, w0, w1, w2, w3;   // the last 16 schedule words, oldest first
#define LOAD(i) _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)p + (i)), big_endian)
        w0 = LOAD(0), w1 = LOAD(1), w2 = LOAD(2), w3 = LOAD(3);
#undef LOAD
        for (int t = 0;; t += 4) {
            __m128i sum = _mm_add_epi32(w0, _mm_loadu_si128((const __m128i *)(round_key + t)));
            cdgh = _mm_sha256rnds2_epu32(cdgh, abef, sum);
            abef = _mm_sha256rnds2_epu32(abef, cdgh, _mm_unpackhi_epi64(sum, sum));
            if (t == 60) break;
            __m128i next = _mm_add_epi32(_mm_sha256msg1_epu32(w0, w1), _mm_alignr_epi8(w3, w2, 4));
            w0 = w1, w1 = w2, w2 = w3, w3 = _mm_sha256msg2_epu32(next, w3);
        }
        abef = _mm_add_epi32(abef, abef_in);
        cdgh = _mm_add_epi32(cdgh, cdgh_in);
    }
    uint32_t x[4], y[4];   // f e b a, h g d c
    _mm_storeu_si128((__m128i *)x, abef);
    _mm_storeu_si128((__m128i *)y, cdgh);
    state[0] = x[3], state[1] = x[2], state[2] = y[3], state[3] = y[2];
    state[4] = x[1], state[5] = x[0], state[6] = y[1], state[7] = y[0];
}
#endif

static void take(uint32_t state[8], const uint8_t *p, size_t blocks) {
#ifdef __x86_64__
    if (__builtin_cpu_supports("sha") && __builtin_cpu_supports("sse4.1")) {
        take_sha(state, p, blocks);
        return;
    }
#endif
    take_plain(state, p, blocks);
}

void sha256_init(Sha256 *s) {
    // The first 32 bits of the fractions of the square roots of the first eight primes
    *s = (Sha256){.state = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19}};
}

void sha256_update(Sha256 *s, const void *data, size_t n) {
    const uint8_t *p = data;
    size_t waiting = s->total % 64;
    if (!n) return;
    s->total += n;
    if (waiting + n < 64) {
        memcpy(s->tail + waiting, p, n);
        return;
    }
    if (waiting) {
        size_t fill = 64 - waiting;
        memcpy(s->tail + waiting, p, fill);
        take(s->state, s->tail, 1);
        p += fill, n -= fill;
    }
    take(s->state, p, n / 64);
    memcpy(s->tail, p + n / 64 * 64, n % 64);
}

// The message ends with a one bit, zeros up to 8 bytes before the end of a block, and its length in bits.
void sha256_final(Sha256 *s, uint8_t out[32]) {
    uint64_t bits = s->total * 8;
    size_t at = s->total % 64;
    s->tail[at++] = 0x80;
    if (at > 56) {
        memset(s->tail + at, 0, 64 - at);
        take(s->state, s->tail, 1);
        at = 0;
    }
    memset(s->tail + at, 0, 56 - at);
    store_be(s->tail + 56, (uint32_t)(bits >> 32));
    store_be(s->tail + 60, (uint32_t)bits);
    take(s->state, s->tail, 1);
    for (int i = 0; i < 8; i++) store_be(out + 4 * i, s->state[i]);
}

void sha256(const void *data, size_t n, uint8_t out[32]) {
    Sha256 s;
    sha256_init(&s);
    sha256_update(&s, data, n);
    sha256_final(&s, out);
}
