// A set of the game's memory in grains of 256 bytes, and a dense copy of it: every grain of the set has its place in the
// copy, in the order of the addresses, so what lies together in memory does so in the copy, too. A grain's place is
// counted from bits: neither the set nor a lookup needs any sorting or searching.
#pragma once
#include <stdint.h>

enum { GR_BITS = 8, GR_BLOCK_BITS = 20, GR_WORDS = 1 << (GR_BLOCK_BITS - GR_BITS - 6), GR_BLOCKS = 1 << (39 - GR_BLOCK_BITS) };
#define GR_SIZE (1ull << GR_BITS)

typedef struct {
    uint64_t in, marked;                // grains of the set; those with the mark
    uint64_t gone;                      // taken out after the copy was made
    uint32_t first;                     // place of the first one
} GrWord;
typedef struct { uint32_t number; uint64_t used; uint32_t *since; GrWord w[GR_WORDS]; } GrBlock;        // a MiB. since: when each went

typedef struct {
    uint16_t *at;                       // of every MiB there can be: its block, counted from 1
    GrBlock *b;
    int n, room;
} Grains;
typedef struct { uint64_t lo, hi, place; } GrRun;       // place: in the copy, in bytes

void gr_clear(Grains *g);
void gr_free(Grains *g);
void gr_add(Grains *g, uint64_t lo, uint64_t hi, int mark);             // the grains that [lo, hi) touches
int  gr_remove(Grains *g, uint64_t lo, uint64_t hi);                    // how many there were
uint64_t gr_place(Grains *g, GrRun **run, int *nrun, int *room);        // gives them their places; the size of the copy

// From here on the set stays. Any thread may look while one at a time lets grains go.
int  gr_go(Grains *g, uint64_t lo, uint64_t hi, uint32_t since);        // not in the copy for who is at `since` or later. How many changed
// Where [addr, addr + size) is in the copy, for one who is at `now` (UINT32_MAX: at the end); -1: it is not.
int64_t gr_find(const Grains *g, uint64_t addr, uint64_t size, uint32_t now);
uint64_t gr_same_mark(const Grains *g, uint64_t lo, uint64_t hi, int *mark);    // from lo to here, up to hi, all have the mark, or none
