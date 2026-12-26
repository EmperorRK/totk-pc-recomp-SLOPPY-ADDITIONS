// The queue of the replay thread (runtime/vk_replayq.c): jobs run once, in the order they were put, on one thread; each
// wait returns when what it waits for is done and no sooner, and not for what came later; the questions about ranges are
// true from the moment a job is put until it is done; the game's core is given up around a drain, without the lock held.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"
#include "vk.h"
#include "vk_replayq.h"

#define CHECK(c) ((c) ? (void)0 : (printf("replayq_test.c:%d: %s\n", __LINE__, #c), fflush(stdout), _Exit(1)))
#define GET(x) __atomic_load_n(&(x), __ATOMIC_SEQ_CST)
#define SET(x, v) __atomic_store_n(&(x), v, __ATOMIC_SEQ_CST)
#define MS UINT64_C(1000000)

// ---- what lies around the module
static char said[4096];
void rt_log(const char *f, ...) {
    va_list a;
    va_start(a, f);
    vsnprintf(said, sizeof said, f, a);
    va_end(a);
}
void rt_fatal(const char *f, ...) { printf("fatal: %s\n", f); fflush(stdout); _Exit(2); }
uint64_t kern_now_ns(void) { return plat_now_ns(); }
static int replaying, role = -1, drains;
void perf_replay_thread(void) { SET(replaying, (int)plat_thread_id()); }
void perf_core_thread(int r) { SET(role, r); }
uint64_t perf_begin(void) { return 7; }
void perf_end(int kind, uint64_t t0) { CHECK(kind == PERF_DRAIN && t0 == 7); __atomic_add_fetch(&drains, 1, __ATOMIC_SEQ_CST); }
static uint64_t reserved;
uint64_t vk_sync_reserve(void) { return __atomic_add_fetch(&reserved, 1, __ATOMIC_SEQ_CST); }
// The game's virtual core: one thread at a time. A thread that has it may want the queue, so nobody may take it back
// with the queue's lock held.
static PlatMutex core = PLAT_MUTEX_INIT;
static _Thread_local int has_core;
static int given;
int kern_core_away(void) {
    if (!has_core) return 0;
    has_core = 0;
    plat_mutex_unlock(&core);
    __atomic_add_fetch(&given, 1, __ATOMIC_SEQ_CST);
    return 1;
}
void kern_core_back(int *away) { if (*away) plat_mutex_lock(&core), has_core = 1, *away = 0; }

// ---- jobs
typedef struct { ReplayJob q; uint64_t order, guard; int *hold; } Job;   // hold: runs until it is 0
static uint64_t next_order, ran, last_value;
static int busy;
static void run(ReplayJob *q) {
    Job *j = (Job *)q;
    CHECK((int)plat_thread_id() == GET(replaying));
    CHECK(__atomic_add_fetch(&busy, 1, __ATOMIC_SEQ_CST) == 1);
    CHECK(j->order == ran && j->guard == j->order * 3 + 1);
    if (q->value) CHECK(q->value == last_value + 1), last_value = q->value;
    while (j->hold && GET(*j->hold)) plat_yield();
    __atomic_sub_fetch(&busy, 1, __ATOMIC_SEQ_CST);
    SET(ran, ran + 1);
}
static Job *job(int kind, int *hold) {
    Job *j = calloc(1, sizeof *j);
    j->q.kind = kind, j->q.run = run, j->hold = hold;
    return j;
}
static uint64_t give(Job *j) {   // one thread at a time
    j->order = next_order, j->guard = next_order * 3 + 1, next_order++;
    return rq_put(&j->q);
}
static uint64_t put(int kind, int *hold) { return give(job(kind, hold)); }
static void put_range(int kind, uint64_t lo, uint64_t hi, const void *pool, int physical, uint64_t staged, int *hold) {
    Job *j = job(kind, hold);
    j->q.lo = lo, j->q.hi = hi, j->q.pool = pool, j->q.physical = physical, j->q.staged = staged;
    give(j);
}

static void let_go(void *hold) { plat_sleep_ns(30 * MS), SET(*(int *)hold, 0); }
static void later(int *hold) { CHECK(plat_thread_spawn(let_go, hold, "later", 0)); }

static void order(void) {
    uint64_t want = GET(reserved);
    rq_drain(RW_FINISH);   // nothing yet
    for (int i = 0; i < 60000; i++) {
        int kind = i % 5;
        uint64_t v = put(kind, NULL);
        CHECK(v == (kind == RQ_SUBMIT || kind == RQ_PRESENT ? ++want : 0));
        if (i % 997 == 0) rq_drain(RW_FINISH), CHECK(GET(ran) == next_order);
    }
    rq_drain(RW_FINISH);
    CHECK(GET(ran) == next_order && role == PCORE_REPLAY);
}

