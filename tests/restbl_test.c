// The resource size table and the archive reader (runtime/restbl.c, runtime/sarc.c) against a plain list that does the
// same the slow way, on tables and archives made here. No game files.
#include "restbl.h"
#include "sarc.h"

#include "files_test.h"

// ---- the model: a list of keys, searched from the front
enum { KEYS = 3000 };
typedef struct { char key[40]; int there; uint32_t size; } Row;
typedef struct { Row row[KEYS]; } Model;

static uint32_t slow_crc(const char *s) {
    uint32_t c = ~0u;
    for (; *s; s++)
        for (int b = 0; b < 8; b++) {
            uint32_t bit = (c ^ (uint8_t)*s >> b) & 1;
            c = c >> 1 ^ (bit ? 0xEDB88320u : 0);
        }
    return ~c;
}

// Every tenth key is a named row of the file; the others are hashed.
static int is_named(int i) { return i % 10 == 0; }

static uint8_t *file_of(const Model *m, uint32_t version, size_t *n) {
    static struct { uint32_t h, size; } h[KEYS];
    uint32_t nh = 0, nn = 0;
    for (int i = 0; i < KEYS; i++) {
        if (!m->row[i].there) continue;
        if (is_named(i)) { nn++; continue; }
        uint32_t c = slow_crc(m->row[i].key), k = nh++;
        for (; k && h[k - 1].h > c; k--) h[k] = h[k - 1];
        h[k].h = c, h[k].size = m->row[i].size;
    }
    uint8_t *out = calloc(1, 22 + nh * 8 + nn * 164), *p = out;
    memcpy(p, "RESTBL", 6);
    p = t_le(t_le(t_le(t_le(p + 6, version, 4), 160, 4), nh, 4), nn, 4);
    for (uint32_t k = 0; k < nh; k++) p = t_le(t_le(p, h[k].h, 4), h[k].size, 4);
    for (int i = 0; i < KEYS; i++)
        if (m->row[i].there && is_named(i)) strcpy((char *)p, m->row[i].key), p = t_le(p + 160, m->row[i].size, 4);
    *n = (size_t)(p - out);
    return out;
}

static void model_fill(Model *m, uint64_t *seed, int share) {
    for (int i = 0; i < KEYS; i++) {
        snprintf(m->row[i].key, sizeof m->row[i].key, "Dir%d/File%d.bgyml", i % 7, i);
        m->row[i].there = (int)(t_rand(seed) % 100) < share;
        m->row[i].size = t_rand(seed) % 100000 + 1;
    }
}

static int same(const Restbl *t, const Model *m, uint32_t version) {
    size_t n = 0, want_n = 0;
    uint8_t *got = restbl_write(t, &n), *want = file_of(m, version, &want_n);
    int ok = got && n == want_n && !memcmp(got, want, n);
    for (int i = 0; ok && i < KEYS; i++) {
        uint32_t size = 0;
        ok = restbl_get(t, m->row[i].key, &size) == m->row[i].there && (!m->row[i].there || size == m->row[i].size);
    }
    free(got);
    free(want);
    return ok;
}

static Restbl *parse_model(const Model *m, uint32_t version) {
    size_t n;
    uint8_t *f = file_of(m, version, &n);
    Restbl *t = restbl_parse(f, n);
    CHECK(!restbl_parse(f, n - 1) && !restbl_parse(f, n + 1), "a file of another length than its counts");
    free(f);
    return t;
}

