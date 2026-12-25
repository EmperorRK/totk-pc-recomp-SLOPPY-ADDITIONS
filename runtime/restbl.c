// The resource size table (restbl.h). Layout of a decompressed RESTBL, little-endian:
//
//   "RESTBL", u32 version (1), u32 name length (160), u32 hashed count, u32 named count
//   hashed entries {u32 crc32 of the key, u32 size}, sorted by the hash
//   named entries {char key[name length], u32 size}: the keys whose hash collides with another key's
//
// A key is a RomFS path without .zs or .mc. The estimates come from the 1.4.3 table against its own files: most types
// need the decompressed size plus at most 8 KiB (headers, alignment); a few need a multiple of it (bfres 1.5, bkres
// 2.05, bgyml 3.85, asb 1.4, bstar 1.2, bphsc 1.1). A type the table does not list takes 1.5 times its size plus 8 KiB.
#include <stdlib.h>
#include <string.h>

#include "restbl.h"

typedef struct { uint32_t hash, size; } Hashed;

// The hashed entries stay in the order they came (the file's, then each new one at the end) and are found through an
// open-addressing index; restbl_write sorts them by hash. A mod set adds tens of thousands of entries, and keeping the
// array sorted on every insert moved most of it each time (ZGW: about a second of the merge).
struct Restbl {
    uint32_t version, name_len;
    Hashed *hashed;
    size_t nhashed, hashed_cap;
    uint32_t *slot;            // index + 1 of the hashed entry in each slot, 0 for an empty one; slot_cap a power of 2
    size_t slot_cap;
    uint8_t *named;            // named entries as in the file: key (name_len bytes, NUL padded) then u32 size
    size_t nnamed;
};

static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static void wr32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> 8 * i);
}

static uint32_t crc32_of(const char *s) {
    uint32_t c = ~0u;
    for (; *s; s++) {
        c ^= (uint8_t)*s;
        for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1)));
    }
    return ~c;
}

static size_t slot_of(uint32_t hash, size_t cap) { return (size_t)(hash * 0x9E3779B1u) & (cap - 1); }

// Puts entry i in the index; 0 when the index cannot grow. The index stays at most half full.
static int index_add(Restbl *t, size_t i) {
    if ((t->nhashed + 1) * 2 > t->slot_cap) {
        size_t cap = t->slot_cap ? t->slot_cap * 2 : 1024;
        while (cap < (t->nhashed + 1) * 2) cap *= 2;
        uint32_t *grown = calloc(cap, sizeof *grown);
        if (!grown) return 0;
        for (size_t k = 0; k < t->slot_cap; k++) {
            uint32_t v = t->slot[k];
            if (!v) continue;
            size_t at = slot_of(t->hashed[v - 1].hash, cap);
            while (grown[at]) at = (at + 1) & (cap - 1);
            grown[at] = v;
        }
        free(t->slot);
        t->slot = grown, t->slot_cap = cap;
    }
    size_t at = slot_of(t->hashed[i].hash, t->slot_cap);
    while (t->slot[at]) {
        if (t->hashed[t->slot[at] - 1].hash == t->hashed[i].hash) return 1;   // a repeated hash: the first one is found
        at = (at + 1) & (t->slot_cap - 1);
    }
    t->slot[at] = (uint32_t)i + 1;
    return 1;
}

// The hashed entry of hash, or NULL.
static Hashed *hashed_of(const Restbl *t, uint32_t hash) {
    if (!t->slot_cap) return NULL;
    for (size_t at = slot_of(hash, t->slot_cap); t->slot[at]; at = (at + 1) & (t->slot_cap - 1))
        if (t->hashed[t->slot[at] - 1].hash == hash) return &t->hashed[t->slot[at] - 1];
    return NULL;
}

