// The kernel (runtime/kernel.c, kern_*.c) on real threads, driven through its SVCs as the SDK drives it:
//   order      who is woken by each signal, and what is in the guest's words after it, against a model
//   storm      many threads that share mutexes, condition variables, arbiters and data without locks per core; nothing may get lost
//   way        who has to give way to whom, and how soon; registers of code that is interrupted at any place
//   objects    events, cancellations, time-outs, handles, ends of threads
//   fibers     switches, also from one thread to another
//   time       how long the usual things take (no check)
// Arguments: seed, the parts to run (all but time without them).
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "kernel.h"
#include "platform/platform.h"

static volatile int failed;
static void expect(int holds, const char *f, ...) {
    if (holds || plat_inc32((volatile int32_t *)&failed) > 12) return;
    char text[300];
    va_list a;
    va_start(a, f), vsnprintf(text, sizeof text, f, a), va_end(a);
    printf("  wrong: %s\n", text), fflush(stdout);
}

// ---------------------------------------------------------------- the rest of the runtime
unsigned rt_trace;
const int rt_game_version = 121;
uint32_t prof_render_tid, prof_replay_tid;
static char stacks[2 << 20];
static int logs = -1;
void rt_log(const char *f, ...) {
    if (logs < 0) logs = getenv("SHOW") != NULL;
    if (!logs) return;
    char text[600];
    va_list a;
    va_start(a, f), vsnprintf(text, sizeof text, f, a), va_end(a);
    printf("  log: %s\n", text);
}
static const char *awaited;   // a part of the message that is to come
void rt_fatal(const char *f, ...) {
    char text[300];
    va_list a;
    va_start(a, f), vsnprintf(text, sizeof text, f, a), va_end(a);
    int as_it_should = awaited && strstr(text, awaited);
    printf("FATAL: %s\nkernel: %d failed\n", text, failed + !as_it_should), fflush(stdout);
    _Exit(failed || !as_it_should);
}
const char *cfg_get(const char *n) { return getenv(n); }
const char *cfg_value(const char *n) { return getenv(n) ? getenv(n) : "1"; }
int cfg_bool(const char *n) { return getenv(n) ? strcmp(getenv(n), "0") != 0 : !strcmp(n, "TOTK_HOST_CHECKPOINT"); }
static RtGuestLayout layout;
const RtGuestLayout *mem_layout(void) { return &layout; }
void mem_main_stack(uint64_t a, uint64_t n) {}
void *mem_kernel_alloc(uint64_t n, uint64_t align) { return memset(plat_aligned_alloc(n + align, align < 64 ? 64 : align), 0, n); }
void mem_kernel_free(void *p, uint64_t n) { memset(p, 0xdd, n), plat_aligned_free(p); }
const char *ldr_describe(uint64_t a, char *b, int n) { snprintf(b, (size_t)n, "%#llx", (unsigned long long)a); return b; }
void ipc_handle_closed(int kind, void *o) { ++*(int *)o; }
void perf_main_thread(void) {}
void perf_core_thread(int r) {}
int64_t frame_step_world_us(void) { return 0; }
int rt_ab(void) { return 0; }
void rt_dispatch(CpuB *c) {}

// "Lifted" code: loops until *stop with a known value in every register, and counts changed ones in *wrong. It never looks
// whether its core is wanted.
void lifted_first(void), lifted_last(void), lifted_loop(volatile int *stop, uint64_t *wrong);
__asm__(".text\n.p2align 4\n.globl lifted_first, lifted_last, lifted_loop\nlifted_first: ret\nlifted_loop:\n"
        ".irp r, rbx, rsi, rdi, rbp, r12, r13, r14, r15\npushq %\\r\n.endr\n"
#ifdef _WIN32
        "movq %rdx, %r8\n"
#else
        "movq %rdi, %rcx\nmovq %rsi, %r8\n"
#endif
        "subq $264, %rsp\n.irp n, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15\nmovdqu %xmm\\n, 16 * (\\n - 6)(%rsp)\n.endr\n"
        "stmxcsr 200(%rsp)\nmovl $0x7f80, 204(%rsp)\nldmxcsr 204(%rsp)\n"
        "movabsq $0x123456789abcdef, %rax\n.irp r, rbx, rdx, rsi, rdi, rbp, r9, r10, r11, r12, r13, r14, rax\n"
        "leaq 0x1111(%rax, %rax), %\\r\nmovq %\\r, %rax\n.endr\n"
        "pushq %rax\n.irp n, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14\nleaq 0x7777(%rax, %rax, 2), %rax\nmovq %rax, %xmm\\n\n"
        "vpbroadcastq %xmm\\n, %ymm\\n\n.endr\npopq %rax\n"
        "2:\nstc\n.rept 20\nleaq 1(%rax), %rax\n.endr\nleaq -20(%rax), %rax\njnc 8f\nclc\nnop\nnop\njc 8f\n"
        // the registers against each other: each one is 2 a + 0x1111 of the one before
        ".irp r, rbx, rdx, rsi, rdi, rbp, r9, r10, r11, r12, r13, r14\ncmpq $0, %\\r\nje 8f\n.endr\n"
        "leaq 0x1111(%rbx, %rbx), %r15\ncmpq %r15, %rdx\njne 8f\nleaq 0x1111(%rdx, %rdx), %r15\ncmpq %r15, %rsi\njne 8f\n"
        "leaq 0x1111(%rsi, %rsi), %r15\ncmpq %r15, %rdi\njne 8f\nleaq 0x1111(%rdi, %rdi), %r15\ncmpq %r15, %rbp\njne 8f\n"
        "leaq 0x1111(%rbp, %rbp), %r15\ncmpq %r15, %r9\njne 8f\nleaq 0x1111(%r9, %r9), %r15\ncmpq %r15, %r10\njne 8f\n"
        "leaq 0x1111(%r10, %r10), %r15\ncmpq %r15, %r11\njne 8f\nleaq 0x1111(%r11, %r11), %r15\ncmpq %r15, %r12\njne 8f\n"
        "leaq 0x1111(%r12, %r12), %r15\ncmpq %r15, %r13\njne 8f\nleaq 0x1111(%r13, %r13), %r15\ncmpq %r15, %r14\njne 8f\n"
        "leaq 0x1111(%r14, %r14), %r15\ncmpq %r15, %rax\njne 8f\n"
        "movq %xmm0, %r15\n.irp n, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14\nmovq %r15, %xmm15\nvpbroadcastq %xmm15, %ymm15\n"
        "vpxor %ymm\\n, %ymm15, %ymm15\nvptest %ymm15, %ymm15\njne 8f\nleaq 0x7777(%r15, %r15, 2), %r15\n.endr\n"
        "stmxcsr 204(%rsp)\nmovl 204(%rsp), %r15d\nandl $0xffc0, %r15d\ncmpl $0x7f80, %r15d\njne 8f\n"
        "cmpl $0, (%rcx)\nje 2b\njmp 9f\n8:\nincq (%r8)\n9:\n"
        "ldmxcsr 200(%rsp)\nvzeroupper\n.irp n, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15\nmovdqu 16 * (\\n - 6)(%rsp), %xmm\\n\n.endr\naddq $264, %rsp\n"
        ".irp r, r15, r14, r13, r12, rbp, rdi, rsi, rbx\npopq %\\r\n.endr\nret\nlifted_last: ret\n");
int rt_linked_modules(RtModule *m, int most) {
    static LiftedFn functions[2];
    functions[0] = (LiftedFn)(void *)lifted_first, functions[1] = (LiftedFn)(void *)lifted_last;
    m[0] = (RtModule){.fns = functions, .count = 2};
    return 1;
}

