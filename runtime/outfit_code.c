// Outfit codes and the strip that carries one in a picture (outfit_code.h has the format).
#include "outfit_code.h"

#include <stdlib.h>
#include <string.h>

static uint32_t crc32_of(const uint8_t *p, size_t n) {
    uint32_t c = ~0u;
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) c = c >> 1 ^ (c & 1 ? 0xedb88320u : 0);
    }
    return ~c;
}

// ---- the bytes

typedef struct { uint8_t *p; size_t n, cap; int bad; } Out;
static void put(Out *w, uint32_t v) {
    if (w->n < w->cap) w->p[w->n++] = (uint8_t)v;
    else w->bad = 1;
}
static void put_text(Out *w, const char *s) {
    size_t n = strlen(s);
    put(w, (uint32_t)n);
    for (size_t i = 0; i < n; i++) put(w, (uint8_t)s[i]);
}

static size_t pack(const Outfit *o, uint8_t out[OUTFIT_BYTES_MAX]) {
    Out w = {out, 0, OUTFIT_BYTES_MAX, 0};
    int day = o->day > 0 && o->day < 65536 ? o->day : 0;
    put(&w, (o->dyes ? 1u : 0) | (o->looks ? 2u : 0) | (o->zgw ? 4u : 0));
    put(&w, o->game == 121 ? 1 : o->game == 143 ? 2 : 0);
    put(&w, (uint32_t)day), put(&w, (uint32_t)day >> 8);
    for (int p = 0; p < ARMOR_PARTS; p++) put_text(&w, o->actor[p]);
    if (o->dyes) put(&w, (uint32_t)(o->dye[0] & 15) | (uint32_t)(o->dye[1] & 15) << 4), put(&w, (uint32_t)(o->dye[2] & 15));
    for (int k = 0; o->looks && k < ARMOR_LOOKS; k++) put(&w, o->look[k] >= 0 && o->look[k] < 255 ? (uint32_t)o->look[k] : 255);
    put_text(&w, o->name), put_text(&w, o->by), put_text(&w, o->note);
    uint32_t crc = crc32_of(out, w.n);
    for (int i = 0; i < 4; i++) put(&w, crc >> 8 * i);
    return w.bad ? 0 : w.n;
}

typedef struct { const uint8_t *p; size_t n, at; int bad; } In;
static uint8_t get(In *r) {
    if (r->at < r->n) return r->p[r->at++];
    r->bad = 1;
    return 0;
}
// Control characters become spaces: a name goes into armor-sets.txt, one line a set.
static void get_text(In *r, char *out, size_t cap, int actor) {
    size_t n = get(r);
    memset(out, 0, cap);
    if (n >= cap) r->bad = 1;
    for (size_t i = 0; i < n && !r->bad; i++) {
        uint8_t c = get(r);
        int word = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
        if (actor && !word) r->bad = 1;   // an actor name becomes a file's name
        out[i] = (char)(c < 0x20 || c == 0x7f ? ' ' : c);
    }
}

// Bytes after the checksum are left alone: text that follows a code in a message can look like more of it.
static int unpack(const uint8_t *p, size_t n, Outfit *o) {
    In r = {p, n, 0, 0};
    memset(o, 0, sizeof *o);
    int flags = get(&r), game = get(&r);
    o->day = get(&r);
    o->day |= get(&r) << 8;
    o->game = game == 1 ? 121 : game == 2 ? 143 : 0;
    o->dyes = flags & 1, o->looks = flags >> 1 & 1, o->zgw = flags >> 2 & 1;
    for (int a = 0; a < ARMOR_PARTS; a++) get_text(&r, o->actor[a], ARMOR_ACTOR, 1);
    if (o->dyes) {
        int v = get(&r);
        o->dye[0] = v & 15, o->dye[1] = v >> 4, o->dye[2] = get(&r) & 15;
    }
    for (int k = 0; k < ARMOR_LOOKS; k++) {
        int v = o->looks ? get(&r) : 255;
        o->look[k] = v == 255 ? -1 : v;
    }
    get_text(&r, o->name, sizeof o->name, 0), get_text(&r, o->by, sizeof o->by, 0), get_text(&r, o->note, sizeof o->note, 0);
    size_t body = r.at;
    uint32_t crc = 0;
    for (int i = 0; i < 4; i++) crc |= (uint32_t)get(&r) << 8 * i;
    return !r.bad && crc == crc32_of(p, body) && (o->actor[0][0] || o->actor[1][0] || o->actor[2][0]);
}

// ---- the text: the prefix and Base64 without padding

static const char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

size_t outfit_text(const Outfit *o, char *out, size_t cap) {
    uint8_t b[OUTFIT_BYTES_MAX + 2] = {0};
    size_t n = pack(o, b), at = sizeof OUTFIT_PREFIX - 1, chars = (n * 4 + 2) / 3;
    if (!n || at + chars + 1 > cap) return 0;
    memcpy(out, OUTFIT_PREFIX, at);
    for (size_t i = 0; i < chars; i++) {
        size_t bit = i * 6;
        uint32_t v = (uint32_t)b[bit / 8] << 8 | b[bit / 8 + 1];
        out[at++] = kB64[v >> (10 - bit % 8) & 63];
    }
    out[at] = 0;
    return at;
}

