// Between memory.c, which decides what the guest may use, and mem_pages.c, which has the host provide it.
#pragma once
#include "memory.h"

#define PAGE 0x1000ull
static inline uint64_t align_up(uint64_t value, uint64_t to) { return (value + to - 1) & ~(to - 1); }

void pages_init(RtRange low, RtRange alias, RtRange heap);   // the two watched ranges, and the heap region in the first one
// These end the program when they cannot be done. A commit waits first, for memory may be short for a moment only (oom.c).
void pages_commit(uint64_t a, uint64_t n, const char *what);      // zeroed pages; committed ones keep what they hold
void pages_decommit(uint64_t a, uint64_t n, const char *what);
void pages_protect(uint64_t a, uint64_t n, int prot, const char *what);
void pages_resize_heap(uint64_t size);   // in steps of 2 MiB; one thread at a time
uint64_t pages_heap_size(void);