uint64_t rt_call(Cpu *c, uint64_t fn, int n, ...) {
    va_list a;
    va_start(a, n);
    for (int i = 0; i < n; i++) c->x[i] = va_arg(a, uint64_t);
    va_end(a);
    ((GuestFn)(uintptr_t)fn)(c);
    return c->x[0];
}
void rt_svc(Cpu *c, uint32_t n, uint64_t pc) {   // as in svc.c
    kern_checkpoint();
    int *depth = kern_host_depth(c->thread);
    ++*depth;
    if (!kern_svc(c, n)) rt_fatal("svc %#x is nobody's", n);
    if (!--*depth && kern_host_track && kern_preempt_pending(c->thread)) kern_host_left(c->thread);
}

// nn::os in small
static void sdk_create_event(Cpu *c);
static void sdk_writable(Cpu *c) { c->x[0] = LD32(c->x[0]); }
uint64_t ldr_symbol(const char *n) { return (uint64_t)(uintptr_t)(strstr(n, "CreateSystemEvent") ? sdk_create_event : sdk_writable); }

// ---------------------------------------------------------------- helpers for guest code
#define A(p) ((uint64_t)(uintptr_t)(p))
static uint32_t svc(Cpu *c, uint32_t n, uint64_t a, uint64_t b, uint64_t d, uint64_t e) {
    c->x[0] = a, c->x[1] = b, c->x[2] = d, c->x[3] = e;
    rt_svc(c, n, 0);
    return (uint32_t)c->x[0];
}
enum { START = 9, EXIT = 0xa, SLEEP, GET_PRIORITY, SET_PRIORITY, GET_CORES, SET_CORES, THIS_CORE, SIGNAL, CLEAR, CLOSE = 0x16, RESET, SYNC, CANCEL, LOCK, UNLOCK,
       WAIT_KEY, SIGNAL_KEY, GET_ID = 0x25, WAIT_ADDRESS = 0x34, SIGNAL_ADDRESS, SYNC_PREEMPTION, NEW_EVENT = 0x45 };
#define FOREVER (~0ull)
#define MS 1000000ull
static void nap(Cpu *c, uint64_t ns) { svc(c, SLEEP, ns, 0, 0, 0); }

static uint32_t create(Cpu *c, void (*f)(Cpu *), void *argument, int priority, int core) {
    static char *stack = stacks;
    c->x[4] = (uint64_t)priority, c->x[5] = (uint64_t)(int64_t)core;
    c->x[1] = A(f), c->x[2] = A(argument), c->x[3] = A(stack + 4096) & ~15ull;
    rt_svc(c, 8, 0);
    expect(!c->x[0], "CreateThread: %#x", (int)c->x[0]);
    return (uint32_t)c->x[1];
}
static uint32_t run(Cpu *c, void (*f)(Cpu *), void *argument, int priority, int core) {
    uint32_t h = create(c, f, argument, priority, core);
    expect(!svc(c, START, h, 0, 0, 0), "StartThread");
    return h;
}
static void end(Cpu *c) { svc(c, EXIT, 0, 0, 0, 0), rt_fatal("ExitThread came back"); }
static uint32_t wait_one(Cpu *c, uint32_t h, uint64_t ns) { return svc(c, SYNC, 0, A(&h), 1, ns); }
#ifdef OLD
#define kern_present(frame) ((void)0)
#endif
static void join(Cpu *c, uint32_t h) {
    uint32_t r = wait_one(c, h, 10000 * MS);
    if (r) logs = 1, kern_present(600);
    if (r) {   // it hangs, unless the PC is only very busy: then it does end
        int was = kern_thread_state(h);
        if (wait_one(c, h, 30000 * MS)) rt_fatal("thread %#x does not end, it was in state %d and is in %d", h, was, kern_thread_state(h));
    }
    expect(!svc(c, CLOSE, h, 0, 0, 0), "CloseHandle of a thread");
}
static int reaches(Cpu *c, uint32_t h, int state) {
    for (int i = 0; i < 100000; i++) {
        if (kern_thread_state(h) == state) return 1;
        nap(c, i < 100 ? 5000 : 100000);
        if (i > 20000 && failed) return 0;
    }
    return 0;
}

// The SDK's mutex. tag is the thread's handle
static uint32_t peek(volatile uint32_t *a) { return __atomic_load_n(a, __ATOMIC_SEQ_CST); }
static int swap(volatile uint32_t *a, uint32_t *e, uint32_t v) { return __atomic_compare_exchange_n(a, e, v, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); }
static void take(Cpu *c, volatile uint32_t *m, uint32_t tag) {
    for (;;) {
        uint32_t v = 0;
        if (swap(m, &v, tag)) return;
        if (!(v & KERN_WAITERS_BIT)) {
            if (!swap(m, &v, v | KERN_WAITERS_BIT)) continue;
            v |= KERN_WAITERS_BIT;
        }
        svc(c, LOCK, v & ~KERN_WAITERS_BIT, A(m), tag, 0);
        if ((peek(m) & ~KERN_WAITERS_BIT) == tag) return;
    }
}
static void leave(Cpu *c, volatile uint32_t *m, uint32_t tag) {
    uint32_t v = tag;
    if (!swap(m, &v, 0)) svc(c, UNLOCK, A(m), 0, 0, 0);
}
static void signal_key(Cpu *c, volatile uint32_t *key, int n) { if (peek(key)) svc(c, SIGNAL_KEY, A(key), (uint64_t)(int64_t)n, 0, 0); }

static _Thread_local uint64_t random_state;
static uint64_t seed;
static uint64_t rnd(void) {
    random_state ^= random_state << 13, random_state ^= random_state >> 7, random_state ^= random_state << 17;
    return random_state >> 11;
}
static int below(int n) { return (int)(rnd() % (uint64_t)n); }

// ---------------------------------------------------------------- order
enum { WAITERS = 7, PLACES = 2 };
typedef struct { int kind, place, type; uint32_t handle, result; int priority, alive; uint64_t number, ns; volatile int woken; } Waiter;
static volatile uint32_t mutexes[PLACES], keys[PLACES], words[64 * PLACES];
#define WORD(p) words[64 * (p)]
static uint32_t main_handle;

static void waits(Cpu *c) {
    Waiter *w = arg_p(c, 0);
    volatile uint32_t *m = &mutexes[w->place];
    if (w->kind == KERN_WAIT_ADDRESS) w->result = svc(c, WAIT_ADDRESS, A(&WORD(w->place)), (uint64_t)w->type, 100, w->ns);
    else {
        take(c, m, w->handle);
        if (w->kind == KERN_WAIT_CONDVAR) w->result = svc(c, WAIT_KEY, A(m), A(&keys[w->place]), w->handle, w->ns);
        if (!w->result) {
            expect((peek(m) & ~KERN_WAITERS_BIT) == w->handle, "woken without the mutex");
            w->woken = 1;
            while (w->woken == 1) nap(c, 20000);   // the driver looks before the mutex goes on
            leave(c, m, w->handle);
        }
    }
    w->woken = 3;
    end(c);
}

static Waiter *best_of(Waiter *w, int kind, int place) {
    Waiter *b = NULL;
    for (int i = 0; i < WAITERS; i++)
        if (w[i].alive && w[i].kind == kind && w[i].place == place && (!b || w[i].priority < b->priority || (w[i].priority == b->priority && w[i].number < b->number))) b = &w[i];
    return b;
}

static void still_waiting(Cpu *c, Waiter *w, const char *after) {
    for (int i = 0; i < WAITERS; i++) {
        if (!w[i].alive && w[i].kind == KERN_WAIT_ADDRESS) expect(reaches(c, w[i].handle, KERN_THREAD_EXITED), "%s: waiter %d was not woken", after, i);
        if (w[i].alive) expect(kern_thread_state(w[i].handle) == w[i].kind, "%s: waiter %d (priority %d) is in state %d, not %d", after, i, w[i].priority, kern_thread_state(w[i].handle), w[i].kind);
    }
}

