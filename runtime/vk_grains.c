#include "vk_grains.h"

#include <stdlib.h>
#include <string.h>

#include "host.h"

#define LAST(bit) (~0ull >> (63 - (bit)))       // bits 0 to bit
#define LIMIT (1ull << 39)

static void *more(void *p, int *room, size_t size) {
    p = realloc(p, size * (size_t)(*room = *room ? *room * 2 : 64));
    if (!p) rt_fatal("vk: out of memory for the copies of uniform blocks");
    return p;
}

void gr_clear(Grains *g) {
    for (int i = 0; i < g->n; i++) {
        GrBlock *b = &g->b[i];
        g->at[b->number] = 0;
        for (uint64_t u = b->used; u; u &= u - 1) b->w[__builtin_ctzll(u)] = (GrWord){0};
        b->used = 0;
    }
    g->n = 0;
}

void gr_free(Grains *g) {
    for (int i = 0; i < g->room; i++) free(g->b[i].since);
    free(g->b), free(g->at);
    *g = (Grains){0};
}

static GrBlock *block(Grains *g, uint64_t number) {
    if (g->at && g->at[number]) return &g->b[g->at[number] - 1];
    if (!g->at && !(g->at = calloc(GR_BLOCKS, sizeof *g->at))) rt_fatal("vk: out of memory for the copies of uniform blocks");
    if (g->n == g->room) {
        int was = g->room;
        g->b = more(g->b, &g->room, sizeof *g->b);
        memset(g->b + was, 0, sizeof *g->b * (size_t)(g->room - was));
    }
    if (g->n == UINT16_MAX) rt_fatal("vk: a submission with uniform blocks all over the memory");
    g->b[g->n].number = (uint32_t)number;
    g->at[number] = (uint16_t)++g->n;
    return &g->b[g->n - 1];
}

// The words of a range, one after the other: `mask` are its grains in word w of block b (which there is, or is made).
#define EACH_WORD(lo, hi, block_of, ...) \
    for (uint64_t at_ = (lo) >> GR_BITS, to_ = ((hi) - 1) >> GR_BITS; at_ <= to_; at_ = (at_ | 63) + 1) { \
        GrBlock *b = (block_of); \
        if (!b) { at_ |= (1u << (GR_BLOCK_BITS - GR_BITS)) - 1; continue; } \
        int word = (int)(at_ >> 6 & (GR_WORDS - 1)); \
        GrWord *w = &b->w[word]; \
        uint64_t mask = ~0ull << (at_ & 63) & (to_ >> 6 == at_ >> 6 ? LAST(to_ & 63) : ~0ull); \
        __VA_ARGS__ \
    }
#define THERE (g->at[at_ >> (GR_BLOCK_BITS - GR_BITS)] ? &g->b[g->at[at_ >> (GR_BLOCK_BITS - GR_BITS)] - 1] : NULL)

void gr_add(Grains *g, uint64_t lo, uint64_t hi, int mark) {
    if (hi > LIMIT || lo >= hi) return;
    EACH_WORD(lo, hi, block(g, at_ >> (GR_BLOCK_BITS - GR_BITS)), {
        w->in |= mask;
        if (mark) w->marked |= mask;
        b->used |= 1ull << word;
    })
}

static int part(const GrBlock *b, uint64_t *lo, uint64_t *hi) {         // of a range in a block
    uint64_t start = (uint64_t)b->number << GR_BLOCK_BITS, end = start + (1ull << GR_BLOCK_BITS);
    if (*lo < start) *lo = start;
    if (*hi > end) *hi = end;
    return *lo < *hi;
}

int gr_remove(Grains *g, uint64_t lo, uint64_t hi) {
    int n = 0;
    if (hi > LIMIT) hi = LIMIT;
    if (!g->n || lo >= hi) return 0;
    if ((hi - lo) >> GR_BLOCK_BITS > (uint64_t)g->n) {          // a long one: rather go through what there is
        for (int i = 0; i < g->n; i++) {
            uint64_t from = lo, to = hi;
            if (part(&g->b[i], &from, &to)) n += gr_remove(g, from, to);
        }
        return n;
    }
    EACH_WORD(lo, hi, THERE, {
        n += __builtin_popcountll(w->in & mask);
        w->in &= ~mask;
    })
    return n;
}

static int by_number(const void *x, const void *y) {
    uint32_t a = ((const GrBlock *)x)->number, b = ((const GrBlock *)y)->number;
    return a < b ? -1 : a > b;
}

