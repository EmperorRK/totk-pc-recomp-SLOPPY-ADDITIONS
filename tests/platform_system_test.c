// Stress test of the platform layer's processes, pipes and system information. Usage and exit codes as
// platform_sync_test.c; tests/platform_test.py runs it, also with planted faults. It starts itself as its children, in
// the way that the environment variable PLATFORM_CHILD or the first argument names. "show" prints what the system says.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE   // RTLD_NEXT
#endif
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#define write_out(p, n) _write(1, p, n)
#else
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#define write_out(p, n) write(1, p, n)
#endif

#include "platform.h"

static double secs = 1.0;
static const char *now_running = "start", *self_path;
static volatile int64_t progress;
static volatile int32_t failures, stop;

#define CHECK(ok, ...) do { \
    if (!(ok) && plat_inc32(&failures) <= 20) { printf("FAIL %s: ", now_running); printf(__VA_ARGS__); puts(""); fflush(stdout); } \
} while (0)

static void watchdog(void *arg) {
    (void)arg;
    int64_t seen = -1;
    for (int still = 0;;) {
        plat_sleep_ms(500);
        int64_t p = plat_add64(&progress, 0);
        still = p == seen ? still + 1 : 0;
        seen = p;
        if (still >= 10) {
            printf("HANG %s: no progress for 5 s\n", now_running);
            fflush(stdout);
            plat_exit(3);
        }
    }
}

enum { GROUP = 4 };
static void crowd(PlatThreadFn fn, int n) {
    PlatThread *t[16];
    plat_xchg32(&stop, 0);
    for (int i = 0; i < n; i++) t[i] = plat_thread_new(fn, (void *)(intptr_t)i, "crowd");
    plat_sleep_ms((uint32_t)(secs * 1000));
    plat_xchg32(&stop, 1);
    for (int i = 0; i < n; i++) plat_thread_join(t[i]);
}

static int open_things(void) {   // what must not grow
#ifdef _WIN32
    DWORD n = 0;
    GetProcessHandleCount(GetCurrentProcess(), &n);
    return (int)n;
#else
    int n = 0;
    DIR *d = opendir("/proc/self/fd");
    while (d && readdir(d)) n++;
    if (d) closedir(d);
    return n;
#endif
}

static void full_self(char *out, size_t cap) { plat_exe_path(out, cap); }

// ---- the children
static void give_up(void *arg) { (void)arg; plat_sleep_ms(8000); plat_exit(74); }   // no child outlives a broken test for long

static int named_child(const char *how) {   // started by plat_run_self
    char block[1024];
    for (size_t i = 0; i < sizeof block; i++) block[i] = (char)('A' + i % 26);
    if (!strcmp(how, "hello")) return fputs("hello", stdout), 7;
    if (!strcmp(how, "error")) return fputs("on stderr", stderr), 0;
    if (!strcmp(how, "delay")) return plat_sleep_ms(40), fputs("hello", stdout), 7;
    if (!strcmp(how, "flood")) {
        for (int i = 0; i < 200; i++) write_out(block, sizeof block);
        return 7;
    }
    if (!strcmp(how, "endless")) for (;;) write_out(block, sizeof block);
    if (!strcmp(how, "hang")) return fputs("before", stdout), fflush(stdout), plat_sleep_ms(6000), 7;
    if (!strcmp(how, "closed")) return fclose(stdout), fclose(stderr), plat_sleep_ms(6000), 7;
    if (!strcmp(how, "late")) {   // writes the rest and ends while the reader is held up
        write_out("h", 1);
        plat_sleep_ms(30);
        char id[20];
        plat_file_write("held.part", id, (size_t)snprintf(id, sizeof id, "%u", plat_process_id()));
        plat_file_replace("held.part", "held");
        while (plat_file_exists("held")) plat_sleep_ms(1);
        return write_out("el", 2), write_out("lo", 2), 7;   // the read that waits takes the first only
    }
    if (!strcmp(how, "parent")) {   // leaves a child of its own that holds the pipe and writes into it
        char me[PLAT_PATH_MAX];
        full_self(me, sizeof me);
        fputs("hello", stdout);
        fflush(stdout);
#ifdef _WIN32
        char line[PLAT_PATH_MAX + 20];
        STARTUPINFOA s = {.cb = sizeof s, .dwFlags = STARTF_USESTDHANDLES, .hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE), .hStdError = GetStdHandle(STD_ERROR_HANDLE)};
        PROCESS_INFORMATION p;
        snprintf(line, sizeof line, "\"%s\" holder", me);
        _putenv_s("PLATFORM_CHILD", "");
        if (!CreateProcessA(NULL, line, NULL, NULL, TRUE, 0, NULL, NULL, &s, &p)) return 8;
#else
        unsetenv("PLATFORM_CHILD");
        if (!fork()) execl(me, me, "holder", (char *)NULL), _exit(1);
#endif
        plat_sleep_ms(60);
        return 7;
    }
    return 9;
}

