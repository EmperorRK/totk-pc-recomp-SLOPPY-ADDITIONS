// SHA-256 as FIPS 180-4 defines it, for data that comes in pieces (sha256_init, _update, _final) or in one (sha256).
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint64_t total;       // bytes taken so far; the last total % 64 of them wait in tail
    uint32_t state[8];
    uint8_t tail[64];
} Sha256;

void sha256_init(Sha256 *s);
void sha256_update(Sha256 *s, const void *data, size_t n);
void sha256_final(Sha256 *s, uint8_t out[32]);
void sha256(const void *data, size_t n, uint8_t out[32]);