static void order(Cpu *c, int rounds) {
    for (int round = 0; round < rounds && failed < 5; round++) {
        Waiter w[WAITERS] = {0};
        uint64_t number = 0;
        int kinds = below(3);   // arbiters, or mutexes with condition variables
        for (int p = 0; p < PLACES; p++) mutexes[p] = main_handle, keys[p] = 0, WORD(p) = 50;
        for (int p = 0; p < PLACES; p++) if (kinds) mutexes[p] = 0;
        int decrements[PLACES] = {0};
        for (int i = 0; i < WAITERS; i++) {
            w[i] = (Waiter){.kind = kinds ? KERN_WAIT_CONDVAR : KERN_WAIT_ADDRESS, .place = below(PLACES), .priority = 28 + below(4) * 5, .alive = 1, .ns = FOREVER, .number = ++number};
            w[i].type = below(2);
            decrements[w[i].place] += !kinds && w[i].type == 1;
            w[i].handle = create(c, waits, &w[i], w[i].priority, -2);
            svc(c, START, w[i].handle, 0, 0, 0);
            expect(reaches(c, w[i].handle, w[i].kind), "waiter %d does not get to wait", i);
        }
        for (int n = below(4); n--;) {
            Waiter *x = &w[below(WAITERS)];
            x->priority = 28 + below(4) * 5;
            expect(!svc(c, SET_PRIORITY, x->handle, (uint64_t)x->priority, 0, 0), "SetThreadPriority");
            expect(!svc(c, GET_PRIORITY, 0, x->handle, 0, 0) && c->x[1] == (uint64_t)x->priority, "GetThreadPriority");
        }
        if (!kinds) for (int p = 0; p < PLACES; p++) {
            expect(WORD(p) == (uint32_t)(50 - decrements[p]), "WaitForAddress: %d after %d decrements", WORD(p), decrements[p]);
            while (best_of(w, KERN_WAIT_ADDRESS, p) && failed < 5) {
                int type = below(3), count = below(5) - 1, waiting = 0, right = below(5) != 0;
                for (int i = 0; i < WAITERS; i++) waiting += w[i].alive && w[i].place == p;
                int32_t was = (int32_t)WORD(p), now = was;
                uint32_t r = svc(c, SIGNAL_ADDRESS, A(&WORD(p)), (uint64_t)type, (uint64_t)(int64_t)(was + !right), (uint64_t)(int64_t)count);
                if (type == 1 && right) now = was + 1;
                if (type == 2 && right) now = count <= 0 ? was - 2 : waiting <= count ? was - 1 : was;
                expect(r == (type && !right ? 0xfa01 : 0) && (int32_t)WORD(p) == now, "SignalToAddress type %d count %d with %d waiting: %#x, value %+d not %+d", type, count, waiting, r, (int32_t)WORD(p) - was, now - was);
                if (!r) for (int n = 0; (count <= 0 || n < count) && waiting--; n++) best_of(w, KERN_WAIT_ADDRESS, p)->alive = 0;
                still_waiting(c, w, "SignalToAddress");
            }
            uint32_t was = WORD(p);
            expect(!svc(c, SIGNAL_ADDRESS, A(&WORD(p)), 2, was, 3) && WORD(p) == was + 1, "SignalToAddress with nobody there");
        } else for (int p = 0; p < PLACES; p++) {
            Waiter *in_mutex = NULL;   // who has it: threads get it one after the other
            while ((best_of(w, KERN_WAIT_CONDVAR, p) || best_of(w, KERN_WAIT_LOCK, p) || in_mutex) && failed < 5) {
                Waiter *x = best_of(w, KERN_WAIT_CONDVAR, p);
                if (x && (!in_mutex || below(2))) {
                    int count = below(4) - 1;
                    expect(peek(&keys[p]) == 1, "the key of a condition variable with waiters is %d", keys[p]);
                    svc(c, SIGNAL_KEY, A(&keys[p]), (uint64_t)(int64_t)count, 0, 0);
                    for (int n = 0; (count <= 0 || n < count) && (x = best_of(w, KERN_WAIT_CONDVAR, p)); n++) {
                        if (in_mutex) x->kind = KERN_WAIT_LOCK, x->number = ++number;
                        else in_mutex = x, x->alive = 0;
                    }
                    expect(peek(&keys[p]) == (best_of(w, KERN_WAIT_CONDVAR, p) != NULL), "the key after a signal is %d", keys[p]);
                } else {
                    in_mutex->woken = 2;
                    expect(reaches(c, in_mutex->handle, KERN_THREAD_EXITED), "a thread does not leave");
                    in_mutex = best_of(w, KERN_WAIT_LOCK, p);
                    if (in_mutex) in_mutex->alive = 0;
                }
                if (in_mutex) for (int i = 0; i < 50000 && in_mutex->woken != 1; i++) nap(c, 20000);
                uint32_t word = in_mutex ? in_mutex->handle | (best_of(w, KERN_WAIT_LOCK, p) ? KERN_WAITERS_BIT : 0) : 0;
                expect((!in_mutex || in_mutex->woken == 1) && peek(&mutexes[p]) == word, "the mutex is %#x, not %#x", mutexes[p], word);
                still_waiting(c, w, "a condition variable");
            }
        }
        for (int i = 0; i < WAITERS; i++) join(c, w[i].handle), expect(!w[i].result, "a waiter's result %#x", w[i].result);
    }
}

// ---------------------------------------------------------------- storm
enum { STORMERS = 14, BINS = 3 };
static struct { volatile uint32_t mutex, filled, emptied; uint64_t inside, sum; int items; long put, got; } __attribute__((aligned(128))) bins[BINS];
static volatile uint32_t semaphore;
static volatile int32_t semaphore_inside, storm_left, core_users[3], cores_seen;
static uint64_t core_counts[3][16];
static volatile int32_t core_total;
static uint32_t storm_events[2][2];

// What the game does: data of a core, without a lock. A thread that may run on several could change between asking and using it
static void on_core(Cpu *c, uint64_t allowed) {
    uint32_t core = svc(c, THIS_CORE, 0, 0, 0, 0);
    if (core > 2 || !(allowed >> core & 1)) { expect(0, "on core %u of %#llx", core, (unsigned long long)allowed); return; }
    __atomic_fetch_or(&cores_seen, 1 << core, __ATOMIC_RELAXED);
    if (allowed & (allowed - 1)) return;
    int alone = plat_inc32(&core_users[core]) == 1;
    uint64_t *n = &core_counts[core][0], v = *(volatile uint64_t *)n;
    for (int i = below(400); i--;) plat_pause();
    *(volatile uint64_t *)n = v + 1;
    alone &= plat_dec32(&core_users[core]) == 0;
    expect(alone, "two threads on core %u", core);
    plat_inc32(&core_total);
}

