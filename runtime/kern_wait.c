// Threads that wait for each other: how a wait begins and ends, and the three things of the SDK that are built on it, all of
// which are words in the guest's memory. The SDK changes these words itself as long as nobody has to wait, and calls the kernel
// only when someone does or may.
//
//   mutex               the owner's handle, and bit 30 if others wait; 0 is free
//   condition variable  1 if threads wait on it (the SDK does not call the kernel to signal one that is 0)
//   address arbiter     any value; the kernel compares it before a thread waits, and may change it when it is signalled
//
// Who waits is served by priority, equals in the order they came.
#include <stdlib.h>

#include "cfg.h"
#include "kern_int.h"

#define WAITERS KERN_WAITERS_BIT

// ---------------------------------------------------------------- mutexes with waiters

// A record for each mutex that threads wait for, as long as they do. It belongs to the owner's list, and moves with the mutex: the
// threads that wait are looking at their own data all the time and are left alone.
struct Contended {
    uint64_t mutex;
    RtThread *waiters;                 // the best first
    RtThread *owner;                   // or NULL, if the guest's word names no thread
    Contended *next_owned, **owned_link;
    Contended *next;                   // in its list by address, or of unused ones
};
enum { QUEUES = 256 };
static Contended *contended[QUEUES], *unused;
static uint32_t slot(uint64_t at) { return (at >> 2 ^ at >> 9 ^ at >> 17) % QUEUES; }

static Contended *find_contended(uint64_t mutex) {
    Contended *m = contended[slot(mutex)];
    while (m && m->mutex != mutex) m = m->next;
    return m;
}

static void set_owner(Contended *m, RtThread *owner) {
    if (m->owner) {
        *m->owned_link = m->next_owned;
        if (m->next_owned) m->next_owned->owned_link = m->owned_link;
    }
    m->owner = owner;
    if (!owner) return;
    m->next_owned = owner->contended;
    m->owned_link = &owner->contended;
    if (m->next_owned) m->next_owned->owned_link = &m->next_owned;
    owner->contended = m;
}

static Contended *contend(uint64_t mutex, uint32_t owner) {
    Contended *m = find_contended(mutex);
    if (m) return m;
    m = unused ? unused : malloc(sizeof *m);
    if (!m) rt_fatal("kernel: no memory for a mutex");
    if (unused) unused = m->next;
    *m = (Contended){.mutex = mutex, .next = contended[slot(mutex)]};
    contended[slot(mutex)] = m;
    set_owner(m, handle_get(owner, A_THREAD));
    return m;
}

static void forget_contended(Contended *m) {
    set_owner(m, NULL);
    Contended **p = &contended[slot(m->mutex)];
    while (*p != m) p = &(*p)->next;
    *p = m->next;
    m->next = unused;
    unused = m;
}

void mutexes_leave(RtThread *t) {
    while (t->contended) set_owner(t->contended, NULL);
}

// ---------------------------------------------------------------- the queues

// By address, so that a signal looks at few threads. Each is in the order in which its threads are served. Addresses that fall
// together share one.
static RtThread *queues[QUEUES], *in_sync;

static RtThread **queue_for(int kind, uint64_t at) { return kind == KERN_WAIT_SYNC ? &in_sync : &queues[slot(at)]; }

static void enqueue(RtThread *t) {
    struct Wait *w = &t->wait;
    RtThread **p = w->in ? &w->in->waiters : queue_for(w->kind, w->at);
    while (*p && (*p)->wait.rank < w->rank) p = &(*p)->wait.next;
    w->next = *p;
    w->link = p;
    if (w->next) w->next->wait.link = &w->next;
    *p = t;
}

static void unlink_waiter(struct Wait *w) {
    *w->link = w->next;
    if (w->next) w->next->wait.link = w->link;
}

static void dequeue(RtThread *t) {
    unlink_waiter(&t->wait);
    Contended *m = t->wait.in;
    t->wait.in = NULL;
    if (m && !m->waiters) forget_contended(m);
}

// owner: the handle in the mutex, for KERN_WAIT_LOCK
static void enter(RtThread *t, int kind, uint64_t at, uint32_t owner) {
    t->wait.in = kind == KERN_WAIT_LOCK ? contend(at, owner) : NULL;
    t->wait.kind = kind;
    t->wait.at = at;
    t->wait.rank = (uint64_t)t->priority << 56 | kern_number();
    enqueue(t);
    if (t->wait.in && t->wait.in->owner && t->wait.in->owner->arrival) core_ask();   // it counts for more now
}

void wait_requeue(RtThread *t) {
    if (!t->wait.kind) return;
    unlink_waiter(&t->wait);
    t->wait.rank = (uint64_t)t->priority << 56 | t->wait.rank << 8 >> 8;
    enqueue(t);
}

// The best thread that waits for this, from t on
static RtThread *next_for(RtThread *t, int kind, uint64_t at) {
    while (t && (t->wait.at != at || t->wait.kind != kind)) t = t->wait.next;
    return t;
}
static RtThread *first_for(int kind, uint64_t at) { return next_for(*queue_for(kind, at), kind, at); }
RtThread *wait_first(int kind) { return *queue_for(kind, 0); }