Restbl *restbl_parse(const uint8_t *data, size_t n) {
    if (n < 22 || memcmp(data, "RESTBL", 6)) return NULL;
    uint32_t version = rd32(data + 6), name_len = rd32(data + 10), nh = rd32(data + 14), nn = rd32(data + 18);
    if (!name_len || name_len > 4096 || (uint64_t)nh * 8 + (uint64_t)nn * (name_len + 4) != n - 22) return NULL;
    Restbl *t = calloc(1, sizeof *t);
    if (!t) return NULL;
    t->version = version, t->name_len = name_len;
    t->hashed = malloc(((size_t)nh + 1) * sizeof *t->hashed);
    t->named = malloc((size_t)nn * (name_len + 4) + 1);
    if (!t->hashed || !t->named) {
        restbl_free(t);
        return NULL;
    }
    for (uint32_t i = 0; i < nh; i++) t->hashed[i] = (Hashed){rd32(data + 22 + i * 8), rd32(data + 26 + i * 8)};
    t->hashed_cap = nh ? nh : 1;
    for (uint32_t i = 0; i < nh; i++) {
        t->nhashed = i;
        if (!index_add(t, i)) {
            restbl_free(t);
            return NULL;
        }
    }
    t->nhashed = nh;
    memcpy(t->named, data + 22 + (size_t)nh * 8, (size_t)nn * (name_len + 4));
    t->nnamed = nn;
    return t;
}

void restbl_free(Restbl *t) {
    if (!t) return;
    free(t->hashed);
    free(t->slot);
    free(t->named);
    free(t);
}

const char *restbl_key(const char *path, char *buf, size_t n) {
    size_t len = strlen(path);
    if (len >= 3 && (!strcmp(path + len - 3, ".zs") || !strcmp(path + len - 3, ".mc"))) len -= 3;
    if (len >= n) len = n - 1;
    memcpy(buf, path, len);
    buf[len] = 0;
    return buf;
}

// The named entry of key, or NULL.
static uint8_t *named_of(const Restbl *t, const char *key) {
    size_t len = strlen(key);
    if (len >= t->name_len) return NULL;
    for (size_t i = 0; i < t->nnamed; i++) {
        uint8_t *e = t->named + i * (t->name_len + 4);
        if (!memcmp(e, key, len + 1)) return e;
    }
    return NULL;
}

int restbl_get(const Restbl *t, const char *key, uint32_t *size) {
    const uint8_t *e = named_of(t, key);
    if (e) {
        *size = rd32(e + t->name_len);
        return 1;
    }
    const Hashed *h = hashed_of(t, crc32_of(key));
    if (h) *size = h->size;
    return h != NULL;
}

// The hashed entry of hash raised to size (added when missing); 1 when the table changed.
static int raise_hash(Restbl *t, uint32_t h, uint32_t size) {
    Hashed *e = hashed_of(t, h);
    if (e) {
        if (e->size >= size) return 0;
        e->size = size;
        return 1;
    }
    if (t->nhashed == t->hashed_cap) {
        size_t cap = t->hashed_cap * 2;
        Hashed *grown = realloc(t->hashed, cap * sizeof *grown);
        if (!grown) return 0;
        t->hashed = grown, t->hashed_cap = cap;
    }
    t->hashed[t->nhashed] = (Hashed){h, size};
    if (!index_add(t, t->nhashed)) return 0;
    t->nhashed++;
    return 1;
}

int restbl_raise(Restbl *t, const char *key, uint32_t size) {
    uint8_t *e = named_of(t, key);
    if (!e) return raise_hash(t, crc32_of(key), size);
    if (rd32(e + t->name_len) >= size) return 0;
    wr32(e + t->name_len, size);
    return 1;
}

int restbl_merge(Restbl *t, const Restbl *base, const Restbl *shipped) {
    int raised = 0;
    for (size_t i = 0; i < shipped->nhashed; i++) {
        Hashed s = shipped->hashed[i];
        const Hashed *b = hashed_of(base, s.hash);
        if (b && b->size >= s.size) continue;
        raised += raise_hash(t, s.hash, s.size);
    }
    if (shipped->name_len != t->name_len) return raised;
    for (size_t i = 0; i < shipped->nnamed; i++) {
        const uint8_t *e = shipped->named + i * (shipped->name_len + 4);
        char key[4097];
        memcpy(key, e, shipped->name_len);
        key[shipped->name_len] = 0;
        uint32_t size = rd32(e + shipped->name_len), have;
        if (restbl_get(base, key, &have) && have >= size) continue;
        uint8_t *mine = named_of(t, key);
        if (mine) {
            if (rd32(mine + t->name_len) < size) wr32(mine + t->name_len, size), raised++;
            continue;
        }
        uint8_t *grown = realloc(t->named, (t->nnamed + 1) * (t->name_len + 4));
        if (!grown) return raised;
        t->named = grown;
        memcpy(t->named + t->nnamed * (t->name_len + 4), e, t->name_len + 4);
        t->nnamed++;
        raised++;
    }
    return raised;
}

