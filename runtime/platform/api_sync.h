// Atomics, locks, condition variables, events (plat_sync*.c, plat_time_*.c for the deadline's clock).
#pragma once
#include <stdint.h>

// ---- atomics. Each is a full barrier. inc, dec and add return the new value; xadd, xchg, or and cas the one before.
#define PLAT_SC __ATOMIC_SEQ_CST
#define PLAT_ATOMICS(bits) \
    static inline int##bits##_t plat_add##bits(volatile int##bits##_t *p, int##bits##_t v) { return __atomic_add_fetch(p, v, PLAT_SC); } \
    static inline int##bits##_t plat_inc##bits(volatile int##bits##_t *p) { return plat_add##bits(p, 1); } \
    static inline int##bits##_t plat_dec##bits(volatile int##bits##_t *p) { return plat_add##bits(p, -1); } \
    static inline int##bits##_t plat_xadd##bits(volatile int##bits##_t *p, int##bits##_t v) { return __atomic_fetch_add(p, v, PLAT_SC); } \
    static inline int##bits##_t plat_or##bits(volatile int##bits##_t *p, int##bits##_t v) { return __atomic_fetch_or(p, v, PLAT_SC); } \
    static inline int##bits##_t plat_xchg##bits(volatile int##bits##_t *p, int##bits##_t v) { return __atomic_exchange_n(p, v, PLAT_SC); } \
    /* stores v if *p is expected; it did when the result is expected. Mind the order of the two. */ \
    static inline int##bits##_t plat_cas##bits(volatile int##bits##_t *p, int##bits##_t v, int##bits##_t expected) { \
        __atomic_compare_exchange_n(p, &expected, v, 0, PLAT_SC, PLAT_SC); \
        return expected;   /* on failure the builtin has put the found value there */ \
    }
PLAT_ATOMICS(32)
PLAT_ATOMICS(64)
#undef PLAT_ATOMICS
static inline void *plat_xchgp(void *volatile *p, void *v) { return __atomic_exchange_n(p, v, PLAT_SC); }
static inline void *plat_casp(void *volatile *p, void *v, void *expected) {
    __atomic_compare_exchange_n(p, &expected, v, 0, PLAT_SC, PLAT_SC);
    return expected;
}

// Everything below starts out unlocked, unset and unused when its bytes are 0, and holds nothing that must be freed.
// Whoever is let through a lock may free it once it has unlocked: an unlock does not touch it after letting others in.

// ---- a lock for one writer or many readers. A thread that holds it must not take it again, in either way.
typedef struct { void *p; } PlatMutex;
#define PLAT_MUTEX_INIT {0}
void plat_mutex_init(PlatMutex *m);
void plat_mutex_lock(PlatMutex *m);
void plat_mutex_unlock(PlatMutex *m);
int plat_mutex_trylock(PlatMutex *m);          // 1: taken
void plat_mutex_lock_shared(PlatMutex *m);     // as a reader
void plat_mutex_unlock_shared(PlatMutex *m);
int plat_mutex_trylock_shared(PlatMutex *m);   // 1: taken

// ---- condition variables. The caller holds m as its writer; it is free during the wait and held again after it. A wait
// may also end without a signal, so ask for the condition again.
typedef struct { void *p; } PlatCond;
#define PLAT_COND_INIT {0}
void plat_cond_init(PlatCond *c);
void plat_cond_signal(PlatCond *c);            // wakes one
void plat_cond_broadcast(PlatCond *c);         // wakes all
void plat_cond_wait(PlatCond *c, PlatMutex *m);
int plat_cond_wait_ns(PlatCond *c, PlatMutex *m, uint64_t ns);   // 0: the time was up. UINT64_MAX has no end
static inline int plat_cond_wait_ms(PlatCond *c, PlatMutex *m, uint32_t ms) { return plat_cond_wait_ns(c, m, ms * UINT64_C(1000000)); }

// ---- a lock whose holder may take it again. It is free after as many unlocks.
typedef struct {
    PlatMutex m;
    uint32_t owner, depth;   // the holder's thread id, or 0
} PlatRMutex;
#define PLAT_RMUTEX_INIT {PLAT_MUTEX_INIT, 0, 0}
void plat_rmutex_lock(PlatRMutex *m);
void plat_rmutex_unlock(PlatRMutex *m);
int plat_rmutex_trylock(PlatRMutex *m);        // 1: taken, or taken again

// ---- something that happens once: the first caller runs fn(arg); no caller returns before that has.
typedef struct { volatile int32_t state; } PlatOnce;
#define PLAT_ONCE_INIT {0}
void plat_once(PlatOnce *o, void (*fn)(void *arg), void *arg);

// ---- events. A manual one stays set, and lets everybody through, until it is reset. The other kind lets one waiter
// through for each time it is set and is unset by that; setting it twice before anybody waits counts once.
typedef struct {
    PlatMutex m;
    PlatCond c;
    int set, manual;
} PlatEvent;
void plat_event_init(PlatEvent *e, int manual, int initially_set);
void plat_event_set(PlatEvent *e);
void plat_event_reset(PlatEvent *e);
void plat_event_wait(PlatEvent *e);
int plat_event_wait_ns(PlatEvent *e, uint64_t ns);   // 1: let through; 0: the time was up