static void stormer(Cpu *c) {
    int id = (int)c->x[0], steps = (int)c->x[0] >> 8;
    id &= 255;
    uint32_t tag = 0;
    random_state = seed * 977 + (uint64_t)id * 7919 + 13;
    for (int i = 0; i < 10; i++) rnd();
    svc(c, SYNC, 0, A(&storm_events[1][1]), 1, FOREVER);   // the start; the driver has stored the handles by then
    extern uint32_t storm_handles[];
    tag = storm_handles[id];
    uint64_t allowed = 7;
    for (int i = 0; i < steps && failed < 5; i++) {
        __typeof__(&bins[0]) b = &bins[below(BINS)];
        switch (below(12)) {
        case 0: case 1:   // put
            take(c, &b->mutex, tag);
            expect(!b->inside++, "two threads in a mutex");
            b->items++, b->put++, b->sum += (uint64_t)id;
            b->inside--;
            if (below(2)) signal_key(c, &b->filled, below(3)), leave(c, &b->mutex, tag);
            else leave(c, &b->mutex, tag), signal_key(c, &b->filled, 1);
            break;
        case 2: case 3: {   // get, with or without patience. Never without an end: the last ones would wait for ever
            take(c, &b->mutex, tag);
            uint64_t patience = below(3) ? 3 * MS : (uint64_t)below(60) * 1000;
            while (!b->items) {
                uint32_t r = svc(c, WAIT_KEY, A(&b->mutex), A(&b->filled), tag, patience);
                if (r) { expect(r == 0xea01, "WaitProcessWideKeyAtomic: %#x", r), take(c, &b->mutex, tag); break; }
                expect((peek(&b->mutex) & ~KERN_WAITERS_BIT) == tag, "a condition variable without its mutex");
            }
            expect(!b->inside++, "two threads in a mutex");
            if (b->items) b->items--, b->got++;
            b->inside--;
            leave(c, &b->mutex, tag);
            break;
        }
        case 4: case 5: {   // a semaphore of 2 out of an address arbiter
            for (;;) {
                uint32_t v = peek(&semaphore);
                if ((int32_t)v > 0) { if (swap(&semaphore, &v, v - 1)) break; continue; }
                uint32_t r = svc(c, WAIT_ADDRESS, A(&semaphore), 0, 1, 2 * MS);
                expect(!r || r == 0xea01 || r == 0xfa01, "WaitForAddress: %#x", r);
            }
            int n = plat_inc32(&semaphore_inside);
            expect(n <= 2, "%d in a semaphore of 2", n);
            for (int k = below(200); k--;) plat_pause();
            plat_dec32(&semaphore_inside);
            __atomic_fetch_add(&semaphore, 1, __ATOMIC_SEQ_CST);
            svc(c, SIGNAL_ADDRESS, A(&semaphore), 0, 0, 1);
            break;
        }
        case 6: nap(c, below(2) ? 0 : (uint64_t)below(40) * 1000); break;
        case 7: svc(c, SET_PRIORITY, KERN_H_CURRENT_THREAD, 40 + (uint64_t)below(8), 0, 0); break;
        case 8: allowed = 1 + (uint64_t)below(7), svc(c, SET_CORES, KERN_H_CURRENT_THREAD, (uint64_t)-3, allowed, 0); break;
        case 9: { int away = kern_core_away(); for (int k = below(500); k--;) plat_pause(); kern_core_back(&away); break; }
        case 10: svc(c, SIGNAL, storm_events[0][0], 0, 0, 0), svc(c, RESET, storm_events[0][1], 0, 0, 0); break;
        case 11: wait_one(c, storm_events[0][1], (uint64_t)below(50) * 1000); break;
        }
        on_core(c, allowed);
    }
    plat_dec32(&storm_left);
    end(c);
}
uint32_t storm_handles[STORMERS];

static void expect_cores(Cpu *c, uint32_t h, uint64_t cores) {
    expect(!svc(c, GET_CORES, 0, 0, h, 0) && c->x[2] == cores, "a new thread may run on %#llx", (unsigned long long)c->x[2]);
}

static void storm(Cpu *c, int steps) {
    semaphore = 2, storm_left = STORMERS;
    for (int i = 0; i < 2; i++) svc(c, NEW_EVENT, 0, 0, 0, 0), storm_events[i][0] = (uint32_t)c->x[1], storm_events[i][1] = (uint32_t)c->x[2];
    kern_core_stats_reset();
    for (int i = 0; i < STORMERS; i++) storm_handles[i] = run(c, stormer, (void *)(uintptr_t)(i | steps << 8), 40 + i % 6, i % 5 == 4 ? 1 : -2), expect_cores(c, storm_handles[i], i % 5 == 4 ? 2 : 7), svc(c, SET_CORES, storm_handles[i], 0, 7, 0);
    svc(c, SIGNAL, storm_events[1][0], 0, 0, 0);
    for (int i = 0; i < STORMERS; i++) join(c, storm_handles[i]);
    int now, most;
    kern_core_stats(&now, &most);
    uint64_t counted = 0;
    for (int i = 0; i < 3; i++) counted += core_counts[i][0];
    expect(counted == (uint64_t)core_total && most == 3 && now == 1 && cores_seen == 7, "the cores: %d of %d counted, %d held at most, %d now, mask %d", (int)counted, core_total, most, now, cores_seen);
    for (int i = 0; i < BINS; i++) expect(bins[i].put - bins[i].got == bins[i].items && !bins[i].mutex, "a bin: %ld put, %ld got, %d there", bins[i].put, bins[i].got, bins[i].items);
    expect(semaphore == 2, "the semaphore is %d", semaphore);
    for (int i = 0; i < 4; i++) svc(c, CLOSE, storm_events[i / 2][i % 2], 0, 0, 0);
}

// ---------------------------------------------------------------- way
static volatile int stop, ready, interrupted;
static uint64_t wrong_registers;
static volatile uint16_t *lock_flags;   // of the thread that does not look up: how many spin locks it has, and whether it is wanted
static void hog(Cpu *c) {   // lifted code without an end
    lock_flags = (volatile uint16_t *)(uintptr_t)(c->tpidrro + 0x100);
    lock_flags[0] = (uint16_t)c->x[0];
    ready = 1;
    kern_checkpoint();
    lifted_loop(&stop, &wrong_registers);
    if (lock_flags[0]) {
        lock_flags[0] = 0;
        expect(!interrupted || lock_flags[1] == 1, "nobody told the spin lock's owner");
        ready = 5;
        svc(c, SYNC_PREEMPTION, 0, 0, 0, 0);
        expect(ready == 6 && !lock_flags[1], "SynchronizePreemptionState does not give way");
    }
    end(c);
}
static double late_ms;
// How late the PC itself is with a short sleep: next to nothing, unless other programs want all its processors
static double pc_late_ms(void) {
    uint64_t sum = 0;
    for (int i = 0; i < 100; i++) {
        uint64_t t = kern_now_ns();
        plat_wait_ns(50000);
        sum += kern_now_ns() - t - 50000;
    }
    return (double)sum / 1e8;
}
static void sleeper(Cpu *c) {   // the better thread of the same core
    uint64_t sum = 0, n = c->x[0];
    for (uint64_t i = 0; i < n; i++) {
        nap(c, 300000);
        uint64_t t = kern_now_ns();
        nap(c, 50000);
        sum += kern_now_ns() - t - 50000;
    }
    late_ms = (double)sum / 1e6 / (double)n;
    stop = 1;
    end(c);
}
static void once(Cpu *c) { ready = ready == 5 ? 6 : 9, end(c); }

static volatile int calls;
static void calls_on(Cpu *c) {   // game code that makes indirect calls and leaves spin locks, for the time in x0
    uint64_t end_at = kern_now_ns() + c->x[0];
    calls = 1;
    while (kern_now_ns() < end_at && !stop) kern_checkpoint(), svc(c, SYNC_PREEMPTION, 0, 0, 0, 0), plat_pause();
    end(c);
}
static volatile uint32_t lent[2];
static uint32_t lent_tag[4];
static volatile uint64_t got_at;
static void lender_low(Cpu *c) {   // has lent[0], needs a while on core 0
    take(c, &lent[0], lent_tag[0]), ready = 1;
    while (ready < 2) nap(c, 50000);
    for (int i = 0; i < 2000; i++) kern_checkpoint(), plat_pause();
    leave(c, &lent[0], lent_tag[0]);
    end(c);
}
static void lender_middle(Cpu *c) { take(c, &lent[1], lent_tag[1]), take(c, &lent[0], lent_tag[1]), leave(c, &lent[0], lent_tag[1]), leave(c, &lent[1], lent_tag[1]), end(c); }
static void lender_high(Cpu *c) { take(c, &lent[c->x[0]], lent_tag[2]), got_at = kern_now_ns(), leave(c, &lent[peek(&lent[1]) == lent_tag[2]], lent_tag[2]), end(c); }

