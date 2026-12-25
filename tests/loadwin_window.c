// tests/loadwin_window.py: the real loading window (runtime/loadwin.c, loadwin_win.c) behind all others, without focus,
// driven by messages as a player's clicks would. Everything outside it is made up here, the clipboard too.
//   loadwin_window.exe <leave|close|fatal|crash|burst>     prints what happened, one fact a line
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "cfg.h"
#include "host.h"
#include "loadwin.h"
#include "platform/platform.h"
#include "ui_text.h"

static RtConfig config = {.profile = "p"};
const RtConfig *rt_config(void) { return &config; }
int cfg_bool(const char *n) { (void)n; return 0; }
const char *cfg_get(const char *n) { return strcmp(n, "TOTK_BACKGROUND_WINDOW") ? NULL : "1"; }
const int rt_game_version = 143;
const char rt_port_label[] = "test";
const char *menu_text(UiTextId id) {
    switch (id) {
    case UI_LW_VERSION: case UI_LW_COUNT: return "%s of %s";
    case UI_LW_LEFT_ITEMS: case UI_LW_ALSO: return "%s";
    case UI_LW_LEFT_SEC: case UI_LW_LEFT_MIN: case UI_LW_GAME_SEC: case UI_LW_GAME_MIN: return "%d";
    case UI_LW_ELAPSED: return "%d:%02d";
    default: return "text";
    }
}
uint8_t *plat_file_read(const char *p, uint64_t *n) { return (void)p, *n = 0, NULL; }
int plat_file_write_atomic(const char *p, const void *d, size_t n) { return printf("kept %s %.*s", p, (int)n, (const char *)d), 1; }
int plat_clipboard_set(const char *t) { return printf("clipboard %zu %.12s\n", strlen(t), t), 1; }
uint64_t plat_process_uptime_ns(void) { return GetTickCount64() * 1000000ull; }
_Noreturn void plat_exit(int code) { printf("exit %d\n", code), fflush(stdout), ExitProcess(code); }
void plat_mutex_lock(PlatMutex *m) { AcquireSRWLockExclusive((PSRWLOCK)m); }
void plat_mutex_unlock(PlatMutex *m) { ReleaseSRWLockExclusive((PSRWLOCK)m); }
void plat_event_init(PlatEvent *e, int manual, int set) { e->m.p = CreateEventW(NULL, manual, set, NULL); }
void plat_event_set(PlatEvent *e) { SetEvent(e->m.p); }
void plat_event_wait(PlatEvent *e) { WaitForSingleObject(e->m.p, INFINITE); }
static PlatThreadFn thread_fn;
static DWORD WINAPI thread_main(void *a) { return thread_fn(a), 0; }
int plat_thread_spawn(PlatThreadFn f, void *a, const char *n, size_t s) {
    (void)n, (void)s;
    thread_fn = f;
    return CreateThread(NULL, 0, thread_main, a, 0, NULL) != NULL;
}
void rt_log(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    printf("log ");
    vprintf(fmt, a);
    puts("");
    va_end(a);
}

static HWND panel, log_view;
static BOOL CALLBACK find_panel(HWND h, LPARAM l) {
    wchar_t name[64];
    DWORD pid;
    (void)l;
    GetWindowThreadProcessId(h, &pid);
    if (pid == GetCurrentProcessId() && GetClassNameW(h, name, 64) && !wcscmp(name, L"TotKRecompLoading")) panel = h;
    return TRUE;
}
static HWND button[3];   // in the order they were made: close, details, copy
static BOOL CALLBACK find_child(HWND h, LPARAM l) {
    wchar_t name[64];
    int *n = (int *)l;
    GetClassNameW(h, name, 64);
    if (!_wcsicmp(name, L"Edit")) log_view = h;
    else if (*n < 3) button[(*n)++] = h;
    return TRUE;
}
static int height(void) { RECT r; return GetWindowRect(panel, &r) ? r.bottom - r.top : 0; }
static int log_chars(void) { return (int)SendMessageW(log_view, WM_GETTEXTLENGTH, 0, 0); }
static void log_line(const char *s) { if (lw_taking_log) lw_log(s, strlen(s)); }
static uint64_t some(void *ctx) { return ++*(uint64_t *)ctx; }

