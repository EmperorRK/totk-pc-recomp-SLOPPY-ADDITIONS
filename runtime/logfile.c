// The log: see logfile.h.
#include "logfile.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "host.h"
#include "loadwin.h"
#include "platform/platform.h"

enum { OLDER = 4, LINE = 2048 };
#define FILE_MOST (64ull << 20)                 // TOTK_TRACE can write that much

unsigned rt_trace;

enum { WAITING, OPEN, NO_FILE };
static struct {
    int state;
    PlatAppend *file;
    char path[PLAT_PATH_MAX * 3];
    uint64_t written;                           // to the file, or asked for: past FILE_MOST nothing is
    // The start is kept here and not on the heap: guest memory has to be claimed before the heap grows (memory.c mem_init)
    char early[32 << 10];
    size_t early_n;
} L;

static size_t early_size(void) {
    size_t n = __atomic_load_n(&L.early_n, __ATOMIC_ACQUIRE);
    return n < sizeof L.early ? n : sizeof L.early;
}
size_t log_early(const char **text) { return *text = L.early, early_size(); }

static void to_file(const char *p, size_t n) {
    static const char full[] = "[host] log: the file reached 64 MiB, the rest of this run goes to stderr only\n";
    uint64_t at = __atomic_fetch_add(&L.written, n, __ATOMIC_RELAXED);
    if (at + n <= FILE_MOST) plat_append_write(L.file, p, n);
    else if (at <= FILE_MOST) plat_append_write(L.file, full, sizeof full - 1);    // one write passes the mark
}

void rt_log_raw(const char *p, size_t n) {
    fwrite(p, 1, n, stderr);
    if (lw_taking_log) lw_log(p, n);
    switch (__atomic_load_n(&L.state, __ATOMIC_ACQUIRE)) {
    case OPEN: to_file(p, n); break;
    case WAITING: {
        size_t at = __atomic_fetch_add(&L.early_n, n, __ATOMIC_ACQ_REL);
        if (at < sizeof L.early && n <= sizeof L.early - at) memcpy(L.early + at, p, n);
    }
    }
}

void rt_vlogf(const char *fmt, va_list ap) {
    char line[LINE];
    int n = vsnprintf(line, sizeof line, fmt, ap);
    if (n > 0) rt_log_raw(line, (size_t)n < sizeof line ? (size_t)n : sizeof line - 1);
}

void rt_logf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt), rt_vlogf(fmt, ap), va_end(ap);
}

// TOTK_LOG_TIME=1, in the environment only: each line of ours says how many seconds after the first one it comes. Off, the
// lines are what the tools that read logs expect.
static int seconds_in(double *s) {
    static int timed = -1;
    static uint64_t first;
    if (__atomic_load_n(&timed, __ATOMIC_RELAXED) < 0) {
        const char *e = getenv("TOTK_LOG_TIME");
        __atomic_store_n(&timed, e && !strcmp(e, "1"), __ATOMIC_RELAXED);
    }
    if (!__atomic_load_n(&timed, __ATOMIC_RELAXED)) return 0;
    uint64_t now = plat_now_ns(), none = 0;
    __atomic_compare_exchange_n(&first, &none, now, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    uint64_t from = none ? none : now;
    *s = now > from ? (double)(now - from) / 1e9 : 0;
    return 1;
}

// In one piece, so that lines of two threads do not mix; a line that is too long loses its end, not its line break.
void rt_log(const char *fmt, ...) {
    char line[LINE];
    double s;
    int n = seconds_in(&s) ? snprintf(line, sizeof line, "[host] +%.3f ", s) : snprintf(line, sizeof line, "[host] ");
    size_t room = sizeof line - 1 - (size_t)n;
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(line + n, room, fmt, ap);
    va_end(ap);
    size_t end = (size_t)n + (k < 0 ? 0 : (size_t)k < room ? (size_t)k : room - 1);
    line[end] = '\n';
    rt_log_raw(line, end + 1);
}

const char *rt_log_path(void) { return __atomic_load_n(&L.state, __ATOMIC_ACQUIRE) == OPEN ? L.path : NULL; }

void log_file_none(void) { __atomic_store_n(&L.state, NO_FILE, __ATOMIC_RELEASE); }

static void log_name(char *to, size_t room, const char *dir, int age) {
    if (age) snprintf(to, room, "%s/totk.%d.log", dir, age);
    else snprintf(to, room, "%s/totk.log", dir);
}

void log_file_open(void) {                      // before the program has other threads
    char dir[PLAT_PATH_MAX * 3], is[sizeof dir + 16], was[sizeof is];
    char *end = NULL;
    if (!plat_stderr_path(dir, sizeof dir) && plat_exe_path(dir, sizeof dir)) end = plat_last_sep(dir);
    if (!end || sizeof dir - (size_t)(end - dir) < sizeof "/logs") { log_file_none(); return; }
    strcpy(end, "/logs");
    plat_file_mkdir_p(dir);
    for (int age = OLDER; age > 0; age--) {
        log_name(is, sizeof is, dir, age - 1), log_name(was, sizeof was, dir, age);
        if (plat_file_exists(is)) plat_file_replace(is, was);
    }
    log_name(L.path, sizeof L.path, dir, 0);
    if (!(L.file = plat_append_open(L.path))) { log_file_none(); return; }
    L.written = early_size();
    plat_append_write(L.file, L.early, (size_t)L.written);
    __atomic_store_n(&L.state, OPEN, __ATOMIC_RELEASE);
    rt_log("log: %s", L.path);
}

void log_trace_choose(const char *items) {
    static const struct { const char *name; unsigned bits; } known[] = {
        {"svc", RT_TRACE_SVC}, {"host", RT_TRACE_HOSTCALL}, {"ipc", RT_TRACE_IPC}, {"fs", RT_TRACE_FS}, {"gfx", RT_TRACE_GFX},
        {"perf", RT_TRACE_PERF}, {"sched", RT_TRACE_SCHED}, {"audio", RT_TRACE_AUDIO}, {"present", RT_TRACE_PRESENT}, {"all", ~0u}};
    enum { N = sizeof known / sizeof *known };
    for (const char *p = items, *next; p && *p; p = next) {
        size_t n = strcspn(p, ",");
        int i = 0;
        next = p + n + (p[n] != 0);
        while (i < N && (strncmp(p, known[i].name, n) || known[i].name[n])) i++;
        if (i < N && n) rt_trace |= known[i].bits;
        else if (n) rt_log("TOTK_TRACE: unknown item '%.*s' (svc, host, ipc, fs, gfx, perf, sched, audio, present, all)", (int)n, p);
    }
}
