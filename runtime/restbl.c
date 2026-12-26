// The resource size table (restbl.h). Decompressed and little-endian it is
//
//   "RESTBL", u32 version, u32 length of a name field, u32 number of hashed rows, u32 number of named rows
//   hashed rows {u32 CRC-32 of the key, u32 size} in the order of the hash
//   named rows  {the key in a name field, u32 size}, for the few keys whose hash another key has too
//
// In memory the hashed rows are the slots of a hash table themselves: a set of mods adds tens of thousands of them, one
// at a time, and most calls are lookups. The order of the hash comes back when the table is written.
#include "restbl.h"

#include <stdlib.h>
#include <string.h>

#include <zstd.h>

#include "sarc.h"

enum { HEAD = 22, HASHED = 8, NAME_MAX_LEN = 4096 };

typedef struct { uint32_t hash, size, used; } Slot;

struct Restbl {
    uint32_t version, name_len;
    Slot *slot;               // cap of them, a power of two, at most half used
    size_t cap, used;
    uint8_t *named;           // the named rows as the file has them
    size_t nnamed;
};

static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint8_t *put32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) *p++ = (uint8_t)(v >> 8 * i);
    return p;
}

static int ends_with(const char *s, const char *tail) {
    size_t n = strlen(s), k = strlen(tail);
    return n >= k && !strcmp(s + n - k, tail);
}

// CRC-32 (the zlib one), four bits at a time.
static uint32_t key_hash(const char *key) {
    static const uint32_t nibble[16] = {
        0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac, 0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c,
        0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c, 0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c};
    uint32_t h = ~0u;
    for (const uint8_t *p = (const uint8_t *)key; *p; p++) {
        h = h >> 4 ^ nibble[(h ^ *p) & 15];
        h = h >> 4 ^ nibble[(h ^ *p >> 4) & 15];
    }
    return ~h;
}

// ---- the hashed rows
// The slot that holds hash, or the free one where it belongs. A CRC spreads well enough to be the slot number itself.
static Slot *slot_for(Slot *slot, size_t cap, uint32_t hash) {
    size_t i = hash & (cap - 1);
    while (slot[i].used && slot[i].hash != hash) i = (i + 1) & (cap - 1);
    return &slot[i];
}

static int make_room(Restbl *t, size_t rows) {
    size_t cap = t->cap ? t->cap : 1024;
    while (cap / 2 < rows) cap *= 2;
    if (cap == t->cap) return 1;
    Slot *bigger = calloc(cap, sizeof *bigger);
    if (!bigger) return 0;
    for (size_t i = 0; i < t->cap; i++)
        if (t->slot[i].used) *slot_for(bigger, cap, t->slot[i].hash) = t->slot[i];
    free(t->slot);
    t->slot = bigger, t->cap = cap;
    return 1;
}

static const Slot *hashed_row(const Restbl *t, uint32_t hash) {
    const Slot *s = slot_for(t->slot, t->cap, hash);
    return s->used ? s : NULL;
}

static int raise_hashed(Restbl *t, uint32_t hash, uint32_t size) {
    if (!make_room(t, t->used + 1)) return 0;
    Slot *s = slot_for(t->slot, t->cap, hash);
    if (s->used && s->size >= size) return 0;
    t->used += !s->used;
    *s = (Slot){hash, size, 1};
    return 1;
}

// ---- the named rows
static size_t named_stride(const Restbl *t) { return t->name_len + 4; }
static uint8_t *named_row(const Restbl *t, size_t i) { return t->named + i * named_stride(t); }

// The size field of key's named row, or NULL.
static uint8_t *named_size(const Restbl *t, const char *key) {
    size_t bytes = strlen(key) + 1;
    if (bytes > t->name_len) return NULL;
    for (size_t i = 0; i < t->nnamed; i++)
        if (!memcmp(named_row(t, i), key, bytes)) return named_row(t, i) + t->name_len;
    return NULL;
}

static int named_append(Restbl *t, const uint8_t *row) {
    uint8_t *more = realloc(t->named, (t->nnamed + 1) * named_stride(t));
    if (!more) return 0;
    t->named = more;
    memcpy(named_row(t, t->nnamed++), row, named_stride(t));
    return 1;
}

