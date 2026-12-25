// Counts of frame lengths (frame_stats.h).
#include "frame_stats.h"

static unsigned bin_of(uint64_t ns) {
    uint64_t i = ns / FRAME_BIN_NS;
    return i < FRAME_BINS ? (unsigned)i : FRAME_BINS - 1;
}

void frame_bins_add(FrameBins *b, uint64_t ns) { b->n[bin_of(ns)]++, b->all++; }

void frame_bins_drop(FrameBins *b, uint64_t ns) { b->n[bin_of(ns)]--, b->all--; }

uint64_t frame_bins_low(const FrameBins *b, unsigned share) {
    if (!b->all) return 0;
    uint32_t slowest = b->all / share + (b->all % share != 0);   // at least one frame
    unsigned i = FRAME_BINS;
    for (uint32_t met = 0; met < slowest;) met += b->n[--i];
    return (uint64_t)(i + 1) * FRAME_BIN_NS;
}
