// What the GPU tells the CPU through the game's memory: events, and counter reports of {count, time}; the conditions that
// compare two counts; and the times the game reads while the frame wait runs a frame late (TOTK_SYNC_AHEAD).
//
// Nothing here is a GPU command. The values are written on the completion thread once the submission's fence has passed, in the
// order of the ops.
#ifndef VK_REPORT_H
#define VK_REPORT_H
#include <stdint.h>
#include "nvn_rec.h"

void vkr_event(uint64_t fence, const p_signal_event *p);
void vkr_time(uint64_t fence, uint64_t addr);        // a report of any counter but samples passed: count 0
void vkr_write(uint64_t addr, uint64_t count);       // completion thread: the report at addr, with the time now

// The report at addr is now that of submission fence. samples: its count is not known before that is done.
// One thread at a time: the replay, or the scan ahead of a chunked one.
void vkr_expect(uint64_t addr, uint64_t fence, int samples);
int vkr_condition(const p_render_cond *c);           // same thread: 1 the draws behind it are drawn
#endif