static int argued_child(int argc, char **argv) {   // the first argument names the way
    const char *how = argv[1];
    if (!strcmp(how, "holder")) {
        for (int i = 0; i < 150; i++) {
            if (write_out("x", 1) != 1) break;
            plat_sleep_ms(10);
        }
        return 0;
    }
    if (!strcmp(how, "echo")) {   // gives back what it gets, until that ends
        char b[70000];
        for (;;) {
#ifdef _WIN32
            DWORD n, k;
            if (!ReadFile(GetStdHandle(STD_INPUT_HANDLE), b, sizeof b, &n, NULL) || !n) return 0;
            for (DWORD at = 0; at < n; at += k) if (!WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), b + at, n - at, &k, NULL)) return 0;
#else
            ssize_t n = read(0, b, sizeof b), k;
            if (n <= 0) return 0;
            for (ssize_t at = 0; at < n; at += k) if ((k = write(1, b + at, (size_t)(n - at))) < 0) return 0;
#endif
        }
    }
    if (!strcmp(how, "bye")) return write_out("bye", 3), 0;
    if (!strcmp(how, "write")) {   // its other arguments and folder, into a file
        char part[600];
        snprintf(part, sizeof part, "%s.part", argv[2]);
        FILE *f = fopen(part, "wb");
        for (int i = 3; f && i < argc; i++) fprintf(f, "%s\n", argv[i]);
        if (f) fprintf(f, "folder %d", plat_file_exists("here.txt")), fclose(f);
        return !plat_file_replace(part, argv[2]);
    }
    if (!strcmp(how, "restart")) {   // the first starts the second and lives on for a while
        int busy, waited = plat_restart_wait(5000);
        char note[600], text[100], left[50];
        snprintf(note, sizeof note, "%s/lock", argv[2]);
        PlatProfileLock *l = plat_profile_lock(note, &busy);
        if (!waited) {
            if (!l || !plat_restart()) return 1;
            plat_sleep_ms(250);
            return 0;
        }
        snprintf(note, sizeof note, "%s/second", argv[2]);
        size_t still = plat_getenv("TOTK_RESTART_WAIT", left, sizeof left);
        plat_file_write_atomic(note, text, (size_t)snprintf(text, sizeof text, "waited %d lock %d told %d", waited, l != NULL, (int)still));
        return 0;
    }
    if (!strcmp(how, "again")) {
        char v[20];
        if (plat_getenv("PLATFORM_AGAIN", v, sizeof v)) return printf("%s %s", v, argv[2]), 42;
        plat_setenv("PLATFORM_AGAIN", "again");
        printf("first ");
        plat_reexec();
    }
    if (!strcmp(how, "code")) return atoi(argv[2]);
    return 9;
}

// ---- this program run again for its answer, by several threads at once
static int is_flood(const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) if (s[i] != (char)('A' + i % 1024 % 26)) return 0;
    return !s[n];
}
static void self_main(void *arg) {
    int first = (int)(intptr_t)arg;
    for (int k = first; !stop || k < first + 7; k++) {   // each kind at least once
        char out[2000];
        memset(out, '!', sizeof out);
        uint64_t t0 = plat_now_ns();
        int code;
        switch (k % 7) {
        case 0:
            code = plat_run_self("PLATFORM_CHILD", "hello", out, sizeof out, 5000);
            CHECK(code == 7 && !strcmp(out, "hello"), "hello: %d %.20s", code, out);
            break;
        case 1:
            code = plat_run_self("PLATFORM_CHILD", "error", out, sizeof out, 0);
            CHECK(code == 0 && !strcmp(out, "on stderr"), "stderr: %d %.20s", code, out);
            break;
        case 2:
            code = plat_run_self("PLATFORM_CHILD", "flood", out, sizeof out, 5000);
            CHECK(code == 7 && is_flood(out, sizeof out - 1), "flood: %d", code);
            char *all = malloc(300 << 10);   // to its last byte, which is still in the pipe when the child has ended
            code = plat_run_self("PLATFORM_CHILD", "flood", all, 300 << 10, 5000);
            CHECK(code == 7 && strlen(all) == 200 << 10 && is_flood(all, 200 << 10), "whole flood: %d, %zu bytes", code, strlen(all));
            free(all);
            break;
        case 3:
            // on a busy machine the child may not have come to print anything by then: that is asked again with more time
            for (uint32_t ms = 150; ms < 3000; ms *= 4) {
                t0 = plat_now_ns();
                code = plat_run_self("PLATFORM_CHILD", k % 2 ? "endless" : "hang", out, 7, ms);
                double went = (double)(plat_now_ns() - t0) / 1e6;
                CHECK(went > ms - 10 && went < ms + 2000, "%u ms ended after %.0f ms", ms, went);
                if (out[0]) break;
            }
            CHECK(code > 0 && code != 7 && !strcmp(out, k % 2 ? "ABCDEF" : "before"), "out of time: %d %.20s", code, out);
            break;
        case 4:
            code = plat_run_self("PLATFORM_CHILD", "closed", NULL, 0, 150);
            CHECK(code > 0 && code != 7 && plat_now_ns() - t0 < 2000000000, "without output: %d after %.0f ms", code, (double)(plat_now_ns() - t0) / 1e6);
            break;
        case 5:
            code = plat_run_self("PLATFORM_CHILD", "parent", out, sizeof out, k % 2 ? 0 : 5000);
            CHECK(code == 7 && !strncmp(out, "hello", 5) && strspn(out + 5, "x") == strlen(out + 5), "parent: %d %.20s", code, out);
            CHECK(plat_now_ns() - t0 < 1300000000, "its child held us up for %.0f ms", (double)(plat_now_ns() - t0) / 1e6);
            break;
        default:
            code = plat_run_self("PLATFORM_CHILD", "delay", out, 1, 0);
            CHECK(code == 7 && !out[0] && out[1] == '!', "room for one: %d", code);
        }
        plat_inc64(&progress);
    }
}
static void test_self(void) {
    int before = open_things();
    crowd(self_main, GROUP);
    CHECK(!getenv("PLATFORM_CHILD"), "the variable is set here too");
    int more = open_things() - before;
    CHECK(more < 12, "%d more handles are open", more);
}

