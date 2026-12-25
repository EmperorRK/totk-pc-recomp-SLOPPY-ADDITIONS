// Threads, processors and interruption on Windows (platform.h, "threads").
#include "plat_win.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- start and end. The record belongs to the thread and to whoever holds the PlatThread; the second to let go frees
// it, so a detach may come before the thread has read it or after it has ended.
struct PlatThread {
    HANDLE handle;
    PlatThreadFn fn;
    void *arg;
    volatile int32_t holders;
};

static void let_go(PlatThread *t) {
    if (plat_dec32(&t->holders) == 0) free(t);
}

static DWORD WINAPI thread_run(void *p) {
    PlatThread *t = p;
    plat_win_stack_guarantee();
    t->fn(t->arg);
    plat_win_file_thread_end();
    plat_win_time_thread_end();
    let_go(t);
    return 0;
}

PlatThread *plat_thread_new_ex(PlatThreadFn fn, void *arg, const char *name, size_t stack) {
    PlatThread *t = malloc(sizeof *t);
    if (!t) return NULL;
    *t = (PlatThread){.fn = fn, .arg = arg, .holders = 2};
    // suspended until it has its name and its handle is stored
    t->handle = CreateThread(NULL, stack ? stack : PLAT_STACK_DEFAULT, thread_run, t,
                             STACK_SIZE_PARAM_IS_A_RESERVATION | CREATE_SUSPENDED, NULL);
    if (!t->handle) {
        free(t);
        return NULL;
    }
    wchar_t wide[64];
    if (name && MultiByteToWideChar(CP_UTF8, 0, name, -1, wide, 64)) SetThreadDescription(t->handle, wide);
    ResumeThread(t->handle);
    return t;
}

void plat_thread_detach(PlatThread *t) {
    CloseHandle(t->handle);
    let_go(t);
}

void plat_thread_join(PlatThread *t) {
    WaitForSingleObject(t->handle, INFINITE);
    plat_thread_detach(t);
}

int plat_thread_join_ns(PlatThread *t, uint64_t ns) {
    uint64_t ms = ns / 1000000u + (ns % 1000000u != 0);
    if (WaitForSingleObject(t->handle, ms < INFINITE ? (DWORD)ms : INFINITE - 1) == WAIT_TIMEOUT) return 0;
    plat_thread_detach(t);
    return 1;
}

uint32_t plat_thread_id(void) { return GetCurrentThreadId(); }
void plat_yield(void) { SwitchToThread(); }

// PLAT_PRIO_* have the values of the system's THREAD_PRIORITY_*.
void plat_thread_priority(int prio) { SetThreadPriority(GetCurrentThread(), prio); }
void plat_thread_set_priority(PlatThread *t, int prio) { SetThreadPriority(t->handle, prio); }
int plat_thread_priority_get(void) { return GetThreadPriority(GetCurrentThread()); }

// ---- processor time
uint64_t plat_thread_cpu_ns(uint32_t tid) {
    HANDLE h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, tid);
    if (!h) return 0;
    FILETIME born, gone, kernel, user;
    uint64_t steps = GetThreadTimes(h, &born, &gone, &kernel, &user) ? plat_win_u64(kernel) + plat_win_u64(user) : 0;
    CloseHandle(h);
    return steps * 100;
}

// Handles of the threads asked about, kept open: the caller asks for all of them many times a second. An open handle
// also keeps the system from giving the id to another thread. One caller thread only, so no lock.
enum { ASKED_MAX = 128 };
static struct { uint32_t tid; HANDLE handle; } asked[ASKED_MAX];

static int asked_find(uint32_t tid) {
    int i = 0;
    while (i < ASKED_MAX && asked[i].tid != tid) i++;
    return i;
}

uint64_t plat_thread_cycles(uint32_t tid) {
    if (!tid) return 0;
    int i = asked_find(tid);
    if (i == ASKED_MAX) {
        i = asked_find(0);   // a free place
        HANDLE h = i < ASKED_MAX ? OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, tid) : NULL;
        if (!h) return 0;
        asked[i].tid = tid;
        asked[i].handle = h;
    }
    ULONG64 cycles;
    return QueryThreadCycleTime(asked[i].handle, &cycles) ? cycles : 0;
}

