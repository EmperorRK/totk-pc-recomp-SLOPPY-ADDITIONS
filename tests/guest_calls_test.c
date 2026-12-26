// What the translated code calls: the clock's rate, the hook, and the words of the ends the game may come to.
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "host.h"
#include "platform/platform.h"
#define WANT(...) do { if (!(__VA_ARGS__)) printf("line %d: %s\n", __LINE__, #__VA_ARGS__), exit(1); } while (0)
static char said[400];
static int lines;
static jmp_buf out;
static void keep(const char *fmt, va_list ap) { vsnprintf(said, sizeof said, fmt, ap), lines++; }
void rt_log(const char *fmt, ...) { va_list ap; va_start(ap, fmt), keep(fmt, ap), va_end(ap); }
void rt_fatal(const char *fmt, ...) { va_list ap; va_start(ap, fmt), keep(fmt, ap), va_end(ap); longjmp(out, 1); }
const char *ldr_describe(uint64_t a, char *to, int n) { return snprintf(to, (size_t)n, "main+%#llx", (unsigned long long)a), to; }
static uint64_t counter, fn[2];
uint64_t plat_counter(void) { return counter; }
uint64_t plat_counter_hz(void) { return 10000000; }
void res_fn_hit(uint64_t addr, uint64_t x0) { fn[0] = addr, fn[1] = x0; }

int main(void) {
    counter = 10000000;
    WANT(19200000 - rt_ticks() < 2);
    counter = 864000000000ull * 400;            // on for 400 days
    WANT(19200000ull * 86400 * 400 - rt_ticks() < 2);
    WANT(!g_fnprof);
    fnprof_hit(1, 2, 3);
    WANT(fn[0] == 1 && fn[1] == 3);
    rt_fpcr_rmode(3u << 22, 0x10);
    WANT(!strcmp(said, "fpcr: guest code set rounding mode zero (FPCR 0xc00000), in a function called from main+0x10"));
    rt_fpcr_rmode(1u << 22, 0x10);
    WANT(lines == 1);
    static Cpu c;
    c.x[30] = 0x20;
    if (!setjmp(out)) rt_brk(&c, 0x3e8, 0x30);
    WANT(lines == 2 && !strcmp(said, "brk #0x3e8 at main+0x30 (lr main+0x20)"));
    if (!setjmp(out)) rt_udf(&c, 0x40);
    WANT(lines == 3 && !strcmp(said, "undefined instruction at main+0x40 (lr main+0x20)"));
    uint8_t h[32];
    rt_sha256("abc", 3, h);
    WANT(h[0] == 0xba && h[1] == 0x78 && h[31] == 0xad);
    return 0;
}