#ifndef _WIN32
static int unasked_children(void) {   // ended ones whose status nobody has taken
    siginfo_t i = {0};
    return !waitid(P_ALL, 0, &i, WEXITED | WNOHANG | WNOWAIT) && i.si_pid;
}
#endif

// ---- output that is written while nobody can read, right before the end
static void late_main(void *arg) {
    char out[100];
    int code = plat_run_self("PLATFORM_CHILD", "late", out, sizeof out, 7000);
    CHECK(code == 7 && !strcmp(out, "hello"), "%d %s", code, out);
    plat_inc32(arg);
}
static void test_late(void) {
#ifdef _WIN32
    volatile int32_t done = 0;
    DWORD id;
    HANDLE t = CreateThread(NULL, 0, (LPTHREAD_START_ROUTINE)(void *)late_main, (void *)&done, 0, &id);
    while (!plat_file_exists("held") && !plat_add32(&done, 0)) plat_sleep_ms(1);
    SuspendThread(t);   // it waits inside run_self
    uint64_t size;
    char *child = (char *)plat_file_read("held", &size);
    plat_file_delete("held");
    for (int i = 0; child && i < 3000 && plat_process_alive((uint32_t)atoi(child)); i++) plat_sleep_ms(1);
    free(child);
    ResumeThread(t);
    WaitForSingleObject(t, INFINITE);
    CloseHandle(t);
#else
    (void)late_main;   // a thread cannot be held up from outside there; the whole flood in test_self has to do
#endif
}

// ---- children on pipes, started by several threads at once
static void child_main(void *arg) {
    int me = (int)(intptr_t)arg;
    char path[PLAT_PATH_MAX];
    static __thread char v[50000], w[50000];
    full_self(path, sizeof path);
    for (int k = 0; !stop; k++) {
        uint32_t err = 99;
        // one that ends by itself: its pipe ends with it, whoever else was started meanwhile
        PlatChild *c = plat_child_start(path, "bye", &err);
        CHECK(c && !err, "no child: %u", err);
        if (!c) return;
        size_t n = 0;
        for (long got; n < 100 && (got = plat_child_read(c, v + n, 100)) > 0;) n += (size_t)got;
        CHECK(n == 3 && !memcmp(v, "bye", 3), "%zu bytes", n);
        plat_child_stop(c);
        c = plat_child_start(path, "echo", &err);
        CHECK(c != NULL, "no child: %u", err);
        for (int r = 0; c && r < 20; r++) {
            size_t size = 1 + (size_t)(k * 7919 + r * 6007 + me) % sizeof v;
            for (size_t i = 0; i < size; i++) v[i] = (char)(i * 3 + (size_t)r);
            CHECK(plat_child_write(c, v, size), "not written");
            for (n = 0; n < size;) {
                long got = plat_child_read(c, w + n, size - n);
                CHECK(got > 0, "the pipe broke");
                if (got <= 0) break;
                n += (size_t)got;
            }
            CHECK(!memcmp(v, w, size), "other bytes came back");
        }
        plat_child_stop(c);
        plat_inc64(&progress);
    }
}
// A pipe that another part of the program is making for a child of its own at this moment, and which any new process would
// get, must not reach ours: its reader would wait for its end as long as ours lives.
static void test_others_pipe(void) {
    char path[PLAT_PATH_MAX], b;
    full_self(path, sizeof path);
#ifdef _WIN32
    HANDLE from, to;
    DWORD n;
    CreatePipe(&from, &to, &(SECURITY_ATTRIBUTES){.nLength = sizeof(SECURITY_ATTRIBUTES), .bInheritHandle = TRUE}, 0);
    PlatChild *c = plat_child_start(path, "echo", NULL);
    CloseHandle(to);
    CHECK(c && !ReadFile(from, &b, 1, &n, NULL), "bytes from nowhere");   // hangs while the child has it
    CloseHandle(from);
#else
    int ends[2];
    CHECK(!pipe(ends), "no pipe");
    PlatChild *c = plat_child_start(path, "echo", NULL);
    close(ends[1]);
    CHECK(c && read(ends[0], &b, 1) == 0, "bytes from nowhere");
    close(ends[0]);
#endif
    plat_child_stop(c);
}
static void test_child(void) {
    uint32_t err = 0;
    test_others_pipe();
    CHECK(!plat_child_start("no-such-program", NULL, &err) && err, "started nothing: %u", err);
    int before = open_things();
    crowd(child_main, GROUP);
#ifndef _WIN32
    CHECK(!unasked_children(), "an ended child stays in the process table");
#endif
    int more = open_things() - before;
    CHECK(more < 12, "%d more handles are open", more);
}

