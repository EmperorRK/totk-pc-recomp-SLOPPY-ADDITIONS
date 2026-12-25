// The sampling profiler: TOTK_PROFILE=<path> writes where every thread spent its time, tools/prof_report.py reads it.
//
// About once a millisecond (a round) a thread of our own stops every other thread for a moment, reads where it is and
// lets it go on. A stopped thread may hold any lock, so until it runs again the profiler only calls the kernel and copies
// memory: nothing that allocates, locks or runs game code. Counting and unwinding happen afterwards, on copies.
//
// Which samples:
//   TOTK_PROFILE_FRAMES=<lo>-<hi>    only while the frames lo to hi-1 are the last presented one
//   TOTK_PROFILE_FRAMES=w<lo>-<hi>   only while the world clock is between these seconds
//   TOTK_PROFILE_RENDER=1, TOTK_PROFILE_MAIN=1   only the render thread, only the game's main thread; both with chains
//   TOTK_PROFILE_CHAINS=1            call chains of every thread: each sample copies a stack, so for short windows
//   TOTK_PROFILE_SLOW=<ms>           also one file per slow frame, see below
//
// The file is text, one fact a line. Every sample of `samples` is in one `rip` line or in `dropped`, and in one `thread`
// line; with chains also in one `stack` line, in `chainless` or in `stacks_dropped`.
//   totk-prof 1 / base <hex, where totk.exe is loaded> / period_us 1000 / samples N / dropped N (no room for the address)
//   ticks N (rounds) / window_ns N / window_tsc N (the same time in rdtsc units) / window_frames N
//   chainless N (the stack could not be copied)
//   thread <tid> <samples> <of them inside totk.exe>
//   tinfo <tid> <main|render|replay|guest|host> <samples right after a syscall instruction: blocked or in the kernel>
//         <cycle count at its first round> <the same plus the cycles it ran in the window>
//   module <base> <size> <path>
//   rip <hex> <count> <tid>
//   stack <count> <address> <caller> ...
//   stacks_dropped N (no room for the chain)
//
// A slow frame, one presented at least TOTK_PROFILE_SLOW ms after the one before, gets <path>.f<frame>: the samples of
// that interval and of the 20 ms before it, at most 64 files a run. Besides the head and the modules it holds
//   stack 1 <address> ...                          a sample
//   tstack <tid> <ms into the window> <address> ...            the same sample with its thread and time
//   tstall <tid> <ms into the window> <ms> <address> ...       a thread that took over 2 ms to stop: it was in a long
//                                                              kernel call
// To afford chains of every thread all the time, a thread that used no cycle since its last sample is not stopped (its
// last chain counts again) and one outside totk.exe, most often waiting, has less of its stack copied.
#include <windows.h>
#include <intrin.h>
#include <psapi.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tlhelp32.h>

#include "cfg.h"
#include "host.h"
#include "prof.h"
#include "prof_tally.h"

#define PC_ROOM (1u << 18)
#define CHAIN_ROOM (1u << 16)
#define TRAIL_WORDS (1u << 20)        // about half a second of every thread
#define SLOTS 4096                    // threads of the whole run, the ended ones too
#define STACK_COPY (64u << 10)
#define STACK_COPY_WAITING (8u << 10)
#define STACK_ZEROS (64u << 10)       // behind the copy: a frame that ends past it reads a caller of 0, the chain's end
#define LEAD_NS 20000000ull           // of a slow frame's file, before the frame
#define STALL_NS 2000000ull
#define SLOW_FILES 64
#define ROUNDS_PER_LISTING 64

typedef struct {
    uint32_t tid;
    HANDLE h;                      // NULL once the thread has ended
    int listed, guest;
    uint64_t n, in_exe, kernel;    // samples
    int in_window;                 // had a round in a window; cycles0 is known
    uint64_t cycles0, cycles, mark;   // at its first round, run in closed spans, at the open span's start (0: none yet)
    uint64_t cycles_then;          // TOTK_PROFILE_SLOW: at the last sample, and that sample's chain
    uint32_t depth;
    uint64_t pc[PROF_DEPTH];
} Slot;

