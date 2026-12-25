// GPU writes on their way into guest memory: which submission, and which part of it, writes a range and is not done yet.
//
// When the frame wait returns a frame early (TOTK_SYNC_AHEAD=1), the CPU can come to a range before the GPU's bytes are
// there. Whoever is about to read guest memory asks here what to wait for. Any thread may call any of this.
#ifndef VK_LANDING_H
#define VK_LANDING_H
#include <stdint.h>

// The submission `value` writes [lo, hi). part: the number of the part whose end says the bytes are there, 0 when it is
// not known, so only the whole value tells. Parts are numbered in queue order, across submissions too.
// plain: the write is not in the submission's change mask (vk_memory.c, "change masks").
void land_put(uint64_t lo, uint64_t hi, uint64_t value, uint64_t part, int plain);

typedef struct {
    uint64_t value;     // the newest submission writing into the range, 0: none
    uint64_t part;      // once this part is over all its bytes are there, 0: once the submission is
    int plain;          // one of its writes is
    int older;          // an earlier submission that is not done writes there as well
} Landing;
// Of the submissions after `done` and before `below`. Those up to `done` are over, and forgotten.
Landing land_newest(uint64_t lo, uint64_t hi, uint64_t done, uint64_t below);

// The last part before `part` in which the submission `value` itself writes [lo, hi), 0: none (or not known).
uint64_t land_part_before(uint64_t lo, uint64_t hi, uint64_t value, uint64_t part);

// The ranges the game asked for last (nvnMemoryPoolInvalidateMappedRange). now: the newest submission. Known: this very
// range was noted within the last 64 submissions, about 30 frames.
int land_read_known(uint64_t addr, uint64_t size, uint64_t now);
void land_read_note(uint64_t addr, uint64_t size, uint64_t now);

// Most writes noted at a time, and how often a submission had so many that neighbours were made one.
void land_stats(int *peak, uint64_t *joined);
void land_reset(void);
#endif
