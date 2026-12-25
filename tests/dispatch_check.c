// runtime/dispatch.c and hostfn.c with made-up modules: what each address runs, the count of host calls a thread is in, calls in
// both directions, and that wrong tables and jumps end the program. Argument: the number of a fatal case, or none for the rest.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"
#include "pltdirect.h"

static int failed;
static void expect(int holds, const char *what) {
    if (!holds && failed++ < 20) printf("  wrong: %s\n", what);
}

// ---- the rest of the runtime
enum { TRACE = 64 };
static char trace[TRACE + 1];
static void note(char what) {
    size_t n = strlen(trace);
    if (n < TRACE) trace[n] = what;
}
static int traced(const char *expected) {
    int same = !strcmp(trace, expected);
    if (!same) printf("  got '%s', expected '%s'\n", trace, expected);
    memset(trace, 0, sizeof trace);
    return same;
}
static char lines[8192];
void rt_vlogf(const char *f, va_list a) { vprintf(f, a); }
void rt_log_raw(const char *p, size_t n) { fwrite(p, 1, n, stdout); }
void rt_log(const char *f, ...) {
    va_list a;
    va_start(a, f);
    size_t n = strlen(lines);
    vsnprintf(lines + n, sizeof lines - n, f, a);
    va_end(a);
    strncat(lines, "\n", sizeof lines - strlen(lines) - 1);
}
void lw_fatal(const char *why) { (void)why; }
void kern_free_cores_note(void) {}
unsigned rt_trace;
int kern_host_track;
int rt_kwork(void) { return 0; }
int rt_ab(void) { return 0; }
typedef struct { int preempt, depth; } Thread;
static Thread thread;
void kern_host_left(void *t) { note(t == &thread && !thread.depth ? 'L' : '!'), thread.preempt = 0; }
void kern_checkpoint(void) { note('Y'), thread.preempt = 0; }
int kern_core_away(void) { return note('a'), 7; }
void kern_core_back(int *away) { note(*away == 7 ? 'b' : '!'), *away = 0; }
static RtLoaded loaded[2];
static int loaded_count;
int ldr_count(void) { return loaded_count; }
const RtLoaded *ldr_module(int i) { return &loaded[i]; }
const char *ldr_describe(uint64_t a, char *buf, int n) { return snprintf(buf, (size_t)n, "@%llx", (unsigned long long)a), buf; }

// ---- two modules, the second first in the list and in memory a gap behind the other
#define ONE 0x7000000000ull
#define TWO 0x7000400000ull
#define HOOKS 0x7000300000ull
enum { MANY = 40 };
static int ran;
#define LIFTED(n) static void RT_LIFTED lifted_##n(CpuB *cb) { ran = n; rt_cpu(cb)->x[0] += 100; }
LIFTED(1) LIFTED(2) LIFTED(3) LIFTED(4) LIFTED(5)
static void RT_LIFTED lifted_jump(CpuB *cb) {   // a chain of a million jumps: x1 is how many
    Cpu *c = rt_cpu(cb);
    c->pc = c->x[1]-- ? ONE + 0x1000 : TWO + 0x20;
    __attribute__((musttail)) return rt_dispatch(cb);
}
static void RT_LIFTED lifted_return_by_jump(CpuB *cb) {   // br x30, to a place in the module that is no function
    Cpu *c = rt_cpu(cb);
    note('r');
    c->x[30] = c->pc = ONE + 0x1f08;
    __attribute__((musttail)) return rt_dispatch(cb);
}
static uint64_t direct_target, got_word;
static void RT_LIFTED lifted_stub(CpuB *cb) {   // as a PLT stub that was bound to lifted_2
    Cpu *c = rt_cpu(cb);
    c->x[16] = ONE + 0x3000;
    c->pc = got_word;
    RT_PLT_DIRECT(c, lifted_2, direct_target);
}
static uint64_t addrs_one[] = {ONE, ONE + 4, ONE + 0x40, ONE + 0x1000, ONE + 0x1f00, ONE + 0x2000};
static LiftedFn fns_one[] = {lifted_1, lifted_2, lifted_3, lifted_jump, lifted_return_by_jump, lifted_stub};
static uint64_t addrs_two[] = {TWO + 0x20, TWO + 0xffffc};
static LiftedFn fns_two[] = {lifted_4, lifted_5};
static uint64_t bound[] = {ONE + 0x3000, ONE + 4, ONE + 0x3008, ONE + 4, ONE + 0x3010, ONE + 4, ONE + 0x3018, ONE + 4, ONE + 0x3ffff8 + 8, ONE};
static RtModule mods[2] = {{"two", TWO, 0x100000, addrs_two, fns_two, 2, 0, 0}, {"one", ONE, 0x300000, addrs_one, fns_one, 6, 0, 0}};
int mod_count = 2;
int rt_linked_modules(RtModule *out, int max) {
    (void)max;
    memcpy(out, mods, sizeof mods);
    return mod_count;
}