static void inheritance(Cpu *c, int chain) {
    stop = ready = calls = 0, got_at = 0, lent[0] = lent[1] = 0;
    uint32_t h[4] = {create(c, lender_low, NULL, 50, 0), create(c, lender_middle, NULL, 48, 1), create(c, lender_high, (void *)(uintptr_t)chain, 30, 2), create(c, calls_on, (void *)(2000 * MS), 45, 0)};
    memcpy(lent_tag, h, sizeof h);
    svc(c, START, h[0], 0, 0, 0);
    while (!ready) nap(c, 20000);
    if (chain) svc(c, START, h[1], 0, 0, 0), expect(reaches(c, h[1], KERN_WAIT_LOCK), "the middle one does not wait");
    svc(c, START, h[2], 0, 0, 0), expect(reaches(c, h[2], KERN_WAIT_LOCK), "the high one does not wait");
    svc(c, START, h[3], 0, 0, 0);
    while (!calls) nap(c, 20000);
    uint64_t begin = kern_now_ns();
    ready = 2;
    while (!got_at && kern_now_ns() - begin < 5000 * MS) nap(c, 100000);
    double ms = (double)(got_at - begin) / 1e6;
    expect(ms < 1000, "%s: a thread waited %.0f ms for a mutex whose owner had to wait for a thread between the two", chain ? "chain" : "mutex", ms);
    stop = 1;
    for (int i = 0; i < 4; i++) if (i != 1 || chain) join(c, h[i]); else svc(c, CLOSE, h[1], 0, 0, 0);
}

static void way(Cpu *c, int old) {
    const char *mode = getenv("TOTK_ASYNC_PREEMPT");
    int interrupts = !mode || !strcmp(mode, "1"), inherits = !mode || strcmp(mode, "0");
    interrupted = interrupts, logs = getenv("SHOW") != NULL;
    double before = pc_late_ms();
    // the first one never looks up; the second one is better and wants the core again and again
    stop = ready = 0;
    uint32_t h = run(c, hog, 0, 50, 1);
    while (!ready) nap(c, 20000);
    uint32_t s = run(c, sleeper, (void *)(uintptr_t)(interrupts ? 150 : 1), 40, 1);
    if (!interrupts) {
        nap(c, 60 * MS);
        expect(!stop && kern_thread_state(s) == 0, "without interruptions a thread left lifted code");
        stop = 1;
    }
    join(c, s), join(c, h);
    if (interrupts) {
        double after = pc_late_ms(), pc = before > after ? before : after;
        expect(late_ms > 0.02 && late_ms < 3 + 10 * pc, "a core came %.2f ms late, the PC itself is %.2f ms late", late_ms, pc);
    }
    expect(!wrong_registers, "an interruption changed registers");
    if (interrupts && getenv("SHOW")) printf("  a core comes %.2f ms after it is wanted from a loop\n", late_ms);
    if (inherits) {   // in a spin lock of the SDK
        stop = ready = 0;
        h = run(c, hog, (void *)1, 50, 1);
        while (!ready) nap(c, 20000);
        s = run(c, once, NULL, 40, 1);
        // its host thread may take long to begin
        for (uint64_t from = kern_now_ns(); kern_now_ns() - from < (interrupts ? 2000 : 30) * MS && !(interrupts && lock_flags[1]);) nap(c, 100000);
        nap(c, 3 * MS);
        expect(ready == 1, "the owner of a spin lock had to give way");
        stop = 1;
        join(c, s), join(c, h);
        inheritance(c, 0);
        if (!old) inheritance(c, 1);
    }
    // equals: a yield lets them take turns, a checkpoint does not
    stop = calls = 0;
    h = run(c, calls_on, (void *)(40 * MS), 44, 2);
    while (!calls) nap(c, 20000);
    uint64_t begin = kern_now_ns();
    s = run(c, once, NULL, 44, 2);
    join(c, s);
    expect(kern_now_ns() - begin > 10 * MS, "a thread gave way to one that is no better");
    join(c, h);
    // the ideal core, and one that is not allowed any more
    svc(c, SET_CORES, KERN_H_CURRENT_THREAD, 2, 4, 0);
    expect(svc(c, THIS_CORE, 0, 0, 0, 0) == 2, "not on the only core allowed");
    expect(!svc(c, GET_CORES, 0, 0, KERN_H_CURRENT_THREAD, 0) && c->x[1] == 2 && c->x[2] == 4, "GetThreadCoreMask");
    svc(c, SET_CORES, KERN_H_CURRENT_THREAD, (uint64_t)-1, 7, 0);
    expect(!svc(c, GET_CORES, 0, 0, KERN_H_CURRENT_THREAD, 0) && c->x[1] == 0 && c->x[2] == 7, "GetThreadCoreMask without an ideal core");
    nap(c, 1000);
    expect(svc(c, THIS_CORE, 0, 0, 0, 0) == 0, "not on the ideal core, though it is free");
}

// ---------------------------------------------------------------- objects
static volatile int taking_turns, last_turn, twice;
static void yields(Cpu *c) {   // two of these on one core: after each yield it is the other's turn
    int me = (int)c->x[0];
    ++taking_turns;
    while (taking_turns < 2) nap(c, 0);
    for (int i = 0; i < 500; i++) {
        twice += last_turn == me;
        last_turn = me;
        nap(c, 0);
    }
    end(c);
}
static int came[8], came_count;
static void comes(Cpu *c) { came[came_count++] = (int)c->x[0], end(c); }
static void yield(Cpu *c) {
    uint32_t a = run(c, yields, (void *)1, 40, 1), b = run(c, yields, (void *)2, 40, 1);
    join(c, a), join(c, b);
    expect(twice < 5, "a yield: %d of 1000 turns were taken twice", twice);
    // a core that becomes free goes to the best that waits for it, whoever came first
    enum { LINE = 5 };
    static const int priorities[LINE] = {46, 42, 50, 38, 42};
    uint32_t h[LINE];
    stop = calls = 0;
    a = run(c, calls_on, (void *)(2000 * MS), 30, 1);
    while (!calls) nap(c, 20000);
    for (int i = 0; i < LINE; i++) {
        h[i] = run(c, comes, (void *)(uintptr_t)i, priorities[i], 1);
        nap(c, 2 * MS);
    }
    nap(c, 100 * MS);   // until all of them wait, also on a busy PC
    stop = 1;
    join(c, a);
    for (int i = 0; i < LINE; i++) join(c, h[i]);
    expect(came[0] == 3 && came[1] == 1 && came[2] == 4 && came[3] == 0 && came[4] == 2, "a free core went to %d %d %d %d %d", came[0], came[1], came[2], came[3], came[4]);
}

// One waiter and one signal at a time: a signal that nobody gets is lost for good
static volatile uint32_t only_mutex, only_key[2];
static uint32_t pass_tag[2];
static volatile int whose, lost;
static void passes(Cpu *c) {
    int me = (int)c->x[0];
    uint32_t tag = pass_tag[me];
    for (int i = 0; i < 1500; i++) {
        take(c, &only_mutex, tag);
        while (whose != me)
            if (svc(c, WAIT_KEY, A(&only_mutex), A(&only_key[me]), tag, 50 * MS)) take(c, &only_mutex, tag), lost += whose == me;
        whose = !me;
        signal_key(c, &only_key[!me], 1);
        leave(c, &only_mutex, tag);
    }
    end(c);
}
static void signals(Cpu *c) {
    uint32_t h[2] = {create(c, passes, (void *)0, 44, 1), create(c, passes, (void *)1, 44, 2)};
    pass_tag[0] = h[0], pass_tag[1] = h[1];
    for (int i = 0; i < 2; i++) svc(c, START, h[i], 0, 0, 0);
    for (int i = 0; i < 2; i++) join(c, h[i]);
    expect(lost < 3, "%d signals got lost", lost);
}