static void waits(void) {
    int hold = 1, hold2 = 1;
    put_range(RQ_TEXELS, 0x100, 0x200, NULL, 0, 0, &hold);   // the first of its kind
    CHECK(rq_over(RQ_TEXELS, 0x100, 0x200, NULL, 0));
    SET(hold, 0);
    rq_drain(RW_FINISH);
    SET(hold, 1);
    CHECK(rq_submits_done() == 0);
    Job *s = job(RQ_SUBMIT, &hold);
    s->q.number = 41;
    uint64_t v = give(s);
    put(RQ_PLAIN, &hold2);   // what comes after the submission is not waited for
    CHECK(rq_submits_done() != 41);
    later(&hold);
    uint64_t before = next_order - 2;
    CHECK(GET(ran) == before);
    rq_until_value(v);
    CHECK(GET(ran) == before + 1 && rq_submits_done() == 41);
    rq_until_value(v - 1);
    SET(hold2, 0);
    rq_drain(RW_FINISH);
    rq_until_value(v);   // still so after jobs that signal nothing

    // One frame ahead: a present is put once the one before it was done, however much else waits.
    SET(hold, 1), SET(hold2, 1);
    rq_frame();
    put(RQ_PRESENT, &hold);
    put(RQ_PLAIN, &hold2);
    later(&hold);
    int d = GET(drains);
    before = next_order - 2;
    rq_frame();
    CHECK(GET(hold) == 0 && GET(ran) == before + 1 && GET(drains) == d + 1);
    rq_frame();
    CHECK(GET(drains) == d + 1);   // no wait
    SET(hold2, 0);
    rq_drain(RW_FINISH);

    // Releases are no frames: they give no room.
    SET(hold, 1);
    put(RQ_PLAIN, NULL), put(RQ_SUBMIT, NULL);
    put(RQ_PRESENT, &hold);
    later(&hold);
    rq_frame();
    CHECK(GET(hold) == 0);
    rq_drain(RW_FINISH);
}

static int stop_putting, putting;
static void keep_putting(void *arg) {   // another thread of the game, which never lets the queue run empty
    (void)arg;
    while (!GET(stop_putting)) {
        while (next_order - GET(ran) > 8 && !GET(stop_putting)) plat_yield();
        put(RQ_SUBMIT, NULL);
    }
    SET(putting, 0);
}
static void not_starved(void) {
    SET(putting, 1);
    CHECK(plat_thread_spawn(keep_putting, NULL, "putter", 0));
    uint64_t t0 = plat_now_ns();
    for (int i = 0; i < 200; i++) {
        uint64_t seen = GET(ran);
        rq_drain(RW_FINISH);
        CHECK(GET(ran) >= seen);
    }
    CHECK(plat_now_ns() - t0 < 5000 * MS);
    SET(stop_putting, 1);
    while (GET(putting)) plat_yield();
    rq_drain(RW_FINISH);
}

// Submissions of several threads at once: each value belongs to the place in the queue.
static uint64_t seen_value;
static int racing;
static void run_race(ReplayJob *q) {
    CHECK(q->value > seen_value);
    seen_value = q->value;
}
static void race(void *arg) {
    (void)arg;
    for (int i = 0; i < 20000; i++) {
        ReplayJob *q = calloc(1, sizeof *q);
        q->kind = RQ_SUBMIT, q->run = run_race;
        CHECK(rq_put(q));
    }
    __atomic_sub_fetch(&racing, 1, __ATOMIC_SEQ_CST);
}
static void raced(void) {
    SET(racing, 4);
    for (int i = 0; i < 4; i++) CHECK(plat_thread_spawn(race, NULL, "racer", 0));
    while (GET(racing)) plat_yield();
    rq_drain(RW_FINISH);
    CHECK(seen_value == GET(reserved));
}

static int other_ran;
static void with_core(void *hold) {   // needs the core, then the queue, then lets the held job end
    int away = 1;
    kern_core_back(&away);
    CHECK(rq_staged() == 0);
    rq_waited(RW_READ, 0);
    SET(other_ran, 1);
    plat_sleep_ns(5 * MS);
    SET(*(int *)hold, 0);
    plat_sleep_ns(20 * MS);
    for (int i = 0; i < 2000; i++) rq_waited(RW_READ, 0), plat_yield();   // still has it when the drain is over
    kern_core_away();
}
static void core_given(void) {
    int hold = 1, away = 1, g = GET(given);
    kern_core_back(&away);
    rq_drain(RW_FINISH);
    CHECK(has_core && GET(given) == g);   // nothing to wait for: the core stays
    put(RQ_PLAIN, &hold);
    CHECK(plat_thread_spawn(with_core, &hold, "other", 0));
    rq_drain(RW_FINISH);
    CHECK(GET(other_ran) && has_core && GET(ran) == next_order);
    kern_core_away();
}

