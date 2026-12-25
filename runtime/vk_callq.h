// A queue of calls from one thread to another: the caller leaves each call as a function (its player) and the room for
// its arguments, the server plays them in the same order. Knows nothing of Vulkan; vk_rec.c is its user.
//
// The queue is a lap of 64-bit words that both sides walk round. A call is one word that holds the player and the
// length, then the arguments, which stay in one piece: where the lap has too little left for one, a call without a
// player fills the rest. Positions count words since the start and never go back.
//
// One thread calls, one serves. cq_drained and the counters of the server may be read by any thread.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "platform/platform.h"

#define CQ_LAP (1u << 21)   // words, a power of two: 16 MiB, where a part of a submission is 1 to 2 MiB in a town
#define CQ_LONGEST 0xffff   // words of one call: 16 bits hold them

typedef void (*CqPlay)(void *args);
_Static_assert(sizeof(CqPlay) == 8, "a player and a length share a word: user addresses have 47 bits");

// Each side writes to cache lines of its own. The server watches `given` while it waits, so a line that also held
// something the caller writes with every call would go back and forth between the two cores: with everything in one
// line, handing the calls over took 6 % of the replay thread in a fort, more than building the descriptors did.
typedef struct {
    // the caller's
    _Alignas(64) uint64_t in;      // where the next call goes
    uint64_t limit;                // no call may pass this without cq_more: the end of the lap, or what is not played yet
    uint64_t shown;                // `given` as last written
    uint64_t batch;                // words that may wait before `given` moves
    uint64_t full, drains, drain_ns, wakes;   // counters: waits for room; cq_drain that had to wait; events set
    // between the two
    _Alignas(64) uint64_t given;   // written by the caller: the calls before it may be played
    _Alignas(64) uint64_t played;  // written by the server: the calls before it are done and their room is free
    _Alignas(64) int32_t asleep;   // written by the server around a sleep
    // the server's
    _Alignas(64) uint64_t watch_ns;   // how long it watches `given` before it sleeps; 0: a number of pauses
    uint64_t sleeps;
    int leave;                     // set by a player: cq_serve returns after it (tests)
    PlatEvent bell;
    _Alignas(64) uint64_t word[CQ_LAP];
} CallQueue;

void cq_open(CallQueue *q, unsigned cpus);   // cpus: logical processors this process may use
void cq_serve(CallQueue *q);                 // the server thread: plays calls until a player sets leave
void cq_more(CallQueue *q, uint64_t n);      // the caller: makes the next n words usable in one piece
void cq_give(CallQueue *q);                  // the caller: every call so far may be played now
void cq_drain(CallQueue *q);                 // the caller: returns once every call so far has been played

// Room for a call with bytes of arguments, which the caller fills before cq_done; NULL when it is longer than a call can
// be. The room is aligned to 8 bytes and holds what was there before.
static inline void *cq_room(CallQueue *q, CqPlay play, size_t bytes) {
    uint64_t n = 1 + (bytes + 7) / 8;
    if (n > CQ_LONGEST) return NULL;
    if (q->in + n > q->limit) cq_more(q, n);
    uint64_t *w = &q->word[q->in % CQ_LAP];
    *w = (uint64_t)(uintptr_t)play | n << 48;
    q->in += n;
    return w + 1;
}

// The call is complete. The server hears of it with the batch, so it seldom reads a line the caller is still filling.
static inline void cq_done(CallQueue *q) {
    if (q->in - q->shown >= q->batch) cq_give(q);
}