static uint32_t object_handles[3], object_result;
static uint64_t object_index, object_ns;
static void waits_for_objects(Cpu *c) {
    int n = (int)c->x[0];
    object_result = svc(c, SYNC, 0, A(object_handles), (uint64_t)n, object_ns), object_index = c->x[1];
    end(c);
}
static uint32_t wait_for_objects(Cpu *c, int n, uint64_t ns) {
    object_ns = ns, object_index = 99, object_result = 1;
    uint32_t h = run(c, waits_for_objects, (void *)(uintptr_t)n, 44, -2);
    expect(reaches(c, h, KERN_WAIT_SYNC), "a thread does not wait for objects");
    return h;
}
static void ends_at_once(Cpu *c) { end(c); }
static void ends_with_mutex(Cpu *c) { take(c, &lent[0], lent_tag[0]); ready = 1; while (ready < 2) nap(c, 20000); end(c); }
static void waits_for_mutex(Cpu *c) { take(c, &lent[0], lent_tag[1]); leave(c, &lent[0], lent_tag[1]); end(c); }
static void nested(Cpu *c) { if (c->x[0]) rt_call(c, A(nested), 1, c->x[0] - 1); end(c); }
static void sdk_create_event(Cpu *c) {
    uint64_t e = c->x[0];
    svc(c, NEW_EVENT, 0, 0, 0, 0);
    ST32(e, (uint32_t)c->x[1]), ST32(e + 4, (uint32_t)c->x[2]), ST8(e + 0x28, 1);
    c->x[0] = 0;
}
static void signals_later(void *e) { plat_wait_ns(3 * MS); kern_signal_system_event(A(e)); }

static void objects(Cpu *c, int old) {
    svc(c, NEW_EVENT, 0, 0, 0, 0);
    uint32_t w = (uint32_t)c->x[1], r = (uint32_t)c->x[2], self = KERN_H_CURRENT_THREAD;
    expect(main_handle == 0x1001 && svc(c, GET_ID, 0, self, 0, 0) == 0 && c->x[1] == 0x51, "the main thread");
    uint32_t t = run(c, ends_at_once, NULL, 44, -2);
    expect(!svc(c, GET_ID, 0, t, 0, 0), "GetThreadId"), join(c, t);
    expect(wait_one(c, t, 0) == 0xe401 && svc(c, CLOSE, t, 0, 0, 0) == 0xe401 && svc(c, START, t, 0, 0, 0) == 0xe401, "a closed handle");
    svc(c, NEW_EVENT, 0, 0, 0, 0);
    expect((uint32_t)c->x[1] == t, "handles are not used again: %#x, not %#x", (int)c->x[1], t);
    uint32_t w2 = (uint32_t)c->x[1], r2 = (uint32_t)c->x[2];
    expect(wait_one(c, w, 0) == 0xe401 && wait_one(c, 5, 0) == 0xe401 && wait_one(c, 0, 0) == 0xe401 && wait_one(c, r, 0) == 0xea01 && wait_one(c, self, 0) == 0xea01, "WaitSynchronization of an event");
    expect(svc(c, SYNC, 0, A(&r), 65, 0) == 0xfa01 && svc(c, SYNC, 0, 0, 1, 0) == 0xfa01 && svc(c, SYNC, 0, 0, 0, 0) == 0xea01, "WaitSynchronization with wrong arguments");
    expect(svc(c, SIGNAL, r, 0, 0, 0) == 0xe401 && svc(c, RESET, w, 0, 0, 0) == 0xe401 && svc(c, RESET, main_handle, 0, 0, 0) == 0xfa01 && svc(c, RESET, r, 0, 0, 0) == 0xfa01, "events with wrong handles");
    expect(!svc(c, SIGNAL, w, 0, 0, 0) && !wait_one(c, r, 0) && !wait_one(c, r, FOREVER) && !svc(c, RESET, r, 0, 0, 0) && wait_one(c, r, 0) == 0xea01, "signal and reset");
    expect(!svc(c, SIGNAL, w, 0, 0, 0) && !svc(c, CLEAR, r, 0, 0, 0) && wait_one(c, r, 0) == 0xea01 && !svc(c, SIGNAL, w, 0, 0, 0) && !svc(c, CLEAR, w, 0, 0, 0) && wait_one(c, r, 0) == 0xea01, "signal and clear");
    uint32_t both[2] = {r2, r}, bad[2] = {r, 7};
    svc(c, SIGNAL, w, 0, 0, 0);
    expect(!svc(c, SYNC, 0, A(both), 2, 0) && c->x[1] == 1 && svc(c, SYNC, 0, A(bad), 2, 0) == 0xe401, "WaitSynchronization of two");
    svc(c, CLEAR, w, 0, 0, 0);
    // times are never too short
    for (int i = 0; i < 30; i++) {
        uint64_t ns = 1 + (uint64_t)below(3000000), begin = kern_now_ns();
        uint32_t result = i % 3 == 0 ? wait_one(c, r, ns) : i % 3 == 1 ? svc(c, WAIT_ADDRESS, A(&WORD(0)), 2, WORD(0), ns) : (nap(c, ns), 0xea01);
        uint64_t took = kern_now_ns() - begin;
        expect(result == 0xea01 && took >= ns && took < ns + 60 * MS, "%d us took %d us: %#x", (int)(ns / 1000), (int)(took / 1000), result);
    }
    expect(svc(c, WAIT_ADDRESS, A(&WORD(0)), 2, WORD(0) + 1, FOREVER) == 0xfa01 && svc(c, WAIT_ADDRESS, A(&WORD(0)), 3, 0, 0) == 0xf001 && svc(c, SIGNAL_ADDRESS, A(&WORD(0)), 3, 0, 0) == 0xf001, "arbiters with wrong arguments");
    WORD(0) = 4;
    expect(svc(c, WAIT_ADDRESS, A(&WORD(0)), 1, 5, 0) == 0xea01 && WORD(0) == 3 && svc(c, WAIT_ADDRESS, A(&WORD(0)), 0, 3, FOREVER) == 0xfa01, "an arbiter that counts down");
    lent[0] = main_handle, keys[0] = 0;
    expect(svc(c, WAIT_KEY, A(&lent[0]), A(&keys[0]), main_handle, 0) == 0xea01 && !lent[0] && keys[0] == 1, "a condition variable without patience");
    svc(c, SIGNAL_KEY, A(&keys[0]), 1, 0, 0);
    expect(!keys[0], "a key that nobody waits for");
    expect(!svc(c, LOCK, main_handle, A(&lent[0]), 5, 0) && !lent[0], "a mutex that is free again");
    // several waiters, each woken by its own; a pulse is enough
    object_handles[0] = r2, object_handles[1] = r, object_handles[2] = main_handle;
    t = wait_for_objects(c, 3, FOREVER), svc(c, SIGNAL, w, 0, 0, 0), join(c, t);
    expect(!object_result && object_index == 1, "woken by the second of three: %#x, %d", object_result, (int)object_index);
    svc(c, CLEAR, w, 0, 0, 0);
    if (!old) {
        t = wait_for_objects(c, 3, 2000 * MS);
        int away = kern_core_away();
        kern_event_signal(w), kern_core_back(&away), svc(c, CLEAR, w, 0, 0, 0), join(c, t);
        t = wait_for_objects(c, 2, FOREVER), svc(c, CLOSE, r, 0, 0, 0), svc(c, SIGNAL, w, 0, 0, 0), join(c, t);
        expect(!object_result && object_index == 1, "a closed handle ended a wait: %#x", object_result);
        svc(c, CLEAR, w, 0, 0, 0), r = kern_event_readable(w);
    }
    object_handles[0] = run(c, ends_at_once, NULL, 44, -2), t = object_handles[0];
    svc(c, SYNC, 0, A(object_handles), 1, FOREVER), join(c, t);
    // cancelled: now, or at the next wait that is one
    object_handles[0] = r, object_handles[1] = r2;
    t = wait_for_objects(c, 2, FOREVER), svc(c, CANCEL, t, 0, 0, 0), join(c, t);
    expect(object_result == 0xec01, "a cancelled wait: %#x", object_result);
    svc(c, CANCEL, main_handle, 0, 0, 0), svc(c, SIGNAL, w, 0, 0, 0);
    expect(!wait_one(c, r, FOREVER) && wait_one(c, r2, 0) == 0xea01 && wait_one(c, r2, 300 * MS) == 0xec01 && wait_one(c, r2, 1) == 0xea01, "a cancellation in advance");
    expect(svc(c, CANCEL, 3, 0, 0, 0) == 0xe401, "a cancellation of nothing");
    // services
    int closed = 0;
    uint32_t s = kern_handle_new(KERN_SESSION, &closed);
    expect(kern_handle_get(s, KERN_SESSION) == &closed && !kern_handle_get(s, KERN_TMEM) && wait_one(c, s, 0) == 0xe401 && !svc(c, CLOSE, s, 0, 0, 0) && closed == 1, "a session's handle");
    uint32_t sw = kern_event_new(), sr = kern_event_readable(sw), sr2 = kern_event_readable(sw);
    kern_handle_close(sr), kern_event_signal(sw);
    expect(sr != sr2 && !wait_one(c, sr2, 0), "a service's event");
    kern_handle_close(sw);
    expect(!wait_one(c, sr2, 0), "an event of which one end is closed"), kern_handle_close(sr2);
    static uint8_t event[2][0x30] __attribute__((aligned(16)));
    expect(!kern_signal_bound_system_event(A(event[0])), "a system event that is not bound");
    kern_bind_system_event(c, A(event[0]), 1);
    uint32_t first = LD32(A(event[0]));
    kern_bind_system_event(c, A(event[0]), 1);
    expect(LD32(A(event[0])) == first, "bound twice");
    PlatThread *p = plat_thread_new(signals_later, event[0], "signals");
    expect(!wait_one(c, LD32(A(event[0]) + 4), 5000 * MS), "a system event signalled by the host"), plat_thread_join(p);
    event[0][0x28] = 0, svc(c, CLOSE, first, 0, 0, 0), svc(c, CLOSE, LD32(A(event[0]) + 4), 0, 0, 0);
    svc(c, NEW_EVENT, 0, 0, 0, 0);   // an event of the game gets its number
    const uint32_t other = (uint32_t)c->x[1], other_end = (uint32_t)c->x[2];
    kern_signal_system_event(A(event[0]));
    expect(!kern_signal_bound_system_event(A(event[0])), "a system event that is gone");
    if (!old) expect(other == first && wait_one(c, other_end, 0) == 0xea01, "the signal went to an event that has the number now");
    svc(c, CLOSE, other, 0, 0, 0), svc(c, CLOSE, other_end, 0, 0, 0);
    kern_bind_system_event(c, A(event[0]), 1), kern_signal_system_event(A(event[1]));
    expect(kern_signal_bound_system_event(A(event[0])) && !wait_one(c, LD32(A(event[0]) + 4), 0) && !wait_one(c, LD32(A(event[1]) + 4), 0), "a system event made again");
    // ends
    t = run(c, nested, (void *)5, 44, -2), join(c, t);
    uint64_t before = kern_threads_created();
    for (int i = 0; i < 40; i++) t = run(c, ends_at_once, NULL, 28 + i % 30, i % 4 - 1), svc(c, CLOSE, t, 0, 0, 0);
    expect(kern_threads_created() == before + 40, "threads created");
    ready = 0, lent[0] = 0;
    lent_tag[0] = create(c, ends_with_mutex, NULL, 44, -2), svc(c, START, lent_tag[0], 0, 0, 0);
    while (!ready) nap(c, 20000);
    lent_tag[1] = create(c, waits_for_mutex, NULL, 40, -2), svc(c, START, lent_tag[1], 0, 0, 0), reaches(c, lent_tag[1], KERN_WAIT_LOCK);
    ready = 2, join(c, lent_tag[0]), svc(c, UNLOCK, A(&lent[0]), 0, 0, 0), join(c, lent_tag[1]);
    svc(c, CLEAR, w, 0, 0, 0);
    const uint32_t rest[] = {w, r, w2, r2};
    for (int i = 0; i < 4; i++) expect(!svc(c, CLOSE, rest[i], 0, 0, 0), "CloseHandle");
    uint32_t ids[64], n = (uint32_t)kern_guest_tids(ids, 64);
    expect(n >= 1 && n < 45, "%u guest threads", n);
    c->x[4] = 27, c->x[5] = 0, c->x[1] = c->x[3] = A(stacks);
    rt_svc(c, 8, 0), expect(c->x[0] == 0xfa01, "a thread with a wrong priority");
}