static struct {
    const char *path;
    int only_render, only_main, chains;
    uint64_t slow_ns;
    uint64_t frame_lo, frame_hi;   // hi 0: no such window
    int64_t world_lo, world_hi;    // us
    uintptr_t exe, exe_end;
} opt;

static HANDLE sampler;
static atomic_int stopping, written;
static _Atomic uint64_t shown;     // the last presented frame

// The sampler's own; prof_sampler_write reads it after the sampler has ended
static Slot *slots;
static int n_slots;
static uint64_t samples, dropped, chainless, chains_dropped;
static struct { int open; uint64_t rounds, ns, tsc, frames, ns0, tsc0, frame0; } window;
static uint8_t *stack_copy;

// The render thread fills it while `asked` is 0; the sampler writes the file and sets it back.
static struct { atomic_int asked; uint64_t from, to, frame; } slow;

static unsigned long long ull(uint64_t v) { return v; }

// ---- the threads
static Slot *slot_of(uint32_t tid) {
    Slot *unused = NULL;
    for (Slot *s = slots; s < slots + n_slots; s++) {
        if (s->tid == tid) return s;
        if (!s->h && !s->n) unused = s;   // ended without a sample: nothing to report
    }
    if (!unused && n_slots < SLOTS) unused = &slots[n_slots++];
    if (unused) *unused = (Slot){.tid = tid};
    return unused;
}

static uint64_t cycles_of(const Slot *s) {
    ULONG64 c = 0;
    return QueryThreadCycleTime(s->h, &c) ? c : 0;
}

static void span_end(Slot *s) {
    if (!s->mark) return;
    uint64_t c = cycles_of(s);
    if (c > s->mark) s->cycles += c - s->mark;
    s->mark = 0;
}

static void slot_close(Slot *s) {
    span_end(s);   // an ended thread still tells its cycles until its last handle is closed
    CloseHandle(s->h);
    s->h = NULL, s->depth = 0;
}

// Notes a thread of this process that lives now; h: a handle of ours to it, kept or closed here.
static void thread_seen(uint32_t tid, HANDLE h, uint32_t self) {
    Slot *s = tid && tid != self ? slot_of(tid) : NULL;
    if (s) s->listed = 1;
    if (s && !s->h) s->h = h;
    else if (h) CloseHandle(h);
}

#define ACCESS (THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION)

// ntdll's walk over the threads of one process takes microseconds. The documented way below lists every thread of the
// PC, which took 90 ms with 12000 of them, all without a sample.
static int walk_own(uint32_t self) {
    typedef LONG(NTAPI * NextThread)(HANDLE process, HANDLE after, ACCESS_MASK access, ULONG attributes, ULONG flags, HANDLE *next);
    static NextThread next_thread;
    if (!next_thread) next_thread = (NextThread)(void (*)(void))GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtGetNextThread");
    if (!next_thread) return 0;
    HANDLE at = NULL, next;
    int n = 0;
    for (; next_thread(GetCurrentProcess(), at, ACCESS, 0, 0, &next) >= 0; n++) {
        if (at) thread_seen(GetThreadId(at), at, self);   // the walk needs the handle until it has the next one
        at = next;
    }
    if (at) thread_seen(GetThreadId(at), at, self);
    return n;
}

static int walk_all(uint32_t self) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    DWORD pid = GetCurrentProcessId();
    THREADENTRY32 e = {.dwSize = sizeof e};
    for (BOOL more = Thread32First(snap, &e); more; more = Thread32Next(snap, &e))
        if (e.th32OwnerProcessID == pid) thread_seen(e.th32ThreadID, OpenThread(ACCESS, FALSE, e.th32ThreadID), self);
    CloseHandle(snap);
    return 1;
}

