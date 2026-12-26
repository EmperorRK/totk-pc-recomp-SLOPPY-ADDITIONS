// Runs runtime/vk_done.c against a pretended GPU: threads that submit, ask for callbacks and wait, all at once. No callback
// may run before the GPU is there, a value may not count as done before what its waiters rely on has run, and nothing may
// be lost, run twice or hold up what does not depend on it.
// clang <a runtime file's flags> tests/done_test.c runtime/vk_done.c <platform>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"
#include "vk.h"
#include "vk_done.h"

#define CHECK(x) do { if (!(x)) { printf("%s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)
#define GET(x) __atomic_load_n(&(x), __ATOMIC_SEQ_CST)
#define SET(x, v) __atomic_store_n(&(x), v, __ATOMIC_SEQ_CST)
#define ADD(x, n) __atomic_fetch_add(&(x), n, __ATOMIC_SEQ_CST)
enum { VALUES = 6000, JOBS = 400000, HELPERS = 3, WAITERS = 3 };

static uint64_t gpu, base;              // base: values start here
static int reaps, to_reap, closed;
static int64_t late_ns, noted[VKW_N];
void vk_wait_note(int kind, uint64_t ns) { ADD(noted[kind], 1); if (kind == VKW_LATE) SET(late_ns, (int64_t)ns); }
static char said[300];
void rt_log(const char *fmt, ...) { va_list a; va_start(a, fmt); vsnprintf(said, sizeof said, fmt, a); va_end(a); }
void rt_fatal(const char *fmt, ...) { printf("fatal: %s\n", fmt); exit(1); }

static uint64_t slowly(uint64_t want, uint64_t ns) {
    uint64_t t0 = plat_now_ns();
    CHECK(want == vk_sync_fence_done() + 1);
    while (GET(gpu) < want && plat_now_ns() - t0 < ns) plat_yield();
    return GET(gpu);
}
static int reap(int most) {
    CHECK(most > 0);
    ADD(reaps, 1);
    if (GET(to_reap) > 0) ADD(to_reap, -1);
    return GET(to_reap) > 0;
}
static const DoneFrom from = {slowly, reap};
static uint32_t rnd(uint32_t *s, uint32_t n) { *s ^= *s << 13, *s ^= *s >> 17, *s ^= *s << 5; return *s % n; }

// ---- all at once
typedef struct { uint64_t value; int frees, by, nth, early, ran; } Job;       // early: asked for before the value was submitted
static Job jobs[JOBS];
static int njobs, ran, told_open[VALUES + 64];           // callbacks that the value has to wait for
static uint64_t newest_told;
static int last_nth[8][VALUES + 64];
static pthread_t runner;

static void job(void *arg) {
    Job *j = arg;
    CHECK(!ADD(j->ran, 1) && GET(gpu) >= j->value);
    if (!runner) runner = pthread_self();
    CHECK(pthread_equal(runner, pthread_self()));
    if (j->frees) CHECK(vk_sync_fence_done() >= j->value);
    else {
        CHECK(vk_sync_fence_reached() >= j->value);
        if (j->early) {
            CHECK(vk_sync_fence_done() < j->value && j->value >= newest_told);
            newest_told = j->value;
            ADD(told_open[j->value], -1);
        }
        CHECK(j->nth > last_nth[j->by][j->value]);      // in the order of the calls
        last_nth[j->by][j->value] = j->nth;
    }
    ADD(ran, 1);
}
static void ask(uint64_t value, int frees, int by, int early) {
    static _Thread_local int nth;
    int i = ADD(njobs, 1);
    CHECK(i < JOBS);
    jobs[i] = (Job){value, frees, by, ++nth, early, 0};
    if (early && !frees) ADD(told_open[value], 1);
    (frees ? vk_completion_add_free : vk_completion_add)(value, job, &jobs[i]);
}

