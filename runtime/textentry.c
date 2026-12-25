// A text that a player types, and the rules the game has for it; see textentry.h.
#include "textentry.h"

#include <string.h>

// ---- characters
static int is_high(uint32_t u) { return u >> 10 == 0xd800 >> 10; }
static int is_low(uint32_t u) { return u >> 10 == 0xdc00 >> 10; }
enum { UNKNOWN = 0xfffd };

static uint32_t next_of_units(const uint16_t *units, int n, int *at) {
    const uint32_t u = units[(*at)++];
    if (is_high(u) && *at < n && is_low(units[*at])) return 0x10000 + ((u & 0x3ff) << 10) + (units[(*at)++] & 0x3ff);
    return is_high(u) || is_low(u) ? UNKNOWN : u;
}

uint32_t text_next(const char **utf8) {
    const uint8_t *p = (const uint8_t *)*utf8;
    const uint32_t first = *p;
    if (!first) return 0;
    const int more = first < 0xc0 ? 0 : first < 0xe0 ? 1 : first < 0xf0 ? 2 : first < 0xf8 ? 3 : 0;   // bytes that follow
    uint32_t c = more ? first & (0x3fu >> more) : first < 0x80 ? first : UNKNOWN;
    p++;
    for (int i = 0; i < more; i++, p++) {
        if (*p >> 6 != 2) {                      // cut short: go on with this byte
            c = UNKNOWN;
            break;
        }
        c = c << 6 | (*p & 0x3f);
    }
    *utf8 = (const char *)p;
    return !c || c > 0x10ffff || is_high(c) || is_low(c) ? UNKNOWN : c;
}

size_t text_utf8(const uint16_t *units, int n, char *out, size_t size) {
    size_t used = 0;
    if (!size) return 0;
    for (int i = 0; i < n;) {
        const uint32_t c = next_of_units(units, n, &i);
        const size_t bytes = 1 + (c >= 0x80) + (c >= 0x800) + (c >= 0x10000);
        if (used + bytes >= size) break;
        static const uint8_t mark[] = {0, 0, 0xc0, 0xe0, 0xf0};
        for (size_t k = 0; k < bytes; k++) {
            const uint32_t six = c >> 6 * (bytes - 1 - k);
            out[used + k] = (char)(k ? 0x80 | (six & 0x3f) : mark[bytes] | six);
        }
        used += bytes;
    }
    out[used] = 0;
    return used;
}

// ---- the text and its rules
int text_takes(const TextEntry *e, uint32_t c) {
    static const char keys[] = " @%/\\";         // the bits from 1 on
    const int digit = c >= '0' && c <= '9';
    const char *key = c < 0x80 ? strchr(keys, (int)c) : NULL;
    if (c < ' ' || c == 0x7f || (e->digits && !digit)) return 0;
    if (digit) return !(e->closed >> 6 & 1);
    return !key || !(e->closed >> (key - keys + 1) & 1);
}

// 0 when there is no room for it. A character the rules do not let through is passed over.
static int type_one(TextEntry *e, uint32_t c) {
    if (!text_takes(e, c)) return 1;
    const int from = e->fresh ? 0 : e->n, units = c < 0x10000 ? 1 : 2;
    if (from + units > e->most) return 0;
    if (units == 2) e->text[from] = (uint16_t)(0xd800 + ((c - 0x10000) >> 10));
    e->text[from + units - 1] = (uint16_t)(units == 2 ? 0xdc00 + (c & 0x3ff) : c);
    e->n = from + units;
    e->text[e->n] = 0;
    e->fresh = 0;
    return 1;
}
void text_type(TextEntry *e, const char *utf8) {
    for (uint32_t c; (c = text_next(&utf8)) && type_one(e, c);) {}
}
static void clear(TextEntry *e) { e->n = e->fresh = e->text[0] = 0; }
void text_put(TextEntry *e, const uint16_t *units, int n) {
    clear(e);
    for (int i = 0; i < n;) {
        const int lone = is_high(units[i]) ? i + 1 == n || !is_low(units[i + 1]) : is_low(units[i]);
        const uint32_t c = next_of_units(units, n, &i);
        if (!lone && !type_one(e, c)) break;
    }
}
void text_rub_out(TextEntry *e) {
    if (e->fresh || !e->n) {
        clear(e);
        return;
    }
    e->n -= is_low(e->text[e->n - 1]) ? 2 : 1;   // there are only whole pairs
    e->text[e->n] = 0;
}