static void tables(uint64_t seed) {
    static Model base, mine, ship;
    model_fill(&base, &seed, 60);
    mine = base;
    Restbl *b = parse_model(&base, 1), *t = parse_model(&base, 1);
    CHECK(b && t && same(t, &mine, 1), "a table read and written again");
    if (!b || !t) return;
    // raises: only up, a missing hashed row is added. A named row is never missing here: it would go in by its hash.
    for (int k = 0; k < 4000; k++) {
        Row *r = &mine.row[t_rand(&seed) % KEYS];
        uint32_t size = t_rand(&seed) % 120000 + 1;
        if (!r->there && is_named((int)(r - mine.row))) continue;
        int up = !r->there || size > r->size;
        CHECK(restbl_raise(t, r->key, size) == up, "%s to %u", r->key, size);
        if (up) r->there = 1, r->size = size;
    }
    CHECK(same(t, &mine, 1), "after raises");
    // a shipped table counts only where it exceeds the game's own table
    model_fill(&ship, &seed, 70);
    Restbl *s = parse_model(&ship, 1);
    int rose = 0;
    // new named rows go to the end, so the ones the base lacks are left to the check below
    for (int i = 0; i < KEYS; i++)
        if (is_named(i) && !base.row[i].there) ship.row[i].there = 0;
    restbl_free(s);
    s = parse_model(&ship, 1);
    for (int i = 0; i < KEYS; i++) {
        const Row *r = &ship.row[i], *g = &base.row[i];
        Row *m = &mine.row[i];
        if (!r->there || (g->there && g->size >= r->size) || (m->there && m->size >= r->size)) continue;
        m->there = 1, m->size = r->size, rose++;
    }
    CHECK(restbl_merge(t, b, s) == rose && rose > 100, "merge count, expected %d", rose);
    CHECK(same(t, &mine, 1), "after a merge");
    // a shipped entry one byte larger than the game's counts, an equal one does not, even where t lacks both
    uint8_t head[22] = "RESTBL";
    t_le(t_le(head + 6, 1, 4), 20, 4);
    Restbl *none = restbl_parse(head, 22), *old = restbl_parse(head, 22), *new = restbl_parse(head, 22);
    restbl_raise(old, "a", 100), restbl_raise(old, "b", 100), restbl_raise(new, "a", 101), restbl_raise(new, "b", 100);
    uint32_t v = 0;
    CHECK(restbl_merge(none, old, new) == 1 && restbl_get(none, "a", &v) && v == 101 && !restbl_get(none, "b", &v), "one byte");
    restbl_free(none), restbl_free(old), restbl_free(new);
    // take: only the keys asked for
    const char *ask[3] = {ship.row[1].key, "Not/There.bgyml", ship.row[2].key};
    uint32_t top = 500000;
    restbl_raise(s, ask[0], top), restbl_raise(s, ask[2], top), restbl_raise(s, ship.row[3].key, top);
    mine.row[1].there = mine.row[2].there = 1, mine.row[1].size = mine.row[2].size = top;
    CHECK(restbl_take(t, s, ask, 3) == 2 && same(t, &mine, 1), "take");
    restbl_free(s);
    restbl_free(t);
    restbl_free(b);
}

// A key that shares its hash with another has a named row; that row and the hashed one stay apart.
static void named_rows(void) {
    uint8_t f[22 + 8 + 2 * 24] = "RESTBL", *p = t_le(t_le(t_le(t_le(f + 6, 1, 4), 20, 4), 1, 4), 1, 4);
    p = t_le(t_le(p, slow_crc("a.byml"), 4), 100, 4);
    strcpy((char *)p, "b.byml"), p = t_le(p + 20, 200, 4);
    Restbl *base = restbl_parse(f, (size_t)(p - f)), *t = restbl_parse(f, (size_t)(p - f));
    f[18] = 2, t_le(p - 4, 300, 4), strcpy((char *)p, "a.byml"), p = t_le(p + 20, 50, 4);
    Restbl *more = restbl_parse(f, (size_t)(p - f));
    strcpy((char *)p - 24, "c.byml");
    Restbl *other = restbl_parse(f, (size_t)(p - f));
    uint32_t v = 0;
    CHECK(base && t && more && other, "tables with named rows");
    if (!base || !t || !more || !other) return;
    CHECK(restbl_get(more, "a.byml", &v) && v == 50, "a named row comes before the hash: %u", v);
    CHECK(restbl_merge(t, base, more) == 1 && restbl_get(t, "b.byml", &v) && v == 300 && restbl_get(t, "a.byml", &v) &&
              v == 100, "a smaller named row is no reason to add one");
    CHECK(restbl_merge(t, base, other) == 1 && restbl_get(t, "c.byml", &v) && v == 50, "a new named row: %u", v);
    size_t n = 0;
    uint8_t *w = restbl_write(t, &n);
    CHECK(w && n == 22 + 8 + 48 && w[18] == 2 && !strcmp((char *)w + 54, "c.byml"), "it is written as a named row");
    free(w);
    CHECK(!restbl_get(t, "b.bym", &v) && !restbl_get(t, "b.", &v), "the start of a named row's key is not that key");
    CHECK(!restbl_get(t, "a name of twenty ch", &v) && !restbl_get(t, "a name of twenty cha", &v), "long names");
    restbl_free(base), restbl_free(t), restbl_free(more), restbl_free(other);
    CHECK(!restbl_parse((const uint8_t *)"RESTBX0123456789012345", 22), "another format");
}

