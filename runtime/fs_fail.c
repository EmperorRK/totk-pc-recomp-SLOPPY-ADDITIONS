// The nn::fs calls that failed (fs.h). A mod that cannot find a file of its own fails later and elsewhere: once a crash
// named only a place inside the mod, when the cause was a file missing at the start (#1486). So the log and the crash
// report say which calls failed and who made them.
//
// The game fails calls by design: about 1,400 opens and 1,000 GetEntryType calls in a start without mods, for files
// that may exist, and some 150 a minute after it. So only what a mod plugin asked for is logged, each path once and at
// most LOGGED of them; the game's own are counted. The crash report shows the last failures of anyone, and of the
// plugins apart, or the game's would push them out. A call that succeeds never comes here.
#include <stdio.h>
#include <string.h>

#include "fs.h"
#include "host.h"
#include "platform/platform.h"

enum { LAST = 32, LOGGED = 32, FRAMES = 16, WRITING = -1 };   // FRAMES: how far a caller is looked for on the guest's stack

typedef struct {
    int32_t number;   // of the failure among all of this list, from 1; WRITING while a thread fills the entry in
    uint32_t result;
    const char *call;
    char path[200], caller[112];
} Failure;
typedef struct { int32_t count, opens; Failure last[LAST]; } Failures;

static Failures all, plugins;

static int32_t atomic_get(const int32_t *n) { return __atomic_load_n(n, __ATOMIC_ACQUIRE); }

static void note(Failures *to, const char *call, const char *path, uint32_t result, const char *caller, int open) {
    if (open) __atomic_add_fetch(&to->opens, 1, __ATOMIC_RELAXED);
    int32_t number = __atomic_add_fetch(&to->count, 1, __ATOMIC_RELAXED);
    Failure *f = &to->last[(uint32_t)(number - 1) % LAST];
    if (__atomic_exchange_n(&f->number, WRITING, __ATOMIC_ACQUIRE) == WRITING) return;   // a thread is LAST failures behind
    __atomic_thread_fence(__ATOMIC_SEQ_CST);   // before the changes below, as report() reads them the other way round
    f->call = call, f->result = result;
    snprintf(f->path, sizeof f->path, "%s", path);
    snprintf(f->caller, sizeof f->caller, "%s", caller);
    __atomic_store_n(&f->number, number, __ATOMIC_RELEASE);
}

// The module that called: "main", "sdk", "plugin4 (Zonai Fieldworks)". A plugin often asks through a function of the
// game, so a plugin further down the stack is named as well: "main for plugin4 (Zonai Fieldworks)". 1 when there is one.
static int name_caller(const Cpu *c, char *out, size_t cap) {
    int plugin = 0;
    if (!c) return snprintf(out, cap, "-"), 0;
    // a plugin's own imports come through rt_original, which returns to the host; plugin_init.c keeps the real place
    uint64_t from = c->x[30] == RT_RET_HOST ? plugins_import_caller() : 0;
    const char *who = ldr_label(from ? from : c->x[30], &plugin);
    size_t n = (size_t)snprintf(out, cap, "%s", who ? who : "host");
    if (plugin) return 1;
    uint64_t frame = c->x[29];
    for (int i = 0; i < FRAMES && frame && frame % 8 == 0 && plat_mem_readable(frame, 16); i++) {
        const char *below = ldr_label(LD64(frame + 8), &plugin);
        if (plugin) {
            if (!who || n >= cap) n = 0;   // the host is no caller: a hook of the plugin jumped here
            snprintf(out + n, cap - n, "%s%s", n ? " for " : "", below);
            return 1;
        }
        uint64_t next = LD64(frame);
        if (next - frame > 64u << 20) break;   // no stack any more: far up, or down, which is a huge number here
        frame = next;
    }
    return 0;
}

// 1 the first time a path comes, 2 when there is no room for another one, for the first of those; 0 otherwise.
static int first_time(const char *path) {
    static PlatMutex lock = PLAT_MUTEX_INIT;
    static uint64_t seen[LOGGED];
    static int count;
    uint64_t hash = 14695981039346656037u;
    for (const char *p = path; *p; p++) hash = (hash ^ (uint8_t)*p) * 1099511628211u;
    int is = 0;
    plat_mutex_lock(&lock);
    int i = 0;
    while (i < count && i < LOGGED && seen[i] != hash) i++;
    if (i < LOGGED && i == count) seen[count++] = hash, is = 1;
    else if (i == LOGGED && count == LOGGED) count++, is = 2;   // counts one further, so once
    plat_mutex_unlock(&lock);
    return is;
}

void fs_failed(const Cpu *c, const char *call, const char *path, uint32_t result, int open) {
    char caller[sizeof all.last->caller];
    int plugin = name_caller(c, caller, sizeof caller);
    if (!path) path = "(null)";
    note(&all, call, path, result, caller, open);
    if (plugin) note(&plugins, call, path, result, caller, open);
    if (rt_trace & RT_TRACE_FS) rt_log("fs: %s failed %s: %#x (%s)", call, path, result, caller);
    int first = plugin && open ? first_time(path) : 0;
    if (first == 1) rt_log("fs: open failed %s: %#x (%s)", path, result, caller);
    if (first == 2) rt_log("fs: %d failed opens of mod plugins logged; further ones are only counted", LOGGED);
}

void fs_failed_handle(const Cpu *c, const char *call, uint64_t handle, uint32_t result) {
    char number[40];
    const char *name = romfs_handle_name(handle);
    snprintf(number, sizeof number, "handle %#llx", (unsigned long long)handle);
    fs_failed(c, call, name ? name : number, result, 0);
}

void fs_failed_summary(void) {
    int32_t n = atomic_get(&all.count);
    if (n)
        rt_log("fs: %d nn::fs calls failed this run (%d with a mod plugin behind them), %d of them opens (%d of a plugin)", n,
               atomic_get(&plugins.count), atomic_get(&all.opens), atomic_get(&plugins.opens));
}

// Takes no lock, as the thread that crashed may hold it. An entry that is written meanwhile gets another number and is left out.
static void report(const Failures *of, const char *whose) {
    int32_t n = atomic_get(&of->count), first = n > LAST ? n - LAST + 1 : 1;
    if (!n) {
        rt_logf("  failed nn::fs calls%s: none this run\n", whose);
        return;
    }
    rt_logf("  failed nn::fs calls%s: %d this run, the last %d (oldest first):\n", whose, n, n - first + 1);
    for (int32_t i = first; i <= n; i++) {
        const Failure *f = &of->last[(uint32_t)(i - 1) % LAST];
        if (atomic_get(&f->number) != i) continue;
        Failure is = *f;
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        if (atomic_get(&f->number) == i) rt_logf("    %s %s: %#x (%s)\n", is.call, is.path, is.result, is.caller);
    }
}

void fs_crash_report(void) {
    if (ldr_plugin_count()) report(&plugins, " with a mod plugin behind them");
    report(&all, "");
    romfs_crash_report();
}
