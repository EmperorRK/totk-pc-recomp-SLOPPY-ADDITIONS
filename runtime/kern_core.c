// The three cores a game has on the Switch, and which threads run on them.
//
// The game relies on there being three: data it keeps for each core has no locks, because two threads on one core never run at
// the same time, and because a better thread gets the core at once. So a thread here runs guest code only while it holds one of
// three cores. It gives it up where it would sleep on the Switch: when it waits, and around calls that block in the host.
//
// A thread that finds no free core picks the worst holder it may push aside and asks it to give way. The holder looks whether it
// was asked at its next SVC, indirect call or return from the host. In the middle of game code it can be interrupted
// (kern_interrupt.c).
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "kern_int.h"

static RtThread *holders[CORES];
static RtThread *hopefuls;   // those that wait for a core, in no order
static int most_held;
int kern_inherits, kern_host_track;
static int gives_way_after_host;
static uint64_t gave_way_after_host;
static uint64_t first_interrupt_ns;

static int may_use(const RtThread *t, int core) { return (int)(t->cores >> core & 1); }

// The order among threads that want a core: priority, with what is lent to it, then arrival
static uint64_t place(const RtThread *t) { return (uint64_t)thread_priority(t) << 56 | t->arrival; }

// ---------------------------------------------------------------- settings

static uint64_t setting_us(const char *name, long long usual, long long least, long long most) {
    const char *text = cfg_get(name);
    long long us = text && *text ? strtoll(text, NULL, 0) : usual;
    return (uint64_t)(us < least ? least : us > most ? most : us) * 1000;
}

static int guarded = -1;   // the first guest thread sets it, before there are others
int cores_guarded(void) {
    if (__builtin_expect(guarded >= 0, 1)) return guarded;
    guarded = !cfg_bool("TOTK_FREE_CORES");
    if (!guarded)
        rt_log("kernel: WARNING: free_cores = 1 (TOTK_FREE_CORES) turns the virtual core gate off. This is an experimental mode and "
               "the game crashes or hangs in it, usually at start. Set free_cores = 0 in totk.ini to play");
    // 0: threads give way at SVCs and indirect calls only, by their own priorities; 2: all but the interruptions
    const char *asynchronous = cfg_value("TOTK_ASYNC_PREEMPT");
    if (guarded && strcmp(asynchronous, "0")) {
        kern_inherits = 1;
        gives_way_after_host = cfg_bool("TOTK_HOST_CHECKPOINT");
        first_interrupt_ns = setting_us("TOTK_AP_FIRST_US", 250, 10, 1000);
        kern_host_track = 1;
        if (strcmp(asynchronous, "2")) interrupt_setup();
    }
    rt_log("kernel: 3 cores%s; threads lend priorities %d, are interrupted %d (after %llu us), give way after host calls %d",
           guarded ? "" : " not kept", kern_inherits, interrupts_on, (unsigned long long)first_interrupt_ns / 1000, gives_way_after_host);
    return guarded;
}

void kern_free_cores_note(void) {
    if (!guarded)
        rt_log("fatal: free_cores = 1 was on: the game crashes in this experimental mode; set free_cores = 0 in totk.ini before "
               "reporting this crash");
}

// ---------------------------------------------------------------- who gets one

static void hold(RtThread *t, int core) {
    holders[core] = t;
    __atomic_store_n(&t->core, core, __ATOMIC_RELEASE);
    int held = 0;
    for (int i = 0; i < CORES; i++) held += holders[i] != NULL;
    if (held > most_held) most_held = held;
}

static int free_core_for(const RtThread *t) {
    int ideal = t->ideal_core;
    if (ideal >= 0 && ideal < CORES && may_use(t, ideal) && !holders[ideal]) return ideal;
    for (int i = 0; i < CORES; i++)
        if (may_use(t, i) && !holders[i]) return i;
    return -1;
}

