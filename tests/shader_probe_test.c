// Test of runtime/gfx_shader_probe.c and probe_census.c: a made-up census and a pretended shader cache and translator, which the
// probe has to pass when they work and to fail for each way in which they do not.
//   shader_probe_test [<fault>]
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#define make_dir(p) _mkdir(p)
#else
#include <sys/stat.h>
#define make_dir(p) mkdir(p, 0777)
#endif
#include "gfx.h"
#include "host.h"
#include "platform/platform.h"
#include "probe_census.h"
#define printf probe_said   // what the probe prints is looked at
#define vprintf probe_vsaid
static int probe_said(const char *f, ...), probe_vsaid(const char *f, va_list a);
#ifndef PROBE_SRC
#define PROBE_SRC "gfx_shader_probe.c"
#endif
#include PROBE_SRC
#undef printf
#undef vprintf

#define CHECK(c, ...) ((c) ? (void)0 : (printf("line %d: ", __LINE__), printf(__VA_ARGS__), printf("\n%s", said), exit(1)))
static char said[8192];
static int probe_vsaid(const char *f, va_list a) { const size_t n = strlen(said); return vsnprintf(said + n, sizeof said - n, f, a); }
static int probe_said(const char *f, ...) {
    va_list a;
    va_start(a, f);
    const int r = probe_vsaid(f, a);
    va_end(a);
    return r;
}

enum { GOOD, MISSING, NO_SPIRV, TWICE, NOT_KEPT, NO_HITS, ANOTHER, ASKS_AGAIN, FAILURES, GONE, TAKES_ALL, TAKES_JOB, THEN_FAILS, THEN_GONE, SHORT, FEW, NO_CODE, NO_CENSUS, NO_ENV, FAULTS };
static int fault;
const int rt_game_version = 143;
void rt_fatal(const char *f, ...) { (void)f; CHECK(0, "gave up"); exit(1); }

// ---- the system
static char here[600];
static int removed, folder_removed;
int plat_exe_path(char *out, size_t cap) { return snprintf(out, cap, "%s/some/where/totk.exe", here); }
int plat_file_exists(const char *p) { FILE *f = fopen(p, "rb"); if (f) fclose(f); return f != NULL; }
int plat_temp_dir(char *out, size_t cap) { snprintf(out, cap, "C:\\tmp"); return 1; }
uint32_t plat_process_id(void) { return 77; }
int plat_setenv(const char *n, const char *v) { CHECK(!strcmp(n, "TOTK_SHADER_CACHE") && !strcmp(v, "C:\\tmp/totk-shader-probe-77"), "%s = %s", n, v); return fault != NO_ENV; }
#define CACHE "C:\\tmp/totk-shader-probe-77"
int plat_fs_list(const char *dir, int (*cb)(const char *, int, uint64_t, void *), void *ctx) {   // the folder has a file, a folder with a file, and a link
    if (!strcmp(dir, CACHE "/in")) return cb("b.in", PLAT_FS_FILE, 5, ctx);
    CHECK(!strcmp(dir, CACHE), "lists %s", dir);
    return cb("a.spv", PLAT_FS_FILE, 5, ctx) && cb("in", PLAT_FS_DIR, 0, ctx) && cb("link", PLAT_FS_LINK, 0, ctx);
}
int plat_fs_unlink(const char *p) { CHECK(!strcmp(p, CACHE "/a.spv") || !strcmp(p, CACHE "/in/b.in") || !strcmp(p, CACHE "/link"), "removes %s", p); return ++removed; }
int plat_fs_rmdir(const char *p) { CHECK(!strcmp(p, CACHE "/in") ? removed == 2 : !strcmp(p, CACHE) && removed == 3 && folder_removed == 1, "removes the folder %s", p); return ++folder_removed; }

