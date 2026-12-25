// The crash report on made up crashes: crash <number> [picture] prints the report of one, whose every value comes from the
// number. crash sees to it that each says what crash_reports.txt has for it, one process each, because a report ends its own.
// Some are there in full, of the rest only a sum: to see what changed, print one with the crash.c before and after.
// The pictures: another, another2, one or two more threads crash meanwhile; at-a-lock, one does and the report never ends; itself, the report crashes.
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "crash.h"
#include "host.h"
#include "layout.h"
#include "loadwin.h"
#include "platform/platform.h"
#pragma clang diagnostic ignored "-Wunused-parameter"

int main(int argc, char **argv);
#ifndef THE_MAIN
#define THE_MAIN main                           // whose place the list of names has to know
#endif
typedef unsigned long long U;

// ---- the made up world. Everything lies where it does in every run: the program at EXE, its translated code from CODE on
static const uintptr_t EXE = 0x140000000, CODE = 0x141000000;
static const uint64_t DATA = 0x2000000000ull;   // memory that is there; the page behind it is not
enum { DATA_SIZE = 0x10000, FNS = 40, OURS = 30 };
static uint64_t rnd_state;
static uint64_t rnd(uint64_t n) {
    rnd_state = rnd_state * 6364136223846793005ull + 1442695040888963407ull;
    return (rnd_state >> 33) % n;
}
static int odds(int n) { return !rnd((uint64_t)n); }

const int rt_game_version = 121;
static uint64_t guest[2][FNS];
static LiftedFn host[2][FNS];
int rt_linked_modules(RtModule *out, int max) {
    out[0] = (RtModule){.name = "main", .addrs = guest[0], .fns = host[0], .count = FNS};
    out[1] = (RtModule){.name = "sdk", .addrs = guest[1], .fns = host[1], .count = FNS / 2};
    return 2;
}
static char names[8192];
static uintptr_t ours_at[OURS + 1];
static int has_names;
#define NAMES ((PlatFile *)names)
int plat_exe_path(char *out, size_t room) { snprintf(out, room, "C:\\game\\totk.exe"); return 16; }
PlatFile *plat_file_open(const char *path) { return has_names && !strcmp(path, "C:\\game\\totk.sym") ? NAMES : NULL; }
void plat_file_close(PlatFile *f) {}
int plat_file_id(PlatFile *f, PlatFileId *id) { return memset(id, 0, sizeof *id), id->size = has_names == 6 ? 17 << 20 : (int64_t)strlen(names), has_names != 4; }

const void *plat_file_map(PlatFile *f) { return has_names == 5 ? NULL : names; }
uintptr_t plat_exe_base(void) { return EXE; }
uintptr_t plat_code_start(uintptr_t pc) { return pc >= EXE && pc < CODE + 0x100000 ? pc & ~(uintptr_t)0xff : 0; }
void plat_commit_info(double *ours, double *used, double *most) { *ours = 1234.4, *used = 20000.6, *most = 32000; }
int plat_mem_readable(uint64_t a, uint64_t n) { return a >= DATA && n <= DATA_SIZE && a - DATA <= DATA_SIZE - n; }
int plat_mem_read(uint64_t a, void *out, size_t n) {
    if (a >= EXE + 0x40 && a < CODE + 0x100000) { for (size_t i = 0; i < n; i++) ((uint8_t *)out)[i] = (uint8_t)((a + i) * 37); return 1; }
    return plat_mem_readable(a, n) && memcpy(out, (void *)(uintptr_t)a, n);
}
static const char *said_pc;
const char *hostfn_name(uint64_t a) { return a == 0x7000 ? said_pc : NULL; }
const char *hostfn_name_of_code(uintptr_t start) { return start && !(start >> 8 & 3) ? "nvnQueueFinish" : NULL; }
const char *ldr_describe(uint64_t a, char *out, int n) { return snprintf(out, (size_t)n, "%#llx (main+%#llx)", (U)a, (U)(a & 0xffffff)), out; }
static Cpu cpu;
static int has_cpu;
Cpu *kern_cpu(void) { return has_cpu ? &cpu : NULL; }

