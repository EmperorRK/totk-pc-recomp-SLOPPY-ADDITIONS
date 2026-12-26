// The queue of calls between two threads: see vk_callq.h.
#include "vk_callq.h"

#include <immintrin.h>

#define ACQUIRE(p) __atomic_load_n(p, __ATOMIC_ACQUIRE)

// With six or more logical processors the server watches for the next calls for 60 us before it sleeps, because a sleep
// costs the caller an event and the server a wake-up; the clock ends the watch, since a pause takes 8 to 150 cycles
// depending on the CPU. With fewer it soon gives its processor back, is asleep when most batches come, and each would
// cost those two: there a batch is 64 KiB instead of 512 bytes (6.7 % of the render thread's time on 4 cores).
void cq_open(CallQueue *q, unsigned cpus) {
    int many = cpus >= 6;
    q->in = q->shown = q->given = q->played = 0;
    q->limit = CQ_LAP;
    q->batch = many ? 64 : 8192;
    q->watch_ns = many ? 60000 : 0;
    q->asleep = 0, q->leave = 0;
    plat_event_init(&q->bell, 0, 0);
}

// ---- the caller

// The exchange is a full fence, and two things need one here.
// - The server sets asleep and then reads given once more; the caller writes given and then reads asleep. If the read
//   could pass the write, both would see the old value and the server would sleep out its 2 ms with calls waiting: what
//   a submission's last call met, with every other user of the queue waiting for it (issue #1174, 1.6 to 3.4 ms).
// - The caller may have filled memory the GPU reads (uniforms, the upscalers' constants) through write-combining
//   buffers, which a plain store can overtake; the server would then submit work that reads the old contents.
void cq_give(CallQueue *q) {
    q->shown = q->in;
    __atomic_exchange_n(&q->given, q->in, __ATOMIC_SEQ_CST);
    if (__atomic_load_n(&q->asleep, __ATOMIC_SEQ_CST)) plat_event_set(&q->bell), q->wakes++;
}

void cq_more(CallQueue *q, uint64_t n) {
    uint64_t lap_end = (q->in / CQ_LAP + 1) * CQ_LAP, start = q->in;
    if (start + n > lap_end) start = lap_end;
    if (start + n > ACQUIRE(&q->played) + CQ_LAP) {
        // Less than a batch is not given yet, and that and two of the longest calls are far less than a lap: playing what
        // was given makes the room.
        q->full++;
        while (start + n > ACQUIRE(&q->played) + CQ_LAP) _mm_pause();
    }
    if (start != q->in) {   // the filler, now that its word is free too
        q->word[q->in % CQ_LAP] = (lap_end - q->in) << 48;
        q->in = start, lap_end += CQ_LAP;
    }
    uint64_t free_to = ACQUIRE(&q->played) + CQ_LAP;
    q->limit = free_to < lap_end ? free_to : lap_end;
}

void cq_drain(CallQueue *q) {
    if (ACQUIRE(&q->played) == q->in) return;
    uint64_t t0 = plat_now_ns();
    cq_give(q);
    for (unsigned i = 0; ACQUIRE(&q->played) != q->in; i++)
        if (i < 20000) _mm_pause();
        else plat_yield();
    q->drains++, q->drain_ns += plat_now_ns() - t0;
}

// ---- the server

// Drivers write command buffers through write-combining memory (RADV does, AMD's Windows driver may), and an ordinary
// store can overtake what waits in this core's buffers. A thread that sees its calls played goes on with the same command
// buffer (an upscaler records into it itself), and would hand the GPU the old contents of that memory: "Illegal opcode
// in command stream" and a lost device at a random frame. The fence empties the buffers first.
static void say_played(CallQueue *q, uint64_t at) {
    _mm_sfence();
    __atomic_store_n(&q->played, at, __ATOMIC_RELEASE);
}

// Waits a while for calls after `at`; returns how far they go, `at` when there may still be none.
static uint64_t wait_for_calls(CallQueue *q, uint64_t at) {
    uint64_t to = ACQUIRE(&q->given), t0 = q->watch_ns && to == at ? plat_now_ns() : 0;
    for (unsigned i = 1; to == at; i++) {
        _mm_pause();
        to = ACQUIRE(&q->given);
        if (q->watch_ns ? !(i % 32) && plat_now_ns() - t0 >= q->watch_ns : i >= 4096) break;
    }
    if (to != at) return to;
    __atomic_store_n(&q->asleep, 1, __ATOMIC_SEQ_CST);
    to = __atomic_load_n(&q->given, __ATOMIC_SEQ_CST);
    if (to == at) {
        __atomic_add_fetch(&q->sleeps, 1, __ATOMIC_RELAXED);
        plat_event_wait_ns(&q->bell, 2000000);
    }
    __atomic_store_n(&q->asleep, 0, __ATOMIC_RELAXED);
    return to;
}

void cq_serve(CallQueue *q) {
    uint64_t at = 0;
    while (!q->leave) {
        uint64_t to = wait_for_calls(q, at);
        for (unsigned k = 1; at != to; k++) {
            uint64_t *w = &q->word[at % CQ_LAP], n = *w >> 48;
            CqPlay play = (CqPlay)(uintptr_t)(*w & 0xffffffffffff);
            // The next call and the line after it, while the driver is busy with this one; never a line past the calls
            // given, which the caller is still filling.
            if (to - at > n) __builtin_prefetch(w + n);
            if (to - at > n + 8) __builtin_prefetch(w + n + 8);
            if (play) play(w + 1);
            at += n;
            if (k % 64 == 0) say_played(q, at);   // the caller may be waiting for room
        }
        say_played(q, at);
    }
}
