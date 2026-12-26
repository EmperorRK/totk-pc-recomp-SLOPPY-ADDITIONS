// The list of served files (overlay.h).
#include "overlay.h"

#include <stdlib.h>
#include <string.h>

#include "host.h"

static void *have(void *p) {
    if (!p) rt_fatal("RomFS: no memory for the list of mod files");
    return p;
}
static const char *copy(const char *s) { return have(strdup(s)); }
static void drop(Overlay *o) { free((char *)o->name), free((char *)o->path); }

static void room(OverlayList *l, size_t more) {
    if (l->n + more <= l->cap) return;
    l->cap = l->n + more > 2 * l->cap ? l->n + more + 15 : 2 * l->cap;
    l->at = have(realloc(l->at, l->cap * sizeof *l->at));
}

void overlay_add(OverlayList *l, const Overlay *o) {
    Overlay mine = *o;
    mine.name = copy(o->name), mine.path = copy(o->path);
    room(l, 1);
    l->at[l->n++] = mine;
}

void overlay_join(OverlayList *l, OverlayList *more) {
    room(l, more->n);
    if (more->n) memcpy(l->at + l->n, more->at, more->n * sizeof *l->at);
    l->n += more->n;
    free(more->at);
    *more = (OverlayList){0};
}

void overlay_filter(OverlayList *l, int (*keep)(const Overlay *o, void *ctx), void *ctx) {
    size_t kept = 0;
    for (size_t k = 0; k < l->n; k++) {
        if (keep(&l->at[k], ctx)) l->at[kept++] = l->at[k];
        else drop(&l->at[k]);
    }
    l->n = kept;
}

void overlay_free(OverlayList *l) {
    for (size_t k = 0; k < l->n; k++) drop(&l->at[k]);
    free(l->at);
    *l = (OverlayList){0};
}

// ---- order: by path, the game's files by number and the added ones after them by name; then the strongest first
static int cmp(uint64_t a, uint64_t b) { return (a > b) - (a < b); }

static int by_path(uint64_t file, const char *name, const Overlay *o) {
    int c = cmp(file, o->file);
    return c || file != ROM_NONE ? c : strcmp(name, o->name);
}

static int strength(const Overlay *a, const Overlay *b) {
    int c = cmp((uint64_t)a->from, (uint64_t)b->from);
    if (!c) c = (a->mod < b->mod) - (a->mod > b->mod);   // the higher mod has the lower place
    return c ? c : (a->part > b->part) - (a->part < b->part);
}

int overlay_beats(const Overlay *a, const Overlay *b) { return strength(a, b) > 0; }

static int order(const void *a, const void *b) {
    const Overlay *x = a, *y = b;
    int c = by_path(x->file, x->name, y);
    if (!c) c = strength(y, x);
    return c ? c : strcmp(x->path, y->path);   // one mod with two spellings of a path: always the same one
}

void overlay_contest(OverlayList *l, void (*beaten)(const Overlay *o, const Overlay *by)) {
    if (!l->n) return;
    qsort(l->at, l->n, sizeof *l->at, order);
    size_t kept = 0;
    for (size_t k = 1; k < l->n; k++) {
        Overlay *o = &l->at[k], *best = &l->at[kept];
        if (by_path(o->file, o->name, best)) {
            l->at[++kept] = *o;
        } else {
            beaten(o, best);
            drop(o);
        }
    }
    l->n = kept + 1;
}

// The first place whose path is not before the wanted one.
static size_t place(const OverlayList *l, uint64_t file, const char *name) {
    size_t lo = 0, hi = l->n;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (by_path(file, name, &l->at[mid]) > 0) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

Overlay *overlay_find(const OverlayList *l, uint64_t file, const char *name) {
    size_t k = place(l, file, name);
    return k < l->n && !by_path(file, name, &l->at[k]) ? &l->at[k] : NULL;
}

Overlay *overlay_serve(OverlayList *l, uint64_t file, const char *name, const char *path, const PlatFileId *id) {
    Overlay *o = overlay_find(l, file, name);
    const char *mine = copy(path);
    if (o) {
        free((char *)o->path);
    } else {
        size_t k = place(l, file, name);
        const char *called = copy(name);
        room(l, 1);
        o = &l->at[k];
        memmove(o + 1, o, (l->n++ - k) * sizeof *o);
        *o = (Overlay){.file = file, .name = called, .from = FROM_PORT, .mod = -1};
    }
    o->path = mine, o->id = *id, o->listed = 0;
    return o;
}

size_t overlay_number(OverlayList *l, RomIndex *x) {
    size_t first = l->n;
    while (first && l->at[first - 1].file == ROM_NONE) first--;
    size_t n = l->n - first;
    const char **names = have(malloc((n + 1) * sizeof *names));
    for (size_t k = 0; k < n; k++) names[k] = l->at[first + k].name;
    if (!rom_index_add(x, names, n)) have(NULL);
    free(names);
    for (size_t k = 0; k < n; k++) l->at[first + k].file = x->n + k;   // both by name
    return n;
}
