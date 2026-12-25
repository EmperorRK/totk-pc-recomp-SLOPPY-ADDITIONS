// Stress test of the platform layer's threads, interruption, fibers, jumps and clock. Usage and exit codes as
// platform_sync_test.c; tests/platform_test.py runs it, also with planted faults.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#endif

#include "platform.h"

static double secs = 1.0;
static const char *now_running = "start";
static volatile int64_t progress;
static volatile int32_t failures, stop;

#define CHECK(ok, ...) do { \
    if (!(ok) && plat_inc32(&failures) <= 20) { printf("FAIL %s: ", now_running); printf(__VA_ARGS__); puts(""); fflush(stdout); } \
} while (0)

static void watchdog(void *arg) {
    (void)arg;
    int64_t seen = -1;
    for (int still = 0;;) {
        plat_sleep_ms(500);
        int64_t p = plat_add64(&progress, 0);
        still = p == seen ? still + 1 : 0;
        seen = p;
        if (still >= 10) {
            printf("HANG %s: no progress for 5 s\n", now_running);
            fflush(stdout);
            plat_exit(3);
        }
    }
}

// What must not grow: handles (Windows), or mappings and threads (Linux).
static int open_things(void) {
#ifdef _WIN32
    DWORD n = 0;
    GetProcessHandleCount(GetCurrentProcess(), &n);
    return (int)n;
#else
    int n = 0, c;
    FILE *f = fopen("/proc/self/maps", "r");
    while (f && (c = fgetc(f)) != EOF) n += c == '\n';
    if (f) fclose(f);
    return n;
#endif
}

// ---- threads: started, joined, detached and timed out on by several threads at once
static volatile int64_t ran;
static void count_main(void *arg) {
    if (arg) plat_wait_ns(1000);
    plat_inc64(&ran);
}
static volatile int64_t begun;
static void starter(void *arg) {
    for (uint32_t k = (uint32_t)(uintptr_t)arg; !stop; k++) {
        PlatThread *t;
        switch (k % 4) {
        case 0:
            CHECK(plat_thread_spawn(count_main, (void *)(uintptr_t)(k & 4), "spawned", 64 << 10), "no thread");
            break;
        case 1:
            CHECK((t = plat_thread_new(count_main, (void *)(uintptr_t)(k & 4), NULL)) != NULL, "no thread");
            if (t) plat_thread_join(t);
            break;
        case 2:
            t = plat_thread_new_ex(count_main, (void *)(uintptr_t)(k & 4), "a name longer than fifteen", 256 << 10);
            CHECK(t != NULL, "no thread");
            if (t) while (!plat_thread_join_ns(t, 20000)) {}
            break;
        default:
            t = plat_thread_new(count_main, NULL, "late detach");
            CHECK(t != NULL, "no thread");
            if (t) plat_yield(), plat_thread_detach(t);
        }
        plat_inc64(&begun);
        plat_inc64(&progress);
    }
}
static void test_threads(void) {
    enum { N = 6 };
    for (int round = 0, before = 0; round < 2; round++) {   // the first round fills caches and pools
        PlatThread *t[N];
        stop = 0;
        for (int i = 0; i < N; i++) t[i] = plat_thread_new(starter, (void *)(uintptr_t)(i * 1001), "starter");
        int64_t enough = begun + 400;   // which a busy machine takes longer for
        for (int i = 0; i < 10 && (!i || plat_add64(&begun, 0) < enough); i++) plat_sleep_ms((uint32_t)(secs * 500));
        plat_xchg32(&stop, 1);
        for (int i = 0; i < N; i++) plat_thread_join(t[i]);
        for (int i = 0; i < 2000 && plat_add64(&ran, 0) < begun; i++) plat_sleep_ms(1);
        CHECK(ran == begun, "%lld started, %lld ran", (long long)begun, (long long)ran);
        plat_sleep_ms(50);
        int now = open_things();
        CHECK(!round || now < before + 40, "%d open handles or mappings became %d", before, now);
        before = now;
    }
}

