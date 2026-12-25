// Address ranges in order, to find the memory pool around an address: the replay does that for every buffer a draw
// binds, among the few thousand pools a scene keeps.
//
// Entries are sorted by where they start. reach[i] is the furthest any of entries 0 to i goes, so a search starts at the
// last entry that begins at or below the address and walks back only while some earlier one still reaches far enough;
// pools that overlap or lie inside each other are found all the same. There is no lock: callers hold their own.
#pragma once
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uintptr_t lo, hi;      // the range, hi not included
    uintptr_t base;        // buf, base, gpu: the back end's, carried along
    void *buf;
    uint64_t gpu;
    const void *key;       // whose range it is
} pidx_ent;
typedef struct { pidx_ent *e; uintptr_t *maxhi; int n, cap; } pidx;   // maxhi[i]: the reach described above

// Brings maxhi up to date from entry i on, after entries i and later moved or changed.
static inline void pidx_reach(pidx *x, int i) {
    uintptr_t far = i ? x->maxhi[i - 1] : 0;
    for (; i < x->n; i++) x->maxhi[i] = far = x->e[i].hi > far ? x->e[i].hi : far;
}

// How many entries start at or below addr.
static inline int pidx_upper(const pidx *x, uintptr_t addr) {
    const pidx_ent *from = x->e;
    for (int left = x->n; left > 0;) {           // the answer lies in [from, from + left]
        int half = (left + 1) / 2;
        if (from[half - 1].lo <= addr) from += half, left -= half;
        else left = half - 1;
    }
    return (int)(from - x->e);
}

// Adds a copy of *v behind the entries that start where it does; 0 without memory, and nothing changed.
static inline int pidx_insert(pidx *x, const pidx_ent *v) {
    if (x->n == x->cap) {
        int cap = x->cap ? 2 * x->cap : 64;
        pidx_ent *e = realloc(x->e, sizeof *e * (size_t)cap);
        if (e) x->e = e;
        uintptr_t *m = realloc(x->maxhi, sizeof *m * (size_t)cap);
        if (m) x->maxhi = m;
        if (!e || !m) return 0;
        x->cap = cap;
    }
    int at = pidx_upper(x, v->lo);
    memmove(&x->e[at + 1], &x->e[at], sizeof *x->e * (size_t)(x->n++ - at));
    x->e[at] = *v;
    pidx_reach(x, at);
    return 1;
}

// Takes out key's entry, into *out unless that is NULL; 0 when key has none.
static inline int pidx_remove(pidx *x, const void *key, pidx_ent *out) {
    int at = 0;
    while (at < x->n && x->e[at].key != key) at++;
    if (at == x->n) return 0;
    if (out) *out = x->e[at];
    memmove(&x->e[at], &x->e[at + 1], sizeof *x->e * (size_t)(--x->n - at));
    pidx_reach(x, at);
    return 1;
}

// The entry that holds [addr, addr + len], the one starting last where several do, or NULL. An empty range at the very
// end of an entry still counts as inside it.
static inline const pidx_ent *pidx_find(const pidx *x, uintptr_t addr, uint64_t len) {
    uintptr_t end;
    if (__builtin_add_overflow(addr, (uintptr_t)len, &end)) return NULL;
    for (int i = pidx_upper(x, addr); i-- > 0 && x->maxhi[i] >= end;)
        if (x->e[i].hi >= end) return &x->e[i];
    return NULL;
}
