// The log on a pretended disk: what goes to which file, and what the lines look like. Run plain and with "timed" (TOTK_LOG_TIME=1).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "host.h"
#include "loadwin.h"
#include "logfile.h"
#include "platform/platform.h"
#define WANT(...) do { if (!(__VA_ARGS__)) printf("line %d: %s\n", __LINE__, #__VA_ARGS__), exit(1); } while (0)

// ---- the disk: "<path>" -> what it holds
static struct { char path[300], text[1 << 17]; size_t n; } disk[8];
static int disk_n, opened, refuse, folder;
static char exe[PLAT_PATH_MAX], err_file[PLAT_PATH_MAX];
static int find(const char *p) { for (int i = 0; i < disk_n; i++) if (!strcmp(disk[i].path, p)) return i; return -1; }
static void put(const char *p, const char *text) { snprintf(disk[disk_n].path, 300, "%s", p), strcpy(disk[disk_n].text, text), disk[disk_n++].n = strlen(text); }
int plat_stderr_path(char *out, size_t n) { return *err_file ? snprintf(out, n, "%s", err_file) : 0; }
int plat_exe_path(char *out, size_t n) { return snprintf(out, n, "%s", exe); }
int plat_file_exists(const char *p) { return find(p) >= 0; }
void plat_file_mkdir_p(const char *p) { folder += !strcmp(p, "C:\\games/totk/logs"); }
int plat_file_replace(const char *from, const char *to) {
    int f = find(from), t = find(to);
    WANT(f >= 0);
    if (t >= 0) *disk[t].path = 0;
    return snprintf(disk[f].path, 300, "%s", to), 1;
}
PlatAppend *plat_append_open(const char *p) { opened++; if (refuse) return NULL; put(p, ""); return (PlatAppend *)&disk[disk_n - 1]; }
static uint64_t appended, writes;
int plat_append_write(PlatAppend *f, const void *p, size_t n) {
    WANT((void *)f == &disk[disk_n - 1]);
    appended += n, writes++;
    if (n > sizeof disk->text) return 1;        // the one that fills it
    memcpy(disk[disk_n - 1].text, p, n), disk[disk_n - 1].n = n, disk[disk_n - 1].text[n] = 0;     // the last write alone
    return 1;
}
#define LAST disk[disk_n - 1].text
volatile int lw_taking_log;
static size_t window;
void lw_log(const char *p, size_t n) { window += n; }
static uint64_t now = 5000000000ull;
uint64_t plat_now_ns(void) { return now; }

static const char *early(void) {
    static char t[40000];
    const char *p;
    size_t n = log_early(&p);
    return memcpy(t, p, n), t[n] = 0, t;
}