static void list_threads(uint32_t self) {
    for (Slot *s = slots; s < slots + n_slots; s++) {
        DWORD code;
        // Windows gives a free id to the next thread, so a listed id alone does not say that the thread is still ours
        if (s->h && GetExitCodeThread(s->h, &code) && code != STILL_ACTIVE) slot_close(s);
        s->listed = 0;
    }
    if (!walk_own(self) && !walk_all(self)) return;
    static uint32_t guest[512];
    int n = kern_guest_tids(guest, 512);
    for (Slot *s = slots; s < slots + n_slots; s++) {
        if (s->h && !s->listed) slot_close(s);
        for (int i = 0; s->h && !s->guest && i < n; i++) s->guest = guest[i] == s->tid;
    }
}

// ---- the window
static int wanted_now(void) {
    if (opt.world_hi) {
        int64_t w = frame_step_world_us();   // -1 before the world clock starts
        return w >= opt.world_lo && w < opt.world_hi;
    }
    uint64_t f = shown;
    return !opt.frame_hi || (f >= opt.frame_lo && f < opt.frame_hi);
}

static void window_open(void) {
    if (window.open) return;
    window.open = 1;
    window.ns0 = kern_now_ns(), window.tsc0 = __rdtsc(), window.frame0 = shown;
}

static void window_close(void) {
    if (!window.open) return;
    window.open = 0;
    window.ns += kern_now_ns() - window.ns0, window.tsc += __rdtsc() - window.tsc0, window.frames += shown - window.frame0;
    for (Slot *s = slots; s < slots + n_slots; s++)
        if (s->h) span_end(s);
}

// ---- one sample
// The two bytes before the address are `syscall`: the thread is blocked or in the kernel and goes on here afterwards.
// ReadProcessMemory because the page can be gone by now.
static int after_syscall(uint64_t pc) {
    uint8_t op[2];
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), (void *)(uintptr_t)(pc - 2), op, sizeof op, &got) && got == sizeof op &&
           op[0] == 0x0f && op[1] == 0x05;
}

// Copies the stopped thread's stack from its stack pointer up; returns the bytes. The page is asked for first: between
// growing the stack and touching it the pointer lies in the guard page.
static size_t copy_stack(uint64_t sp, size_t most) {
    MEMORY_BASIC_INFORMATION page;
    if (!VirtualQuery((void *)(uintptr_t)sp, &page, sizeof page)) return 0;
    if (page.State != MEM_COMMIT || page.Protect & (PAGE_GUARD | PAGE_NOACCESS)) return 0;
    size_t n = (uintptr_t)page.BaseAddress + page.RegionSize - sp;
    if (n > most) n = most;
    memcpy(stack_copy, (void *)(uintptr_t)sp, n);
    return n;
}

// The call chain of a stack copy of n bytes. The unwinder follows Rsp and the registers a frame is based on, and the
// values it restores from the copy are addresses of the real stack: each step moves them over to the copy, so it never
// looks at the real one, whose thread runs again.
static uint32_t unwind(CONTEXT *c, size_t n, uint64_t *pc) {
    uint64_t real = c->Rsp, copy = (uintptr_t)stack_copy;
    DWORD64 *regs[] = {&c->Rsp, &c->Rbp, &c->Rbx, &c->Rsi, &c->Rdi, &c->R12, &c->R13, &c->R14, &c->R15};
    uint32_t depth = 0;
    while (depth < PROF_DEPTH && c->Rip) {
        for (size_t i = 0; i < sizeof regs / sizeof *regs; i++)
            if (*regs[i] - real < n) *regs[i] += copy - real;
        if (c->Rsp < copy || c->Rsp + sizeof(DWORD64) > copy + n) break;
        pc[depth++] = c->Rip;
        DWORD64 image, frame;
        void *data;
        PRUNTIME_FUNCTION f = RtlLookupFunctionEntry(c->Rip, &image, NULL);
        if (f) {
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, c->Rip, f, c, &data, &frame, NULL);
        } else {   // a function without a table entry keeps the stack as its caller left it
            c->Rip = *(DWORD64 *)c->Rsp;
            c->Rsp += sizeof(DWORD64);
        }
    }
    return depth;
}