static DWORD WINAPI closer(void *failure) {   // the player, while lw_fatal waits
    Sleep(400);
    printf("failed: window %d, log open %d\n", IsWindowVisible(panel) != 0, IsWindowVisible(log_view) != 0);
    (void)failure;
    PostMessageW(panel, WM_CLOSE, 0, 0);
    return 0;
}

int main(int argc, char **argv) {
    const char *what = argc > 1 ? argv[1] : "";
    setvbuf(stdout, NULL, _IONBF, 0);
    HWND front = GetForegroundWindow();
    lw_start("early line\n", 11);
    EnumWindows(find_panel, 0);
    int n = 0;
    if (panel) EnumChildWindows(panel, find_child, (LPARAM)&n);
    printf("open %d buttons %d\n", panel != NULL, n);
    if (!panel) return 1;
    uint64_t count = 0;
    lw_begin(LW_FILES), lw_count(LW_FILES, 100, some, &count);
    log_line("second line\n"), log_line("gr\xc3\xbc\xc3\x9f\x65 \xe6\x97\xa5\r\n"), log_line("cut\xe6");
    Sleep(300);
    printf("asked %d chars %d small %d\n", count > 1, log_chars(), !IsWindowVisible(log_view));
    int was = height();
    SendMessageW(button[1], BM_CLICK, 0, 0);
    printf("details %d %d\n", height() > was + 200, IsWindowVisible(log_view) != 0);
    SendMessageW(button[2], BM_CLICK, 0, 0);
    if (!strcmp(what, "burst")) {   // a trace-heavy start: far more than the view keeps
        static char line[1000];
        memset(line, 'x', sizeof line - 2), line[sizeof line - 2] = '\n';
        for (int i = 0; i < 3000; i++) log_line(line);
        Sleep(700);
        int full = log_chars(), first = (int)SendMessageW(log_view, EM_GETFIRSTVISIBLELINE, 0, 0);
        printf("burst %d follows %d\n", full, first > 1000);
        SendMessageW(log_view, WM_VSCROLL, SB_TOP, 0), SendMessageW(log_view, EM_LINESCROLL, 0, 700);
        wchar_t before[64] = {32}, after[64] = {32};
        SendMessageW(log_view, EM_GETLINE, 700, (LPARAM)before);
        log_line("after the scroll\n");
        Sleep(300);
        first = (int)SendMessageW(log_view, EM_GETFIRSTVISIBLELINE, 0, 0);
        SendMessageW(log_view, EM_GETLINE, first, (LPARAM)after);
        printf("cut to %d, reader stays %d, moved up %d\n", log_chars() < full, !wcscmp(before, after), first < 700);
    }
    SendMessageW(button[1], BM_CLICK, 0, 0);
    printf("details closed %d\n", height() == was);
    lw_count_end(LW_FILES), lw_end(LW_FILES), lw_begin(LW_GAME);
    if (!strcmp(what, "close")) {
        SendMessageW(button[0], BM_CLICK, 0, 0);
        Sleep(2000);
        puts("still here");
    } else if (!strcmp(what, "fatal") || !strcmp(what, "crash")) {
        CreateThread(NULL, 0, closer, NULL, 0, NULL);
        lw_fatal(strcmp(what, "crash") ? "no romfs" : NULL);
        puts("back from lw_fatal");
        lw_fatal("again");
    } else {
        lw_game_window();
        Sleep(400);
        printf("gone %d taking %d\n", !IsWindow(panel), lw_taking_log);
    }
    printf("focus left alone %d\n", front == GetForegroundWindow());
    return 0;
}
