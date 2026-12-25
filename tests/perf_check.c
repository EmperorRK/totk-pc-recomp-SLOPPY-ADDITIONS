// Frame timing, the overlay's numbers and the flight recorder over a made-up run with an emulated clock. Built by
// tests/perf_check.py with the runtime files under test; OLD builds it with a runtime from before perf_frame.h, so the
// two can be compared line by line. Prints every log line and what the overlay would show.
//   perf_check <seed> <folder for the flight recorder> [crash]
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#endif

#include "cfg.h"
#include "flight.h"
#include "gfx.h"
#include "host.h"
#include "input.h"
#include "perfmon.h"
#include "platform/platform.h"
#include "prof.h"
#include "sysinfo.h"
#include "vk_exec.h"

static uint64_t now = 5000000000ull;
static uint32_t me = 1;
static uint32_t rnd = 1;
static const char *folder;
static int trace_gfx;

static uint32_t step(void) { return rnd = rnd * 1664525u + 1013904223u, rnd >> 16; }
static uint32_t pick(uint32_t n) {
    uint32_t high = step();
    return (high << 16 | step()) % n;
}

// A save is written in real time while the clock here is emulated, so each present waits for the saves begun: flight.c is
// built with these in place of the platform's (and without its rest)
static volatile int saves_begun, saves_done;
void seen_event_set(PlatEvent *e) { saves_begun++, plat_event_set(e); }
int seen_spawn(PlatThreadFn fn, void *arg, const char *name, size_t stack) {
#ifdef OLD
    saves_begun++;
#endif
    return plat_thread_spawn(fn, arg, name, stack);
}
void no_rest(uint32_t ms) { (void)ms; }

// ---- what the files under test call
unsigned rt_trace;
VkExecFrame vk_exec_frame;
uint64_t kern_now_ns(void) { return now; }
void kern_sched_report(uint64_t frame) { (void)frame; }
void kern_core_diag_frame(uint64_t frame, uint64_t d) { (void)frame, (void)d; }
void kern_chain_cpu(uint64_t *a, uint64_t *b) { *a = 7000000 + pick(1000), *b = 9000000; }
int64_t frame_step_world_us(void) { return (int64_t)(now / 1000) - 8000000; }
void bench_frame(uint64_t f, uint64_t t, uint64_t d, const uint64_t *w) {
    if (f % 97 == 0) printf("bench %llu %llu %llu %llu\n", (unsigned long long)f, (unsigned long long)t, (unsigned long long)d, (unsigned long long)w[PERF_PIPE]);
}
void problem_report_frame(uint64_t f, uint64_t t, uint64_t d, const uint64_t *w) {
    if (f % 89 == 0) printf("report %llu %llu %llu %llu\n", (unsigned long long)f, (unsigned long long)t, (unsigned long long)d, (unsigned long long)w[PERF_XLATE]);
}
static uint64_t shaders;
void gfx_shader_counts(uint64_t *keys, uint64_t *done) { *keys = 4000, *done = shaders; }
int input_flight_key(void) { return now / 1000000000 == 50; }
void vk_thumbs_enable(int n) { printf("thumbs %d\n", n); }
int vk_thumbs_read(uint64_t frame, uint8_t *px) {
    if (frame % 40) return 0;   // a few pictures are enough
    for (int i = 0; i < 4 * FLIGHT_THUMB_W * FLIGHT_THUMB_H; i++) px[i] = (uint8_t)((i / 4 % FLIGHT_THUMB_W) * (i % 4 + 1) + i / 5000 + frame);
    return 1;
}
void sysinfo_cpu_name(char *out, size_t n) { snprintf(out, n, "cpu"); }
const char *cfg_get(const char *k) {
    static char at[] = "1500,x";
    if (!strcmp(k, "TOTK_FLIGHT_DIR")) return folder;
    if (!strcmp(k, "TOTK_FLIGHT_AT")) return at;
    if (!strcmp(k, "TOTK_AB")) return "7.5";
    if (!strcmp(k, "TOTK_AB_ORDER")) return rnd & 1 ? "baab" : NULL;
    if (!strcmp(k, "TOTK_ONE_PER_CORE")) return "ab";
    if (!strcmp(k, "TOTK_FLIGHT_FRAMES")) return "256";
    return NULL;
}
const char *cfg_value(const char *k) { return !strcmp(k, "TOTK_FLIGHT") ? "1" : ""; }
int cfg_int(const char *k) { (void)k; return 100; }
void rt_log(const char *fmt, ...) {
    char line[4096];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (strncmp(line, "flight: dump", 12)) printf("%s\n", line);
    else saves_done++;
    fflush(stdout);
}
uint64_t plat_now_ns(void) { return now; }
uint32_t plat_thread_id(void) { return me; }
int plat_thread_perf_core(void) { return 1; }
int plat_cpu_cores(uint64_t *all, uint64_t *one) { return *all = 0xffff, *one = 0x5555, 8; }
int plat_process_affinity(uint64_t mask) { printf("affinity %llx\n", (unsigned long long)mask); return 1; }
void plat_process_memory(uint64_t *a, uint64_t *b) { *a = 3000ull << 20, *b = 5000ull << 20; }
int prof_sampler_start(void) { return 0; }
void prof_sampler_write(void) {}
void prof_sampler_frame(uint64_t f, uint64_t t, uint64_t d) { (void)f, (void)t, (void)d; }
// perfmon.c's machine side: never started here (mode 1), but it must link
PlatLoad *plat_load_open(const uint8_t *l, int b) { (void)l, (void)b; return NULL; }
void plat_load_close(PlatLoad *l) { (void)l; }
void plat_cpu_load(PlatLoad *l, float *a, float *b, float *c) { (void)l; *a = *b = *c = -1; }
void plat_gpu_load(PlatLoad *l, float *a, float *b) { (void)l; *a = *b = -1; }
void plat_mem_info(float *a, float *b, float *c) { *a = *b = *c = -1; }