void plat_thread_cycles_forget(uint32_t tid) {
    int i = tid ? asked_find(tid) : ASKED_MAX;
    if (i == ASKED_MAX) return;
    CloseHandle(asked[i].handle);
    asked[i].tid = 0;
}

// ---- processors
uint32_t plat_cpu_count(void) {
    DWORD n = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    return n ? n : 1;
}

// The mask of processors this process may use; 0 when the process spans processor groups (more than 64 processors).
static uint64_t allowed(void) {
    DWORD_PTR ours, machine;
    return GetProcessAffinityMask(GetCurrentProcess(), &ours, &machine) ? ours : 0;
}

uint32_t plat_cpu_usable(void) {
    uint64_t mask = allowed();
    return mask ? (uint32_t)__builtin_popcountll(mask) : plat_cpu_count();
}

uint64_t plat_thread_affinity(PlatThread *t, uint64_t mask) {
    return SetThreadAffinityMask(t ? t->handle : GetCurrentThread(), (DWORD_PTR)mask);
}

int plat_process_affinity(uint64_t mask) { return SetProcessAffinityMask(GetCurrentProcess(), (DWORD_PTR)mask) != 0; }

// One record per logical processor: its core, efficiency class and the id the thread calls take. malloc'd; NULL on failure.
static SYSTEM_CPU_SET_INFORMATION *cpu_sets(int *n) {
    ULONG size = 0;
    GetSystemCpuSetInformation(NULL, 0, &size, GetCurrentProcess(), 0);
    SYSTEM_CPU_SET_INFORMATION *sets = size ? malloc(size) : NULL;
    if (sets && !GetSystemCpuSetInformation(sets, size, &size, GetCurrentProcess(), 0)) {
        free(sets);
        sets = NULL;
    }
    // Each record states its size, which a newer system may make larger than the struct known here: packed in place.
    *n = 0;
    for (ULONG at = 0; sets && at < size;) {
        const SYSTEM_CPU_SET_INFORMATION *next = (const void *)((const char *)sets + at);
        ULONG step = next->Size;
        if (step < sizeof *sets) break;
        if (next->Type == CpuSetInformation) memmove(&sets[(*n)++], next, sizeof *sets);
        at += step;
    }
    return sets;
}

int plat_cpu_cores(uint64_t *all, uint64_t *first) {
    *first = 0;
    *all = allowed();
    int n, cores = 0;
    SYSTEM_CPU_SET_INFORMATION *sets = cpu_sets(&n);
    uint64_t seen[4] = {0};   // a core's index is that of its lowest processor, counted inside its group
    for (int i = 0; i < n; i++) {
        unsigned cpu = sets[i].CpuSet.LogicalProcessorIndex, core = sets[i].CpuSet.CoreIndex;
        if (sets[i].CpuSet.Group || cpu >= 64 || !(*all >> cpu & 1) || (seen[core / 64] >> core % 64 & 1)) continue;
        seen[core / 64] |= 1ull << core % 64;
        *first |= 1ull << cpu;
        cores++;
    }
    free(sets);
    return cores;
}

// ---- performance cores. On a CPU with two kinds of core an efficiency core runs a thread at about 60 % of the speed,
// and a frame waits for the slowest of the few threads it goes through. Those threads ask for the performance cores by
// CPU set, which steers like an affinity mask but never fails over a processor the system keeps to itself.
// Left alone: CPUs of one kind, an affinity that already leaves only one kind, and fewer than MIN_FAST_CORES fast
// cores, where the frame's threads would crowd each other while the other cores idle.
enum { MIN_FAST_CORES = 4 };
static ULONG *fast_ids;   // the CPU sets to ask for; NULL: none chosen
static ULONG fast_n;

