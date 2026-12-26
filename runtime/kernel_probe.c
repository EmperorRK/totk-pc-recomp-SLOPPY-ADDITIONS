// --probe-kernel: what can only be seen in the finished program. Game code runs on several threads at once, on no more than three
// cores; memory that the system refuses comes later; a sleep ends on time; a crash leaves a report that says enough; ExitProcess
// gets to the end. The rules of threads, mutexes, events and fibers are tested without the game, by tests/kernel_check.py.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "kernel.h"
#include "layout.h"
#include "platform/platform.h"

static int failed;
static void expect(int holds, const char *what, const char *seen) {
    if (holds) return;
    failed++;
    printf("  FAIL: %s%s%s\n", what, seen ? ": " : "", seen ? seen : "");
}
static char *text(const char *format, ...) {
    static _Thread_local char out[512];
    va_list a;
    va_start(a, format);
    vsnprintf(out, sizeof out, format, a);
    va_end(a);
    return out;
}

// ---------------------------------------------------------------- game code on several threads

#define TICK "_ZN2nn2os13GetSystemTickEv"
enum { EXIT_PROCESS = 0x07, CREATE_THREAD = 0x08, START_THREAD = 0x09, EXIT_THREAD = 0x0a, CLOSE_HANDLE = 0x16, WAIT_SYNC = 0x18, GET_THREAD_ID = 0x25 };
enum { READERS = 6, READS = 20000 };
typedef struct { uint64_t first, last; int backwards; } Reader;
static uint64_t stub_of_tick;   // in main, for the SDK's function
static uint64_t reader_entry;   // read_ticks as the game sees it

static uint32_t svc(Cpu *c, uint32_t number, uint64_t x1, uint64_t x2, uint64_t x3) {
    c->x[1] = x1, c->x[2] = x2, c->x[3] = x3;
    rt_svc(c, number, 0);
    return (uint32_t)c->x[0];
}
static uint32_t svc_with(Cpu *c, uint32_t number, uint64_t x0) {
    c->x[0] = x0;
    return svc(c, number, 0, 0, 0);
}

static void read_ticks(Cpu *c) {
    Reader *r = arg_p(c, 0);
    r->first = r->last = rt_call(c, stub_of_tick, 0);
    for (int i = 1; i < READS; i++) {
        uint64_t now = rt_call(c, stub_of_tick, 0);
        r->backwards += now < r->last;
        r->last = now;
        kern_checkpoint();
    }
    svc_with(c, EXIT_THREAD, 0);
}

static void game_code(Cpu *c) {
    enum { STACK = 1 << 16 };
    Reader readers[READERS] = {0};
    uint32_t threads[READERS];
    kern_core_stats_reset();
    uint64_t begin = rt_ticks(), host_calls = hostfn_calls();
    for (int i = 0; i < READERS; i++) {
        c->x[4] = 44;
        c->x[5] = (uint64_t)(i % 3);
        uint32_t result = svc(c, CREATE_THREAD, reader_entry, (uintptr_t)&readers[i], (uintptr_t)mem_kernel_alloc(STACK, 16) + STACK);
        threads[i] = (uint32_t)c->x[1];
        if (result || svc_with(c, START_THREAD, threads[i])) rt_fatal("probe-kernel: thread %d does not start (%#x)", i, result);
    }
    for (int i = 0; i < READERS; i++) {
        c->x[0] = 0;
        uint32_t result = svc(c, WAIT_SYNC, (uintptr_t)&threads[i], 1, 20000000000ull);
        if (result) rt_fatal("probe-kernel: thread %d does not end (%#x)", i, result);
        expect(!svc_with(c, CLOSE_HANDLE, threads[i]), "CloseHandle of a thread", NULL);
    }
    uint64_t end = rt_ticks();
    host_calls = hostfn_calls() - host_calls;
    int held, most;
    kern_core_stats(&held, &most);
    for (int i = 0; i < READERS; i++) {
        const Reader *r = &readers[i];
        expect(!r->backwards && r->first >= begin && r->last <= end && r->first < r->last, "the ticks a thread read",
               text("%llu to %llu, %d times backwards; the host's: %llu to %llu", (unsigned long long)r->first, (unsigned long long)r->last,
                    r->backwards, (unsigned long long)begin, (unsigned long long)end));
    }
    // The threads' own entries are the only host functions. More would mean that something of ours answers for the SDK
    expect(host_calls == READERS, "host functions called meanwhile", text("%llu", (unsigned long long)host_calls));
    expect(held >= 1 && most >= 2 && most <= 3, "cores in use", text("%d, at most %d", held, most));
    char name[128];
    printf("game code: %d threads called %s %d times each, on at most %d cores\n", READERS, ldr_describe(stub_of_tick, name, sizeof name), READS, most);
}

static volatile unsigned exits, exit_code;
static void at_exit(unsigned code) { exits++, exit_code = code; }