// ---- programs of their own
static int file_is(const char *path, const char *want, double seconds) {
    uint64_t n, end = plat_now_ns() + (uint64_t)(seconds * 1e9);
    for (;; plat_sleep_ms(5)) {
        uint8_t *got = plat_file_read(path, &n);
        int same = got && !strcmp((char *)got, want);
        if (got && !same) printf("  %s holds: %s\n", path, (char *)got);
        free(got);
        if (got) return same;
        if (plat_now_ns() > end) return 0;
        plat_inc64(&progress);
    }
}
#ifndef _WIN32
// In the place of the library's: no thread starts while no_threads is set
static volatile int32_t no_threads;
int pthread_create(pthread_t *t, const pthread_attr_t *with, void *(*fn)(void *), void *arg) {
    typedef int (*Create)(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);
    return no_threads ? EAGAIN : ((Create)dlsym(RTLD_NEXT, "pthread_create"))(t, with, fn, arg);
}
#endif
static void test_spawn(void) {
    char me[PLAT_PATH_MAX], folder[PLAT_PATH_MAX], note[PLAT_PATH_MAX + 40];
    full_self(me, sizeof me);
    plat_file_mkdir_p("a folder");
    plat_file_write("a folder/here.txt", "", 0);
    plat_full_path("a folder", folder, sizeof folder);
    for (int i = 0; i < 6; i++) {
        snprintf(note, sizeof note, "%s/note%d", folder, i);
        const char *argv[] = {me, "write", note, "", "two words", "\"quoted\"", "ends in \\", "a\\\\\"b", "\\\\server\\x y\\", "tab\there", "100%", "\xc3\xa9", NULL};
        CHECK(plat_spawn(argv, folder), "not started");
    }
    for (int i = 0; i < 6; i++) {
        snprintf(note, sizeof note, "%s/note%d", folder, i);
#ifdef _WIN32
        const char *accent = "\xe9";   // main gets its arguments in the system's code page
        if (GetACP() == CP_UTF8) accent = "\xc3\xa9";
#else
        const char *accent = "\xc3\xa9";
#endif
        char want[300];
        snprintf(want, sizeof want, "\ntwo words\n\"quoted\"\nends in \\\na\\\\\"b\n\\\\server\\x y\\\ntab\there\n100%%\n%s\nfolder 1", accent);
        CHECK(file_is(note, want, 5), "wrong arguments or folder");
        plat_file_delete(note);
    }
    const char *missing[] = {"no/such/program", NULL}, *none[] = {NULL}, *good[] = {me, "code", "0", NULL};
    CHECK(!plat_spawn(missing, folder) && !plat_spawn(none, folder) && !plat_spawn(good, "no such folder"), "started nothing");
#ifndef _WIN32
    // Nobody could ask for its status: then it must not start
    snprintf(note, sizeof note, "%s/orphan", folder);
    const char *orphan[] = {me, "write", note, NULL};
    plat_xchg32(&no_threads, 1);
    int started = plat_spawn(orphan, folder);
    plat_xchg32(&no_threads, 0);
    CHECK(!started, "started without a thread that waits for it");
    for (int i = 0; i < 200 && unasked_children(); i++) plat_sleep_ms(10);
    CHECK(!unasked_children() && !plat_file_exists(note), "an ended child stays in the process table");
#endif
    // the restart: the second waits for the first, which holds the lock
    const char *restart[] = {me, "restart", folder, NULL};
    snprintf(note, sizeof note, "%s/second", folder);
    CHECK(plat_spawn(restart, folder) && file_is(note, "waited 1 lock 1 told 0", 8), "the restarted program did not wait");
    plat_file_delete(note);
    CHECK(plat_restart_wait(10) == 0, "waited for nobody");
    char gone[60];
    snprintf(gone, sizeof gone, "%u.%u", plat_process_id(), 12345u);
    plat_setenv("TOTK_RESTART_WAIT", gone);
    CHECK(plat_restart_wait(10) == 0, "waited for another process with the same id");
    plat_setenv("TOTK_RESTART_WAIT", "nonsense");
    CHECK(plat_restart_wait(10) == 0 && !getenv("TOTK_RESTART_WAIT"), "waited for nonsense");
}

