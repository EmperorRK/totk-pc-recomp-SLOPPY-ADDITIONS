// FNV-1a with 32 bits: the short names of cheats, patch files and their contents, as the Python tools make them too.
#pragma once
#include <stddef.h>
#include <stdint.h>

#define FNV_START 0x811C9DC5u

static inline uint32_t fnv_mix(uint32_t h, uint32_t v) { return (h ^ v) * 0x01000193u; }

static inline uint32_t fnv(const void *data, size_t n) {
    uint32_t h = FNV_START;
    for (const uint8_t *p = data; n; n--) h = fnv_mix(h, *p++);
    return h;
}
