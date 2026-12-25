// UTF-8 and UTF-16, for the strings the game keeps in UTF-16. What is no character (a broken UTF-8 sequence, one that
// is longer than it need be, a surrogate without its partner) becomes U+FFFD. Text is cut only between characters.
#pragma once
#include <stddef.h>
#include <stdint.h>

enum { UTF_BAD = 0xfffd };

// The character at *s, which moves past it: past the lead byte and those that continue it. 0 at the end.
static inline uint32_t utf8_next(const char **s) {
    static const uint32_t least[] = {0, 0x80, 0x800, 0x10000};   // by continuation bytes
    uint8_t lead = (uint8_t)**s;
    if (!lead) return 0;
    ++*s;
    if (lead < 0x80) return lead;
    int more = lead >= 0xf8 ? 0 : lead >= 0xf0 ? 3 : lead >= 0xe0 ? 2 : lead >= 0xc0 ? 1 : 0;
    if (!more) return UTF_BAD;
    uint32_t c = lead & (0x3fu >> more);
    for (int i = 0; i < more; i++, ++*s) {
        if ((**s & 0xc0) != 0x80) return UTF_BAD;
        c = c << 6 | (**s & 0x3f);
    }
    return c < least[more] || c > 0x10ffff || c >> 11 == 0x1b ? UTF_BAD : c;
}

// utf8 as UTF-16 with a 0 at the end, in at most cap units; the units before the 0.
static inline size_t utf8_to_utf16(const char *utf8, uint16_t *out, size_t cap) {
    size_t n = 0;
    if (!cap) return 0;
    for (uint32_t c; (c = utf8_next(&utf8));) {
        if (n + 1 + (c > 0xffff) >= cap) break;
        if (c > 0xffff) out[n++] = (uint16_t)(0xd7c0 + (c >> 10)), c = 0xdc00 | (c & 0x3ff);
        out[n++] = (uint16_t)c;
    }
    out[n] = 0;
    return n;
}

// UTF-16, up to a 0 or n units, as UTF-8 with a 0 at the end, in at most cap bytes; the bytes before the 0.
static inline size_t utf16_to_utf8(const uint16_t *in, size_t n, char *out, size_t cap) {
    size_t len = 0;
    if (!cap) return 0;
    for (const uint16_t *end = in + n; in < end && *in;) {
        uint32_t c = *in++;
        if (c >> 11 == 0x1b)
            c = c < 0xdc00 && in < end && *in >> 10 == 0x37 ? 0x10000 + ((c & 0x3ff) << 10 | (*in++ & 0x3ff)) : UTF_BAD;
        int more = (c > 0x7f) + (c > 0x7ff) + (c > 0xffff);
        if (len + 1 + (size_t)more >= cap) break;
        out[len++] = (char)(more ? (0xff00u >> (more + 1) & 0xff) | c >> 6 * more : c);
        while (more--) out[len++] = (char)(0x80 | (c >> 6 * more & 0x3f));
    }
    out[len] = 0;
    return len;
}