static void slow_main(void *arg) { plat_sleep_ms((uint32_t)(uintptr_t)arg); }
static uint32_t given_id;
static void id_main(void *arg) { (void)arg; given_id = plat_thread_id(); }
static __attribute__((noinline)) int use_stack(int kib) {
    volatile char b[1024];
    for (int i = 0; i < 1024; i += 64) b[i] = (char)i;
    return kib > 1 ? use_stack(kib - 1) + b[64] : b[0];
}
static void deep_main(void *arg) { plat_xchg32((volatile int32_t *)arg, use_stack(12 << 10) != 0); }
static void prio_main(void *arg) {
    int *got = arg;
    static const int ask[] = {PLAT_PRIO_LOWEST, PLAT_PRIO_NORMAL, PLAT_PRIO_HIGHEST, PLAT_PRIO_BELOW_NORMAL, PLAT_PRIO_NORMAL};
    for (int i = 0; i < 5; i++) plat_thread_priority(ask[i]), got[i] = plat_thread_priority_get();
}
static void test_thread_rules(void) {
    PlatThread *t = plat_thread_new(slow_main, (void *)(uintptr_t)120, "slow");
    uint64_t t0 = plat_now_ns();
    CHECK(!plat_thread_join_ns(t, 0) && !plat_thread_join_ns(t, 30000000), "a running thread was joined");
    CHECK(plat_now_ns() - t0 >= 29000000, "a 30 ms join gave up after %llu ns", (unsigned long long)(plat_now_ns() - t0));
    CHECK(plat_thread_join_ns(t, UINT64_MAX), "an endless join gave up");
    CHECK(plat_now_ns() - t0 > 100000000, "joined before the thread ended");
    t = plat_thread_new(id_main, NULL, "id");
    plat_thread_join(t);
    CHECK(given_id && given_id != plat_thread_id(), "thread ids %u and %u", given_id, plat_thread_id());
    volatile int32_t deep = 0;
    t = plat_thread_new(deep_main, (void *)&deep, "deep");   // 12 of the default 16 MiB
    plat_thread_join(t);
    CHECK(deep, "the deep thread did not finish");
    int got[5];
    t = plat_thread_new(prio_main, got, "priority");
    plat_thread_join(t);
    CHECK((got[0] == PLAT_PRIO_LOWEST && got[2] == PLAT_PRIO_HIGHEST && got[3] == PLAT_PRIO_BELOW_NORMAL) ||
          (!got[0] && !got[2] && !got[3]), "priorities %d %d %d", got[0], got[2], got[3]);   // all or nothing
    CHECK(!got[1] && !got[4], "normal priority did not come back");
    uint64_t all, first;
    int cores = plat_cpu_cores(&all, &first);
    uint32_t n = plat_cpu_usable();
    printf("  %u of %u processors, %d cores: %llx %llx\n", n, plat_cpu_count(), cores, (unsigned long long)all, (unsigned long long)first);
    CHECK(n && n <= plat_cpu_count() && __builtin_popcountll(all) == (int)n && __builtin_popcountll(first) == cores &&
          (first & ~all) == 0 && (first & 1) == (all & 1), "processors %u, cores %d", n, cores);
    char why[200];
    int fast = plat_perf_core_setup(why, sizeof why);
    printf("  fast cores: %d, %s; asked: %d\n", fast, why, plat_thread_perf_core());
    uint64_t was = plat_thread_affinity(NULL, first), now = plat_thread_affinity(NULL, all);
    CHECK(was == all && now == first, "affinity was %llx, then %llx", (unsigned long long)was, (unsigned long long)now);
    uint32_t me = plat_thread_id();
    uint64_t c0 = plat_thread_cycles(me), ns0 = plat_thread_cpu_ns(me);
    // a busy machine may give us little time, so work until there was enough
    uint64_t from = plat_now_ns();
    while (plat_thread_cpu_ns(me) - ns0 < 50000000 && plat_now_ns() - from < 4000000000) {}
    uint64_t c = plat_thread_cycles(me) - c0, ns = plat_thread_cpu_ns(me) - ns0, went = plat_now_ns() - from;
    CHECK(c0 && c > 1000000 && ns >= 50000000 && ns < went + 40000000, "%.0f ms of work: %llu cycles, %llu ns", (double)went / 1e6, (unsigned long long)c, (unsigned long long)ns);
    plat_thread_cycles_forget(me);
    CHECK(plat_thread_cycles(me) > c0, "cycles after forgetting");
    CHECK(!plat_thread_cycles(0) && !plat_thread_cpu_ns(0xfffffff0u), "time of no thread");
}

