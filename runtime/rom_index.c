// The names of the RomFS (rom_index.h). The index file, written by tools/romfs_index.py, little-endian:
//
//   +0   "TOTKRFS1"   u64 number of files n, u64 offset of the names (24 + 24 n)
//   +24  n rows, sorted by path: u64 offset in the image, u64 size, u32 path (from the names), u32 its length with the NUL
//   then the paths
#include "rom_index.h"

#include <stdlib.h>
#include <string.h>

enum { HEAD = 24, ROW = 24, ROW_SIZE = 8, ROW_PATH = 16, ROW_LEN = 20, FILES_MAX = 1000000 };

static uint32_t u32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint64_t u64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }

const char *rom_index_open(RomIndex *x, const uint8_t *bytes, size_t size, uint64_t image_size) {
    *x = (RomIndex){0};
    if (size < HEAD || memcmp(bytes, "TOTKRFS1", 8)) return "index format";
    uint64_t n = u64(bytes + 8), names = u64(bytes + 16);
    if (n > FILES_MAX || names != HEAD + n * ROW || names > size) return "index layout";
    const char *last = NULL;
    for (uint64_t i = 0; i < n; i++) {
        const uint8_t *row = bytes + HEAD + i * ROW;
        uint64_t offset = u64(row), bytes_n = u64(row + ROW_SIZE), path = u32(row + ROW_PATH), len = u32(row + ROW_LEN);
        if (offset > image_size || bytes_n > image_size - offset) return "file bounds";
        if (len < 2 || path + len > size - names) return "name bounds";
        const char *s = (const char *)bytes + names + path;
        if (memchr(s, 0, len) != s + len - 1) return "name length";
        if (last && strcmp(last, s) >= 0) return "sorted paths";
        last = s;
    }
    *x = (RomIndex){.rows = bytes + HEAD, .names = (const char *)bytes + names, .n = n};
    return NULL;
}

// ---- the paths by number
static const char *path_of(const RomIndex *x, uint64_t i) {
    return i < x->n ? x->names + u32(x->rows + i * ROW + ROW_PATH) : x->added[i - x->n];
}

RomFile rom_file(const RomIndex *x, uint64_t i) {
    const uint8_t *row = x->rows + i * ROW;
    return i < x->n ? (RomFile){path_of(x, i), u64(row), u64(row + ROW_SIZE)} : (RomFile){path_of(x, i), 0, 0};
}

// The game's files and the added ones are two sorted runs of numbers.
typedef struct { uint64_t at, end; } Run;
static Run game_run(const RomIndex *x) { return (Run){0, x->n}; }
static Run added_run(const RomIndex *x) { return (Run){x->n, x->n + x->nadded}; }

// The part of r whose paths start with the first len bytes of prefix.
static Run starting_with(const RomIndex *x, Run r, const char *prefix, size_t len) {
    uint64_t lo = r.at, hi = r.end;
    while (lo < hi) {
        uint64_t mid = lo + (hi - lo) / 2;
        if (strncmp(path_of(x, mid), prefix, len) < 0) lo = mid + 1;
        else hi = mid;
    }
    Run part = {lo, lo};
    // the end is near for a file or a small folder: double the step first, then halve the last one
    uint64_t step = 1;
    while (part.end + step <= r.end && !strncmp(path_of(x, part.end + step - 1), prefix, len)) part.end += step, step *= 2;
    for (; step; step /= 2)
        if (part.end + step <= r.end && !strncmp(path_of(x, part.end + step - 1), prefix, len)) part.end += step;
    return part;
}

static uint64_t find_in(const RomIndex *x, Run r, const char *path) {
    while (r.at < r.end) {
        uint64_t mid = r.at + (r.end - r.at) / 2;
        int c = strcmp(path_of(x, mid), path);
        if (!c) return mid;
        if (c < 0) r.at = mid + 1;
        else r.end = mid;
    }
    return ROM_NONE;
}

uint64_t rom_find(const RomIndex *x, const char *path) { return find_in(x, game_run(x), path); }

uint64_t rom_find_all(const RomIndex *x, const char *path) {
    uint64_t i = rom_find(x, path);
    return i != ROM_NONE ? i : find_in(x, added_run(x), path);
}

uint64_t rom_match(const RomIndex *x, const char *prefix, const char *suffix, uint64_t from) {
    Run r = starting_with(x, game_run(x), prefix, strlen(prefix));
    size_t tail = strlen(suffix);
    for (uint64_t i = r.at > from ? r.at : from; i < r.end; i++) {
        const char *s = path_of(x, i);
        size_t len = strlen(s);
        if (len >= tail && !memcmp(s + len - tail, suffix, tail)) return i;
    }
    return ROM_NONE;
}

static int by_path(const void *a, const void *b) { return strcmp(*(const char *const *)a, *(const char *const *)b); }

int rom_index_add(RomIndex *x, const char *const *paths, size_t n) {
    if (!n) return 1;
    const char **copy = malloc(n * sizeof *copy);
    if (!copy) return 0;
    memcpy(copy, paths, n * sizeof *copy);
    qsort(copy, n, sizeof *copy, by_path);
    x->added = copy, x->nadded = n;
    return 1;
}

// ---- without regard to case: a hash table of row + 1, open addressing, filled in row order so that the first of two
// paths that differ in case only is met first
static unsigned char low(char c) { return (unsigned char)(c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c); }

