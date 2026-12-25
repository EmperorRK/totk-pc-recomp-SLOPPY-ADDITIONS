// Fibers and jumps on Linux (platform.h, "fibers" and "jumps"). The System V calling convention has a called function
// keep rbx, rbp, r12 to r15 and the floating-point control state; everything else is the caller's to save.
#include "plat_linux.h"
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>

// ---- fibers: a stack switch of our own, because glibc's swapcontext makes a system call on every switch to carry the
// signal mask, and the game switches often.
// A fiber that is not running has its kept registers on its own stack in the order of Frame, and sp points there.
typedef struct {
    uint32_t mxcsr, x87;
    uint64_t rbx, rbp, r12, r13, r14, r15;
    void (*resume)(void);
} Frame;
_Static_assert(sizeof(Frame) == 64, "fiber_swap pushes this layout");

struct PlatFiber {
    void *sp;
    void *stack;   // its mapping; NULL for a thread's own context
    size_t size;
};

void plat_fiber_swap(void **from_sp, void *to_sp);
void plat_fiber_first(void);
__asm__(".text\n.p2align 4\n.globl plat_fiber_swap\n.type plat_fiber_swap, @function\n"
        "plat_fiber_swap:\n"
        ".cfi_startproc\n"
        "leaq -56(%rsp), %rsp\n"
        ".cfi_adjust_cfa_offset 56\n"
        "stmxcsr (%rsp)\n"
        "fnstcw 4(%rsp)\n"
        "movq %rbx, 8(%rsp)\n"
        "movq %rbp, 16(%rsp)\n"
        "movq %r12, 24(%rsp)\n"
        "movq %r13, 32(%rsp)\n"
        "movq %r14, 40(%rsp)\n"
        "movq %r15, 48(%rsp)\n"
        "movq %rsp, (%rdi)\n"
        "movq %rsi, %rsp\n"        // from here on the other fiber's stack, laid out the same
        "ldmxcsr (%rsp)\n"
        "fldcw 4(%rsp)\n"
        "movq 8(%rsp), %rbx\n"
        "movq 16(%rsp), %rbp\n"
        "movq 24(%rsp), %r12\n"
        "movq 32(%rsp), %r13\n"
        "movq 40(%rsp), %r14\n"
        "movq 48(%rsp), %r15\n"
        "leaq 56(%rsp), %rsp\n"
        ".cfi_adjust_cfa_offset -56\n"
        "ret\n"
        ".cfi_endproc\n.size plat_fiber_swap, .-plat_fiber_swap\n"
        // Where a new fiber's first switch returns to: r12 is its function, r13 the argument. The function has to start
        // with rsp 8 below a multiple of 16, which the call makes so from an aligned one; aligned locals rely on it.
        ".p2align 4\n.globl plat_fiber_first\n.type plat_fiber_first, @function\n"
        "plat_fiber_first:\n"
        ".cfi_startproc\n.cfi_undefined rip\n"   // the outermost frame: stack walks end here
        "andq $-16, %rsp\n"
        "movq %r13, %rdi\n"
        "callq *%r12\n"
        "ud2\n"
        ".cfi_endproc\n.size plat_fiber_first, .-plat_fiber_first\n");

static __thread PlatFiber own;        // the calling thread's own context
static __thread PlatFiber *running;   // the fiber the calling thread runs

PlatFiber *plat_fiber_self(void) {
    own = (PlatFiber){0};
    return running = &own;
}

void plat_fiber_unself(void) { running = NULL; }

PlatFiber *plat_fiber_new(size_t stack, void (*fn)(void *arg), void *arg) {
    size_t page = (size_t)sysconf(_SC_PAGESIZE);
    PlatFiber *f = malloc(sizeof *f);
    if (!f) return NULL;
    // Memory is used as the stack grows. The lowest page stays closed, so an overflow faults and is reported.
    f->size = (stack + page - 1) / page * page + page;
    f->stack = mmap(NULL, f->size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_STACK, -1, 0);
    if (f->stack == MAP_FAILED || mprotect((char *)f->stack + page, f->size - page, PROT_READ | PROT_WRITE)) {
        if (f->stack != MAP_FAILED) munmap(f->stack, f->size);
        free(f);
        return NULL;
    }
    Frame *first = (Frame *)((char *)f->stack + f->size) - 2;   // one Frame of room above, never used
    *first = (Frame){.mxcsr = 0x1f80, .x87 = 0x037f, .r12 = (uint64_t)(uintptr_t)fn, .r13 = (uint64_t)(uintptr_t)arg,
                     .resume = plat_fiber_first};
    f->sp = first;
    return f;
}

// Never inlined: the thread that comes out of the switch may be another one than went in, and code around an inlined
// copy could keep this thread's address of running.
__attribute__((noinline)) void plat_fiber_switch(PlatFiber *to) {
    PlatFiber *from = running;
    running = to;   // on this thread, which runs it from now on
    plat_fiber_swap(&from->sp, to->sp);
}

void plat_fiber_free(PlatFiber *f) {
    if (f && f->stack) munmap(f->stack, f->size);
    free(f);
}

// ---- jumps: the kept registers, the return address, the stack pointer after the return and the control state.
_Static_assert(sizeof(PlatJmp) >= 9 * 8, "the assembly below names its slots by offset");
__asm__(".text\n.p2align 4\n.globl plat_jmp_save\n.type plat_jmp_save, @function\n"
        "plat_jmp_save:\n"
        "movq (%rsp), %rdx\n"
        "leaq 8(%rsp), %rax\n"
        "movq %rdx, (%rdi)\n"
        "movq %rax, 8(%rdi)\n"
        "movq %rbx, 16(%rdi)\n"
        "movq %rbp, 24(%rdi)\n"
        "movq %r12, 32(%rdi)\n"
        "movq %r13, 40(%rdi)\n"
        "movq %r14, 48(%rdi)\n"
        "movq %r15, 56(%rdi)\n"
        "stmxcsr 64(%rdi)\n"
        "fnstcw 68(%rdi)\n"
        "xorl %eax, %eax\n"
        "ret\n"
        ".size plat_jmp_save, .-plat_jmp_save\n"
        ".p2align 4\n.globl plat_jmp_go\n.type plat_jmp_go, @function\n"
        "plat_jmp_go:\n"
        "ldmxcsr 64(%rdi)\n"
        "fldcw 68(%rdi)\n"
        "movq 16(%rdi), %rbx\n"
        "movq 24(%rdi), %rbp\n"
        "movq 32(%rdi), %r12\n"
        "movq 40(%rdi), %r13\n"
        "movq 48(%rdi), %r14\n"
        "movq 56(%rdi), %r15\n"
        "movl $1, %eax\n"
        "movq (%rdi), %rdx\n"
        "movq 8(%rdi), %rsp\n"
        "jmpq *%rdx\n"
        ".size plat_jmp_go, .-plat_jmp_go\n");