// ---- the table
Restbl *restbl_parse(const uint8_t *data, size_t n) {
    if (n < HEAD || memcmp(data, "RESTBL", 6)) return NULL;
    uint32_t name_len = rd32(data + 10), nhashed = rd32(data + 14), nnamed = rd32(data + 18);
    if (!name_len || name_len > NAME_MAX_LEN) return NULL;
    uint64_t hashed_bytes = (uint64_t)nhashed * HASHED, named_bytes = (uint64_t)nnamed * (name_len + 4);
    if (hashed_bytes + named_bytes != n - HEAD) return NULL;
    Restbl *t = calloc(1, sizeof *t);
    if (!t) return NULL;
    t->version = rd32(data + 6), t->name_len = name_len, t->nnamed = nnamed;
    t->named = malloc((size_t)named_bytes + 1);
    if (!t->named || !make_room(t, nhashed)) {
        restbl_free(t);
        return NULL;
    }
    const uint8_t *row = data + HEAD;
    for (uint32_t i = 0; i < nhashed; i++, row += HASHED) {
        Slot *s = slot_for(t->slot, t->cap, rd32(row));
        if (s->used) continue;   // a hash given twice: the first row counts
        *s = (Slot){rd32(row), rd32(row + 4), 1};
        t->used++;
    }
    memcpy(t->named, row, (size_t)named_bytes);
    return t;
}

void restbl_free(Restbl *t) {
    if (!t) return;
    free(t->slot);
    free(t->named);
    free(t);
}

static int hash_order(const void *a, const void *b) {
    uint32_t x = ((const Slot *)a)->hash, y = ((const Slot *)b)->hash;
    return x < y ? -1 : x > y;
}

uint8_t *restbl_write(const Restbl *t, size_t *n) {
    size_t named_bytes = t->nnamed * named_stride(t), k = 0;
    Slot *rows = malloc((t->used + 1) * sizeof *rows);
    uint8_t *out = malloc(HEAD + t->used * HASHED + named_bytes);
    if (!rows || !out) {
        free(rows);
        free(out);
        return NULL;
    }
    for (size_t i = 0; i < t->cap; i++)
        if (t->slot[i].used) rows[k++] = t->slot[i];
    qsort(rows, k, sizeof *rows, hash_order);   // the game searches the rows by halves
    memcpy(out, "RESTBL", 6);
    uint8_t *p = put32(put32(put32(put32(out + 6, t->version), t->name_len), (uint32_t)k), (uint32_t)t->nnamed);
    for (size_t i = 0; i < k; i++) p = put32(put32(p, rows[i].hash), rows[i].size);
    memcpy(p, t->named, named_bytes);
    free(rows);
    *n = (size_t)(p - out) + named_bytes;
    return out;
}

const char *restbl_key(const char *path, char *buf, size_t n) {
    size_t len = strlen(path);
    if (ends_with(path, ".zs") || ends_with(path, ".mc")) len -= 3;
    if (len > n - 1) len = n - 1;
    memcpy(buf, path, len);
    buf[len] = 0;
    return buf;
}

int restbl_get(const Restbl *t, const char *key, uint32_t *size) {
    const uint8_t *named = named_size(t, key);
    const Slot *s = named ? NULL : hashed_row(t, key_hash(key));
    if (named) *size = rd32(named);
    if (s) *size = s->size;
    return named || s;
}

int restbl_raise(Restbl *t, const char *key, uint32_t size) {
    uint8_t *named = named_size(t, key);
    if (!named) return raise_hashed(t, key_hash(key), size);
    if (rd32(named) >= size) return 0;
    put32(named, size);
    return 1;
}

int restbl_take(Restbl *t, const Restbl *from, const char *const *keys, size_t n) {
    int raised = 0;
    uint32_t size;
    for (size_t i = 0; i < n; i++)
        if (restbl_get(from, keys[i], &size)) raised += restbl_raise(t, keys[i], size);
    return raised;
}

