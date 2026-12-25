// Threads, processors and interruption on Linux (platform.h, "threads").
#include "plat_linux.h"
#include <dirent.h>
#include <link.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

// ---- start and end. The record belongs to the thread and to whoever holds the PlatThread; the second to let go frees
// it, so a detach may come before the thread has read it or after it has ended.
struct PlatThread {
    pthread_t thread;
    PlatThreadFn fn;
    void *arg;
    volatile int32_t holders, tid;   // tid: the kernel's id, 0 until the thread runs
    char name[16];                   // as much as the kernel keeps
};

static void let_go(PlatThread *t) {
    if (plat_dec32(&t->holders) == 0) free(t);
}

enum { SIGNAL_STACK = 64 << 10 };   // a signal frame with AVX-512 state alone takes several KiB

static void *signal_stack_add(void) {
    stack_t now;
    if (sigaltstack(NULL, &now) || !(now.ss_flags & SS_DISABLE)) return NULL;   // it has one
    void *p = mmap(NULL, SIGNAL_STACK, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) return NULL;
    sigaltstack(&(stack_t){.ss_sp = p, .ss_size = SIGNAL_STACK}, NULL);
    return p;
}

void plat_linux_signal_stack(void) { signal_stack_add(); }

// Given back by the thread itself while no handler runs on it.
static void signal_stack_drop(void *p) {
    if (p && !sigaltstack(&(stack_t){.ss_flags = SS_DISABLE}, NULL)) munmap(p, SIGNAL_STACK);
}

static void *thread_run(void *p) {
    PlatThread *t = p;
    plat_xchg32(&t->tid, (int32_t)plat_thread_id());
    if (t->name[0]) pthread_setname_np(pthread_self(), t->name);
    void *signal_stack = signal_stack_add();
    t->fn(t->arg);
    signal_stack_drop(signal_stack);
    let_go(t);
    return NULL;
}

// glibc takes the thread-local variables of the program and the libraries it started with from the top of the stack it
// is given, and refuses to start a thread whose stack cannot hold them. The game's are over 64 KiB, so they come on top
// of the room asked for: each object's block with its alignment, and a page for the thread's own bookkeeping.
static int add_tls(struct dl_phdr_info *object, size_t size, void *sum) {
    (void)size;
    for (int i = 0; i < object->dlpi_phnum; i++) {
        const ElfW(Phdr) *h = &object->dlpi_phdr[i];
        if (h->p_type == PT_TLS) *(size_t *)sum += h->p_memsz + h->p_align;
    }
    return 0;
}

size_t plat_linux_stack_extra(void) {
    static size_t known;   // any thread that finds 0 works out the same number
    size_t extra = __atomic_load_n(&known, __ATOMIC_RELAXED);
    if (!extra) {
        size_t page = (size_t)sysconf(_SC_PAGESIZE);
        dl_iterate_phdr(add_tls, &extra);
        extra = (extra + page - 1) / page * page + page;
        __atomic_store_n(&known, extra, __ATOMIC_RELAXED);
    }
    return extra;
}

PlatThread *plat_thread_new_ex(PlatThreadFn fn, void *arg, const char *name, size_t stack) {
    PlatThread *t = malloc(sizeof *t);
    if (!t) return NULL;
    *t = (PlatThread){.fn = fn, .arg = arg, .holders = 2};
    if (name) snprintf(t->name, sizeof t->name, "%s", name);
    pthread_attr_t with;
    pthread_attr_init(&with);
    pthread_attr_setstacksize(&with, (stack ? stack : PLAT_STACK_DEFAULT) + plat_linux_stack_extra());   // costs memory only as used
    int failed = pthread_create(&t->thread, &with, thread_run, t);
    pthread_attr_destroy(&with);
    if (failed) {
        free(t);
        return NULL;
    }
    return t;
}

void plat_thread_detach(PlatThread *t) {
    pthread_detach(t->thread);
    let_go(t);
}

void plat_thread_join(PlatThread *t) {
    pthread_join(t->thread, NULL);
    let_go(t);
}

int plat_thread_join_ns(PlatThread *t, uint64_t ns) {
    uint64_t end = plat_deadline_ns(ns);
    struct timespec at = {(time_t)(end / 1000000000u), (long)(end % 1000000000u)};
    if (pthread_clockjoin_np(t->thread, NULL, CLOCK_MONOTONIC, &at)) return 0;
    let_go(t);
    return 1;
}

// Kept per thread: the recursive lock asks on every use and the kernel takes a system call to answer. Never inlined: a
// fiber may go on on another thread, and a caller holding on to this variable's address would read the old thread's.
__attribute__((noinline)) uint32_t plat_thread_id(void) {
    static __thread uint32_t id;
    if (!id) id = (uint32_t)syscall(SYS_gettid);
    return id;
}

