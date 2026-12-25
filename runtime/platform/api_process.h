// This process, other programs, and talking to them (plat_process_*.c, plat_ipc_*.c).
#pragma once
#include <stddef.h>
#include <stdint.h>

// ---- this process
_Noreturn void plat_exit(int code);         // now: no other thread goes on and nothing registered with atexit runs
uint32_t plat_process_id(void);
int plat_process_alive(uint32_t pid);       // 1: such a process runs
uint64_t plat_process_cpu_ns(void);         // processor time of all its threads; 0: unknown
uint64_t plat_process_uptime_ns(void);      // since it was started; 0: unknown

// ---- this program again, with the same arguments
// Takes this process's place: whoever started it sees one process that ends with the new one's code.
_Noreturn void plat_reexec(void);
// Starts it beside this process, which then has to end: the new one calls plat_restart_wait before it touches anything
// that both would use. 1: started. The wait returns 1 when the old one has ended, -1 when it has not in time, and 0 when
// there is none.
int plat_restart(void);
int plat_restart_wait(uint32_t timeout_ms);
// Runs it with name=value in its environment, without input, and gives back its exit code, for a part that may crash or
// hang. out gets what it printed, as far as there is room, with a 0 behind it. After timeout_ms (0: never) it is killed.
// What programs that it started print after its end is not waited for. -1: it did not run.
int plat_run_self(const char *env_name, const char *env_value, char *out, size_t cap, uint32_t timeout_ms);

// ---- other programs
#ifdef _WIN32
#define PLAT_EXE_SUFFIX ".exe"
#else
#define PLAT_EXE_SUFFIX ""
#endif
int plat_spawn(const char *const *argv, const char *cwd);   // argv[0] with the rest up to a NULL, in folder cwd, to live on without us; 1: started
// Unpacks a zip, 7z, rar or tar into a folder that exists, with the system's program for that, and waits for it.
// 1: done; 0: err says why not.
int plat_unpack(const char *archive, const char *dest, char *err, size_t cap);

// One that reads what we write and writes what we read, without a window. arg is one argument, or on Windows several with
// spaces between, or NULL.
typedef struct PlatChild PlatChild;
PlatChild *plat_child_start(const char *exe, const char *arg, uint32_t *err);   // NULL: not started; *err, unless err is NULL: the system's number
int plat_child_write(PlatChild *c, const void *data, size_t n);                 // 1: all of it
long plat_child_read(PlatChild *c, void *buf, size_t cap);                      // bytes, waiting for the first; 0 or less: it has ended
void plat_child_stop(PlatChild *c);                                             // kills it

// ---- a program that listens under a name (Discord): \\.\pipe\<name> on Windows; on Linux the socket <name> in
// $DISCORD_IPC_PATH, $XDG_RUNTIME_DIR, $TMPDIR or /tmp, whichever has it first. One thread at a time may use a connection.
typedef struct PlatIpc PlatIpc;
PlatIpc *plat_ipc_connect(const char *name);                         // NULL: nobody listens
int plat_ipc_read(PlatIpc *p, void *buf, size_t n, uint32_t ms);     // bytes, as many as are there; 0: none within ms; -1: the other side is gone
int plat_ipc_write(PlatIpc *p, const void *buf, size_t n);           // 1: all of it
void plat_ipc_close(PlatIpc *p);