static void entries(void) {
    static const struct { const char *key; uint64_t size; uint32_t want; } est[] = {
        {"A/x.byml", 1000, 12288}, {"A/x.byml", 4096, 12288}, {"A/x.byml", 4097, 16384}, {"A/x.bgyml", 10000, 49152},
        {"A/x.bwav", 1000, 0},     {"A/x.webm", 1000, 0},     {"A/x.odd", 8000, 20480},  {"A.byml/noext", 8000, 20480},
        {"A/x.by", 8000, 20480},   {"A/x.bfres", 1ull << 40, 0xFFFFFFF0u}, {"A/x.asb", 10000, 24576},
        {"A/x.", 8000, 20480},     {"A/x.wbr", 8000, 16384},  {"A/x.ainb", 8000, 16384}, {"A/x.bkres", 10000, 32768}};
    for (size_t i = 0; i < sizeof est / sizeof *est; i++)
        CHECK(restbl_estimate(est[i].key, est[i].size) == est[i].want, "%s %llu: %u", est[i].key,
              (unsigned long long)est[i].size, restbl_estimate(est[i].key, est[i].size));
    CHECK(restbl_grow("x.byml", 5000, 100, 100, 0) == 5000 && restbl_grow("x.byml", 5000, 100, 40, 0) == 5000, "no growth");
    CHECK(restbl_grow("x.byml", 5000, 100, 101, 0) == 5024 && restbl_grow("x.bgyml", 5000, 100, 200, 0) == 5408, "growth");
    CHECK(restbl_grow("x.bwav", 5000, 100, 200, 0) == 5000, "a streamed type");
    CHECK(restbl_grow("x.bfres", 30000, 1000, 1500, 1) == 45000 && restbl_grow("x.bfres", 10, 3, 4, 1) == 14, "packed");
    CHECK(restbl_grow("x.byml", 77, 0, 1000, 1) == 16384, "packed, from nothing");
    CHECK(restbl_grow("x.byml", 0xFFFFFFF0u, 0, 1u << 30, 0) == 0xFFFFFFF0u, "the largest entry");
    char b[12];
    CHECK(!strcmp(restbl_key("a/b.byml.zs", b, 12), "a/b.byml") && !strcmp(restbl_key("a/b.mc", b, 12), "a/b") &&
              !strcmp(restbl_key("a/b.zsx", b, 12), "a/b.zsx") && !strcmp(restbl_key("0123456789abcdef", b, 12), "0123456789a"),
          "keys");
}

