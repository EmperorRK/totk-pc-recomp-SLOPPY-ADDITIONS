// The parts of platform.h that need only its locks and clock, the same on every system: the recursive lock, one-time
// initialisation and events.
#include "platform.h"

// ---- recursive lock. owner is a thread id or 0. A thread can read its own id there only if it wrote it, so a relaxed
// read is enough to tell "mine" from "not mine"; depth belongs to the owner.
static int held_by_me(PlatRMutex *m, uint32_t me) { return __atomic_load_n(&m->owner, __ATOMIC_RELAXED) == me; }

static void take(PlatRMutex *m, uint32_t me) {
    m->depth = 1;
    __atomic_store_n(&m->owner, me, __ATOMIC_RELAXED);
}

void plat_rmutex_lock(PlatRMutex *m) {
    uint32_t me = plat_thread_id();
    if (held_by_me(m, me)) {
        m->depth++;
    } else {
        plat_mutex_lock(&m->m);
        take(m, me);
    }
}

int plat_rmutex_trylock(PlatRMutex *m) {
    uint32_t me = plat_thread_id();
    if (held_by_me(m, me)) m->depth++;
    else if (plat_mutex_trylock(&m->m)) take(m, me);
    else return 0;
    return 1;
}

void plat_rmutex_unlock(PlatRMutex *m) {
    if (--m->depth) return;
    __atomic_store_n(&m->owner, 0, __ATOMIC_RELAXED);
    plat_mutex_unlock(&m->m);
}

// ---- one-time initialisation. Threads that come while the initialiser runs mark that they wait and sleep on a
// condition all PlatOnce share; an initialiser nobody waited for finishes without touching it.
enum { ONCE_NEW, ONCE_RUNNING, ONCE_AWAITED, ONCE_DONE };
static PlatMutex once_lock = PLAT_MUTEX_INIT;
static PlatCond once_finished = PLAT_COND_INIT;

void plat_once(PlatOnce *o, void (*fn)(void *arg), void *arg) {
    if (__atomic_load_n(&o->state, __ATOMIC_ACQUIRE) == ONCE_DONE) return;
    if (plat_cas32(&o->state, ONCE_RUNNING, ONCE_NEW) == ONCE_NEW) {
        fn(arg);
        if (plat_xchg32(&o->state, ONCE_DONE) == ONCE_AWAITED) {
            plat_mutex_lock(&once_lock);   // a waiter is asleep by now, or will see ONCE_DONE
            plat_cond_broadcast(&once_finished);
            plat_mutex_unlock(&once_lock);
        }
        return;
    }
    plat_mutex_lock(&once_lock);
    for (;;) {
        int32_t was = plat_cas32(&o->state, ONCE_AWAITED, ONCE_RUNNING);
        if (was == ONCE_DONE) break;
        plat_cond_wait(&once_finished, &once_lock);
    }
    plat_mutex_unlock(&once_lock);
}

// ---- events. The signal is given inside the lock, and the unlock is the last touch: a waiter that got through may
// free the event.
void plat_event_init(PlatEvent *e, int manual, int initially_set) {
    *e = (PlatEvent){.set = initially_set, .manual = manual};
}

void plat_event_set(PlatEvent *e) {
    plat_mutex_lock(&e->m);
    if (!e->set) {   // a set event has no sleepers that a signal has not already been given for
        e->set = 1;
        (e->manual ? plat_cond_broadcast : plat_cond_signal)(&e->c);
    }
    plat_mutex_unlock(&e->m);
}

void plat_event_reset(PlatEvent *e) {
    plat_mutex_lock(&e->m);
    e->set = 0;
    plat_mutex_unlock(&e->m);
}

int plat_event_wait_ns(PlatEvent *e, uint64_t ns) {
    uint64_t end = ns ? plat_deadline_ns(ns) : 0, now;
    plat_mutex_lock(&e->m);
    while (!e->set && end && (now = plat_now_ns()) < end) plat_cond_wait_ns(&e->c, &e->m, end - now);
    int got = e->set;
    if (!e->manual) e->set = 0;
    plat_mutex_unlock(&e->m);
    return got;
}

void plat_event_wait(PlatEvent *e) {
    while (!plat_event_wait_ns(e, UINT64_MAX)) {}
}
