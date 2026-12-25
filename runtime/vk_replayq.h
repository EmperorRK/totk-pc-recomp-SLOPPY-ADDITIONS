// Replay on a thread of its own (TOTK_REPLAY_ASYNC): the queue of what the game asked for, done by one thread in the
// order it was asked. The game runs at most one frame ahead. Knows nothing of Vulkan: a job is a function, and
// vk_backend.c says what each does.
//
// Tearing a pool down and writing texels into an image touch storage the game has back already, so such a job names its
// range from the moment it is queued until it is done, and a call of the game that could run into one asks rq_over.
#pragma once
#include <stdint.h>

enum { RQ_PLAIN, RQ_SUBMIT, RQ_PRESENT, RQ_TEARDOWN, RQ_TEXELS, RQ_KINDS };
typedef struct ReplayJob {
    struct ReplayJob *next;
    void (*run)(struct ReplayJob *j);
    int kind;
    uint64_t value;        // submits and presents: the timeline value promised for it, set by rq_put
    uint64_t number;       // submits: nvn_submit_count
    uint64_t lo, hi;       // teardowns and texels: the range of storage
    const void *pool;      // teardowns: the game's pool object
    int physical;          // teardowns: a physical pool
    uint64_t staged;       // texels: bytes held for it until it is done
} ReplayJob;               // first in a structure of its own; malloc'ed, freed by the queue after run

// Why the game waited, for the log.
#define RQ_REASONS(X)                                                                                                  \
    X(MAP_VIRTUAL, "map_virtual") X(PROGRAM, "program_release") X(FINISH, "finish")                                    \
    X(READ, "read_texels (writer fence)") X(GUEST_READ, "guest_read (writer fence)") X(FRAME, "frame bound")           \
    X(INIT_OVER_FINI, "pool_init over a queued pool_fini") X(TEXELS_OVER_FINI, "texels over a queued pool_fini")       \
    X(BACK_OVER_FINI, "write-back over a queued pool_fini") X(READ_OVER_WRITE, "read_texels over a queued write_texels") \
    X(BACK_OVER_WRITE, "write-back over a queued write_texels") X(STAGING, "write_texels staging cap")
#define X(name, text) RW_##name,
enum { RQ_REASONS(X) RW_N };
#undef X

uint64_t rq_put(ReplayJob *j);           // returns its value (0 for the kinds that signal none)
void rq_frame(void);                     // before a present is put: returns once the one before it was done
void rq_drain(int why);                  // returns once everything put so far is done; gives the game's core up meanwhile
void rq_until_value(uint64_t value);     // ... once `value` is submitted; the caller has given its core up
void rq_waited(int why, uint64_t ns);    // a call that waited for something else, or not at all (0)

// 1 when a job of this kind is not done yet and lies over [lo, hi). A teardown also counts for the same pool object
// (pool, not NULL), and one of a physical pool for storage in any virtual pool (in_virtual), which may be mapped onto it.
int rq_over(int kind, uint64_t lo, uint64_t hi, const void *pool, int in_virtual);
int rq_any(int kind, int (*of)(uint64_t lo, uint64_t bytes));   // 1 when `of` says so for the range of one not done yet

uint64_t rq_submits_done(void);          // the number of the newest submission that is done
uint64_t rq_staged(void);
void rq_log(uint64_t frame);             // the waits since the last call
void rq_log_run(uint64_t frame);         // over the run; nothing when the queue was never used
