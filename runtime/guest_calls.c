// What the translated code calls beside rt_dispatch and rt_svc (cpu.h): the clock, the function hook, and what the game's
// code should never get to.
#include "host.h"
#include "platform/platform.h"
#include "sha256.h"

void rt_sha256(const void *p, size_t n, uint8_t out[32]) { sha256(p, n, out); }

// The Switch counts at 19.2 MHz. Set before main, so that no thread sees half of it
static PlatScale to_ticks;
__attribute__((constructor)) static void clock_set(void) { to_ticks = plat_scale(19200000u, plat_counter_hz()); }
uint64_t rt_ticks(void) { return plat_scaled(to_ticks, plat_counter()); }

// Every function's start comes here while g_fnprof is on: from resolution.c's wish until the game has set its render size
volatile int g_fnprof;
void fnprof_hit(uint64_t addr, uint64_t lr, uint64_t x0) { (void)lr, res_fn_hit(addr, x0); }

// The game never rounded any other way so far. When it does, a line says so, once; it takes effect all the same (simd.h)
void rt_fpcr_rmode(uint64_t fpcr, uint64_t lr) {
    static const char *const ways[] = {"nearest", "+inf", "-inf", "zero"};
    static int said;
    char from[128];
    if (!__atomic_exchange_n(&said, 1, __ATOMIC_RELAXED))
        rt_log("fpcr: guest code set rounding mode %s (FPCR %#llx), in a function called from %s", ways[fpcr >> 22 & 3], (unsigned long long)fpcr, ldr_describe(lr, from, sizeof from));
}

void rt_brk(Cpu *c, uint32_t imm, uint64_t pc) {        // the game gives up
    char at[128], from[128];
    rt_fatal("brk #%#x at %s (lr %s)", imm, ldr_describe(pc, at, sizeof at), ldr_describe(c->x[30], from, sizeof from));
}
void rt_udf(Cpu *c, uint64_t pc) {
    char at[128], from[128];
    rt_fatal("undefined instruction at %s (lr %s)", ldr_describe(pc, at, sizeof at), ldr_describe(c->x[30], from, sizeof from));
}
