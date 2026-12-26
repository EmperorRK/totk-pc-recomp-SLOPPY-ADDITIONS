// The crash report: see crash.h. The first thread that crashes writes it, line by line, so that what is out is out if the
// report itself crashes. Nothing here allocates or takes a lock: the heap may be what is broken. Memory is read only through
// calls that survive when it is not there.
//
// A player's totk.exe is built on their own computer, so its addresses are not those of ours. The function's name, the way
// into it and the machine code around the place find it again.
#include "crash.h"
#include <stdio.h>
#include <string.h>
#include "flight.h"
#include "fs.h"
#include "host.h"
#include "layout.h"
#include "loadwin.h"
#include "platform/platform.h"

typedef unsigned long long U;
enum { EXIT_CODE = 71, MODULES = 16 };
static const char *const reg_name[16] = PLAT_GPR_NAMES;

// ---- names of our own functions: totk.sym beside totk.exe, which tools/build_game.py makes from the linker's map. A line
// "# totk.sym 1 <main> <hostfn_name>", which shows whether it is this program's, and a line "<start> <end> <name>" for each
// function, in order. Addresses are hexadecimal and count from the program's start.
int main(int argc, char **argv);
static struct { const char *at, *end; } names;

static const char *hex(const char *p, const char *end, uintptr_t *v) {      // behind the number and the one character after it; NULL: none
    const char *from = p;
    for (*v = 0; p < end; p++) {
        unsigned c = (unsigned char)*p, digit = c - '0' < 10 ? c - '0' : (c | 32) - 'a' < 6 ? (c | 32) - 'a' + 10 : 16;
        if (digit > 15) break;
        *v = *v << 4 | digit;
    }
    return p == from ? NULL : p < end ? p + 1 : p;
}

static void names_load(uintptr_t exe) {
    static const char head[] = "# totk.sym 1 ";
    static char path[PLAT_PATH_MAX + 16];       // not on the stack, which may be what ran out
    char *name;
    PlatFile *f;
    PlatFileId id;
    if (!plat_exe_path(path, PLAT_PATH_MAX) || !(name = plat_last_sep(path))) return;
    strcpy(name + 1, "totk.sym");
    if (!(f = plat_file_open(path))) return;
    const char *p = plat_file_id(f, &id) && id.size > (int64_t)sizeof head && id.size <= 16 << 20 ? plat_file_map(f) : NULL;
    plat_file_close(f);
    const char *end = p ? p + id.size : NULL, *line = p ? memchr(p, '\n', (size_t)id.size) : NULL;
    uintptr_t a = 0, b = 0;
    if (!line || memcmp(p, head, sizeof head - 1) || !(p = hex(p + sizeof head - 1, line, &a)) || !hex(p, line, &b)) return;
    if (a != (uintptr_t)&main - exe || b != (uintptr_t)&hostfn_name - exe) rt_logf("  (totk.sym does not match this executable)\n");
    else names.at = line + 1, names.end = end;
}

// The function over rva: its start and name. 0: none is known.
static int name_at(uintptr_t rva, uintptr_t *start, char *name, size_t room) {
    const char *lo = names.at, *hi = names.end;     // the line starts in between, if there is one
    while (lo < hi) {
        const char *mid = lo + (hi - lo) / 2, *p, *q;
        uintptr_t from, to;
        while (mid > lo && mid[-1] != '\n') mid--;
        const char *end = memchr(mid, '\n', (size_t)(names.end - mid));
        if (!end) end = names.end;
        if (!(p = hex(mid, end, &from)) || !(q = hex(p, end, &to))) return 0;
        if (rva >= from && rva < to) {
            int n = (int)(end - q);
            if (n && q[n - 1] == '\r') n--;
            snprintf(name, room, "%.*s", n, q);
            return *start = from, 1;
        }
        if (rva < from) hi = mid;
        else lo = end + 1;
    }
    return 0;
}

