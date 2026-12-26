// Host functions (hostfn.h): their names, their addresses, and the calls between them and the guest.
//
// All are registered before guest threads run and nothing changes after that, so calls take no lock.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "pltdirect.h"

_Static_assert(RT_PLT_HOSTFN_BASE == RT_HOSTFN_BASE && RT_PLT_HOSTFN_SLOTS == RT_RET_HOST - RT_HOSTFN_BASE,
               "pltdirect.h repeats these, so that generated code need not include host.h");

// ---------------------------------------------------------------- the linked entries

#ifdef _WIN32
#define SECTION_END(kind, part, name) __attribute__((section("." #kind "$" #part), used)) static const RtHostEntry name[1]
SECTION_END(ovr, a, overrides_begin);
SECTION_END(ovr, z, overrides_end);
SECTION_END(obs, a, observers_begin);
SECTION_END(obs, z, observers_end);
#else
// Weak: a program without entries of a kind has no such section, and both ends are NULL
#define SECTION_END(name, symbol) extern const RtHostEntry name[] __asm__(symbol) __attribute__((weak))
SECTION_END(overrides_begin, "__start_totk_ovr");
SECTION_END(overrides_end, "__stop_totk_ovr");
SECTION_END(observers_begin, "__start_totk_obs");
SECTION_END(observers_end, "__stop_totk_obs");
#endif

// The next entry after e, or the first one if e is NULL. The two ends themselves and gaps between files are zeroes.
static const RtHostEntry *next_entry(int observers, const RtHostEntry *e) {
    const RtHostEntry *end = observers ? observers_end : overrides_end;
    e = e ? e + 1 : observers ? observers_begin : overrides_begin;
    __asm__("" : "+r"(e), "+r"(end));   // to the compiler these are arrays that have nothing to do with each other
    while (e < end && !e->name) e++;
    return e < end ? e : NULL;
}

static GuestFn linked(int observers, const char *name) {
    for (const RtHostEntry *e = NULL; (e = next_entry(observers, e));)
        if (!strcmp(e->name, name)) return e->fn;
    return NULL;
}

int hostfn_table_size(int observers) {
    int n = 0;
    for (const RtHostEntry *e = NULL; (e = next_entry(observers, e));) n++;
    return n;
}

const char *hostfn_table_name(int observers, int i) {
    const RtHostEntry *e = next_entry(observers, NULL);
    while (e && i--) e = next_entry(observers, e);
    return e ? e->name : NULL;
}

enum { MOST_ADDED = 64 };
static RtHostEntry added[MOST_ADDED];
static int added_count;

void hostfn_add_override(const char *name, GuestFn fn) {
    if (ldr_count()) rt_fatal("host functions: override %s comes after the modules are loaded", name);
    if (added_count == MOST_ADDED) rt_fatal("host functions: more than %d added overrides", MOST_ADDED);
    added[added_count++] = (RtHostEntry){name, fn};
}

GuestFn hostfn_override(const char *name) {
    for (int i = 0; i < added_count; i++)
        if (!strcmp(added[i].name, name)) return added[i].fn;
    return linked(0, name);
}
GuestFn hostfn_observer(const char *name) { return linked(1, name); }

// ---------------------------------------------------------------- their addresses

enum { MOST_FUNCTIONS = 4096, STEP = 16 };
typedef struct {
    GuestFn fn;
    const char *name;
    uint64_t guest;    // of an observer: the function it stands before
    uint64_t waits;    // it waits for the disk (call_without_core)
} HostFunction;
static HostFunction functions[MOST_FUNCTIONS];
static uint32_t function_count;
static uint64_t calls[MOST_FUNCTIONS];   // apart from the functions, which are only read
static int sealed;

// The function at an address in the window, NULL if there is none
static HostFunction *function_at(uint64_t address) {
    uint64_t at = address - RT_HOSTFN_BASE, i = at >> 4 | at << 60;   // an address between two becomes a huge index
    return __builtin_expect(i < function_count, 1) ? &functions[i] : NULL;
}

