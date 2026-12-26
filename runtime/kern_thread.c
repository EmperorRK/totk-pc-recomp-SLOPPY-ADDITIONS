// Guest threads. Each is a thread of the host, with a large stack there, since every call in the guest's code is a call in the
// host's. The guest's own stack holds only what its code puts there.
#include <stdlib.h>
#include <string.h>

#include "kern_int.h"

enum { MAIN_PRIORITY = 44, MAIN_STACK = 1 << 20 };        // as the game's main.npdm asks for
enum { TLR_SIZE = 0x200, TYPE_SIZE = 0x400, TLS_SIZE = 0x2000, FIRST_ID = 0x51 };
#define ALL_CORES ((1ull << CORES) - 1)

_Static_assert(offsetof(RtThread, preempt) == 0 && offsetof(RtThread, host_depth) == sizeof(int), "host.h reads the two there");

_Thread_local RtThread *kern_self;
RtThread *kern_threads;
PlatMutex kern_mutex = PLAT_MUTEX_INIT;
static RtThread *main_thread;
static uint64_t created;

void kern_lock(void) { plat_mutex_lock(&kern_mutex); }
void kern_unlock(void) { plat_mutex_unlock(&kern_mutex); }
uint64_t kern_number(void) {
    static uint64_t last;
    return ++last;
}

uint64_t kern_now_ns(void) { return plat_now_ns(); }
Cpu *kern_cpu(void) { return kern_self ? kern_self->cpu : NULL; }

uint64_t kern_threads_created(void) {
    kern_lock();
    uint64_t n = created;
    kern_unlock();
    return n;
}

// ---------------------------------------------------------------- begin and end

static RtThread *new_thread(int priority, int ideal_core, uint64_t cores) {
    RtThread *t = plat_aligned_alloc(sizeof *t, 64);
    Cpu *c = plat_aligned_alloc(sizeof *c, 64);
    if (!t || !c) rt_fatal("kernel: no memory for a thread");
    memset(t, 0, sizeof *t);
    memset(c, 0, sizeof *c);
    rt_fpcr_threshold(c);
    // What the guest sees of the kernel's side: a page part with the message buffer, at whose end is the address of the SDK's
    // object for the thread. The SDK fills that in for its own threads; until then, and for others, it is empty.
    t->tlr = mem_kernel_alloc(TLR_SIZE + TYPE_SIZE, TLR_SIZE);
    ST64((uintptr_t)t->tlr + 0x1f8, (uintptr_t)t->tlr + TLR_SIZE);
    t->tls = mem_kernel_alloc(TLS_SIZE, 16);
    c->tpidrro = (uintptr_t)t->tlr;
    c->tpidr = (uintptr_t)t->tls;
    c->excl_addr = ~0ull;
    c->thread = t;
    t->own = t->cpu = c;
    t->priority = priority;
    t->ideal_core = ideal_core;
    t->cores = cores;
    t->core = -1;
    t->object = (Object){.references = 1, .is_thread = 1};
    plat_cond_init(&t->wake_up);
    kern_lock();
    t->handle = handle_new(A_THREAD, t);
    t->id = FIRST_ID + created++;
    t->next = kern_threads;
    kern_threads = t;
    kern_unlock();
    return t;
}

void thread_release(RtThread *t) {
    if (--t->object.references) return;
    RtThread **p = &kern_threads;
    while (*p != t) p = &(*p)->next;
    *p = t->next;
    mem_kernel_free(t->tlr, TLR_SIZE + TYPE_SIZE);
    mem_kernel_free(t->tls, TLS_SIZE);
    plat_aligned_free(t->own);
    plat_aligned_free(t);
}

// The calling host thread is t from here on
static void begin(RtThread *t) {
    kern_self = t;
    t->host_id = plat_thread_id();
    PlatIntr *host = cores_guarded() && interrupts_on ? plat_intr_self() : NULL;
    if (interrupts_on && !host) rt_log("kernel: thread %#x cannot be interrupted", t->handle);
    kern_lock();
    t->host = host;
    core_get(t);
    kern_unlock();
}

