// Inside the kernel: what its parts share. The guest and the rest of the runtime see kernel.h and host.h.
//
//   kernel.c          the SVCs
//   kern_wait.c       threads that wait: mutexes, condition variables, address arbiters, time-outs
//   kern_object.c     handles, events, WaitSynchronization
//   kern_core.c       the three cores: who runs, and who has to give way
//   kern_interrupt.c  stopping a thread in the middle of game code
//   kern_thread.c     threads begin and end
//   kern_fiber.c      fibers
//   kern_trace.c      where the time goes, for developers
//
// One lock guards all of it. Functions marked "locked" are called with it, and those that wait release it meanwhile.
#pragma once
#include "host.h"
#include "kernel.h"
#include "platform/platform.h"

enum { CORES = 3, BEST_PRIORITY = 28, WORST_PRIORITY = 59 };
enum { DONE = 0, NOT_IN_THIS_STATE = 0xfa01, NO_SUCH_HANDLE = 0xe401, TIMED_OUT = 0xea01, CANCELLED = 0xec01, NO_SUCH_KIND = 0xf001 };

// What a thread can wait for in WaitSynchronization: an event, or the end of a thread
typedef struct { int references, signaled, is_thread; } Object;

// What a thread is doing, in TOTK_TRACE=sched and TOTK_CRIT. tools/crit_path.py knows the numbers.
enum { IS_OFF, IS_RUNNING, IS_WITHOUT_CORE, IS_IN_HOST, IS_ASLEEP, IS_IN_SYNC, IS_IN_CONDVAR, IS_IN_LOCK, IS_IN_ARBITER, DOINGS };
typedef struct { uint64_t count, ns, longest; } Delays;
typedef struct {
    int doing;
    uint64_t since, ns[DOINGS];
    uint64_t object;               // what it waits for: an owner's handle, a key, an address, handles, or a caller in the host
    uint32_t woken_by;             // the thread that ended its last wait; 0: the host, or the time was up
    uint64_t waits, gave_way;
    uint64_t processor_ns;         // all it had used at the last report
    uint64_t ended, granted;       // when its wait ended, and when it got a core: it runs a little later
    Delays to_run, on_core;        // those two delays
    uint64_t asked;                // when another thread wanted its core
    int core_reason;               // why it had to wait for a core
    uint64_t sleeps, sleep_wanted, sleep_taken;
    uint64_t spins, spin_hands, spin_at;
} Account;

typedef struct Fiber Fiber;
typedef struct Contended Contended;   // a mutex that threads wait for (kern_wait.c)
struct RtThread {
    int preempt;                   // it should give its core up. The first two are read by others (host.h)
    int host_depth;                // how many host calls and SVCs it is in
    Object object;                 // signalled when it has ended. Its handle and its existence hold a reference each
    uint32_t handle;
    uint64_t id;
    int priority, ideal_core;
    uint64_t cores;                // a mask: those it may run on
    uint64_t entry, argument, stack_top;
    int is_main, started, ended, cancelled;
    Cpu *own, *cpu;                // its registers, and those in use: its own or a fiber's
    uint8_t *tlr, *tls;
    RtThread *next;                // of all threads

    PlatCond wake_up;              // for the end of a wait, and for a core
    PlatJmp start;                 // where ExitThread goes
    PlatIntr *host;                // to stop it, while it may hold a core
    uint32_t host_id;

    struct Wait {
        int kind;                  // KERN_WAIT_*
        uint64_t at;               // the mutex, the condition variable's key, or the address
        uint64_t rank;             // first by priority, then by arrival
        Contended *in;             // for a mutex
        RtThread *next, **link;    // in its queue
        uint64_t mutex;            // the one it wants after a condition variable
        uint32_t tag;              // what goes into the mutex when it gets it
        Object **objects;          // of WaitSynchronization
        int count, index;
        uint32_t result;
    } wait;
    Contended *contended;          // the mutexes it owns that others wait for

    // What it looks at while it waits. Nothing that others change often is in the same line of the cache
    _Alignas(64) int over;         // someone ended its wait
    int core;                      // the core it holds, or -1
    _Alignas(64)
    uint64_t arrival;              // its place among those that wait for one, 0 if it does not
    RtThread *next_hopeful;
    RtThread *rival;               // the holder it asked to give way
    uint64_t stopped_at, stop_time;   // where it was interrupted, and when that was last tried
    int stopping;                  // on its way to kern_ap_stub

    PlatFiber *host_fiber;         // the thread itself, once it has switched to a fiber
    Fiber *fiber, *left;           // the one it runs, and the one it just left
    int exiting;                   // ExitThread was called on a fiber

    Account account;
};