// ---- archives
typedef struct { const char *name; const uint8_t *data; size_t size; } Item;
static uint8_t *archive(const Item *m, int n, size_t *size) {
    uint8_t *a = calloc(1, 1 << 20), *node = a + 32, *names = node + 16 * n, *at = names + 8;
    memcpy(names, "SFNT", 4), t_le(names + 4, 8, 2);
    for (int i = 0; i < n; i++)
        if (m[i].name) {
            t_le(node + 16 * i + 4, 1u << 24 | (uint32_t)(at - names - 8) / 4, 4);
            strcpy((char *)at, m[i].name), at += (strlen(m[i].name) + 4) & ~(size_t)3;
        }
    uint8_t *data = at;
    for (int i = 0; i < n; i++) {
        t_le(node + 16 * i + 8, (uint64_t)(at - data), 4), t_le(node + 16 * i + 12, (uint64_t)(at - data) + m[i].size, 4);
        if (m[i].data) memcpy(at, m[i].data, m[i].size);
        at += m[i].size;
    }
    memcpy(a, "SARC", 4), t_le(a + 4, 20, 2), t_le(a + 6, 0xfeff, 2), t_le(a + 12, (uint64_t)(data - a), 4);
    memcpy(a + 20, "SFAT", 4), t_le(a + 24, 12, 2), t_le(a + 26, (uint64_t)n, 2);
    *size = (size_t)(at - a);
    return a;
}

static void count_member(const char *name, const uint8_t *data, size_t size, void *ctx) { *(size_t *)ctx += size + !!name * 1000; }

static void archives(void) {
    static const uint8_t bytes[] = "abcdefgh";
    const Item m[] = {{"one", bytes, 3}, {NULL, bytes, 4}, {"two/long.name", bytes + 3, 5}, {"one", bytes, 1}, {"none", bytes, 0}};
    size_t n, sum = 0;
    uint8_t *a = archive(m, 5, &n);
    Sarc s;
    SarcFile f = {0};
    CHECK(sarc_open(&s, a, n) && s.n == 5, "an archive");
    f = sarc_at(&s, 2);
    CHECK(f.size == 5 && !strcmp(f.name, m[2].name) && !memcmp(f.data, "defgh", 5) && !sarc_at(&s, 1).name, "its members");
    CHECK(sarc_find(&s, "one", &f) == 2 && f.size == 3 && !sarc_find(&s, "on", &f), "a member by name");
    size_t at = 0, len = 0;
    CHECK(sarc_member(a, n, "one", &at, &len) && a + at == f.data && len == 3 && !sarc_member(a, n, "on", &at, &len), "where a member lies");
    CHECK(sarc_each(a, n, count_member, &sum) && sum == 4009, "each member with a name: %zu", sum);
    for (size_t cut = 0; cut < n; cut++) {   // cut anywhere: refused, and nothing outside the buffer is read
        uint8_t *part = malloc(cut ? cut : 1);
        memcpy(part, a, cut);
        CHECK(!sarc_open(&s, part, cut), "an archive cut to %zu bytes", cut);
        free(part);
    }
    static const struct { int at; uint8_t v; } bad[] = {{0, 'X'}, {6, 0}, {20, 'X'}, {32 + 80, 'X'}, {32 + 84, 7},
                                                        {32 + 8, 200}, {32 + 12, 255}, {32 + 6, 255}, {15, 1}, {27, 200}};
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        uint8_t was = a[bad[i].at];
        a[bad[i].at] = bad[i].v, sum = 0;
        CHECK(!sarc_member(a, n, "one", &at, &len), "no member in a broken archive");
        CHECK(!sarc_each(a, n, count_member, &sum) && !sum, "byte %d changed to %d", bad[i].at, bad[i].v);
        a[bad[i].at] = was;
    }
    // a member without a name is never read, so its place does not matter
    t_le(a + 32 + 16 + 12, 0xffffffff, 4);
    CHECK(sarc_open(&s, a, n) && !sarc_at(&s, 1).name, "a nameless member past the end");
    // a name that runs to the end of the file without its NUL
    size_t names = 32 + 5 * 16 + 8;
    CHECK((n - 1 - names) % 4 == 0 && a[n - 1], "the last byte can be a name");
    t_le(a + 32 + 4, 1u << 24 | (uint32_t)(n - 1 - names) / 4, 4);
    CHECK(!sarc_open(&s, a, n), "a name without an end");
    free(a);
}

static int noted;
static void note(const char *key, uint32_t was, uint32_t now, void *ctx) { (void)key, noted += now > was && ctx == &noted; }

static uint32_t entry_of(const Restbl *t, const char *key) {
    uint32_t v = 0;
    return restbl_get(t, key, &v) ? v : 0;
}

