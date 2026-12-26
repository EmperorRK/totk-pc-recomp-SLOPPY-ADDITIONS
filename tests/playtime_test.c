// Runs runtime/playtime.c for playtime_test.py: the whole file with the real platform layer, but with a clock, frames and
// a focus that the test sets, and with files that fail when it says so. Commands come on stdin, one a line; each answers
// with one line:
//   start <seconds> <profile>    the game starts (a new run); <seconds> is --seconds
//   play <ms> <frames> <focus>   the counting thread sleeps for ms, in which the game shows that many frames
//   save                         the game ends
//   fail <what>                  from now on: open, read, write or thread (its start) fails; none
//   hold <file>, let             another program holds the file, on Windows
//   probe                        --probe-playtime
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif
#include "gfx.h"
#include "host.h"
#include "platform/platform.h"

static char failing[16] = "none";
static RtConfig config;
static uint64_t clock_ms, frames;
static int focus, not_counted;
static PlatThreadFn thread;

static PlatFile *open_file(const char *path, int write, int *err) {
    if (strcmp(failing, "open")) return plat_fs_open(path, write, err);
    if (err) *err = PLAT_FS_BUSY;
    return NULL;
}
static int64_t read_part(PlatFile *f, void *to, uint32_t n, uint64_t at) {
    int64_t got = plat_file_pread(f, to, n, at);
    return strcmp(failing, "read") ? got : got / 2;
}
static int write_file(const char *path, const void *data, size_t n) {
    return strcmp(failing, "write") ? plat_file_write_atomic(path, data, n) : 0;
}
static int spawn(PlatThreadFn run, void *arg, const char *name, size_t stack) {
    (void)arg, (void)name, (void)stack;
    if (!strcmp(failing, "thread")) return 0;
    thread = run;
    return 1;
}
static int next_wake(void);
static void sleep_ms(uint32_t ms);

#define plat_fs_open open_file
#define plat_file_pread read_part
#define plat_file_write_atomic write_file
#define plat_thread_spawn spawn
#define plat_thread_priority(prio) ((void)(prio))
#define plat_sleep_ms sleep_ms
#define plat_now_ms() clock_ms
#include "playtime.c"

const RtConfig *rt_config(void) { return &config; }
GfxStats gfx_stats(void) { return (GfxStats){.frames = frames}; }
int gfx_window_focused(void) { return focus; }
void rt_log(const char *format, ...) {
    char text[4096];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof text, format, args);
    va_end(args);
    if (strstr(text, "not counted")) not_counted = 1;
}

static jmp_buf over;
static int asleep;   // the thread has slept before, so a "play" waits for its answer
static void answer(void) {
    uint64_t total = 0, session = 0;
    int known = playtime_get(&total, &session);
    printf("%d %d %d %llu %llu\n", known, thread != NULL, not_counted, (unsigned long long)total, (unsigned long long)session);
    fflush(stdout);
}

static int next_wake(void) {   // does the commands up to the next sleep; 0: no more
    static char line[8192];
#ifdef _WIN32
    static HANDLE held = INVALID_HANDLE_VALUE;
#endif
    while (fgets(line, sizeof line, stdin)) {
        line[strcspn(line, "\r\n")] = 0;
        char *rest = strchr(line, ' ');
        if (rest) *rest++ = 0;
        else rest = line + strlen(line);
        if (!strcmp(line, "play")) {
            uint64_t ms, more;
            if (sscanf(rest, "%llu %llu %d", (unsigned long long *)&ms, (unsigned long long *)&more, &focus) != 3) exit(3);
            clock_ms += ms, frames += more;
            return 1;
        }
        if (!strcmp(line, "start")) {
            static char profile[8192];
            char *end;
            config.seconds = strtod(rest, &end);
            strcpy(profile, *end ? end + 1 : "");
            config.profile = strcmp(profile, "(none)") ? profile : NULL;
            reset();
            thread = NULL, not_counted = 0, frames += 7, clock_ms += 12345;
            playtime_init();
            longjmp(over, 1);
        }
        if (!strcmp(line, "save")) playtime_save();
        else if (!strcmp(line, "fail")) snprintf(failing, sizeof failing, "%s", rest);
#ifdef _WIN32
        else if (!strcmp(line, "hold")) {
            wchar_t wide[2048];
            MultiByteToWideChar(CP_UTF8, 0, rest, -1, wide, 2048);
            held = CreateFileW(wide, GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
            if (held == INVALID_HANDLE_VALUE) exit(4);
        } else if (!strcmp(line, "let")) CloseHandle(held);
#endif
        else if (!strcmp(line, "probe")) printf("%d ", probe_playtime());
        else exit(5);
        answer();
    }
    return 0;
}

static void sleep_ms(uint32_t ms) {
    if (ms != 1000) exit(6);
    if (asleep) answer();
    asleep = 1;
    if (!next_wake()) exit(0);
}

int main(void) {
    setjmp(over);
    // After a start: its answer, then the thread it began, which only comes back with the next start
    static int started;
    if (started++) answer();
    if (thread) {
        asleep = 0;
        thread(NULL);
    }
    while (next_wake()) answer();
    return 0;
}
