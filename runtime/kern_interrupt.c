// Taking a core away from a thread in the middle of game code. A loop of the game may run for milliseconds without an SVC or an
// indirect call, where a thread looks by itself whether another one wants its core (kern_core.c).
//
// The thread that wants the core stops the other one with the system's means and looks where it stands. If that is in lifted
// code, called from no host function, then it holds no lock of the host, and all it has is in its registers and on its stack. So
// it is sent to kern_ap_stub, which looks to it like a call that changes no register: there it gives its core up, and goes on
// where it was once it has one again.
#include "kern_int.h"

enum { NOT_AGAIN_NS = 1000000 };   // before the same thread is stopped once more
int interrupts_on;
static uintptr_t lifted_from, lifted_to;   // the code of the modules, from the first to the last function's start
static struct { uint64_t sent, taken, in_host, elsewhere, unwanted, failed; } counts;

// ---------------------------------------------------------------- the stub

// It is entered by a jump, at any instruction. First it leaves room for the address to go back to, and below the stack pointer
// what the System V convention lets a function keep there. Nothing may change the flags until they are saved, so the stack
// pointer moves by lea. All that a C function may change is saved: general registers, vector registers, MXCSR. At the end it
// jumps through the room it left, which by then is above the stack pointer again; a ret there would confuse the processor's
// prediction of all returns that follow.
#ifdef _WIN32
#define ROOM "8"
#define FIRST_ARGUMENT "%rcx"
#define UNWIND(line) line "\n"   // what the system needs to walk through this frame
#define TYPE ".def kern_ap_stub; .scl 2; .type 32; .endef\n"
#define SIZE ""
#else
#define ROOM "136"
#define FIRST_ARGUMENT "%rdi"
#define UNWIND(line) ""
#define TYPE ".type kern_ap_stub, @function\n"
#define SIZE ".size kern_ap_stub, . - kern_ap_stub\n"
#endif
#ifdef __AVX__
#define MOVE "vmovdqa"
#define VECTOR "%ymm"
#define CLEAN_UPPER_HALVES "vzeroupper\n"
#else   // for processors without AVX, which do not know the instructions above
#define MOVE "movdqa"
#define VECTOR "%xmm"
#define CLEAN_UPPER_HALVES ""
#endif
#define FOR_VECTORS(line) ".irp n, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15\n" line "\n.endr\n"
__asm__(".text\n.globl kern_ap_stub\n.p2align 4\n" TYPE
        "kern_ap_stub:\n" UNWIND(".seh_proc kern_ap_stub")
        "leaq -" ROOM "(%rsp), %rsp\n" UNWIND(".seh_stackalloc " ROOM)
        "pushfq\n" UNWIND(".seh_stackalloc 8")
        ".irp r, rax, rcx, rdx, rsi, rdi, r8, r9, r10, r11, rbp\n"
        "pushq %\\r\n" UNWIND(".seh_pushreg %\\r")
        ".endr\n"
        "movq %rsp, %rbp\n" UNWIND(".seh_setframe %rbp, 0") UNWIND(".seh_endprologue")
        "subq $576, %rsp\n"          // 32 bytes for the function called, 32 for MXCSR, 512 for the vectors
        "andq $-32, %rsp\n"
        FOR_VECTORS(MOVE " " VECTOR "\\n, 64 + 32 * \\n(%rsp)")
        "stmxcsr 32(%rsp)\n"
        "movl $0x1f80, 36(%rsp)\n"   // C code expects the usual rounding
        "ldmxcsr 36(%rsp)\n"
        "cld\n" CLEAN_UPPER_HALVES
        "leaq 88(%rbp), " FIRST_ARGUMENT "\n"   // the room, above ten registers and the flags
        "call kern_ap_yield\n"
        "ldmxcsr 32(%rsp)\n"
        FOR_VECTORS(MOVE " 64 + 32 * \\n(%rsp), " VECTOR "\\n")
        "movq %rbp, %rsp\n"
        ".irp r, rbp, r11, r10, r9, r8, rdi, rsi, rdx, rcx, rax\n"
        "popq %\\r\n"
        ".endr\n"
        "popfq\n"
        "leaq " ROOM "(%rsp), %rsp\n"
        "jmpq *-" ROOM "(%rsp)\n" UNWIND(".seh_endproc") SIZE);
void kern_ap_stub(void);
void kern_ap_yield(uint64_t *back_to);

