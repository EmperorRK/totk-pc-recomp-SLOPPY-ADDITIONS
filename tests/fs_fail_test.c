// The notes on nn::fs calls that failed (runtime/fs_fail.c): who made them, what is logged, what the crash report shows.
// The guest here is a stack of made-up frames; a plugin's code lies at 0x5000...
#define T_HOST
#include "files_test.h"

#include "fs.h"
#include "platform/platform.h"

enum { GAME = 0x1000, SDK = 0x2000, NOWHERE = 0x3000, PLUGIN = 0x5000 };
static int with_plugins = 1;
static uint64_t import_from;
unsigned rt_trace;
static char out[20000];
void rt_logf(const char *f, ...) {
    va_list a;
    size_t n = strlen(out);
    va_start(a, f), vsnprintf(out + n, sizeof out - n, f, a), va_end(a);
}
const char *ldr_label(uint64_t a, int *plugin) {
    *plugin = a >= PLUGIN && a < PLUGIN + 0x1000;
    return *plugin ? "plugin4 (Zonai)" : a / 0x1000 == 1 ? "main" : a / 0x1000 == 2 ? "sdk" : NULL;
}
int ldr_plugin_count(void) { return with_plugins; }
uint64_t plugins_import_caller(void) { return import_from; }
const char *romfs_handle_name(uint64_t h) { return h == 5 ? "Pack/x" : NULL; }
void romfs_crash_report(void) { strcat(out, "opens\n"); }

static Cpu *cpu;
static uint64_t frames[40][2];
static void stack(uint64_t lr, int depth, int plugin_at) {   // `depth` frames above the call, one of them the plugin's
    for (int i = 0; i < 40; i++) frames[i][0] = i + 1 < depth ? (uint64_t)(uintptr_t)frames[i + 1] : 0, frames[i][1] = i == plugin_at ? PLUGIN + 8 : GAME + 4;
    cpu->x[30] = lr, cpu->x[29] = depth ? (uint64_t)(uintptr_t)frames[0] : 0;
}
static int says(const char *line) {   // the last failure's line in the report
    *out = 0;
    fs_crash_report();
    return strstr(out, line) != NULL;
}

static void callers(void) {
    stack(GAME, 3, -1), fs_failed(cpu, "CreateFile", "save:/a", 0x402, 0);
    CHECK(says("    CreateFile save:/a: 0x402 (main)\n") && says(" with a mod plugin behind them: none this run\n") && says("opens\n"), "%s", out);
    stack(PLUGIN, 0, -1), fs_failed(cpu, "CreateFile", "b", 1, 0);
    CHECK(says("b: 0x1 (plugin4 (Zonai))\n"), "%s", out);
    stack(SDK, 5, 3), fs_failed(cpu, "CreateFile", "c", 2, 0);
    CHECK(says("c: 0x2 (sdk for plugin4 (Zonai))\n"), "%s", out);
    stack(NOWHERE, 2, 1), fs_failed(cpu, "CreateFile", "d", 3, 0);
    CHECK(says("d: 0x3 (plugin4 (Zonai))\n"), "%s", out);
    stack(NOWHERE, 2, -1), fs_failed(cpu, "CreateFile", "e", 3, 0);
    CHECK(says("e: 0x3 (host)\n"), "%s", out);
    fs_failed(NULL, "MountRom", NULL, 4, 0);
    CHECK(says("MountRom (null): 0x4 (-)\n"), "%s", out);
    import_from = PLUGIN + 4, stack(RT_RET_HOST, 0, -1), fs_failed(cpu, "CreateFile", "f", 5, 0);
    CHECK(says("f: 0x5 (plugin4 (Zonai))\n"), "%s", out);
    import_from = 0, stack(GAME, 0, -1);
    stack(GAME, 16, 15), fs_failed(cpu, "x", "g", 6, 0);
    CHECK(says("g: 0x6 (main for plugin4 (Zonai))\n"), "%s", out);
    stack(GAME, 17, 16), fs_failed(cpu, "x", "h", 6, 0);
    CHECK(says("h: 0x6 (main)\n"), "too far away: %s", out);
    // chains that are none: going down, far away, not readable, not even
    stack(GAME, 3, 2), frames[1][0] = (uint64_t)(uintptr_t)frames[0], fs_failed(cpu, "x", "i", 6, 0);
    CHECK(says("i: 0x6 (main)\n"), "%s", out);
    stack(GAME, 3, 2), frames[0][0] = (uint64_t)(uintptr_t)frames[0], fs_failed(cpu, "x", "i2", 6, 0);
    CHECK(says("i2: 0x6 (main)\n"), "%s", out);
    stack(GAME, 3, 0), cpu->x[29] = 0x10, fs_failed(cpu, "x", "j", 6, 0);
    CHECK(says("j: 0x6 (main)\n"), "%s", out);
    stack(GAME, 3, 0), cpu->x[29] += 4, fs_failed(cpu, "x", "k", 6, 0);
    CHECK(says("k: 0x6 (main)\n"), "%s", out);
    frames[0][1] = (uint64_t)(PLUGIN + 8) << 32, frames[1][0] = 0, fs_failed(cpu, "x", "k2", 6, 0);
    CHECK(says("k2: 0x6 (main)\n"), "%s", out);
    stack(GAME, 5, 1), frames[3][0] = (uint64_t)(uintptr_t)frames[1], cpu->x[29] = (uint64_t)(uintptr_t)frames[3], fs_failed(cpu, "x", "l", 6, 0);
    CHECK(says("l: 0x6 (main)\n"), "%s", out);
    stack(GAME, 0, -1), fs_failed_handle(cpu, "ReadFile", 5, 7), fs_failed_handle(cpu, "ReadFile", 0x200000003, 7);
    CHECK(says("ReadFile Pack/x: 0x7 (main)\n") && says("ReadFile handle 0x200000003: 0x7 (main)\n"), "%s", out);
}

