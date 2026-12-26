// The kernel's SVCs for threads and for what they wait for. Each takes its arguments from the registers and leaves its result
// code in x0 and values from x1 on. What they do is in the kern_*.c files (kern_int.h).
#include "kern_int.h"

#define X (c->x)
#define SVC(name) static void name(Cpu *c, RtThread *t)

SVC(create_thread) {   // x1 function, x2 its argument, x3 end of the stack, w4 priority, w5 core -> w1
    uint32_t handle = 0;
    X[0] = thread_create(X[1], X[2], X[3], (int)X[4], (int)X[5], &handle);
    if (!X[0]) X[1] = handle;
}
SVC(start_thread) { X[0] = thread_start((uint32_t)X[0]); }
SVC(exit_thread) { thread_exit(t); }

// Up to 1 ms a thread watches the clock instead: the system wakes it up later than that. The SDK's own loops sleep for 20 us
SVC(sleep_thread) {   // x0 nanoseconds; 0 and less: let others go first
    int64_t ns = (int64_t)X[0];
    if (ns <= 0) {
        core_yield(t);
        return;
    }
    uint64_t begin = kern_now_ns();
    kern_lock();
    if (TRACING) trace_doing(t, IS_ASLEEP, (uint64_t)ns);
    core_give(t);
    kern_unlock();
    if (ns > 2 * PLAT_WAIT_LATE_NS) plat_wait_ns((uint64_t)ns);
    else while (kern_now_ns() - begin < (uint64_t)ns) plat_pause();
    kern_lock();
    if (TRACING) {
        t->account.sleeps++;
        t->account.sleep_wanted += (uint64_t)ns;
        t->account.sleep_taken += kern_now_ns() - begin;
    }
    core_get(t);
    kern_unlock();
}

// Those that ask or change something of a thread
#define OF_THREAD(handle, ...)                       \
    do {                                             \
        kern_lock();                                 \
        RtThread *it = thread_get((uint32_t)handle); \
        X[0] = it ? DONE : NO_SUCH_HANDLE;           \
        if (it) { __VA_ARGS__; }                     \
        kern_unlock();                               \
    } while (0)

SVC(get_priority) { OF_THREAD(X[1], X[1] = (uint64_t)it->priority); }
SVC(set_priority) {
    uint32_t priority = (uint32_t)X[1];
    if (priority < BEST_PRIORITY || priority > WORST_PRIORITY) X[0] = NOT_IN_THIS_STATE;
    else OF_THREAD(X[0], it->priority = (int)priority; wait_requeue(it); core_ask());
}
SVC(get_core_mask) { OF_THREAD(X[2], X[1] = (uint32_t)it->ideal_core; X[2] = it->cores); }
SVC(set_core_mask) {   // w1 the core it should run on if it can: -1 any, others below 0 as it was; x2 those it may run on
    int core = (int)X[1];
    uint64_t cores = X[2];
    OF_THREAD(X[0], if (core >= -1) it->ideal_core = core < 0 ? 0 : core; if (cores) it->cores = cores; core_leave_forbidden(it));
}
SVC(current_core) { X[0] = (uint64_t)core_number(t); }
SVC(get_thread_id) { OF_THREAD(X[1], X[1] = it->id); }
SVC(synchronize_preemption) { core_sync(t), X[0] = DONE; }

SVC(close_handle) { X[0] = handle_close((uint32_t)X[0]); }
SVC(create_event) {
    uint32_t readable;
    X[1] = event_new(&readable);
    X[2] = readable;
    X[0] = DONE;
}
SVC(signal_event) { X[0] = event_change((uint32_t)X[0], 0x11); }
SVC(clear_event) { X[0] = event_change((uint32_t)X[0], 0x12); }
SVC(reset_signal) { X[0] = event_change((uint32_t)X[0], 0x17); }
SVC(wait_synchronization) {   // x1 handles, w2 how many, x3 time -> w1 the index of the one that is signalled
    int index;
    X[0] = synchronize(t, (const uint32_t *)(uintptr_t)X[1], (int)X[2], (int64_t)X[3], &index);
    X[1] = (uint64_t)index;
}
SVC(cancel_synchronization) { X[0] = synchronize_cancel((uint32_t)X[0]); }

SVC(arbitrate_lock) { mutex_lock(t, (uint32_t)X[0], X[1], (uint32_t)X[2]), X[0] = DONE; }   // w0 owner, x1 mutex, w2 tag
SVC(arbitrate_unlock) { mutex_unlock(X[0]), X[0] = DONE; }
SVC(wait_process_wide_key) { X[0] = condvar_wait(t, X[0], X[1], (uint32_t)X[2], (int64_t)X[3]); }   // x0 mutex, x1 key, w2 tag
SVC(signal_process_wide_key) { condvar_signal(X[0], (int)X[1]), X[0] = DONE; }
SVC(wait_for_address) { X[0] = address_wait(t, X[0], (int)X[1], (int32_t)X[2], (int64_t)X[3]); }
SVC(signal_to_address) { X[0] = address_signal(X[0], (int)X[1], (int32_t)X[2], (int)X[3]); }

enum { ANY_THREAD, GUEST_THREAD };   // the latter do something with the thread that calls
static const struct { void (*serve)(Cpu *c, RtThread *t); int caller; } services[] = {
    [0x08] = {create_thread},          [0x09] = {start_thread},
    [0x0a] = {exit_thread, GUEST_THREAD}, [0x0b] = {sleep_thread, GUEST_THREAD},
    [0x0c] = {get_priority},           [0x0d] = {set_priority},
    [0x0e] = {get_core_mask},          [0x0f] = {set_core_mask},
    [0x10] = {current_core, GUEST_THREAD}, [0x11] = {signal_event},
    [0x12] = {clear_event},            [0x16] = {close_handle},
    [0x17] = {reset_signal},           [0x18] = {wait_synchronization, GUEST_THREAD},
    [0x19] = {cancel_synchronization}, [0x1a] = {arbitrate_lock, GUEST_THREAD},
    [0x1b] = {arbitrate_unlock},       [0x1c] = {wait_process_wide_key, GUEST_THREAD},
    [0x1d] = {signal_process_wide_key}, [0x25] = {get_thread_id},
    [0x34] = {wait_for_address, GUEST_THREAD}, [0x35] = {signal_to_address},
    [0x36] = {synchronize_preemption, GUEST_THREAD}, [0x45] = {create_event},
};

int kern_svc(Cpu *c, uint32_t number) {
    if (number >= sizeof services / sizeof *services || !services[number].serve) return 0;
    RtThread *t = kern_self;
    if (!t && services[number].caller == GUEST_THREAD) rt_fatal("kernel: svc %#x on a host thread (no guest thread)", number);
    services[number].serve(c, t);
    return 1;
}