// ---- interruption: a thread that counts in registers is stopped and let go all the time, and now and then sent
// through a detour that must return to the exact place with every register and flag intact.
void detour(void);
extern volatile uint64_t detour_back, detours;
volatile uint64_t detour_back __attribute__((used)), detours __attribute__((used));
#ifdef _WIN32
#define SYM(s) ".globl " s "\n.def " s "; .scl 2; .type 32; .endef\n" s ":\n"
#else
#define SYM(s) ".globl " s "\n.type " s ", @function\n" s ":\n"
#endif
__asm__(".text\n" SYM("detour")
        "leaq -128(%rsp), %rsp\n"   // the red zone on Linux
        "pushfq\n"
        "lock incq detours(%rip)\n"
        "popfq\n"
        "leaq 128(%rsp), %rsp\n"
        "jmpq *detour_back(%rip)\n"
        // uint64_t counted(uint64_t n): 8 registers step together; returns 0 when they ended equal
        SYM("counted")
        "pushq %rbx\npushq %rbp\npushq %r12\npushq %r13\npushq %r14\npushq %r15\npushq %rdi\npushq %rsi\n"
#ifdef _WIN32
        "movq %rcx, %rax\n"
#else
        "movq %rdi, %rax\n"
#endif
        "xorl %ebx, %ebx\nxorl %ebp, %ebp\nxorl %r12d, %r12d\nxorl %r13d, %r13d\nxorl %r14d, %r14d\nxorl %r15d, %r15d\nxorl %edi, %edi\nxorl %esi, %esi\n"
        ".globl counted_lo\ncounted_lo:\n"
        "1: incq %rbx\nincq %rbp\nincq %r12\nincq %r13\nincq %r14\nincq %r15\nincq %rdi\nincq %rsi\ndecq %rax\njnz 1b\n"
        ".globl counted_hi\ncounted_hi:\n"
        "movq %rbx, %rcx\n"
        "xorq %rbp, %rbx\nxorq %rcx, %r12\nxorq %rcx, %r13\nxorq %rcx, %r14\nxorq %rcx, %r15\nxorq %rcx, %rdi\nxorq %rcx, %rsi\n"
        "movq %rbx, %rax\norq %r12, %rax\norq %r13, %rax\norq %r14, %rax\norq %r15, %rax\norq %rdi, %rax\norq %rsi, %rax\n"
        "popq %rsi\npopq %rdi\npopq %r15\npopq %r14\npopq %r13\npopq %r12\npopq %rbp\npopq %rbx\nret\n");
uint64_t counted(uint64_t n);
extern const char counted_lo[], counted_hi[];
static PlatIntr *volatile victim;
static volatile int32_t victim_done;
static void victim_main(void *arg) {
    (void)arg;
    char here;
    PlatIntr *me = plat_intr_self();
    CHECK(me != NULL, "no interruption handle");
    __atomic_store_n(&victim, me, __ATOMIC_RELEASE);
    while (!stop) {
        CHECK(counted(200000) == 0, "registers changed under an interruption");
        plat_inc64(&progress);
    }
    (void)here;
    plat_xchg32(&victim_done, 1);
    while (victim) plat_sleep_ms(1);
    plat_intr_free(me);
}
static void test_interrupt(void) {
    stop = 0;
    victim_done = 0;
    PlatThread *t = plat_thread_new(victim_main, NULL, "victim");
    while (!victim) plat_yield();
    uint64_t end = plat_now_ns() + (uint64_t)(secs * 1e9), stops = 0, sent = 0, missed = 0, d0 = detours;
    while (plat_now_ns() < end || (stops <= secs * 1000 && plat_now_ns() < end + (uint64_t)(secs * 9e9))) {
        uint64_t rip = 0, rsp = 0;
        if (!plat_intr_stop(victim, &rip, &rsp)) { missed++; continue; }
        stops++;
        int64_t p = progress;
        for (int i = 0; i < 50; i++) plat_pause();
        CHECK(progress == p, "a stopped thread went on");
        CHECK(rsp && !(rsp & 7), "rsp %llx", (unsigned long long)rsp);
        // one detour at a time: the one before has to be over
        int go = rip >= (uintptr_t)counted_lo && rip < (uintptr_t)counted_hi && detours == d0 + sent;
        if (go) detour_back = rip;
        CHECK(plat_intr_resume(victim, go ? (uint64_t)(uintptr_t)detour : 0), "not resumed");
        sent += (uint64_t)go;
        if (stops % 16 == 0) plat_wait_ns(20000);
        for (int i = 0; i < 2000 && detours != d0 + sent; i++) plat_pause();
    }
    plat_xchg32(&stop, 1);
    while (!victim_done) plat_sleep_ms(1);
    CHECK(stops > secs * 1000 && sent > stops / 4, "%llu stops, %llu detours", (unsigned long long)stops, (unsigned long long)sent);
    CHECK(detours == d0 + sent, "%llu detours sent, %llu taken", (unsigned long long)sent, (unsigned long long)(detours - d0));
    CHECK(missed < stops, "%llu of %llu stops missed", (unsigned long long)missed, (unsigned long long)stops);
    victim = NULL;
    plat_thread_join(t);
}