int restbl_take(Restbl *t, const Restbl *from, const char *const *keys, size_t n) {
    int raised = 0;
    for (size_t i = 0; i < n; i++) {
        uint32_t size;
        if (restbl_get(from, keys[i], &size)) raised += restbl_raise(t, keys[i], size);
    }
    return raised;
}

static int by_hash(const void *a, const void *b) {
    uint32_t x = ((const Hashed *)a)->hash, y = ((const Hashed *)b)->hash;
    return (x > y) - (x < y);
}

uint8_t *restbl_write(const Restbl *t, size_t *n) {
    size_t size = 22 + t->nhashed * 8 + t->nnamed * (t->name_len + 4);
    uint8_t *out = malloc(size);
    Hashed *sorted = malloc((t->nhashed + 1) * sizeof *sorted);
    if (!out || !sorted) {
        free(out);
        free(sorted);
        return NULL;
    }
    memcpy(sorted, t->hashed, t->nhashed * sizeof *sorted);
    qsort(sorted, t->nhashed, sizeof *sorted, by_hash);   // the order the game's binary search needs
    memcpy(out, "RESTBL", 6);
    wr32(out + 6, t->version);
    wr32(out + 10, t->name_len);
    wr32(out + 14, (uint32_t)t->nhashed);
    wr32(out + 18, (uint32_t)t->nnamed);
    for (size_t i = 0; i < t->nhashed; i++) {
        wr32(out + 22 + i * 8, sorted[i].hash);
        wr32(out + 26 + i * 8, sorted[i].size);
    }
    free(sorted);
    memcpy(out + 22 + t->nhashed * 8, t->named, t->nnamed * (t->name_len + 4));
    *n = size;
    return out;
}

// ---- estimates

// The factor a type's entry needs over its decompressed size (1000 = 1.0); 0 for a type the table never lists.
static unsigned type_factor(const char *key) {
    static const struct { const char *ext; unsigned f; } types[] = {
        {"bfres", 1500}, {"bkres", 2050}, {"bgyml", 3850}, {"asb", 1400}, {"bstar", 1200}, {"bphsc", 1100},
        {"byml", 1000}, {"txtg", 1000}, {"pack", 1000}, {"bntx", 1000}, {"bphsh", 1000}, {"vsts", 1000},
        {"ainb", 1000}, {"bphnm", 1000}, {"bars", 1000}, {"chunk", 1000}, {"bfevfl", 1000}, {"quad", 1000},
        {"baev", 1000}, {"bcul", 1000}, {"crbin", 1000}, {"wbr", 1000}, {"bhtmp", 1000}, {"dpi", 1000},
        {"cai", 1000}, {"png", 1000}, {"cutinfo", 1000}, {"blwp", 1000}, {"sarc", 1000}, {"tscb", 1000},
        {"bfsha", 1000}, {"jpg", 1000}, {"beco", 1000}, {"bfarc", 1000}, {"blarc", 1000}, {"belnk", 1000},
        {"genvb", 1000}, {"bnsh", 1000}, {"bslnk", 1000}, {"baatarc", 1000}, {"bagst", 1000},
        {"bwav", 0}, {"webm", 0},
    };
    const char *leaf = strrchr(key, '/') ? strrchr(key, '/') + 1 : key, *dot = strrchr(leaf, '.');
    if (!dot) return 1500;
    for (size_t i = 0; i < sizeof types / sizeof *types; i++)
        if (!strcmp(dot + 1, types[i].ext)) return types[i].f;
    return 1500;
}

static uint32_t clamp32(uint64_t v) { return v > 0xFFFFFFF0u ? 0xFFFFFFF0u : (uint32_t)v; }

uint32_t restbl_estimate(const char *key, uint64_t size) {
    unsigned f = type_factor(key);
    if (!f) return 0;
    uint64_t e = (size * f + 999) / 1000 + 8192;
    return clamp32((e + 4095) & ~(uint64_t)4095);
}

uint32_t restbl_grow(const char *key, uint32_t entry, uint64_t old, uint64_t new_size, int scaled) {
    if (new_size <= old) return entry;
    if (scaled) return clamp32(old ? ((uint64_t)entry * new_size + old - 1) / old : restbl_estimate(key, new_size * 8));
    unsigned f = type_factor(key);
    if (!f) return entry;
    uint64_t e = entry + ((new_size - old) * f + 999) / 1000;
    return clamp32((e + 31) & ~(uint64_t)31);
}

