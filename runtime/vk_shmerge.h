// Shadow storage has two copies of a pool's bytes, guest memory (the CPU's) and the shadow (the GPU's), and both sides
// write. This decides, 32-bit word by word, which side wrote and carries it over, so that neither loses a write. TotK
// needs that: its particle emitters write new particles into free slots of a buffer the GPU updates every frame.
//
// For every page the GPU is about to write, the bytes both sides last agreed on are kept. A word of guest memory that
// differs from them was written by the CPU, a word of the shadow that does by the GPU. A word both wrote gets the GPU's.
// No thread may be in here together with another: the caller's lock.
#ifndef VK_SHMERGE_H
#define VK_SHMERGE_H
#include <stdint.h>

typedef struct {
    uint8_t *shadow;        // of guest [lo, hi), whole pages
    uint64_t lo, hi;
    uint32_t id;
} SmPool;

uint32_t sm_pool_id(void);          // a new one; never 0
void sm_pool_gone(uint32_t id);     // its GPU writes will be dropped, as the shadow is

// A GPU write into guest [lo, hi) is recorded, and over. Every begin has its end. p: the pool there now, NULL for none.
// sm_end returns the bytes it wrote to guest memory. done: the submissions up to this value are over.
void sm_begin(const SmPool *p, uint64_t lo, uint64_t hi);
uint64_t sm_end(const SmPool *p, uint64_t lo, uint64_t hi, uint64_t done);
int sm_writing(uint64_t lo, uint64_t hi);       // the GPU writes into it, begun and not over
int sm_writes(void);

// The CPU wrote pages [lo, hi): brings the shadow up to date. With value 0 now, here. Otherwise the GPU still uses the
// shadow, and `late` is given what the submission `value` has to copy into it, for guest address `at` on. It takes the
// bytes away and returns where it keeps them; there they stay until sm_over of that value. Returns the bytes copied, or
// to copy.
typedef const uint8_t *SmLate(void *arg, uint64_t at, const uint8_t *bytes, uint64_t size);
uint64_t sm_from_cpu(const SmPool *p, uint64_t lo, uint64_t hi, uint64_t value, uint64_t done, SmLate *late, void *arg);
void sm_over(uint64_t done);        // the submissions up to this value are over

void sm_reset(void);
#endif