static void gpu_stats(PerfGpu *g) {
    *g = (PerfGpu){.have_gpu = pick(4) != 0, .have_vram = 1, .vram_exact = (int)pick(2), .gpu_ns = 60ull * (4000000 + pick(14000000)),
                   .gpu_parts = 300 + pick(50), .gpu_missed = pick(3), .vram_used = 6ull << 30, .vram_budget = 11ull << 30,
                   .have_idle = 1, .idle_ns = 90000000 + pick(1000), .starved_ns = 40000000, .queued_ns = 7000000, .idle_gaps = pick(200), .max_gap_ns = 1234567};
}

static void wait_for(int kind, uint64_t ns) {
    uint64_t t0 = perf_begin();
    now += ns;
    perf_end(kind, t0);
    if (kind == PERF_FENCE) perf_gpu_wait(t0);
}

static void overlay(const char *when) {
    PerfStats s;
    perfmon_snapshot(&s);
    printf("overlay %s: %.3f fps %.3f ms max %.3f low %.2f %.2f; %.3f %.3f %.3f %.3f %.3f %.3f; plot %.3f %.3f\n", when, s.fps,
           s.frame_ms_avg, s.frame_ms_max, s.low1_fps, s.low01_fps, s.replay_ms, s.gpu_ms, s.pipe_wait_ms, s.xlate_ms, s.tex_ms,
           s.tex_uploads, s.frame_ms[0], s.frame_ms[PERF_HISTORY - 1]);
}

#ifndef OLD
static const char *crash_folder_said;
#ifdef _WIN32
// As in a crash of the game: from the exception handler, while another thread sits in the heap. Anything that allocates in
// there would wait for that thread, and the test for its time limit.
static HANDLE heap_held, heap_free;
static DWORD WINAPI hold_heap(void *unused) {
    (void)unused;
    HeapLock(GetProcessHeap());
    SetEvent(heap_held);
    WaitForSingleObject(heap_free, INFINITE);
    HeapUnlock(GetProcessHeap());
    return 0;
}
static LONG CALLBACK on_crash(EXCEPTION_POINTERS *x) {
    if (x->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    crash_folder_said = flight_crash();
    return EXCEPTION_CONTINUE_EXECUTION;
}
static void crash(void) {
    heap_held = CreateEventW(NULL, 1, 0, NULL), heap_free = CreateEventW(NULL, 1, 0, NULL);
    AddVectoredExceptionHandler(1, on_crash);
    HANDLE t = CreateThread(NULL, 0, hold_heap, NULL, 0, NULL);
    WaitForSingleObject(heap_held, INFINITE);
    RaiseException(EXCEPTION_ACCESS_VIOLATION, 0, 0, NULL);
    SetEvent(heap_free);
    WaitForSingleObject(t, INFINITE);
}
#else
static void crash(void) { crash_folder_said = flight_crash(); }
#endif
#endif

int main(int argc, char **argv) {
    rnd = (uint32_t)atoi(argv[1]), folder = argv[2];
    trace_gfx = rnd % 3 == 0;
    rt_trace = RT_TRACE_PERF | (trace_gfx ? RT_TRACE_GFX : 0);
    perf_gpu_stats = gpu_stats;
    prof_start();
    perfmon_mode(1);
    perf_core_thread(PCORE_RENDER), perf_core_thread(PCORE_RENDER), perf_core_thread(PCORE_PRESENT);
    me = 2, perf_replay_thread();
    me = 1;
    for (uint64_t frame = 1; frame <= 6000; frame++) {
        uint32_t kind = pick(1000);
        for (uint32_t i = pick(6); i; i--) wait_for((int)pick(PERF_N), pick(1500000));
        now += 6000000;   // under 120 frames a second: the old overlay looked at the last 120 frames only
        me = 2;           // the replay thread
        uint64_t t0 = perf_begin();
        wait_for(PERF_FENCE, pick(900000)), now += pick(3000000);
        perf_replay(t0);
        me = 3, wait_for(PERF_FENCE, pick(100000));   // another thread: only its fence waits count
        me = 1;
        for (uint32_t i = pick(9); i; i--) perf_count((int)pick(PERF_CNT_N));
        shaders += pick(50) == 0;
        if (kind < 6) wait_for(PERF_PIPE, 30000000 + pick(120000000));
        vk_exec_frame.draws += 900 + pick(99), vk_exec_frame.draws_seen += 1000 + pick(99), vk_exec_frame.passes += pick(60);
        vk_exec_frame.dispatches += pick(9), vk_exec_frame.submits += 5, vk_exec_frame.clears += 3, vk_exec_frame.copies += pick(4);
        perf_gpu_busy(3000000 + pick(4000000));
        perf_present(frame);
        if (trace_gfx) memset(&vk_exec_frame, 0, sizeof vk_exec_frame);
        if (frame % 53 == 0) overlay("now");
        while (saves_done < saves_begun) plat_sleep_ms(1);
        if (frame % 256 == 0) plat_sleep_ms(1);   // the writer's last step after its log line
    }
#ifndef OLD
    if (argc > 3) {
        crash();
        const char *f = crash_folder_said;
        printf("crash %s, again %s\n", f ? "written" : "NOT WRITTEN", flight_crash() ? "written" : "refused");
    }
#endif
    now += 1000000000;
    overlay("after a second");
    perfmon_mode(0);
    prof_write();
    prof_write();
    return 0;
}
