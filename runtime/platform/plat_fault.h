// A copy from memory that may not be there (plat_mem_read), for the two fault handlers (plat_fault_*.c).
// int plat_peek(void *to, const void *from, size_t n) returns 1. A fault on any instruction from plat_peek to
// plat_peek_failed is answered by going on at plat_peek_failed, which returns 0: the copy uses only registers a called
// function may change and never moves the stack, so that one way out is right from everywhere. A good copy costs a few
// nanoseconds, where asking the system to do it costs hundreds.
#pragma once
#include <stddef.h>
#include <stdint.h>

int plat_peek(void *to, const void *from, size_t n);
extern const char plat_peek_failed[];
static inline int plat_peek_faulted(uintptr_t pc) { return pc >= (uintptr_t)plat_peek && pc < (uintptr_t)plat_peek_failed; }

#ifdef _WIN32
#define PEEK_TO "%rcx"
#define PEEK_FROM "%rdx"
#define PEEK_N "%r8"
#define PEEK_LOW "%r8b"
#else
#define PEEK_TO "%rdi"
#define PEEK_FROM "%rsi"
#define PEEK_N "%rdx"
#define PEEK_LOW "%dl"
#endif
// 16 bytes at a time while there are as many, then what the low four bits of the count still ask for. Every size takes one
// access of its own width, so a number that other threads change is never read in halves when it lies aligned.
#define PEEK_STEP(size, load, reg, next) \
    "testb $" #size ", " PEEK_LOW "\njz " #next "f\n" \
    load " (" PEEK_FROM "), " reg "\n" load " " reg ", (" PEEK_TO ")\n" \
    "addq $" #size ", " PEEK_FROM "\naddq $" #size ", " PEEK_TO "\n" #next ":\n"
#define PLAT_PEEK_CODE \
    ".text\n.p2align 4\n.globl plat_peek\n.globl plat_peek_failed\n" \
    "plat_peek:\n" \
    "subq $16, " PEEK_N "\njb 2f\n" \
    "1: movups (" PEEK_FROM "), %xmm0\nmovups %xmm0, (" PEEK_TO ")\n" \
    "addq $16, " PEEK_FROM "\naddq $16, " PEEK_TO "\nsubq $16, " PEEK_N "\njae 1b\n" \
    "2:\n" PEEK_STEP(8, "movq", "%rax", 3) PEEK_STEP(4, "movl", "%eax", 4) PEEK_STEP(2, "movw", "%ax", 5) \
    PEEK_STEP(1, "movb", "%al", 6) \
    "movl $1, %eax\nret\n" \
    "plat_peek_failed:\nxorl %eax, %eax\nret\n"