uint64_t hostfn_register(const char *name, GuestFn fn) {
    if (!name || !fn) rt_fatal("host functions: one without a %s", name ? "function" : "name");
    if (sealed) rt_fatal("host functions: %s comes too late", name);
    uint32_t i = 0;
    while (i < function_count && (functions[i].fn != fn || strcmp(functions[i].name, name))) i++;
    if (i == MOST_FUNCTIONS) rt_fatal("host functions: more than %d", MOST_FUNCTIONS);
    if (i == function_count) functions[function_count++] = (HostFunction){fn, name, 0, !strncmp(name, "_ZN2nn2fs", 9)};
    return RT_HOSTFN_BASE + STEP * (uint64_t)i;
}
_Static_assert(RT_HOSTFN_BASE + STEP * (uint64_t)MOST_FUNCTIONS <= RT_RET_HOST, "the window has room for all");

uint64_t hostfn_register_observer(const char *name, GuestFn fn, uint64_t original);   // for loader.c and descend.c
uint64_t hostfn_register_observer(const char *name, GuestFn fn, uint64_t original) {
    uint64_t address = hostfn_register(name, fn);
    function_at(address)->guest = original;
    return address;
}

const void *hostfn_code(uint64_t addr) {
    return addr == RT_RET_HOST || function_at(addr) ? (const void *)hostfn_enter : NULL;
}

const char *hostfn_name(uint64_t addr) {
    const HostFunction *f = function_at(addr);
    return f ? f->name : addr == RT_RET_HOST ? "<return to host>" : NULL;
}

const char *hostfn_name_of_code(uintptr_t fn) {
    for (uint32_t i = 0; i < function_count; i++)
        if ((uintptr_t)functions[i].fn == fn) return functions[i].name;
    return NULL;
}

// ---------------------------------------------------------------- a call by the guest

void hostfn_count(int on) {
    if (on) __atomic_fetch_or(&rt_trace, RT_TRACE_HOSTCOUNT, __ATOMIC_RELAXED);
    else __atomic_fetch_and(&rt_trace, ~(unsigned)RT_TRACE_HOSTCOUNT, __ATOMIC_RELAXED);
}

__attribute__((noinline, cold)) static void note_call(const Cpu *c, const HostFunction *f) {
    if (__atomic_fetch_add(&calls[f - functions], 1, __ATOMIC_RELAXED) || !(rt_trace & RT_TRACE_HOSTCALL)) return;
    char from[96];
    rt_log("host call %s from %s", f->name, ldr_describe(c->x[30] - 4, from, sizeof from));
}

__attribute__((noinline, noreturn, cold)) static void no_function(const Cpu *c) {
    if (c->pc == RT_RET_HOST)   // lifted code returns with a C return, never by a jump there
        rt_fatal("guest code used the return address of a call from the host (x0 %#llx)", (unsigned long long)c->x[0]);
    char from[96];
    rt_fatal("no host function at %#llx, called from %s", (unsigned long long)c->pc, ldr_describe(c->x[30], from, sizeof from));
}

// The thread keeps count of the host calls it is in (host.h kern_host_depth). If the kernel wanted its core back in the
// meantime, this is the moment. A function that ends its thread does not come back here.
static inline __attribute__((always_inline)) void call_counted(Cpu *c, GuestFn fn) {
    void *thread = c->thread;
    if (__builtin_expect(!kern_host_track || !thread, 0)) {
        fn(c);
        return;
    }
    int *depth = kern_host_depth(thread);   // others read it, only this thread writes it
    __atomic_store_n(depth, *depth + 1, __ATOMIC_RELAXED);
    fn(c);
    int left = *depth - 1;
    __atomic_store_n(depth, left, __ATOMIC_RELAXED);
    if (__builtin_expect(kern_preempt_pending(thread), 0) && !left) kern_host_left(thread);
}

