// The guest's processor for lifted code: its registers, how lifted functions call each other, and what they ask of the
// runtime. recomp/ emits C against the names in this file, cpu_int.h, cpu_atomic.h, simd.h and simd_fp.h.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define CPU_INLINE static inline __attribute__((always_inline))

// ---------------------------------------------------------------- registers

// Lifted code reaches this from its middle of the first 256 bytes (rt_cpu below), where one signed byte is enough for X0 to
// X30 and SP. The numbers are offsets; recomp/ and the plugin records count on them.
typedef struct __attribute__((aligned(16))) Cpu {
    union {
        uint64_t x[32];                            // 0
        struct { uint64_t x0_x30_[31], sp; };      // SP takes the place of x[31] (248), so copying x copies it too
    };
    uint64_t unused_256_;
    uint64_t pc;               // 264: where an indirect jump goes (rt_dispatch)
    uint64_t nzcv;             // 272: the flags, in bits 31 to 28 as MRS shows them
    uint64_t tpidr, tpidrro;   // 280, 288
    uint64_t excl_addr, excl_val;   // 296, 304: the exclusive monitor (cpu_atomic.h)
    void *thread;              // 312: the RtThread this Cpu belongs to (kern_int.h)
    uint64_t fpcr, fpsr;       // 320, 328: FPSR's flags are not kept up
    uint64_t excl_val_hi;      // 336
    uint64_t replace_depth;    // 344: more than 0 while the thread keeps to lifted functions (replace.h)
    float fp_th_s[4];          // 352, 368: what FP results are compared with (rt_fpcr_threshold)
    double fp_th_d[2];
    __uint128_t fp_arg[3];     // 384: operands on their way to the exact version of a vector operation (simd_fp.h)
    uint8_t unused_432_[80];
    __uint128_t v[32];         // 512
} Cpu;

#define CPU_AT(field, offset) _Static_assert(offsetof(Cpu, field) == (offset), #field " moved")
CPU_AT(sp, 248);
CPU_AT(x[31], 248);
CPU_AT(pc, 264);
CPU_AT(nzcv, 272);
CPU_AT(tpidrro, 288);
CPU_AT(thread, 312);
CPU_AT(fpcr, 320);
CPU_AT(excl_val_hi, 336);
CPU_AT(replace_depth, 344);
CPU_AT(fp_th_s, 352);
CPU_AT(fp_th_d, 368);
CPU_AT(fp_arg, 384);
CPU_AT(v, 512);
#undef CPU_AT
_Static_assert(sizeof(Cpu) == 1024, "the size of a Cpu changed");

// ---------------------------------------------------------------- calls

typedef void (*GuestFn)(Cpu *);   // our own functions that work on a Cpu: host functions, probes

// A lifted function (LiftedFn) takes a pointer to the byte 128 of the Cpu. It is of a type that has no definition, so the
// compiler refuses a mix-up with a Cpu pointer. CPUB makes one, rt_cpu is the way back.
//
// RT_LIFTED_ABI, the same for a whole build (tools/build_game.py --lifted-abi), says how they are called:
//   2: with the System V convention on Windows too, where a call then saves no XMM registers and reserves no stack. The
//      convention allows data below the stack pointer, which exceptions and kern_interrupt.c kern_ap_stub overwrite: such
//      objects need -mno-red-zone, which build_game.py adds.
//   1: with the system's convention; what a compile without flags gets.
//   0: as 1, but with the Cpu's own address. An empty asm statement then keeps the compiler working from byte 128.
#ifndef RT_LIFTED_ABI
#define RT_LIFTED_ABI 1
#endif
#if RT_LIFTED_ABI == 2 && defined(_WIN32) && defined(__x86_64__)
#define RT_LIFTED __attribute__((sysv_abi))
#else
#define RT_LIFTED
#endif
enum { RT_CPU_MIDDLE = 128, RT_CPUB_OFFSET = RT_LIFTED_ABI ? RT_CPU_MIDDLE : 0 };

typedef struct CpuB CpuB;
typedef void RT_LIFTED (*LiftedFn)(CpuB *);

CPU_INLINE CpuB *CPUB(Cpu *c) { return (CpuB *)((char *)c + RT_CPUB_OFFSET); }

CPU_INLINE Cpu *rt_cpu(CpuB *cb) {
    char *middle = (char *)cb + (RT_CPU_MIDDLE - RT_CPUB_OFFSET);
#if RT_LIFTED_ABI == 0
    __asm__("" : "+r"(middle));
#endif
    return (Cpu *)(middle - RT_CPU_MIDDLE);
}

// ---------------------------------------------------------------- what lifted code asks of the runtime

void RT_LIFTED rt_dispatch(CpuB *cb);         // runs the function at c->pc (dispatch.c)
void rt_spin_gate(Cpu *c, uint64_t head);     // one more round of a loop that waits for memory to change (kern_core.c)
void rt_svc(Cpu *c, uint32_t number, uint64_t pc);
void rt_brk(Cpu *c, uint32_t number, uint64_t pc) __attribute__((noreturn));
void rt_udf(Cpu *c, uint64_t pc) __attribute__((noreturn));   // an instruction that does not exist or was not lifted
uint64_t rt_ticks(void);                      // CNTPCT_EL0, 19.2 MHz