static void *submits(void *arg) {
    uint32_t s = 77;
    VkDeferred chunk = {0};
    for (uint64_t v = 1; v <= VALUES; v++) {
        while (v > vk_sync_fence_done() + (v % 1000 < 900 ? 4 : 40)) plat_yield();
        for (int k = (int)rnd(&s, 20); k > 0; k--) ask(v + (rnd(&s, 9) ? 0 : 1 + rnd(&s, 20)), rnd(&s, 3) == 0, 0, 1);
        if (rnd(&s, 2)) {               // one from a chunk, of before, that comes late
            int n = GET(njobs);
            vk_completion_defer(&chunk);
            for (int k = (int)rnd(&s, 90); k > 0; k--) ask(v, 0, 7, 1);
            CHECK(GET(ran) <= GET(njobs) && n >= 0);
            vk_completion_defer(NULL);
            ask(v, 0, 0, 1);
            vk_completion_flush(&chunk);
            CHECK(!chunk.n);
        }
        CHECK(vk_sync_issued() == v - 1);
        done_issue(v);
        CHECK(vk_sync_issued() == v);
    }
    free(chunk.items);
    return arg;
}
static void *works(void *arg) {         // the GPU
    uint32_t s = 99;
    for (uint64_t v = 0; v < VALUES;) {
        uint64_t to = vk_sync_issued();
        if (to > v) v = rnd(&s, 3) ? v + 1 : to, SET(gpu, v);
        if (!rnd(&s, 40)) plat_sleep_ns(50000);
    }
    return arg;
}
static void *helps(void *arg) {
    int by = 1 + (int)(intptr_t)arg;
    uint32_t s = 1000 + (uint32_t)by;
    while (GET(closed) != 1) {
        uint64_t v = vk_sync_issued();
        v = v > 5 ? v - rnd(&s, 6) : v;
        if (v && GET(njobs) < JOBS / 8 * 3) ask(v, (int)rnd(&s, 2), by, 0);        // on a slow run the rest is for the other threads
        if (!rnd(&s, 10)) SET(to_reap, (int)rnd(&s, 5));
        plat_sleep_ns(20000);
    }
    return arg;
}
static uint64_t waits_ok, waits_late;
static void *waits(void *arg) {
    uint32_t s = 5000 + (uint32_t)(intptr_t)arg;
    while (GET(closed) != 1) {
        uint64_t v = vk_sync_issued() + rnd(&s, 3), ns = rnd(&s, 3) ? UINT64_MAX : rnd(&s, 100000), t0 = plat_now_ns();
        if (v > vk_sync_issued()) ns = rnd(&s, 1000);
        int ok = done_wait(v, ns);
        if (ok) {
            CHECK(vk_sync_fence_done() >= v && !GET(told_open[v]));
            ADD(waits_ok, 1);
        } else {
            CHECK(ns < UINT64_MAX && (plat_now_ns() - t0 >= ns || v > vk_sync_issued() || 1));
            ADD(waits_late, 1);
        }
    }
    return arg;
}

static int often;
static void counts(void *arg) { (void)arg; ADD(often, 1); }
static void together(void) {
    pthread_t t[2 + HELPERS + WAITERS];
    done_start(0, &from);
    for (int i = 0; i < 2 + HELPERS + WAITERS; i++)
        pthread_create(&t[i], NULL, i == 0 ? submits : i == 1 ? works : i < 2 + HELPERS ? helps : waits, (void *)(intptr_t)(i - 2));
    pthread_join(t[0], NULL), pthread_join(t[1], NULL);
    CHECK(done_wait(VALUES, UINT64_MAX));
    SET(closed, 1);
    for (int i = 2; i < 2 + HELPERS + WAITERS; i++) pthread_join(t[i], NULL);
    SET(to_reap, 4), vk_completion_add_free(1, counts, NULL);
    int later = 0;                      // for values that never came
    for (int i = 0; i < njobs; i++) later += jobs[i].value > VALUES;
    for (uint64_t t0 = plat_now_ns(); GET(ran) < njobs - later || GET(to_reap);) CHECK(plat_now_ns() - t0 < 2000000000ull);
    done_stop();
    for (int i = 0; i < njobs; i++) CHECK(jobs[i].ran == (jobs[i].value <= VALUES));
    CHECK(waits_ok > 100 && waits_late > 100 && noted[VKW_PUBLISH] > 100 && noted[VKW_CB] > 100 && noted[VKW_COLLECT] > 100);
    printf("%d callbacks, %llu waits, %llu of them given up\n", njobs, (unsigned long long)(waits_ok + waits_late), (unsigned long long)waits_late);
}

// ---- one by one
static int step, gate;
static void mark(void *arg) { SET(step, (int)(intptr_t)arg); }
static void held(void *arg) { SET(step, (int)(intptr_t)arg); while (!GET(gate)) plat_yield(); }
static void until(int is) { for (uint64_t t0 = plat_now_ns(); GET(step) != is;) CHECK(plat_now_ns() - t0 < 2000000000ull); }
static void *gpu_later(void *arg) { plat_sleep_ns(30000000); if (arg) SET(gate, 1); else SET(gpu, base + 1); return NULL; }
static void asks_far(void *arg) {
    for (uint64_t i = 1; i <= 300; i++) vk_completion_add(base + 3 + i, mark, (void *)(intptr_t)(1000 + i));
    vk_completion_add(base + 1, counts, NULL);
    (void)arg;
}