// ---- the census: 40 vertex, 25 fragment and 10 compute shaders, whose code names them
enum { VS = 40, FS = 25, CS = 10, ALL = VS + FS + CS };
static int stage_of(int i) { return i < VS ? GFX_STAGE_VS : i < VS + FS ? GFX_STAGE_FS : GFX_STAGE_CS; }
static void make_census(void) {
    char p[800];
    static const char *const dirs[] = {"", "/build", "/build/v121", "/build/v121/shaders", "/build/v121/shaders/code"};
    for (int i = 0; i < 5; i++) snprintf(p, sizeof p, "%s%s", here, dirs[i]), make_dir(p);
    snprintf(p, sizeof p, "%s/build/v121/shaders/jobs.json", here);
    FILE *f = fopen(p, "wb");
    CHECK(f, "cannot write %s", p);
    fprintf(f, "{");
    for (int i = 0; i < ALL; i++) {
        const int st = stage_of(i);
        if (fault == FEW && i == 70) continue;
        fprintf(f, "%s\"%064x\": {\"job\": {\"key\": \"%064x\", \"stage\": \"%s\", \"debug\": false, \"c1\": \"%02x0a0b0c\"", i ? ", " : "", i, i, st == GFX_STAGE_VS ? "vs" : st == GFX_STAGE_FS ? "ps" : "cs", i);
        if (st == GFX_STAGE_CS) fprintf(f, ", \"local\": [%d, 4, 2]", i);
        fprintf(f, "}, \"source\": \"file%d\", \"origin\": 1}", i / 7);
        snprintf(p, sizeof p, "%s/build/v121/shaders/code/%064x.code", here, i);
        if (fault == NO_CODE && i == 0) { remove(p); continue; }
        FILE *c = fopen(p, "wb");
        CHECK(c, "cannot write %s", p);
        const uint8_t code[12] = {(uint8_t)i, 0xc0, 0xde, 0, 1, 2, 3, 4, (uint8_t)i, 10, 11, 12};
        fwrite(code, 1, 12, c), fclose(c);
    }
    fprintf(f, "}"), fclose(f);
    if (fault == NO_CENSUS) snprintf(p, sizeof p, "%s/build/v121/shaders/jobs.json", here), remove(p);
}

// ---- the shader cache and the translator
struct GfxShader { int i; };
static struct GfxShader made[2][ALL];
static int in_memory[ALL], on_disk[ALL], pass, lines;
static uint64_t n_requests, n_hits;
uint64_t gfx_shader_requests(void) { return n_requests; }
uint64_t gfx_shader_cache_hits(void) { return n_hits; }
uint64_t gfx_shader_failures(void) { return fault == FAILURES; }
void gfx_shader_drop_memory(void) { memset(in_memory, 0, sizeof in_memory), pass++; }
const GfxShader *gfx_shader_get(int stage, const uint8_t *control, const uint8_t *code, uint64_t size, const uint8_t *c1, const GfxShaderAnswers *a) {
    const uint8_t *b = code;
    uint32_t at, len;
    memcpy(&at, (const uint8_t *)control + 0x700, 4), memcpy(&len, (const uint8_t *)control + 0x704, 4);
    const uint32_t head = stage == GFX_STAGE_CS ? 0 : 0x30;
    const int i = b[head];
    CHECK(i < ALL && stage == stage_of(i) && size == head + 12 && len == size && at == size - 4 && c1 == b + at && b[at] == i && b[head + 1] == 0xc0, "the program of shader %d", i);
    CHECK(stage == GFX_STAGE_CS ? a->local[0] == i && a->local[1] == 4 && a->local[2] == 2 : !a->local[0], "its answers");
    if (in_memory[i]) { n_hits++, n_requests += fault == ASKS_AGAIN; return &made[pass ^ (fault == ANOTHER)][i]; }
    CHECK(pass ? on_disk[i] : !on_disk[i], "shader %d is asked for twice", i);
    if (pass && fault != NO_HITS) n_hits++;
    if (!pass || fault == NOT_KEPT) n_requests += fault == TWICE ? 2 : 1;
    in_memory[i] = on_disk[i] = 1, made[pass][i].i = i;
    return fault == MISSING && i == VS ? NULL : &made[pass][i];
}
const uint32_t *gfx_shader_spirv(const GfxShader *s, uint64_t *words) {
    static const uint32_t good[5] = {0x07230203}, none[5] = {0x03022307};
    *words = fault == SHORT && pass ? 4 : 5;
    return fault == NO_SPIRV && s->i > VS ? none : good;
}
int gfx_shader_raw_request(const char *line, char *reply, size_t n) {
    lines++;
    if (lines == 1) { snprintf(reply, n, fault == TAKES_ALL ? "ok x" : "fail bad json"); return fault != GONE; }
    if (lines == 2) { snprintf(reply, n, fault == TAKES_JOB ? "ok x" : "fail no key"); return 1; }
    char want[2000];
    snprintf(want, sizeof want, "{\"job\":{\"key\":\"%064xa\",\"stage\":\"vs\",\"debug\":false,\"c1\":\"000a0b0c\",\"code\":\"%s/build/v121/shaders/code/%064x.code\"},\"out\":\"C:/tmp/totk-shader-probe-77\"}", 0, here, 0);
    CHECK(!strcmp(line, want), "the good request:\n%s\nexpected\n%s\n", line, want);
    snprintf(reply, n, fault == THEN_FAILS ? "fail why" : "ok 1 2");
    return fault != THEN_GONE;
}

