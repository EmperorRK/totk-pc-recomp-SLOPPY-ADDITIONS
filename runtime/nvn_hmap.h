// A hash map from keys of one fixed length to pointers, for the lookups the front end and the replay make thousands of
// times a frame: one hash, one or two key compares, no allocation outside growth.
//
// Keys and values lie in two arrays; a free slot has a NULL value. A key sits at its home slot or in the unbroken run of
// taken slots after it, so a search ends at the first free one, and taking an entry out closes the gap it leaves. There
// is no lock: callers bring their own. Values belong to the caller; put and del hand back the one they displace.
#pragma once
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "memx.h"

typedef struct { uint8_t *keys; void **vals; uint32_t klen, cap, n; } nvn_hmap;   // cap: 0 or a power of two

static inline void nvn_hm_init(nvn_hmap *m, uint32_t klen) { *m = (nvn_hmap){.klen = klen}; }

// Spreads every bit of a word over the whole result (multiply, fold the high half back).
static inline uint64_t nvn_hm_mix(uint64_t h) {
    h *= 0x9fb21c651e98df25ull;
    return h ^ h >> 32;
}
static inline uint64_t nvn_hm_hash(const void *key, uint32_t len) {
    const uint8_t *p = key;
    uint64_t h = len * 0x9e3779b97f4a7c15ull, w;
    uint32_t left = len;
    for (; left > 8; left -= 8, p += 8) {
        memcpy(&w, p, 8);
        h = nvn_hm_mix(h ^ w);
    }
    if (len >= 8) memcpy(&w, p + left - 8, 8);   // the last 8 bytes, over again where the length is no multiple of 8
    else {
        w = 0;
        memcpy(&w, p, left);
    }
    return nvn_hm_mix(nvn_hm_mix(h ^ w));        // twice: one round takes a word's top bits to a few of the low ones only
}

static inline uint32_t nvn_hm_home(const nvn_hmap *m, const void *key) {
    return (uint32_t)nvn_hm_hash(key, m->klen) & (m->cap - 1);
}
static inline uint8_t *nvn_hm_key(const nvn_hmap *m, uint32_t slot) { return m->keys + (size_t)slot * m->klen; }
// The slot of key, or the free slot where it would go. The map holds a free slot.
static inline uint32_t nvn_hm_slot(const nvn_hmap *m, const void *key) {
    uint32_t s = nvn_hm_home(m, key);
    while (m->vals[s] && !MX_EQ(nvn_hm_key(m, s), key, m->klen)) s = (s + 1) & (m->cap - 1);
    return s;
}

static inline void *nvn_hm_get(const nvn_hmap *m, const void *key) { return m->n ? m->vals[nvn_hm_slot(m, key)] : NULL; }

// Sets key to val, which is not NULL; the value it had, or NULL.
static inline void *nvn_hm_put(nvn_hmap *m, const void *key, void *val) {
    if (m->n >= m->cap - m->cap / 4) {           // three quarters full, or never used
        nvn_hmap big = {.klen = m->klen, .cap = m->cap ? 2 * m->cap : 64, .n = m->n};
        big.keys = malloc((size_t)big.cap * big.klen);
        big.vals = calloc(big.cap, sizeof *big.vals);
        if (!big.keys || !big.vals) abort();
        for (uint32_t i = 0; i < m->cap; i++) {
            if (!m->vals[i]) continue;
            uint32_t s = nvn_hm_home(&big, nvn_hm_key(m, i));
            while (big.vals[s]) s = (s + 1) & (big.cap - 1);
            memcpy(nvn_hm_key(&big, s), nvn_hm_key(m, i), m->klen);
            big.vals[s] = m->vals[i];
        }
        free(m->keys);
        free(m->vals);
        *m = big;
    }
    uint32_t s = nvn_hm_slot(m, key);
    void *old = m->vals[s];
    if (!old) {
        memcpy(nvn_hm_key(m, s), key, m->klen);
        m->n++;
    }
    m->vals[s] = val;
    return old;
}

// Takes key out; the value it had, or NULL.
static inline void *nvn_hm_del(nvn_hmap *m, const void *key) {
    if (!m->n) return NULL;
    uint32_t mask = m->cap - 1, gap = nvn_hm_slot(m, key);
    void *old = m->vals[gap];
    if (!old) return NULL;
    m->vals[gap] = NULL;
    m->n--;
    // Every later entry of the run moves into the gap when it probed past it: its distance from home reaches that far.
    for (uint32_t s = (gap + 1) & mask; m->vals[s]; s = (s + 1) & mask) {
        uint32_t probed = (s - nvn_hm_home(m, nvn_hm_key(m, s))) & mask;
        if (probed < ((s - gap) & mask)) continue;
        memcpy(nvn_hm_key(m, gap), nvn_hm_key(m, s), m->klen);
        m->vals[gap] = m->vals[s];
        m->vals[s] = NULL;
        gap = s;
    }
    return old;
}

// Empties the map and keeps its arrays; release, when given, gets every value.
static inline void nvn_hm_clear(nvn_hmap *m, void (*release)(void *)) {
    for (uint32_t i = 0; i < m->cap && m->n; i++) {
        if (!m->vals[i]) continue;
        void *v = m->vals[i];
        m->vals[i] = NULL;
        m->n--;
        if (release) release(v);
    }
}