// A mesh codec header: "MCPK", version bytes, then a u32 whose low four bits are a shift and whose bits from 5 up are the
// unpacked size >> shift. The game's own 12,391 models all have an entry above that size, by 6 KiB at least. The
// compressed size alone misses it: the game's models shrink to anything from a half to a hundredth.
uint64_t restbl_mc_size(const uint8_t *p, size_t n) {
    if (n < RESTBL_MC_HEAD || memcmp(p, "MCPK", 4)) return 0;
    uint32_t w = rd32(p + 8);
    return (uint64_t)(w >> 5) << (w & 15);
}

uint32_t restbl_grow_mc(const char *key, uint32_t entry, uint32_t want, uint64_t was, uint64_t now) {
    if (!now) return want;
    uint32_t need = was ? restbl_grow(key, entry, was, now, 0) : restbl_estimate(key, now);
    return need > want ? need : want;
}

// ---- BYML tables. The game parses a BYML resource (.byml, .bgyml) into objects in the resource's own heap, which the
// entry sizes: each array item and hash entry becomes one. The file stores every string once in a shared table, so
// rows that repeat names (the Hyrule Compendium's weapon list: 50 lightsabers of Master Sabers, each
// {ActorNameShort, LocationShort: [Unknown]}) add about 20 bytes each to the file and about 250 to the heap, and growth
// by bytes (restbl_grow) left the table's heap 8 KiB short: the game wrote through the null of its next allocation at
// start. Little endian "YB", version 2 to 7: u32 key table, u32 string table, u32 root; an array (0xC0) is {type,
// u24 count, count type bytes, 4-aligned, count u32 values}, a hash (0xC1) {type, u24 count, count {u24 key, u8 type,
// u32 value}}; a container value is the offset of its node. The entry grows with the items, and by a quarter more.
static int ends_with(const char *s, const char *tail);
#define BYML_DEPTH 48
#define BYML_MAX_NODES (1u << 24)

static uint64_t byml_count(const uint8_t *p, size_t n, uint32_t at, int depth, uint64_t *left) {
    if (depth > BYML_DEPTH || at < 16 || at + 4 > n || !*left) return 0;
    uint8_t type = p[at];
    uint32_t count = rd32(p + at) >> 8;
    uint64_t sum = 0;
    if (type == 0xC0) {
        size_t values = (at + 4 + (size_t)count + 3) & ~(size_t)3;
        if (values + (size_t)count * 4 > n) return 0;
        for (uint32_t i = 0; i < count && *left; i++) {
            uint8_t t = p[at + 4 + i];
            sum++, (*left)--;
            if (t == 0xC0 || t == 0xC1) sum += byml_count(p, n, rd32(p + values + (size_t)i * 4), depth + 1, left);
        }
    } else if (type == 0xC1) {
        if (at + 4 + (size_t)count * 8 > n) return 0;
        for (uint32_t i = 0; i < count && *left; i++) {
            const uint8_t *e = p + at + 4 + (size_t)i * 8;
            sum++, (*left)--;
            if (e[3] == 0xC0 || e[3] == 0xC1) sum += byml_count(p, n, rd32(e + 4), depth + 1, left);
        }
    }
    return sum;
}

uint64_t restbl_byml_nodes(const uint8_t *p, size_t n) {
    if (!p || n < 16 || p[0] != 'Y' || p[1] != 'B') return 0;
    uint16_t version = (uint16_t)(p[2] | p[3] << 8);
    if (version < 2 || version > 7) return 0;
    uint64_t left = BYML_MAX_NODES;
    return byml_count(p, n, rd32(p + 12), 0, &left);
}

int restbl_byml_items = 1;

uint32_t restbl_grow_byml(const char *key, uint32_t entry, uint32_t grown, const uint8_t *old, size_t old_n,
                          const uint8_t *now, size_t now_n) {
    if (!restbl_byml_items || (!ends_with(key, ".bgyml") && !ends_with(key, ".byml"))) return grown;
    uint64_t a = restbl_byml_nodes(old, old_n), b = restbl_byml_nodes(now, now_n);
    if (!a || b <= a) return grown;
    // The growth in proportion to the items, and a quarter more: the rows a mod adds can be larger than the game's
    // average (Master Sabers: 801 to 1001 items, about 68 KiB needed, 69.5 KiB in proportion).
    uint64_t more = ((uint64_t)entry * (b - a) + a - 1) / a;
    uint64_t scaled = clamp32(entry + more + more / 4);
    scaled = (scaled + 31) & ~(uint64_t)31;
    return scaled > grown ? clamp32(scaled) : grown;
}