int restbl_merge(Restbl *t, const Restbl *base, const Restbl *shipped) {
    int raised = 0;
    for (size_t i = 0; i < shipped->cap; i++) {
        const Slot *s = &shipped->slot[i], *b = s->used ? hashed_row(base, s->hash) : NULL;
        if (s->used && (!b || b->size < s->size)) raised += raise_hashed(t, s->hash, s->size);
    }
    // A named row stays one: under its hash it would be the size of the key that shares the hash.
    for (size_t i = 0; shipped->name_len == t->name_len && i < shipped->nnamed; i++) {
        const uint8_t *row = named_row(shipped, i);
        uint32_t size = rd32(row + t->name_len), have;
        char key[NAME_MAX_LEN + 1];
        memcpy(key, row, t->name_len);
        key[t->name_len] = 0;
        if (restbl_get(base, key, &have) && have >= size) continue;
        uint8_t *mine = named_size(t, key);
        if (!mine) raised += named_append(t, row);
        else if (rd32(mine) < size) put32(mine, size), raised++;
    }
    return raised;
}

// ---- the entry a file needs
// Thousandths of its decompressed size a resource takes in memory, by type, measured on the 1.4.3 table against the
// game's own files. Most types take their size and at most 8 KiB of headers and alignment.
static unsigned memory_factor(const char *key) {
    static const struct { const char *type; unsigned factor; } unusual[] = {
        {"bgyml", 3850}, {"bkres", 2050}, {"bfres", 1500}, {"asb", 1400}, {"bstar", 1200}, {"bphsc", 1100},
        {"bwav", 0}, {"webm", 0}};   // streamed: never listed
    static const char as_large[] = " ainb baatarc baev bagst bars bcul beco belnk bfarc bfevfl bfsha bhtmp blarc blwp "
                                   "bnsh bntx bphnm bphsh bslnk byml cai chunk crbin cutinfo dpi genvb jpg pack png quad "
                                   "sarc tscb txtg vsts wbr ";
    const char *dot = strrchr(key, '.');
    if (dot) {
        for (size_t i = 0; i < sizeof unusual / sizeof *unusual; i++)
            if (!strcmp(dot + 1, unusual[i].type)) return unusual[i].factor;
        size_t n = strlen(dot + 1);
        for (const char *p = strstr(as_large, dot + 1); n && p; p = strstr(p + 1, dot + 1))
            if (p > as_large && p[-1] == ' ' && p[n] == ' ') return 1000;
    }
    return 1500;   // not in the game's table: to be safe
}

static uint32_t clamp32(uint64_t v) { return v > 0xFFFFFFF0u ? 0xFFFFFFF0u : (uint32_t)v; }
static uint64_t divide_up(uint64_t a, uint64_t b) { return (a + b - 1) / b; }

uint32_t restbl_estimate(const char *key, uint64_t size) {
    unsigned factor = memory_factor(key);
    return factor ? clamp32(divide_up(divide_up(size * factor, 1000) + 8192, 4096) * 4096) : 0;
}

uint32_t restbl_grow(const char *key, uint32_t entry, uint64_t was, uint64_t now, int packed) {
    if (now <= was) return entry;
    if (packed) return was ? clamp32(divide_up(entry * now, was)) : restbl_estimate(key, now * 8);
    unsigned factor = memory_factor(key);
    return factor ? clamp32(divide_up(entry + divide_up((now - was) * factor, 1000), 32) * 32) : entry;
}

