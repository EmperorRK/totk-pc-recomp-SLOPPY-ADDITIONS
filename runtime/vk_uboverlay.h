// Uniform updates that stay in their pass: which bytes of guest memory a submission has newer in scratch memory than in
// the real buffer, and which of them still have to be copied there. Bookkeeping only: no Vulkan calls, no logging and no
// locks, so tests/uboverlay_test.c runs it alone. vk_exec_draw.c does the recording.
//
// The bytes are kept as segments, sorted by address, that never overlap: a new update cuts the older ones back to what
// it leaves of them. So one segment holds the newest bytes of any address, and the copies of a flush may run in any
// order without barriers between them.
#ifndef VK_UBOVERLAY_H
#define VK_UBOVERLAY_H
#include <stdint.h>

#define UBO_SEGS 2048     // an update adds at most two segments: itself and the far half of one it cuts in two
#define UBO_FOREIGN 4096  // ranges other GPU writes touched; more than that and every range counts as touched

typedef struct {
    uint64_t lo, hi;      // guest addresses [lo, hi)
    uint64_t serial;      // of the update that wrote these bytes; a later update has a higher one
    uint64_t src_off;     // where lo's bytes are in the scratch buffer
    uint64_t dst_off;     // and in the real one
    void *src, *dst;      // the buffers, opaque here
    uint8_t serves;       // bindings may read the scratch bytes
    uint8_t pending;      // the copy into the real buffer is not recorded yet
} UboSeg;

typedef struct {
    UboSeg seg[UBO_SEGS];
    uint32_t n, npending, nserve;
    struct { uint64_t lo, hi; } foreign[UBO_FOREIGN];
    uint32_t nforeign;
    int foreign_all;
    uint64_t serial;      // never reset: a serial names one update for good
    uint64_t gen;         // moves whenever the answer to some lookup may have changed
} UboOverlay;

typedef enum {
    UBO_MISS,             // the real buffer has the bytes
    UBO_DIRECT,           // one segment has all of them, at an offset the binding may use
    UBO_MERGE,            // some are in scratch memory: the binding needs a copy of its own
} UboHit;

void ubo_reset(UboOverlay *u);                                    // a new submission; returns nothing pending
int ubo_fits(const UboOverlay *u, uint64_t lo, uint64_t hi);      // may an update of [lo, hi) stay in its pass?
void ubo_put(UboOverlay *u, uint64_t lo, uint64_t hi, void *src, uint64_t src_off, void *dst, uint64_t dst_off);
void ubo_retire(UboOverlay *u, uint64_t lo, uint64_t hi);         // the real buffer gets newer bytes for [lo, hi)
void ubo_foreign(UboOverlay *u, uint64_t lo, uint64_t hi);        // another kind of GPU write hits [lo, hi)
int ubo_foreign_hits(const UboOverlay *u, uint64_t lo, uint64_t hi);
int ubo_pending_hits(const UboOverlay *u, uint64_t lo, uint64_t hi);
// The newest bytes of [lo, hi). *serial: the newest update in the range (not on a miss). *src, *off: on UBO_DIRECT.
UboHit ubo_lookup(const UboOverlay *u, uint64_t lo, uint64_t hi, uint64_t align, uint64_t *serial, void **src, uint64_t *off);
// Calls copy() for every pending segment and forgets all segments: behind the flush the real buffers are current.
// Neighbours that are also neighbours in both buffers come as one copy. Returns the number of calls.
uint32_t ubo_flush(UboOverlay *u, void (*copy)(void *ctx, void *src, uint64_t src_off, void *dst, uint64_t dst_off, uint64_t size),
                   void *ctx);
#endif
