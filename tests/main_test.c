// The order of the start. main <arguments of totk.exe>: every step says its name; what is said is compared by main alone, which
// runs itself for each kind of start.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cfg.h"
#include "cmdline.h"
#include "crash.h"
#include "host.h"
#include "loadwin.h"
#include "logfile.h"
#include "platform/platform.h"
#pragma clang diagnostic ignored "-Wunused-parameter"
#define main real_main
#include "../runtime/main.c"
#undef main
static int is(const char *what) { const char *w = getenv("WORLD"); return w && strstr(w, what) != NULL; }
#define SAY(...) (printf(__VA_ARGS__), putchar(' '))

const char rt_port_version[] = "9.9", rt_default_exefs[] = "E", rt_default_romfs[] = "R", rt_default_profile[] = "P";
const int rt_game_version = 143;
void mem_init(void) { SAY("mem"); }
void rt_log(const char *fmt, ...) {
    char t[600];
    va_list ap;
    va_start(ap, fmt), vsnprintf(t, sizeof t, fmt, ap), va_end(ap);
    if (strncmp(t, "power: ", 7) || is("power")) SAY("'%s'", t);
}
void rt_logf(const char *fmt, ...) { SAY("bad"); }
void rt_fatal(const char *fmt, ...) { SAY("fatal"), exit(4); }
int plat_restart_wait(uint32_t ms) { SAY("wait%u", ms); return is("old") ? -1 : 0; }
void crash_reports_on(void) { SAY("crash"); }
const char *cfg_get(const char *k) { return !strcmp(k, "TOTK_GPU") ? is("gpu") ? "metal" : is("null") ? "null" : NULL : !strcmp(k, "TOTK_TRACE") ? "svc" : (abort(), NULL); }
int cfg_bool(const char *k) { return is("tick"); }
void log_trace_choose(const char *items) { SAY("trace=%s", items); }
void prof_start(void) { SAY("prof"); }
void plat_timer_1ms(void) { SAY("1ms"); }
int plat_power_full(void) { return is("refused") ? 0 : is("none") ? -1 : 1; }
int rt_knob(const char *k, const char *d) { return !is("nopcore"); }
int plat_perf_core_setup(char *why, size_t n) { snprintf(why, n, "8+16"); return is("hybrid") ? 8 : 0; }
int plat_exe_path(char *out, size_t n) { return snprintf(out, n, "C:/g/totk.exe"); }
static int probe(void) { SAY("probe"); return 5; }
void cmdline_folders(const char *exe, RtConfig *c) { SAY("folders"), c->profile = "beside"; }
const Mode *cmdline_read(int argc, char **argv, RtConfig *c) {
    static const Mode play = {NULL, NULL, MODE_PLAY, ""}, start = {"s", NULL, MODE_START, ""}, test = {"p", probe, MODE_PROBE, ""};
    SAY("line");
    if (argc < 2) return NULL;
    if (!strcmp(argv[1], "seconds")) c->seconds = 3;
    if (!strcmp(argv[1], "plugins")) c->plugin_init = "out";
    return !strcmp(argv[1], "probe") ? &test : !strcmp(argv[1], "boot") || c->plugin_init ? &start : &play;
}
void plugins_reserve_rtld(void) { SAY("rtld"); }
size_t log_early(const char **t) { *t = "early"; return 5; }
void lw_start(const char *t, size_t n) { SAY("window:%.*s", (int)n, t); }
PlatProfileLock *plat_profile_lock(const char *p, int *busy) { SAY("lock:%s", p); return *busy = is("busy"), !is("busy") && !is("nolock") ? (PlatProfileLock *)1 : NULL; }
void log_file_open(void) { SAY("file"); }
void log_file_none(void) { SAY("nofile"); }
void discord_init(void) { SAY("discord"); }
void playtime_init(void) { SAY("playtime"); }
void rt_boot(void) { const RtConfig *c = rt_config(); SAY("boot%d:%s,%s,%s,%s", c->boot, c->exefs, c->romfs, c->profile, c->gpu ? c->gpu : "-"); }
void rt_boot_plugin_init(void) { SAY("plugins:%s", rt_config()->plugin_init); }