extern _Thread_local RtThread *kern_self;          // NULL on threads of the host
extern PlatMutex kern_mutex;
void kern_lock(void);
void kern_unlock(void);
uint64_t kern_number(void);                        // locked. Counts up: for the order of arrival

// ---- kern_wait.c
uint32_t wait_begin(RtThread *t, int kind, uint64_t at, int64_t ns);   // locked. Waits; the result, TIMED_OUT for the time
void wait_end(RtThread *t, uint32_t result);                           // locked. t waits, and stops to
void wait_requeue(RtThread *t);                                        // locked. After its priority changed
RtThread *wait_first(int kind);                                        // locked. KERN_WAIT_SYNC: the first of them, then wait.next
int kern_poll(const int *value, int least, uint64_t ns);               // locked. Looks at it for a while; 1 if it got there
uint64_t poll_time(void);                                              // how long that pays off before a sleep
void mutex_lock(RtThread *t, uint32_t owner, uint64_t mutex, uint32_t tag);
void mutex_unlock(uint64_t mutex);
uint32_t condvar_wait(RtThread *t, uint64_t mutex, uint64_t key, uint32_t tag, int64_t ns);
void condvar_signal(uint64_t key, int count);
uint32_t address_wait(RtThread *t, uint64_t at, int type, int32_t value, int64_t ns);
uint32_t address_signal(uint64_t at, int type, int32_t value, int count);
void mutexes_leave(RtThread *t);                                       // locked. t ends, whatever it owns
int thread_priority(const RtThread *t);                                // locked. With what others lend it

// ---- kern_object.c. In the handle table a kind is one of these, or KERN_SESSION and KERN_TMEM
enum { NO_OBJECT, A_THREAD, READABLE_END, WRITABLE_END };
uint32_t handle_new(int kind, void *object);                           // locked
void *handle_get(uint32_t handle, int kind);                           // locked. NULL if it is not one
RtThread *thread_get(uint32_t handle);                                 // locked. Also for "this thread"; logs a wrong one
uint32_t handle_close(uint32_t handle);
void object_signal(Object *o);                                         // locked
uint32_t event_new(uint32_t *readable);                                // the writable end; readable may be NULL
uint32_t event_change(uint32_t handle, uint32_t number);               // SVC 0x11, 0x12, 0x17
uint32_t synchronize(RtThread *t, const uint32_t *handles, int count, int64_t ns, int *index);
uint32_t synchronize_cancel(uint32_t thread);

// ---- kern_core.c
void core_get(RtThread *t);                                            // locked. Waits for one
void core_give(RtThread *t);                                           // locked. To the best that waits, if t holds one
void core_ask(void);                                                   // locked. Has holders give way to those that are better
void core_leave_forbidden(RtThread *t);                                // locked. After its mask changed
void core_yield(RtThread *t);
void core_sync(RtThread *t);                                           // SVC 0x36
int core_better_waits(const RtThread *t);                              // locked. For the core it holds
int core_number(const RtThread *t);
int cores_guarded(void);                                               // 0 with TOTK_FREE_CORES
uint64_t core_gave_way_after_host(void);                               // how often
extern int kern_inherits;                                              // 0 with TOTK_ASYNC_PREEMPT=0: priorities as they are, and no
                                                                       // regard for threads that do not want to be interrupted

// ---- kern_interrupt.c
void interrupt_setup(void);
void interrupt_log(uint64_t frame);
extern int interrupts_on;
int interrupt_rival(RtThread *t);                                      // locked. 1: try again in a millisecond
int interrupt_unwanted(RtThread *t);                                   // locked. The SDK holds a spin lock; t will call SVC 0x36

// ---- kern_thread.c
uint32_t thread_create(uint64_t entry, uint64_t argument, uint64_t stack_top, int priority, int core, uint32_t *handle);
uint32_t thread_start(uint32_t handle);
_Noreturn void thread_exit(RtThread *t);
void thread_release(RtThread *t);                                      // locked. One reference less

// ---- kern_fiber.c
_Noreturn void fiber_exit_thread(RtThread *t);                         // ExitThread on a fiber

// ---- kern_trace.c. All of them locked
extern RtThread *kern_threads;                                         // every thread
#define TRACING (__builtin_expect(rt_trace & RT_TRACE_SCHED, 0))
void trace_doing(RtThread *t, int doing, uint64_t object);
void trace_woken(RtThread *t);                                         // by the caller
void trace_runs(uint64_t *since, Delays *d);                           // a delay that began at *since is over
void trace_asked(RtThread *holder);
void trace_gave_way(RtThread *t);
enum { REASON_GAME, REASON_HOST, REASON_NOT_BETTER, REASONS };
void trace_core_wait(int reason, uint64_t ns);
void trace_count_sync(int waits);