static void trail_slot(const Slot *s, uint64_t round_ns, uint64_t stop_at, uint64_t stop_ns) {
    ProfSample t = {.round_ns = round_ns, .stop_at = stop_at, .stop_ns = stop_ns, .tid = s->tid, .depth = s->depth};
    memcpy(t.pc, s->pc, s->depth * sizeof *t.pc);
    trail_add(&t);
}

static void sample(Slot *s, uint64_t round_ns) {
    static CONTEXT c;   // the type asks for 16 byte alignment
    uint64_t stop_at = 0, stop_ns = 0;
    if (opt.slow_ns) {
        if (s->depth && cycles_of(s) == s->cycles_then) {
            trail_slot(s, round_ns, 0, 0);
            return;
        }
        stop_at = kern_now_ns();
    }
    c.ContextFlags = opt.chains ? CONTEXT_CONTROL | CONTEXT_INTEGER : CONTEXT_CONTROL;
    size_t copied = 0;
    if (SuspendThread(s->h) == (DWORD)-1) return;
    // ---- stopped: only the kernel and copies
    BOOL known = GetThreadContext(s->h, &c);   // returns when the thread has really stopped
    if (opt.slow_ns) stop_ns = kern_now_ns() - stop_at;
    int in_exe = c.Rip >= opt.exe && c.Rip < opt.exe_end;
    if (known && opt.chains) copied = copy_stack(c.Rsp, opt.slow_ns && !in_exe ? STACK_COPY_WAITING : STACK_COPY);
    ResumeThread(s->h);
    // ---- runs again
    if (!known) return;
    samples++, s->n++, s->in_exe += in_exe;
    uint64_t pc = c.Rip;
    PcCount *count = tally_pc(pc, s->tid);
    if (!count) dropped++;
    if (!count || count->kernel < 0) {
        int kernel = after_syscall(pc);
        s->kernel += kernel;
        if (count) count->kernel = (int8_t)kernel;
    } else {
        s->kernel += count->kernel;
    }
    if (!opt.chains) return;
    uint32_t depth = copied ? unwind(&c, copied, s->pc) : 0;
    if (!depth) chainless++;
    else if (!tally_chain(s->pc, depth)) chains_dropped++;
    if (!opt.slow_ns) return;
    if (!depth) s->pc[0] = pc, depth = 1;
    s->depth = depth;
    trail_slot(s, round_ns, stop_at, stop_ns);
    s->cycles_then = cycles_of(s);   // read last: the sample itself costs the thread cycles
}

static void sampling_round(void) {
    window.rounds++;
    uint64_t now = opt.slow_ns ? kern_now_ns() : 0;
    for (Slot *s = slots; s < slots + n_slots; s++) {
        if (!s->h) continue;
        if (!s->mark) {
            s->mark = cycles_of(s);
            if (!s->in_window) s->in_window = 1, s->cycles0 = s->mark;
        }
        if (opt.only_render && s->tid != prof_render_tid) continue;
        if (opt.only_main && s->tid != prof_main_tid) continue;
        sample(s, now);
    }
}

// ---- files
static void write_modules(FILE *f) {
    static HMODULE mod[1024];
    DWORD bytes = 0;
    if (!EnumProcessModules(GetCurrentProcess(), mod, sizeof mod, &bytes)) return;
    size_t n = bytes < sizeof mod ? bytes / sizeof *mod : sizeof mod / sizeof *mod;
    for (size_t i = 0; i < n; i++) {
        MODULEINFO m;
        char path[MAX_PATH];
        if (!GetModuleInformation(GetCurrentProcess(), mod[i], &m, sizeof m)) continue;
        if (!GetModuleFileNameA(mod[i], path, sizeof path)) continue;
        fprintf(f, "module %llx %lx %s\n", ull((uintptr_t)m.lpBaseOfDll), m.SizeOfImage, path);
    }
}