// ---- who is alive
static void test_alive(void) {
    char me[PLAT_PATH_MAX];
    full_self(me, sizeof me);
    CHECK(plat_process_alive(plat_process_id()) && !plat_process_alive(0), "this process is not alive");
    CHECK(!plat_process_alive(0xffffffffu) && !plat_process_alive(0x80000001u), "a process that cannot be is alive");
    uint64_t cpu = plat_process_cpu_ns(), up = plat_process_uptime_ns(), t0 = plat_now_ns();
    // a busy machine may give us little of it, so work until there was enough
    while (plat_process_cpu_ns() - cpu < 50000000 && plat_now_ns() - t0 < 4000000000) {}
    uint64_t used = plat_process_cpu_ns() - cpu, went = plat_now_ns() - t0, later = plat_process_uptime_ns() - up;
    CHECK(used >= 50000000 && used < went + 40000000, "%.0f ms of processor time in %.0f ms", (double)used / 1e6, (double)went / 1e6);
    CHECK(up && later + 40000000 > went && later < went + 1000000000, "%.0f ms older after %.0f ms", (double)later / 1e6, (double)went / 1e6);
#ifdef _WIN32
    STARTUPINFOA s = {.cb = sizeof s};
    PROCESS_INFORMATION p;
    char line[PLAT_PATH_MAX + 20];
    snprintf(line, sizeof line, "\"%s\" code 259", me);   // what Windows answers for a process that still runs
    CHECK(CreateProcessA(NULL, line, NULL, NULL, FALSE, 0, NULL, NULL, &s, &p), "no process");
    WaitForSingleObject(p.hProcess, INFINITE);
    CHECK(!plat_process_alive(p.dwProcessId), "an ended process is alive");
#else
    pid_t p = fork();
    if (!p) _exit(3);
    waitpid(p, NULL, 0);
    CHECK(!plat_process_alive((uint32_t)p), "an ended process is alive");
#endif
}

// ---- this program in its own place
static void test_again(void) {
    char cmd[PLAT_PATH_MAX + 40], out[100] = "";
#ifdef _WIN32
    snprintf(cmd, sizeof cmd, "\"\"%s\" again \"x y\"\"", self_path);
    FILE *f = _popen(cmd, "r");
#else
    snprintf(cmd, sizeof cmd, "'%s' again 'x y'", self_path);
    FILE *f = popen(cmd, "r");
#endif
    size_t n = f ? fread(out, 1, sizeof out - 1, f) : 0;
    out[n] = 0;
#ifdef _WIN32
    int code = f ? _pclose(f) : -1;
#else
    int code = f ? WEXITSTATUS(pclose(f)) : -1;
#endif
    CHECK(code == 42 && !strcmp(out, "first again x y"), "%d: %s", code, out);
}