// ---------------------------------------------------------------- fibers
static uint8_t fiber[3][64] __attribute__((aligned(16)));
static char fiber_stack[3][4096];
static int turns, fiber_last;
static void make_fiber(Cpu *c, int i, void (*f)(Cpu *)) {
    c->x[0] = A(fiber[i]), c->x[1] = A(f), c->x[2] = (uint64_t)i, c->x[3] = A(fiber_stack[i]), c->x[4] = 4096;
    kern_fiber_initialize(c);
}
static void go(Cpu *c, int i) { c->x[0] = A(fiber[i]), kern_fiber_switch(c); }
static void turn(Cpu *c) {
    int me = (int)c->x[0];
    uint64_t tls = c->tpidr;
    expect(c->sp == (A(fiber_stack[me]) + 4096 & ~15ull) && c->fpcr == 0x400000, "a fiber's stack or its control register");
    while (turns < 4000) {
        turns++, fiber_last = me;
        for (int i = 19; i < 30; i++) c->x[i] = (uint64_t)turns * 77 + (uint64_t)i;
        int was = turns;
        go(c, 1 - me);
        expect(fiber_last == 1 - me && c->x[25] == (uint64_t)was * 77 + 25 && c->tpidr == tls, "registers of a fiber");
        kern_fiber_current(c), expect(c->x[0] == A(fiber[me]), "GetCurrentFiber");
    }
    c->x[0] = 0;
}
static volatile int stage;
static void travels(Cpu *c) {   // begins on one thread, inside a host call, and goes on in another
    uint64_t first = c->tpidrro;
    expect(*kern_host_depth(c->thread) == 0, "a new fiber's depth");
    go(c, 1);
    expect(c->tpidrro != first && *kern_host_depth(c->thread) == 0 && kern_cpu() == c, "a fiber on another thread has its registers");
    nap(c, 100000), stage = 3;
    go(c, 2);
}
static void parks(Cpu *c) { stage = 1; int t = 1; (void)t; end(c); }
static void rides(Cpu *c) { stage = 2; end(c); }
static void thread_one(Cpu *c) { *kern_host_depth(c->thread) = 3; make_fiber(c, 1, parks), go(c, 0), rt_fatal("came back"); }
static void thread_two(Cpu *c) { make_fiber(c, 2, rides); *kern_host_depth(c->thread) = 2; go(c, 0), rt_fatal("came back"); }