// ---- what comes of it
static const char *mode;
static void (*hook)(const PlatCrash *);
static PlatCrash crash, other;
static const char *flight;
static __thread int slept;
void plat_crash_hook(void (*fn)(const PlatCrash *)) { hook = fn; }
static __thread uint32_t thread = 7;
uint32_t plat_thread_id(void) { return thread; }
static HANDLE waits, parked;
void plat_sleep_ms(uint32_t ms) {               // the second thread has said what it saw and waits; a thousand times faster
    if (ms == 1000) SetEvent(parked), Sleep(INFINITE);
    if (ms != 50) { Sleep(0); return; }
    if (!slept++) SetEvent(waits);
    if (mode[1] == 'n') Sleep(1);
}
static DWORD WINAPI second(void *p) { thread = (uint32_t)(uintptr_t)p, hook(&other); return 0; }
PlatThread *plat_thread_new(void (*fn)(void *), void *p, const char *name) { abort(); }
void plat_thread_join(PlatThread *t) { abort(); }
void fs_crash_report(void) {
    rt_logf("  <files>\n");
    if (mode[0] == 'i') hook(&other);
    if (mode[0] == 'a') {
        waits = CreateEventA(NULL, 0, 0, NULL);
        int stuck = !strcmp(mode, "at-a-lock"), n = strcmp(mode, "another2") ? 1 : 2;
        parked = CreateEventA(NULL, 0, 0, NULL);
        for (int i = 0; i < n; i++) CloseHandle(CreateThread(NULL, 0, second, (void *)(uintptr_t)(8 + i), 0, NULL)), WaitForSingleObject(waits, 5000);
        if (stuck) Sleep(INFINITE);
    }
}
void heap_watch_crash_report(void) { rt_logf("  <heaps>\n"); }
void kern_free_cores_note(void) { rt_logf("  <cores>\n"); }
const char *flight_crash(void) { return flight; }
void lw_fatal(const char *msg) {                // shown for as long as the player likes; meanwhile the others stand still
    if (mode[0] == 'a' && WaitForSingleObject(parked, 5000)) rt_logf("<not parked>\n");
    rt_logf("<window%s>\n", msg ? msg : "");
}
_Noreturn void plat_exit(int code) { rt_logf("<exit %d%s>\n", code, slept == 600 ? " after 30 s" : ""), fflush(stderr), ExitProcess(3); }

#ifndef THEIR_LOG
void rt_log_raw(const char *p, size_t n) { fwrite(p, 1, n, stderr); }
void rt_logf(const char *fmt, ...) { va_list ap; va_start(ap, fmt), vfprintf(stderr, fmt, ap), va_end(ap); }
#endif

// ---- one crash
static uintptr_t some_code(void) {
    switch (rnd(7)) {
    case 0: return EXE + 0x40 + rnd(0x20);      // no code lies this early, so nothing before it
    case 1: case 2: return CODE + rnd(0x9000);
    case 3: return (uintptr_t)host[rnd(2)][rnd(FNS / 2)] + rnd(2);
    case 4: return ours_at[rnd(OURS)] + EXE + rnd(3);
    default: return EXE + 0x1000 + rnd(0x8000);
    }
}
static uint64_t some_value(void) {
    switch (rnd(8)) {
    case 0: return rnd(0x20000);
    case 1: return rnd(1 << 30) << 34 | 5;
    case 2: return DATA + DATA_SIZE - rnd(80);
    case 3: return DATA + rnd(40);
    default: return DATA + 0x100 + rnd(12) * 8 + rnd(12);
    }
}
static void put(uint64_t at, uint64_t v, int n) { memcpy((void *)(uintptr_t)at, &v, (size_t)n); }

