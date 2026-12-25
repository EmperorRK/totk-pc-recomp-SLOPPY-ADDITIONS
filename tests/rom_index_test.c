// The RomFS's names (runtime/rom_index.c) against a list searched from the front, on random trees made here. No game files.
#include "rom_index.h"

#include "files_test.h"

enum { MOST = 3000 };
typedef struct { char *game[MOST], *added[MOST]; int n, na; uint8_t *file; size_t size; RomIndex x; } Tree;

static int by_path(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }
static int has(char **l, int n, const char *p) {
    for (int i = 0; i < n; i++) if (!strcmp(l[i], p)) return i;
    return -1;
}

// Up to four parts of one or two letters that sort on both sides of '/', in both cases; a name is not also a folder.
static char *random_path(uint64_t *s) {
    static const char letters[] = "aAzZ-.0b\xc3";
    char p[32], *w = p;
    for (int parts = 1 + (int)(t_rand(s) % 4); parts--;) {
        *w++ = letters[t_rand(s) % 9];
        if (t_rand(s) % 2) *w++ = letters[t_rand(s) % 9];
        *w++ = parts ? '/' : 'f';
        if (!parts && t_rand(s) % 2) *w++ = 'F';
    }
    *w = 0;
    return strdup(p);
}

static uint8_t *file_of(char **l, int n, size_t *size) {
    size_t names = 24 + 24 * (size_t)n, bytes = names;
    for (int i = 0; i < n; i++) bytes += strlen(l[i]) + 1;
    uint8_t *f = malloc(bytes), *row = f + 24;
    memcpy(f, "TOTKRFS1", 8), t_le(t_le(f + 8, (uint64_t)n, 8), names, 8);
    for (size_t i = 0, at = 0; i < (size_t)n; i++) {
        size_t len = strlen(l[i]) + 1;
        row = t_le(t_le(t_le(t_le(row, i * 7, 8), i % 5, 8), at, 4), len, 4);
        memcpy(f + names + at, l[i], len), at += len;
    }
    *size = bytes;
    return f;
}

static void tree_make(Tree *t, uint64_t seed, int n, int na) {
    memset(t, 0, sizeof *t);
    while (t->n < n) {
        char *p = random_path(&seed);
        if (has(t->game, t->n, p) >= 0) free(p), n--;
        else t->game[t->n++] = p;
    }
    while (t->na < na) {
        char *p = random_path(&seed);
        if (has(t->game, t->n, p) >= 0 || has(t->added, t->na, p) >= 0) free(p), na--;
        else t->added[t->na++] = p;
    }
    qsort(t->game, (size_t)t->n, sizeof *t->game, by_path);
    t->file = file_of(t->game, t->n, &t->size);
    const char *bad = rom_index_open(&t->x, t->file, t->size, 7 * MOST + 5);
    CHECK(!bad && t->x.n == (uint64_t)t->n, "a good index: %s", bad ? bad : "");
    CHECK(rom_index_add(&t->x, (const char *const *)t->added, (size_t)t->na), "added files");   // not sorted yet
    qsort(t->added, (size_t)t->na, sizeof *t->added, by_path);
}

// ---- the model of a listing: folders first, both kinds by name, each once
typedef struct { char name[32]; int file; uint64_t i; } Seen;
typedef struct { Seen s[MOST * 2]; int n, stop; } List;
static int seen_order(const void *a, const void *b) {
    const Seen *x = a, *y = b;
    return x->file != y->file ? x->file - y->file : strcmp(x->name, y->name);
}
static void model_list(const Tree *t, const char *folder, List *l) {
    char pre[40];
    int len = snprintf(pre, sizeof pre, *folder ? "%s/" : "%s", folder);
    l->n = 0;
    for (int k = 0; k < t->n + t->na; k++) {
        const char *p = k < t->n ? t->game[k] : t->added[k - t->n];
        if (strncmp(p, pre, (size_t)len)) continue;
        Seen s = {.file = !strchr(p + len, '/'), .i = (uint64_t)k};
        snprintf(s.name, sizeof s.name, "%.*s", (int)strcspn(p + len, "/"), p + len);
        if (!s.file) s.i = ROM_NONE;
        int have = 0;
        for (int j = 0; j < l->n && !have; j++) have = !seen_order(&l->s[j], &s);
        if (!have) l->s[l->n++] = s;
    }
    qsort(l->s, (size_t)l->n, sizeof *l->s, seen_order);
}
static int see(const char *name, uint64_t i, void *ctx) {
    List *l = ctx;
    snprintf(l->s[l->n].name, 32, "%s", name);
    l->s[l->n].file = i != ROM_NONE, l->s[l->n].i = i;
    return ++l->n != l->stop;
}