// Has holders give way. The hopefuls take turns, the best one first: each picks the worst holder that is worse than itself and
// that no one before it has picked. If every holder that is worse were asked, several would leave for a single thread, and
// their cores would go to threads that have to leave them again.
void core_ask(void) {
    int open = (1 << CORES) - 1, priority[CORES] = {0};
    for (int i = 0; i < CORES; i++)
        if (holders[i]) priority[i] = thread_priority(holders[i]);
    for (uint64_t last = 0; open;) {
        RtThread *t = NULL;
        uint64_t best = UINT64_MAX;
        for (RtThread *h = hopefuls; h; h = h->next_hopeful) {
            uint64_t p = place(h);
            if (p > last && p < best) t = h, best = p;
        }
        if (!t) return;
        last = best;
        int own = (int)(best >> 56), pick = -1;
        for (int i = 0; i < CORES; i++) {
            if (!(open >> i & 1) || !may_use(t, i) || !holders[i] || priority[i] <= own) continue;
            if (pick < 0 || priority[i] > priority[pick] || (priority[i] == priority[pick] && holders[i]->preempt > holders[pick]->preempt)) pick = i;
        }
        if (pick < 0) continue;
        open &= ~(1 << pick);
        t->rival = holders[pick];
        if (t->rival->preempt) continue;
        if (TRACING) trace_asked(t->rival);
        __atomic_store_n(&t->rival->preempt, 1, __ATOMIC_RELEASE);
    }
}

void core_give(RtThread *t) {
    int core = t->core;
    if (core < 0) return;
    if (TRACING && t->preempt) trace_gave_way(t);
    t->core = -1;
    t->preempt = 0;
    holders[core] = NULL;
    RtThread **pick = NULL;
    uint64_t best = UINT64_MAX;
    for (RtThread **p = &hopefuls; *p; p = &(*p)->next_hopeful) {
        if ((*p)->rival == t) (*p)->rival = NULL;   // t may end now, and its memory be gone
        uint64_t at = may_use(*p, core) ? place(*p) : UINT64_MAX;
        if (at < best) best = at, pick = p;
    }
    if (!pick) return;
    RtThread *next = *pick;
    __atomic_store_n(pick, next->next_hopeful, __ATOMIC_RELAXED);
    next->next_hopeful = NULL;
    next->arrival = 0;
    if (TRACING) next->account.granted = kern_now_ns();
    hold(next, core);
    if (next != kern_self) plat_cond_signal(&next->wake_up);
}

static int reason_of(const RtThread *t) {
    if (!t->rival) return REASON_NOT_BETTER;
    return __atomic_load_n(&t->rival->host_depth, __ATOMIC_RELAXED) ? REASON_HOST : REASON_GAME;
}

void core_get(RtThread *t) {
    if (t->core >= 0) return;
    int core = cores_guarded() ? free_core_for(t) : -1;
    if (core >= 0) hold(t, core);
    if (core < 0 && cores_guarded()) {
        if (!(t->cores & ((1u << CORES) - 1)))
            rt_fatal("kernel: thread %#x may run on none of the cores a game has (mask %#llx)", t->handle, (unsigned long long)t->cores);
        uint64_t since = TRACING ? kern_now_ns() : 0;
        if (TRACING) trace_doing(t, IS_WITHOUT_CORE, 0);
        t->arrival = kern_number();
        t->rival = NULL;
        t->next_hopeful = hopefuls;
        __atomic_store_n(&hopefuls, t, __ATOMIC_RELAXED);
        core_ask();
        int reason = since ? reason_of(t) : 0;
        // Most holders leave by themselves soon, and an interruption costs both sides some microseconds
        kern_poll(&t->core, 0, interrupts_on && t->rival ? first_interrupt_ns : poll_time());
        while (t->core < 0) {
            if (interrupts_on && interrupt_rival(t)) plat_cond_wait_ms(&t->wake_up, &kern_mutex, 1);
            else plat_cond_wait(&t->wake_up, &kern_mutex);
        }
        t->rival = NULL;
        if (since) trace_core_wait(reason, kern_now_ns() - since);
        if (t->account.granted) trace_runs(&t->account.granted, &t->account.on_core);
    }
    if (TRACING) trace_doing(t, IS_RUNNING, 0);
}

int core_number(const RtThread *t) {
    if (t->core >= 0) return t->core;
    if (t->ideal_core >= 0 && t->ideal_core < CORES && may_use(t, t->ideal_core)) return t->ideal_core;
    return t->cores & 7 ? __builtin_ctzll(t->cores) : 0;   // with TOTK_FREE_CORES
}

// ---------------------------------------------------------------- giving way

static int waits_for(const RtThread *t, int worst) {
    for (const RtThread *h = hopefuls; h; h = h->next_hopeful)
        if (may_use(h, t->core) && thread_priority(h) <= worst) return 1;
    return 0;
}
int core_better_waits(const RtThread *t) { return t->core >= 0 && waits_for(t, thread_priority(t) - 1); }

