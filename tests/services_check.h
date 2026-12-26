// Shared by the tests of the sound engine and the system services (tests/services_test.py): checks, and what the code
// under test asks of the rest of the port.
#pragma once
#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"

static int checks_failed;
#define CHECK(ok, ...) do { if (!(ok)) { if (checks_failed++ < 12) { printf("%s:%d: ", __func__, __LINE__); printf(__VA_ARGS__); puts(""); } } } while (0)
#define SAME(got, want) do { long long g_ = (long long)(got), w_ = (long long)(want); CHECK(g_ == w_, "%s is %lld (%#llx), wanted %lld", #got, g_, (unsigned long long)g_, w_); } while (0)
#define NEAR(got, want, by) do { double g_ = (got), w_ = (want); CHECK(fabs(g_ - w_) <= (by), "%s is %.9g, wanted %.9g", #got, g_, w_); } while (0)
#define DONE(name) do { printf("%s: %s\n", name, checks_failed ? "FAILED" : "passed"); return checks_failed != 0; } while (0)

// The log's last lines, and rt_fatal: FATAL(statement) is 1 when the statement stops the game; the reason is in fatal_text.
static char log_text[4096], fatal_text[512];
static jmp_buf *fatal_out;
unsigned rt_trace;
void rt_log(const char *f, ...) {
    size_t n = strlen(log_text);
    va_list a;
    va_start(a, f);
    if (n > sizeof log_text / 2) n = 0;
    vsnprintf(log_text + n, sizeof log_text - n - 1, f, a);
    strcat(log_text, "\n");
    va_end(a);
}
static int log_has(const char *text) {   // and forgets everything logged so far
    int found = strstr(log_text, text) != NULL;
    log_text[0] = 0;
    return found;
}
__attribute__((noreturn)) void rt_fatal(const char *f, ...) {
    va_list a;
    va_start(a, f);
    vsnprintf(fatal_text, sizeof fatal_text, f, a);
    va_end(a);
    if (fatal_out) longjmp(*fatal_out, 1);
    printf("the code under test stopped the game: %s\n", fatal_text);
    exit(1);
}
#define FATAL(statement) ({ jmp_buf out_; volatile int hit_ = 0; fatal_out = &out_; if (setjmp(out_)) hit_ = 1; else { statement; } fatal_out = NULL; hit_; })

static uint64_t random_state = 88172645463325252ull;
static inline uint32_t random_bits(void) {
    random_state ^= random_state << 13;
    random_state ^= random_state >> 7;
    random_state ^= random_state << 17;
    return (uint32_t)(random_state >> 16);
}
static inline float random_float(float low, float high) { return low + (high - low) * ((float)random_bits() / 4294967296.0f); }