static void check_folder(const Tree *t, const char *folder) {
    static List want, got;
    model_list(t, folder, &want);
    got.n = 0, got.stop = -1;
    int there = want.n || !*folder;
    CHECK(rom_folder(&t->x, folder) == there, "folder %s", folder);
    CHECK(rom_list(&t->x, folder, see, &got) == there && got.n == want.n, "%s: %d names, not %d", folder, got.n, want.n);
    for (int i = 0; i < want.n && got.n == want.n; i++)
        CHECK(!seen_order(&want.s[i], &got.s[i]) && want.s[i].i == got.s[i].i, "%s: name %d is %s, not %s", folder, i,
              got.s[i].name, want.s[i].name);
    if (want.n > 1) {
        got.n = 0, got.stop = 1 + want.n / 2;
        CHECK(rom_list(&t->x, folder, see, &got) == 1 && got.n == got.stop, "%s: a listing stopped early", folder);
    }
}

static void trees(uint64_t seed, int n, int na) {
    static Tree t;
    tree_make(&t, seed, n, na);
    for (int i = 0; i < t.n + t.na; i++) {
        const char *p = i < t.n ? t.game[i] : t.added[i - t.n];
        RomFile f = rom_file(&t.x, (uint64_t)i);
        CHECK(!strcmp(f.name, p) && f.offset == (i < t.n ? (uint64_t)i * 7 : 0) && f.size == (i < t.n ? (uint64_t)i % 5 : 0),
              "file %d", i);
        CHECK(rom_find_all(&t.x, p) == (uint64_t)i && rom_find(&t.x, p) == (i < t.n ? (uint64_t)i : ROM_NONE), "find %s", p);
        if (i % 7) continue;
        char folder[32];
        snprintf(folder, sizeof folder, "%s", p);
        for (char *slash; (slash = strrchr(folder, '/'));) *slash = 0, check_folder(&t, folder);
    }
    check_folder(&t, "");
    uint64_t s = seed ^ 99;
    for (int k = 0; k < 2000; k++) {   // paths that may or may not be there, in any case
        char *p = random_path(&s);
        int exact = has(t.game, t.n, p), any = exact;
        for (int i = 0; i < t.n && any < 0; i++) {
            const char *a = t.game[i], *b = p;
            while (*a && (*a == *b || ((*a ^ *b) == 32 && ((*a | 32) >= 'a' && (*a | 32) <= 'z')))) a++, b++;
            if (!*a && !*b) any = i;
        }
        CHECK(rom_find(&t.x, p) == (exact < 0 ? ROM_NONE : (uint64_t)exact), "find %s", p);
        CHECK(rom_find_any_case(&t.x, p) == (any < 0 ? ROM_NONE : (uint64_t)any), "find %s in any case", p);
        if (k == 1000) rom_fold_done(&t.x);
        if (k % 20 == 0) {
            check_folder(&t, p);   // a file is no folder
            char *slash = strrchr(p, '/');
            if (slash) *slash = 0, check_folder(&t, p);
        }
        char pre[3] = {p[0], k % 2 ? p[1] : 0, 0};
        uint64_t from = t_rand(&s) % (uint64_t)(t.n + 1), want = ROM_NONE;
        for (uint64_t i = from; i < (uint64_t)t.n && want == ROM_NONE; i++) {
            size_t len = strlen(t.game[i]);
            if (!strncmp(t.game[i], pre, strlen(pre)) && len > 1 && !strcmp(t.game[i] + len - 2, "fF")) want = i;
        }
        CHECK(rom_match(&t.x, pre, "fF", from) == want, "the first %s*fF from %llu", pre, (unsigned long long)from);
        free(p);
    }
    rom_fold_done(&t.x);
    for (int i = 0; i < t.n; i++) free(t.game[i]);
    for (int i = 0; i < t.na; i++) free(t.added[i]);
    free(t.x.added), free(t.file);
}

