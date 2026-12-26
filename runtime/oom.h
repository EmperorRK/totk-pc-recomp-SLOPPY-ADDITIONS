// When the system refuses memory for a while (oom.c). Other programs come and go, and the renderer can give some of its own back.
#pragma once
#include <stddef.h>
#include <stdint.h>

// Asks the renderer for memory and calls again until it returns 1, every 10 ms and for 30 s at most. 0 if it never did: then the
// game cannot go on. what and bytes are for the log.
int rt_oom_wait(const char *what, uint64_t bytes, int (*again)(void *argument), void *argument);
void *rt_realloc_wait(void *old, size_t n, const char *what);   // realloc in that way

void rt_oom_request(void);              // asks the renderer only; any thread, whatever it has locked
extern volatile int32_t rt_oom_req;     // it was asked, and looks at its next submission

// Refusals made up for tests: TOTK_TEST_OOM=<place>:<how many>, with commit, staging, image or chunk
enum { RT_OOM_COMMIT, RT_OOM_STAGING, RT_OOM_IMAGE, RT_OOM_CHUNK, RT_OOM_SITES };
int rt_oom_forced(int place);           // 1: this attempt has to fail
void rt_oom_force(int place, int n);
int rt_oom_forced_left(int place);
