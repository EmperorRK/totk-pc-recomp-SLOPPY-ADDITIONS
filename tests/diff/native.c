// The native half of tests/diff/engine.py: a library with the C under test, loaded by a worker next to its Unicorn.
// Guest memory is mapped at the guest's own addresses, as in the game, so the C reads and writes it directly.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#define EXPORT __declspec(dllexport)
#else
#include <sys/mman.h>
#define EXPORT __attribute__((visibility("default")))
#endif

#include "cpu.h"

extern const LiftedFn tests[];   // written by the engine, one per program
extern const unsigned test_count;

// engine.py has the same layouts as numbers of 64-bit words (STATE, CALL, RETURN).
typedef struct { uint64_t x[31], sp, nzcv, pc, fpcr, ended; __uint128_t v[32]; } State;
typedef struct { uint64_t target, x[31], sp, unused; __uint128_t v[8]; } Call;     // what a callee may look at
typedef struct { uint64_t x[19], nzcv; __uint128_t v[24]; } Return;                // what it may leave: v0-v7, v16-v31
enum { RETURNED, TRAPPED, TOO_MANY_CALLS };

static struct {
    Call *seen;
    const Return *answers;
    unsigned most, count;
    void *way_out[5];
} g;

static _Noreturn void leave(void) { __builtin_longjmp(g.way_out, 1); }

// Every call a function under test makes ends here. The registers are noted, and the prepared answer number n is given,
// whatever the target is: Unicorn's side gets the same answers in the same order.
void test_call(Cpu *c, uint64_t target) {
    if (g.count >= g.most) leave();
    Call *call = &g.seen[g.count];
    const Return *r = &g.answers[g.count++];
    call->target = target;
    call->unused = 0;
    memcpy(call->x, c->x, sizeof call->x);
    call->sp = c->sp;
    memcpy(call->v, c->v, sizeof call->v);
    memcpy(c->x, r->x, sizeof r->x);
    c->nzcv = r->nzcv;
    memcpy(c->v, r->v, 8 * sizeof c->v[0]);
    memcpy(c->v + 16, r->v + 8, 16 * sizeof c->v[0]);
}

// What generated C needs of the runtime.
void RT_LIFTED rt_dispatch(CpuB *cb) { test_call(rt_cpu(cb), rt_cpu(cb)->pc); }
void rt_brk(Cpu *c, uint32_t imm, uint64_t pc) { (void)c, (void)imm, (void)pc; leave(); }
void rt_udf(Cpu *c, uint64_t pc) { (void)c, (void)pc; leave(); }
void rt_svc(Cpu *c, uint32_t imm, uint64_t pc) { (void)c, (void)imm, (void)pc; leave(); }
void rt_spin_gate(Cpu *c, uint64_t head) { (void)c, (void)head; }
void rt_fpcr_rmode(uint64_t fpcr, uint64_t lr) { (void)fpcr, (void)lr; }
void fnprof_hit(uint64_t addr, uint64_t lr, uint64_t x0) { (void)addr, (void)lr, (void)x0; }
uint64_t rt_ticks(void) { return 0; }
void (*rt_plugin_cache_sync)(uint64_t addr);
volatile int g_fnprof;

// The C sets the thread's floating-point mode from the FPCR. Unicorn calculates on the same thread, so it has to be undone.
#if defined(__x86_64__)
static unsigned host_mode(void) { return __builtin_ia32_stmxcsr(); }
static void set_host_mode(unsigned mode) { __builtin_ia32_ldmxcsr(mode); }
#else
static uint64_t host_mode(void) { return rt_get_fpcr(); }
static void set_host_mode(uint64_t mode) { rt_set_fpcr(mode); }
#endif

EXPORT unsigned native_count(void) { return test_count; }

EXPORT void native_calls(Call *seen, const Return *answers, unsigned most) {
    g.seen = seen, g.answers = answers, g.most = most;
}

// Runs program k on s. Returns how many calls it made.
EXPORT unsigned native_run(unsigned k, State *s) {
    static Cpu c;    // static, as the locals of a function that setjmp returns to a second time are lost
    static __typeof__(host_mode()) mode;
    memset(&c, 0, sizeof c);
    memcpy(c.x, s->x, sizeof s->x);
    c.sp = s->sp, c.nzcv = s->nzcv, c.fpcr = s->fpcr, c.pc = s->pc;
    memcpy(c.v, s->v, sizeof c.v);
    c.excl_addr = ~0ull;
    mode = host_mode();
    rt_fpcr_sync(&c);
    g.count = 0;
    s->ended = TRAPPED;
    if (!__builtin_setjmp(g.way_out)) {
        tests[k](CPUB(&c));
        s->ended = RETURNED;
    } else if (g.most && g.count >= g.most) {
        s->ended = TOO_MANY_CALLS;
    }
    set_host_mode(mode);
    memcpy(s->x, c.x, sizeof s->x);
    s->sp = c.sp, s->nzcv = c.nzcv & 0xf0000000u, s->pc = c.pc;
    memcpy(s->v, c.v, sizeof c.v);
    return g.count;
}

// len bytes at addr, or anywhere for 0.
EXPORT void *native_map(uint64_t addr, size_t len) {
#ifdef _WIN32
    void *p = VirtualAlloc((void *)addr, len, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#else
    void *p = mmap((void *)addr, len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) p = NULL;
#endif
    return addr && p != (void *)addr ? NULL : p;
}

EXPORT int native_protect(void *p, size_t len) {
#ifdef _WIN32
    DWORD old;
    return VirtualProtect(p, len, PAGE_READONLY, &old);
#else
    return !mprotect(p, len, PROT_READ);
#endif
}

// The offset of the first byte in which the two buffers differ, or -1. Afterwards both hold what they held at first.
EXPORT int64_t native_settle(uint8_t *ours, uint8_t *theirs, const uint8_t *first, size_t len) {
    int64_t at = -1;
    if (memcmp(ours, theirs, len))
        for (at = 0; ours[at] == theirs[at];) at++;
    if (memcmp(ours, first, len)) memcpy(ours, first, len);
    if (memcmp(theirs, first, len)) memcpy(theirs, first, len);
    return at;
}