// ---- host functions
static void plain(Cpu *c) { note('p'), note((char)('0' + thread.depth)), c->x[0] += 1; }
static void file(Cpu *c) { note('f'), note((char)('0' + thread.depth)), c->x[0] += 2; }
static void watch(Cpu *c) { note('w'), c->x[0] = 10 + rt_original(c), note((char)('0' + thread.depth)); }
static void nested(Cpu *c) { note('n'), c->x[0] = rt_call(c, c->x[1], 2, (uint64_t)5, (uint64_t)6), thread.preempt = 1; }
static void hook(Cpu *c) { note('h'), c->x[0] = 77; }
HOST_OVERRIDE("linked", plain);
HOST_OVERRIDE("_ZN2nn2fs4Read", file);
HOST_OBSERVER("seen", watch);
uint64_t hostfn_register_observer(const char *name, GuestFn fn, uint64_t original);

static Cpu *cpu;
static void spoil(int which) {
    uint64_t a = hostfn_register("plain", plain);
    switch (which) {
    case 1: mods[0].base = ONE + 0x2ff000, mods[0].count = 1, addrs_two[0] = ONE + 0x2ff020; break;   // overlap
    case 2: addrs_one[2] += 2; break;
    case 3: addrs_one[2] = ONE + 4; break;                                          // twice the same
    case 4: addrs_two[1] = TWO + 0x100000; break;                                   // outside
    case 5: fns_one[3] = NULL; break;
    case 6: rt_register_host(ONE + 0x100, hook); break;                             // a hook in a module
    case 7: rt_register_host(HOOKS, hook), rt_register_host(HOOKS, hook); break;
    case 8: mods[0].base += 1ull << 31, addrs_two[0] += 1ull << 31, addrs_two[1] += 1ull << 31; break;   // too far apart
    case 9: mod_count = 0; break;
    case 10: mods[0].count = mods[1].count = 0; break;
    case 11: rt_register_host(HOOKS + 2, hook); break;
    case 12: rt_dispatch(CPUB(cpu)); break;                                         // before the table
    case 13: hostfn_register("none", NULL); break;
    case 14: rt_call(cpu, a, 9); break;
    }
    hostfn_seal();
    switch (which) {
    case 20: rt_call(cpu, ONE + 8, 0); break;                                       // no function start
    case 21: rt_call(cpu, ONE + 0x42, 0); break;
    case 22: rt_call(cpu, a + 16 * MANY, 0); break;                                 // no such host function
    case 23: rt_call(cpu, a + 8, 0); break;
    case 24: rt_call(cpu, RT_RET_HOST, 0); break;
    case 25: rt_call(cpu, 0x1234567890, 0); break;
    case 26: cpu->pc = a, rt_original(cpu); break;                                  // no observer
    case 27: hostfn_register("late", plain); break;
    case 28: rt_register_host(HOOKS, hook); break;
    case 29: rt_call(cpu, 0, 0); break;
    case 30: rt_call(cpu, TWO + 0x100000, 0); break;
    }
}

static uint64_t run(uint64_t pc, uint64_t x0) {
    cpu->pc = 0x55, cpu->x[30] = 0x66;
    ran = 0;
    uint64_t r = rt_call(cpu, pc, 1, x0);
    expect(cpu->pc == 0x55 && cpu->x[30] == 0x66, "a call from the host changed pc or x30");
    return r;
}