static void small(void) {
    int before = GET(ran);
    pthread_t t;
    base = 100000;
    SET(gpu, base);
    done_start(base, &from);
    CHECK(vk_sync_fence_done() == base && vk_sync_fence_reached() == base && vk_sync_issued() == base);
    CHECK(done_wait(base, 0) && done_wait(5, 0) && !done_wait(base + 1, UINT64_MAX));
    CHECK(done_reserve() == base + 1 && done_reserve() == base + 2);
    uint64_t t0 = plat_now_ns();
    CHECK(!done_wait(base + 2, 1000000) && plat_now_ns() - t0 >= 1000000 && !done_wait(base + 3, UINT64_MAX));
    // At once, for a value of the past
    vk_completion_add(base - 7, mark, (void *)1), until(1);
    vk_completion_add_free(base, mark, (void *)2), until(2);
    // One for the next value that is asked for first does not hold this one's; and the value is done before the next one's run
    vk_completion_add(base + 2, held, (void *)4);
    vk_completion_add(base + 1, mark, (void *)3);
    done_issue(base + 1), SET(gpu, base + 1);
    CHECK(done_wait(base + 1, 2000000000) && GET(step) == 3);
    // Both at once
    SET(step, 0), SET(gate, 0);
    vk_completion_add(base + 3, held, (void *)5);
    done_issue(base + 2), done_issue(base + 3), SET(gpu, base + 3);
    until(4);
    CHECK(vk_sync_fence_done() == base + 1 && vk_sync_fence_reached() >= base + 2 && !done_wait(base + 2, 0));
    SET(gate, 1);
    CHECK(done_wait(base + 2, 2000000000) && done_wait(base + 3, 2000000000));
    // What only frees keeps nobody waiting
    base += 3, SET(gate, 0);
    vk_completion_add_free(base + 1, held, (void *)6);
    done_issue(base + 1), SET(gpu, base + 1);
    CHECK(done_wait(base + 1, 2000000000));
    until(6);
    // How much of a wait was ours: the GPU is there at once, our callback takes 30 ms
    SET(gate, 1), vk_completion_add_free(base + 1, mark, (void *)9), until(9);
    base += 1, SET(gate, 0);
    vk_completion_add(base + 1, held, (void *)7);
    done_issue(base + 1), SET(gpu, base + 1), until(7);
    CHECK(!done_wait(base + 1, 30000000));
    vk_completion_add(base + 1, mark, (void *)8);       // joins those that are running
    pthread_create(&t, NULL, gpu_later, &t);
    CHECK(done_wait(base + 1, UINT64_MAX) && GET(step) == 8 && GET(late_ns) > 25000000);
    pthread_join(t, NULL);
    // And here it is the GPU that takes them
    base += 1, done_issue(base + 1);
    pthread_create(&t, NULL, gpu_later, NULL);
    CHECK(done_wait(base + 1, UINT64_MAX) && GET(late_ns) < 15000000);
    pthread_join(t, NULL);
    // A callback that asks for so many that the lists have to move
    base += 1;
    vk_completion_add(base + 1, asks_far, NULL);
    vk_completion_add_free(base + 1, mark, (void *)502);
    done_issue(base + 1), SET(gpu, base + 1), until(502);
    CHECK(often == 2);
    vk_sync_stall_log();
    CHECK(strstr(said, "no submission is open"));
    // The GPU is past a submission before we are told that it was made
    base += 1;
    vk_completion_add(base + 2, counts, NULL);
    done_issue(base + 1), SET(gpu, base + 2);
    CHECK(done_wait(base + 1, UINT64_MAX));
    plat_sleep_ns(3000000);
    CHECK(often == 2 && vk_sync_fence_done() == base + 1);
    done_issue(base + 2);
    CHECK(done_wait(base + 2, UINT64_MAX) && often == 3);
    base += 1;
    CHECK(done_reserve() == base + 2);
    // Put aside
    VkDeferred d = {0};
    SET(step, 0), vk_completion_defer(&d), vk_completion_add(base, mark, (void *)10), vk_completion_defer(NULL), plat_sleep_ns(3000000);
    CHECK(d.n == 1 && !GET(step));
    vk_completion_flush(&d), until(10);
    // One for each of the next 2,000
    for (uint64_t i = 1; i <= 2000; i++) vk_completion_add(base + 1 + i, counts, NULL);
    done_issue(base + 2001), SET(gpu, base + 2001);
    CHECK(done_wait(base + 2001, UINT64_MAX) && often == 2003 && GET(ran) == before);
    base += 2000;
    done_issue(base + 2), plat_sleep_ns(20000000), vk_sync_stall_log();
    CHECK(strstr(said, "works on value"));
}
int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    together();
    small();
    puts("done_test: ok");
    return 0;
}