static void fibers(Cpu *c, int old) {
    c->fpcr = 0x400000;
    make_fiber(c, 0, turn), make_fiber(c, 1, turn);
    c->x[25] = 4711;
    go(c, 0);
    expect(turns == 4000 && c->x[25] == 4711, "fibers took %d turns", turns);
    kern_fiber_current(c), expect(!c->x[0], "GetCurrentFiber on a thread");
    c->fpcr = 0;
    for (int i = 0; i < 2; i++) c->x[0] = A(fiber[i]), kern_fiber_finalize(c);
    if (old) return;
    make_fiber(c, 0, travels);
    uint32_t second = create(c, thread_two, NULL, 44, -2);   // now, or it may get the first one's memory
    uint32_t t = run(c, thread_one, NULL, 44, -2);
    join(c, t), expect(stage == 1, "ExitThread on a fiber");
    svc(c, START, second, 0, 0, 0), t = second;
    join(c, t), expect(stage == 2, "a fiber that changed threads, stage %d", stage);
    for (int i = 0; i < 3; i++) c->x[0] = A(fiber[i]), kern_fiber_finalize(c);
}

// ---------------------------------------------------------------- time
static volatile uint32_t ping, pong;
static uint32_t ping_events[4];
static void answers(Cpu *c) {
    int n = (int)c->x[0];
    for (int i = 0; i < n; i++) {
        while (!peek(&ping)) svc(c, WAIT_ADDRESS, A(&ping), 2, 0, FOREVER);
        ping = 0, __atomic_store_n(&pong, 1, __ATOMIC_SEQ_CST), svc(c, SIGNAL_ADDRESS, A(&pong), 0, 0, 1);
    }
    end(c);
}
static int inside_work, outside_work;
static void contends(Cpu *c) {
    int id = (int)c->x[0];
    svc(c, SYNC, 0, A(&storm_events[1][1]), 1, FOREVER);
    for (int i = 0; i < 20000; i++) {
        take(c, &lent[0], storm_handles[id]), bins[0].sum++;
        for (int k = 0; k < inside_work; k++) plat_pause();
        leave(c, &lent[0], storm_handles[id]);
        for (int k = 0; k < outside_work; k++) plat_pause();
    }
    end(c);
}
static void show(const char *what, uint64_t begin, int n) { printf("%-44s %8.0f ns\n", what, (double)(kern_now_ns() - begin) / n); }
static void sleeps(Cpu *c) { wait_one(c, storm_events[0][1], FOREVER), end(c); }
static void timing(Cpu *c) {
    svc(c, NEW_EVENT, 0, 0, 0, 0), storm_events[0][0] = (uint32_t)c->x[1], storm_events[0][1] = (uint32_t)c->x[2];
    uint32_t many[40];
    for (int i = 0; i < 40; i++) many[i] = run(c, sleeps, NULL, 44, -2);   // as in the game, most threads wait for something
    nap(c, 20 * MS);
    svc(c, NEW_EVENT, 0, 0, 0, 0);
    uint32_t w = (uint32_t)c->x[1], r = (uint32_t)c->x[2];
    uint64_t begin = kern_now_ns();
    for (int i = 0; i < 200000; i++) svc(c, SIGNAL_KEY, A(&keys[0]), 1, 0, 0);
    show("signal a condition variable nobody waits for", begin, 200000), begin = kern_now_ns();
    for (int i = 0; i < 200000; i++) svc(c, SIGNAL_ADDRESS, A(&WORD(1)), 0, 0, 1);
    show("signal an address nobody waits for", begin, 200000), begin = kern_now_ns();
    for (int i = 0; i < 200000; i++) wait_one(c, r, 0);
    show("look at an event", begin, 200000), begin = kern_now_ns();
    uint32_t t = run(c, answers, (void *)20000, 44, -2);
    for (int i = 0; i < 20000; i++) {
        ping = 1, svc(c, SIGNAL_ADDRESS, A(&ping), 0, 0, 1);
        while (!peek(&pong)) svc(c, WAIT_ADDRESS, A(&pong), 2, 0, FOREVER);
        pong = 0;
    }
    show("there and back between two threads", begin, 20000), join(c, t);
    for (int busy = 0; busy < 3; busy++) {
        inside_work = busy * 2, outside_work = busy * 20;
        uint64_t sum = 0, most = 0;
        for (int again = 0; again < 8; again++) {
            svc(c, NEW_EVENT, 0, 0, 0, 0), storm_events[1][0] = (uint32_t)c->x[1], storm_events[1][1] = (uint32_t)c->x[2];
            lent[0] = 0;
            for (int i = 0; i < 6; i++) storm_handles[i] = run(c, contends, (void *)(uintptr_t)i, 44, -2);
            nap(c, 5 * MS);
            begin = kern_now_ns(), svc(c, SIGNAL, storm_events[1][0], 0, 0, 0);
            for (int i = 0; i < 6; i++) join(c, storm_handles[i]);
            uint64_t took = kern_now_ns() - begin;
            sum += took, most = took > most ? took : most;
        }
        printf("one mutex among six threads, %d and %d pauses %11.0f ns, at most %.0f\n", inside_work, outside_work, (double)sum / 8 / 120000, (double)most / 120000);
    }
    begin = kern_now_ns();
    for (int i = 0; i < 300; i++) join(c, run(c, ends_at_once, NULL, 44, -2));
    show("a thread from begin to end", begin, 300);
    svc(c, SIGNAL, w, 0, 0, 0), svc(c, SIGNAL, storm_events[0][0], 0, 0, 0);
    for (int i = 0; i < 40; i++) join(c, many[i]);
}

// ----------------------------------------------------------------
static int argument_count;
static char **arguments;
static int wanted(const char *part) {
    if (argument_count < 3) return strcmp(part, "time") != 0;
    for (int i = 2; i < argument_count; i++) if (!strcmp(arguments[i], part)) return 1;
    return 0;
}
static void on_exit_nothing(Cpu *c) {}
static void guest(Cpu *c) {
    Cpu *same;
    main_handle = kern_main_thread(&same);
    random_state = seed;
    for (int i = 0; i < 10; i++) rnd();
    int old = getenv("OLD_KERNEL") != NULL, traced = getenv("TRACED") != NULL;
    expect(same == c && kern_cpu() == c && c->sp == layout.stack.base + layout.stack.size && LD64(c->tpidrro + 0x1f8) == c->tpidrro + 0x200, "the main thread's registers");
    if (traced) rt_trace = RT_TRACE_SCHED;
    if (wanted("objects")) objects(c, old);
    if (wanted("order")) order(c, 40);
    if (wanted("yield")) yield(c);
    if (wanted("signals")) signals(c);
    if (wanted("storm")) storm(c, 4000);
    if (wanted("way")) way(c, old);
    if (wanted("fibers")) fibers(c, old);
    if (wanted("time")) timing(c);
    if (traced) {
        logs = 1;
#ifndef OLD
        for (int i = 1; i < 602; i++) kern_present((uint64_t)i), nap(c, 10000);
#endif
        logs = 0;
    }
    if (wanted("returns")) awaited = "returned", run(c, on_exit_nothing, NULL, 44, -2), nap(c, 5000 * MS);
}
static void watchdog(void *seconds) {
    plat_wait_ns((uint64_t)(uintptr_t)seconds * 1000 * MS);
    printf("  wrong: stuck\nkernel: 1 failed\n"), fflush(stdout), _Exit(3);
}
int main(int argc, char **argv) {
    argument_count = argc, arguments = argv;
    seed = (argc > 1 ? strtoull(argv[1], NULL, 0) : 1) * 0x9e3779b97f4a7c15ull | 1;
    layout.stack = (RtRange){A(plat_aligned_alloc(2 << 20, 1 << 16)), 2 << 20};
    plat_thread_spawn(watchdog, (void *)(uintptr_t)150, "watchdog", 0);
    kern_run_on_guest_main(guest);
    printf("kernel: %d failed\n", failed);
    return failed != 0;
}