static void give_way(RtThread *t) {
    core_give(t);
    core_get(t);
}

// 1 if t gave its core up, and has one again
static int look_if_asked(RtThread *t) {
    if (__builtin_expect(!t || !__atomic_load_n(&t->preempt, __ATOMIC_RELAXED), 1)) return 0;
    kern_lock();
    int leaves = core_better_waits(t);   // the one that asked may have found another core
    if (leaves && interrupt_unwanted(t)) leaves = 0;
    if (leaves) give_way(t);
    else {
        t->preempt = 0;
        t->account.asked = 0;
    }
    kern_unlock();
    return leaves;
}

void kern_checkpoint(void) { look_if_asked(kern_self); }

void kern_host_left(void *thread) {
    if (gives_way_after_host && thread == kern_self && look_if_asked(thread)) __atomic_fetch_add(&gave_way_after_host, 1, __ATOMIC_RELAXED);
}

void core_sync(RtThread *t) {   // t held a spin lock while it was wanted away, and does no longer
    uint16_t *wanted = (uint16_t *)(t->tlr + 0x102);
    __atomic_store_n(wanted, 0, __ATOMIC_RELAXED);
    kern_lock();
    if (kern_inherits && core_better_waits(t)) give_way(t);
    kern_unlock();
}

void core_yield(RtThread *t) {
    kern_lock();
    int leaves = t->core >= 0 && waits_for(t, thread_priority(t));
    if (leaves) give_way(t);
    kern_unlock();
    if (!leaves) plat_yield();
}

void core_leave_forbidden(RtThread *t) {
    if (t == kern_self && t->core >= 0 && !may_use(t, t->core)) give_way(t);
}

// ---------------------------------------------------------------- calls that block in the host

int kern_core_away(void) {
    RtThread *t = kern_self;
    if (!t || t->core < 0) return 0;
    kern_lock();
    if (TRACING) trace_doing(t, IS_IN_HOST, (uintptr_t)__builtin_return_address(0) - plat_exe_base());
    core_give(t);
    kern_unlock();
    return 1;
}

void kern_core_back(int *away) {
    if (!*away) return;
    *away = 0;
    kern_lock();
    core_get(kern_self);
    kern_unlock();
}

// ---------------------------------------------------------------- loops that wait without the kernel

// tools/spin_waits.py finds the loops of the game that only another thread can end, and each pass comes through here. On the
// Switch such a loop costs its own core and no more. Here the thread it waits for may be one of those that wait for a core, and
// then the loop would only end when that thread interrupts someone. So after a while each pass offers the core to whoever waits
// for one. Not at once: most loops wait for a moment, and would lose the core for much longer than that.
void rt_spin_gate(Cpu *c, uint64_t loop) {
    enum { SAME_WAIT_NS = 20000 };   // passes further apart than this belong to two waits
    static _Thread_local struct { uint64_t loop, since, last; } spin;
    static uint64_t patience = UINT64_MAX;
    plat_pause();
    RtThread *t = kern_self;
    if (!t) return;
    if (__builtin_expect(patience == UINT64_MAX, 0))
        patience = cfg_get("TOTK_SPIN") && !cfg_bool("TOTK_SPIN") ? UINT64_MAX - 1 : setting_us("TOTK_SPIN_HANDOFF_US", 50, 0, 1000000);
    uint64_t now = kern_now_ns();
    if (loop != spin.loop || now - spin.last > SAME_WAIT_NS) spin.loop = loop, spin.since = now;
    spin.last = now;
    t->account.spins++;
    t->account.spin_at = loop;
    if (now - spin.since < patience || t->core < 0 || !__atomic_load_n(&hopefuls, __ATOMIC_RELAXED)) return;
    t->account.spin_hands++;
    int away = kern_core_away();
    plat_yield();
    kern_core_back(&away);
    spin.last = kern_now_ns();
}

// ---------------------------------------------------------------- numbers

uint64_t core_gave_way_after_host(void) { return __atomic_load_n(&gave_way_after_host, __ATOMIC_RELAXED); }

void kern_core_stats(int *now, int *most) {
    kern_lock();
    *now = 0;
    for (int i = 0; i < CORES; i++) *now += holders[i] != NULL;
    *most = most_held;
    kern_unlock();
}

void kern_core_stats_reset(void) {
    kern_lock();
    most_held = 0;
    kern_unlock();
}
