// Stress test of the platform layer's locks, condition variables, one-time initialisation and events.
// Usage: platform_sync_test [seconds per test] [name of one test]. tests/platform_test.py builds and runs it, also with
// planted faults. A test that stops making progress is a lost wake-up: the watchdog names it and ends the process with 3.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"

static double secs = 1.0;
static const char *now_running = "start";
static volatile int64_t progress;
static volatile int32_t failures;
static volatile int32_t stop;

#define CHECK(ok, ...) do { \
    if (!(ok) && plat_inc32(&failures) <= 20) { printf("FAIL %s: ", now_running); printf(__VA_ARGS__); puts(""); fflush(stdout); } \
} while (0)

static uint32_t rnd(uint32_t *s) {
    *s ^= *s << 13, *s ^= *s >> 17, *s ^= *s << 5;
    return *s;
}

static void watchdog(void *arg) {
    (void)arg;
    int64_t seen = -1;
    for (int still = 0;;) {
        plat_sleep_ms(500);
        int64_t p = plat_add64(&progress, 0);
        still = p == seen ? still + 1 : 0;
        seen = p;
        if (still >= 10) {
            printf("HANG %s: no progress for 5 s\n", now_running);
            fflush(stdout);
            plat_exit(3);
        }
    }
}

enum { MAX_THREADS = 32 };
static void run(PlatThreadFn fn, int n) {
    PlatThread *t[MAX_THREADS];
    stop = 0;
    for (int i = 0; i < n; i++) {
        t[i] = plat_thread_new(fn, (void *)(intptr_t)i, "sync test");
        if (!t[i]) { printf("FAIL cannot start a thread\n"); plat_exit(2); }
    }
    plat_sleep_ms((uint32_t)(secs * 1000));
    plat_xchg32(&stop, 1);
    for (int i = 0; i < n; i++) plat_thread_join(t[i]);
}

// ---- readers and writers: a writer is alone, readers never see half a write, try functions keep the same rules
static struct { PlatMutex m; volatile int32_t writers, readers; uint64_t a, pad[8], b; } rw;

static void rw_main(void *arg) {
    uint32_t s = 77777u * ((uint32_t)(intptr_t)arg + 1);
    while (!stop) {
        uint32_t r = rnd(&s) % 16;
        if (r < 5) {
            if (r == 0) {
                if (!plat_mutex_trylock(&rw.m)) continue;
            } else plat_mutex_lock(&rw.m);
            CHECK(plat_inc32(&rw.writers) == 1, "two writers inside");
            CHECK(plat_add32(&rw.readers, 0) == 0, "a reader beside a writer");
            rw.a++;
            for (int i = (int)(rnd(&s) % 60); i > 0; i--) plat_pause();
            rw.b++;
            plat_dec32(&rw.writers);
            plat_mutex_unlock(&rw.m);
        } else {
            if (r == 5) {
                if (!plat_mutex_trylock_shared(&rw.m)) continue;
            } else plat_mutex_lock_shared(&rw.m);
            plat_inc32(&rw.readers);
            CHECK(plat_add32(&rw.writers, 0) == 0, "a writer beside a reader");
            CHECK(rw.a == rw.b, "half a write seen");
            plat_dec32(&rw.readers);
            plat_mutex_unlock_shared(&rw.m);
        }
        plat_inc64(&progress);
    }
}

static void test_rw(void) {
    run(rw_main, 16);
    CHECK(rw.a == rw.b && rw.a, "counts %llu and %llu", (unsigned long long)rw.a, (unsigned long long)rw.b);
    CHECK(plat_mutex_trylock(&rw.m), "the lock is not free at the end");
    CHECK(!plat_mutex_trylock(&rw.m) && !plat_mutex_trylock_shared(&rw.m), "a held lock was given again");
    plat_mutex_unlock(&rw.m);
    CHECK(plat_mutex_trylock_shared(&rw.m) && plat_mutex_trylock_shared(&rw.m), "two readers do not fit");
    CHECK(!plat_mutex_trylock(&rw.m), "a writer beside two readers");
    plat_mutex_unlock_shared(&rw.m);
    CHECK(!plat_mutex_trylock(&rw.m), "a writer beside one reader");
    plat_mutex_unlock_shared(&rw.m);
    CHECK(plat_mutex_trylock(&rw.m), "the readers left the lock taken");
    plat_mutex_unlock(&rw.m);
}

