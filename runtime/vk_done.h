// Which submissions are over, and what is to happen then. A submission has a value, one more than the last. When the
// GPU is past it, a thread of ours runs what was asked for: first what others wait for (reports, events, the state of
// syncs), then the value counts as done and its waiters go on, and only then what merely frees something.
//
// vk_completion_add and its kin (vk.h) are here too.
#pragma once
#include <stdint.h>

typedef struct {
    uint64_t (*reach)(uint64_t value, uint64_t ns);     // waits for the GPU, ns at the most; the newest value it is past
    int (*reap)(int most);                              // destroys what is free to go, `most` at the most; 1: there is more
} DoneFrom;

void done_start(uint64_t now, const DoneFrom *from);    // `now` and all before it is over
void done_stop(void);           // drops what waits for values that never came
void done_issue(uint64_t value);        // is with the GPU
uint64_t done_reserve(void);            // the value of a submission still to come, in the order of the calls
int done_wait(uint64_t value, uint64_t ns);     // 1: done. 0: too late, or nobody has heard of such a value. ns from 1 << 62 on: no end