static uint64_t asked_lo, asked_bytes;
static int answer;
static int of(uint64_t lo, uint64_t bytes) { asked_lo = lo, asked_bytes = bytes; return answer; }
static void ranges(void) {
    int hold = 1, x = 0, y = 0, pools[2] = {0};
    rq_log(0);
    CHECK(!rq_over(RQ_TEARDOWN, 0, ~0ull, NULL, 1) && !rq_any(RQ_TEARDOWN, of));
    put(RQ_PLAIN, &hold);
    put_range(RQ_TEARDOWN, 0x1000, 0x2000, &pools[0], 0, 0, NULL);
    put_range(RQ_TEXELS, 0x5000, 0x6000, NULL, 0, 3 << 20, NULL);
    put_range(RQ_TEXELS, 0x7000, 0x7001, NULL, 0, 1 << 20, NULL);
    CHECK(rq_over(RQ_TEARDOWN, 0x1000, 0x1001, NULL, 0) && rq_over(RQ_TEARDOWN, 0x1fff, 0x9000, NULL, 0));
    CHECK(rq_over(RQ_TEARDOWN, 0, 0x1001, NULL, 0) && rq_over(RQ_TEARDOWN, 0, 0x9000, NULL, 0));
    CHECK(!rq_over(RQ_TEARDOWN, 0x2000, 0x9000, NULL, 0) && !rq_over(RQ_TEARDOWN, 0, 0x1000, NULL, 0));
    CHECK(rq_over(RQ_TEARDOWN, 0x9000, 0x9001, &pools[0], 0) && !rq_over(RQ_TEARDOWN, 0x9000, 0x9001, &pools[1], 0));
    CHECK(!rq_over(RQ_TEARDOWN, 0x9000, 0x9001, NULL, 1));   // the pool is no physical one
    CHECK(!rq_over(RQ_TEARDOWN, 0x5000, 0x6000, NULL, 0) && !rq_over(RQ_TEXELS, 0x1000, 0x2000, NULL, 0));
    CHECK(rq_over(RQ_TEXELS, 0x5fff, 0x6000, NULL, 0) && rq_over(RQ_TEXELS, 0x7000, 0x7001, NULL, 0));
    answer = 0;
    CHECK(!rq_any(RQ_TEARDOWN, of) && asked_lo == 0x1000 && asked_bytes == 0x1000);
    answer = 1;
    CHECK(rq_any(RQ_TEXELS, of) && asked_lo == 0x5000 && rq_staged() == 4 << 20);
    put_range(RQ_TEARDOWN, 0x100000, 0x200000, &x, 1, 0, NULL);
    CHECK(rq_over(RQ_TEARDOWN, 0x9000, 0x9001, NULL, 1) && !rq_over(RQ_TEARDOWN, 0x9000, 0x9001, &y, 0));
    rq_log(1800);
    CHECK(strstr(said, "at frame 1800:") && strstr(said, "queued now/most: pool_fini 2/2, write_texels 2/2 (4.0/4.0 MiB staging)"));
    SET(hold, 0);
    rq_drain(RW_FINISH);
    CHECK(!rq_over(RQ_TEARDOWN, 0, ~0ull, &x, 1) && !rq_over(RQ_TEXELS, 0, ~0ull, NULL, 1) && !rq_any(RQ_TEXELS, of) && !rq_staged());
    // A job counts until it was done, not only until it was begun.
    SET(hold, 1);
    put_range(RQ_TEARDOWN, 0x1000, 0x2000, &x, 0, 0, &hold);
    while (!GET(busy)) plat_yield();
    CHECK(rq_over(RQ_TEARDOWN, 0x1000, 0x2000, NULL, 0));
    later(&hold);
    rq_drain(RW_INIT_OVER_FINI);
    CHECK(!GET(hold) && !rq_over(RQ_TEARDOWN, 0x1000, 0x2000, NULL, 0));
}

static void log_lines(void) {
    rq_log(3600);
    CHECK(strstr(said, "queue at frame 3600:") && strstr(said, "queued now/most: pool_fini 0/2, write_texels 0/2 (0.0/4.0"));
    rq_log(5400);   // since the last line: nothing
    CHECK(!strstr(said, "calls") && strstr(said, "pool_fini 0/0, write_texels 0/0 (0.0/0.0"));
    int hold = 1;
    rq_waited(RW_READ, 0), rq_waited(RW_READ, 2500000), rq_waited(RW_READ, 1000000);
    rq_drain(RW_STAGING);
    put(RQ_PLAIN, &hold), later(&hold);
    rq_drain(RW_STAGING);
    rq_log(7200);
    double ms;
    const char *cap = strstr(said, " write_texels staging cap 2 calls, 1 waited ");
    CHECK(strstr(said, " read_texels (writer fence) 3 calls, 2 waited 3.5 ms;") && cap);
    CHECK(sscanf(cap, " write_texels staging cap 2 calls, 1 waited %lf ms;", &ms) == 1 && ms > 25 && ms < 2000);
    CHECK(!strstr(said, "finish"));
    rq_log_run(7300);
    CHECK(strstr(said, "queue over the run to frame 7300:") && strstr(said, " finish ") && strstr(said, " pool_init over a queued pool_fini 1 calls, 1 waited"));
}

int main(void) {
    rq_log_run(1);
    CHECK(!said[0] && !replaying);   // never used: no line, no thread
    waits();
    order();
    not_starved();
    raced();
    core_given();
    ranges();
    log_lines();
    printf("%llu jobs in order, waits, ranges, the log\n", (unsigned long long)ran);
    return 0;
}