static void shape(void) {
    uint64_t s = DATA + 0x2000, list = DATA + 0x3000;
    uint32_t n = odds(6) ? 0x401 : (uint32_t)rnd(70), parts = odds(6) ? 5000 : n + (uint32_t)rnd(3);
    cpu.x[30] = MOD_MAIN_BASE + 0xe056d4 + (odds(8) ? 4 : 0), cpu.x[20] = odds(6) ? 16 : s, cpu.x[21] = DATA + 0x38;
    put(s, MOD_MAIN_BASE + 0x45e1218 + (uint64_t)odds(6), 8);
    put(s + 0x78, n, 4), put(s + 0x80, odds(8) ? DATA + DATA_SIZE - 0x78 : list, 8), put(s + 0x190, parts, 4);
    for (uint32_t i = 0; i < n && i < 100; i++) {
        uint64_t name = odds(9) ? DATA + DATA_SIZE - rnd(20) : DATA + 0x8000 + rnd(200) * 16;
        put(list + i * 0x78, rnd(3) * 0x1230, 8), put(list + i * 0x78 + 8, odds(9) ? 0 : name, 8);
    }
}

static void world(uint64_t number) {
    static const char *const what[] = {"access violation", "illegal instruction", "abort"}, *const modules[] = {"nvoglv64.dll", "ucrtbase.dll", "", NULL};
    rnd_state = number * 1000003 + 17;
    for (int i = 0; i < 20; i++) rnd(2);
    uint8_t *data = VirtualAlloc((void *)(uintptr_t)DATA, DATA_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (data != (void *)(uintptr_t)DATA) puts("no room"), exit(2);
    for (int i = 0; i < DATA_SIZE; i++) data[i] = (uint8_t)(i < 0x8000 ? rnd(256) : rnd(20) ? 'a' + rnd(26) : 0);
    // Translated functions, in no order; the game's addresses are
    int order[2 * FNS];
    for (int i = 0; i < 2 * FNS; i++) { int k = (int)rnd((uint64_t)i + 1); order[i] = order[k], order[k] = i; }
    for (int i = 0; i < 2 * FNS; i++) guest[i / FNS][i % FNS] = 0x7100000000ull + (uint64_t)i * 0x40, host[i / FNS][i % FNS] = (LiftedFn)(CODE + 0x100 + (uintptr_t)order[i] * 0x173);
    // Ours, with holes between some
    uintptr_t at = 0x1000;
    has_names = (int)rnd(12);                   // 0: no list; 1, 7: of another program; 2, 3: cut short; 4, 5: it cannot be read; 6: too long
    int n = snprintf(names, sizeof names, "# totk.sym 1 %llx %llX%s\n", (U)((uintptr_t)&THE_MAIN - EXE + (has_names == 1)), (U)((uintptr_t)&hostfn_name - EXE + (has_names == 7)), odds(2) ? " more" : "");
    for (int i = 0; i < OURS; i++) {
        uintptr_t end = at + 0x20 + rnd(0x600);
        n += snprintf(names + n, sizeof names - (size_t)n, i % 5 == 4 ? "%llX %llx ours_%d%0*d\r\n" : "%llx %llx ours_%d%0*d\n", (U)at, (U)end, i, i == 7 ? 250 : 1, 0);
        ours_at[i] = at, at = end + (odds(3) ? rnd(0x100) : 0);
    }
    if (has_names == 2) names[rnd(60)] = 0;
    if (has_names == 3) names[n - 1 - (int)rnd(3)] = 0;
    // The crash
    int w = (int)rnd(3), m = (int)rnd(8);
    crash = (PlatCrash){.what = what[w], .code = 0xc0000005 + (uint32_t)w, .rip = odds(12) ? 0 : some_code(), .offset = rnd(1 << 20), .access = (int[]){-1, 0, 1, 8}[rnd(4)], .addr = some_value(),
                        .module = modules[m < 3 ? m : 3], .has_regs = !odds(5), .frames_left_out = odds(3) ? (int)rnd(9) : 0};
    if (crash.module && !*crash.module && odds(2)) crash.rip = 0;
    if (odds(5)) crash.cxx_type = ".?AVbad_alloc@std@@", crash.cxx_what = odds(2) ? "bad allocation" : NULL;
    for (int i = 0; i < 16; i++) crash.gpr[i] = some_value();
    crash.nframes = odds(3) ? 0 : (int)rnd(33);
    for (int i = 0; i < crash.nframes; i++) crash.frames[i] = some_code(), crash.frame_module[i] = modules[rnd(4) ? 3 : rnd(3)], crash.frame_offset[i] = rnd(1 << 20);
    other = (PlatCrash){.what = "access violation", .rip = some_code(), .access = odds(2) ? -1 : 1, .addr = 0x18, .module = modules[rnd(3) ? 3 : rnd(3)]};
    other.offset = other.module ? 0x77 : other.rip - EXE;
    // The game's side
    has_cpu = !odds(4), said_pc = odds(2) ? "nvnFinish" : NULL;
    for (int i = 0; i < 31; i++) cpu.x[i] = some_value();
    cpu.sp = some_value() & ~(uint64_t)15, cpu.pc = odds(2) ? 0x7000 : 0x7100000040, cpu.x[29] = DATA + 0x1000 + (uint64_t)odds(9) * 4;
    uint64_t f = DATA + 0x1000;
    for (int i = 0, k = (int)rnd(40); i < k; i++, f += 32) put(f, i + 1 < k ? f + 32 : odds(2) ? 0 : odds(2) ? f - (uint64_t)odds(2) * 32 : odds(2) ? f + (64 << 20) + 8 : DATA + DATA_SIZE - 8, 8);
    if (odds(12)) {                             // nothing points anywhere
        for (int i = 0; i < 16; i++) crash.gpr[i] = rnd(1000);
        for (int i = 0; i < 31; i++) cpu.x[i] = rnd(1000);
        cpu.sp = 0;
    }
    if (odds(3)) shape();
    if (odds(2)) flight = "C:\\game\\logs\\flight.csv";
}

// ---- all of them: "== <arguments>" and what comes then
static char said[1 << 16];
static size_t say(const char *exe, const char *args, int *code) {
    char cmd[600];
    snprintf(cmd, sizeof cmd, "\"\"%s\" %s 2>&1\"", exe, args);
    FILE *p = _popen(cmd, "rb");
    size_t n = fread(said, 1, sizeof said, p);
    return *code = _pclose(p), n;
}
static unsigned sum(const char *p, size_t n) {
    unsigned h = 2166136261u;
    while (n--) h = (h ^ (uint8_t)*p++) * 16777619u;
    return h;
}
static int see(const char *exe, const char *args, const char *want, size_t n) {
    int code;
    size_t got = say(exe, args, &code);
    if (got == n && !memcmp(said, want, n) && code == 3) return 1;
    size_t i = 0;
    while (i < got && i < n && said[i] == want[i]) i++;
    while (i && want[i - 1] != '\n') i--;
    printf("crash %s: exit %d; it should say\n%.*s\nand says\n%.*s\n", args, code, (int)strcspn(want + i, "\n"), want + i, (int)strcspn(said + i, "\n"), said + i);
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1) {
        _setmode(2, _O_BINARY);
        mode = argc > 2 ? argv[2] : "";
        world((uint64_t)atoi(argv[1]));
        if (mode[0]) has_cpu = 0;
#ifdef THEIR_LOG
        hook = crash_handler;
#else
        crash_reports_on();
#endif
        hook(&crash);
        puts("it came back");
        return 1;
    }
    char path[600];
    snprintf(path, sizeof path, "%.*scrash_reports.txt", (int)(strlen(__FILE__) - strlen("crash_test.c")), __FILE__);
    FILE *f = fopen(path, "rb");
    static char text[1 << 20];
    if (!f || !fread(text, 1, sizeof text - 1, f)) return printf("%s is not there\n", path), 1;
    fclose(f);
    int bad = 0, n = 0;
    const char *rest = "";
    for (char *p = strstr(text, "== "), *next; p && bad < 3; p = next, n++) {
        char *args = p + 3, *body = strchr(p, '\n');
        *body++ = 0;
        if (!strcmp(args, "sums")) {
            rest = body;
            break;
        }
        next = strstr(body, "\n== ");
        if (next) next++;
        bad += !see(argv[0], args, body, next ? (size_t)(next - body) : strlen(body));
    }
    char args[60];
    unsigned want;
    for (int k; bad < 3 && sscanf(rest, "%x %59[^\n]\n%n", &want, args, &k) == 2; rest += k, n++) {
        size_t len = say(argv[0], args, &(int){0});
        if (sum(said, len) != want) printf("crash %s: another report than before\n", args), bad++;
    }
    printf("%d of %d reports as they should be\n", n - bad, n);
    return bad != 0;
}