static void packs(void) {
    static uint8_t blob[40000], z1[32], z2[32], z3[32], mc1[1000], mc2[1500];
    t_le(z1, 0xFD2FB528u, 4), z1[4] = 0x80, z1[5] = 0x58, t_le(z1 + 6, 4000, 4);          // states 4,000 bytes
    t_le(z2, 0xFD2FB528u, 4), z2[4] = 0x60, t_le(z2 + 5, 4500 - 256, 2);                  // 4,500, the short form
    t_le(z3, 0xFD2FB528u, 4), z3[4] = 0, z3[5] = 0x58;                                    // states no size
    memcpy(mc1, "MCPK", 4), t_le(mc1 + 8, 0x32 << 5 | 12, 4);                             // unpacks to 0x32000
    memcpy(mc2, "MCPK", 4), t_le(mc2 + 8, 0x90 << 5 | 12, 4);
    CHECK(restbl_zs_size(z1, 32, 32) == 4000 && restbl_zs_size(z2, 32, 32) == 4500 && restbl_zs_size(z3, 32, 32) == 128 &&
              restbl_zs_size(blob, 32, 32) == 32, "the size a compressed file states");
    const Item game[] = {{"AI/Grow.ainb", blob, 13088}, {"AI/Same.ainb", blob, 4600}, {"AI/Less.ainb", blob, 5600},
                         {"AI/NoEntry.ainb", blob, 100}, {"Model/M.bfres.mc", mc1, 1000}, {"AI/Zs.ainb.zs", z1, 32}};
    const Item mod[] = {{"Model/M.bfres.mc", mc2, 1500}, {"AI/Zs.ainb.zs", z2, 32}, {"AI/Grow.ainb", blob, 13376},
                        {"AI/Same.ainb", blob, 4600}, {"AI/Less.ainb", blob, 5000}, {"AI/NoEntry.ainb", blob, 300},
                        {"New/A.bgyml", blob, 2000}, {NULL, blob, 9000}, {"New/S.bwav", blob, 500}, {"New/M.bfres.mc", mc2, 1500}};
    static const struct { const char *key; uint32_t game, want; } rows[] = {
        {"AI/Grow.ainb", 13512, 13824}, {"AI/Same.ainb", 5000, 5000}, {"AI/Less.ainb", 6000, 6000}, {"AI/NoEntry.ainb", 0, 0},
        {"AI/Zs.ainb", 4400, 4928}, {"New/A.bgyml", 9000, 16384}, {"New/S.bwav", 0, 0},
        // models: the growth of the unpacked size, 0x5e000 * 1.5; a new one its estimate, 0x90000 * 1.5 + 8 KiB
        {"Model/M.bfres", 300000, 877536}, {"New/M.bfres", 0, 892928}};
    size_t gn, mn;
    uint8_t *g = archive(game, 6, &gn), *m = archive(mod, 10, &mn), head[22] = "RESTBL";
    t_le(head + 6, 1, 4), t_le(head + 10, 160, 4);
    Restbl *base = restbl_parse(head, 22), *t = restbl_parse(head, 22);
    for (size_t i = 0; i < 9; i++)
        if (rows[i].game) restbl_raise(base, rows[i].key, rows[i].game), restbl_raise(t, rows[i].key, rows[i].game);
    RestblWants w;
    CHECK(!restbl_pack_wants(base, m, mn, g, gn, &w), "a pack's entries");
    CHECK(restbl_wants_apply(t, &w, note, &noted) == 5 && noted == 5, "five entries rise, each told: %d", noted);
    for (size_t i = 0; i < 9; i++)
        CHECK(entry_of(t, rows[i].key) == rows[i].want, "%s: %u, expected %u", rows[i].key, entry_of(t, rows[i].key), rows[i].want);
    CHECK(!restbl_wants_apply(t, &w, note, &noted) && noted == 5, "a second time nothing rises");
    restbl_wants_free(&w);
    CHECK(!restbl_pack_wants(base, m, mn, NULL, 0, &w) && w.n == 8, "a pack the game lacks: every listed type, %zu", w.n);
    restbl_wants_free(&w);
    CHECK(restbl_pack_wants(base, m, mn - 1, g, gn, &w) < 0 && !w.n && restbl_pack_wants(base, m, mn, g, 40, &w) < 0 && !w.at,
          "a pack or its original cut short");
    // many members: the lists grow
    static Item lots[900];
    static char names[900][24];
    for (int i = 0; i < 900; i++) snprintf(names[i], 24, "Many/%d.ainb", i), lots[i] = (Item){names[i], blob, (size_t)i};
    free(g), g = archive(lots, 900, &gn);
    int ok = !restbl_pack_wants(base, g, gn, NULL, 0, &w) && w.n == 900;
    for (int i = 0; ok && i < 900; i++) ok = !strcmp(w.keys + w.at[i], names[i]) && w.want[i] == restbl_estimate(names[i], (uint64_t)i);
    CHECK(ok, "900 members in their order");
    restbl_wants_free(&w);
    free(g), free(m), restbl_free(base), restbl_free(t);
}

