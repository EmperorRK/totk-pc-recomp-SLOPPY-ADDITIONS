// The SDK's fibers: several flows of control that take turns on one thread. The SDK switches by exchanging registers, which lifted
// code cannot do, as its return addresses are on the host's stack. So the SDK's functions are replaced: each fiber has a host
// fiber, which is a stack, and registers of its own. What belongs to the thread rather than the flow goes along with a switch.
#include <stdlib.h>
#include <string.h>

#include "kern_int.h"

struct Fiber {
    uint64_t type;                 // the SDK's object for it, by which the guest names it
    uint64_t function, argument, stack_top;
    Cpu *cpu;
    PlatFiber *host;
    enum { NEW, STARTED, RETURNED } state;
    int in_use;                    // a thread runs it. Cleared by that thread once it is off the fiber's stack
    Fiber *next;
};
enum { LISTS = 64 };
static Fiber *fibers[LISTS];
static PlatMutex fibers_lock = PLAT_MUTEX_INIT;
#define HOST_STACK (256ull << 20)

static Fiber **list_of(uint64_t type) { return &fibers[(type >> 4 ^ type >> 12) % LISTS]; }

static Fiber *find(uint64_t type) {
    plat_mutex_lock_shared(&fibers_lock);
    Fiber *f = *list_of(type);
    while (f && f->type != type) f = f->next;
    plat_mutex_unlock_shared(&fibers_lock);
    return f;
}

// A fiber may go on in another thread than the one it stopped in. The compiler does not expect that and may keep the address of a
// thread's variables over the switch, so they are read in a function of its own.
static __attribute__((noinline)) RtThread *this_thread(void) {
    __asm__ volatile("");
    return kern_self;
}

// The first thing after every switch, on the new stack
static RtThread *arrive(void) {
    RtThread *t = this_thread();
    rt_fpcr_sync(t->cpu);
    if (t->left) __atomic_store_n(&t->left->in_use, 0, __ATOMIC_RELEASE);
    t->left = NULL;
    if (t->exiting && !t->fiber) plat_jmp_go(&t->start);
    return t;
}

static void switch_to(RtThread *t, Fiber *to) {   // NULL: the thread itself
    if (!t->host_fiber && !(t->host_fiber = plat_fiber_self())) rt_fatal("kernel: cannot make the thread a fiber");
    int taken = 0;
    if (to && !__atomic_compare_exchange_n(&to->in_use, &taken, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        rt_fatal("SwitchToFiber(%#llx): the fiber is running", (unsigned long long)to->type);
    if (to && to->state == RETURNED) rt_fatal("SwitchToFiber(%#llx): the fiber has finished", (unsigned long long)to->type);
    const Cpu *from = t->cpu;
    Cpu *c = to ? to->cpu : t->own;
    c->tpidr = from->tpidr;
    c->tpidrro = from->tpidrro;
    c->fpcr = from->fpcr;
    c->fpsr = from->fpsr;
    c->excl_addr = ~0ull;   // a switch ends an exclusive access
    c->thread = t;
    rt_fpcr_threshold(c);
    t->left = t->fiber;
    t->fiber = to;
    t->cpu = c;
    int depth = t->host_depth;   // the host calls on this stack
    plat_fiber_switch(to ? to->host : t->host_fiber);
    arrive()->host_depth = depth;
}

static void run_fiber(void *argument) {
    Fiber *f = argument;
    arrive()->host_depth = 0;
    f->state = STARTED;
    f->cpu->sp = f->stack_top;
    uint64_t type = rt_call(f->cpu, f->function, 1, f->argument);   // which one goes on now; 0 for the thread
    Fiber *next = type ? find(type) : NULL;
    if (type && !next)
        rt_fatal("fiber %#llx returned %#llx, which is not an initialized fiber", (unsigned long long)f->type, (unsigned long long)type);
    f->state = RETURNED;
    switch_to(this_thread(), next);
    rt_fatal("fiber %#llx resumed after it finished", (unsigned long long)f->type);
}

// ExitThread, called on a fiber: the thread's own stack has the place to jump to
_Noreturn void fiber_exit_thread(RtThread *t) {
    t->exiting = 1;
    t->left = t->fiber;
    t->fiber = NULL;
    t->cpu = t->own;
    plat_fiber_switch(t->host_fiber);
    rt_fatal("kernel: ExitThread on a fiber came back");
}

// ---------------------------------------------------------------- nn::os

static void take_apart(Fiber *f, const char *caller) {
    if (__atomic_load_n(&f->in_use, __ATOMIC_ACQUIRE)) rt_fatal("%s(%#llx): the fiber is running", caller, (unsigned long long)f->type);
    plat_fiber_free(f->host);
    plat_aligned_free(f->cpu);
}

// The game may do this again with the same object, without finalizing it first
void kern_fiber_initialize(Cpu *c) {   // (FiberType *, function, argument, stack, its size, flags)
    Fiber *f = find(c->x[0]), *known = f;
    if (known) take_apart(known, "InitializeFiber");
    else if (!(f = malloc(sizeof *f))) rt_fatal("kernel: no memory for a fiber");
    Fiber *next = known ? known->next : NULL;
    *f = (Fiber){.type = c->x[0], .function = c->x[1], .argument = c->x[2], .stack_top = c->x[3] + c->x[4] & ~15ull, .next = next};
    f->cpu = plat_aligned_alloc(sizeof *f->cpu, 64);
    f->host = plat_fiber_new(HOST_STACK, run_fiber, f);
    if (!f->cpu || !f->host) rt_fatal("kernel: cannot create a host fiber");
    memset(f->cpu, 0, sizeof *f->cpu);
    if (known) return;
    plat_mutex_lock(&fibers_lock);
    f->next = *list_of(f->type);
    *list_of(f->type) = f;
    plat_mutex_unlock(&fibers_lock);
}

void kern_fiber_finalize(Cpu *c) {
    plat_mutex_lock(&fibers_lock);
    Fiber **p = list_of(c->x[0]);
    while (*p && (*p)->type != c->x[0]) p = &(*p)->next;
    Fiber *f = *p;
    if (f) *p = f->next;
    plat_mutex_unlock(&fibers_lock);
    if (!f) rt_fatal("FinalizeFiber(%#llx): not an initialized fiber", (unsigned long long)c->x[0]);
    take_apart(f, "FinalizeFiber");
    free(f);
}

void kern_fiber_switch(Cpu *c) {
    if (!kern_self) rt_fatal("SwitchToFiber on a host thread");
    Fiber *to = find(c->x[0]);
    if (!to) rt_fatal("SwitchToFiber(%#llx): not an initialized fiber", (unsigned long long)c->x[0]);
    if (to != kern_self->fiber) switch_to(kern_self, to);
}

void kern_fiber_current(Cpu *c) { c->x[0] = kern_self && kern_self->fiber ? kern_self->fiber->type : 0; }

HOST_OVERRIDE(KERN_SYM_INITIALIZE_FIBER, kern_fiber_initialize);
HOST_OVERRIDE(KERN_SYM_FINALIZE_FIBER, kern_fiber_finalize);
HOST_OVERRIDE(KERN_SYM_SWITCH_TO_FIBER, kern_fiber_switch);
HOST_OVERRIDE(KERN_SYM_GET_CURRENT_FIBER, kern_fiber_current);
