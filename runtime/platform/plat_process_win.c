// This process and others on Windows (platform.h, "process", "child processes", "restart").
#include "plat_win.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "plat_process.h"

// ---- this process
void plat_exit(int code) {
    WRITE_COUNTS();
    fflush(stdout);
    fflush(stderr);
    ExitProcess((UINT)code);
}

#ifdef TOTK_PGO_GEN
// A long session must not lose its counts to a crash: every minute they are added to the file and start at 0 again.
int __llvm_profile_write_file(void);
void __llvm_profile_reset_counters(void);
static void save_counts(void *arg) {
    (void)arg;
    for (;; plat_sleep_ms(60000))
        if (!__llvm_profile_write_file()) __llvm_profile_reset_counters();
}
__attribute__((constructor)) static void save_counts_start(void) { plat_thread_spawn(save_counts, NULL, "counts", 0); }
#endif

uint32_t plat_process_id(void) { return GetCurrentProcessId(); }

static uint64_t born(HANDLE process) {
    FILETIME start, end, kernel, user;
    return GetProcessTimes(process, &start, &end, &kernel, &user) ? plat_win_u64(start) : 0;
}

uint64_t plat_process_cpu_ns(void) {
    FILETIME start, end, kernel, user;
    return GetProcessTimes(GetCurrentProcess(), &start, &end, &kernel, &user) ? (plat_win_u64(kernel) + plat_win_u64(user)) * 100 : 0;
}

uint64_t plat_process_uptime_ns(void) {
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    uint64_t from = born(GetCurrentProcess()), to = plat_win_u64(now);
    return from && to > from ? (to - from) * 100 : 0;
}

int plat_process_alive(uint32_t pid) {
    HANDLE h = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : NULL;
    if (!h) return pid && GetLastError() == ERROR_ACCESS_DENIED;   // there, but another user's
    int runs = WaitForSingleObject(h, 0) == WAIT_TIMEOUT;   // an ended process keeps its id while anybody has it open
    CloseHandle(h);
    return runs;
}

// ---- starting programs
typedef struct { wchar_t s[32767]; size_t n; } Line;   // the longest the system takes

static void add_char(Line *l, wchar_t c) {
    if (l->n < sizeof l->s / sizeof *l->s - 1) l->s[l->n] = c;
    l->n++;
}
static int line_end(Line *l) {   // 0: too long
    if (l->n >= sizeof l->s / sizeof *l->s) return 0;
    l->s[l->n] = 0;
    return 1;
}

// Adds an argument in quotes. The program that takes the line apart again reads backslashes as they are, except before a
// quote: there each pair stands for one, and an odd one makes the quote an ordinary character.
static int add_argument(Line *l, const char *argument) {
    Wide w;
    if (!widen(argument, &w)) return 0;
    if (l->n) add_char(l, L' ');
    add_char(l, L'"');
    size_t slashes = 0;
    for (const wchar_t *p = w.s;; p++) {
        if (*p == L'"' || !*p)   // the closing quote counts too
            for (; slashes; slashes--) add_char(l, L'\\');
        if (!*p) break;
        if (*p == L'"') add_char(l, L'\\');
        slashes = *p == L'\\' ? slashes + 1 : 0;
        add_char(l, *p);
    }
    add_char(l, L'"');
    return 1;
}

// This process's environment with name=value in place of what name was. Only the new process sees it. Free it.
static wchar_t *environment_with(const char *name, const char *value) {
    Wide n, v;
    wchar_t *ours = GetEnvironmentStringsW(), *all = NULL;
    if (!ours) return NULL;
    size_t room = 1;
    for (const wchar_t *p = ours; *p; p += wcslen(p) + 1) room += wcslen(p) + 1;
    if (widen(name, &n) && widen(value, &v) && (all = malloc((room + wcslen(n.s) + wcslen(v.s) + 2) * sizeof *all))) {
        size_t k = wcslen(n.s), at = 0;
        for (const wchar_t *p = ours; *p; p += wcslen(p) + 1)
            if (_wcsnicmp(p, n.s, k) || p[k] != L'=') at += wcslen(wcscpy(all + at, p)) + 1;
        at += wcslen(wcscat(wcscat(wcscpy(all + at, n.s), L"="), v.s)) + 1;
        all[at] = 0;   // an empty one ends them
    }
    FreeEnvironmentStringsW(ours);
    return all;
}