uint64_t gr_place(Grains *g, GrRun **run, int *nrun, int *room) {
    uint32_t place = 0;
    uint64_t end = 0;                   // of the last run
    int n = 0, sorted = 1;
    for (int i = 1; i < g->n; i++) sorted &= g->b[i].number > g->b[i - 1].number;
    if (!sorted) {
        qsort(g->b, (size_t)g->n, sizeof *g->b, by_number);
        for (int i = 0; i < g->n; i++) g->at[g->b[i].number] = (uint16_t)(i + 1);
    }
    for (int i = 0; i < g->n; i++) {
        GrBlock *b = &g->b[i];
        for (uint64_t u = b->used; u; u &= u - 1) {
            int word = __builtin_ctzll(u);
            GrWord *w = &b->w[word];
            uint64_t base = ((uint64_t)b->number << GR_BLOCK_BITS) + ((uint64_t)word << (GR_BITS + 6));
            w->first = place;
            for (uint64_t in = w->in; in;) {
                int from = __builtin_ctzll(in), len = __builtin_ctzll(~(in >> from) | 1ull << 63);
                uint64_t lo = base + ((uint64_t)from << GR_BITS), hi = lo + ((uint64_t)len << GR_BITS);
                if (n && lo == end) (*run)[n - 1].hi = hi;
                else {
                    if (n == *room) *run = more(*run, room, sizeof **run);
                    (*run)[n++] = (GrRun){lo, hi, (uint64_t)place << GR_BITS};
                }
                end = hi, place += (uint32_t)len;
                in = from + len < 64 ? in & ~0ull << (from + len) : 0;
            }
        }
    }
    *nrun = n;
    return (uint64_t)place << GR_BITS;
}

int gr_go(Grains *g, uint64_t lo, uint64_t hi, uint32_t since) {
    int n = 0;
    if (hi > LIMIT) hi = LIMIT;
    if (!g->n || lo >= hi) return 0;
    if ((hi - lo) >> GR_BLOCK_BITS > (uint64_t)g->n) {
        for (int i = 0; i < g->n; i++) {
            uint64_t from = lo, to = hi;
            if (part(&g->b[i], &from, &to)) n += gr_go(g, from, to, since);
        }
        return n;
    }
    EACH_WORD(lo, hi, THERE, {
        uint64_t fresh = w->in & mask & ~w->gone, all = w->in & mask;
        if (!all) continue;
        if (!b->since) {
            uint32_t *s = malloc(sizeof *s << (GR_BLOCK_BITS - GR_BITS));
            if (!s) rt_fatal("vk: out of memory for the copies of uniform blocks");
            __atomic_store_n(&b->since, s, __ATOMIC_RELEASE);
        }
        for (uint64_t m = all; m; m &= m - 1) {
            int bit = __builtin_ctzll(m);
            uint32_t *s = &b->since[word * 64 + bit];
            if (!(fresh >> bit & 1) && *s <= since) continue;
            __atomic_store_n(s, since, __ATOMIC_RELAXED);
            n++;
        }
        if (fresh) __atomic_fetch_or(&w->gone, fresh, __ATOMIC_RELEASE);
    })
    return n;
}

static __attribute__((noinline)) int still(const GrBlock *b, int word, uint64_t went, uint32_t now) {
    for (; went; went &= went - 1)
        if (__atomic_load_n(&b->since[word * 64 + __builtin_ctzll(went)], __ATOMIC_RELAXED) <= now) return 0;
    return 1;
}

int64_t gr_find(const Grains *g, uint64_t addr, uint64_t size, uint32_t now) {
    uint64_t end = addr + size;
    if (!g->n || end > LIMIT || end <= addr) return -1;
    int number = g->at[addr >> GR_BLOCK_BITS];
    if (!number) return -1;
    const GrBlock *b = &g->b[number - 1];
    int word = (int)(addr >> (GR_BITS + 6) & (GR_WORDS - 1)), bit = (int)(addr >> GR_BITS & 63);
    const GrWord *w = &b->w[word];
    int64_t place = (int64_t)((uint64_t)(w->first + (uint32_t)__builtin_popcountll(w->in & ((1ull << bit) - 1))) << GR_BITS | (addr & (GR_SIZE - 1)));
    EACH_WORD(addr, end, THERE, {
        if ((w->in & mask) != mask) return -1;
        uint64_t went = __atomic_load_n(&w->gone, __ATOMIC_ACQUIRE) & mask;
        if (went && !still(b, word, went, now)) return -1;
        if (to_ >> 6 == at_ >> 6) return place;
    })
    return -1;                          // a block that there is not
}

uint64_t gr_same_mark(const Grains *g, uint64_t lo, uint64_t hi, int *mark) {
    int first = 1;
    EACH_WORD(lo, hi, THERE, {
        if (first) *mark = (int)(w->marked >> (at_ & 63) & 1), first = 0;
        uint64_t other = (*mark ? ~w->marked : w->marked) & mask;
        if (other) return ((at_ & ~63ull) + (uint64_t)__builtin_ctzll(other)) << GR_BITS;
    })
    return hi;
}