static int lines(const char *what) {
    int n = 0;
    for (const char *p = out; (p = strstr(p, what)); p++) n++;
    return n;
}

static void logged(void) {
    char path[400];
    *t_log = 0;
    stack(GAME, 0, -1), fs_failed(cpu, "OpenFile", "content:/no", 0x202, 1);
    CHECK(!*t_log, "the game's own is not logged: %s", t_log);
    stack(PLUGIN, 0, -1), fs_failed(cpu, "GetEntryType", "content:/no", 0x202, 0);
    CHECK(!*t_log, "only opens: %s", t_log);
    fs_failed(cpu, "OpenFile", "content:/no", 0x202, 1);
    CHECK(!strcmp(t_log, "fs: open failed content:/no: 0x202 (plugin4 (Zonai))\n"), "%s", t_log);
    fs_failed(cpu, "OpenFile", "content:/no", 0x202, 1);
    CHECK(strlen(t_log) == strlen("fs: open failed content:/no: 0x202 (plugin4 (Zonai))\n"), "once: %s", t_log);
    fs_failed(cpu, "OpenFile", NULL, 0x2ee602, 1);
    CHECK(strstr(t_log, "fs: open failed (null): 0x2ee602"), "%s", t_log);
    for (int i = 2; i < 40; i++) {
        *t_log = 0;
        snprintf(path, sizeof path, "content:/%d", i), fs_failed(cpu, "OpenFile", path, 0x202, 1);
        CHECK(!!strstr(t_log, path) == (i < 32) && !!strstr(t_log, "fs: 32 failed opens of mod plugins logged; further ones are only counted\n") == (i == 32), "path %d: %s", i, t_log);
    }
    *t_log = 0, fs_failed(cpu, "OpenFile", "content:/no", 0x202, 1);
    CHECK(!*t_log, "%s", t_log);
    rt_trace = RT_TRACE_FS, stack(GAME, 0, -1), fs_failed(cpu, "DeleteFile", "z", 9, 0), rt_trace = 0;
    CHECK(!strcmp(t_log, "fs: DeleteFile failed z: 0x9 (main)\n"), "traced: %s", t_log);
    memset(path, 'p', 399), path[399] = 0, fs_failed(cpu, "x", path, 9, 0);
    CHECK(says(": 0x9 (main)\n") && lines("p") > 190, "a long path is cut");
}

static void noise(void *arg) {
    Cpu *c = plat_aligned_alloc((sizeof *c + 63) & ~(size_t)63, 64);
    memset(c, 0, sizeof *c);
    c->x[30] = GAME;
    char path[40];
    for (int i = 0; i < 20000; i++) snprintf(path, sizeof path, "%d-%d", (int)(intptr_t)arg, i), fs_failed(c, "x", path, (uint32_t)i, 1);
    plat_aligned_free(c);
}
static void many(void) {
    int before, plugin, opens, popens, n, p, o, po;
    *t_log = 0, fs_failed_summary();
    static const char form[] = "fs: %d nn::fs calls failed this run (%d with a mod plugin behind them), %d of them opens (%d of a plugin)";
    CHECK(sscanf(t_log, form, &before, &plugin, &opens, &popens) == 4 && before > plugin && plugin > popens && popens == 42 && opens == popens + 1, "%s", t_log);
    PlatThread *t[8];
    for (intptr_t i = 0; i < 8; i++) t[i] = plat_thread_new(noise, (void *)i, "fail");
    for (int k = 0; k < 300; k++) {   // a report meanwhile holds whole entries only
        *out = 0, fs_crash_report();
        for (char *l = strstr(out, "    x "); l; l = strstr(l + 1, "    x ")) {
            int a, b;
            unsigned r;
            if (sscanf(l, "    x %d-%d: %x", &a, &b, &r) == 3) CHECK((unsigned)b == r, "%.40s", l);
        }
    }
    for (int i = 0; i < 8; i++) plat_thread_join(t[i]);
    *t_log = 0, fs_failed_summary();
    CHECK(sscanf(t_log, form, &n, &p, &o, &po) == 4 && n == before + 160000 && p == plugin && o == opens + 160000 && po == popens, "%s", t_log);
    *out = 0, fs_crash_report();
    char want[100];
    snprintf(want, sizeof want, "  failed nn::fs calls: %d this run, the last 32 (oldest first):\n", n);
    CHECK(strstr(out, want) && lines("-1") >= 1 && lines("    x ") >= 20, "%s", out);
    CHECK(strstr(out, "  failed nn::fs calls with a mod plugin behind them: ") && strstr(out, "content:/39: 0x202 (plugin4 (Zonai))"), "the plugins' own list is not pushed out: %s", out);
    with_plugins = 0;
    CHECK(!says("behind them"), "without plugins: %s", out);
}

int main(void) {
    cpu = plat_aligned_alloc((sizeof *cpu + 63) & ~(size_t)63, 64);
    memset(cpu, 0, sizeof *cpu);
    fs_failed_summary();
    CHECK(!*t_log && says("  failed nn::fs calls: none this run\n"), "nothing yet: %s", t_log);
    callers();
    logged();
    many();
    return t_result("failed calls");
}