// ---------------------------------------------------------------- lent priorities

// A thread that owns a mutex counts as much as the best one that waits for it. Otherwise the better thread would take the core
// away from the one it waits for.
static int lent(const RtThread *t, int depth) {
    int best = t->priority;
    if (depth)   // threads that lock each other out make a circle
        for (const Contended *m = t->contended; m; m = m->next_owned)
            for (const RtThread *w = m->waiters; w; w = w->wait.next) {
                int p = lent(w, depth - 1);
                if (p < best) best = p;
            }
    return best;
}
int thread_priority(const RtThread *t) { return !t->contended || !kern_inherits ? t->priority : lent(t, 8); }

// ---------------------------------------------------------------- waiting

// Most waits end within microseconds, and waking a thread that the system put to sleep takes 4 to 12. So a thread first looks
// for a while whether its wait is over. That needs a processor of its own.
uint64_t poll_time(void) {
    static uint64_t ns = UINT64_MAX;
    if (__builtin_expect(ns != UINT64_MAX, 1)) return ns;
    enum { DEFAULT_US = 20, FEWEST_PROCESSORS = 6 };
    const char *setting = cfg_get("TOTK_KSPIN_US");
    long long us = setting && *setting ? atoll(setting) : DEFAULT_US;
    uint32_t processors = plat_cpu_usable();
    if (us < 0 || processors < FEWEST_PROCESSORS) us = 0;
    rt_log("kernel: waits poll %lld us before they sleep (TOTK_KSPIN_US, %u logical processors)", us, processors);
    return ns = (uint64_t)us * 1000;
}

int kern_poll(const int *value, int least, uint64_t ns) {
    enum { LOOKS_PER_TIME = 32 };
    if (!ns) return *value >= least;
    uint64_t end = kern_now_ns() + ns;
    int there;
    kern_unlock();
    do {
        for (int i = 0; !(there = __atomic_load_n(value, __ATOMIC_ACQUIRE) >= least) && i < LOOKS_PER_TIME; i++) plat_pause();
    } while (!there && kern_now_ns() < end);
    kern_lock();
    return there;
}

static int doing_in(int kind) {
    static const uint8_t doing[] = {[KERN_WAIT_LOCK] = IS_IN_LOCK, [KERN_WAIT_CONDVAR] = IS_IN_CONDVAR, [KERN_WAIT_ADDRESS] = IS_IN_ARBITER,
                                    [KERN_WAIT_SYNC] = IS_IN_SYNC};
    return doing[kind];
}

// ns: negative for ever, 0 not at all
static uint32_t begin_wait(RtThread *t, int kind, uint64_t at, uint32_t owner, int64_t ns) {
    struct Wait *w = &t->wait;
    if (!ns) return TIMED_OUT;
    uint64_t now = kern_now_ns(), end = ns < 0 || (uint64_t)ns > UINT64_MAX - now ? UINT64_MAX : now + (uint64_t)ns, poll = poll_time();
    t->over = 0;
    enter(t, kind, at, owner);
    if (TRACING) {
        t->account.woken_by = 0;
        t->account.waits++;
        trace_doing(t, doing_in(kind), kind == KERN_WAIT_LOCK ? owner :
                                       kind == KERN_WAIT_SYNC ? w->count ? (uint64_t)w->count << 32 | (uint32_t)w->index : 0 : at);
    }
    core_give(t);
    kern_poll(&t->over, 1, poll < end - now ? poll : end - now);
    while (!t->over) {
        if (end == UINT64_MAX) {
            plat_cond_wait(&t->wake_up, &kern_mutex);
            continue;
        }
        now = kern_now_ns();
        if (now >= end) {
            wait_end(t, TIMED_OUT);
            t->account.ended = 0;
        } else plat_cond_wait_ns(&t->wake_up, &kern_mutex, end - now);
    }
    if (t->account.ended) trace_runs(&t->account.ended, &t->account.to_run);
    core_get(t);
    return w->result;
}

uint32_t wait_begin(RtThread *t, int kind, uint64_t at, int64_t ns) { return begin_wait(t, kind, at, 0, ns); }

void wait_end(RtThread *t, uint32_t result) {
    dequeue(t);
    t->wait.kind = KERN_WAIT_NONE;
    t->wait.result = result;
    if (TRACING) trace_woken(t);
    __atomic_store_n(&t->over, 1, __ATOMIC_RELEASE);
    if (t != kern_self) plat_cond_signal(&t->wake_up);
}

// ---------------------------------------------------------------- mutexes