int plat_perf_core_setup(char *why, size_t cap) {
    int n;
    SYSTEM_CPU_SET_INFORMATION *sets = cpu_sets(&n);
    ULONG *ids = n ? malloc((size_t)n * sizeof *ids) : NULL;
    if (!ids) {
        snprintf(why, cap, "no CPU set information (error %lu)", GetLastError());
        free(sets);
        return 0;
    }
    int low = 255, high = 0;
    for (int i = 0; i < n; i++) {
        int class = sets[i].CpuSet.EfficiencyClass;
        if (class < low) low = class;
        if (class > high) high = class;
    }
    uint64_t mask = allowed();   // 0: several groups, where every processor counts as allowed
    int total[2] = {0}, usable[2] = {0}, cores = 0;   // [0] efficiency, [1] performance
    uint32_t last_core = UINT32_MAX;
    for (int i = 0; i < n; i++) {
        int fast = sets[i].CpuSet.EfficiencyClass > low;
        unsigned cpu = sets[i].CpuSet.LogicalProcessorIndex;
        total[fast]++;
        if (mask && (cpu >= 64 || !(mask >> cpu & 1))) continue;
        if (fast) {
            ids[usable[1]] = sets[i].CpuSet.Id;
            uint32_t core = (uint32_t)sets[i].CpuSet.Group << 8 | sets[i].CpuSet.CoreIndex;
            cores += core != last_core;   // a core's processors stand side by side
            last_core = core;
        }
        usable[fast]++;
    }
    free(sets);
    int chosen = 0;
    if (low == high)
        snprintf(why, cap, "not a hybrid CPU (%d logical processors, one efficiency class)", n);
    else if (!usable[0] || !usable[1])
        snprintf(why, cap, "hybrid CPU, %d P-core + %d E-core logical processors; the affinity allows %d + %d, so it decides",
                 total[1], total[0], usable[1], usable[0]);
    else if (cores < MIN_FAST_CORES)
        snprintf(why, cap, "hybrid CPU, %d P-core + %d E-core logical processors on %d P-cores, fewer than %d", total[1],
                 total[0], cores, MIN_FAST_CORES);
    else {
        snprintf(why, cap, "hybrid CPU, %d P-core + %d E-core logical processors%s", total[1], total[0],
                 usable[0] + usable[1] < n ? " (affinity-limited)" : "");
        chosen = usable[1];
    }
    if (!chosen) {
        free(ids);
        return 0;
    }
    fast_n = (ULONG)chosen;
    fast_ids = ids;
    return chosen;
}

int plat_thread_perf_core(void) {
    return fast_ids ? SetThreadSelectedCpuSets(GetCurrentThread(), fast_ids, fast_n) != 0 : -1;
}

// ---- interruption: the system suspends the thread and hands out its registers.
struct PlatIntr {
    _Alignas(16) CONTEXT at;
    HANDLE thread;
};

PlatIntr *plat_intr_self(void) {
    PlatIntr *t = _aligned_malloc(sizeof *t, 16);
    if (t && !DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &t->thread,
                              THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT | THREAD_QUERY_INFORMATION,
                              FALSE, 0)) {
        _aligned_free(t);
        t = NULL;
    }
    return t;
}

void plat_intr_free(PlatIntr *t) {
    if (t) CloseHandle(t->thread);
    _aligned_free(t);
}

// SuspendThread only asks; the thread stands still for certain once its context has been read. All general registers
// are read, because those named in ContextFlags are the ones a redirection writes back.
int plat_intr_stop(PlatIntr *t, uint64_t *rip, uint64_t *rsp) {
    if (SuspendThread(t->thread) == (DWORD)-1) return 0;
    t->at.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    if (!GetThreadContext(t->thread, &t->at)) {
        ResumeThread(t->thread);
        return 0;
    }
    *rip = t->at.Rip;
    *rsp = t->at.Rsp;
    return 1;
}

int plat_intr_resume(PlatIntr *t, uint64_t to) {
    int ok = 1;
    if (to) {
        t->at.Rip = to;
        ok = SetThreadContext(t->thread, &t->at) != 0;
    }
    ResumeThread(t->thread);
    return ok;
}
