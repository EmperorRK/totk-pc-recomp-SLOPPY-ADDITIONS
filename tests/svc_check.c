// runtime/svc.c: which part of the runtime each SVC reaches and with which arguments, what the guest finds in its registers, the
// SVCs that end the game, and the count of host calls a thread is in. All other parts are stand-ins that write down who called.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "kernel.h"
#include "platform/platform.h"

static char seen[4096], output[8192];   // the calls to other parts, and the log
static int failed;
static void add(char *to, size_t size, const char *f, va_list a) {
    size_t n = strlen(to);
    vsnprintf(to + n, size - n, f, a);
}
static void note(const char *f, ...) { va_list a; va_start(a, f), add(seen, sizeof seen, f, a), va_end(a); }
void rt_log(const char *f, ...) { va_list a; va_start(a, f), add(output, sizeof output, f, a), va_end(a); }
void rt_logf(const char *f, ...) { va_list a; va_start(a, f), add(output, sizeof output, f, a), va_end(a); }
void rt_log_raw(const char *p, size_t n) { rt_log("raw(%.*s)", (int)n, p); }

static PlatJmp out;
void rt_fatal(const char *f, ...) {
    va_list a;
    va_start(a, f), add(output, sizeof output, f, a), va_end(a);
    plat_jmp_go(&out);
}

unsigned rt_trace;
int kern_host_track;
static int thread[2];   // preempt, host depth
static int depth_inside, away;
void kern_checkpoint(void) { note("checkpoint "); }
void kern_host_left(void *t) { note("left(%d) ", t == thread), away++; }
uint64_t kern_threads_created(void) { return 77; }
uint64_t hostfn_calls(void) { return 88; }
static int kernel_has(uint32_t n) { return (n >= 0x08 && n <= 0x12) || (n >= 0x16 && n <= 0x1d) || n == 0x25 || (n >= 0x34 && n <= 0x36) || n == 0x45; }
int kern_svc(Cpu *c, uint32_t n) {
    if (!kernel_has(n)) return 0;
    depth_inside = thread[1];
    if (n == 0x0b) thread[0] = 1;   // someone wants the core meanwhile
    note("kernel(%#x) ", n);
    return 1;
}
int ipc_svc(Cpu *c, uint32_t n) {
    if (n != 0x15 && n != 0x1f && n != 0x21 && n != 0x22) return 0;
    note("ipc(%#x) ", n);
    return 1;
}
static uint32_t result;
#define LL(x) (unsigned long long)(x)
uint32_t mem_set_heap_size(uint64_t n, uint64_t *a) { note("heap(%llx) ", LL(n)); if (!result) *a = 0x5000; return result; }
uint32_t mem_set_permission(uint64_t a, uint64_t n, uint32_t p) { note("permission(%llx,%llx,%x) ", LL(a), LL(n), p); return result; }
uint32_t mem_set_attribute(uint64_t a, uint64_t n, uint32_t m, uint32_t v) { note("attribute(%llx,%llx,%x,%x) ", LL(a), LL(n), m, v); return result; }
uint32_t mem_map(uint64_t t, uint64_t f, uint64_t n) { note("map(%llx,%llx,%llx) ", LL(t), LL(f), LL(n)); return result; }
uint32_t mem_unmap(uint64_t t, uint64_t f, uint64_t n) { note("unmap(%llx,%llx,%llx) ", LL(t), LL(f), LL(n)); return result; }
uint32_t mem_map_physical(uint64_t a, uint64_t n) { note("physical(%llx,%llx) ", LL(a), LL(n)); return result; }
uint32_t mem_unmap_physical(uint64_t a, uint64_t n) { note("unphysical(%llx,%llx) ", LL(a), LL(n)); return result; }
uint32_t mem_query(uint64_t a, RtMemoryInfo *r) {
    note("query(%llx) ", LL(a));
    *r = (RtMemoryInfo){0x1000, 0x2000, 5, 4, 3, 2, 1, 0};
    return result;
}
int mem_info(uint32_t id, uint64_t *v) { return id == 7 ? *v = 0x777, 1 : 0; }
void kern_main_stack(uint64_t *base, uint64_t *size) { *base = *size = 0; }   // for the old svc.c
static uint8_t page[2][0x1000];
static int pages;
void *mem_kernel_alloc(uint64_t n, uint64_t a) { return n == 0x1000 && a == 0x1000 ? page[pages++ & 1] : NULL; }
void mem_kernel_free(void *p, uint64_t n) { note("free "); }
static int lazy;
int mem_heap_lazy(void) { return lazy; }
int mem_guest_readable(uint64_t a, uint64_t n) { note("guest_readable "); return plat_mem_readable(a, n); }
uint64_t rt_ticks(void) { return 1000; }
const char *ldr_describe(uint64_t a, char *b, int n) { snprintf(b, (size_t)n, "@%llx", LL(a)); return b; }
void fs_failed_summary(void) { note("summary "); }
void fs_save_flush(void) { note("saves "); }
void vk_pipeline_save(void) { note("pipelines "); }
void playtime_save(void) { note("playtime "); }
void input_record_save(void) { note("input "); }
void prof_write(void) { note("profile "); }
static void at_exit(unsigned code) { note("exit(%u) ", code); }
static uint32_t map_process(int un, uint64_t to, uint32_t process, uint64_t from, uint64_t n) {
    note("process(%d,%llx,%x,%llx,%llx) ", un, LL(to), process, LL(from), LL(n));
    return 5;
}
static int refuse(Cpu *c, uint32_t n, uint64_t pc) { note("plugin(%#x,%llx) ", n, LL(pc)); c->x[0] = 0xf601; return n == 0x1e; }