// ---- a connection to another program: this one's other end lives in a thread
#ifdef _WIN32
static HANDLE listen_at(const char *name) {
    char path[200];
    snprintf(path, sizeof path, "\\\\.\\pipe\\%s", name);
    return CreateNamedPipeA(path, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE, 8, 1 << 16, 1 << 16, 0, NULL);
}
static int peer_read(HANDLE h, void *b, int n) { DWORD k; return ReadFile(h, b, (DWORD)n, &k, NULL) ? (int)k : 0; }
static int peer_write(HANDLE h, const void *b, int n) { DWORD k; return WriteFile(h, b, (DWORD)n, &k, NULL) ? (int)k : 0; }
#endif
static char ipc_name[8][40];
static void peer(void *arg) {   // gives back every byte plus one; a 0 makes it wait before it answers, a 255 leave
    const char *name = arg;
    char b[5000];
#ifdef _WIN32
    HANDLE h = listen_at(name);
    plat_inc32((volatile int32_t *)(void *)(ipc_name[name[3] - '0'] + 36));   // it listens
    ConnectNamedPipe(h, NULL);
#else
    struct sockaddr_un at = {.sun_family = AF_UNIX};
    snprintf(at.sun_path, sizeof at.sun_path, "/tmp/%s", name);
    unlink(at.sun_path);
    int l = socket(AF_UNIX, SOCK_STREAM, 0), h;
    bind(l, (struct sockaddr *)&at, sizeof at);
    listen(l, 1);
    plat_inc32((volatile int32_t *)(void *)(ipc_name[name[3] - '0'] + 36));
    h = accept(l, NULL, NULL);
#define peer_read(h, b, n) (int)read(h, b, (size_t)(n))
#define peer_write(h, b, n) (int)send(h, b, (size_t)(n), MSG_NOSIGNAL)
#endif
    for (int n; (n = peer_read(h, b, sizeof b)) > 0;) {
        if ((unsigned char)b[0] == 255) break;
        if (!b[0]) plat_sleep_ms(80);
        for (int i = 0; i < n; i++) b[i]++;
        for (int at = 0, k; at < n; at += k) if ((k = peer_write(h, b + at, n - at)) <= 0) break;
    }
#ifdef _WIN32
    CloseHandle(h);
#else
    close(h);
    close(l);
    unlink(at.sun_path);
#endif
}
static void ipc_main(void *arg) {
    int me = (int)(intptr_t)arg;
    char *name = ipc_name[me];
    volatile int32_t *ready = (void *)(name + 36);
    static __thread unsigned char v[20000], w[20000];
    snprintf(name, 36, "ipc%d-%u", me, plat_process_id());
    CHECK(!plat_ipc_connect(name), "connected to nobody");
    for (int k = 1; !stop; k++) {
        plat_xchg32(ready, 0);
        PlatThread *t = plat_thread_new(peer, name, "peer");
        while (!plat_add32(ready, 0)) plat_yield();
        PlatIpc *p = plat_ipc_connect(name);
        CHECK(p != NULL, "not connected");
        if (!p) return;
        uint64_t t0 = plat_now_ns();
        CHECK(plat_ipc_read(p, w, 10, 20) == 0 && plat_now_ns() - t0 > 15000000 && plat_now_ns() - t0 < 1000000000, "did not wait 20 ms");
        for (int r = 0; r < 20; r++) {
            size_t n = 1 + (size_t)(k * 7919 + r * 6007) % sizeof v, got = 0;
            for (size_t i = 0; i < n; i++) v[i] = (unsigned char)(1 + (i + (size_t)r) % 200);
            // no more on its way than fits: the peer answers before it reads on
            for (size_t at = 0; at < n; at += 4000) {
                size_t part = n - at < 4000 ? n - at : 4000;
                CHECK(plat_ipc_write(p, v + at, part), "not written");
                for (size_t end = at + part; got < end;) {
                    int k2 = plat_ipc_read(p, w + got, sizeof w - got, 3000);
                    CHECK(k2 > 0, "no answer: %d", k2);
                    if (k2 <= 0) break;
                    got += (size_t)k2;
                }
            }
            CHECK(got == n, "%zu of %zu bytes", got, n);
            for (size_t i = 0; i < n && got == n; i++) if (w[i] != v[i] + 1) { CHECK(0, "byte %zu is wrong", i); break; }
        }
        unsigned char zero = 0, leave = 255, one = 0;
        plat_ipc_write(p, &zero, 1);   // a wait that is given up must not lose what comes after
        CHECK(plat_ipc_read(p, &one, 1, 5) == 0, "an answer before its time");
        CHECK(plat_ipc_read(p, &one, 1, 3000) == 1 && one == 1, "a late answer is lost");
        plat_ipc_write(p, &leave, 1);
        CHECK(plat_ipc_read(p, &one, 1, 3000) == -1, "the other side has left unnoticed");
        plat_ipc_close(p);
        plat_thread_join(t);
        plat_inc64(&progress);
    }
}
static void test_ipc(void) {
    int before = open_things();
    crowd(ipc_main, GROUP);
    CHECK(open_things() - before < 12, "%d more handles are open", open_things() - before);
    plat_ipc_close(NULL);
}

