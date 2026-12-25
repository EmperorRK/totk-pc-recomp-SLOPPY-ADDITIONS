// tests/prof_check.py: the profiler's counters against made-up samples ("tally"), and the profiler itself on a process
// whose threads do known things ("run").
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef TALLY
#include "prof_tally.h"

static uint64_t seed = 1;
static uint32_t rnd(uint32_t n) {
    seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17;
    return (uint32_t)(seed >> 20) % n;
}

// Prints every sample it gives, the lines the tables write and what the trail holds; the Python side counts again.
int main(void) {
    if (!tally_init(300, 60, 500)) return 1;
    for (int i = 0; i < 20000; i++) {
        uint64_t pc[PROF_DEPTH], at = 0x140001000ull + rnd(20) * rnd(20);
        uint32_t tid = 4 * (1 + rnd(5)), depth = 1 + rnd(PROF_DEPTH);
        PcCount *c = tally_pc(at, tid);
        printf("pc %llx %u %d\n", (unsigned long long)at, tid, c != NULL);
        for (uint32_t d = 0; d < depth; d++) pc[d] = 0x1000 + (i % 7 ? 0 : rnd(3)) + d;
        printf("chain %d", tally_chain(pc, depth));
        for (uint32_t d = 0; d < depth; d++) printf(" %llx", (unsigned long long)pc[d]);
        ProfSample s = {.round_ns = i, .stop_at = 2 * i, .stop_ns = 3 * i, .tid = tid, .depth = depth};
        memcpy(s.pc, pc, depth * sizeof *pc);
        trail_add(&s);
        printf("\n");
    }
    tally_write_pcs(stdout);
    tally_write_chains(stdout);
    ProfSample s;
    for (uint64_t at = 0; trail_next(&at, &s);) {
        printf("trail %llu %llu %llu %u", (unsigned long long)s.round_ns, (unsigned long long)s.stop_at, (unsigned long long)s.stop_ns, s.tid);
        for (uint32_t d = 0; d < s.depth; d++) printf(" %llx", (unsigned long long)s.pc[d]);
        printf("\n");
    }
    return 0;
}
#else
#include <windows.h>

#include "cfg.h"
#include "host.h"
#include "prof.h"

volatile uint32_t prof_main_tid, prof_render_tid, prof_replay_tid;
static volatile LONG go_on = 1;
static volatile double sink;
static uint32_t guest_tid;
static HANDLE never;

const char *cfg_get(const char *name) { return getenv(name); }
int64_t frame_step_world_us(void) { return kern_now_ns() / 1000 - 5000000; }
uint64_t kern_now_ns(void) {
    static LARGE_INTEGER hz, first;
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    if (!hz.QuadPart) QueryPerformanceFrequency(&hz), first = t;
    return 5000000000ull + (uint64_t)((double)(t.QuadPart - first.QuadPart) * 1e9 / (double)hz.QuadPart);
}
int kern_guest_tids(uint32_t *tid, int max) { return max ? tid[0] = guest_tid, 1 : 0; }
void rt_log(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    vprintf(fmt, a);
    va_end(a);
    puts("");
}

__attribute__((noinline)) void leaf_work(uint64_t ns) {
    for (uint64_t end = kern_now_ns() + ns; kern_now_ns() < end;)
        for (int i = 0; i < 20000; i++) sink = sink * 0.5 + i;
}
// Frames based on rbp, one inside the other: the size is not known when compiling
__attribute__((noinline)) void based_frame(int n, uint64_t ns) {
    volatile char *room = __builtin_alloca(n);
    room[0] = 1;
    if (n > 40) based_frame(n - 40, ns);
    else leaf_work(ns);
    room[n - 1] = 1;
}
__attribute__((noinline)) void outermost(void) { based_frame(400, 20000000); sink += 1; }
__attribute__((noinline)) void slow_work(void) { leaf_work(90000000); sink += 1; }

static DWORD WINAPI worker(void *p) { (void)p; while (go_on) outermost(); return 0; }
static DWORD WINAPI waiter(void *p) { (void)p; WaitForSingleObject(never, INFINITE); return 0; }
static DWORD WINAPI brief(void *p) { (void)p; leaf_work(600000000); return 0; }

int main(void) {
    SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);   // the times count: a build next door shall not decide
    never = CreateEventW(NULL, TRUE, FALSE, NULL);
    kern_now_ns();
    DWORD id;
    HANDLE w = CreateThread(NULL, 0, worker, NULL, 0, &id);
    prof_main_tid = id;
    CreateThread(NULL, 0, waiter, NULL, 0, &id);
    guest_tid = id;
    prof_render_tid = GetCurrentThreadId();
    printf("at leaf_work %p\nat based_frame %p\nat outermost %p\nat slow_work %p\n", (void *)leaf_work, (void *)based_frame,
           (void *)outermost, (void *)slow_work);
    printf("tid worker %u\ntid waiter %u\ntid render %u\n", prof_main_tid, guest_tid, prof_render_tid);
    if (!prof_sampler_start()) return 1;
    uint64_t last = 0;
    for (uint64_t frame = 1; frame <= 90; frame++) {
        if (frame == 20) {
            HANDLE b = CreateThread(NULL, 0, brief, NULL, 0, &id);
            printf("tid brief %lu\n", id);
            CloseHandle(b);
        }
        if (frame == 60) slow_work();
        else Sleep(15);
        uint64_t now = kern_now_ns();
        prof_sampler_frame(frame, now, last ? now - last : 0);
        last = now;
    }
    prof_sampler_write();
    prof_sampler_write();
    go_on = 0;
    WaitForSingleObject(w, 1000);
    return 0;
}
#endif
