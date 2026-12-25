// What one present, or a stretch of them, cost: the numbers perf.c gathers and flight.c, the log lines and the overlay
// read. Everything is counted in totals that only grow; a frame or a window is the difference of two readings, so
// nothing is lost to a reset while another thread counts.
#pragma once
#include <stdint.h>

#include "host.h"

// The renderer's work, from vk_exec_frame
enum { PERF_EX_SUBMITS, PERF_EX_PASSES, PERF_EX_DRAWS, PERF_EX_DRAWS_SEEN, PERF_EX_CLEARS, PERF_EX_COPIES,
       PERF_EX_DISPATCHES, PERF_EX_N };

typedef struct {
    uint64_t wait[PERF_N];            // ns the render and replay threads were held up, by PERF_* kind
    uint64_t replay;                  // ns of replay, any thread
    uint64_t fence_render, fence_else;   // ns waited for GPU fences: the render thread, all others
    uint64_t count[PERF_CNT_N];       // events by PERF_CNT_* kind
    uint64_t exec[PERF_EX_N];
} PerfSums;

typedef struct {
    uint64_t number, now, interval;   // the present's frame number, its time and the ns since the one before (0: none)
    PerfSums of;
} PerfFrame;

// perf_ab.c, once per present: TOTK_ONE_PER_CORE, which may follow the A/B blocks.
void perf_one_per_core(void);