// ---- packs
// SARC: "SARC", u16 header size, u16 byte order mark 0xfeff, u32 archive size, u32 data offset, u16 version, u16 pad;
// SFAT: "SFAT", u16 header size, u16 node count, u32 hash key, then per node {u32 name hash, u32 attributes (bit 24: it
// has a name, bits 0-23: the name's offset in SFNT / 4), u32 data start, u32 data end} with the data offsets relative
// to the archive's data offset; SFNT: "SFNT", u16 header size, u16 pad, then the NUL-terminated names.
static uint32_t rd16(const uint8_t *p) { return p[0] | p[1] << 8; }

int restbl_sarc_each(const uint8_t *p, size_t n, RestblMember *each, void *ctx) {
    if (n < 0x14 || memcmp(p, "SARC", 4) || rd16(p + 6) != 0xfeff) return 0;
    size_t head = rd16(p + 4), data = rd32(p + 12);
    if (head + 12 > n || memcmp(p + head, "SFAT", 4) || data > n) return 0;
    size_t count = rd16(p + head + 6), nodes = head + rd16(p + head + 4), names = nodes + count * 16;
    if (names + 8 > n || memcmp(p + names, "SFNT", 4) || rd16(p + names + 4) < 8) return 0;
    names += rd16(p + names + 4);
    for (size_t i = 0; i < count; i++) {
        const uint8_t *e = p + nodes + i * 16;
        uint32_t attr = rd32(e + 4), lo = rd32(e + 8), hi = rd32(e + 12);
        if (!(attr >> 24)) continue;   // without a name: nothing the game looks up by path
        size_t s = names + (size_t)(attr & 0xffffff) * 4;
        if (s >= n || !memchr(p + s, 0, n - s) || lo > hi || hi > n - data) return 0;
        each((const char *)p + s, p + data + lo, hi - lo, ctx);
    }
    return 1;
}

typedef struct { const char *name; const uint8_t *data; size_t size; } Sought;

static void sought(const char *name, const uint8_t *data, size_t size, void *ctx) {
    Sought *s = ctx;
    if (!s->data && !strcmp(name, s->name)) s->data = data, s->size = size;
}

int sarc_member(const uint8_t *p, size_t n, const char *name, size_t *at, size_t *size) {
    Sought s = {name, NULL, 0};
    if (!restbl_sarc_each(p, n, sought, &s) || !s.data) return 0;
    *at = (size_t)(s.data - p), *size = s.size;
    return 1;
}

// The decompressed size a zstd frame p[0..n) records (Frame_Content_Size), or 4 times n when it records none, as
// romfs.c content_size takes a loose file's.
static uint64_t frame_content_size(const uint8_t *p, size_t n) {
    static const uint8_t did_bytes[4] = {0, 1, 2, 4};
    if (n < 6 || rd32(p) != 0xFD2FB528u) return n;
    uint8_t fhd = p[4];
    int single = fhd >> 5 & 1, fcs = fhd >> 6;
    size_t at = 5 + !single + did_bytes[fhd & 3], len = fcs ? 1u << fcs : single;
    if (!len || at + len > n) return (uint64_t)n * 4;
    uint64_t v = 0;
    for (size_t i = 0; i < len; i++) v |= (uint64_t)p[at + i] << 8 * i;
    return len == 2 ? v + 256 : v;
}

typedef struct { const char *name; const uint8_t *data; uint64_t size, bytes; } Member;
typedef struct { Member *m; size_t n, cap; int full; } Members;

static int ends_with(const char *s, const char *tail) {
    size_t n = strlen(s), k = strlen(tail);
    return n >= k && !strcmp(s + n - k, tail);
}

// A member's size as the game unpacks it: a .zs member's content size, else its bytes (a .mc member's compressed ones).
static void member_add(const char *name, const uint8_t *data, size_t size, void *ctx) {
    Members *ms = ctx;
    if (ms->n == ms->cap) {
        size_t cap = ms->cap ? ms->cap * 2 : 64;
        Member *grown = realloc(ms->m, cap * sizeof *grown);
        if (!grown) {
            ms->full = 1;
            return;
        }
        ms->m = grown, ms->cap = cap;
    }
    ms->m[ms->n++] = (Member){name, data, ends_with(name, ".zs") ? frame_content_size(data, size) : size, size};
}