static Cpu cpu;
enum { X1_KEPT = 0x1111, ENDS = 1 };
// Runs an SVC with x0 to x3; the calls it made without the checkpoint, NULL if it ended the game
static const char *run(uint32_t n, uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
    memset(seen, 0, sizeof seen), memset(output, 0, sizeof output);
    cpu.x[0] = x0, cpu.x[1] = x1, cpu.x[2] = x2, cpu.x[3] = x3;
    if (plat_jmp_save(&out)) return NULL;
    rt_svc(&cpu, n, 0xabc0);
    if (strncmp(seen, "checkpoint ", 11)) return "(no checkpoint first)";
    return seen + 11;
}
static void expect(int holds, const char *what, uint32_t n) {
    if (holds) return;
    failed++;
    printf("  wrong: %s, svc %#x: calls '%s', x0 %llx x1 %llx, log '%s'\n", what, n, seen, LL(cpu.x[0]), LL(cpu.x[1]), output);
}
#define CALLS(want, n, ...) expect(!strcmp((s = run(n, __VA_ARGS__)) ? s : "(ended)", want), "the calls", n)
#define REGS(a, b, n) expect(cpu.x[0] == (a) && cpu.x[1] == (b), "the results", n)
#define ENDS_WITH(text, n, ...) expect(!run(n, __VA_ARGS__) && strstr(output, text), "an end with '" text "'", n)