int main(int argc, char **argv) {
    cpu = plat_aligned_alloc(sizeof *cpu, 64);
    memset(cpu, 0, sizeof *cpu);
    rt_fpcr_threshold(cpu);
    if (argc > 1) {
        spoil(atoi(argv[1]));
        return 0;
    }
    expect(hostfn_table_size(0) == 2 && hostfn_table_size(1) == 1 && !hostfn_table_name(0, 2) && !hostfn_table_name(1, 1), "size of the linked tables");
    expect(!strcmp(hostfn_table_name(1, 0), "seen") && hostfn_observer("seen") == watch && !hostfn_observer("linked"), "observers");
    expect(hostfn_override("linked") == plain && !hostfn_override("seen") && !hostfn_override("nothing"), "overrides");
    hostfn_add_override("linked", nested), hostfn_add_override("added", hook);
    expect(hostfn_override("linked") == nested && hostfn_override("added") == hook, "added overrides");

    uint64_t first = hostfn_register("plain", plain), host[MANY];
    char names[MANY][8];
    for (int i = 0; i < MANY; i++) snprintf(names[i], sizeof names[i], "h%d", i), host[i] = hostfn_register(names[i], plain);
    uint64_t reads = hostfn_register("_ZN2nn2fs4Read", file), seen = hostfn_register_observer("seen", watch, ONE + 0x40), inner = hostfn_register("nested", nested);
    expect(first == RT_HOSTFN_BASE && host[MANY - 1] == first + 16 * MANY && hostfn_register("h7", plain) == host[7] &&
           hostfn_register("h7", hook) == inner + 16, "addresses of host functions");
    expect(!strcmp(hostfn_name(host[3]), "h3") && !hostfn_name(host[3] + 1) && !hostfn_name(inner + 32) && !hostfn_name(ONE) && !hostfn_name(0) && hostfn_name(RT_RET_HOST), "names of host functions");
    expect(!strcmp(hostfn_name_of_code((uintptr_t)file), "_ZN2nn2fs4Read") && !hostfn_name_of_code((uintptr_t)main) && !hostfn_name_of_code(0), "names of host code");
    rt_register_host(HOOKS, hook), rt_register_host(HOOKS + 0x1ffc, hook);
    expect(!rt_dispatch_lookup(ONE), "something is found before there is a table");

    // the check of the PLT stubs, with a GOT of ours
    if (!plat_mem_reserve(ONE & ~0xffffull, 0x10000, 0) || !plat_mem_commit(ONE, 0x4000)) return printf("no memory at the modules' place\n"), 2;
    uint64_t *got = (uint64_t *)(uintptr_t)(ONE + 0x3000);
    got[0] = ONE + 4, got[1] = host[0], got[2] = ONE + 0x40, got[3] = RT_RET_HOST;
    mods[1].plt_bound = bound, mods[1].plt_bound_count = 5;
    loaded[0] = (RtLoaded){.name = "one", .base = ONE, .size = 0x300000}, loaded_count = 1;
    lines[0] = 0;
    hostfn_seal(), hostfn_seal();
    expect(strstr(lines, "5 stubs bound at lift time; GOT holds the bound function 1, a host function 1, another word 3") != NULL, "count of the PLT stubs");
    expect(strstr(lines, "one+0x3010") && strstr(lines, "one+0x40"), "a wrong GOT word is named");

    // every address
    for (uint64_t a = ONE - 0x40; a < TWO + 0x100040; a += a < ONE + 0x2100 || a > TWO - 0x40 ? 1 : 0x3f) {
        const void *is = NULL;
        for (int i = 0; i < 6; i++) if (a == addrs_one[i]) is = (const void *)fns_one[i];
        for (int i = 0; i < 2; i++) if (a == addrs_two[i]) is = (const void *)fns_two[i];
        if (rt_dispatch_lookup(a) != is) { expect(0, "the function at an address"); break; }
    }
    expect(rt_dispatch_lookup(HOOKS) == (const void *)hook && rt_dispatch_lookup(HOOKS + 0x1ffc) == (const void *)hook && !rt_dispatch_lookup(HOOKS + 4) && !rt_dispatch_lookup(HOOKS + 0xffc) && !rt_dispatch_lookup(HOOKS + 1), "hooks");
    expect(rt_dispatch_lookup(host[0]) && rt_dispatch_lookup(RT_RET_HOST) && !rt_dispatch_lookup(inner + 32) && !rt_dispatch_lookup(host[0] + 4) && !rt_dispatch_lookup(0) && !rt_dispatch_lookup(~0ull), "host functions by address");
    RtDispatchStats s = rt_dispatch_stats();
    expect(s.lo == ONE && s.hi == TWO + 0x100000 && s.slots == (s.hi - s.lo) / 4 && s.functions == 8, "what the table covers");
    char name[96], little[8];
    expect(!strcmp(rt_guest_name(TWO + 0x1234, name, 96), "0x7000401234 (two+0x1234)") && !strcmp(rt_guest_name(TWO + 0x100000, name, 96), "0x7000500000"), "names of addresses");
    expect(strlen(rt_guest_name(TWO, little, 8)) == 7, "a name in a small buffer");

    // calls, first without a thread
    for (int with = 0; with < 2; with++) {
        cpu->thread = with ? &thread : NULL;
        kern_host_track = with;
        const char d = with ? '1' : '0';
        char text[16];
        expect(run(ONE, 1) == 101 && ran == 1 && run(ONE + 4, 1) == 101 && ran == 2 && run(TWO + 0xffffc, 1) == 101 && ran == 5, "a call of guest code");
        cpu->x[1] = 1000000;
        expect(run(ONE + 0x1000, 3) == 103 && ran == 4, "a long chain of jumps");
        expect(run(HOOKS, 1) == 77 && traced("h"), "a hook");
        expect(run(host[5], 1) == 2, "a host function"), snprintf(text, 16, "p%c", d), expect(traced(text), "a host function: trace");
        expect(run(reads, 1) == 3, "a function of the file system"), snprintf(text, 16, "af%cb", d), expect(traced(text), "it runs without the core");
        expect(run(seen, 1) == 111 && ran == 3, "an observer"), snprintf(text, 16, "w%c", d), expect(traced(text), "an observer: trace");
        cpu->x[1] = ONE + 0x40;
        expect(run(inner, 1) == 105 && cpu->x[1] == 6 && ran == 3 && traced(with ? "nL" : "n"), "guest code called by a host function");
        expect(!thread.depth && thread.preempt == !with, "the count of host calls afterwards");
        thread.preempt = 0;
        run(ONE + 0x1f00, 0);
        expect(traced("r"), "a return written as a jump");
        // the PLT stub: to the bound function, a host function, and something else
        direct_target = ONE + 4;
        expect((got_word = ONE + 4, run(ONE + 0x2000, 1)) == 101 && ran == 2 && traced(""), "a bound PLT stub");
        expect((got_word = host[1], run(ONE + 0x2000, 1)) == 2 && (snprintf(text, 16, "p%c", d), traced(text)), "a PLT stub to a host function");
        lines[0] = 0;
        expect((got_word = ONE + 0x40, run(ONE + 0x2000, 1)) == 101 && ran == 3 && strstr(lines, "one+0x3000"), "a PLT stub to another function");
    }
    for (int i = 0; i < 40; i++) run(ONE + 0x2000, 1);
    int count = 0;
    for (const char *p = lines; (p = strchr(p, '\n')); p++) count++;
    expect(count == 15, "the lines about PLT stubs end");

    // a waiting preemption: at a jump, and at the end of the outermost host call only
    thread.preempt = 1;
    expect(run(ONE, 1) == 101 && ran == 1 && traced("Y"), "a jump gives the core up");
    thread.depth = 3, thread.preempt = 0, cpu->x[1] = ONE;
    run(inner, 1);
    expect(traced("n") && thread.preempt && thread.depth == 3, "an inner host call does not give the core up");
    thread.depth = thread.preempt = 0;

    // counting
    uint64_t before = hostfn_calls();
    run(host[2], 1);
    expect(hostfn_calls() == before, "a call was counted that should not");
    hostfn_count(1);
    for (int i = 0; i < 7; i++) run(host[2], 1);
    run(host[4], 1);
    hostfn_count(0), run(host[4], 1);
    expect(hostfn_calls() - before == 8, "the count of calls");
    rt_trace = RT_TRACE_HOSTCALL, lines[0] = 0;
    run(host[6], 1), run(host[6], 1);
    expect(strstr(lines, "h6") && !strstr(strstr(lines, "h6") + 2, "h6") && strstr(lines, "@70200feffc"), "the first call is logged, once");
    traced(trace);
    rt_trace = 0;

    expect(rt_dispatch_reroute(ONE + 0x40, lifted_5) && run(ONE + 0x40, 1) == 101 && ran == 5 && rt_dispatch_lookup(ONE + 0x40) == (const void *)lifted_5, "a rerouted function");
    expect(!rt_dispatch_reroute(ONE + 0x44, lifted_5) && !rt_dispatch_reroute(HOOKS, lifted_5) && !rt_dispatch_reroute(ONE - 4, lifted_5) && !rt_dispatch_reroute(ONE + 0x41, lifted_5) && !rt_dispatch_reroute(ONE, (LiftedFn)16), "rerouting what is no function");

    cpu->sp = (uint64_t)(uintptr_t)(uint64_t[]){21, 22, 23};
    cpu->x[7] = 20;
    expect(arg_x(cpu, 7) == 20 && arg_x(cpu, 8) == 21 && arg_x(cpu, 10) == 23, "arguments on the stack");
    cpu->v[0] = ~(__typeof__(cpu->v[0]))0;
    ret_s(cpu, 1.5f);
    expect(arg_s(cpu, 0) == 1.5f && (uint64_t)cpu->v[0] == 0x3fc00000, "a result of 32 bits");
    cpu->v[0] = ~(__typeof__(cpu->v[0]))0;
    ret_d(cpu, -2.5);
    expect(arg_d(cpu, 0) == -2.5 && (uint64_t)(cpu->v[0] >> 64) == 0, "a result of 64 bits");

    printf("dispatch: %d failed\n", failed);
    return failed != 0;
}
