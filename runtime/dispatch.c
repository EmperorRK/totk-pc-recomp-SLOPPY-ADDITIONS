// Jumps to addresses that are known at run time only (dispatch.h).
//
// The lifted functions are found in one table over the code of all modules, with four bytes for each instruction: 0 where no
// function starts, else how far the C function lies behind an address just below the first of them. The memory between the
// modules' code is never touched, so it costs address space only. The table is written once and read-only from then on.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dispatch.h"
#include "host.h"
#include "loadwin.h"
#include "platform/platform.h"
#include "pltdirect.h"

const char RT_ABI_NAME(RT_LIFTED_ABI) = 1;

static struct __attribute__((aligned(64))) {   // all that a jump reads
    const uint32_t *offsets;
    uintptr_t code;
    uint64_t first, slots;                     // the address of slot 0, and how many there are; none until the table is built
} table;
static uint64_t function_count;

enum { MOST_MODULES = 16 };
static const RtModule *modules[MOST_MODULES];
static int module_count;

static const RtModule *module_of(uint64_t pc) {
    for (int i = 0; i < module_count; i++)
        if (pc - modules[i]->base < modules[i]->size) return modules[i];
    return NULL;
}

const char *rt_guest_name(uint64_t pc, char *buf, int size) {
    const RtModule *m = module_of(pc);
    int n = snprintf(buf, (size_t)size, "%#llx", (unsigned long long)pc);
    if (m && n < size) snprintf(buf + n, (size_t)(size - n), " (%s+%#llx)", m->name, (unsigned long long)(pc - m->base));
    return buf;
}

// The slot of an address. One that is not a multiple of 4 gets its low bits on top, and so does not look like any slot.
static inline uint64_t slot_of(uint64_t pc) {
    uint64_t at = pc - table.first;
    return at >> 2 | at << 62;
}

// ---------------------------------------------------------------- hooks

// They stand on a page or two, so a page has a function for every instruction address on it
enum { HOOK_PAGE = 0x1000, MOST_HOOK_PAGES = 8 };
static struct { uint64_t at; GuestFn fn[HOOK_PAGE / 4]; } hook_pages[MOST_HOOK_PAGES];
static int hook_page_count;

static GuestFn hook_at(uint64_t pc) {
    for (int i = 0; i < hook_page_count; i++)
        if (pc - hook_pages[i].at < HOOK_PAGE) return pc & 3 ? NULL : hook_pages[i].fn[pc % HOOK_PAGE / 4];
    return NULL;
}

void rt_register_host(uint64_t addr, GuestFn fn) {
    const char *wrong = table.slots ? "it comes too late" : !fn ? "it has no function" : addr & 3 || !addr ? "no address of code" :
                        addr - RT_HOSTFN_BASE < RT_HOSTFN_SIZE ? "the address is for host functions" :
                        hook_at(addr) ? "there is one already" : NULL;
    if (wrong) rt_fatal("hook at %#llx: %s", (unsigned long long)addr, wrong);
    uint64_t page = addr & ~(HOOK_PAGE - 1ull);
    int i = 0;
    while (i < hook_page_count && hook_pages[i].at != page) i++;
    if (i == MOST_HOOK_PAGES) rt_fatal("hook at %#llx: hooks on more than %d pages", (unsigned long long)addr, MOST_HOOK_PAGES);
    if (i == hook_page_count) hook_pages[hook_page_count++].at = page;
    hook_pages[i].fn[addr % HOOK_PAGE / 4] = fn;
}

// ---------------------------------------------------------------- the table

static int by_base(const void *a, const void *b) {
    uint64_t x = (*(const RtModule *const *)a)->base, y = (*(const RtModule *const *)b)->base;
    return (x > y) - (x < y);
}

typedef struct { uint64_t low, high; } Span;   // both of them in it
static void widen(Span *s, uint64_t value) {
    if (value < s->low) s->low = value;
    if (value > s->high) s->high = value;
}

// Fatal if a function of the module cannot be right; else adds its guest and host addresses to the spans
static void check_functions(const RtModule *m, Span *guest, Span *host) {
    uint64_t next = m->base;
    for (uint64_t i = 0; i < m->count; i++) {
        uint64_t a = m->addrs[i];
        const char *wrong = a & 3 ? "is between two instructions" : a - m->base >= m->size ? "is outside the module" :
                            a < next ? "does not follow the one before" : !m->fns[i] ? "has no function" : NULL;
        if (wrong) rt_fatal("dispatch: %s, start %llu: %#llx %s", m->name, (unsigned long long)i, (unsigned long long)a, wrong);
        next = a + 4;
        widen(guest, a);
        widen(host, (uintptr_t)m->fns[i]);
    }
}