static void write_head(FILE *f) { fprintf(f, "totk-prof 1\nbase %llx\nperiod_us 1000\n", ull(opt.exe)); }

static void write_addresses(FILE *f, const ProfSample *s) {
    for (uint32_t d = 0; d < s->depth; d++) fprintf(f, " %llx", ull(s->pc[d]));
    fputc('\n', f);
}

static void write_slow(void) {
    static int files;
    if (files == SLOW_FILES) return;
    char path[1100];
    snprintf(path, sizeof path, "%s.f%llu", opt.path, ull(slow.frame));
    FILE *f = fopen(path, "w");
    if (!f) return;
    files++;
    double ms = (slow.to - slow.from - LEAD_NS) / 1e6;
    write_head(f);
    fprintf(f, "frame %llu interval_ms %.1f\nmain %u render %u replay %u\n", ull(slow.frame), ms, prof_main_tid, prof_render_tid,
            prof_replay_tid);
    write_modules(f);
    ProfSample s;
    for (uint64_t at = 0; trail_next(&at, &s);)
        if (s.round_ns >= slow.from && s.round_ns <= slow.to) fprintf(f, "stack 1"), write_addresses(f, &s);
    for (uint64_t at = 0; trail_next(&at, &s);)
        if (s.round_ns >= slow.from && s.round_ns <= slow.to)
            fprintf(f, "tstack %u %.1f", s.tid, (s.round_ns - slow.from) / 1e6), write_addresses(f, &s);
    for (uint64_t at = 0; trail_next(&at, &s);)
        if (s.stop_ns > STALL_NS && s.stop_at + s.stop_ns >= slow.from && s.stop_at <= slow.to)
            fprintf(f, "tstall %u %.1f %.1f", s.tid, ((double)s.stop_at - (double)slow.from) / 1e6, s.stop_ns / 1e6),
                write_addresses(f, &s);
    fclose(f);
    rt_log("prof: slow frame %llu (%.1f ms) -> %s", ull(slow.frame), ms, path);
}

static const char *role(const Slot *s) {
    if (s->tid == prof_main_tid) return "main";
    if (s->tid == prof_render_tid) return "render";
    if (s->tid == prof_replay_tid) return "replay";
    return s->guest ? "guest" : "host";
}

void prof_sampler_write(void) {
    if (!opt.path || atomic_exchange(&written, 1)) return;
    stopping = 1;
    if (WaitForSingleObject(sampler, 2000) != WAIT_OBJECT_0) return;   // stuck: its counts may be half changed
    window_close();
    FILE *f = fopen(opt.path, "w");
    if (!f) {
        rt_log("prof: cannot write %s", opt.path);
        return;
    }
    write_head(f);
    fprintf(f, "samples %llu\ndropped %llu\n", ull(samples), ull(dropped));
    fprintf(f, "ticks %llu\nwindow_ns %llu\nwindow_tsc %llu\nwindow_frames %llu\n", ull(window.rounds), ull(window.ns),
            ull(window.tsc), ull(window.frames));
    if (opt.chains) fprintf(f, "chainless %llu\n", ull(chainless));
    for (const Slot *s = slots; s < slots + n_slots; s++)
        if (s->h || s->n) fprintf(f, "thread %u %llu %llu\n", s->tid, ull(s->n), ull(s->in_exe));
    for (const Slot *s = slots; s < slots + n_slots; s++)
        if (s->h || s->n)
            fprintf(f, "tinfo %u %s %llu %llu %llu\n", s->tid, role(s), ull(s->kernel), ull(s->cycles0), ull(s->cycles0 + s->cycles));
    write_modules(f);
    uint32_t pcs = tally_write_pcs(f), chains = tally_write_chains(f);
    if (opt.chains) fprintf(f, "stacks_dropped %llu\n", ull(chains_dropped));
    fclose(f);
    rt_log("prof: %llu samples (%llu dropped), %u Rip lines, %u chains -> %s", ull(samples), ull(dropped), pcs, chains, opt.path);
}

