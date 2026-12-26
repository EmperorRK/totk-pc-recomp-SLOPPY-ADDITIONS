// The queue of calls between two threads (runtime/vk_callq.c): every call is played once, in order, on the server, with
// the arguments its caller left, whatever the lengths and whichever side is slower; draining waits for all of them, and
// a server that went to sleep is woken by the next batch.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vk_callq.h"

#define CHECK(c) ((c) ? (void)0 : (printf("callq_test.c:%d: %s\n", __LINE__, #c), exit(1)))

static CallQueue q;
static uint64_t rng = 88172645463325252ull;
static uint64_t rnd(void) { rng ^= rng << 13, rng ^= rng >> 7; return rng ^= rng << 17; }

// The arguments of a call: its number and length, then words made from both. The server checks the first and last 64,
// so a call that another one overlaps, or one played early, shows.
typedef struct { uint64_t number, words; } Head;
static uint64_t mix(uint64_t number, uint64_t i) { return (number * 0x9E3779B97F4A7C15ull) ^ (i * 0xD6E8FEB86659FD93ull); }
static uint64_t played, slow;   // the server's; slow: it stops for a moment after that many calls
static _Thread_local int server;

static void play(void *args) {
    const Head *h = args;
    const uint64_t *w = args;
    CHECK(server && ((uintptr_t)args & 7) == 0);
    CHECK(h->number == played);
    for (uint64_t i = 2; i < h->words; i++) {
        if (i == 66 && h->words > 132) i = h->words - 64;
        CHECK(w[i] == mix(h->number, i));
    }
    uint64_t s = __atomic_load_n(&slow, __ATOMIC_RELAXED);
    if (s && played % s == 0) plat_sleep_ns(200000);
    __atomic_store_n(&played, played + 1, __ATOMIC_RELEASE);
}
static void play_none(void *args) { (void)args; __atomic_store_n(&played, played + 1, __ATOMIC_RELEASE); }
static void play_last(void *args) { (void)args; q.leave = 1; }
static void play_slowly(void *args) { (void)args; plat_sleep_ns(20000000), play_none(args); }
static void serve(void *arg) { (void)arg; server = 1; cq_serve(&q); }

static uint64_t sent;
static void call(uint64_t words) {   // of arguments, at least 2
    uint64_t *w = cq_room(&q, play, words * 8);
    CHECK(w && w > q.word && w + words <= q.word + CQ_LAP);
    ((Head *)w)->number = sent++, ((Head *)w)->words = words;
    for (uint64_t i = 2; i < words; i++) {
        if (i == 66 && words > 132) i = words - 64;
        w[i] = mix(sent - 1, i);
    }
    cq_done(&q);
}
static uint64_t seen(void) { return __atomic_load_n(&played, __ATOMIC_ACQUIRE); }

static void run(unsigned cpus) {
    cq_open(&q, cpus);
    played = sent = 0;
    PlatThread *t = plat_thread_new(serve, NULL, "server");
    CHECK(t);
    // Short calls, as the replay makes them, then lengths of every size over many laps, with a quick and a slow server.
    for (int i = 0; i < 400000; i++) call(2 + rnd() % 30);
    cq_drain(&q);
    CHECK(seen() == sent && q.played == q.in);
    uint64_t full = q.full;
    for (int pass = 0; pass < 2; pass++) {
        __atomic_store_n(&slow, pass ? 64 : 0, __ATOMIC_RELAXED);
        for (int i = 0; i < 3000; i++) {
            uint64_t r = rnd() % 8;
            call(r < 4 ? 2 + rnd() % 40 : r < 7 ? 2 + rnd() % 4000 : CQ_LONGEST - 1 - rnd() % 3);
            if (rnd() % 256 == 0) { cq_drain(&q); CHECK(seen() == sent); }
        }
    }
    __atomic_store_n(&slow, 0, __ATOMIC_RELAXED);
    CHECK(q.full > full && q.in > 20ull * CQ_LAP);
    CHECK(!cq_room(&q, play, CQ_LONGEST * 8ull) && !cq_room(&q, play, SIZE_MAX / 2));   // too long: nothing happens
    cq_drain(&q);
    CHECK(seen() == sent);
    // No arguments at all; and a call that ends exactly where a lap does, with the next one after it.
    CHECK(cq_room(&q, play_none, 0));
    sent++, cq_done(&q);
    while (CQ_LAP - q.in % CQ_LAP > CQ_LONGEST + 3) call(CQ_LONGEST - 1);
    if (CQ_LAP - q.in % CQ_LAP > CQ_LONGEST) call(1000);
    uint64_t left = CQ_LAP - q.in % CQ_LAP;
    call(left - 1);
    CHECK(q.in % CQ_LAP == 0);
    call(5);
    CHECK(q.in % CQ_LAP == 6);
    // The server is stuck in a call 1,000 words into a lap while the caller goes round. The lap has 10 words left when a
    // call comes that would fit in front of the unplayed ones only if it could start there: it must wait.
    cq_drain(&q);
    while (q.in % CQ_LAP != 1000) call(q.in % CQ_LAP < 900 ? 999 - q.in % CQ_LAP : CQ_LAP - q.in % CQ_LAP > 70000 ? 60000 : 90);
    CHECK(cq_room(&q, play_slowly, 0));
    sent++;
    for (int i = 0; i < 40; i++) call(9);
    cq_give(&q);
    while (CQ_LAP - q.in % CQ_LAP > CQ_LONGEST + 20) CHECK(cq_room(&q, play_none, (CQ_LONGEST - 1) * 8)), sent++;
    CHECK(cq_room(&q, play_none, (CQ_LAP - q.in % CQ_LAP - 11) * 8)), sent++;
    CHECK(CQ_LAP - q.in % CQ_LAP == 10);
    call(1007);
    CHECK(q.in % CQ_LAP == 1008);
    cq_drain(&q);
    CHECK(seen() == sent);
    // What waits goes out with the batch, or when the caller says so, and not before.
    cq_drain(&q);
    uint64_t before = q.given;
    for (uint64_t n = 0; n + 4 < q.batch; n += 4) { call(3); CHECK(q.given == before); }
    call(3);
    CHECK(q.given == q.in);
    call(3);
    CHECK(q.given != q.in);
    cq_give(&q);
    CHECK(q.given == q.in);
    // Asleep: the next call that is given wakes the server at once, not when its 2 ms are over.
    int late = 0;
    uint64_t wakes = q.wakes;
    for (int i = 0; i < 60; i++) {
        cq_drain(&q);
        for (int k = 0; k < 20 && !__atomic_load_n(&q.asleep, __ATOMIC_ACQUIRE); k++) plat_sleep_ns(100000);
        uint64_t t0 = plat_now_ns();
        call(2), cq_give(&q);
        while (seen() != sent) __builtin_ia32_pause();
        late += plat_now_ns() - t0 > 900000;
    }
    CHECK(q.wakes > wakes + 20 && q.sleeps > 20);
    CHECK(late < 30);
    CHECK(cq_room(&q, play_last, 0));
    cq_drain(&q);
    plat_thread_join(t);
}

int main(void) {
    run(16), run(4);
    CHECK(q.batch == 8192 && !q.watch_ns);   // few processors: long batches, a short watch
    cq_open(&q, 6);
    CHECK(q.batch == 64 && q.watch_ns == 60000);
    puts("calls between two threads: ok");
    return 0;
}