// ---- readers all the time: a writer must still get in
static struct { PlatMutex m; volatile int64_t writes; } st;
static void starve_main(void *arg) {
    while (!stop) {
        if ((intptr_t)arg == 0) {
            plat_mutex_lock(&st.m);
            st.writes++;
            plat_mutex_unlock(&st.m);
            plat_inc64(&progress);
            plat_sleep_ns(100000);
        } else {
            plat_mutex_lock_shared(&st.m);
            for (int i = 0; i < 200; i++) plat_pause();
            plat_mutex_unlock_shared(&st.m);
        }
    }
}
static void test_starve(void) {
    // a busy machine lets the writer run seldom, a lock that starves it never
    for (int i = 0; i < 10 && st.writes <= secs * 100; i++) run(starve_main, 9);
    CHECK(st.writes > secs * 100, "only %lld writes beside steady readers", (long long)st.writes);
}

// ---- a bounded queue on two conditions, one signal per item: a lost signal stops it
enum { Q = 4 };
static struct { PlatMutex m; PlatCond not_empty, not_full; int n; int64_t in, out; } q;
static void queue_main(void *arg) {
    int producer = (intptr_t)arg & 1;
    for (;;) {
        plat_mutex_lock(&q.m);
        if (producer) {
            while (q.n == Q && !stop) plat_cond_wait(&q.not_full, &q.m);
            if (stop) break;
            q.n++, q.in++;
            plat_mutex_unlock(&q.m);
            plat_cond_signal(&q.not_empty);
        } else {
            while (!q.n && !stop) plat_cond_wait(&q.not_empty, &q.m);
            if (stop) break;
            q.n--, q.out++;
            plat_mutex_unlock(&q.m);
            plat_cond_signal(&q.not_full);
        }
        plat_inc64(&progress);
    }
    plat_mutex_unlock(&q.m);
    plat_cond_broadcast(&q.not_empty);
    plat_cond_broadcast(&q.not_full);
}
static void test_queue(void) {
    run(queue_main, 12);
    CHECK(q.in == q.out + q.n && q.in > 100, "in %lld, out %lld, left %d", (long long)q.in, (long long)q.out, q.n);
}

// ---- two threads take turns, one waiter at most: every single wake-up counts
static struct { PlatMutex m; PlatCond c[2]; int turn; } pp;
static void pingpong_main(void *arg) {
    int me = (int)(intptr_t)arg;
    while (!stop) {
        plat_mutex_lock(&pp.m);
        while (pp.turn != me && !stop) plat_cond_wait_ns(&pp.c[me], &pp.m, UINT64_MAX);
        pp.turn = !me;
        plat_cond_signal(&pp.c[!me]);
        plat_mutex_unlock(&pp.m);
        plat_inc64(&progress);
    }
}
static void test_pingpong(void) { run(pingpong_main, 2); }

// ---- broadcast: every waiter of a round goes on
static struct { PlatMutex m; PlatCond c; int at, round; } bar;
static void barrier_main(void *arg) {
    (void)arg;
    for (int go = 1; go;) {
        plat_mutex_lock(&bar.m);
        int r = bar.round;
        if (stop) go = 0, bar.round = -1000000;   // lets the others out
        if (bar.round < 0) go = 0, plat_cond_broadcast(&bar.c);
        else if (++bar.at == 8) bar.at = 0, bar.round++, plat_cond_broadcast(&bar.c);
        else while (bar.round == r) plat_cond_wait(&bar.c, &bar.m);
        plat_mutex_unlock(&bar.m);
        plat_inc64(&progress);
    }
}
static void test_barrier(void) { run(barrier_main, 8); }

