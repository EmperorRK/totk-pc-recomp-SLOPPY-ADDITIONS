// SARC archives (sarc.h). Three tables follow each other, little-endian:
//
//   +0          "SARC"  u16 header size, u16 0xfeff, u32 file size, u32 offset of the member data, u32 version
//   +header     "SFAT"  u16 header size, u16 member count, u32 hash multiplier, then 16 bytes per member:
//                       u32 name hash, u32 name (top byte 0: none; low 24 bits: offset in the names / 4),
//                       u32 start, u32 end (both from the member data)
//   +after it   "SFNT"  u16 header size, u16 0, then the names, each ended by a NUL
#include "sarc.h"

#include <string.h>

enum { NODE = 16, NODE_NAME = 4, NODE_START = 8, NODE_END = 12 };

static unsigned le16(const uint8_t *p) { return p[0] | (unsigned)p[1] << 8; }
static uint32_t le32(const uint8_t *p) { return le16(p) | (uint32_t)le16(p + 2) << 16; }

// The table of `size` bytes at offset at starts with tag.
static int table_at(const uint8_t *p, size_t size, size_t at, const char *tag, size_t need) {
    return at <= size && need <= size - at && !memcmp(p + at, tag, 4);
}

int sarc_open(Sarc *a, const uint8_t *p, size_t size) {
    *a = (Sarc){0};
    if (!p || !table_at(p, size, 0, "SARC", 20) || le16(p + 6) != 0xfeff) return 0;
    size_t sfat = le16(p + 4), data = le32(p + 12);
    if (data > size || !table_at(p, size, sfat, "SFAT", 12)) return 0;
    size_t n = le16(p + sfat + 6), nodes = sfat + le16(p + sfat + 4), sfnt = nodes + n * NODE;
    if (!table_at(p, size, sfnt, "SFNT", 8) || le16(p + sfnt + 4) < 8) return 0;
    size_t names = sfnt + le16(p + sfnt + 4);
    for (size_t i = 0; i < n; i++) {
        const uint8_t *node = p + nodes + i * NODE;
        uint32_t name = le32(node + NODE_NAME), start = le32(node + NODE_START), end = le32(node + NODE_END);
        if (!(name >> 24)) continue;
        size_t at = names + (size_t)(name & 0xffffff) * 4;
        if (at >= size || !memchr(p + at, 0, size - at) || start > end || end > size - data) return 0;
    }
    *a = (Sarc){p + nodes, p + names, p + data, n};
    return 1;
}

SarcFile sarc_at(const Sarc *a, size_t i) {
    const uint8_t *node = a->nodes + i * NODE;
    uint32_t name = le32(node + NODE_NAME), start = le32(node + NODE_START);
    if (!(name >> 24)) return (SarcFile){0};
    return (SarcFile){(const char *)a->names + (size_t)(name & 0xffffff) * 4, a->data + start, le32(node + NODE_END) - start};
}

size_t sarc_find(const Sarc *a, const char *name, SarcFile *f) {
    size_t found = 0;
    for (size_t i = 0; i < a->n; i++) {
        SarcFile m = sarc_at(a, i);
        if (m.name && !strcmp(m.name, name) && !found++) *f = m;
    }
    return found;
}

int sarc_member(const uint8_t *p, size_t size, const char *name, size_t *at, size_t *n) {
    Sarc a;
    SarcFile f;
    if (!sarc_open(&a, p, size) || !sarc_find(&a, name, &f)) return 0;
    *at = (size_t)(f.data - p), *n = f.size;
    return 1;
}

int sarc_each(const uint8_t *p, size_t size, void (*each)(const char *name, const uint8_t *data, size_t size, void *ctx),
              void *ctx) {
    Sarc a;
    if (!sarc_open(&a, p, size)) return 0;
    for (size_t i = 0; i < a.n; i++) {
        SarcFile f = sarc_at(&a, i);
        if (f.name) each(f.name, f.data, f.size, ctx);
    }
    return 1;
}