// Cache maintenance by address does nothing, except while a mod plugin starts (plugin_init.c): there it brings what was
// written through a second mapping of the page into the first one.
extern void (*rt_plugin_cache_sync)(uint64_t addr);
static inline void rt_cache_sync(uint64_t addr) {
    if (__builtin_expect(rt_plugin_cache_sync != NULL, 0)) rt_plugin_cache_sync(addr);
}

// The start of a function the runtime can watch (`hook` lines, recomp/patches.py): a load and a branch while it does not.
extern volatile int g_fnprof;
void fnprof_hit(uint64_t addr, uint64_t lr, uint64_t x0);
#define FN_ENTER(addr)                                                               \
    do {                                                                             \
        if (__builtin_expect(g_fnprof, 0)) fnprof_hit(addr, c->x[30], c->x[0]);      \
    } while (0)
// The start of the other functions: no code. An execution profile (docs/pgo.md) finds its function by a hash of the
// branches it has before optimisation, so this has the branch of FN_ENTER, on a condition the compiler never sees
// fulfilled.
#define FN_ENTER_OFF                                                                 \
    do {                                                                             \
        if (__builtin_expect(__builtin_object_size(c, 0) != (size_t)-1, 0)) __asm__ volatile(""); \
    } while (0)

// ---------------------------------------------------------------- floating-point mode

enum {
    FPCR_RMODE_SHIFT = 22,     // two bits: to nearest, up, down, to zero
    FPCR_FZ = 1 << 24,         // denormal numbers count as zero
    HOST_DAZ = 0x0040, HOST_RC = 0x6000, HOST_FTZ = 0x8000,   // MXCSR: operands, rounding, results
};

// The quick FP paths of simd_fp.h check a result and the rounding mode with one compare against this threshold. To nearest,
// it is the smallest normal number, the one magnitude besides NaN whose result needs a closer look. In another
// rounding mode it is NaN, which no result passes, so each operation goes the exact way. A Cpu without this call has
// zeros there, which let wrong results pass: every new Cpu and every write of fpcr needs it.
static inline void rt_fpcr_threshold(Cpu *c) {
    int to_nearest = !(c->fpcr >> FPCR_RMODE_SHIFT & 3);
    float s = to_nearest ? __FLT_MIN__ : __builtin_nanf("");
    double d = to_nearest ? __DBL_MIN__ : __builtin_nan("");
    c->fp_th_s[0] = c->fp_th_s[1] = c->fp_th_s[2] = c->fp_th_s[3] = s;
    c->fp_th_d[0] = c->fp_th_d[1] = d;
}

// Makes the host compute as FPCR says: flushing of denormal numbers is on or off with FZ, rounding always to nearest (the exact
// paths switch it for one operation). Called where FPCR changes and where a host thread or fiber starts or resumes
// guest code (hostfn.c rt_call, kern_thread.c).
static inline void rt_fpcr_sync(Cpu *c) {
    rt_fpcr_threshold(c);
#if defined(__x86_64__)
    unsigned now = __builtin_ia32_stmxcsr();
    unsigned wanted = (now & ~(HOST_DAZ | HOST_RC | HOST_FTZ)) | (c->fpcr & FPCR_FZ ? HOST_DAZ | HOST_FTZ : 0);
    if (wanted != now) __builtin_ia32_ldmxcsr(wanted);
#endif
}

// After an MSR FPCR: reports the first directed rounding mode a program sets (guest_calls.c), as those take the slow paths.
void rt_fpcr_rmode(uint64_t fpcr, uint64_t lr);
#define RT_FPCR_NOTE(c, lr)                                                          \
    do {                                                                             \
        if (__builtin_expect((c)->fpcr >> FPCR_RMODE_SHIFT & 3, 0)) rt_fpcr_rmode((c)->fpcr, lr); \
    } while (0)

// ---------------------------------------------------------------- memory

// A guest address is a host address. Accesses need no alignment and may read what was written as another type.
typedef uint8_t __attribute__((may_alias)) u8a;
typedef uint16_t __attribute__((may_alias, aligned(1))) u16u;
typedef uint32_t __attribute__((may_alias, aligned(1))) u32u;
typedef uint64_t __attribute__((may_alias, aligned(1))) u64u;

#define GUEST_LOAD(type, a) (*(const type *)(uintptr_t)(a))
#define GUEST_STORE(type, a, v) (*(type *)(uintptr_t)(a) = (type)(v))
#define LD8(a) GUEST_LOAD(u8a, a)
#define LD16(a) GUEST_LOAD(u16u, a)
#define LD32(a) GUEST_LOAD(u32u, a)
#define LD64(a) GUEST_LOAD(u64u, a)
#define ST8(a, v) GUEST_STORE(u8a, a, v)
#define ST16(a, v) GUEST_STORE(u16u, a, v)
#define ST32(a, v) GUEST_STORE(u32u, a, v)
#define ST64(a, v) GUEST_STORE(u64u, a, v)

#include "cpu_atomic.h"
#include "cpu_int.h"
#ifndef __cplusplus
#include "simd.h"
#endif