// ---- fibers that wander between threads, each keeping its own registers, stack and rounding mode
enum { FIBERS = 24, HOPPERS = 6 };
typedef struct { PlatFiber *f; volatile int32_t busy; PlatFiber *back; int id; uint32_t ran_on; volatile int32_t moved; } Hop;
static Hop hop[FIBERS];
static __thread Hop *leaving;
static __attribute__((noinline)) Hop **leaving_slot(void) { __asm__ volatile(""); return &leaving; }
static void hop_main(void *arg) {
    Hop *h = arg;
    uint32_t round = (uint32_t)(h->id % 4) << 13;
    plat_fp_set((plat_fp_get() & ~PLAT_FP_RC_MASK) | round);
    volatile _Alignas(16) uint64_t mark[64];   // aligned as the calling convention promises
    uintptr_t where = (uintptr_t)mark;
    __asm__ volatile("" : "+r"(where));   // the compiler takes the alignment for granted and would drop the check
    CHECK((where & 15) == 0, "a fiber's stack is misaligned");
    for (int i = 0; i < 64; i++) mark[i] = (uint64_t)h->id * 1000 + (uint64_t)i;
    for (;;) {
        double a = h->id + 0.5, b = a * 3;   // kept in registers across the switch
        uint32_t id = plat_thread_id();
        if (h->ran_on && h->ran_on != id) h->moved = 1;
        h->ran_on = id;
        plat_fiber_switch(h->back);
        CHECK(b == a * 3 && a == h->id + 0.5, "registers lost over a fiber switch");
        CHECK((plat_fp_get() & PLAT_FP_RC_MASK) == round, "fiber %d lost its rounding mode", h->id);
        for (int i = 0; i < 64; i++) CHECK(mark[i] == (uint64_t)h->id * 1000 + (uint64_t)i, "fiber stack changed");
    }
}
static void hopper(void *arg) {
    uint32_t s = 0x9e3779b9u * ((uint32_t)(uintptr_t)arg + 1);
    PlatFiber *me = plat_fiber_self();
    CHECK(me != NULL, "a thread cannot become a fiber");
    uint32_t mode = plat_fp_get() & PLAT_FP_RC_MASK;
    while (!stop) {
        s ^= s << 13, s ^= s >> 17, s ^= s << 5;
        Hop *h = &hop[s % FIBERS];
        if (plat_xchg32(&h->busy, 1)) continue;
        h->back = me;
        plat_fiber_switch(h->f);
        CHECK((plat_fp_get() & PLAT_FP_RC_MASK) == mode, "the thread lost its rounding mode");
        plat_xchg32(&h->busy, 0);
        plat_inc64(&progress);
    }
    plat_fiber_unself();
}
static int fibers_moved(void) {
    int moved = 0;
    for (int i = 0; i < FIBERS; i++) moved += hop[i].moved;
    return moved;
}
static void test_fibers(void) {
    (void)leaving_slot;
    PlatThread *t[HOPPERS];
    int before = 0;
    for (int round = 0; round < 2; round++) {
        stop = 0;
        for (int i = 0; i < FIBERS; i++) {
            hop[i] = (Hop){.id = i};
            hop[i].f = plat_fiber_new(4 << 20, hop_main, &hop[i]);
            CHECK(hop[i].f != NULL, "no fiber");
        }
        for (int i = 0; i < HOPPERS; i++) t[i] = plat_thread_new(hopper, (void *)(uintptr_t)i, "hopper");
        // on a busy machine one thread may do all the work for a while
        for (int i = 0; i < 20 && (!i || fibers_moved() <= FIBERS / 2); i++) plat_sleep_ms((uint32_t)(secs * 500));
        plat_xchg32(&stop, 1);
        for (int i = 0; i < HOPPERS; i++) plat_thread_join(t[i]);
        int moved = fibers_moved();
        for (int i = 0; i < FIBERS; i++) plat_fiber_free(hop[i].f);
        CHECK(moved > FIBERS / 2, "only %d of %d fibers moved between threads", moved, FIBERS);
        int now = open_things();
        CHECK(!round || now < before + 20, "%d open handles or mappings became %d", before, now);
        before = now;
    }
}