// ---- what the system says
static void test_facts(void) {
    char a[PLAT_PATH_MAX], b[PLAT_PATH_MAX];
    wchar_t w[PLAT_PATH_MAX];
    uintptr_t base = 0;
    CHECK(plat_exe_path(a, sizeof a) && plat_file_exists(a) && plat_path_absolute(a) && !plat_exe_path(b, 5), "path %s", a);
    CHECK(plat_module_of((uintptr_t)test_facts, b, sizeof b, &base) && base == plat_exe_base() && !strcmp(b, plat_last_sep(a) + 1), "module %s", b);
    CHECK(!plat_module_of(16, b, sizeof b, &base), "a module at 16");
    CHECK(plat_exe_dir_wide(w, PLAT_PATH_MAX) && (w[wcslen(w) - 1] == '/' || w[wcslen(w) - 1] == '\\') && !plat_exe_dir_wide(w, 4), "folder");
    CHECK(plat_setenv("PLATFORM_X", "h\xc3\xa9") && plat_getenv("PLATFORM_X", b, sizeof b) > 0 && getenv("PLATFORM_X"), "variable");
    CHECK(plat_setenv("PLATFORM_X", "12345") && plat_getenv("PLATFORM_X", b, 5) == 0 && plat_getenv("PLATFORM_X", b, 6) == 5, "variable's room");
    CHECK(plat_setenv("PLATFORM_X", NULL) && !plat_getenv("PLATFORM_X", b, sizeof b) && !getenv("PLATFORM_X"), "variable stays");
    unsigned char r[2][64] = {{0}};
    CHECK(plat_random(r[0], 64) && plat_random(r[1], 64) && memcmp(r[0], r[1], 64) && plat_random(r, 0), "random");
    int seen = 0;
    for (int i = 0; i < 64; i++) seen |= r[0][i] ? 1 << i % 4 : 0;
    CHECK(seen == 15, "random bytes left out");
    CHECK(plat_os_version(a, sizeof a) && strlen(a) > 5, "version %s", a);
    CHECK(!plat_open_url("http://example.org") && !plat_open_url("calc.exe") && !plat_open_folder("no such folder"), "opened something");
    CHECK(!plat_lib_open("no-such-library-anywhere"), "a library that is not there");
    plat_lib_error(a, sizeof a);
    CHECK(strlen(a) > 3 && !plat_lib_sym(NULL, "x"), "library error %s", a);
    CHECK(!plat_font_path("en", a, sizeof a) && (!plat_font_path("ja", a, sizeof a) || plat_file_exists(a)), "font %s", a);
#ifdef _WIN32
    void *lib = plat_lib_open("version.dll");
    int width, height;
    CHECK(lib && plat_lib_sym(lib, "GetFileVersionInfoW") && !plat_lib_sym(lib, "NoSuchCall"), "library");
    CHECK(plat_font_path("ja", a, sizeof a) && plat_font_path("zh-Hans", a, sizeof a), "no font");
    CHECK(plat_screen_size(&width, &height) && width >= 640 && height >= 480, "screen");
    CHECK(strlen(plat_ui_language()) >= 2 && strlen(plat_user_locale()) >= 2 && !plat_is_wine(), "language");
#endif
    // the unpacker: a tar of one file, made here
    char tar[2048] = "in the box.txt";
    memcpy(tar + 100, "0000644", 7), memcpy(tar + 108, "0000000", 7), memcpy(tar + 116, "0000000", 7), memcpy(tar + 124, "00000000005", 11);
    memcpy(tar + 136, "00000000000", 11), memset(tar + 148, ' ', 8), tar[156] = '0', memcpy(tar + 257, "ustar\00000", 8), memcpy(tar + 512, "hello", 5);
    unsigned sum = 0;
    for (int i = 0; i < 512; i++) sum += (unsigned char)tar[i];
    snprintf(tar + 148, 8, "%06o", sum);
    plat_file_mkdir_p("a box \xc3\xa9/out");
    plat_file_write("a box \xc3\xa9/the box.tar", tar, sizeof tar);
    int ok = plat_unpack("a box \xc3\xa9/the box.tar", "a box \xc3\xa9/out", a, sizeof a);
#ifndef _WIN32
    if (!ok && strstr(a, "did not start")) return;   // no bsdtar on this machine
#endif
    CHECK(ok && plat_file_size("a box \xc3\xa9/out/in the box.txt") == 5, "not unpacked: %s", a);
    CHECK(!plat_unpack("no such.tar", "a box \xc3\xa9/out", a, sizeof a) && *a, "unpacked nothing");
}