void rt_dispatch_init(const RtModule *mods, int count) {
    enum { MOST_MIB = 1024 };
    if (table.slots) rt_fatal("dispatch: a second table");
    if (count < 1 || count > MOST_MODULES) rt_fatal("dispatch: %d modules", count);
    for (int i = 0; i < count; i++) modules[i] = &mods[i];
    module_count = count;
    qsort(modules, (size_t)count, sizeof *modules, by_base);

    Span guest = {UINT64_MAX, 0}, host = {UINT64_MAX, 0};
    for (int i = 0; i < count; i++) {
        if (i && modules[i]->base - modules[i - 1]->base < modules[i - 1]->size)
            rt_fatal("dispatch: %s and %s overlap", modules[i - 1]->name, modules[i]->name);
        check_functions(modules[i], &guest, &host);
        function_count += modules[i]->count;
    }
    if (!function_count) rt_fatal("dispatch: the modules have no functions");
    uint64_t slots = (guest.high - guest.low) / 4 + 1;
    if (slots > (MOST_MIB << 20) / 4) rt_fatal("dispatch: the code spans %llu MiB", (unsigned long long)(slots >> 18));
    uintptr_t code = (uintptr_t)host.low - 1;   // so that no function is at 0
    if (host.high - code > UINT32_MAX) rt_fatal("dispatch: the lifted code spans more than 4 GiB");
    for (int i = 0; i < hook_page_count; i++)
        for (uint64_t k = 0; k < HOOK_PAGE; k += 4) {
            const RtModule *m = hook_pages[i].fn[k / 4] ? module_of(hook_pages[i].at + k) : NULL;
            if (m) rt_fatal("dispatch: the hook at %#llx is inside %s", (unsigned long long)(hook_pages[i].at + k), m->name);
        }

    uint32_t *offsets = plat_mem_alloc(slots * 4);   // zeroes
    if (!offsets) rt_fatal("dispatch: no memory for %llu slots", (unsigned long long)slots);
    for (int i = 0; i < count; i++)
        for (uint64_t k = 0; k < modules[i]->count; k++)
            offsets[(modules[i]->addrs[k] - guest.low) / 4] = (uint32_t)((uintptr_t)modules[i]->fns[k] - code);
    if (!plat_mem_protect((uintptr_t)offsets, slots * 4, PLAT_PROT_READ)) rt_fatal("dispatch: cannot make the table read-only");
    table.offsets = offsets;
    table.code = code;
    table.first = guest.low;
    table.slots = slots;
}

RtDispatchStats rt_dispatch_stats(void) {
    return (RtDispatchStats){table.first, table.first + 4 * table.slots, table.slots, 4 * table.slots, function_count};
}

const void *rt_dispatch_lookup(uint64_t pc) {
    uint64_t slot = slot_of(pc);
    if (slot < table.slots && table.offsets[slot]) return (const void *)(table.code + table.offsets[slot]);
    return pc - RT_HOSTFN_BASE < RT_HOSTFN_SIZE ? hostfn_code(pc) : (const void *)hook_at(pc);
}

int rt_dispatch_reroute(uint64_t a, LiftedFn fn) {
    uint64_t slot = slot_of(a), offset = (uintptr_t)fn - table.code;
    if (slot >= table.slots || !table.offsets[slot] || !offset || offset > UINT32_MAX) return 0;
    uint32_t *entry = (uint32_t *)&table.offsets[slot];
    uint64_t page = (uintptr_t)entry & ~0xfffull;
    if (!plat_mem_protect(page, 0x1000, PLAT_PROT_RW)) return 0;
    *entry = (uint32_t)offset;
    plat_mem_protect(page, 0x1000, PLAT_PROT_READ);
    return 1;
}

// ---------------------------------------------------------------- jumps

__attribute__((noinline, noreturn, cold)) static void nowhere(const Cpu *c) {
    char to[96], from[96];
    const char *why = !table.slots ? "nothing is loaded yet" : c->pc & 3 ? "between two instructions" :
                      module_of(c->pc) ? "not a function start" : "outside of all modules";
    // tools/exefs_plugins.py reads this message (MID_CALL)
    rt_fatal("no function at guest pc %s: %s (lr %s)", rt_guest_name(c->pc, to, sizeof to), why, rt_guest_name(c->x[30], from, sizeof from));
}

// No lifted function starts there. Host functions are called, not jumped to: they have the calling convention of the platform.
__attribute__((noinline)) static void RT_LIFTED jump_elsewhere(CpuB *cb) {
    Cpu *c = rt_cpu(cb);
    if (c->pc - RT_HOSTFN_BASE < RT_HOSTFN_SIZE) {
        hostfn_enter(c);
        return;
    }
    GuestFn hook = hook_at(c->pc);
    if (hook) {
        hook(c);
        return;
    }
    // Some hand-written code returns by a jump through a register that holds its caller's x30 (Ultimate Ascend, main+24FD828 of
    // 1.2.1). Calls are C calls and the jumps since then were tail calls, so a C return gets there.
    if (c->pc != c->x[30] || !module_of(c->pc)) nowhere(c);
}