int main(void) {
    const char *s;
    svc_test_exit_hook = at_exit;
    cpu.x[30] = 0x30;
    for (int round = 0; round < 2; round++) {
        result = round ? 0xd401 : 0;
        CALLS("heap(200000) ", 1, 9, 0x200000, 0, 0);
        REGS(result, round ? 0x200000 : 0x5000, 1);
        CALLS("permission(1000,2000,3) ", 2, 0x1000, 0x2000, 0xf00000003, 0), REGS(result, 0x2000, 2);
        CALLS("attribute(1000,2000,8,7) ", 3, 0x1000, 0x2000, 8, 7), REGS(result, 0x2000, 3);
        CALLS("map(1,2,3) ", 4, 1, 2, 3, 0), REGS(result, 2, 4);
        CALLS("unmap(1,2,3) ", 5, 1, 2, 3, 0), REGS(result, 2, 5);
        CALLS("physical(1,2) ", 0x2c, 1, 2, 0, 0), REGS(result, 2, 0x2c);
        CALLS("unphysical(1,2) ", 0x2d, 1, 2, 0, 0), REGS(result, 2, 0x2d);
        RtMemoryInfo r = {0}, want = {0x1000, 0x2000, 5, 4, 3, 2, 1, 0}, none = {0};
        CALLS("query(1234) ", 6, (uint64_t)(uintptr_t)&r, 9, 0x1234, 0), REGS(result, 0, 6);
        expect(!memcmp(&r, round ? &none : &want, sizeof r), "the answer of QueryMemory", 6);
        CALLS("query(1234) ", 6, 0, 9, 0x1234, 0);
    }
    for (uint32_t n = 0; n < 0x90; n++) {
        char want[64];
        snprintf(want, sizeof want, "%s(%#x) ", kernel_has(n) ? "kernel" : "ipc", n);
        if (kernel_has(n) || n == 0x15 || n == 0x1f || n == 0x21 || n == 0x22) CALLS(want, n, 0, 0, 0, 0);
        else if (!strchr("\x01\x02\x03\x04\x05\x06\x07\x1e\x27\x29\x2c\x2d", (int)n) || !n) ENDS_WITH("not implemented", n + (n == 0x26 || n == 0x74 || n == 0x75 ? 0x100 : 0), 1, 2, 3, 4);
    }
    ENDS_WITH("CreateSession", 0x40, 1, 0x22, 0x333, 0x4444);
    expect(strstr(output, "x0 0x1 x1 0x22 x2 0x333 x3 0x4444") && strstr(output, "@abc0") && strstr(output, "@30"), "the message", 0x40);
    ENDS_WITH("unknown", 0xffff, 0, 0, 0, 0);
    ENDS_WITH("ProcessMemory", 0x74, 1, 2, 3, 4);
    rt_process_memory = map_process;
    CALLS("process(0,1,2,3,4) ", 0x74, 1, 0x100000002, 3, 4), REGS(5, 0x100000002, 0x74);
    CALLS("process(1,1,2,3,4) ", 0x75, 1, 2, 3, 4), REGS(5, 2, 0x75);

    CALLS("", 0x1e, 0, X1_KEPT, 0, 0), REGS(1000, X1_KEPT, 0x1e);
    rt_svc_tick_offset = 23;
    CALLS("", 0x1e, 0, X1_KEPT, 0, 0), REGS(1023, X1_KEPT, 0x1e);
    CALLS("", 0x27, (uint64_t)(uintptr_t) "a text", 3, 0, 0), REGS(0, 3, 0x27);
    expect(!strcmp(output, "raw(a t)"), "the debug text", 0x27);
    CALLS("", 0x27, 0, 0, 0, 0);
    expect(!output[0], "no debug text", 0x27);
    ENDS_WITH("64 KiB", 0x27, 0, 65537, 0, 0);
    CALLS("summary saves pipelines playtime input profile exit(0) ", 7, 0, 0, 0, 0);

    uint32_t code[2] = {0x1234, 0};
    uint64_t at = (uint64_t)(uintptr_t)code;
    CALLS("", 0x26, 0x80000001, at, 4, 0), REGS(0, at, 0x26);
    expect(strstr(output, "reason 0x80000001 result 0x1234 at @abc0") != NULL, "the result of Break", 0x26);
    CALLS("", 0x26, 0x80000001, at, 3, 0), expect(strstr(output, "result 0 ") != NULL, "Break without a result", 0x26);
    CALLS("", 0x26, 0x80000001, 0x10, 4, 0), expect(strstr(output, "result 0 ") != NULL, "Break with a wrong address", 0x26);
    ENDS_WITH("aborted", 0x26, 0x100000000, at, 4, 0);

    static const uint64_t info[][2] = {{0, 7}, {1, 0x0ffffffff0000000}, {7, 0x777}, {8, 0}, {10, 0}, {18, 0x0100f2c0115b6000}, {23, 1}, {65001, 0xffff8001}};
    for (size_t i = 0; i < sizeof info / sizeof *info; i++) CALLS("", 0x29, 9, info[i][0] | 1ull << 40, 0, 0), REGS(0, info[i][1], 0x29);
    CALLS("", 0x29, 0, 11, 0, 0);
    uint64_t random = cpu.x[1];
    CALLS("", 0x29, 0, 11, 0, 0), expect(cpu.x[1] != random, "random numbers", 0x29);
    CALLS("", 0x29, 0, 20, 0, 0), REGS(0, (uint64_t)(uintptr_t)page, 0x29);
    CALLS("", 0x29, 0, 20, 0, 0), REGS(0, (uint64_t)(uintptr_t)page, 0x29);
    ENDS_WITH("GetInfo id 9 (handle 0x5, sub id 0x6)", 0x29, 0, 9, 5, 6);

    // the callers: frames that point upwards, at most 32, at most 64 MiB apart, 8-byte aligned, readable
    static uint64_t frames[40][2];
    for (int i = 0; i < 40; i++) frames[i][0] = (uint64_t)(uintptr_t)frames[i + 1], frames[i][1] = 0x100 + (uint64_t)i;
    const uint64_t stops[] = {0, 1, 0x10, (uint64_t)(uintptr_t)frames[2], (uint64_t)(uintptr_t)frames[3], (uint64_t)(uintptr_t)frames[4] + 4};
    for (size_t i = 0; i < sizeof stops / sizeof *stops + 1; i++) {
        int last = i ? 3 : 31;
        if (i) frames[3][0] = stops[i - 1];
        cpu.x[29] = (uint64_t)(uintptr_t)frames;
        ENDS_WITH("lr @30", 0x40, 0, 0, 0, 0);
        char have[32], beyond[32];
        snprintf(have, sizeof have, "frame %2d: @%x\n", last, 0x100 + last), snprintf(beyond, sizeof beyond, "frame %2d:", last + 1);
        expect(strstr(output, have) && !strstr(output, beyond), "the callers", (uint32_t)i);
    }
    cpu.x[29] = 4, lazy = 1;
    ENDS_WITH("lr @30", 0x40, 0, 0, 0, 0);
    expect(!strstr(seen, "guest_readable"), "an unaligned frame", 0x40);
    cpu.x[29] = (uint64_t)(uintptr_t)frames;
    ENDS_WITH("lr @30", 0x40, 0, 0, 0, 0);
    expect(strstr(seen, "guest_readable") != NULL, "a lazy heap", 0x40);

    // the watchers, and the count
    rt_plugin_svc = refuse;
    CALLS("", 0x1e, 0, 0, 0, 0);
    rt_trace = RT_TRACE_PLUGIN;
    CALLS("plugin(0x1e,abc0) ", 0x1e, 0, 0, 0, 0), REGS(0xf601, 0, 0x1e);
    CALLS("plugin(0x8,abc0) kernel(0x8) ", 8, 0, 0, 0, 0);
    expect(!output[0], "no line without the trace", 8);
    rt_trace = RT_TRACE_SVC;
    CALLS("kernel(0x8) ", 8, 1, 2, 3, 4);
    expect(!strcmp(output, "svc 0x8 at @abc0 x0=0x1 x1=0x2 x2=0x3 x3=0x4"), "the trace", 8);
    rt_trace = 0;
    cpu.thread = thread;
    CALLS("kernel(0xb) ", 0xb, 0, 0, 0, 0), expect(!thread[1] && !depth_inside, "no count", 0xb);
    kern_host_track = 1, thread[0] = 0;
    CALLS("kernel(0x8) ", 8, 0, 0, 0, 0), expect(!thread[1] && depth_inside == 1, "the count", 8);
    CALLS("kernel(0xb) left(1) ", 0xb, 0, 0, 0, 0), expect(!thread[1], "the count", 0xb);
    thread[1] = 2;
    CALLS("kernel(0xb) ", 0xb, 0, 0, 0, 0), expect(thread[1] == 2 && depth_inside == 3, "the count within a host call", 0xb);
    cpu.thread = NULL;
    CALLS("kernel(0x8) ", 8, 0, 0, 0, 0), expect(thread[1] == 2, "a thread of the host", 8);
    RtStats before = rt_stats();
    run(8, 0, 0, 0, 0);
    expect(rt_stats().svcs == before.svcs + 1 && before.threads == 77 && before.host_calls == 88, "the statistics", 0);
    printf("svc: %d failed\n", failed);
    return failed != 0;
}