static int by_name(const void *a, const void *b) {
    return strcmp(((const Member *)a)->name, ((const Member *)b)->name);
}

// Adds key with entry want to w; 0 when out of memory.
static int wants_add(RestblWants *w, const char *key, uint32_t want) {
    size_t len = strlen(key) + 1;
    if (w->n == w->cap) {
        size_t cap = w->cap ? w->cap * 2 : 64;
        uint32_t *at = realloc(w->at, cap * sizeof *at), *want_ = at ? realloc(w->want, cap * sizeof *want_) : NULL;
        if (at) w->at = at;
        if (!want_) return 0;
        w->want = want_, w->cap = cap;
    }
    if (w->keys_n + len > w->keys_cap) {
        size_t cap = w->keys_cap ? w->keys_cap * 2 : 4096;
        while (cap < w->keys_n + len) cap *= 2;
        char *keys = realloc(w->keys, cap);
        if (!keys) return 0;
        w->keys = keys, w->keys_cap = cap;
    }
    memcpy(w->keys + w->keys_n, key, len);
    w->at[w->n] = (uint32_t)w->keys_n;
    w->want[w->n++] = want;
    w->keys_n += len;
    return 1;
}

void restbl_wants_free(RestblWants *w) {
    free(w->keys);
    free(w->at);
    free(w->want);
    memset(w, 0, sizeof *w);
}

int restbl_pack_wants(const Restbl *base, const uint8_t *mod, size_t mod_n, const uint8_t *orig, size_t orig_n,
                      RestblWants *w) {
    Members m = {0}, o = {0};
    int ok = -1;
    memset(w, 0, sizeof *w);
    if (!restbl_sarc_each(mod, mod_n, member_add, &m) || m.full ||
        (orig && (!restbl_sarc_each(orig, orig_n, member_add, &o) || o.full)))
        goto done;
    if (o.n) qsort(o.m, o.n, sizeof *o.m, by_name);
    ok = 0;
    for (size_t i = 0; i < m.n; i++) {
        char key[1024];
        uint32_t entry, want;
        restbl_key(m.m[i].name, key, sizeof key);
        int mc = ends_with(m.m[i].name, ".mc");
        uint64_t unpacked = mc ? restbl_mc_size(m.m[i].data, m.m[i].bytes) : 0;
        const Member *was = o.n ? bsearch(&m.m[i], o.m, o.n, sizeof *o.m, by_name) : NULL;
        if (was) {
            if (!restbl_get(base, key, &entry)) continue;   // the game sizes it without the table (streamed)
            want = restbl_grow(key, entry, was->size, m.m[i].size, mc);
            if (mc) want = restbl_grow_mc(key, entry, want, restbl_mc_size(was->data, was->bytes), unpacked);
            else if (want) want = restbl_grow_byml(key, entry, want, was->data, was->bytes, m.m[i].data, m.m[i].bytes);
        } else {   // new to this pack: no copy of the game's to grow from
            want = restbl_grow_mc(key, 0, restbl_estimate(key, mc ? m.m[i].size * 8 : m.m[i].size), 0, unpacked);
        }
        if (want && !wants_add(w, key, want)) {
            ok = -1;
            break;
        }
    }
done:
    free(m.m);
    free(o.m);
    if (ok < 0) restbl_wants_free(w);
    return ok;
}

int restbl_wants_apply(Restbl *t, const RestblWants *w, RestblNote *note, void *ctx) {
    int raised = 0;
    for (size_t i = 0; i < w->n; i++) {
        const char *key = w->keys + w->at[i];
        uint32_t before = 0;
        restbl_get(t, key, &before);
        if (restbl_raise(t, key, w->want[i])) {
            raised++;
            if (note) note(key, before, w->want[i], ctx);
        }
    }
    return raised;
}

int restbl_pack_raise(Restbl *t, const Restbl *base, const uint8_t *mod, size_t mod_n, const uint8_t *orig,
                      size_t orig_n, RestblNote *note, void *ctx) {
    RestblWants w;
    if (restbl_pack_wants(base, mod, mod_n, orig, orig_n, &w) < 0) return -1;
    int raised = restbl_wants_apply(t, &w, note, ctx);
    restbl_wants_free(&w);
    return raised;
}