static uint32_t fold_hash(const char *s) {
    uint64_t h = 0;
    for (; *s; s++) h = (h + low(*s)) * 0x9E3779B97F4A7C15u, h ^= h >> 32;
    return (uint32_t)h;
}

static int fold_equal(const char *a, const char *b) {
    while (*a && low(*a) == low(*b)) a++, b++;
    return low(*a) == low(*b);
}

uint64_t rom_find_any_case(RomIndex *x, const char *path) {
    uint64_t exact = rom_find(x, path);
    if (exact != ROM_NONE) return exact;
    if (!x->folded) {
        uint32_t cap = 16;
        while (cap < x->n * 2) cap *= 2;
        x->folded = calloc(cap, sizeof *x->folded);
        if (!x->folded) return ROM_NONE;
        x->mask = cap - 1;
        for (uint64_t i = 0; i < x->n; i++) {
            uint32_t s = fold_hash(path_of(x, i)) & x->mask;
            while (x->folded[s]) s = (s + 1) & x->mask;
            x->folded[s] = (uint32_t)i + 1;
        }
    }
    for (uint32_t s = fold_hash(path) & x->mask; x->folded[s]; s = (s + 1) & x->mask)
        if (fold_equal(path_of(x, x->folded[s] - 1), path)) return x->folded[s] - 1;
    return ROM_NONE;
}

void rom_fold_done(RomIndex *x) {
    free(x->folded);
    x->folded = NULL, x->mask = 0;
}

// ---- folders
// The part of r below the folder. *len: the length of what its paths start with, the folder and a '/'.
static Run below(const RomIndex *x, Run r, const char *folder, size_t *len) {
    size_t n = strlen(folder);
    *len = n ? n + 1 : 0;
    if (!n) return r;
    r = starting_with(x, r, folder, n);          // "a" also finds "a.txt" and "ab/c"
    uint64_t lo = r.at, hi = r.end;              // among those, "a/..." is one run: the bytes after "a" are sorted
    while (lo < hi) {
        uint64_t mid = lo + (hi - lo) / 2;
        if ((unsigned char)path_of(x, mid)[n] < '/') lo = mid + 1;
        else hi = mid;
    }
    r.at = lo, hi = r.end;
    while (lo < hi) {
        uint64_t mid = lo + (hi - lo) / 2;
        if ((unsigned char)path_of(x, mid)[n] <= '/') lo = mid + 1;
        else hi = mid;
    }
    r.end = lo;
    return r;
}

int rom_folder(const RomIndex *x, const char *folder) {
    size_t len;
    if (!*folder) return 1;
    Run g = below(x, game_run(x), folder, &len), a = below(x, added_run(x), folder, &len);
    return g.at < g.end || a.at < a.end;
}

typedef struct { const char *name; size_t len; uint64_t i; } Child;
typedef struct { Child *c; size_t n, cap; } Children;

static int child_add(Children *l, Child c) {
    if (l->n == l->cap) {
        size_t cap = l->cap ? l->cap * 2 : 64;
        Child *more = realloc(l->c, cap * sizeof *more);
        if (!more) return 0;
        l->c = more, l->cap = cap;
    }
    l->c[l->n++] = c;
    return 1;
}

static int same_name(const Child *a, const Child *b) { return a->len == b->len && !memcmp(a->name, b->name, a->len); }

static int folders_by_name(const void *a, const void *b) {
    const Child *x = a, *y = b;
    if ((x->i == ROM_NONE) != (y->i == ROM_NONE)) return x->i == ROM_NONE ? -1 : 1;
    int c = memcmp(x->name, y->name, x->len < y->len ? x->len : y->len);
    return c ? c : (x->len > y->len) - (x->len < y->len);
}

int rom_list(const RomIndex *x, const char *folder, int (*each)(const char *name, uint64_t i, void *ctx), void *ctx) {
    Children l = {0};
    size_t len, longest = 0;
    Run runs[2] = {below(x, game_run(x), folder, &len), below(x, added_run(x), folder, &len)};
    if (*folder && runs[0].at == runs[0].end && runs[1].at == runs[1].end) return 0;
    int ok = 1;
    for (int k = 0; k < 2; k++)
        for (Run r = runs[k]; ok && r.at < r.end;) {
            const char *path = path_of(x, r.at), *name = path + len, *slash = strchr(name, '/');
            Child c = {name, slash ? (size_t)(slash - name) : strlen(name), slash ? ROM_NONE : r.at};
            if (c.len > longest) longest = c.len;
            ok = child_add(&l, c);
            // everything in a folder below this one is one child: go on after it
            r.at = slash ? starting_with(x, r, path, (size_t)(slash - path) + 1).end : r.at + 1;
        }
    char *name = ok ? malloc(longest + 1) : NULL;
    if (name) {
        if (l.n) qsort(l.c, l.n, sizeof *l.c, folders_by_name);
        for (size_t k = 0, go = 1; k < l.n && go; k++) {
            const Child *c = &l.c[k];
            if (k && c->i == ROM_NONE && same_name(c, c - 1)) continue;   // the game and a mod have files in it
            memcpy(name, c->name, c->len), name[c->len] = 0;
            go = (size_t)each(name, c->i, ctx);
        }
    }
    free(l.c);
    free(name);
    return name ? 1 : -1;
}