// ---- jumps out of nested frames, with the kept registers and the control state
static __attribute__((noinline)) void jump_from(PlatJmp *j, int depth) {
    volatile double junk[8];
    for (int i = 0; i < 8; i++) junk[i] = depth * 1.5 + i;
    if (depth) { jump_from(j, depth - 1); junk[0] += junk[1]; return; }
    plat_fp_set(plat_fp_get() | PLAT_FP_RC_MASK);
    __asm__ volatile("" ::: "rbx", "r12", "r13", "r14", "r15", "xmm6", "xmm7", "xmm8", "xmm9", "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15");
    double w[10];
    for (int i = 0; i < 10; i++) w[i] = junk[i & 7] * i;
    __asm__ volatile("movups %0, %%xmm6\nmovups %0, %%xmm9\nmovups %0, %%xmm15\nmovq $-1, %%rbx\nmovq $-1, %%r12\nmovq $-1, %%r15"
                     :: "m"(w) : "rbx", "r12", "r15", "xmm6", "xmm9", "xmm15");
    plat_jmp_go(j);
}
static __attribute__((noinline)) uint64_t jump_once(uint64_t seed) {
    PlatJmp j;
    uint32_t mode = plat_fp_get();
    volatile int times = 0;
    if (!plat_jmp_save(&j)) { times++; jump_from(&j, (int)(seed % 9)); }
    CHECK(times == 1, "came back %d times", times);
    CHECK(plat_fp_get() == mode, "the control state changed over a jump");
    plat_fp_set(mode);
    return seed;
}
static __attribute__((noinline)) void jump_many(uint64_t n) {
    double d[8];
    uint64_t v[5];
    for (int i = 0; i < 8; i++) d[i] = (double)n + i * 0.25;
    for (int i = 0; i < 5; i++) v[i] = n * 7 + (uint64_t)i;
    double d0 = d[0], d1 = d[1], d2 = d[2], d3 = d[3], d4 = d[4], d5 = d[5], d6 = d[6], d7 = d[7];
    uint64_t a = v[0], b = v[1], c = v[2], e = v[3], f = v[4];
    __asm__ volatile("" : "+x"(d0), "+x"(d1), "+x"(d2), "+x"(d3), "+x"(d4), "+x"(d5), "+x"(d6), "+x"(d7));
    __asm__ volatile("" : "+r"(a), "+r"(b), "+r"(c), "+r"(e), "+r"(f));
    CHECK(jump_once(n) == n, "result");
    CHECK(d0 == d[0] && d1 == d[1] && d2 == d[2] && d3 == d[3] && d4 == d[4] && d5 == d[5] && d6 == d[6] && d7 == d[7] &&
          a == v[0] && b == v[1] && c == v[2] && e == v[3] && f == v[4], "kept registers changed over a jump");
}
static void test_jumps(void) {
    for (uint64_t n = 0, end = plat_now_ns() + (uint64_t)(secs * 2e8); plat_now_ns() < end; n++) jump_many(n), plat_inc64(&progress);
}