// ---- load
#ifdef _WIN32
static double rested(void) {   // the share of time that no processor worked since the last call, in %
    static uint64_t before[2];
    FILETIME i, k, u;
    GetSystemTimes(&i, &k, &u);
    uint64_t now[2] = {*(uint64_t *)(void *)&i, *(uint64_t *)(void *)&k + *(uint64_t *)(void *)&u};
    double share = now[1] > before[1] ? 100.0 * (double)(now[0] - before[0]) / (double)(now[1] - before[1]) : 0;
    memcpy(before, now, sizeof now);
    return share;
}
#endif
static void burn(void *arg) { (void)arg; while (!stop) {} }
static void test_load(void) {
    static const uint8_t nobody[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    float total, own, heat, gpu, vram;
    PlatLoad *l = plat_load_open(NULL, -1), *other = plat_load_open(nobody, 77);
    plat_cpu_load(l, &total, &own, &heat);
#ifdef _WIN32
    rested();
#endif
    CHECK(total == -1 && own == -1, "a load before there is one: %f %f", total, own);
    plat_gpu_load(l, &gpu, &vram);
    plat_gpu_load(other, &gpu, &vram);
    plat_xchg32(&stop, 0);
    PlatThread *t[2] = {plat_thread_new(burn, NULL, "burn"), plat_thread_new(burn, NULL, "burn")};
    plat_sleep_ms(400);
    plat_cpu_load(l, &total, &own, &heat);
#ifdef _WIN32
    double idle = rested();
    printf("  %.0f %% busy\n", total);
    CHECK(total + idle > 90 && total + idle < 110, "%.0f %% busy, %.0f %% idle", total, idle);
#endif
    float want = 200.0f / (float)plat_cpu_count();
    CHECK(own > want * 0.3f && own < want * 1.6f && total >= own * 0.8f && total <= 100.5f, "%f %% of %f %%, not %f %%", own, total, want);
    plat_xchg32(&stop, 1);
    plat_thread_join(t[0]);
    plat_thread_join(t[1]);
    plat_gpu_load(other, &gpu, &vram);
    CHECK(gpu == -1 && vram == -1, "an adapter that is not there: %f %f", gpu, vram);
    plat_gpu_load(l, &gpu, &vram);
    CHECK(gpu >= -1 && gpu <= 100, "gpu %f", gpu);
    plat_cpu_load(NULL, &total, &own, &heat);
    plat_gpu_load(NULL, &gpu, &vram);
    plat_load_close(l);
    plat_load_close(other);
    plat_load_close(NULL);
}

static void show(void) {
    char a[PLAT_PATH_MAX] = "";
    int w = 0, h = 0;
    float f[5];
    static const char *const langs[] = {"ja", "ko", "zh-Hans", "zh-Hant", "en"};
    printf("ui %s, locale %s, ", plat_ui_language(), plat_user_locale());
    plat_screen_size(&w, &h);
    printf("screen %d x %d, version %d ", w, h, plat_os_version(a, sizeof a));
    printf("%s, wine %d\n", a, plat_is_wine());
    for (int i = 0; i < 5; i++) *a = 0, printf("%s: %d %s\n", langs[i], plat_font_path(langs[i], a, sizeof a), a);
    printf("ngx %d ", plat_ngx_core_path(a, sizeof a));
    printf("%s\n", a);
    fflush(stdout);
    fprintf(stderr, "err %d ", plat_stderr_path(a, sizeof a));
    fprintf(stderr, "%s\n", a);
    PlatLoad *l = plat_load_open(NULL, -1);
    for (int i = 0; i < 3; i++) {
        plat_cpu_load(l, f, f + 1, f + 2);
        plat_gpu_load(l, f + 3, f + 4);
        printf("cpu %.1f own %.1f heat %.1f gpu %.1f vram %.0f\n", f[0], f[1], f[2], f[3], f[4]);
        plat_sleep_ms(700);
    }
}

int main(int argc, char **argv) {
    static const struct { const char *name; void (*fn)(void); } tests[] = {
        {"self", test_self}, {"late", test_late}, {"child", test_child}, {"spawn", test_spawn}, {"alive", test_alive}, {"again", test_again},
        {"ipc", test_ipc}, {"facts", test_facts}, {"load", test_load}};
    self_path = argv[0];
    if (getenv("PLATFORM_CHILD")) return plat_thread_spawn(give_up, NULL, "give up", 0), named_child(getenv("PLATFORM_CHILD"));
    if (argc > 1 && !strcmp(argv[1], "show")) return show(), 0;
    if (argc > 1 && !strchr("0123456789.", argv[1][0])) return plat_thread_spawn(give_up, NULL, "give up", 0), argued_child(argc, argv);
#ifndef _WIN32
    signal(SIGPIPE, SIG_IGN);   // as main.c
#endif
    if (argc > 1) secs = atof(argv[1]);
    plat_thread_spawn(watchdog, NULL, "watchdog", 0);
    for (size_t i = 0; i < sizeof tests / sizeof *tests; i++) {
        if (argc > 2 && strcmp(argv[2], tests[i].name)) continue;
        now_running = tests[i].name;
        int before = failures;
        uint64_t t0 = plat_now_ns();
        tests[i].fn();
        printf("%-10s %s  %.2f s\n", tests[i].name, failures == before ? "ok" : "FAILED", (double)(plat_now_ns() - t0) / 1e9);
        fflush(stdout);
    }
    return failures ? 1 : 0;
}