static int name_length(const char *name, uint64_t i, void *ctx) { return (void)i, *(size_t *)ctx = strlen(name), 1; }

static void bad_files(void) {
    char *l[] = {"a", "a/b", "c"};
    size_t n;
    uint8_t *f = file_of(l, 3, &n);
    RomIndex x;
    CHECK(!rom_index_open(&x, f, n, 100) && x.n == 3, "a good one");
    CHECK(!rom_match(&x, "a", "a", 0) && rom_match(&x, "c", "a/c", 0) == ROM_NONE, "a suffix as long as the path");
    for (size_t cut = 0; cut < n; cut++) {   // cut anywhere: refused, and nothing outside the buffer is read
        uint8_t *part = malloc(cut ? cut : 1);
        memcpy(part, f, cut);
        CHECK(rom_index_open(&x, part, cut, 100) && !x.n, "cut to %zu bytes", cut);
        free(part);
    }
    static const struct { int at, bytes; uint64_t v; const char *why; } bad[] = {
        {0, 1, 'X', "index format"}, {8, 8, 1ull << 60, "index layout"}, {8, 8, 2, "index layout"}, {16, 8, 95, "index layout"},
        {24 + 48, 8, 101, "file bounds"}, {24 + 48 + 8, 8, 87, "file bounds"}, {24 + 48 + 8, 8, ~0ull, "file bounds"},
        {24 + 20, 4, 1, "name bounds"}, {24 + 48 + 16, 4, 7, "name bounds"}, {24 + 48 + 16, 4, ~0u, "name bounds"},
        {24 + 20, 4, 3, "name length"}, {24 + 24 + 20, 4, 3, "name length"}, {24 + 24 + 16, 8, 2ull << 32, "sorted paths"},
        {24 + 72 + 6, 1, 'A', "sorted paths"}};
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        uint8_t was[8];
        memcpy(was, f + bad[i].at, 8);
        t_le(f + bad[i].at, bad[i].v, bad[i].bytes);
        const char *why = rom_index_open(&x, f, n, 100);
        CHECK(why && !strcmp(why, bad[i].why) && !x.n, "fault %zu: %s, not %s", i, why ? why : "taken", bad[i].why);
        memcpy(f + bad[i].at, was, 8);
    }
    // 24 times this count is a multiple of 2^64, so the rows seem to take no room
    uint8_t head[24];
    memcpy(head, "TOTKRFS1", 8), t_le(t_le(head + 8, 1ull << 61, 8), 24, 8);
    const char *why = rom_index_open(&x, head, 24, 100);
    CHECK(why && !strcmp(why, "index layout"), "a count of files that wraps around: %s", why ? why : "taken");
    CHECK(!rom_index_open(&x, f, n, 16) && rom_index_open(&x, f, n, 15), "a file up to the image's last byte");
    free(f);
    // a name of any length
    enum { LONG = 1 << 20 };
    char *big = malloc(LONG + 3);
    memset(big, 'n', LONG), strcpy(big + LONG, "/f");
    f = file_of(&big, 1, &n);
    size_t len = 0;
    CHECK(!rom_index_open(&x, f, n, 100) && rom_list(&x, "", name_length, &len) == 1 && len == LONG, "a long name: %zu", len);
    free(big), free(f);
    f = file_of(l, 0, &n);
    CHECK(!rom_index_open(&x, f, n, 0) && rom_find_all(&x, "a") == ROM_NONE && rom_find_any_case(&x, "a") == ROM_NONE &&
              rom_folder(&x, "") && !rom_folder(&x, "a"), "no files at all");
    rom_fold_done(&x);
    free(f);
}

int main(void) {
    static const int sizes[][2] = {{1, 0}, {3, 3}, {40, 0}, {40, 40}, {300, 30}, {900, 200}};
    for (uint64_t k = 0; k < 18; k++) trees((k + 1) * 0x9E3779B97F4A7C15ull, sizes[k % 6][0], sizes[k % 6][1]);
    bad_files();
    return t_result("names of the RomFS");
}