int main(int n, char **v) {
    static const char *const want[FAULTS] = {
        [GOOD] = "probe-shader: passed (32 shaders, 32 cache hits, service survived malformed request)\n", [MISSING] = "does not come from the translator", [NO_SPIRV] = "from the translator is no SPIR-V",
        [TWICE] = "64 requests for 32 shaders", [NOT_KEPT] = "was asked for shaders that were there", [NO_HITS] = "0 of 32 shaders came from the disk", [ANOTHER] = "another one when asked for again",
        [ASKS_AGAIN] = "was asked for shaders that were there", [FAILURES] = "1 translations failed", [GONE] = "gone after: this is not json", [TAKES_ALL] = "answers \"ok x\" to: this is not json",
        [TAKES_JOB] = "answers \"ok x\" to: {\"job\"", [THEN_FAILS] = "answers \"fail why\" to a good request", [THEN_GONE] = "does not answer a good request", [SHORT] = "from the disk is no SPIR-V",
        [FEW] = "the census has 9 shaders of stage cs, not 10", [NO_CODE] = "no code of shader 0000", [NO_CENSUS] = "no build/v143/shaders/jobs.json above the program", [NO_ENV] = "cannot set TOTK_SHADER_CACHE"};
    fault = n > 1 && strcmp(v[1], "random") ? atoi(v[1]) : 0;
    snprintf(here, sizeof here, "shader_probe_%d", fault);   // in the folder the test runs in
    make_census();
    const int r = probe_shader();
    CHECK(r == (fault != GOOD) && strstr(said, want[fault]) && (r == 0) == !strstr(said, "FAILED"), "fault %d: returns %d", fault, r);
    CHECK(fault == NO_CENSUS || (removed == 3 && folder_removed == 2), "leaves its folder behind");
    int stages[3] = {0};
    for (int i = 0; i < ALL; i++) stages[i < VS ? 0 : i < VS + FS ? 1 : 2] += on_disk[i];
    CHECK(fault || (stages[0] == 11 && stages[1] == 11 && stages[2] == 10 && on_disk[0] && lines == 3), "%d, %d and %d shaders", stages[0], stages[1], stages[2]);
    CHECK(fault || (on_disk[VS - 4] + on_disk[VS - 3] + on_disk[VS - 2] + on_disk[VS - 1] >= 1), "the samples are not spread over the census");
}