#define FIRST "mem 'version: SLOPPY ADDITIONS fork 9.9, game 1.4.3' wait30000 crash trace=svc prof "
#ifdef _WIN32
#define RTLD "rtld "
#else
#define RTLD ""
#endif
int main(int argc, char **argv) {
    static char out[4096];
    if (getenv("STEPS")) {
        setvbuf(stdout, out, _IOFBF, sizeof out);
        return real_main(argc, argv);
    }
    static const struct { const char *arg, *world; int code; const char *says; } want[] = {
        {"", "", 2, FIRST "folders line "},
        {"play", "", 0, FIRST "folders line " RTLD "window:early lock:beside file discord playtime boot0:E,R,beside,- "},
        {"play", "null tick", 0, FIRST "1ms folders line " RTLD "window:early lock:beside file discord playtime boot0:E,R,beside,null "},
        {"seconds", "", 0, FIRST "folders line " RTLD "window:early lock:beside file discord playtime boot1:E,R,beside,- "},
        {"boot", "", 0, FIRST "folders line " RTLD "lock:beside nofile boot1:E,R,beside,- "},
        {"plugins", "", 0, FIRST "folders line " RTLD "lock:beside nofile plugins:out "},
        {"probe", "nolock busy", 5, FIRST "folders line nofile probe "},
        {"play", "gpu", 2, FIRST "bad "},
        {"play", "busy", 4, FIRST "folders line " RTLD "window:early lock:beside fatal "},
        {"boot", "nolock", 0, FIRST "folders line " RTLD "lock:beside nofile 'warning: cannot lock profile beside; continuing without concurrent startup protection' boot1:E,R,beside,- "},
        {"play", "nolock", 0, FIRST "folders line " RTLD "window:early lock:beside file 'warning: cannot lock profile beside; continuing without concurrent startup protection' discord playtime boot0:E,R,beside,- "},
        {"probe", "old", 5, "mem 'version: SLOPPY ADDITIONS fork 9.9, game 1.4.3' wait30000 'restart: the previous process still runs after 30 s; starting anyway' crash trace=svc prof folders line nofile probe "},
        {"probe", "power", 5, FIRST "'power: OS power throttling off (EcoQoS, timer resolution in the background)' 'power: 8+16: no P-core preference' folders line nofile probe "},
        {"probe", "power refused hybrid", 5, FIRST "'power: OS power throttling: the opt-out was refused' 'power: 8+16; the game's main and render threads and the vk replay, recorder and present threads "
            "prefer the 8 P-core ones (TOTK_PCORE=0 turns it off)' folders line nofile probe "},
        {"probe", "power none nopcore", 5, FIRST "'power: TOTK_PCORE=0: no P-core preference' folders line nofile probe "},
    };
    int bad = 0, n = sizeof want / sizeof *want;
    putenv("STEPS=1");
    for (int i = 0; i < n; i++) {
        char cmd[600], world[100], said[2000];
        snprintf(world, sizeof world, "WORLD=%s", want[i].world), putenv(world);
        snprintf(cmd, sizeof cmd, "\"\"%s\" %s\"", argv[0], want[i].arg);
        FILE *p = popen(cmd, "r");
        said[fread(said, 1, sizeof said - 1, p)] = 0;
        int code = pclose(p);
        if (code != want[i].code || strcmp(said, want[i].says)) printf("%s (%s): exit %d\n %s\nand not exit %d\n %s\n", want[i].arg, want[i].world, code, said, want[i].code, want[i].says), bad++;
    }
    printf("%d starts, %d wrong\n", n, bad);
    return bad != 0;
}
