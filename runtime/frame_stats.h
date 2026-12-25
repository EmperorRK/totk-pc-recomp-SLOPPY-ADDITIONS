// How long frames took, as counts per quarter millisecond: the 1% and 0.1% lows of the log summary (perf.c) and of the
// performance overlay (perfmon.c).
#pragma once
#include <stdint.h>

#define FRAME_BIN_NS 250000u
#define FRAME_BINS 1024   // up to 256 ms; the last one also holds every longer frame

typedef struct { uint32_t n[FRAME_BINS], all; } FrameBins;

void frame_bins_add(FrameBins *b, uint64_t ns);
void frame_bins_drop(FrameBins *b, uint64_t ns);   // takes back a frame added before
// The length that the slowest 1 in `share` frames reach at least (100: the 1% low), as the upper edge of its bin in ns;
// 0 without frames.
uint64_t frame_bins_low(const FrameBins *b, unsigned share);