// {Rows: [{Name: ""} x rows]}: 1 + 2 * rows items
static size_t byml_rows(uint8_t *p, int rows) {
    size_t list = 28, values = (list + 4 + (size_t)rows + 3) & ~(size_t)3, row = values + 4 * (size_t)rows;
    memset(p, 0, row + 12 * (size_t)rows);
    memcpy(p, "YB", 2), t_le(p + 2, 7, 2), t_le(p + 12, 16, 4);
    t_le(p + 16, 0xC1 | 1 << 8, 4), p[23] = 0xC0, t_le(p + 24, list, 4), t_le(p + list, 0xC0 | (unsigned)rows << 8, 4);
    for (int i = 0; i < rows; i++, row += 12) {
        p[list + 4 + i] = 0xC1, t_le(p + values + 4 * i, row, 4);
        t_le(p + row, 0xC1 | 1 << 8, 4), t_le(p + row + 4, 1, 4), p[row + 7] = 0xA0;
    }
    return row;
}

static void models_and_lists(void) {
    uint8_t a[256], b[256], h[12] = "MCPK";
    size_t an = byml_rows(a, 3), bn = byml_rows(b, 5);
    CHECK(restbl_byml_nodes(a, an) == 7 && restbl_byml_nodes(b, bn) == 11, "items of a list");
    CHECK(!restbl_byml_nodes((const uint8_t *)"SARC", 4) && !restbl_byml_nodes(a, 20), "no list, or cut short");
    CHECK(restbl_grow_byml("T.bgyml", 7000, 7100, a, an, b, bn) == 12000, "a list that gained rows");
    CHECK(restbl_grow_byml("T.bgyml", 7000, 13000, a, an, b, bn) == 13000 &&
              restbl_grow_byml("T.bgyml", 7000, 7100, b, bn, a, an) == 7100 &&
              restbl_grow_byml("T.ainb", 7000, 7100, a, an, b, bn) == 7100, "nothing to add");
    t_le(h + 8, 0x22ac, 4);
    CHECK(restbl_mc_size(h, 12) == 0x115000 && !restbl_mc_size(h, 11) && !restbl_mc_size((const uint8_t *)"FRES12345678", 12),
          "the size a model states");
    CHECK(restbl_grow_mc("M.bfres", 238544, 9, 212992, 1720320) == restbl_grow("M.bfres", 238544, 212992, 1720320, 0) &&
              restbl_grow_mc("M.bfres", 1, 5000000, 212992, 1720320) == 5000000 && restbl_grow_mc("M.bfres", 1, 9, 5, 0) == 9 &&
              restbl_grow_mc("M.bfres", 0, 9, 0, 4096) == restbl_estimate("M.bfres", 4096), "a model's entry");
}

int main(void) {
    for (uint64_t s = 1; s <= 12; s++) tables(s * 0x9E3779B97F4A7C15ull);
    named_rows(), entries(), archives(), packs(), models_and_lists();
    return t_result("size table and archives");
}