// Called by the stub, on the interrupted thread
__attribute__((used)) void kern_ap_yield(uint64_t *back_to) {
    RtThread *t = kern_self;
    *back_to = t->stopped_at;   // at once: from here on this frame looks like a call from there, also to a profiler
    kern_lock();
    t->stopping = 0;
    if (t->preempt && core_better_waits(t) && !interrupt_unwanted(t)) {
        counts.taken++;
        core_give(t);
        core_get(t);
    }
    kern_unlock();
}

// ---------------------------------------------------------------- the one that wants the core

// Between the two, the caller holds the lock and calls nothing that could need what the stopped thread has
static uint64_t where_to_send(RtThread *t, uint64_t at) {
    if (at < lifted_from || at > lifted_to) counts.elsewhere++;
    else if (t->host_depth) counts.in_host++;
    else if (!interrupt_unwanted(t)) {
        t->stopped_at = at;
        t->stopping = 1;
        return (uintptr_t)kern_ap_stub;
    }
    return 0;
}

int interrupt_rival(RtThread *t) {
    RtThread *r = t->rival;
    if (!r || !r->preempt) return 0;   // it left by itself, or will do so without being asked again
    uint64_t now = kern_now_ns();
    if (!r->host || r->stopping || now - r->stop_time < NOT_AGAIN_NS) return 1;
    if (__atomic_load_n(&r->host_depth, __ATOMIC_RELAXED)) {   // no need to stop it for that
        counts.in_host++;
        return 1;
    }
    r->stop_time = now;
    uint64_t at, stack;
    if (!plat_intr_stop(r->host, &at, &stack)) {
        counts.failed++;
        return 1;
    }
    uint64_t to = where_to_send(r, at);
    if (!plat_intr_resume(r->host, to)) {
        r->stopping = 0;
        counts.failed++;
    } else if (to) {
        enum { MOST_LINES = 40 };
        if (counts.sent++ < MOST_LINES)
            rt_log("kernel: interrupt %#x p%d at exe+%#llx rsp %#llx for %#x p%d", r->handle, r->priority,
                   (unsigned long long)(at - plat_exe_base()), (unsigned long long)stack, t->handle, t->priority);
    }
    return 1;
}

// The SDK's spin locks count TLR+0x100 up while they have a lock or try to get one. Whoever took the core of such a thread might
// wait for that same lock, and never give it back. On the Switch the kernel then only sets TLR+0x102, and the SDK calls SVC 0x36
// when it is out of the lock.
int interrupt_unwanted(RtThread *t) {
    uint16_t *state = (uint16_t *)(t->tlr + 0x100);
    if (!kern_inherits || !__atomic_load_n(&state[0], __ATOMIC_RELAXED)) return 0;
    __atomic_store_n(&state[1], 1, __ATOMIC_RELAXED);
    counts.unwanted++;
    return 1;
}

void interrupt_setup(void) {
    RtModule modules[16];
    int n = rt_linked_modules(modules, 16);
    lifted_from = UINTPTR_MAX, lifted_to = 0;
    for (int i = 0; i < n; i++)
        for (uint64_t k = 0; k < modules[i].count; k++) {
            uintptr_t f = (uintptr_t)modules[i].fns[k];
            if (f < lifted_from) lifted_from = f;
            if (f > lifted_to) lifted_to = f;
        }
    // The linker puts all lifted code in one piece. If it did not, code of ours would be taken for it, and with a lock held
    const uintptr_t ours[] = {(uintptr_t)kern_ap_stub, (uintptr_t)kern_checkpoint, (uintptr_t)rt_svc, (uintptr_t)rt_dispatch, (uintptr_t)rt_call};
    interrupts_on = lifted_from < lifted_to;
    for (unsigned i = 0; i < sizeof ours / sizeof *ours; i++)
        if (ours[i] >= lifted_from && ours[i] <= lifted_to) interrupts_on = 0;
    if (!interrupts_on)
        rt_log("kernel: threads are not interrupted: the lifted code range %#llx-%#llx holds host code", (unsigned long long)lifted_from,
               (unsigned long long)lifted_to);
}

void interrupt_log(uint64_t frame) {
    if (!interrupts_on) return;
    kern_lock();
    __typeof__(counts) c = counts;
    kern_unlock();
    rt_log("kernel: frame %llu: %llu threads interrupted, %llu gave their core up there and %llu after a host call; not interrupted: "
           "%llu in a host call, %llu outside game code, %llu in a spin lock, %llu failed",
           (unsigned long long)frame, (unsigned long long)c.sent, (unsigned long long)c.taken, (unsigned long long)core_gave_way_after_host(),
           (unsigned long long)c.in_host, (unsigned long long)c.elsewhere, (unsigned long long)c.unwanted, (unsigned long long)c.failed);
}
