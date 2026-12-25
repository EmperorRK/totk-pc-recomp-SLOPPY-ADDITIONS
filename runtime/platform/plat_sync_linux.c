// Locks and condition variables on Linux futexes (platform.h, "locks").
#include "plat_linux.h"
#include <linux/futex.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

// ---- the lock: one 32-bit word, 0 when free.
// Writers and readers sleep on the same word but under different futex bits, so a release can wake one writer without
// waking the rest. The rules that keep every sleeper reachable:
// - Nobody sleeps before its kind's waiting bit is in the word, and the kernel lets it sleep only while the word still
//   holds the value that made it wait.
// - Releasing a held writer lock is one exchange with 0. It wakes one writer and all readers, by the bits it took out.
// - A writer that slept takes the lock with WRITERS_WAIT set, because others may still sleep behind it: whoever is
//   woken last clears the bit with a wake that finds nobody.
// - A release touches the word once and afterwards only names its address to the kernel. The next holder may free the
//   lock at once.
// Readers stay out while a writer waits, so steady reading cannot keep a writer out.
#define WRITER 0x80000000u
#define WRITERS_WAIT 0x40000000u
#define READERS_WAIT 0x20000000u
#define READERS 0x1fffffffu   // the count of readers inside
enum { FOR_WRITERS = 1, FOR_READERS = 2 };   // futex bits
enum { SPINS = 64 };                         // looks at a taken lock before sleeping: most are held under a microsecond

static uint32_t *word(void *storage) { return storage; }

static long wait_while(uint32_t *w, uint32_t value, uint32_t bits, const struct timespec *deadline) {
    return syscall(SYS_futex, w, FUTEX_WAIT_BITSET_PRIVATE, value, deadline, NULL, bits);   // CLOCK_MONOTONIC
}

static void wake(uint32_t *w, int most, uint32_t bits) {
    int e = errno;
    syscall(SYS_futex, w, FUTEX_WAKE_BITSET_PRIVATE, most, NULL, NULL, bits);
    errno = e;
}

// Takes the lock by adding take to the word as soon as none of the bits in blocked are set.
static __attribute__((noinline)) void lock_slow(uint32_t *w, uint32_t blocked, uint32_t take, uint32_t waiting, uint32_t bits) {
    int e = errno, spins = 0;
    uint32_t slept = 0;
    for (;;) {
        uint32_t s = __atomic_load_n(w, __ATOMIC_RELAXED);
        if (!(s & blocked)) {
            if (__atomic_compare_exchange_n(w, &s, (s + take) | slept, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) break;
        } else if (spins < SPINS) {
            spins++;
            plat_pause();
        } else if ((s & waiting) ||
                   __atomic_compare_exchange_n(w, &s, s | waiting, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
            wait_while(w, s | waiting, bits, NULL);
            slept = waiting & WRITERS_WAIT;
            spins = 0;
        }
    }
    errno = e;
}

static int lock_try(uint32_t *w, uint32_t blocked, uint32_t take) {
    uint32_t s = __atomic_load_n(w, __ATOMIC_RELAXED);
    while (!(s & blocked))
        if (__atomic_compare_exchange_n(w, &s, s + take, 1, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) return 1;
    return 0;
}

void plat_mutex_init(PlatMutex *m) { m->p = NULL; }

int plat_mutex_trylock(PlatMutex *m) { return lock_try(word(m), WRITER | READERS, WRITER); }
int plat_mutex_trylock_shared(PlatMutex *m) { return lock_try(word(m), WRITER | WRITERS_WAIT, 1); }

void plat_mutex_lock(PlatMutex *m) {
    if (!plat_mutex_trylock(m)) lock_slow(word(m), WRITER | READERS, WRITER, WRITERS_WAIT, FOR_WRITERS);
}

void plat_mutex_lock_shared(PlatMutex *m) {
    if (!plat_mutex_trylock_shared(m)) lock_slow(word(m), WRITER | WRITERS_WAIT, 1, READERS_WAIT, FOR_READERS);
}

void plat_mutex_unlock(PlatMutex *m) {
    uint32_t had = __atomic_exchange_n(word(m), 0, __ATOMIC_RELEASE);
    if (had & WRITERS_WAIT) wake(word(m), 1, FOR_WRITERS);
    if (had & READERS_WAIT) wake(word(m), INT32_MAX, FOR_READERS);
}

// The last reader out leaves both waiting bits: the writer it wakes takes the lock with them, and its release wakes the
// readers. Sleeping readers need nothing here, since only a waiting writer keeps readers out of a lock others read.
void plat_mutex_unlock_shared(PlatMutex *m) {
    uint32_t left = __atomic_sub_fetch(word(m), 1, __ATOMIC_RELEASE);
    if (!(left & READERS) && (left & WRITERS_WAIT)) wake(word(m), 1, FOR_WRITERS);
}

// ---- the condition variable: a count of its signals. A waiter reads the count while it still holds the lock and the
// kernel lets it sleep only if the count has not moved, so a signal given after the lock was released is never missed.
// (Only 2^32 signals between those two steps could hide one.)
void plat_cond_init(PlatCond *c) { c->p = NULL; }

static int cond_wait(PlatCond *c, PlatMutex *m, const struct timespec *deadline) {
    uint32_t seen = __atomic_load_n(word(c), __ATOMIC_RELAXED);
    plat_mutex_unlock(m);
    int late = wait_while(word(c), seen, FUTEX_BITSET_MATCH_ANY, deadline) < 0 && errno == ETIMEDOUT;
    plat_mutex_lock(m);
    return !late;
}

void plat_cond_wait(PlatCond *c, PlatMutex *m) { cond_wait(c, m, NULL); }

int plat_cond_wait_ns(PlatCond *c, PlatMutex *m, uint64_t ns) {
    uint64_t end = plat_deadline_ns(ns);
    struct timespec at = {(time_t)(end / 1000000000u), (long)(end % 1000000000u)};
    return cond_wait(c, m, &at);
}

static void cond_wake(PlatCond *c, int most) {
    __atomic_fetch_add(word(c), 1, __ATOMIC_RELEASE);
    wake(word(c), most, FUTEX_BITSET_MATCH_ANY);
}

void plat_cond_signal(PlatCond *c) { cond_wake(c, 1); }
void plat_cond_broadcast(PlatCond *c) { cond_wake(c, INT32_MAX); }