// ---- what lies at an address of this program
typedef struct {
    uint64_t guest;             // the game's function whose translation it is; 0: our own code
    uintptr_t start;            // of the function, in memory; 0: not known
    char name[192];             // of our function, or empty
    const char *serves;         // the game's call that our function answers, or NULL
} Place;

// The translated code is one block (kern_interrupt.c interrupt_setup sees to it), its functions in any order. What comes behind the start of
// the last one is taken for ours, which can only be wrong inside that one.
static uint64_t translated(uintptr_t pc, uintptr_t *start) {
    static RtModule mods[MODULES];
    static int n;
    if (!n) n = rt_linked_modules(mods, MODULES);
    uintptr_t below = 0, last = 0;
    uint64_t guest = 0;
    for (const RtModule *m = mods; m < mods + n; m++)
        for (uint64_t k = 0; k < m->count; k++) {
            uintptr_t f = (uintptr_t)m->fns[k];
            if (f > last) last = f;
            if (f > below && f <= pc) below = f, guest = m->addrs[k];
        }
    if (!below || pc > last) return 0;
    return *start = below, guest;
}

static Place place_of(uintptr_t pc, uintptr_t exe) {
    Place p = {0};
    if ((p.guest = translated(pc, &p.start))) return p;
    uintptr_t from = plat_code_start(pc);
    p.serves = hostfn_name_of_code(from);
    if (pc >= exe && name_at(pc - exe, &p.start, p.name, sizeof p.name)) p.start += exe;
    else p.start = from;
    return p;
}

static void say_guest(const Place *p) {
    char d[160];
    rt_logf("in lifted function f_%llx = %s", (U)p->guest, ldr_describe(p->guest, d, sizeof d));
}
static void say_serves(const Place *p) { if (p->serves) rt_logf(" = host %s", p->serves); }
static void say_access(int access, uint64_t addr) {
    if (access >= 0) rt_logf(", %s address %#llx", access == 1 ? "writing" : access == 8 ? "executing" : "reading", (U)addr);
}
static const char *module_name(const char *m) { return !m ? "totk" : *m ? m : "outside every module"; }
static void end_line(void) { rt_log_raw("\n", 1); }

// ---- the parts of the report
static void what_and_where(const PlatCrash *x, uintptr_t exe) {
    rt_logf("FATAL: %s (%#x) at host %p (", x->what, x->code, (void *)x->rip);
    if (x->module && !*x->module) rt_logf("outside every module)");
    else rt_logf("%s+%#llx)", module_name(x->module), (U)x->offset);
    say_access(x->access, x->addr), end_line();
    if (x->cxx_type) rt_logf("  C++ type %s%s%s\n", x->cxx_type, x->cxx_what ? ", what(): " : "", x->cxx_what ? x->cxx_what : "");
    // A driver without memory crashes or throws instead of saying so. This tells it from a driver's fault
    double ours, used, most;
    plat_commit_info(&ours, &used, &most);
    rt_logf("  memory commit: this process %.0f MB, the system %.0f of %.0f MB\n", ours, used, most);
    names_load(exe);
    if (x->module) return;
    Place p = place_of(x->rip, exe);
    if (!p.start) return;
    rt_logf("  ");
    if (p.guest) say_guest(&p), rt_logf(", host +%#llx into it", (U)(x->rip - p.start));
    else if (*p.name) rt_logf("in host code: %s+%#llx (totk+%#llx)", p.name, (U)(x->rip - p.start), (U)(p.start - exe)), say_serves(&p);
    else rt_logf("in host code, function at totk+%#llx", (U)(p.start - exe)), say_serves(&p);
    end_line();
}

