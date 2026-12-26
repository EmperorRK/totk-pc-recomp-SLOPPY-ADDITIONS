#include "vk_landing.h"
#include <stdlib.h>
#include <string.h>
#include "host.h"
#include "platform/platform.h"

// One list per submission, so a finished one goes as a whole. A list is in order of `lo`, and `reach` is the largest `hi`
// up to and including the entry: a search goes back from the last entry that begins before the range's end and stops where
// nothing reaches into the range any more.
//
// The replay notes the same range draw after draw; the same range in the same part is one entry. A submission with more
// than MOST of them gets neighbours joined. A joined entry claims more bytes and more parts than were written, so
// somebody may wait for longer than needed, never for less.
enum { MOST = 2048 };

typedef struct {
    uint64_t lo, hi, reach;
    uint64_t first, last;       // parts, one number unless joined: the first known one, and the last, 0 when one is unknown
    int plain;
} Write;

typedef struct {
    uint64_t value;
    Write *w;
    int n, cap, recent;         // recent: the entry of the last put
} Value;

static PlatMutex lock = PLAT_MUTEX_INIT;    // everything below
static Value *values;                       // in order; behind the first nvalues, lists to use again
static int nvalues, cvalues;
static int total, peak;
static uint64_t njoined;

static void *more(void *p, int *cap, size_t size) {
    *cap = *cap ? *cap * 2 : 16;
    p = realloc(p, (size_t)*cap * size);
    if (!p) rt_fatal("vk: out of memory for the GPU's writes");
    return p;
}

static void forget(uint64_t done) {
    int k = 0;
    while (k < nvalues && values[k].value <= done) total -= values[k++].n;
    if (!k) return;
    for (int i = k; i < nvalues; i++) {     // the emptied ones change places with those that stay
        Value v = values[i - k];
        values[i - k] = values[i], values[i] = v;
    }
    nvalues -= k;
}

static Value *list_of(uint64_t value) {
    int i = nvalues;
    while (i > 0 && values[i - 1].value > value) i--;
    if (i > 0 && values[i - 1].value == value) return &values[i - 1];
    if (nvalues == cvalues) {
        int old = cvalues;
        values = more(values, &cvalues, sizeof *values);
        memset(values + old, 0, (size_t)(cvalues - old) * sizeof *values);
    }
    Value v = values[nvalues];
    memmove(values + i + 1, values + i, (size_t)(nvalues - i) * sizeof *values);
    v.value = value, v.n = v.recent = 0;
    values[i] = v;
    nvalues++;
    return &values[i];
}

// The number of entries that begin before `at`.
static int before(const Value *v, uint64_t at) {
    int lo = 0, hi = v->n;
    while (lo < hi) {
        int m = (lo + hi) / 2;
        if (v->w[m].lo < at) lo = m + 1;
        else hi = m;
    }
    return lo;
}

static void fix_reach(Value *v, int i) {
    uint64_t reach = i ? v->w[i - 1].reach : 0;
    for (; i < v->n; i++) {
        if (v->w[i].hi > reach) reach = v->w[i].hi;
        v->w[i].reach = reach;
    }
}

static void join_neighbours(Value *v) {     // n is MOST, an even number
    for (int i = 0; i < v->n; i += 2) {
        const Write *a = &v->w[i], *b = a + 1;
        Write w = {.lo = a->lo, .hi = a->hi > b->hi ? a->hi : b->hi, .plain = a->plain | b->plain};
        w.first = !b->first || (a->first && a->first < b->first) ? a->first : b->first;
        w.last = !a->last || !b->last ? 0 : a->last > b->last ? a->last : b->last;
        v->w[i / 2] = w;
    }
    v->n /= 2, total -= v->n, v->recent = 0;
    fix_reach(v, 0);
    njoined++;
}

static int again(Write *w, uint64_t lo, uint64_t hi, uint64_t part, int plain) {
    if (w->lo != lo || w->hi != hi || w->last != part || w->first != part) return 0;
    w->plain |= plain;
    return 1;
}