static void on_main_thread(Cpu *c) {
    RtMemoryInfo stack;
    mem_query(c->sp - 1, &stack);
    expect(c->sp == stack.base + stack.size, "the main thread's stack pointer", text("%#llx", (unsigned long long)c->sp));
    expect(LD64(c->tpidrro + 0x1f8) == c->tpidrro + 0x200, "the main thread's thread type", NULL);
    expect(!svc(c, GET_THREAD_ID, KERN_H_CURRENT_THREAD, 0, 0) && c->x[1] == 0x51, "the main thread's number", text("%#llx", (unsigned long long)c->x[1]));
    game_code(c);
    svc_test_exit_hook = at_exit;   // all that comes before the end is done, then this
    svc_with(c, EXIT_PROCESS, 0);
    svc_test_exit_hook = NULL;
    expect(exits == 1 && exit_code == 0, "ExitProcess", text("%u ends, code %u", exits, exit_code));
}

// ---------------------------------------------------------------- the system

static void refused_memory(void) {   // memory.c asks again after a pause (oom.c)
    enum { REFUSALS = 3, SIZE = 0x1000 };
    RtRange alias = mem_layout()->alias;
    uint64_t at = alias.base + alias.size - 0x10000, begin = plat_now_ns();
    rt_oom_force(RT_OOM_COMMIT, REFUSALS);
    uint32_t result = mem_map_physical(at, SIZE);
    int left = rt_oom_forced_left(RT_OOM_COMMIT);
    double ms = (double)(plat_now_ns() - begin) / 1e6;
    rt_oom_force(RT_OOM_COMMIT, 0);
    expect(!result && !left && ms >= 20, "memory that was refused three times", text("%#x, %d refusals left, after %.0f ms", result, left, ms));
    if (result) return;
    ST64(at, 1);
    expect(LD64(at) == 1 && !mem_unmap_physical(at, SIZE), "memory after refusals", NULL);
    printf("memory: there after %d refusals and %.0f ms\n", REFUSALS, ms);
}

static void sleeps(void) {   // the pace of the frames depends on it
    enum { TIMES = 41, NS = 1000000, MOST_LATE_NS = 500000 };
    int in_time = 0;
    uint64_t latest = 0;
    for (int i = 0; i < TIMES; i++) {
        uint64_t begin = plat_now_ns();
        plat_sleep_ns(NS);
        uint64_t took = plat_now_ns() - begin;
        expect(took >= NS, "a sleep that is too short", NULL);
        if (took > latest) latest = took;
        in_time += took < NS + MOST_LATE_NS;
    }
    expect(in_time > TIMES / 2, "sleeps of 1 ms that end within 1.5 ms", text("%d of %d", in_time, TIMES));
    printf("sleep: %d of %d of 1 ms ended within 1.5 ms, the longest took %.2f ms\n", in_time, TIMES, (double)latest / 1e6);
}

// ---------------------------------------------------------------- crash reports

// The program starts itself, crashes in the way this variable names, and the report is read (crash.c)
#define CRASH "TOTK_PROBE_KERNEL_CRASH_CHILD"
enum { CRASH_EXIT_CODE = 71 };
static uint64_t near_rbx[5] = {[2] = 0x5ca1ab1e0c0de001}, near_x19[5] = {[2] = 0x5ca1ab1e0c0de002};

// What the game calls a compound shape, with three children: the first without a shape, the second one switched off
static struct {
    uint64_t vtable, unused[14];
    uint32_t count, pad;
    uint64_t records;
    uint32_t live;
    uint32_t more[65];
    uint32_t capacity;
} shape;
static struct { uint64_t shape, name; uint32_t pad; char characters[0x78 - 20]; } records[3];
_Static_assert(offsetof(__typeof__(shape), count) == 0x78 && offsetof(__typeof__(shape), records) == 0x80 && offsetof(__typeof__(shape), live) == 0x88 &&
                   offsetof(__typeof__(shape), capacity) == 0x190 && sizeof *records == 0x78, "as in the game");

static void prepare_shape(Cpu *c) {
    static uint64_t child;
    for (int i = 0; i < 3; i++) {
        snprintf(records[i].characters, sizeof records[i].characters, "Part%c", 'A' + i);
        records[i].name = (uintptr_t)records[i].characters;
        records[i].shape = i ? (uintptr_t)&child : 0;
    }
    shape.vtable = MOD_MAIN_BASE + 0x45e1218;
    shape.count = shape.capacity = 3;
    shape.records = (uintptr_t)records;
    shape.live = 1 << 0 | 1 << 2;
    c->x[20] = (uintptr_t)&shape;
    c->x[21] = 0x1000038;
    c->x[30] = MOD_MAIN_BASE + 0xe056d4;   // the caller that the report looks for
}