// ---- the clock never goes back between threads, and sleeps are never short
static volatile int64_t latest;
static void clock_main(void *arg) {
    (void)arg;
    while (!stop) {
        int64_t before = plat_add64(&latest, 0), now = (int64_t)plat_now_ns();
        CHECK(now >= before, "the clock went back %lld ns", (long long)(before - now));
        for (int64_t l = before; l < now;) {
            int64_t was = plat_cas64(&latest, now, l);
            if (was == l) break;
            l = was;
        }
        plat_inc64(&progress);
    }
}
static int by_size(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}
static void test_clock(void) {
    PlatThread *t[6];
    stop = 0;
    for (int i = 0; i < 6; i++) t[i] = plat_thread_new(clock_main, NULL, "clock");
    plat_sleep_ms((uint32_t)(secs * 500));
    plat_xchg32(&stop, 1);
    for (int i = 0; i < 6; i++) plat_thread_join(t[i]);
    double by_counter = 0, by_ns = 0, by_wall = 0;
    // on a busy machine the thread may be stopped between two of the readings, but not every time
    for (int i = 0; i < 10 && (!i || fabs(by_counter - by_ns) >= 0.002 || fabs(by_wall - by_ns) >= 0.05); i++) {
        uint64_t a = plat_counter(), a_ns = plat_now_ns(), w = plat_unix_time_ns();
        plat_sleep_ms(200);
        by_counter = (double)(plat_counter() - a) / (double)plat_counter_hz(), by_ns = (double)(plat_now_ns() - a_ns) / 1e9;
        by_wall = (double)(plat_unix_time_ns() - w) / 1e9;
    }
    CHECK(fabs(by_counter - by_ns) < 0.002 && fabs(by_wall - by_ns) < 0.05 && by_ns > 0.199, "200 ms: %.4f %.4f %.4f", by_counter, by_ns, by_wall);
    uint64_t t0 = plat_now_ns();
    CHECK(plat_deadline_ns(UINT64_MAX) == UINT64_MAX && plat_deadline_ns(1000) >= t0, "deadlines");
    struct tm g, l;
    CHECK(plat_gmtime(951782400, &g) && g.tm_year == 100 && g.tm_mon == 1 && g.tm_mday == 29 && !g.tm_hour, "29 February 2000");
    CHECK(!plat_gmtime(-86401, &g), "a time before 1970");
    CHECK(plat_gmtime(32535215999, &g) && g.tm_year == 1100, "the end of the year 3000");
    CHECK(!plat_gmtime(INT64_MAX, &g) && !plat_localtime(INT64_MAX, &l), "the end of time");
    CHECK(plat_localtime(1766620800, &l) && plat_gmtime(1766620800, &g), "a time of 2025");
    int64_t minutes = (l.tm_yday - g.tm_yday) * 1440 + (l.tm_hour - g.tm_hour) * 60 + l.tm_min - g.tm_min;
    CHECK(minutes * 60 + plat_tz_west() == (l.tm_isdst > 0 ? 3600 : 0), "zone: %lld minutes, west %ld", (long long)minutes, plat_tz_west());
}
static void test_sleep(void) {
    static const uint64_t len[] = {1, 50, 20000, 99999, 350000, 1000000, 2777777, 8333333, 16666667};
    for (int kind = 0; kind < 2; kind++)
        for (size_t i = 0; i < sizeof len / sizeof *len; i++) {
            enum { N = 41 };
            uint64_t late[N];
            for (int k = 0; k < N; k++) {
                uint64_t t0 = plat_now_ns();
                (kind ? plat_sleep_ns : plat_wait_ns)(len[i]);
                uint64_t d = plat_now_ns() - t0;
                CHECK(d >= len[i], "%s(%llu) ended after %llu", kind ? "plat_sleep_ns" : "plat_wait_ns", (unsigned long long)len[i], (unsigned long long)d);
                late[k] = d - len[i];
                plat_inc64(&progress);
            }
            qsort(late, N, sizeof *late, by_size);
            printf("  %s %9llu ns: late by %7.1f us (median), %7.1f (90 %%), %7.1f (most)\n", kind ? "sleep" : "wait ",
                   (unsigned long long)len[i], (double)late[N / 2] / 1e3, (double)late[N * 9 / 10] / 1e3, (double)late[N - 1] / 1e3);
            // Lateness says as much about the machine's other work as about the layer: a limit only when asked for one.
            if (getenv("PLATFORM_TEST_QUIET")) CHECK(late[N / 2] < (kind ? 200000 : 2 * PLAT_WAIT_LATE_NS), "%llu ns: median %llu late", (unsigned long long)len[i], (unsigned long long)late[N / 2]);
        }
}

int main(int argc, char **argv) {
    static const struct { const char *name; void (*fn)(void); } tests[] = {
        {"threads", test_threads}, {"rules", test_thread_rules}, {"interrupt", test_interrupt}, {"fibers", test_fibers},
        {"jumps", test_jumps}, {"clock", test_clock}, {"sleep", test_sleep}};
    if (argc > 1) secs = atof(argv[1]);
    plat_timer_1ms();
    plat_thread_spawn(watchdog, NULL, "watchdog", 0);
    for (size_t i = 0; i < sizeof tests / sizeof *tests; i++) {
        if (argc > 2 && strcmp(argv[2], tests[i].name)) continue;
        now_running = tests[i].name;
        int before = failures;
        uint64_t t0 = plat_now_ns();
        tests[i].fn();
        printf("%-10s %s  %.2f s\n", tests[i].name, failures == before ? "ok" : "FAILED", (double)(plat_now_ns() - t0) / 1e9);
        fflush(stdout);
    }
    return failures ? 1 : 0;
}