// ---- timed waits: never early, 0 only on a timeout, "nearly forever" does not return at once
static struct { PlatMutex m; PlatCond c; } tw;
static void tw_signal(void *arg) {
    plat_sleep_ms((uint32_t)(uintptr_t)arg);
    plat_mutex_lock(&tw.m);
    plat_cond_signal(&tw.c);
    plat_mutex_unlock(&tw.m);
}
static void test_timed(void) {
    static const uint64_t len[] = {0, 1, 999, 100000, 1000000, 1500001, 16000000};
    int timeouts = 0;
    plat_mutex_lock(&tw.m);
    for (int k = 0; k < 5; k++)
        for (size_t i = 0; i < sizeof len / sizeof *len; i++) {
            uint64_t t0 = plat_now_ns();
            int r = plat_cond_wait_ns(&tw.c, &tw.m, len[i]);
            uint64_t d = plat_now_ns() - t0;
            // Windows' own condition variable may end a whole-millisecond wait a fraction of a clock tick early
            CHECK(r || d + 1000000 >= len[i], "a %llu ns wait timed out after %llu", (unsigned long long)len[i], (unsigned long long)d);
            // a starved thread comes back late; a wait in the wrong unit lasts 16 s
            CHECK(d < len[i] + 5000000000u, "a %llu ns wait took %llu", (unsigned long long)len[i], (unsigned long long)d);
            timeouts += !r;
            plat_inc64(&progress);
        }
    CHECK(timeouts > 25, "only %d of 35 waits nobody signalled say they timed out", timeouts);
    static const uint64_t forever[] = {UINT64_MAX, UINT64_MAX - 5, UINT64_MAX / 2, 5000000000000000ull};
    for (size_t i = 0; i < sizeof forever / sizeof *forever; i++) {
        PlatThread *t = plat_thread_new(tw_signal, (void *)(uintptr_t)60, "signal");
        uint64_t t0 = plat_now_ns();
        int r = plat_cond_wait_ns(&tw.c, &tw.m, forever[i]);
        CHECK(r && plat_now_ns() - t0 > 40000000, "a wait of %llu ns gave %d after %llu", (unsigned long long)forever[i], r,
              (unsigned long long)(plat_now_ns() - t0));
        plat_mutex_unlock(&tw.m);
        plat_thread_join(t);
        plat_mutex_lock(&tw.m);
        plat_inc64(&progress);
    }
    plat_mutex_unlock(&tw.m);
    PlatEvent e;
    plat_event_init(&e, 0, 0);
    uint64_t t0 = plat_now_ns();
    CHECK(!plat_event_wait_ns(&e, 3000000) && plat_now_ns() - t0 >= 3000000, "an event wait of 3 ms ended early");
    plat_event_set(&e);
    CHECK(plat_event_wait_ns(&e, 0) && !plat_event_wait_ns(&e, 0), "an auto-reset event did not reset");
    plat_event_init(&e, 1, 1);
    CHECK(plat_event_wait_ns(&e, 0) && plat_event_wait_ns(&e, 0), "a manual event reset itself");
    plat_event_reset(&e);
    CHECK(!plat_event_wait_ns(&e, 0), "a reset event is still set");
}
static PlatEvent far_event;
static void far_main(void *arg) { (void)arg; plat_sleep_ms(60); plat_event_set(&far_event); }
static void test_event_forever(void) {
    plat_event_init(&far_event, 0, 0);
    PlatThread *t = plat_thread_new(far_main, NULL, "far");
    CHECK(plat_event_wait_ns(&far_event, UINT64_MAX), "an endless event wait timed out");
    plat_thread_join(t);
}

// ---- events: an auto-reset one lets exactly one waiter through per set
static struct { PlatEvent go, done; volatile int64_t passed, sets; } ev;
static void event_main(void *arg) {
    if ((intptr_t)arg == 0) {
        while (!stop) {
            ev.sets++;
            plat_event_set(&ev.go);
            plat_event_wait(&ev.done);
            CHECK(stop || plat_add64(&ev.passed, 0) == ev.sets, "%lld passed on %lld sets", (long long)ev.passed, (long long)ev.sets);
            plat_inc64(&progress);
        }
        for (int i = 0; i < 4; i++) plat_event_set(&ev.go), plat_sleep_ms(2);
        return;
    }
    for (;;) {
        if ((intptr_t)arg & 1) plat_event_wait(&ev.go);
        else while (!plat_event_wait_ns(&ev.go, 700000) && !stop) {}
        if (stop) { plat_event_set(&ev.done), plat_event_set(&ev.go); return; }
        plat_inc64(&ev.passed);
        plat_event_set(&ev.done);
    }
}
static void test_event(void) {
    plat_event_init(&ev.go, 0, 0);
    plat_event_init(&ev.done, 0, 0);
    run(event_main, 4);
}