void land_put(uint64_t lo, uint64_t hi, uint64_t value, uint64_t part, int plain) {
    if (hi <= lo) return;
    plat_mutex_lock(&lock);
    Value *v = list_of(value);
    int i = v->recent;
    if (i < v->n && again(&v->w[i], lo, hi, part, plain)) goto out;
    for (i = before(v, lo); i < v->n && v->w[i].lo == lo; i++)
        if (again(&v->w[i], lo, hi, part, plain)) { v->recent = i; goto out; }
    if (v->n == MOST) join_neighbours(v), i = before(v, lo);
    if (v->n == v->cap) v->w = more(v->w, &v->cap, sizeof *v->w);
    memmove(v->w + i + 1, v->w + i, (size_t)(v->n - i) * sizeof *v->w);
    v->w[i] = (Write){.lo = lo, .hi = hi, .first = part, .last = part, .plain = plain};
    v->n++, v->recent = i;
    fix_reach(v, i);
    if (++total > peak) peak = total;
out:
    plat_mutex_unlock(&lock);
}

// The entry before i that overlaps [lo, hi), -1 when there is none.
static int next_over(const Value *v, int i, uint64_t lo) {
    while (--i >= 0 && v->w[i].reach > lo)
        if (v->w[i].hi > lo) return i;
    return -1;
}

Landing land_newest(uint64_t lo, uint64_t hi, uint64_t done, uint64_t below) {
    Landing l = {0};
    if (hi <= lo) return l;
    plat_mutex_lock(&lock);
    forget(done);
    for (int k = nvalues - 1; k >= 0 && !l.older; k--) {
        const Value *v = &values[k];
        if (v->value >= below) continue;
        int unknown = 0, i = next_over(v, before(v, hi), lo);
        if (i < 0) continue;
        if (l.value) { l.older = 1; break; }
        l.value = v->value;
        for (; i >= 0; i = next_over(v, i, lo)) {
            unknown |= !v->w[i].last, l.plain |= v->w[i].plain;
            if (v->w[i].last > l.part) l.part = v->w[i].last;
        }
        if (unknown) l.part = 0;
    }
    plat_mutex_unlock(&lock);
    return l;
}

uint64_t land_part_before(uint64_t lo, uint64_t hi, uint64_t value, uint64_t part) {
    uint64_t last = 0;
    if (hi <= lo || !part) return 0;
    plat_mutex_lock(&lock);
    for (int k = nvalues - 1; k >= 0 && values[k].value >= value; k--) {
        const Value *v = &values[k];
        if (v->value > value) continue;
        for (int i = before(v, hi); (i = next_over(v, i, lo)) >= 0;) {
            const Write *w = &v->w[i];
            // Joined over `part`: any part before it can be the one
            uint64_t p = !w->first || w->first >= part ? 0 : w->last && w->last < part ? w->last : part - 1;
            if (p > last) last = p;
        }
    }
    plat_mutex_unlock(&lock);
    return last;
}

enum { READS = 64, READ_AGE = 64 };
static struct { uint64_t addr, size, at; } reads[READS];    // lock; size 0: free

int land_read_known(uint64_t addr, uint64_t size, uint64_t now) {
    int known = 0;
    plat_mutex_lock(&lock);
    for (int i = 0; i < READS && !known; i++)
        known = size && reads[i].addr == addr && reads[i].size == size && reads[i].at + READ_AGE >= now;
    plat_mutex_unlock(&lock);
    return known;
}

void land_read_note(uint64_t addr, uint64_t size, uint64_t now) {
    int at = 0;
    if (!size) return;
    plat_mutex_lock(&lock);
    for (int i = 0; i < READS; i++) {
        if (reads[i].addr == addr && reads[i].size == size) { at = i; break; }
        if (reads[i].at < reads[at].at) at = i;
    }
    reads[at].addr = addr, reads[at].size = size, reads[at].at = now;
    plat_mutex_unlock(&lock);
}

void land_stats(int *most, uint64_t *joined) {
    plat_mutex_lock(&lock);
    *most = peak, *joined = njoined;
    plat_mutex_unlock(&lock);
}

void land_reset(void) {
    plat_mutex_lock(&lock);
    for (int i = 0; i < cvalues; i++) free(values[i].w);
    free(values);
    values = NULL, nvalues = cvalues = total = peak = 0, njoined = 0;
    memset(reads, 0, sizeof reads);
    plat_mutex_unlock(&lock);
}