// ---- the thread
static DWORD WINAPI sampler_main(void *unused) {
    (void)unused;
    uint32_t self = GetCurrentThreadId();
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    HANDLE timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    for (unsigned round = 0; !stopping; round++) {
        LARGE_INTEGER in_1ms = {.QuadPart = -10000};
        if (timer && SetWaitableTimer(timer, &in_1ms, 0, NULL, NULL, FALSE)) WaitForSingleObject(timer, 10);
        else Sleep(1);
        if (round % ROUNDS_PER_LISTING == 0) list_threads(self);
        if (slow.asked) write_slow(), slow.asked = 0;
        if (wanted_now()) window_open(), sampling_round();
        else window_close();
    }
    if (timer) CloseHandle(timer);
    return 0;
}

static int is_on(const char *name) {
    const char *v = cfg_get(name);
    return v && *v && strcmp(v, "0");
}

static void read_window(const char *v) {
    double lo, hi;
    unsigned long long first, end;
    if (!v) return;
    if (*v == 'w' && sscanf(v + 1, "%lf-%lf", &lo, &hi) == 2 && lo >= 0 && lo < hi)
        opt.world_lo = (int64_t)(lo * 1e6), opt.world_hi = (int64_t)(hi * 1e6);
    else if (sscanf(v, "%llu-%llu", &first, &end) == 2)
        opt.frame_lo = first, opt.frame_hi = end;
}

int prof_sampler_start(void) {
    const char *path = cfg_get("TOTK_PROFILE"), *ms = cfg_get("TOTK_PROFILE_SLOW");
    if (!path || !*path) return 0;
    opt.only_render = cfg_get("TOTK_PROFILE_RENDER") != NULL;
    opt.only_main = !opt.only_render && cfg_get("TOTK_PROFILE_MAIN");
    opt.slow_ns = ms && atoi(ms) > 0 ? (uint64_t)atoi(ms) * 1000000 : 0;
    opt.chains = opt.only_render || opt.only_main || opt.slow_ns || is_on("TOTK_PROFILE_CHAINS");
    read_window(cfg_get("TOTK_PROFILE_FRAMES"));
    MODULEINFO exe;
    if (GetModuleInformation(GetCurrentProcess(), GetModuleHandleW(NULL), &exe, sizeof exe))
        opt.exe = (uintptr_t)exe.lpBaseOfDll, opt.exe_end = opt.exe + exe.SizeOfImage;
    slots = calloc(SLOTS, sizeof *slots);
    stack_copy = VirtualAlloc(NULL, STACK_COPY + STACK_ZEROS, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!slots || !stack_copy || !tally_init(PC_ROOM, CHAIN_ROOM, opt.slow_ns ? TRAIL_WORDS : 0)) {
        rt_log("prof: no memory for the sampler");
        return 0;
    }
    opt.path = path;
    sampler = CreateThread(NULL, 0, sampler_main, NULL, 0, NULL);
    if (!sampler) {
        rt_log("prof: cannot start the sampler (error %lu)", GetLastError());
        opt.path = NULL;
        return 0;
    }
    return 1;
}

void prof_sampler_frame(uint64_t frame, uint64_t now, uint64_t interval) {
    shown = frame;
    if (!opt.slow_ns || interval < opt.slow_ns || slow.asked) return;
    slow.from = now - interval - LEAD_NS, slow.to = now, slow.frame = frame;
    slow.asked = 1;
}
