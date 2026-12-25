// The profiler's counters (prof_tally.h). Both tables are lists in order of arrival with a hash index over them, so the
// index alone holds the gaps, and a list is sorted in place once, for the file. A chain's addresses lie one after another
// in a store the chains share: a short chain takes little of it.
#include "prof_tally.h"

#include <stdlib.h>
#include <string.h>

typedef struct { uint64_t hash, n; uint32_t at, depth; } Chain;   // at: its first address in the store

static struct { PcCount *list; uint32_t *index, n, room, mask; } pcs;
static struct { Chain *list; uint32_t *index, n, room, mask; uint64_t *store; uint64_t used, store_room; } chains;
static struct { uint64_t *w; uint64_t room, head, tail; } trail;   // head and tail only grow; a word's place is modulo room

static uint64_t mix(uint64_t h, uint64_t v) {
    h = (h ^ v) * 0xff51afd7ed558ccdull;
    return h ^ h >> 32;
}

// An index at most half full: a power of two of at least twice the room
static uint32_t *make_index(uint32_t room, uint32_t *mask) {
    uint32_t n = 16;
    while (n < 2 * room) n *= 2;
    *mask = n - 1;
    return calloc(n, sizeof(uint32_t));
}

int tally_init(uint32_t pc_room, uint32_t chain_room, uint32_t trail_words) {
    pcs.room = pc_room, pcs.n = 0;
    pcs.list = calloc(pc_room, sizeof *pcs.list);
    pcs.index = make_index(pc_room, &pcs.mask);
    chains.room = chain_room, chains.n = 0;
    chains.list = calloc(chain_room, sizeof *chains.list);
    chains.index = make_index(chain_room, &chains.mask);
    chains.used = 0, chains.store_room = (uint64_t)chain_room * PROF_DEPTH;
    chains.store = calloc(chains.store_room, sizeof *chains.store);
    trail.head = trail.tail = 0, trail.room = trail_words;
    trail.w = trail_words ? calloc(trail_words, sizeof *trail.w) : NULL;
    return pcs.list && pcs.index && chains.list && chains.index && chains.store && (trail.w || !trail_words);
}

PcCount *tally_pc(uint64_t pc, uint32_t tid) {
    uint32_t i = (uint32_t)mix(mix(0, pc), tid) & pcs.mask;
    for (; pcs.index[i]; i = (i + 1) & pcs.mask) {
        PcCount *c = &pcs.list[pcs.index[i] - 1];
        if (c->pc == pc && c->tid == tid) return c->n++, c;
    }
    if (pcs.n == pcs.room) return NULL;
    PcCount *c = &pcs.list[pcs.n++];
    pcs.index[i] = pcs.n;   // the place in the list plus one: 0 is a gap
    *c = (PcCount){.pc = pc, .n = 1, .tid = tid, .kernel = -1};
    return c;
}

int tally_chain(const uint64_t *pc, uint32_t depth) {
    uint64_t h = depth;
    for (uint32_t d = 0; d < depth; d++) h = mix(h, pc[d]);
    uint32_t i = (uint32_t)h & chains.mask;
    for (; chains.index[i]; i = (i + 1) & chains.mask) {
        Chain *c = &chains.list[chains.index[i] - 1];
        if (c->hash == h && c->depth == depth && !memcmp(chains.store + c->at, pc, depth * sizeof *pc)) return c->n++, 1;
    }
    if (chains.n == chains.room || chains.used + depth > chains.store_room) return 0;
    chains.list[chains.n++] = (Chain){.hash = h, .n = 1, .at = (uint32_t)chains.used, .depth = depth};
    chains.index[i] = chains.n;
    memcpy(chains.store + chains.used, pc, depth * sizeof *pc);
    chains.used += depth;
    return 1;
}

static int by_count(uint64_t a, uint64_t b) { return (a < b) - (a > b); }
static int pc_order(const void *a, const void *b) {
    const PcCount *x = a, *y = b;
    return x->n != y->n ? by_count(x->n, y->n) : (x->pc > y->pc) - (x->pc < y->pc);
}
static int chain_order(const void *a, const void *b) {
    const Chain *x = a, *y = b;
    return x->n != y->n ? by_count(x->n, y->n) : (x->at > y->at) - (x->at < y->at);
}

// Sorting breaks the index, so counting ends here.
uint32_t tally_write_pcs(FILE *f) {
    qsort(pcs.list, pcs.n, sizeof *pcs.list, pc_order);
    for (const PcCount *c = pcs.list; c < pcs.list + pcs.n; c++)
        fprintf(f, "rip %llx %llu %u\n", (unsigned long long)c->pc, (unsigned long long)c->n, c->tid);
    return pcs.n;
}

uint32_t tally_write_chains(FILE *f) {
    qsort(chains.list, chains.n, sizeof *chains.list, chain_order);
    for (const Chain *c = chains.list; c < chains.list + chains.n; c++) {
        fprintf(f, "stack %llu", (unsigned long long)c->n);
        for (uint32_t d = 0; d < c->depth; d++) fprintf(f, " %llx", (unsigned long long)chains.store[c->at + d]);
        fputc('\n', f);
    }
    return chains.n;
}

// ---- the trail: per sample four words (round, stop, stop length, thread and depth) and its addresses
#define TRAIL_HEAD 4u

static uint64_t *word(uint64_t at) { return &trail.w[at % trail.room]; }

void trail_add(const ProfSample *s) {
    uint64_t need = TRAIL_HEAD + s->depth;
    if (need > trail.room) return;
    while (trail.head + need - trail.tail > trail.room) trail.tail += TRAIL_HEAD + (uint32_t)*word(trail.tail + 3);
    uint64_t head[TRAIL_HEAD] = {s->round_ns, s->stop_at, s->stop_ns, (uint64_t)s->tid << 32 | s->depth};
    for (uint32_t i = 0; i < TRAIL_HEAD; i++) *word(trail.head + i) = head[i];
    for (uint32_t d = 0; d < s->depth; d++) *word(trail.head + TRAIL_HEAD + d) = s->pc[d];
    trail.head += need;
}

int trail_next(uint64_t *at, ProfSample *s) {
    if (*at < trail.tail) *at = trail.tail;
    if (*at >= trail.head) return 0;
    uint64_t last = *word(*at + 3);
    *s = (ProfSample){.round_ns = *word(*at), .stop_at = *word(*at + 1), .stop_ns = *word(*at + 2),
                      .tid = (uint32_t)(last >> 32), .depth = (uint32_t)last};
    for (uint32_t d = 0; d < s->depth; d++) s->pc[d] = *word(*at + TRAIL_HEAD + d);
    *at += TRAIL_HEAD + s->depth;
    return 1;
}