int main(int argc, char **argv) {
    int timed = argc > 1 && !strcmp(argv[1], "timed"), none = argc > 1 && !strcmp(argv[1], "none");
    if (timed) putenv("TOTK_LOG_TIME=1");
    freopen("err.txt", "wb", stderr);
    // The start
    WANT(!rt_log_path());
    rt_log("one %d", 1);
    now += 1234000000;
    rt_log("two");
    rt_logf("raw %s", "text\n");
    WANT(!strcmp(early(), timed ? "[host] +0.000 one 1\n[host] +1.234 two\nraw text\n" : "[host] one 1\n[host] two\nraw text\n") && !window && !opened);
    if (timed) return 0;
    lw_taking_log = 1, rt_log_raw("abc\n", 4), lw_taking_log = 0;
    WANT(window == 4);
    // The items of TOTK_TRACE
    log_trace_choose(NULL), log_trace_choose("");
    WANT(!rt_trace);
    log_trace_choose("svc,,gfx,sv,svcs,fs,");
    WANT(rt_trace == (RT_TRACE_SVC | RT_TRACE_GFX | RT_TRACE_FS));
    WANT(strstr(early(), "[host] TOTK_TRACE: unknown item 'sv' (svc, host, ipc, fs, gfx, perf, sched, audio, present, all)\n[host] TOTK_TRACE: unknown item 'svcs' ("));
    WANT(!strstr(early(), "item ''"));
    log_trace_choose("host,ipc,perf,sched,audio,present");
    WANT(rt_trace == (RT_TRACE_SVC | RT_TRACE_GFX | RT_TRACE_FS | RT_TRACE_HOSTCALL | RT_TRACE_IPC | RT_TRACE_PERF | RT_TRACE_SCHED | RT_TRACE_AUDIO | RT_TRACE_PRESENT));
    log_trace_choose("all");
    WANT(rt_trace == ~0u);
    // Lines that are too long keep their end
    static char lng[5000];
    memset(lng, 'x', sizeof lng - 1);
    size_t was = strlen(early());
    rt_log("%s", lng);
    WANT(strlen(early()) == was + 2047 && early()[was + 2046] == '\n' && early()[was + 2045] == 'x' && !strncmp(early() + was, "[host] xx", 9));
    rt_logf("%s", lng);
    WANT(strlen(early()) == was + 2047 + 2047);
    // More than fits: what does not fit is left out, whole
    static char big[32 << 10];
    memset(big, 'y', sizeof big);
    size_t n = strlen(early());
    if (none) {
        log_file_none();
        rt_log_raw(big, 100);
        WANT(strlen(early()) == n && !opened && !rt_log_path());
        return 0;
    }
    int full = argc > 1 && !strcmp(argv[1], "full");
    if (full) {
        rt_log_raw(big, sizeof big - n);
        static const char zeros[16];
        rt_log_raw(zeros, sizeof zeros);       // not behind the end, where the count is
        const char *p;
        WANT(log_early(&p) == sizeof big && p[n] == 'y' && p[sizeof big - 1] == 'y' && !memcmp(p, "[host] one 1\n", 13));
    }
    if (argc > 1 && !strcmp(argv[1], "stderr")) {           // its error output is a file already
        strcpy(err_file, "D:/run.txt"), strcpy(exe, "C:\\games/totk/totk.exe");
        log_file_open();
        WANT(!opened && !rt_log_path() && !folder);
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "refuse")) {
        refuse = 1, strcpy(exe, "C:\\games/totk/totk.exe"), log_file_open();
        WANT(opened == 1 && !rt_log_path());
        rt_log("on it goes");
        return 0;
    }
    // The last four stay
    put("C:\\games/totk/logs/totk.log", "0"), put("C:\\games/totk/logs/totk.1.log", "1"), put("C:\\games/totk/logs/totk.3.log", "3"), put("C:\\games/totk/logs/totk.4.log", "4");
    strcpy(exe, "C:\\games/totk/totk.exe");
    log_file_open();
    WANT(folder == 1 && opened == 1 && !strcmp(rt_log_path(), "C:\\games/totk/logs/totk.log"));
    WANT(!strcmp(LAST, "[host] log: C:\\games/totk/logs/totk.log\n") && writes == 2);
    WANT(appended == (full ? sizeof big : n) + strlen(LAST));
    WANT(find("C:\\games/totk/logs/totk.1.log") == 0 && find("C:\\games/totk/logs/totk.2.log") == 1 && find("C:\\games/totk/logs/totk.3.log") < 0 && find("C:\\games/totk/logs/totk.4.log") == 2 && disk_n == 5);
    rt_log("on it goes");
    WANT(!strcmp(LAST, "[host] on it goes\n") && writes == 3);
    // 64 MiB, then one last line
    uint64_t left = (64ull << 20) - appended;
    char *fill = calloc(1, left);
    rt_log_raw(fill, left);
    WANT(appended == 64ull << 20);
    rt_log("too much"), rt_log("too much"), rt_log("too much");
    WANT(writes == 5 && !strcmp(LAST, "[host] log: the file reached 64 MiB, the rest of this run goes to stderr only\n"));
    // All of it went to the error output
    fclose(stderr);
    FILE *f = fopen("err.txt", "rb");
    fseek(f, 0, SEEK_END);
    WANT(ftell(f) > 64 << 20);
    fseek(f, -9, SEEK_END), fread(fill, 1, 9, f), fclose(f), remove("err.txt");
    WANT(!memcmp(fill, "too much\n", 9));
    return 0;
}
