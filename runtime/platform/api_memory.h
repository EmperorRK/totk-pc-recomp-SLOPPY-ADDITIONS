// Address ranges, reads that may fail, faults and the crash report, memory in use (plat_mem_*.c, plat_fault_*.c).
#pragma once
#include <stddef.h>
#include <stdint.h>

// ---- address ranges below 2^39 at places the caller names, in pages of 4 KiB. A range is reserved, which keeps others out
// of it, and then pages of it are committed, which makes them readable and writable. Each returns 1 when it is done.
enum { PLAT_PROT_NONE, PLAT_PROT_READ, PLAT_PROT_RW };
int plat_mem_reserve(uint64_t addr, uint64_t n, int watch);   // 0 also when any of it is taken. watch: for plat_mem_written
int plat_mem_commit(uint64_t addr, size_t n);                 // new pages are 0, committed ones keep what they hold
int plat_mem_decommit(uint64_t addr, uint64_t n);             // what they held is gone
int plat_mem_protect(uint64_t addr, uint64_t n, int prot);    // committed pages only

// What the page at addr is: a PLAT_PROT_ when it is committed, or one of these. *end is where the pages like it end, or
// limit when they go on past it.
enum { PLAT_MEM_FREE = -2, PLAT_MEM_RESERVED = -1 };
int plat_mem_state(uint64_t addr, uint64_t limit, uint64_t *end);

// Which pages of a watched range were written since they were last reported with reset set: up to max addresses, rising.
// Writes by the system on our behalf, such as a file read, count too. UINT64_MAX: nobody watches this range.
uint64_t plat_mem_written(uint64_t addr, uint64_t n, uint64_t *pages, uint64_t max, int reset);

void *plat_mem_alloc(size_t n);                               // zeroed pages anywhere that take memory when first written; for good
void *plat_aligned_alloc(size_t size, size_t align);          // from the heap; for plat_aligned_free
void plat_aligned_free(void *p);

// ---- reading what may not be there
int plat_mem_read(uint64_t addr, void *out, size_t n);        // 1: copied; 0: some of it is not readable. Never a crash
int plat_mem_readable(uint64_t addr, uint64_t n);             // 1: all of it is, at this moment
void plat_mem_read_stats(uint64_t *reads, uint64_t *slow, uint64_t *max_ns, int reset);   // of plat_mem_read; 0: not counted

// ---- faults. A write to a committed page that is not writable goes to the hook before anything else, on the thread that
// writes. The hook returns 1 when the write shall be tried again, 0 when it is a crash. There is one hook.
void plat_mem_fault_hook(int (*fn)(uint64_t addr));
void plat_mem_fault_reads(int on);   // reads go there too, on Windows; set before other threads run

// A crash. Whatever happens in this program's own code is reported at once. A driver or library may raise exceptions that
// it handles itself, so there only what nobody has handled is reported. Windows also reports abort, a wrong argument to
// the C library and a damaged heap, which end a process without a word otherwise.
typedef struct {
    const char *what;                 // "access violation"
    uint32_t code;                    // the exception's or the signal's number
    uintptr_t rip, offset;            // where, and how far into its module that is
    int access;                       // -1, or for a wrong access 0 a read, 1 a write, 8 a jump
    uint64_t addr;                    // of the wrong access
    int nframes;                      // the callers, innermost first; none on Linux. Without a fault frames[0] is rip
    uintptr_t frames[32];
    const char *frame_module[32];     // the module of each, as below
    uintptr_t frame_offset[32];       // how far into it
    int frames_left_out;              // callers in other modules that were passed over, to have room for our own
    const char *module;               // rip's module; NULL: this program; "": none
    const char *cxx_type;             // of a C++ exception from a driver: the mangled name of its type, or NULL
    const char *cxx_what;             // its message, or NULL
    int has_regs;                     // whether the next is filled in
    uint64_t gpr[16];                 // the registers, in the order of PLAT_GPR_NAMES
} PlatCrash;
#define PLAT_GPR_NAMES \
    {"rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15"}
void plat_crash_hook(void (*fn)(const PlatCrash *c));   // fn must end the process
uintptr_t plat_code_start(uintptr_t pc);                // where our function around pc begins; 0: unknown, always on Linux

// ---- how much memory there is and is used. "Commit" is what the system has promised to programs, whether they use it or
// not; Windows refuses more once memory and page files are promised away, Linux promises more than it has.
void plat_mem_info(float *used_mb, float *total_mb, float *proc_mb);                    // physical memory; proc_mb: ours of it
void plat_commit_info(double *proc_mb, double *used_mb, double *limit_mb);              // -1: unknown
void plat_mem_room(uint64_t *commit_room, uint64_t *phys_room);                         // bytes left; UINT64_MAX: unknown or endless
void plat_mem_start_room(uint64_t *room, uint64_t *ram);                                // bytes, once the page files have grown as far as they may; slow
void plat_process_memory(uint64_t *resident, uint64_t *private_bytes);                  // ours in bytes; 0: unknown