__attribute__((noinline)) static void crash_here(Cpu *c) {
    const char *how = getenv(CRASH);
    if (!strcmp(how, "lifted")) {   // the first function of main pushes its registers onto a stack that is not there
        c->sp = 0x10;
        rt_call(c, ldr_module(0)->init, 0);
    }
    if (!strcmp(how, "shape")) prepare_shape(c);
    c->sp -= 0x100;
    c->x[19] = (uintptr_t)&near_x19[2];
    __asm__ volatile("movq %0, %%rbx\nmovq 0x10, %%rax" :: "r"(&near_rbx[2]) : "rax", "rbx", "memory");
}

// Each line of the report that has first in it, as far as one of them has second too
static int reported(const char *report, const char *first, const char *second) {
    for (const char *line = report; *line;) {
        size_t n = strcspn(line, "\r\n");
        char copy[1024];
        snprintf(copy, sizeof copy, "%.*s", (int)(n < sizeof copy ? n : sizeof copy - 1), line);
        if (strstr(copy, first) && strstr(copy, second)) return 1;
        line += n;
        line += strspn(line, "\r\n");
    }
    return 0;
}

static int has_symbols(void) {   // the file with the names of our functions, next to the program
    char path[PLAT_PATH_MAX + 16];
    if (!plat_exe_path(path, PLAT_PATH_MAX)) return 0;
    char *slash = plat_last_sep(path);
    if (!slash) return 0;
    strcpy(slash + 1, "totk.sym");
    return plat_file_exists(path);
}

static void crash_reports(void) {
    static char rbx[32];
    snprintf(rbx, sizeof rbx, "rbx %016llx", (unsigned long long)(uintptr_t)&near_rbx[2]);
    enum { NAMES = 1, CALLERS };   // needs totk.sym; and the calls that led there, which a report on Linux lacks
    static const struct { const char *how, *first, *second; int with; } expected[] = {
        {"host", "FATAL: access violation", "", 0},
        {"host", "reading address 0x10", "", 0},
        {"host", rbx, "", 0},
        {"host", "host code at rip-", "| 48 8b 04 25 10 00 00 00", 0},
        {"host", "*5ca1ab1e0c0de001", "rbx", 0},
        {"host", "*5ca1ab1e0c0de002", "x19", 0},
        {"host", "guest stack sp+0x00:", "", 0},
        {"host", "  memory commit: this process ", "", 0},
        {"host", "in host code: crash_here+0x", "", NAMES},
        {"host", "  host frame  0:", "run_main+0x", CALLERS},
        {"lifted", "in lifted function f_", "= main+0x", 0},
        {"lifted", "rt_call+0x", "", CALLERS},
        {"lifted", "crash_here+0x", "", CALLERS},
        {"shape", "  compound shape ", "3 children, 3 records", 0},
        {"shape", "  compound shape ", "live bits: 00000005", 0},
        {"shape", "child   0:", "shape 0 \"PartA\"", 0},
        {"shape", "child   1:", "(off) \"PartB\"", 0},
        {"shape", "child   2:", "\"PartC\"", 0},
    };
    static char report[1 << 16];
    const char *how = "";
    int symbols = has_symbols(), found = 0, wanted = 0;
    for (size_t i = 0; i < sizeof expected / sizeof *expected; i++) {
        if (!strcmp(expected[i].how, "shape") && rt_game_version != 121) continue;   // crash.c knows it in that version
        if (strcmp(how, expected[i].how)) {
            how = expected[i].how;
            int code = plat_run_self(CRASH, how, report, sizeof report, 30000);
            expect(code == CRASH_EXIT_CODE, "the exit code of a crash", text("%s: %d", how, code));
            expect(!strstr(report, "process -1 MB"), "a crash report's memory", how);
            if (!strcmp(how, "shape")) expect(!reported(report, "child   2:", "(off)"), "a crash report has the third child switched off", NULL);
        }
        if (expected[i].with && !symbols) continue;
#ifndef _WIN32
        if (expected[i].with == CALLERS) continue;
#endif
        int there = reported(report, expected[i].first, expected[i].second);
        wanted++, found += there;
        expect(there, "a crash report without", text("%s ... %s (%s)", expected[i].first, expected[i].second, how));
    }
    printf("crash reports: %d of %d facts are there%s\n", found, wanted, symbols ? "" : "; no totk.sym, so names were not looked for");
}

// ----------------------------------------------------------------

int probe_kernel(void) {
    ldr_load(rt_config()->exefs);
    if (getenv(CRASH) && *getenv(CRASH)) {
        kern_run_on_guest_main(crash_here);
        return printf("probe-kernel: no crash\n"), 1;
    }
    stub_of_tick = ldr_plt_stub("main", TICK);
    if (!stub_of_tick) return printf("probe-kernel: FAILED, main does not call %s\n", TICK), 1;
    sleeps();
    refused_memory();
    crash_reports();
    reader_entry = hostfn_register("probe-kernel: reads ticks", read_ticks);
    hostfn_seal();
    hostfn_count(1);
    kern_run_on_guest_main(on_main_thread);
    printf(failed ? "probe-kernel: FAILED (%d failures)\n" : "probe-kernel: passed\n", failed);
    return failed != 0;
}