void plat_yield(void) { sched_yield(); }

// ---- priority: Windows' levels as nice values. Raising needs a right (CAP_SYS_NICE or RLIMIT_NICE) that few players
// have, and a thread once lowered could never come back without it, so nothing changes unless normal can be reached again.
static const struct { int prio, nice; } levels[] = {
    {PLAT_PRIO_IDLE, 19}, {PLAT_PRIO_LOWEST, 4}, {PLAT_PRIO_BELOW_NORMAL, 2}, {PLAT_PRIO_NORMAL, 0},
    {PLAT_PRIO_ABOVE_NORMAL, -2}, {PLAT_PRIO_HIGHEST, -5}, {PLAT_PRIO_TIME_CRITICAL, -10}};
enum { LEVELS = sizeof levels / sizeof *levels, NICE_UNKNOWN = 100 };

// The lowest nice value a thread of this process may take. The capability is found by using it on the calling thread:
// inside a container the process can look privileged and still be refused.
static int nice_floor(void) {
    static volatile int32_t known = NICE_UNKNOWN;
    int floor = plat_add32(&known, 0);
    if (floor != NICE_UNKNOWN) return floor;
    struct rlimit limit;
    floor = getrlimit(RLIMIT_NICE, &limit) ? 20 : limit.rlim_cur >= 40 ? -20 : 20 - (int)limit.rlim_cur;
    id_t me = plat_thread_id();
    errno = 0;
    int now = getpriority(PRIO_PROCESS, me);
    if (!errno && now > -20 && now - 1 < floor && !setpriority(PRIO_PROCESS, me, now - 1)) {
        setpriority(PRIO_PROCESS, me, now);
        floor = -20;
    }
    plat_xchg32(&known, floor);
    return floor;
}

static void set_level(uint32_t tid, int prio) {
    int i = 0;
    while (i < LEVELS - 1 && levels[i].prio < prio) i++;
    if (tid && nice_floor() <= 0 && levels[i].nice >= nice_floor()) setpriority(PRIO_PROCESS, tid, levels[i].nice);
}

void plat_thread_priority(int prio) { set_level(plat_thread_id(), prio); }

// A thread just started may not have told its id yet; it does so before anything else.
void plat_thread_set_priority(PlatThread *t, int prio) {
    uint32_t tid;
    while (!(tid = (uint32_t)plat_add32(&t->tid, 0))) sched_yield();
    set_level(tid, prio);
}

int plat_thread_priority_get(void) {
    errno = 0;
    int nice = getpriority(PRIO_PROCESS, plat_thread_id());
    if (errno) return PLAT_PRIO_NORMAL;
    int i = 0;
    while (i < LEVELS - 1 && levels[i].nice > nice) i++;
    return levels[i].prio;
}

// ---- processor time: the kernel's account of the thread, in ns
uint64_t plat_thread_cpu_ns(uint32_t tid) {
    char path[64];
    uint64_t ns = 0;
    snprintf(path, sizeof path, "/proc/self/task/%u/schedstat", tid);
    return plat_linux_read_number(path, &ns) ? ns : 0;
}

uint64_t plat_thread_cycles(uint32_t tid) { return plat_thread_cpu_ns(tid); }
void plat_thread_cycles_forget(uint32_t tid) { (void)tid; }

// ---- processors
uint32_t plat_cpu_count(void) {
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return n > 0 ? (uint32_t)n : 1;
}

uint32_t plat_cpu_usable(void) {
    cpu_set_t set;
    int n = sched_getaffinity(0, sizeof set, &set) ? 0 : CPU_COUNT(&set);
    return n > 0 ? (uint32_t)n : plat_cpu_count();
}

static cpu_set_t set_of(uint64_t mask) {
    cpu_set_t set;
    CPU_ZERO(&set);
    for (; mask; mask &= mask - 1) CPU_SET(__builtin_ctzll(mask), &set);
    return set;
}

static uint64_t mask_of(const cpu_set_t *set) {
    uint64_t mask = 0;
    for (int i = 0; i < 64; i++) mask |= (uint64_t)(CPU_ISSET(i, set) != 0) << i;
    return mask;
}

uint64_t plat_thread_affinity(PlatThread *t, uint64_t mask) {
    pthread_t who = t ? t->thread : pthread_self();
    cpu_set_t before, wanted = set_of(mask);
    if (pthread_getaffinity_np(who, sizeof before, &before) || pthread_setaffinity_np(who, sizeof wanted, &wanted)) return 0;
    return mask_of(&before);
}

