// When was a page of guest memory last written? Everything the renderer copies out of guest memory (textures, VRAM
// mirrors, shadow storage) asks this instead of comparing bytes.
//
// Each 4 KiB page has a generation, a number that only grows. Whoever copies bytes first takes a generation from here,
// then copies, and later asks for the pages written after that generation. Writes come from two sources: the write watch
// of the operating system, which has to be asked, and vk_guest_written, which reports writes the watch cannot see.
//
// No reader waits for a writer or the other way round; only asking the write watch takes a lock.
#ifndef VK_PAGEGEN_H
#define VK_PAGEGEN_H
#include <stdint.h>

enum { PG_PAGE_BITS = 12, PG_REGION_BITS = 21 };
#define PG_PAGE_SIZE (1ull << PG_PAGE_BITS)

void pg_init(int freeze_idle, int never_stop);   // submissions without a write before a region is frozen, 0: never

// Every stamp up to this generation can be seen by now, and every later one will be newer.
uint32_t pg_now(void);

// Asks the write watch about the 2 MiB regions of [lo, hi) that were not asked about in this epoch yet. 0: some of it is
// not watched, so nothing can be said about its pages. Epochs are submissions, numbered from 1.
int pg_look(uint64_t lo, uint64_t hi, uint32_t epoch);

// The next run of pages in [at, hi) written after `since`: returns its start, cut to `at`, and its end, cut to hi, in
// *end. hi when there is none.
uint64_t pg_next(uint64_t at, uint64_t hi, uint32_t since, uint64_t *end);

// 1: the page was written after `since`, or may have been, going by the write watch as well. Leaves the watch as it is.
int pg_page_written(uint64_t addr, uint32_t since);

// Once per submission, before it is recorded: freezes regions that nobody has written for a while. A frozen region is
// read-only until something writes it, so there is no need to ask the write watch about it.
void pg_submission(void);

// The GPU will write [lo, hi) of guest memory in the submission with this value: these regions stay writable until then.
// Pages the driver has mapped for the GPU must not lose write access under it (NVIDIA: "write invalid", a lost device).
void pg_gpu_writes(uint64_t lo, uint64_t hi, uint64_t value);

typedef struct {
    uint64_t asked, bytes, ns;                  // questions to the write watch
    uint64_t dirty_asked, dirty_ns, pages;      // of these, the ones that found written pages
    uint64_t refused, kept, thawed;             // regions that could not be frozen, were left to the GPU, given back to it
} PgStats;
void pg_stats(PgStats *s);                      // since the last call

void pg_shutdown(void);                         // no other thread may be here
#endif