// The guest changes these words at the same time, but not one with bit 30 set: then unlocking is up to the kernel
static uint32_t *word(uint64_t a) { return (uint32_t *)(uintptr_t)a; }
static uint32_t load(uint64_t a) { return __atomic_load_n(word(a), __ATOMIC_SEQ_CST); }
static void store(uint64_t a, uint32_t value) { __atomic_store_n(word(a), value, __ATOMIC_SEQ_CST); }
static int replace(uint64_t a, uint32_t *expected, uint32_t value) {
    return __atomic_compare_exchange_n(word(a), expected, value, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}

void mutex_lock(RtThread *t, uint32_t owner, uint64_t mutex, uint32_t tag) {
    kern_lock();
    if (load(mutex) == (owner | WAITERS)) {   // else it was unlocked in the meantime, and the SDK tries again
        t->wait.tag = tag;
        begin_wait(t, KERN_WAIT_LOCK, mutex, owner, -1);
    }
    kern_unlock();
}

// To the best that waits for it
static void pass_on(uint64_t mutex) {
    Contended *m = find_contended(mutex);
    if (!m) {
        store(mutex, 0);
        return;
    }
    RtThread *new = m->waiters;
    store(mutex, new->wait.tag | (new->wait.next ? WAITERS : 0));
    set_owner(m, new);
    wait_end(new, DONE);
}

void mutex_unlock(uint64_t mutex) {
    kern_lock();
    pass_on(mutex);
    kern_unlock();
}

// ---------------------------------------------------------------- condition variables

// The key comes before the mutex. As soon as the mutex is free, another thread may take it, change what t waits for, read the key
// and signal only if it is 1. In the other order that signal could be lost. A signal that does come waits for the kernel's lock,
// until t is in its queue.
uint32_t condvar_wait(RtThread *t, uint64_t mutex, uint64_t key, uint32_t tag, int64_t ns) {
    kern_lock();
    store(key, 1);
    pass_on(mutex);
    t->wait.mutex = mutex;
    t->wait.tag = tag;
    uint32_t result = wait_begin(t, KERN_WAIT_CONDVAR, key, ns);
    kern_unlock();
    return result;   // when the time is up, the SDK takes the mutex itself
}

// t was signalled and needs its mutex to go on: it gets it now, or waits for it from here on
static void take_mutex(RtThread *t) {
    uint64_t mutex = t->wait.mutex;
    uint32_t now = load(mutex);
    while (!replace(mutex, &now, now ? now | WAITERS : t->wait.tag)) {}
    if (!now) {
        wait_end(t, DONE);
        return;
    }
    dequeue(t);
    enter(t, KERN_WAIT_LOCK, mutex, now & ~WAITERS);
    if (TRACING) trace_doing(t, IS_IN_LOCK, now & ~WAITERS);
}

void condvar_signal(uint64_t key, int count) {   // count: 0 and less for all
    kern_lock();
    RtThread *t = first_for(KERN_WAIT_CONDVAR, key);
    for (int n = 0; t && (count <= 0 || n < count); n++) {
        take_mutex(t);
        t = first_for(KERN_WAIT_CONDVAR, key);
    }
    if (!t) store(key, 0);
    kern_unlock();
}

// ---------------------------------------------------------------- address arbiters

enum { IF_LESS, IF_LESS_THEN_DECREMENT, IF_EQUAL };                          // when a thread waits
enum { WAKE, INCREMENT_IF_EQUAL, CHANGE_BY_WAITERS_IF_EQUAL };               // what a signal does

uint32_t address_wait(RtThread *t, uint64_t at, int type, int32_t value, int64_t ns) {
    if (type < IF_LESS || type > IF_EQUAL) return NO_SUCH_KIND;
    kern_lock();
    uint32_t now = load(at);
    int waits;
    do waits = type == IF_EQUAL ? (int32_t)now == value : (int32_t)now < value;
    while (waits && type == IF_LESS_THEN_DECREMENT && !replace(at, &now, now - 1));
    uint32_t result = waits ? wait_begin(t, KERN_WAIT_ADDRESS, at, ns) : NOT_IN_THIS_STATE;
    kern_unlock();
    return result;
}

uint32_t address_signal(uint64_t at, int type, int32_t value, int count) {   // count: 0 and less for all
    if (type < WAKE || type > CHANGE_BY_WAITERS_IF_EQUAL) return NO_SUCH_KIND;
    kern_lock();
    RtThread *t = first_for(KERN_WAIT_ADDRESS, at);
    uint32_t result = DONE;
    if (type != WAKE) {
        uint32_t expected = (uint32_t)value, change = 1;
        if (type == CHANGE_BY_WAITERS_IF_EQUAL && t) {   // the new value tells the SDK whether threads still wait
            int waiting = 0;
            for (RtThread *w = t; w && waiting <= count; w = next_for(w->wait.next, KERN_WAIT_ADDRESS, at)) waiting++;
            change = count <= 0 ? -2u : waiting <= count ? -1u : 0;
        }
        if (!replace(at, &expected, (uint32_t)value + change)) result = NOT_IN_THIS_STATE;
    }
    for (int n = 0; !result && t && (count <= 0 || n < count); n++) {
        RtThread *after = next_for(t->wait.next, KERN_WAIT_ADDRESS, at);
        wait_end(t, DONE);
        t = after;
    }
    kern_unlock();
    return result;
}