// ---- a lock may be freed by whoever holds it next: unlocking must not write to it afterwards. The last of several
// users fills the memory; a late write shows as a changed byte.
enum { SLOTS = 64 };
typedef struct { PlatMutex m; int left; uint64_t fill[2]; } Shared;
static Shared slot[SLOTS];
static PlatOnce unused;
static volatile int32_t slot_round[SLOTS];
static void late_main(void *arg) {
    int me = (int)(intptr_t)arg, group = me / 4;   // four threads share the slots of their group
    for (int r = 1; !stop; r++)
        for (int k = group; k < SLOTS; k += 4) {
            Shared *s = &slot[k];
            if (me % 4 == 0) {
                while (__atomic_load_n(&slot_round[k], __ATOMIC_ACQUIRE) != 0 && !stop) plat_pause();
                if (stop) return;
                memset(s, 0, sizeof *s);
                s->left = 4;
                plat_xchg32(&slot_round[k], r);
            } else {
                while (__atomic_load_n(&slot_round[k], __ATOMIC_ACQUIRE) != r && !stop) plat_pause();
                if (stop) return;
            }
            plat_mutex_lock(&s->m);
            for (int i = 0; i < 40; i++) plat_pause();
            int last = --s->left == 0;
            plat_mutex_unlock(&s->m);
            if (last) {
                memset(s, 0xff, sizeof *s);   // "freed"
                for (int i = 0; i < 400; i++) plat_pause();
                for (size_t i = 0; i < sizeof *s; i++) CHECK(((volatile uint8_t *)s)[i] == 0xff, "byte %d of a freed lock was written", (int)i);
                plat_xchg32(&slot_round[k], 0);
                plat_inc64(&progress);
            }
        }
}
static void test_late_write(void) { (void)unused; run(late_main, 16); }

// ---- recursive lock
static struct { PlatRMutex m; uint64_t a, b; } rm;
static void rmutex_main(void *arg) {
    uint32_t s = 991u * ((uint32_t)(intptr_t)arg + 1);
    while (!stop) {
        int depth = 1 + (int)(rnd(&s) % 4);
        if (rnd(&s) % 3 == 0) {
            if (!plat_rmutex_trylock(&rm.m)) continue;
        } else plat_rmutex_lock(&rm.m);
        for (int i = 1; i < depth; i++) {
            if (i & 1) CHECK(plat_rmutex_trylock(&rm.m), "the holder was refused");
            else plat_rmutex_lock(&rm.m);
        }
        rm.a++;
        for (int i = 1; i < depth; i++) plat_rmutex_unlock(&rm.m);
        rm.b++;
        CHECK(rm.a == rm.b, "two holders of a recursive lock");
        plat_rmutex_unlock(&rm.m);
        plat_inc64(&progress);
    }
}
static void test_rmutex(void) { run(rmutex_main, 8); CHECK(rm.a == rm.b && rm.a, "no turns"); }

// ---- one-time initialisation
enum { ONCES = 20000 };
static struct { PlatOnce o; volatile int32_t runs, value; } *once;
static void once_fn(void *arg) {
    int i = (int)(intptr_t)arg;
    plat_inc32(&once[i].runs);
    if (i % 64 == 0) plat_yield();
    once[i].value = i + 1;
}
static void once_main(void *arg) {
    (void)arg;
    for (int i = 0; i < ONCES; i++) {
        plat_once(&once[i].o, once_fn, (void *)(intptr_t)i);
        CHECK(once[i].value == i + 1, "went on before the initialiser finished");
        plat_inc64(&progress);
    }
}
static void test_once(void) {
    once = calloc(ONCES, sizeof *once);
    PlatThread *t[12];
    for (int i = 0; i < 12; i++) t[i] = plat_thread_new(once_main, NULL, "once");
    for (int i = 0; i < 12; i++) plat_thread_join(t[i]);
    for (int i = 0; i < ONCES; i++) CHECK(once[i].runs == 1, "an initialiser ran %d times", once[i].runs);
}

int main(int argc, char **argv) {
    static const struct { const char *name; void (*fn)(void); } tests[] = {
        {"rw", test_rw}, {"starve", test_starve}, {"queue", test_queue}, {"pingpong", test_pingpong},
        {"barrier", test_barrier}, {"timed", test_timed}, {"event_forever", test_event_forever}, {"event", test_event},
        {"late_write", test_late_write}, {"rmutex", test_rmutex}, {"once", test_once}};
    if (argc > 1) secs = atof(argv[1]);
    plat_timer_1ms();
    plat_thread_spawn(watchdog, NULL, "watchdog", 0);
    for (size_t i = 0; i < sizeof tests / sizeof *tests; i++) {
        if (argc > 2 && strcmp(argv[2], tests[i].name)) continue;
        now_running = tests[i].name;
        int before = failures;
        int64_t p0 = progress;
        uint64_t t0 = plat_now_ns();
        tests[i].fn();
        printf("%-14s %s  %lld steps, %.2f s\n", tests[i].name, failures == before ? "ok" : "FAILED",
               (long long)(progress - p0), (double)(plat_now_ns() - t0) / 1e9);
        fflush(stdout);
    }
    return failures ? 1 : 0;
}
