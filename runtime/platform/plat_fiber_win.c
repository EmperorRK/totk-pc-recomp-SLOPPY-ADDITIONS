// Fibers and jumps on Windows (platform.h, "fibers" and "jumps").
#include "plat_win.h"
#include <stdlib.h>

// ---- fibers: the system's own, which keep the thread block's stack limits right for exceptions and stack growth.
// FIBER_FLAG_FLOAT_SWITCH makes a switch carry the floating-point control state.
struct PlatFiber {
    void *system;
    void (*fn)(void *arg);
    void *arg;
};

enum { FIRST_COMMIT = 64 << 10 };

static __thread PlatFiber own;   // the calling thread's own context

PlatFiber *plat_fiber_self(void) {
    own.system = IsThreadAFiber() ? GetCurrentFiber() : ConvertThreadToFiberEx(NULL, FIBER_FLAG_FLOAT_SWITCH);
    return own.system ? &own : NULL;
}

void plat_fiber_unself(void) {
    ConvertFiberToThread();
    own.system = NULL;
}

static void WINAPI fiber_run(void *p) {
    PlatFiber *f = p;
    plat_win_stack_guarantee();
    f->fn(f->arg);
}

PlatFiber *plat_fiber_new(size_t stack, void (*fn)(void *arg), void *arg) {
    PlatFiber *f = malloc(sizeof *f);
    if (!f) return NULL;
    f->fn = fn;
    f->arg = arg;
    f->system = CreateFiberEx(FIRST_COMMIT, stack, FIBER_FLAG_FLOAT_SWITCH, fiber_run, f);
    if (f->system) return f;
    free(f);
    return NULL;
}

void plat_fiber_switch(PlatFiber *to) { SwitchToFiber(to->system); }

void plat_fiber_free(PlatFiber *f) {
    if (f) DeleteFiber(f->system);
    free(f);
}

// ---- jumps. The Win64 calling convention has a called function keep rbx, rbp, rsi, rdi, r12 to r15, xmm6 to xmm15 and
// the floating-point control state: those, the return address and the stack pointer after the return are the point to
// come back to. Neither function moves rsp before it leaves, so neither needs unwind data.
_Static_assert(sizeof(PlatJmp) == 32 * 8, "the assembly below names its slots by offset");
#define EACH_XMM(op) op(6, 0) op(7, 16) op(8, 32) op(9, 48) op(10, 64) op(11, 80) op(12, 96) op(13, 112) op(14, 128) op(15, 144)
#define EACH_GPR(op) op(rbx, 160) op(rbp, 168) op(rsi, 176) op(rdi, 184) op(r12, 192) op(r13, 200) op(r14, 208) op(r15, 216)
#define XMM_OUT(n, at) "movups %xmm" #n ", " #at "(%rcx)\n"
#define XMM_IN(n, at) "movups " #at "(%rcx), %xmm" #n "\n"
#define GPR_OUT(r, at) "movq %" #r ", " #at "(%rcx)\n"
#define GPR_IN(r, at) "movq " #at "(%rcx), %" #r "\n"
__asm__(".text\n.p2align 4\n.globl plat_jmp_save\n.def plat_jmp_save; .scl 2; .type 32; .endef\n"
        "plat_jmp_save:\n"
        "movq (%rsp), %rdx\n"       // the return address
        "leaq 8(%rsp), %rax\n"      // rsp once it has returned
        "movq %rdx, 224(%rcx)\n"
        "movq %rax, 232(%rcx)\n"
        "stmxcsr 240(%rcx)\n"
        "fnstcw 244(%rcx)\n" EACH_GPR(GPR_OUT) EACH_XMM(XMM_OUT)
        "xorl %eax, %eax\n"
        "ret\n"
        ".p2align 4\n.globl plat_jmp_go\n.def plat_jmp_go; .scl 2; .type 32; .endef\n"
        "plat_jmp_go:\n"
        "ldmxcsr 240(%rcx)\n"
        "fldcw 244(%rcx)\n" EACH_XMM(XMM_IN) EACH_GPR(GPR_IN)
        "movl $1, %eax\n"
        "movq 224(%rcx), %rdx\n"
        "movq 232(%rcx), %rsp\n"
        "jmpq *%rdx\n");