// Starts a program that gets the three handles std as its input, output and error and no other handle of ours: without
// the list it would get every inheritable one, also what another thread is making for its own child at this moment, and
// hold a pipe open that its owner has closed.
static HANDLE start_with(wchar_t *line, wchar_t *environment, HANDLE std[3], DWORD flags) {
    char room[256];
    SIZE_T size = sizeof room;
    STARTUPINFOEXW s = {.StartupInfo = {.cb = sizeof s, .dwFlags = STARTF_USESTDHANDLES, .hStdInput = std[0], .hStdOutput = std[1], .hStdError = std[2]},
                        .lpAttributeList = (void *)room};
    HANDLE pass[3];   // each once
    size_t n = 0;
    for (int i = 0; i < 3; i++) {
        size_t k = 0;
        while (k < n && pass[k] != std[i]) k++;
        if (k == n) pass[n++] = std[i];
        SetHandleInformation(std[i], HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    }
    PROCESS_INFORMATION p = {0};
    if (!InitializeProcThreadAttributeList(s.lpAttributeList, 1, 0, &size)) return NULL;
    BOOL ok = UpdateProcThreadAttribute(s.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, pass, n * sizeof *pass, NULL, NULL) &&
              CreateProcessW(NULL, line, NULL, NULL, TRUE, flags | EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT, environment, NULL,
                             &s.StartupInfo, &p);
    DWORD e = GetLastError();
    DeleteProcThreadAttributeList(s.lpAttributeList);
    SetLastError(e);
    if (ok) CloseHandle(p.hThread);
    return ok ? p.hProcess : NULL;
}

// Starts a program without any handle of ours.
static HANDLE start_apart(const wchar_t *program, wchar_t *line, wchar_t *environment, const wchar_t *folder, DWORD flags) {
    STARTUPINFOW s = {.cb = sizeof s};
    PROCESS_INFORMATION p;
    if (!CreateProcessW(program, line, NULL, NULL, FALSE, flags | CREATE_UNICODE_ENVIRONMENT, environment, folder, &s, &p)) return NULL;
    CloseHandle(p.hThread);
    return p.hProcess;
}

static HANDLE nothing(void) { return CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL); }
static void close_handle(HANDLE h) {
    if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h);
}
static wchar_t *own_line(void) { return _wcsdup(GetCommandLineW()); }   // a copy: the system may write into it

int plat_spawn(const char *const *argv, const char *cwd) {
    Wide folder;
    Line *l = calloc(1, sizeof *l);
    int ok = l && argv[0] && widen(cwd, &folder);
    for (int i = 0; ok && argv[i]; i++) ok = add_argument(l, argv[i]);
    HANDLE p = ok && line_end(l) ? start_apart(NULL, l->s, NULL, folder.s, DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP) : NULL;
    free(l);
    close_handle(p);
    return p != NULL;
}

int plat_unpack(const char *archive, const char *dest, char *err, size_t cap) {
    char tar[PLAT_PATH_MAX];
    Wide w;
    UINT n = GetSystemDirectoryW(w.s, WIDE_ROOM);
    if (!n || n >= WIDE_ROOM || !narrow(w.s, -1, tar, sizeof tar - 16)) {
        snprintf(err, cap, "no system folder");
        return 0;
    }
    strcat(tar, "\\tar.exe");
    if (!plat_file_exists(tar)) {
        snprintf(err, cap, "Windows has no tar.exe (Windows 10 1803 or later has one)");
        return 0;
    }
    Line *l = calloc(1, sizeof *l);
    HANDLE p = NULL;
    if (!l || !add_argument(l, tar) || !add_argument(l, "-xf") || !add_argument(l, archive) || !add_argument(l, "-C") || !add_argument(l, dest) || !line_end(l) ||
        !widen(tar, &w))
        snprintf(err, cap, "a path too long");
    else if (!(p = start_apart(w.s, l->s, NULL, NULL, CREATE_NO_WINDOW)))
        snprintf(err, cap, "tar.exe did not start (error %lu)", GetLastError());
    free(l);
    if (!p) return 0;
    DWORD code = 1;
    WaitForSingleObject(p, INFINITE);
    GetExitCodeProcess(p, &code);
    CloseHandle(p);
    if (code) snprintf(err, cap, "tar.exe could not unpack it (exit code %lu)", code);
    return !code;
}