static void registers(const PlatCrash *x) {
    for (int i = 0; i < 16; i++) rt_logf("  %-3s %016llx%s", reg_name[i], (U)x->gpr[i], i % 4 == 3 ? "\n" : "");
    uint8_t code[64];
    int before = 32;            // bytes ahead of the place; at the start of a mapping there are none
    if (!plat_mem_read(x->rip - 32, code, sizeof code)) {
        before = 0;
        if (!plat_mem_read(x->rip, code, 32)) return;
    }
    rt_logf("  host code at rip-%d:", before);
    for (int i = 0; i < before + 32; i++) rt_logf("%s%02x", i == before ? " | " : " ", code[i]);
    end_line();
}

// The calls that led there. For an abort the first is who called it; in another module they are the driver's and ours.
static void host_frames(const PlatCrash *x, uintptr_t exe) {
    for (int i = 0; i < x->nframes; i++) {
        rt_logf("  host frame %2d: ", i);
        if (x->frame_module[i]) {
            rt_logf("%s+%#llx\n", module_name(x->frame_module[i]), (U)x->frame_offset[i]);
            continue;
        }
        uintptr_t pc = x->frames[i];
        Place p = place_of(pc > exe ? pc - 1 : pc, exe);        // it goes on behind the call, which may be the next function
        rt_logf("totk+%#llx", (U)(pc - exe));
        if (p.guest) rt_logf(" "), say_guest(&p);
        else if (*p.name) rt_logf(" %s+%#llx", p.name, (U)(pc - p.start));
        say_serves(&p), end_line();
    }
    if (x->frames_left_out) rt_logf("  (%d frames in other modules left out)\n", x->frames_left_out);
}

static void guest_state(const Cpu *c) {
    char d[160];
    for (int i = 0; i < 31; i++) rt_logf("  x%-2d %016llx%s", i, (U)c->x[i], i % 4 == 3 ? "\n" : "");
    rt_logf("  sp  %016llx\n  pc  %016llx", (U)c->sp, (U)c->pc);
    if (hostfn_name(c->pc)) rt_logf(" (%s)", ldr_describe(c->pc, d, sizeof d));     // the game waits in a call to us
    rt_logf("  lr %s\n", ldr_describe(c->x[30], d, sizeof d));
    // Each frame begins with the caller's frame, which lies above it, and the way back
    uint64_t at = c->x[29], frame[2];
    for (int n = 0; n < 32 && at && at % 8 == 0 && plat_mem_read(at, frame, sizeof frame); n++) {
        rt_logf("  guest frame %2d: %s\n", n, ldr_describe(frame[1], d, sizeof d));
        if (frame[0] <= at || frame[0] - at > 64 << 20) break;
        at = frame[0];
    }
}

// The memory around what the registers point at: eight words, the third is the one pointed at. The game's memory lies where
// its addresses say, so both kinds of registers are the same here. Translated code keeps a function's values in the
// computer's registers and writes the game's back at calls, so a crash shows more in the first.
typedef struct { uint64_t from, word[8]; char who[56]; } Around;
enum { AROUNDS = 64 };
static Around around[AROUNDS];
static int arounds;

static void look_around(const char *reg, uint64_t v) {
    if (v < 0x10000 || v >> 47) return;         // a number, not an address
    uint64_t from = (v & ~7ull) - 16;
    int i = 0;
    while (i < arounds && around[i].from != from) i++;
    Around *a = &around[i];
    if (i < arounds) {
        size_t n = strlen(a->who);
        if (n + strlen(reg) + 2 < sizeof a->who) snprintf(a->who + n, sizeof a->who - n, " %s", reg);
    } else if (i < AROUNDS && plat_mem_read(from, a->word, sizeof a->word)) {
        a->from = from, arounds++;
        snprintf(a->who, sizeof a->who, "%s", reg);
    }
}