// The kernel knows masks of threads only: every one there is gets it, and later ones take it from their creators.
int plat_process_affinity(uint64_t mask) {
    cpu_set_t wanted = set_of(mask);
    DIR *tasks = opendir("/proc/self/task");
    if (!tasks) return 0;
    int ok = 1;
    for (struct dirent *e; (e = readdir(tasks));) {
        int tid = atoi(e->d_name);   // 0 for "." and ".."
        if (tid && sched_setaffinity(tid, sizeof wanted, &wanted) && errno != ESRCH) ok = 0;
    }
    closedir(tasks);
    return ok;
}

// A core is named by its package and its number in it; its lowest processor stands for it.
int plat_cpu_cores(uint64_t *all, uint64_t *first) {
    cpu_set_t set;
    *all = *first = 0;
    if (sched_getaffinity(0, sizeof set, &set)) return 0;
    *all = mask_of(&set);
    uint64_t core[64];
    int cores = 0;
    for (uint64_t rest = *all; rest; rest &= rest - 1) {
        int cpu = __builtin_ctzll(rest), i = 0;
        uint64_t number = (uint64_t)cpu, package = 0;
        char path[96];
        snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/topology/core_id", cpu);
        plat_linux_read_number(path, &number);
        snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/topology/physical_package_id", cpu);
        plat_linux_read_number(path, &package);
        while (i < cores && core[i] != (package << 32 | number)) i++;
        if (i < cores) continue;
        core[cores++] = package << 32 | number;
        *first |= 1ull << cpu;
    }
    return cores;
}

int plat_perf_core_setup(char *why, size_t cap) {
    snprintf(why, cap, "not done on Linux");
    return 0;
}

int plat_thread_perf_core(void) { return -1; }

// ---- interruption: a signal, answered by the thread itself. The state goes
//   FREE -> ASKED (caller) -> STANDING (the handler, once it has written where the thread is) -> LEAVING (caller, with
//   the place to go on) -> FREE (the handler, on its way out).
// A caller whose patience ends takes ASKED back to FREE; the signal still arrives and its handler finds nothing to do.
enum { FREE, ASKED, STANDING, LEAVING };
enum { PATIENCE_NS = 200000 };   // a thread inside the kernel may not answer in time

struct PlatIntr {
    pthread_t thread;
    volatile int32_t state;
    uint64_t rip, rsp, to;
};

static __thread PlatIntr *mine;

static int signal_number(void) { return SIGRTMIN + 4; }   // glibc uses the first of them itself

static void answer(int sig, siginfo_t *info, void *context) {
    (void)sig, (void)info;
    PlatIntr *t = mine;
    greg_t *r = ((ucontext_t *)context)->uc_mcontext.gregs;
    if (!t || plat_add32(&t->state, 0) != ASKED) return;
    t->rip = (uint64_t)r[REG_RIP];
    t->rsp = (uint64_t)r[REG_RSP];
    if (plat_cas32(&t->state, STANDING, ASKED) != ASKED) return;   // given up meanwhile
    for (int looks = 0; plat_add32(&t->state, 0) != LEAVING; looks++) {
        if (looks < 4000) plat_pause();
        else syscall(SYS_sched_yield);   // the caller lost its processor
    }
    if (t->to) r[REG_RIP] = (greg_t)t->to;
    plat_xchg32(&t->state, FREE);
}

static void install(void *result) {
    struct sigaction a = {.sa_sigaction = answer, .sa_flags = SA_SIGINFO | SA_RESTART | SA_ONSTACK};
    sigemptyset(&a.sa_mask);
    *(int *)result = sigaction(signal_number(), &a, NULL) == 0;
}

PlatIntr *plat_intr_self(void) {
    static PlatOnce once = PLAT_ONCE_INIT;
    static int installed;
    plat_once(&once, install, &installed);
    PlatIntr *t = installed ? calloc(1, sizeof *t) : NULL;
    if (!t) return NULL;
    t->thread = pthread_self();
    mine = t;
    return t;
}

// By the thread itself when it ends, or by another once it is gone.
void plat_intr_free(PlatIntr *t) {
    if (mine == t) mine = NULL;
    free(t);
}

int plat_intr_stop(PlatIntr *t, uint64_t *rip, uint64_t *rsp) {
    uint64_t end = plat_deadline_ns(PATIENCE_NS);
    while (plat_cas32(&t->state, ASKED, FREE) != FREE) {   // still on its way out of the stop before
        plat_pause();
        if (plat_now_ns() >= end) return 0;
    }
    if (pthread_kill(t->thread, signal_number())) {
        plat_xchg32(&t->state, FREE);
        return 0;
    }
    while (plat_add32(&t->state, 0) != STANDING) {
        plat_pause();
        if (plat_now_ns() >= end && plat_cas32(&t->state, FREE, ASKED) == ASKED) return 0;
    }
    *rip = t->rip;
    *rsp = t->rsp;
    return 1;
}

int plat_intr_resume(PlatIntr *t, uint64_t to) {
    t->to = to;
    plat_xchg32(&t->state, LEAVING);
    return 1;
}
