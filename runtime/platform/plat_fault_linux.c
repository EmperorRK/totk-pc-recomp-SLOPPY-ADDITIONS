// Faults on Linux: the guarded read, the memory hook and the crash report (platform.h, "virtual memory").
// One handler takes the signals of a faulting instruction, on the thread's signal stack, and is there from the start.
#include "plat_linux.h"
#include <dlfcn.h>
#include <signal.h>
#include <string.h>
#include <ucontext.h>

#include "plat_fault.h"

__asm__(PLAT_PEEK_CODE);

static int (*memory_hook)(uint64_t addr);
static void (*crash_hook)(const PlatCrash *c);

// The module that holds an address: *offset in it, and its file name as platform.h gives it (NULL for this executable, ""
// for none).
static const char *module_of(uintptr_t pc, uintptr_t *offset) {
    Dl_info of_pc, own;
    *offset = pc;
    if (!dladdr((void *)pc, &of_pc) || !of_pc.dli_fname) return "";
    *offset = pc - (uintptr_t)of_pc.dli_fbase;
    if (dladdr((void *)module_of, &own) && own.dli_fbase == of_pc.dli_fbase) return NULL;
    const char *slash = strrchr(of_pc.dli_fname, '/');
    return slash ? slash + 1 : of_pc.dli_fname;
}

static void report(int number, uint64_t addr, long error, const greg_t *regs) {
    static const uint8_t encoding_order[16] = {REG_RAX, REG_RCX, REG_RDX, REG_RBX, REG_RSP, REG_RBP, REG_RSI, REG_RDI,
                                               REG_R8,  REG_R9,  REG_R10, REG_R11, REG_R12, REG_R13, REG_R14, REG_R15};
    PlatCrash c = {.code = (uint32_t)number, .rip = (uintptr_t)regs[REG_RIP], .access = -1, .has_regs = 1};
    c.what = number == SIGSEGV ? "access violation" : number == SIGBUS ? "bus error" : number == SIGILL ? "illegal instruction" : "arithmetic exception";
    c.module = module_of(c.rip, &c.offset);
    if (number == SIGSEGV || number == SIGBUS) {
        c.access = error & 16 ? 8 : error & 2 ? 1 : 0;   // the processor's page-fault bits: fetching, writing
        c.addr = addr;
    }
    for (int i = 0; i < 16; i++) c.gpr[i] = (uint64_t)regs[encoding_order[i]];
    crash_hook(&c);
}

static void on_fault(int number, siginfo_t *info, void *context) {
    greg_t *regs = ((ucontext_t *)context)->uc_mcontext.gregs;
    uint64_t addr = (uint64_t)(uintptr_t)info->si_addr;
    if (plat_peek_faulted((uintptr_t)regs[REG_RIP])) {
        regs[REG_RIP] = (greg_t)(uintptr_t)plat_peek_failed;
        return;
    }
    if (number == SIGSEGV && memory_hook && regs[REG_ERR] & 2) {
        int kept = errno;   // the interrupted code may be about to ask for it
        int again = memory_hook(addr);
        errno = kept;
        if (again) return;
    }
    if (crash_hook) report(number, addr, regs[REG_ERR], regs);
    signal(number, SIG_DFL);   // the instruction runs again, faults again, and the system ends the process
}

__attribute__((constructor)) static void on_fault_from_start(void) {
    struct sigaction a = {.sa_sigaction = on_fault, .sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER};
    static const int numbers[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE};
    for (size_t i = 0; i < sizeof numbers / sizeof *numbers; i++) sigaction(numbers[i], &a, NULL);
    plat_linux_signal_stack();
}

void plat_mem_fault_hook(int (*fn)(uint64_t addr)) { memory_hook = fn; }
void plat_mem_fault_reads(int on) { (void)on; }   // no page here needs a first read to become real
void plat_crash_hook(void (*fn)(const PlatCrash *c)) { crash_hook = fn; }

int plat_mem_read(uint64_t addr, void *out, size_t n) {
    return addr >= 0x10000 && plat_peek(out, (const void *)(uintptr_t)addr, n);   // nothing is mapped so low: no fault
}

// Counted on neither system: a read that asks the system for nothing has no slow case worth a number.
void plat_mem_read_stats(uint64_t *reads, uint64_t *slow, uint64_t *max_ns, int reset) {
    (void)reset;
    *reads = *slow = *max_ns = 0;
}

uintptr_t plat_code_start(uintptr_t pc) {
    (void)pc;   // the dynamic symbols name exported functions only, so the nearest one is often another function
    return 0;
}
