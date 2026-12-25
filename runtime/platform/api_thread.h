// Threads, processors, stopping another thread, fibers, jumps (plat_thread*.c, plat_fiber_*.c).
#pragma once
#include <stddef.h>
#include <stdint.h>

// ---- threads
typedef struct PlatThread PlatThread;
typedef void (*PlatThreadFn)(void *arg);
#define PLAT_STACK_DEFAULT (16u << 20)   // bytes, on every system: what fits on one fits on all

// Each start needs its join or detach, which frees the PlatThread. Debuggers show the name, which may be NULL.
PlatThread *plat_thread_new(PlatThreadFn fn, void *arg, const char *name);                       // NULL: not started
PlatThread *plat_thread_new_ex(PlatThreadFn fn, void *arg, const char *name, size_t stack);      // stack 0: the default
int plat_thread_spawn(PlatThreadFn fn, void *arg, const char *name, size_t stack);               // detached; 1: started
void plat_thread_join(PlatThread *t);
int plat_thread_join_ns(PlatThread *t, uint64_t ns);   // 1: joined; 0: it still runs after ns, and t is still to be joined
void plat_thread_detach(PlatThread *t);
uint32_t plat_thread_id(void);                         // the caller's, as the system numbers them; never 0
void plat_yield(void);                                 // lets another thread that is ready go first

// ---- priorities, named and numbered as Windows does. Linux needs a right to raise a priority. Without it nothing changes
// there, not even downwards: a lowered thread could never come back, and might later hold a lock that others need.
enum {
    PLAT_PRIO_IDLE = -15,
    PLAT_PRIO_LOWEST = -2,
    PLAT_PRIO_BELOW_NORMAL,
    PLAT_PRIO_NORMAL,
    PLAT_PRIO_ABOVE_NORMAL,
    PLAT_PRIO_HIGHEST,
    PLAT_PRIO_TIME_CRITICAL = 15
};
void plat_thread_priority(int prio);                    // the caller's
void plat_thread_set_priority(PlatThread *t, int prio);
int plat_thread_priority_get(void);                     // the caller's

// ---- processors. In a mask bit n is logical processor n; those past the 64th have none.
uint32_t plat_cpu_count(void);                                  // the machine's
uint32_t plat_cpu_usable(void);                                 // those this process may use: how many threads are worth having
int plat_cpu_cores(uint64_t *all, uint64_t *first);             // the usable ones, and of each core the lowest; returns the cores, 0: unknown
uint64_t plat_thread_affinity(PlatThread *t, uint64_t mask);    // keeps t (NULL: the caller) on these; the mask before, 0: refused
int plat_process_affinity(uint64_t mask);                       // the same for all threads; 1: done
int plat_power_full(void);                                      // no slowing down to save power: 1 done, 0 refused, -1 unknown here
// Processors with fast and slow cores: setup looks for the fast ones, once, before a thread asks for them. It returns how
// many there are, 0 when there is nothing to choose, and says which in why. perf_core lets the caller prefer them: 1 done,
// 0 refused, -1 nothing to choose.
int plat_perf_core_setup(char *why, size_t n);
int plat_thread_perf_core(void);

// ---- how long a thread has run, by its id; 0: unknown
uint64_t plat_thread_cpu_ns(uint32_t tid);
// Finer, in units that differ between machines (cycles, on Linux ns). For one asking thread only: it keeps something open
// for every id until forget.
uint64_t plat_thread_cycles(uint32_t tid);
void plat_thread_cycles_forget(uint32_t tid);

// ---- stopping another thread wherever it is, for the kernel's preemption. Between stop and resume the caller must not
// wait for anything, such as a lock or the heap, that the stopped thread may hold.
typedef struct PlatIntr PlatIntr;
PlatIntr *plat_intr_self(void);                                     // each thread makes its own, for the others; NULL: it cannot be
void plat_intr_free(PlatIntr *t);
int plat_intr_stop(PlatIntr *t, uint64_t *rip, uint64_t *rsp);      // 1: it stands there; 0: it would not stop in time and runs on
int plat_intr_resume(PlatIntr *t, uint64_t to);                     // on from to, or for 0 from where it stood; 0: only the latter worked

// ---- fibers: a stack and registers that a thread can take up and put down. Any thread may take up one that nobody runs.
// A switch keeps what a call keeps and the floating-point control register, and nothing else.
typedef struct PlatFiber PlatFiber;
PlatFiber *plat_fiber_self(void);                                                // makes the calling thread one, before its first switch
void plat_fiber_unself(void);                                                    // undoes that, on the same one
PlatFiber *plat_fiber_new(size_t stack, void (*fn)(void *arg), void *arg);       // fn must not return
void plat_fiber_switch(PlatFiber *to);
void plat_fiber_free(PlatFiber *f);                                              // one that nobody runs

// ---- a jump back up the stack of the same thread that skips the frames between and tells none of them: the kernel ends
// guest threads so. plat_jmp_save returns 0, and 1 when plat_jmp_go has come back to it, for which the function that
// called it must not have returned. It keeps what a fiber switch keeps. setjmp will not do on Windows: its longjmp either
// unwinds the frames or, with Control Flow Guard forced on by the user's Exploit protection, ends the process.
typedef struct { uint64_t kept[32]; } PlatJmp;
int plat_jmp_save(PlatJmp *j) __attribute__((returns_twice, nothrow));
_Noreturn void plat_jmp_go(PlatJmp *j);
