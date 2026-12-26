// CRC32, and the AES, SHA-1, SHA-256 and long PMULL instructions (part of simd.h). simd_lib.c has what is out of line. The
// host's AES and carry-less instructions are not used: a CPU of the v2 build may lack them (tools/check_isa.py).
#pragma once

// crc32_after[k][b]: what a byte b adds to the CRC when k more bytes follow it in the same step
extern uint32_t crc32_after[8][256];

// CRC32B to CRC32X: the lowest `bytes` bytes of v, all at once
CPU_INLINE uint32_t crc32_step(uint32_t crc, uint64_t v, int bytes) {
    uint32_t r = bytes < 4 ? crc >> 8 * bytes : 0;
    v ^= crc;
    UNROLLED for (int i = 0; i < bytes; i++) r ^= crc32_after[bytes - 1 - i][(uint8_t)(v >> (8 * i))];
    return r;
}
#define CRC32(crc, v, bytes) crc32_step((uint32_t)(crc), v, bytes)
#define CRC32C(crc, v, bytes)                                                                                   \
    ((bytes) == 1 ? _mm_crc32_u8((uint32_t)(crc), (uint8_t)(v)) : (bytes) == 2 ? _mm_crc32_u16((uint32_t)(crc), (uint16_t)(v)) \
     : (bytes) == 4 ? _mm_crc32_u32((uint32_t)(crc), (uint32_t)(v)) : (uint32_t)_mm_crc32_u64((uint32_t)(crc), v))

u128 simd_carryless(uint64_t a, uint64_t b);
u128 simd_aes(int op, u128 d, u128 n);                          // AESE, AESD, AESMC, AESIMC
u128 simd_sha1_rounds(int op, u128 abcd, uint32_t e, u128 w);   // SHA1C, SHA1P, SHA1M
u128 simd_sha256_rounds(int second, u128 d, u128 n, u128 w);    // SHA256H, SHA256H2
u128 simd_sha_schedule(int op, u128 d, u128 n, u128 m);         // SHA1SU0, SHA1SU1, SHA256SU0, SHA256SU1

#define sl_pmull64(c, part, d, n, m) VSET(d, simd_carryless(VLANE(n, vu64, part), VLANE(m, vu64, part)))
#define sv_aes(c, op, d, n) VSET(d, simd_aes(op, VGET(d), VGET(n)))
#define sv_sha1hash(c, op, d, n, m) VSET(d, simd_sha1_rounds(op, VGET(d), VS32(n), VGET(m)))
#define sv_sha256hash(c, first, d, n, m) VSET(d, simd_sha256_rounds(!(first), VGET(d), VGET(n), VGET(m)))
#define sv_sha_misc(c, op, d, n, m)                                                                             \
    VSET(d, (op) == 4 ? (u128)__builtin_rotateleft32(VS32(n), 30) /* SHA1H */ : simd_sha_schedule(op, VGET(d), VGET(n), VGET(m)))