// ---- this program again
void plat_reexec(void) {
    fflush(stdout);
    fflush(stderr);
    STARTUPINFOW s = {.cb = sizeof s};
    PROCESS_INFORMATION p;
    wchar_t *line = own_line();
    if (!line || !CreateProcessW(NULL, line, NULL, NULL, TRUE, 0, NULL, NULL, &s, &p)) {   // with our handles: it takes our place
        fprintf(stderr, "FATAL: re-running the process failed (error %lu)\n", GetLastError());
        ExitProcess(EXIT_NOT_RUN_AGAIN);
    }
    DWORD code = EXIT_NOT_RUN_AGAIN;
    WaitForSingleObject(p.hProcess, INFINITE);
    GetExitCodeProcess(p.hProcess, &code);
    ExitProcess(code);
}

int plat_restart(void) {
    char us[48];
    snprintf(us, sizeof us, "%lu.%llu", GetCurrentProcessId(), (unsigned long long)born(GetCurrentProcess()));
    wchar_t *line = own_line(), *environment = environment_with(RESTARTED_BY, us);
    // Without a console of our own the system would open one for the new process, for as long as it takes to leave it.
    HANDLE p = line && environment ? start_apart(NULL, line, environment, NULL, GetConsoleWindow() ? 0 : CREATE_NO_WINDOW) : NULL;
    free(line);
    free(environment);
    close_handle(p);
    return p != NULL;
}

int plat_restart_wait(uint32_t timeout_ms) {
    char by[48];
    unsigned long pid;
    unsigned long long when;
    if (!plat_getenv(RESTARTED_BY, by, sizeof by)) return 0;
    plat_setenv(RESTARTED_BY, NULL);   // it is not meant for the programs that we start
    if (sscanf(by, "%lu.%llu", &pid, &when) != 2) return 0;
    HANDLE h = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return 0;
    int waited = born(h) != when ? 0 : WaitForSingleObject(h, timeout_ms) == WAIT_OBJECT_0 ? 1 : -1;
    CloseHandle(h);
    return waited;
}

// A pipe whose reading end can be waited on beside other things, which CreatePipe's cannot. The writing end is ordinary.
static int waiting_pipe(HANDLE *reading, HANDLE *writing) {
    static volatile int32_t made;
    wchar_t name[80];
    swprintf(name, 80, L"\\\\.\\pipe\\totk-%lu-%d", GetCurrentProcessId(), plat_inc32(&made));
    *reading = CreateNamedPipeW(name, PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE, PIPE_REJECT_REMOTE_CLIENTS, 1, 0, 1 << 16, 0, NULL);
    if (*reading == INVALID_HANDLE_VALUE) return 0;
    *writing = CreateFileW(name, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (*writing != INVALID_HANDLE_VALUE) return 1;
    CloseHandle(*reading);
    return 0;
}

// Takes what comes out of the pipe until the process ends, or kills it when its time is up. What it wrote before its end
// is still in the pipe then, and is all that counts: a process it has started may hold the pipe open and write on.
static void collect(HANDLE process, HANDLE pipe, uint64_t deadline, char *out, size_t room) {
    OVERLAPPED o = {.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL)};
    char waste[4096];
    size_t have = 0;
    DWORD left = MAXDWORD;   // what may still be taken: anything while it runs
    for (int open = 1, over = 0; left;) {
        uint32_t want = room > have ? (uint32_t)(room - have) : sizeof waste;
        DWORD got = 0;
        if (open && !ReadFile(pipe, room > have ? out + have : waste, want < left ? want : left, NULL, &o))
            open = GetLastError() == ERROR_IO_PENDING;   // or every writer has closed it
        if (!over) {
            uint64_t now = plat_now_ns(), ms = deadline == UINT64_MAX ? INFINITE : now < deadline ? (deadline - now) / 1000000u + 1 : 0;
            HANDLE any[] = {process, o.hEvent};
            // without a writer left only the process's end is worth waiting for
            DWORD r = WaitForMultipleObjects(open ? 2 : 1, any, FALSE, ms < INFINITE ? (DWORD)ms : INFINITE);
            if (r == WAIT_TIMEOUT || (deadline != UINT64_MAX && plat_now_ns() >= deadline)) {
                TerminateProcess(process, 1);
                WaitForSingleObject(process, INFINITE);
                r = WAIT_OBJECT_0;
            }
            over = r == WAIT_OBJECT_0;
            if (over) CancelIoEx(pipe, &o);
        }
        if (open) {
            if (!GetOverlappedResult(pipe, &o, &got, TRUE)) got = 0;
            if (room > have) have += got;
        }
        if (over && left == MAXDWORD) {   // its end was seen just now: count what else is there
            if (!open || !PeekNamedPipe(pipe, NULL, 0, NULL, &left, NULL)) left = 0;
        } else if (over) left = got && got < left ? left - got : 0;
    }
    if (room) out[have] = 0;
    close_handle(o.hEvent);
}