// The kernel wants the thread's core for another one. Here all of its state is in *c, so this is a place to give it up.
__attribute__((noinline)) static void RT_LIFTED yield_and_jump(CpuB *cb) {
    kern_checkpoint();
    __attribute__((musttail)) return rt_dispatch(cb);
}

// Only tail calls, so that a chain of jumps does not grow the stack; and nothing here needs a stack frame.
void RT_LIFTED rt_dispatch(CpuB *cb) {
    Cpu *c = rt_cpu(cb);
    if (__builtin_expect(c->thread && kern_preempt_pending(c->thread), 0)) __attribute__((musttail)) return yield_and_jump(cb);
    uint64_t slot = slot_of(c->pc);
    uint32_t offset = __builtin_expect(slot < table.slots, 1) ? table.offsets[slot] : 0;
    if (__builtin_expect(!offset, 0)) __attribute__((musttail)) return jump_elsewhere(cb);
    __attribute__((musttail)) return ((LiftedFn)(table.code + offset))(cb);
}

// ---------------------------------------------------------------- PLT stubs that call their function directly

// The stub found something else in its GOT slot than the generator expected (pltdirect.h): a plugin or a cheat wrote there, or
// recomp/discover.py plt_bindings and loader.c resolve do not agree. The jump is right all the same. The slot is in x16.
void RT_LIFTED rt_plt_miss(CpuB *cb) {
    enum { MOST_LINES = 16 };
    static int lines;
    if (__atomic_load_n(&lines, __ATOMIC_RELAXED) < MOST_LINES && __atomic_fetch_add(&lines, 1, __ATOMIC_RELAXED) < MOST_LINES) {
        char slot[96], word[96];
        const Cpu *c = rt_cpu(cb);
        rt_log("plt-direct: a stub found %s in the GOT slot %s", rt_guest_name(c->pc, word, sizeof word),
               rt_guest_name(c->x[16], slot, sizeof slot));
    }
    __attribute__((musttail)) return rt_dispatch(cb);
}

static int is_loaded(const RtModule *m) {   // not if its mod changed since the build, nor in most probes
    for (int i = 0; i < ldr_count(); i++)
        if (ldr_module(i)->base == m->base && !strcmp(ldr_module(i)->name, m->name)) return 1;
    return 0;
}

void rt_plt_check(void) {
    for (int i = 0; i < module_count; i++) {
        const RtModule *m = modules[i];
        if (!m->plt_bound_count || !is_loaded(m)) continue;
        enum { AS_BOUND, HOST, OTHER };
        uint64_t count[3] = {0};
        for (const uint64_t *pair = m->plt_bound; pair < m->plt_bound + 2 * m->plt_bound_count; pair += 2) {
            uint64_t at = pair[0] - m->base;
            int readable = !(at & 7) && at < m->size && m->size - at >= 8;
            uint64_t word = readable ? *(const uint64_t *)(uintptr_t)pair[0] : 0;
            int kind = readable && word == pair[1] ? AS_BOUND : word - RT_PLT_HOSTFN_BASE < RT_PLT_HOSTFN_SLOTS ? HOST : OTHER;
            if (count[kind]++ >= 4 || kind != OTHER || !readable) continue;
            char slot[96], found[96], expected[96];
            rt_log("plt-direct: %s: the GOT slot %s holds %s, the generator expected %s", m->name,
                   rt_guest_name(pair[0], slot, sizeof slot), rt_guest_name(word, found, sizeof found),
                   rt_guest_name(pair[1], expected, sizeof expected));
        }
        rt_log("plt-direct: %s: %llu stubs bound at lift time; GOT holds the bound function %llu, a host function %llu, "
               "another word %llu", m->name, (unsigned long long)m->plt_bound_count, (unsigned long long)count[AS_BOUND],
               (unsigned long long)count[HOST], (unsigned long long)count[OTHER]);
    }
}

// ---------------------------------------------------------------- the end

// Exit code 70. The report goes to the log first, then to the player, whose window may stay open for as long as they like.
void rt_fatal(const char *fmt, ...) {
    char why[512];
    va_list arguments;
    va_start(arguments, fmt);
    va_list again;
    va_copy(again, arguments);
    vsnprintf(why, sizeof why, fmt, again);
    va_end(again);
    rt_log_raw("FATAL: ", 7);
    rt_vlogf(fmt, arguments);
    rt_log_raw("\n", 1);
    va_end(arguments);
    double ours, all, most;   // MB; when memory ran out, this tells whether it was us
    plat_commit_info(&ours, &all, &most);
    rt_log("fatal: memory in use: %.0f MB by this process, %.0f of %.0f MB by all", ours, all, most);
    kern_free_cores_note();
    fflush(NULL);
    lw_fatal(why);
    _Exit(70);
}