// The game's file system is another process on the Switch: a thread that asks it for something sleeps until the answer is
// there. So the thread gives its core up here. With it, loader threads kept more urgent ones waiting for 2 to 6 ms.
__attribute__((noinline)) static void call_without_core(Cpu *c, GuestFn fn) {
    int away = kern_core_away();
    call_counted(c, fn);
    kern_core_back(&away);
}

void hostfn_enter(Cpu *c) {
    HostFunction *f = function_at(c->pc);
    if (__builtin_expect(!f, 0)) no_function(c);
    if (__builtin_expect(rt_trace & (RT_TRACE_HOSTCALL | RT_TRACE_HOSTCOUNT), 0)) note_call(c, f);
    if (__builtin_expect(f->waits != 0, 0)) call_without_core(c, f->fn);
    else call_counted(c, f->fn);
}
void RT_LIFTED rt_hostfn_entry(CpuB *cb) { hostfn_enter(rt_cpu(cb)); }   // from a PLT stub (pltdirect.h)

uint64_t hostfn_calls(void) {
    uint64_t sum = 0;
    for (uint32_t i = 0; i < function_count; i++) sum += __atomic_load_n(&calls[i], __ATOMIC_RELAXED);
    return sum;
}

typedef struct { uint64_t calls; const char *name; } CallCount;
static int most_first(const void *a, const void *b) {
    uint64_t x = ((const CallCount *)a)->calls, y = ((const CallCount *)b)->calls;
    return (x < y) - (x > y);
}

void hostfn_report(void) {
    static CallCount list[MOST_FUNCTIONS];
    int n = 0;
    uint64_t sum = 0;
    for (uint32_t i = 0; i < function_count; i++) {
        uint64_t count = __atomic_load_n(&calls[i], __ATOMIC_RELAXED);
        if (count) list[n++] = (CallCount){count, functions[i].name};
        sum += count;
    }
    qsort(list, (size_t)n, sizeof *list, most_first);
    rt_log("host calls: %llu, to %d of %u host functions", (unsigned long long)sum, n, function_count);
    for (int i = 0; i < n; i++) rt_log("  %10llu  %s", (unsigned long long)list[i].calls, list[i].name);
}

// ---------------------------------------------------------------- calls of the guest

void hostfn_seal(void) {
    enum { MOST_MODULES = 16 };
    static RtModule linked_modules[MOST_MODULES];   // the dispatcher keeps them
    if (sealed) return;
    sealed = 1;
    rt_dispatch_init(linked_modules, rt_linked_modules(linked_modules, MOST_MODULES));
    rt_plt_check();
}

// Runs guest code until it returns. A lifted function returns with a C return; what x30 holds is only looked at by code that
// does something else with it, and that ends in no_function.
static uint64_t run_guest(Cpu *c, uint64_t fn) {
    uint64_t return_to = c->x[30], pc = c->pc;
    c->x[30] = RT_RET_HOST;
    c->pc = fn;
    rt_dispatch(CPUB(c));
    c->x[30] = return_to;
    c->pc = pc;
    return c->x[0];
}

uint64_t rt_call(Cpu *c, uint64_t fn, int n, ...) {
    if (n < 0 || n > 8) rt_fatal("rt_call with %d arguments", n);
    hostfn_seal();
    va_list arguments;
    va_start(arguments, n);
    for (int i = 0; i < n; i++) c->x[i] = va_arg(arguments, uint64_t);
    va_end(arguments);
    rt_fpcr_sync(c);   // this host thread or fiber may not have run guest code yet
    return run_guest(c, fn);
}

uint64_t rt_original(Cpu *c) {
    const HostFunction *f = function_at(c->pc);
    if (!f || !f->guest) rt_fatal("rt_original at %#llx: no observer of a guest function", (unsigned long long)c->pc);
    return run_guest(c, f->guest);
}