int plat_run_self(const char *env_name, const char *env_value, char *out, size_t cap, uint32_t timeout_ms) {
    uint64_t deadline = timeout_ms ? plat_deadline_ns(timeout_ms * 1000000ull) : UINT64_MAX;
    HANDLE reading, writing, none = nothing(), p = NULL;
    if (!waiting_pipe(&reading, &writing)) reading = writing = NULL;
    wchar_t *line = own_line(), *environment = environment_with(env_name, env_value);
    if (writing && line && environment) p = start_with(line, environment, (HANDLE[]){none, writing, writing}, 0);
    free(line);
    free(environment);
    close_handle(writing);   // only the child has it now
    close_handle(none);
    DWORD code = 0;
    if (p) {
        collect(p, reading, deadline, out, cap ? cap - 1 : 0);
        if (cap == 1) out[0] = 0;
        if (!GetExitCodeProcess(p, &code)) code = (DWORD)-1;
    }
    close_handle(reading);
    close_handle(p);
    return p ? (int)code : -1;
}

// ---- a child that answers on pipes
struct PlatChild { HANDLE process, to, from; };

PlatChild *plat_child_start(const char *exe, const char *arg, uint32_t *err) {
    Line *l = calloc(1, sizeof *l);
    PlatChild *c = calloc(1, sizeof *c);
    HANDLE in = NULL, out = NULL, none = nothing();
    Wide w = {0};
    if (l && c && add_argument(l, exe) && (!arg || widen(arg, &w)) && CreatePipe(&in, &c->to, NULL, 0) && CreatePipe(&c->from, &out, NULL, 0)) {
        if (arg) add_char(l, L' ');
        for (const wchar_t *p = w.s; *p; p++) add_char(l, *p);   // as it is: it may be several
        if (line_end(l)) c->process = start_with(l->s, NULL, (HANDLE[]){in, out, none}, CREATE_NO_WINDOW);
    }
    if (err) *err = c && c->process ? 0 : GetLastError();
    free(l);
    close_handle(in);
    close_handle(out);
    close_handle(none);
    if (c && c->process) return c;
    if (c) {
        close_handle(c->to);
        close_handle(c->from);
    }
    free(c);
    return NULL;
}

void plat_child_stop(PlatChild *c) {
    if (!c) return;
    CloseHandle(c->to);
    CloseHandle(c->from);
    TerminateProcess(c->process, 1);
    CloseHandle(c->process);
    free(c);
}

int plat_child_write(PlatChild *c, const void *data, size_t n) {
    for (DWORD put; n; data = (const char *)data + put, n -= put)
        if (!WriteFile(c->to, data, n < 1u << 30 ? (DWORD)n : 1u << 30, &put, NULL)) return 0;
    return 1;
}
long plat_child_read(PlatChild *c, void *buf, size_t cap) {
    DWORD got;
    return ReadFile(c->from, buf, cap < 1u << 30 ? (DWORD)cap : 1u << 30, &got, NULL) ? (long)got : -1;
}