uint64_t restbl_zs_size(const uint8_t *head, size_t head_n, uint64_t size) {
    unsigned long long stated = ZSTD_getFrameContentSize(head, head_n);
    return stated == ZSTD_CONTENTSIZE_ERROR ? size : stated == ZSTD_CONTENTSIZE_UNKNOWN ? size * 4 : stated;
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
typedef struct { const char *name; const uint8_t *data; size_t bytes; uint64_t size; int mc; } Member;

// Member i of a pack with its size as the game unpacks it; a .mc member's stays the packed one.
static Member member_at(const Sarc *a, size_t i) {
    SarcFile f = sarc_at(a, i);
    if (!f.name) return (Member){0};
    uint64_t size = ends_with(f.name, ".zs") ? restbl_zs_size(f.data, f.size, f.size) : f.size;
    return (Member){f.name, f.data, f.size, size, ends_with(f.name, ".mc")};
}

static int name_order(const void *a, const void *b) {
    return strcmp(((const Member *)a)->name, ((const Member *)b)->name);
}

// The entry member m needs; 0 when it needs none of its own. was: the game's copy of it, NULL when its pack lacks it.
static uint32_t member_wants(const Restbl *base, const char *key, const Member *m, const Member *was) {
    uint64_t unpacked = m->mc ? restbl_mc_size(m->data, m->bytes) : 0;
    if (!was) return restbl_grow_mc(key, 0, restbl_estimate(key, m->mc ? m->size * 8 : m->size), 0, unpacked);
    uint32_t entry;
    if (!restbl_get(base, key, &entry)) return 0;   // the game sizes it without the table
    uint32_t want = restbl_grow(key, entry, was->size, m->size, m->mc);
    if (m->mc) return restbl_grow_mc(key, entry, want, restbl_mc_size(was->data, was->bytes), unpacked);
    return want ? restbl_grow_byml(key, entry, want, was->data, was->bytes, m->data, m->bytes) : 0;
}

// *p with room for `need` items of `item` bytes, *cap of them now; 0 without memory.
static int reserve(void *p, size_t *cap, size_t need, size_t item) {
    if (need <= *cap) return 1;
    size_t more = *cap ? *cap : 64;
    while (more < need) more *= 2;
    void *grown = realloc(*(void **)p, more * item);
    if (!grown) return 0;
    *(void **)p = grown, *cap = more;
    return 1;
}

static int wants_add(RestblWants *w, const char *key, uint32_t want) {
    size_t len = strlen(key) + 1, cap = w->cap;
    if (!reserve(&w->at, &cap, w->n + 1, sizeof *w->at) || !reserve(&w->want, &w->cap, w->n + 1, sizeof *w->want) ||
        !reserve(&w->keys, &w->keys_cap, w->keys_n + len, 1))
        return 0;
    w->at[w->n] = (uint32_t)w->keys_n, w->want[w->n++] = want;
    memcpy(w->keys + w->keys_n, key, len);
    w->keys_n += len;
    return 1;
}

int restbl_pack_wants(const Restbl *base, const uint8_t *mod, size_t mod_n, const uint8_t *orig, size_t orig_n,
                      RestblWants *w) {
    Sarc ma, oa = {0};
    *w = (RestblWants){0};
    if (!sarc_open(&ma, mod, mod_n) || (orig && !sarc_open(&oa, orig, orig_n))) return -1;
    Member *game = malloc((oa.n + 1) * sizeof *game);
    int ok = game != NULL;
    size_t ngame = 0;
    for (size_t i = 0; ok && i < oa.n; i++) {
        game[ngame] = member_at(&oa, i);
        ngame += game[ngame].name != NULL;
    }
    if (ngame) qsort(game, ngame, sizeof *game, name_order);
    for (size_t i = 0; ok && i < ma.n; i++) {
        Member m = member_at(&ma, i);
        if (!m.name) continue;
        char key[1024];
        restbl_key(m.name, key, sizeof key);
        uint32_t want = member_wants(base, key, &m, ngame ? bsearch(&m, game, ngame, sizeof *game, name_order) : NULL);
        ok = !want || wants_add(w, key, want);
    }
    free(game);
    if (!ok) restbl_wants_free(w);
    return ok ? 0 : -1;
}

int restbl_wants_apply(Restbl *t, const RestblWants *w, RestblNote *note, void *ctx) {
    int raised = 0;
    for (size_t i = 0; i < w->n; i++) {
        const char *key = w->keys + w->at[i];
        uint32_t before = 0;
        restbl_get(t, key, &before);
        if (!restbl_raise(t, key, w->want[i])) continue;
        raised++;
        if (note) note(key, before, w->want[i], ctx);
    }
    return raised;
}

void restbl_wants_free(RestblWants *w) {
    free(w->keys);
    free(w->at);
    free(w->want);
    *w = (RestblWants){0};
}
