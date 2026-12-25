// This process and others on Linux (platform.h, "process", "child processes", "restart").
#include "plat_linux.h"
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "plat_process.h"

extern char **environ;

// ---- this process
void plat_exit(int code) {
    WRITE_COUNTS();
    fflush(stdout);
    fflush(stderr);
    _exit(code);
}

uint32_t plat_process_id(void) { return (uint32_t)getpid(); }

static uint64_t clock_ns(clockid_t clock) {
    struct timespec t;
    return clock_gettime(clock, &t) ? 0 : (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}
uint64_t plat_process_cpu_ns(void) { return clock_ns(CLOCK_PROCESS_CPUTIME_ID); }

// When a process started, in clock ticks since the machine did: the 22nd field of its /proc line. The second, its name
// in brackets, may hold spaces and brackets itself, so the count starts behind the last one. 0 when it is gone.
static uint64_t born(uint32_t pid) {
    char path[40], line[1024];
    snprintf(path, sizeof path, "/proc/%u/stat", pid);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    ssize_t n = fd < 0 ? -1 : read(fd, line, sizeof line - 1);
    if (fd >= 0) close(fd);
    if (n <= 0) return 0;
    line[n] = 0;
    const char *p = strrchr(line, ')');
    for (int field = 2; p && field < 22; field++) p = strchr(p + 1, ' ');
    return p ? strtoull(p, NULL, 10) : 0;
}

uint64_t plat_process_uptime_ns(void) {
    uint64_t ticks = born(plat_process_id()), now = clock_ns(CLOCK_BOOTTIME), from = ticks * (1000000000u / (uint64_t)sysconf(_SC_CLK_TCK));
    return ticks && now > from ? now - from : 0;
}

int plat_process_alive(uint32_t pid) {   // an id above INT_MAX would mean a group of processes
    return pid && pid <= INT_MAX && (!kill((pid_t)pid, 0) || errno == EPERM);
}

// ---- starting programs
// glibc 2.34 can close every descriptor from a number on. The release is linked against an older one and asks at run time;
// without it the new program gets what is not marked close-on-exec.
extern int posix_spawn_file_actions_addclosefrom_np(posix_spawn_file_actions_t *, int) __attribute__((weak));

typedef struct {
    const char *program;        // a path, or a name to look for
    char *const *argv;
    char *const *environment;   // NULL: ours
    const char *folder;         // NULL: ours
    const int *std;             // input, output, error, or NULL for ours
    int apart;                  // in a session of its own: it does not end with our terminal
} Program;

// Starts it with no signal blocked or ignored, whatever this process does with them. 0, or the error.
static int start(const Program *p, pid_t *pid) {
    posix_spawn_file_actions_t files;
    posix_spawnattr_t how;
    sigset_t none, all;
    sigemptyset(&none);
    sigfillset(&all);
    int e = posix_spawn_file_actions_init(&files);
    if (e) return e;
    if ((e = posix_spawnattr_init(&how))) {
        posix_spawn_file_actions_destroy(&files);
        return e;
    }
    posix_spawnattr_setsigmask(&how, &none);
    posix_spawnattr_setsigdefault(&how, &all);
    posix_spawnattr_setflags(&how, (short)(POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF | (p->apart ? POSIX_SPAWN_SETSID : 0)));
    for (int i = 0; p->std && !e && i < 3; i++) e = posix_spawn_file_actions_adddup2(&files, p->std[i], i);
    if (!e && posix_spawn_file_actions_addclosefrom_np) e = posix_spawn_file_actions_addclosefrom_np(&files, 3);
    if (!e && p->folder) e = posix_spawn_file_actions_addchdir_np(&files, p->folder);
    if (!e) e = (strchr(p->program, '/') ? posix_spawn : posix_spawnp)(pid, p->program, &files, &how, p->argv, p->environment ? p->environment : environ);
    posix_spawnattr_destroy(&how);
    posix_spawn_file_actions_destroy(&files);
    return e;
}

static int wait_for(pid_t pid) {   // its status as waitpid gives it, or -1
    int status;
    pid_t got;
    do got = waitpid(pid, &status, 0);
    while (got < 0 && errno == EINTR);
    return got == pid ? status : -1;
}

// Somebody has to ask for the status of a child, or it stays in the process table. A thread that is there before the
// child does it, so that a child nobody waits for is never made.
typedef struct {
    PlatEvent known;
    pid_t pid;   // 0: none came of it
} Orphan;
static void adopt(void *arg) {
    Orphan *o = arg;
    plat_event_wait(&o->known);   // plat_event_set does not touch the event once this can go on (plat_sync_linux.c)
    pid_t pid = o->pid;
    free(o);
    if (pid) wait_for(pid);
}

int plat_linux_start_apart(const char *program, char *const *argv, const char *folder) {
    Orphan *o = calloc(1, sizeof *o);
    if (!o) return 0;
    plat_event_init(&o->known, 0, 0);
    if (!plat_thread_spawn(adopt, o, "adopt", 64 << 10)) return free(o), 0;
    int e = start(&(Program){.program = program, .argv = argv, .folder = folder, .apart = 1}, &o->pid);
    if (e) o->pid = 0;
    plat_event_set(&o->known);
    return !e;
}
int plat_spawn(const char *const *argv, const char *cwd) { return argv[0] && plat_linux_start_apart(argv[0], (char *const *)argv, cwd); }

int plat_unpack(const char *archive, const char *dest, char *err, size_t cap) {   // GNU tar knows neither zip nor 7z nor rar
    char *argv[] = {"bsdtar", "-xf", (char *)archive, "-C", (char *)dest, NULL};
    pid_t pid;
    int e = start(&(Program){.program = argv[0], .argv = argv}, &pid);
    if (e) {
        snprintf(err, cap, "bsdtar did not start (%s); install libarchive's bsdtar", strerror(e));
        return 0;
    }
    int status = wait_for(pid);
    if (status) snprintf(err, cap, "bsdtar could not unpack it (status %d)", status);
    return !status;
}

// ---- this program again
typedef struct { char *text, **argv; } Arguments;

// Our own arguments, as the system keeps them: one after the other, each with its 0.
static int own_arguments(Arguments *a) {
    size_t n = 0, room = 0;
    int fd = open("/proc/self/cmdline", O_RDONLY | O_CLOEXEC), count = 0;
    *a = (Arguments){0};
    for (ssize_t got = 1; fd >= 0 && got > 0; n += got > 0 ? (size_t)got : 0) {
        if (n == room) {
            char *more = realloc(a->text, (room = room * 2 + 4096) + 1);
            if (!more) break;
            a->text = more;
        }
        got = read(fd, a->text + n, room - n);
    }
    if (fd >= 0) close(fd);
    if (n) {
        a->text[n] = 0;
        for (size_t i = 0; i < n; i++) count += !a->text[i];
        a->argv = calloc((size_t)count + 2, sizeof *a->argv);
    }
    char **to = a->argv;
    for (size_t i = 0; to && i < n; i += strlen(a->text + i) + 1) *to++ = a->text + i;
    return a->argv != NULL;
}
static void arguments_free(Arguments *a) {
    free(a->text);
    free(a->argv);
}

// Our environment with name=value in place of what name was. Only the new process sees it. One block: free it.
static char **environment_with(const char *name, const char *value) {
    size_t n = 0, k = strlen(name), at = 0;
    while (environ[n]) n++;
    char **all = malloc((n + 2) * sizeof *all + k + strlen(value) + 2);
    if (!all) return NULL;
    for (size_t i = 0; i < n; i++)
        if (strncmp(environ[i], name, k) || environ[i][k] != '=') all[at++] = environ[i];
    char *own = (char *)(all + n + 2);
    sprintf(own, "%s=%s", name, value);
    all[at] = own;
    all[at + 1] = NULL;
    return all;
}

void plat_reexec(void) {
    Arguments a;
    fflush(stdout);
    fflush(stderr);
    if (own_arguments(&a)) execv("/proc/self/exe", a.argv);
    fprintf(stderr, "FATAL: re-running the process failed (%s)\n", strerror(errno));
    _exit(EXIT_NOT_RUN_AGAIN);
}

static int start_self(const char *name, const char *value, const int *std, pid_t *pid) {
    Arguments a = {0};
    char exe[PATH_MAX], **environment = environment_with(name, value);
    int ok = own_arguments(&a) && environment && plat_exe_path(exe, sizeof exe) &&
             !start(&(Program){.program = exe, .argv = a.argv, .environment = environment, .std = std}, pid);
    free(environment);
    arguments_free(&a);
    return ok;
}

int plat_restart(void) {
    char us[48];
    pid_t pid;
    snprintf(us, sizeof us, "%u.%llu", plat_process_id(), (unsigned long long)born(plat_process_id()));
    return start_self(RESTARTED_BY, us, NULL, &pid);
}

static int process_open(uint32_t pid) { return (int)syscall(SYS_pidfd_open, pid, 0); }   // ready for reading at its end

int plat_restart_wait(uint32_t timeout_ms) {
    const char *by = getenv(RESTARTED_BY);
    unsigned pid = 0;
    unsigned long long when = 0;
    int named = by && sscanf(by, "%u.%llu", &pid, &when) == 2 && when;
    unsetenv(RESTARTED_BY);   // it is not meant for the programs that we start
    int fd = named ? process_open(pid) : -1;   // first, so that what is asked next is about the same process
    if (fd < 0) return 0;
    int waited = 0;
    if (born(pid) == when) {
        uint64_t end = plat_deadline_ns(timeout_ms * 1000000ull);
        do {
            uint64_t now = plat_now_ns(), ms = now < end ? (end - now) / 1000000u + 1 : 0;
            waited = poll(&(struct pollfd){.fd = fd, .events = POLLIN}, 1, ms < INT_MAX ? (int)ms : INT_MAX);
        } while (waited < 0 && errno == EINTR);
        waited = waited > 0 ? 1 : -1;
    }
    close(fd);
    return waited;
}

// Takes what comes out of the pipe until the process ends, or kills it when its time is up. What it wrote before its end
// is still in the pipe then, and is all that counts: a process it has started may hold the pipe open and write on.
// Returns the status, -1 when it cannot be had.
static int collect(pid_t pid, int pipe_end, uint64_t deadline, char *out, size_t room) {
    enum { UNKNOWN = 10 };   // ms between looks where the system has no handle for a process
    int process = process_open((uint32_t)pid), status = -1, over = 0, left = INT_MAX;   // left: what may still be taken
    size_t have = 0;
    char waste[4096];
    for (int open = 1; left > 0;) {
        if (!over) {
            uint64_t now = plat_now_ns(), ms = now >= deadline ? 0 : deadline == UINT64_MAX ? INT_MAX : (deadline - now) / 1000000u + 1;
            if (process < 0 && ms > UNKNOWN) ms = UNKNOWN;
            struct pollfd any[] = {{.fd = open ? pipe_end : -1, .events = POLLIN}, {.fd = process, .events = POLLIN}};   // -1 is passed over
            poll(any, 2, ms < INT_MAX ? (int)ms : INT_MAX);
            int late = plat_now_ns() >= deadline;
            if (late) kill(pid, SIGKILL);   // it is still ours: nobody has asked for its status
            pid_t got = waitpid(pid, &status, late ? 0 : WNOHANG);
            if (got < 0 && errno != EINTR) status = -1;
            over = got == pid || (got < 0 && errno != EINTR);
            if (over && ioctl(pipe_end, FIONREAD, &left)) left = 0;
        }
        size_t want = room > have ? room - have : sizeof waste;
        ssize_t n = !open ? 0 : read(pipe_end, room > have ? out + have : waste, want < (size_t)left ? want : (size_t)left);
        if (n > 0) {
            if (room > have) have += (size_t)n;
            if (over) left -= (int)n;
        } else if (n == 0 || (errno != EAGAIN && errno != EINTR)) {
            open = 0;   // every writer has closed it
            if (over) left = 0;
        } else if (over && errno == EAGAIN) left = 0;
    }
    if (room) out[have] = 0;
    if (process >= 0) close(process);
    return status;
}

int plat_run_self(const char *env_name, const char *env_value, char *out, size_t cap, uint32_t timeout_ms) {
    uint64_t deadline = timeout_ms ? plat_deadline_ns(timeout_ms * 1000000ull) : UINT64_MAX;
    int ends[2], none = open("/dev/null", O_RDONLY | O_CLOEXEC), status = -1;
    pid_t pid;
    if (none < 0 || pipe2(ends, O_CLOEXEC)) {
        if (none >= 0) close(none);
        return -1;
    }
    fcntl(ends[0], F_SETFL, O_NONBLOCK);   // this end only: the child's writes wait for room as they should
    int ok = start_self(env_name, env_value, (int[]){none, ends[1], ends[1]}, &pid);
    close(ends[1]);
    close(none);
    if (ok) status = collect(pid, ends[0], deadline, out, cap ? cap - 1 : 0);
    if (ok && cap == 1) out[0] = 0;
    close(ends[0]);
    return status == -1 ? -1 : WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

// ---- a child that answers on pipes
struct PlatChild { pid_t pid; int to, from; };

PlatChild *plat_child_start(const char *exe, const char *arg, uint32_t *err) {
    int in[2] = {-1, -1}, out[2] = {-1, -1}, none = -1, e;
    char *argv[] = {(char *)exe, (char *)arg, NULL};
    PlatChild *c = malloc(sizeof *c);
    if (!c || pipe2(in, O_CLOEXEC) || pipe2(out, O_CLOEXEC) || (none = open("/dev/null", O_WRONLY | O_CLOEXEC)) < 0) e = c ? errno : ENOMEM;
    else e = start(&(Program){.program = exe, .argv = argv, .std = (int[]){in[0], out[1], none}}, &c->pid);
    if (err) *err = (uint32_t)e;
    int close_now[] = {in[0], out[1], none, e ? in[1] : -1, e ? out[0] : -1};
    for (int i = 0; i < 5; i++)
        if (close_now[i] >= 0) close(close_now[i]);
    if (e) return free(c), NULL;
    c->to = in[1];
    c->from = out[0];
    return c;
}

void plat_child_stop(PlatChild *c) {
    if (!c) return;
    close(c->to);
    close(c->from);
    kill(c->pid, SIGKILL);
    wait_for(c->pid);
    free(c);
}

int plat_child_write(PlatChild *c, const void *data, size_t n) {   // main.c ignores the signal that a dead child's pipe sends
    while (n) {
        ssize_t put = write(c->to, data, n);
        if (put < 0 && errno != EINTR) return 0;
        if (put > 0) data = (const char *)data + put, n -= (size_t)put;
    }
    return 1;
}
long plat_child_read(PlatChild *c, void *buf, size_t cap) {
    ssize_t got;
    do got = read(c->from, buf, cap);
    while (got < 0 && errno == EINTR);
    return got;
}
