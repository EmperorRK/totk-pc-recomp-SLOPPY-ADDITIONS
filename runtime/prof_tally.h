// What the sampling profiler counts: how often each instruction address was seen per thread, how often each call chain
// was seen, and the trail, the raw samples of the last moments. No system calls: tests/prof_check.c runs it alone.
#pragma once
#include <stdint.h>
#include <stdio.h>

#define PROF_DEPTH 24   // frames kept of a call chain, the innermost first

typedef struct {
    uint64_t pc, n;
    uint32_t tid;
    int8_t kernel;      // the thread was blocked or in the kernel there; -1 until the caller knows
} PcCount;

// One raw sample
typedef struct {
    uint64_t round_ns;               // when its sampling round began
    uint64_t stop_at, stop_ns;       // when the thread was told to stop, and how long that took (0: it was not stopped)
    uint32_t tid, depth;
    uint64_t pc[PROF_DEPTH];
} ProfSample;

int tally_init(uint32_t pcs, uint32_t chains, uint32_t trail_words);   // the room for each; 0 without memory
PcCount *tally_pc(uint64_t pc, uint32_t tid);             // counts one; NULL when the table has no room for a new pair
int tally_chain(const uint64_t *pc, uint32_t depth);      // counts one; 0 when there is no room for a new chain
uint32_t tally_write_pcs(FILE *f);                        // `rip` lines, most samples first; returns how many
uint32_t tally_write_chains(FILE *f);                     // `stack` lines, the same way

void trail_add(const ProfSample *s);                      // forgets the oldest ones when it is full
int trail_next(uint64_t *at, ProfSample *s);              // oldest first, *at 0 to begin; 0 at the end