static int same_prefix(const char *s) {   // a phone's keyboard may change the case
    for (size_t i = 0; i < sizeof OUTFIT_PREFIX - 1; i++) {
        char c = s[i] >= 'a' && s[i] <= 'z' ? (char)(s[i] - 32) : s[i];
        if (c != OUTFIT_PREFIX[i]) return 0;
    }
    return 1;
}

int outfit_from_text(const char *text, size_t n, Outfit *o) {
    const size_t pre = sizeof OUTFIT_PREFIX - 1;
    for (size_t s = 0; s + pre < n; s++) {
        if (!same_prefix(text + s)) continue;
        uint8_t b[OUTFIT_BYTES_MAX];
        size_t bn = 0;
        uint32_t acc = 0;
        int have = 0;
        for (size_t i = s + pre; i < n && bn < sizeof b; i++) {
            char c = text[i];
            if (c == ' ' || c == '\r' || c == '\n' || c == '\t' || c == '`') continue;
            const char *at = c ? strchr(kB64, c) : NULL;
            if (!at) break;
            acc = acc << 6 | (uint32_t)(at - kB64), have += 6;
            if (have >= 8) have -= 8, b[bn++] = (uint8_t)(acc >> have);
        }
        if (unpack(b, bn, o)) return 1;
    }
    return 0;
}

// ---- the strip

enum { ROW_BYTES = OUTFIT_COLS / 8, HEAD = 4, CELL_MIN = 2 };   // HEAD: "OC" and the length, before the bytes
static const uint8_t dark[3] = {16, 29, 34}, light[3] = {253, 218, 136};

static int strip_rows(size_t bytes) { return (int)((HEAD + bytes + ROW_BYTES - 1) / ROW_BYTES); }

int outfit_strip_height(const Outfit *o, int width) {
    uint8_t b[OUTFIT_BYTES_MAX];
    size_t n = pack(o, b);
    if (!n || width < OUTFIT_COLS * CELL_MIN) return 0;
    return (strip_rows(n) * width + OUTFIT_COLS - 1) / OUTFIT_COLS;
}

int outfit_strip_draw(const Outfit *o, uint8_t *rgba, int width, int height) {
    uint8_t b[HEAD + OUTFIT_BYTES_MAX + ROW_BYTES] = {'O', 'C'};
    size_t n = pack(o, b + HEAD);
    int h = outfit_strip_height(o, width);
    if (!n || !h || h > height) return 0;
    b[2] = (uint8_t)n, b[3] = (uint8_t)(n >> 8);
    for (int up = 0; up < h; up++)
        for (int x = 0; x < width; x++) {
            size_t row = (size_t)((2 * up + 1) * OUTFIT_COLS / (2 * width)), col = (size_t)((2 * x + 1) * OUTFIT_COLS / (2 * width));
            size_t at = row * ROW_BYTES + col / 8;
            int on = at < sizeof b && (b[at] >> (7 - col % 8) & 1);
            uint8_t *px = rgba + ((size_t)(height - 1 - up) * (size_t)width + (size_t)x) * 4;
            memcpy(px, on ? light : dark, 3), px[3] = 255;
        }
    return 1;
}

// How bright the middle of a cell is, 0..765
static int cell(const uint8_t *rgba, int width, int height, int row, int col) {
    float c = (float)width / OUTFIT_COLS;
    int x0 = (int)(((float)col + .3f) * c), x1 = (int)(((float)col + .7f) * c);
    int y1 = height - 1 - (int)(((float)row + .3f) * c), y0 = height - 1 - (int)(((float)row + .7f) * c);
    int sum = 0, n = 0;
    for (int y = y0 < 0 ? 0 : y0; y <= y1; y++)
        for (int x = x0; x <= x1 && x < width; x++, n++) {
            const uint8_t *px = rgba + ((size_t)y * (size_t)width + (size_t)x) * 4;
            sum += px[0] + px[1] + px[2];
        }
    return n ? sum / n : 0;
}

static void strip_row(const uint8_t *rgba, int width, int height, int row, int middle, uint8_t out[ROW_BYTES]) {
    memset(out, 0, ROW_BYTES);
    for (int k = 0; k < OUTFIT_COLS; k++)
        if (cell(rgba, width, height, row, k) > middle) out[k / 8] |= (uint8_t)(0x80 >> k % 8);
}

int outfit_from_picture(const uint8_t *rgba, int width, int height, Outfit *o) {
    if (width < OUTFIT_COLS * CELL_MIN || width > 16384 || height <= width / OUTFIT_COLS) return 0;
    int lo = 765, hi = 0;
    for (int k = 0; k < 16; k++) {   // "OC" holds both kinds of cell
        int v = cell(rgba, width, height, 0, k);
        if (v < lo) lo = v;
        if (v > hi) hi = v;
    }
    if (hi - lo < 120) return 0;
    uint8_t b[HEAD + OUTFIT_BYTES_MAX + ROW_BYTES];
    strip_row(rgba, width, height, 0, (lo + hi) / 2, b);
    size_t n = b[2] | (size_t)b[3] << 8;
    if (b[0] != 'O' || b[1] != 'C' || !n || n > OUTFIT_BYTES_MAX) return 0;
    int rows = strip_rows(n);
    if (rows * width / OUTFIT_COLS > height) return 0;
    for (int r = 1; r < rows; r++) strip_row(rgba, width, height, r, (lo + hi) / 2, b + (size_t)r * ROW_BYTES);
    return unpack(b + HEAD, n, o);
}
