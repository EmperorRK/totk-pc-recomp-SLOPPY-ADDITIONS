// Readers for the game's own file formats, shared by what shows game data in the menu (armor_data.c, spawn_list.c): BYML
// tables and MSBT message files, as romfs_read_plain gives them.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "utf16.h"

// ---- BYML v7 (both byte orders, since a mod can repack GameData in big endian),
// only what the readers use: dictionaries, arrays, strings and integers
enum { BY_STR = 0xa0, BY_ARRAY = 0xc0, BY_DICT = 0xc1, BY_TABLE = 0xc2, BY_BOOL = 0xd0, BY_INT = 0xd1, BY_UINT = 0xd3 };

typedef struct {
    const uint8_t *p;
    size_t n;
    uint32_t keys, strings, root;
    int big;
} Byml;

static inline uint32_t u32le(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static inline uint32_t u24le(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16; }

static inline uint32_t byml_u32(const Byml *b, const uint8_t *p) {
    uint32_t v = u32le(p);
    return b->big ? __builtin_bswap32(v) : v;
}

static inline uint32_t byml_u24(const Byml *b, const uint8_t *p) {
    return b->big ? (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2] : u24le(p);
}

static inline int byml_open(Byml *b, const uint8_t *p, size_t n) {
    if (n < 16) return 0;
    b->big = p[0] == 'B' && p[1] == 'Y';
    if (!b->big && (p[0] != 'Y' || p[1] != 'B')) return 0;
    b->p = p, b->n = n, b->keys = byml_u32(b, p + 4), b->strings = byml_u32(b, p + 8), b->root = byml_u32(b, p + 12);
    return b->root >= 16 && b->root < n - 4;
}

// Entry i of a string table (the key table or the string table) at off.
static inline const char *byml_table(const Byml *b, uint32_t off, uint32_t i) {
    if (!off || off > b->n - 4 || b->p[off] != BY_TABLE) return NULL;
    uint32_t count = byml_u24(b, b->p + off + 1);
    if (i >= count || off + 4 + (uint64_t)(i + 1) * 4 > b->n) return NULL;
    uint64_t at = (uint64_t)off + byml_u32(b, b->p + off + 4 + i * 4);
    if (at >= b->n || !memchr(b->p + at, 0, b->n - at)) return NULL;
    return (const char *)b->p + at;
}

// The value of key in the dictionary at off: its type and its 32 bits. 0 when the dictionary lacks it.
static inline int byml_get(const Byml *b, uint32_t off, const char *key, uint8_t *type, uint32_t *v) {
    if (off > b->n - 4 || b->p[off] != BY_DICT) return 0;
    uint32_t count = byml_u24(b, b->p + off + 1);
    if (off + 4 + (uint64_t)count * 8 > b->n) return 0;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *e = b->p + off + 4 + i * 8;
        const char *k = byml_table(b, b->keys, byml_u24(b, e));
        if (k && !strcmp(k, key)) {
            *type = e[3], *v = byml_u32(b, e + 4);
            return 1;
        }
    }
    return 0;
}

// Where the 32 bits of that value stand in the file, to change them in place; 0 when the dictionary lacks key.
static inline size_t byml_place(const Byml *b, uint32_t off, const char *key, uint8_t *type) {
    uint32_t v;
    if (!byml_get(b, off, key, type, &v)) return 0;
    for (size_t e = off + 4;; e += 8) {
        const char *k = byml_table(b, b->keys, byml_u24(b, b->p + e));
        if (k && !strcmp(k, key)) return e + 4;
    }
}

static inline const char *byml_str(const Byml *b, uint32_t off, const char *key) {
    uint8_t t;
    uint32_t v;
    return byml_get(b, off, key, &t, &v) && t == BY_STR ? byml_table(b, b->strings, v) : NULL;
}

// Element i of the array at off: its type and 32 bits; 0 past the end.
static inline int byml_at(const Byml *b, uint32_t off, uint32_t i, uint8_t *type, uint32_t *v) {
    if (off > b->n - 4 || b->p[off] != BY_ARRAY) return 0;
    uint32_t count = byml_u24(b, b->p + off + 1);
    uint64_t values = ((uint64_t)off + 4 + count + 3) & ~3ull;
    if (i >= count || values + (uint64_t)(i + 1) * 4 > b->n) return 0;
    *type = b->p[off + 4 + i], *v = byml_u32(b, b->p + values + i * 4);
    return 1;
}

// ---- MSBT: the labels and texts of one message file (UTF-16 little endian)

// The text of entry index of TXT2 at txt (its size n), tags dropped, as UTF-8.
static inline void msbt_text(const uint8_t *txt, size_t n, uint32_t index, char *out, size_t cap) {
    out[0] = 0;
    if (n < 4 || index >= u32le(txt) || 4 + (uint64_t)(index + 1) * 4 > n) return;
    size_t at = u32le(txt + 4 + index * 4);
    uint16_t buf[96];
    size_t k = 0;
    while (at + 2 <= n && k + 1 < sizeof buf / sizeof *buf) {
        uint16_t c = (uint16_t)(txt[at] | txt[at + 1] << 8);
        at += 2;
        if (!c) break;
        if (c == 0x0e && at + 6 <= n) {   // a tag: group, type, size, then size bytes
            at += 6 + (size_t)(txt[at + 4] | txt[at + 5] << 8);
            continue;
        }
        if (c == 0x0f) {                  // a tag's end: group, type
            at += 4;
            continue;
        }
        buf[k++] = c;
    }
    utf16_to_utf8(buf, k, out, cap);
}

// Every label of the message file p[0..n), with the TXT2 section and the index msbt_text takes. 0 when p is none.
typedef void MsbtLabel(const char *label, size_t len, const uint8_t *txt, size_t txt_n, uint32_t index, void *ctx);
static inline int msbt_each(const uint8_t *p, size_t n, MsbtLabel *each, void *ctx) {
    if (n < 0x20 || memcmp(p, "MsgStdBn", 8) || p[8] != 0xff || p[9] != 0xfe) return 0;
    const uint8_t *lbl = NULL, *txt = NULL;
    size_t lbl_n = 0, txt_n = 0;
    unsigned sections = (unsigned)(p[0x0e] | p[0x0f] << 8);
    size_t at = 0x20;
    for (unsigned s = 0; s < sections && at + 16 <= n; s++) {
        size_t size = u32le(p + at + 4);
        if (size > n - at - 16) break;
        if (!memcmp(p + at, "LBL1", 4)) lbl = p + at + 16, lbl_n = size;
        if (!memcmp(p + at, "TXT2", 4)) txt = p + at + 16, txt_n = size;
        at = (at + 16 + size + 15) & ~(size_t)15;
    }
    if (!lbl || !txt || lbl_n < 4) return 0;
    uint32_t slots = u32le(lbl);
    for (uint32_t s = 0; s < slots && 4 + (uint64_t)(s + 1) * 8 <= lbl_n; s++) {
        uint32_t labels_in = u32le(lbl + 4 + s * 8);
        size_t q = u32le(lbl + 8 + s * 8);
        for (uint32_t l = 0; l < labels_in && q < lbl_n; l++) {
            size_t len = lbl[q];
            if (q + 1 + len + 4 > lbl_n) break;
            each((const char *)lbl + q + 1, len, txt, txt_n, u32le(lbl + q + 1 + len), ctx);
            q += 1 + len + 4;
        }
    }
    return 1;
}