static void end(RtThread *t) {
    if (t->host_fiber) plat_fiber_unself();
    kern_self = NULL;
    kern_lock();
    if (TRACING) trace_doing(t, IS_OFF, 0);
    core_give(t);
    mutexes_leave(t);
    if (t->host) plat_intr_free(t->host);   // nobody interrupts a thread without a core
    t->host = NULL;
    t->host_id = 0;
    t->ended = 1;
    object_signal(&t->object);
    thread_release(t);
    kern_unlock();
}

static void run_thread(void *argument) {
    RtThread *t = argument;
    begin(t);
    t->own->sp = t->stack_top;
    if (!plat_jmp_save(&t->start)) {
        rt_call(t->own, t->entry, 1, t->argument);
        char where[128];
        rt_fatal("guest thread %#x: entry %s returned (Horizon threads end with ExitThread)", t->handle, ldr_describe(t->entry, where, sizeof where));
    }
    end(kern_self);
}

// The frames in between are dropped without a word to them; none of them holds anything of the host
_Noreturn void thread_exit(RtThread *t) {
    if (t->fiber) fiber_exit_thread(t);
    plat_jmp_go(&t->start);
}

uint32_t thread_create(uint64_t entry, uint64_t argument, uint64_t stack_top, int priority, int core, uint32_t *handle) {
    enum { USUAL_CORE = 0 };   // of the process, and for negative values
    if (!entry || !stack_top || priority < BEST_PRIORITY || priority > WORST_PRIORITY || core < -3 || core >= CORES) return NOT_IN_THIS_STATE;
    RtThread *t = new_thread(priority, core < 0 ? USUAL_CORE : core, core < 0 ? ALL_CORES : 1ull << core);
    t->entry = entry;
    t->argument = argument;
    t->stack_top = stack_top & ~15ull;
    *handle = t->handle;
    if (rt_trace & RT_TRACE_SVC) {
        char where[128];
        rt_log("CreateThread %#x entry %s stack %#llx prio %d core %d", t->handle, ldr_describe(entry, where, sizeof where),
               (unsigned long long)t->stack_top, priority, core);
    }
    return DONE;
}

#define HOST_STACK (256ull << 20)   // address space; memory comes as it is used

uint32_t thread_start(uint32_t handle) {
    kern_lock();
    RtThread *t = thread_get(handle);
    int starts = t && !t->started;
    if (starts) {
        t->started = 1;
        t->object.references++;   // until it ends
    }
    kern_unlock();
    if (starts && !plat_thread_spawn(run_thread, t, "guest", HOST_STACK)) rt_fatal("kernel: cannot start a guest thread");
    return t ? DONE : NO_SUCH_HANDLE;
}

// ---------------------------------------------------------------- the main thread

uint32_t kern_main_thread(Cpu **cpu) {
    if (!kern_self) {
        if (main_thread) rt_fatal("kern_main_thread: the main thread already runs on another host thread");
        const RtRange *stacks = &mem_layout()->stack;
        uint64_t top = stacks->base + stacks->size;
        mem_main_stack(top - MAIN_STACK, MAIN_STACK);
        RtThread *t = main_thread = new_thread(MAIN_PRIORITY, 0, ALL_CORES);
        t->is_main = t->started = 1;
        t->object.references++;
        t->stack_top = t->own->sp = top;
        perf_main_thread();
        perf_core_thread(PCORE_MAIN);
        begin(t);
    }
    if (!kern_self->is_main) rt_fatal("kern_main_thread on guest thread %#x, not the main thread", kern_self->handle);
    *cpu = kern_self->own;
    return kern_self->handle;
}

static void run_main(void *function) {
    Cpu *c;
    kern_main_thread(&c);
    if (!plat_jmp_save(&main_thread->start)) ((void (*)(Cpu *))function)(c);
    end(main_thread);
}

void kern_run_on_guest_main(void (*function)(Cpu *c)) {
    PlatThread *host = plat_thread_new_ex(run_main, (void *)function, "guest main", HOST_STACK);
    if (!host) rt_fatal("kernel: cannot start the guest main thread");
    plat_thread_join(host);
}