static void memory(const PlatCrash *x, const Cpu *c) {
    for (int i = 0; i < 16 && x->has_regs; i++) look_around(reg_name[i], x->gpr[i]);
    for (int i = 0; i < 31 && c; i++) {
        char reg[8];
        snprintf(reg, sizeof reg, "x%d", i), look_around(reg, c->x[i]);
    }
    if (c) look_around("sp", c->sp);
    if (!arounds) return;
    rt_logf("  memory at the register values (8-byte words from value-16, * the value's word):\n");
    for (const Around *a = around; a < around + arounds; a++) {
        rt_logf("  %016llx %-12s", (U)a->from, a->who);
        for (int k = 0; k < 8; k++) rt_logf(" %s%016llx", k == 2 ? "*" : "", (U)a->word[k]);
        end_line();
    }
    uint64_t s[16];
    if (!c || !plat_mem_read(c->sp, s, sizeof s)) return;
    for (int i = 0; i < 16; i += 4)
        rt_logf("  guest stack sp+0x%02x: %016llx %016llx %016llx %016llx\n", i * 8, (U)s[i], (U)s[i + 1], (U)s[i + 2], (U)s[i + 3]);
}

// ---- one crash we know: 1.2.1 asks a physics shape made of parts for its first part's material and takes the answer for
// granted (the call before main+0xe056d4). There is none when no part is both switched on and there. All are there when the
// shape is made, so the list shows whether they were taken out or switched off, and the names which object it is.
enum { SHAPE_RECORDS = 0x78, SHAPE_LIST = 0x80, SHAPE_ON = 0x88, SHAPE_PARTS = 0x190, SHAPE_SIZE = 0x1a0, PART_SIZE = 0x78, PARTS_MOST = 0x400 };

static void parts_shape(const Cpu *c) {
    if (rt_game_version != 121 || c->x[30] != MOD_MAIN_BASE + 0xe056d4) return;
    uint64_t shape = c->x[20], list, part[2];
    uint8_t s[SHAPE_SIZE];
    uint32_t parts, records, on[PARTS_MOST / 32];
    if (!plat_mem_read(shape, s, sizeof s) || (memcpy(&list, s, 8), list != MOD_MAIN_BASE + 0x45e1218)) {
        rt_logf("  compound shape: x20 %#llx is not one\n", (U)shape);
        return;
    }
    memcpy(&parts, s + SHAPE_PARTS, 4), memcpy(&records, s + SHAPE_RECORDS, 4), memcpy(&list, s + SHAPE_LIST, 8), memcpy(on, s + SHAPE_ON, sizeof on);
    rt_logf("  compound shape %#llx (holder %#llx): %u children, %u records at %#llx, live bits:", (U)shape, (U)(c->x[21] - 0x38), parts, records, (U)list);
    for (uint32_t i = 0; i < parts && i < PARTS_MOST; i += 32) rt_logf(" %08x", on[i / 32]);
    end_line();
    if (records > PARTS_MOST || !plat_mem_readable(list, (uint64_t)records * PART_SIZE)) return;
    for (uint32_t i = 0; i < records; i++) {
        char name[33] = "";
        if (!plat_mem_read(list + (uint64_t)i * PART_SIZE, part, sizeof part)) return;
        for (int k = 0; k < 32 && plat_mem_read(part[1] + (uint64_t)k, &name[k], 1) && name[k]; k++);
        rt_logf("    child %3u: shape %#llx%s \"%s\"\n", i, (U)part[0], on[i / 32] >> i % 32 & 1 ? "" : " (off)", name);
    }
}

// ---- which thread reports
static uint32_t reporter;                       // its number
static int finished;                            // the report is written
static struct { int others, taken, ready; const char *what, *module; uintptr_t offset; int access; uint64_t addr; uint32_t thread; } second;

// Another thread crashed on what the first one broke, or read the same bad object. It waits, for whoever ends the process
// ends the report. The reporter itself comes here when the report crashes.
static _Noreturn void not_the_first(const PlatCrash *x, uint32_t first, uint32_t me) {
    static int again;
    if (first == me) {
        if (!__atomic_exchange_n(&again, 1, __ATOMIC_ACQ_REL)) rt_logf("  (the crash report faulted itself: %s at host %p; the report ends here)\n", x->what, (void *)x->rip);
        plat_exit(EXIT_CODE);
    }
    __atomic_fetch_add(&second.others, 1, __ATOMIC_ACQ_REL);
    if (!__atomic_exchange_n(&second.taken, 1, __ATOMIC_ACQ_REL)) {
        second.what = x->what, second.module = x->module, second.offset = x->offset, second.access = x->access, second.addr = x->addr, second.thread = me;
        __atomic_store_n(&second.ready, 1, __ATOMIC_RELEASE);
    }
    // The report may hang on a lock whose owner stands still. Once it is written the loading window may show it for long
    for (int waited = 0; waited < 30000; waited += 50) {
        while (__atomic_load_n(&finished, __ATOMIC_ACQUIRE)) plat_sleep_ms(1000);
        plat_sleep_ms(50);
    }
    rt_logf("  (the crash report of thread %u did not finish in 30 s)\n", first);
    plat_exit(EXIT_CODE);
}

static void others_too(uintptr_t exe) {
    if (!__atomic_load_n(&second.ready, __ATOMIC_ACQUIRE)) return;
    int n = __atomic_load_n(&second.others, __ATOMIC_ACQUIRE);
    rt_logf("  meanwhile %d other thread%s faulted, the first: thread %u, %s at %s+%#llx", n, n == 1 ? "" : "s", second.thread, second.what, module_name(second.module), (U)second.offset);
    if (!second.module) {
        uintptr_t pc = exe + second.offset;
        Place p = place_of(pc, exe);
        if (p.guest) rt_logf(" ("), say_guest(&p), rt_logf(")");
        else if (*p.name) rt_logf(" (%s+%#llx)", p.name, (U)(pc - p.start));
    }
    say_access(second.access, second.addr), end_line();
}

static void report(const PlatCrash *x) {
    uint32_t me = plat_thread_id(), first = 0;
    if (!__atomic_compare_exchange_n(&reporter, &first, me, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) not_the_first(x, first, me);
    uintptr_t exe = plat_exe_base();
    const Cpu *c;
    what_and_where(x, exe);
    if (x->has_regs) registers(x);
    host_frames(x, exe);
    if ((c = kern_cpu())) guest_state(c);
    else rt_logf("  not on a guest thread\n");
    memory(x, c);
    if (c) parts_shape(c);
    fs_crash_report();                          // a mod's file that did not load is often why
    heap_watch_crash_report();                  // and so is a heap of the game that ran out
    kern_free_cores_note();
    others_too(exe);
    const char *flight = flight_crash();
    if (flight) rt_logf("  the last frames' times are in %s\n", flight);
    fflush(stderr);
    __atomic_store_n(&finished, 1, __ATOMIC_RELEASE);
    lw_fatal(NULL);                             // without a game window yet, the loading window shows it
    plat_exit(EXIT_CODE);
}

void crash_reports_on(void) { plat_crash_hook(report); }

// ---- crashes on purpose
static size_t (*volatile library_call)(const char *) = strlen;
static void (*volatile no_function)(void);
static int *volatile no_place;

__attribute__((noinline)) static void write_nowhere(void *second_one) {
    while (second_one && !__atomic_load_n(&reporter, __ATOMIC_ACQUIRE)) plat_sleep_ms(0);
    *no_place = 1;
}

__attribute__((noinline)) int probe_crash(int kind) {
    switch (kind) {
    case CRASH_IN_LIBRARY: printf("%zu\n", library_call((const char *)(uintptr_t)8)); break;    // as in a driver
    case CRASH_NOWHERE: no_function(); break;
    case CRASH_IN_OURS: write_nowhere(NULL); break;
    case CRASH_TWO_AT_ONCE: {                   // the report has to come out whole, with a line about the second
        PlatThread *t = plat_thread_new(write_nowhere, NULL, "probe-crash first");
        plat_thread_new(write_nowhere, (void *)1, "probe-crash second");
        plat_thread_join(t);
    }
    }
    printf("probe-crash: still running, the crash did not happen\n");
    return 1;
}
