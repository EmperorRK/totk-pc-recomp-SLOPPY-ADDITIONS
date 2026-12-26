// The self-test of the real memory, dispatcher and host calls, with two made up modules: it passes; and with any one of the
// answers it gets made wrong it does not. selftest <n> makes the n-th wrong; selftest alone runs all of them.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "host.h"
#include "platform/platform.h"
#pragma clang diagnostic ignored "-Wunused-parameter"
static int asked, wrong_one;
static int spoil(void) { return ++asked == wrong_one; }

static uint32_t bad32(uint32_t r) { return spoil() ? !r : r; }
static uint32_t forget(uint32_t r, uint64_t at) { if (!r && spoil()) ST64(at, 0); return r; }
static uint32_t query(uint64_t a, RtMemoryInfo *q) {
    uint32_t r = mem_query(a, q);
    if (spoil()) q->state ^= 1;
    if (spoil()) q->base += 4096;
    return r;
}
static const void *lookup(uint64_t a) {
    const void *p = rt_dispatch_lookup(a);
    static uint64_t was[100];
    static int n;
    for (int i = 0; i < n; i++) if (was[i] == a) return p;      // the second time only the clock is looked at
    was[n++] = a;
    return spoil() ? p ? NULL : (const void *)&asked : p;
}
static void *kernel_alloc(uint64_t n, uint64_t align) { void *p = mem_kernel_alloc(n, align); return spoil() ? (char *)p + 8 : p; }
static int info(uint32_t id, uint64_t *v) { int r = mem_info(id, v); if (spoil()) *v += 4096; return r; }
static int state(uint64_t a, uint64_t to, uint64_t *end) { int r = plat_mem_state(a, to, end); return spoil() ? r + 1 : r; }
static uint32_t heap_size(uint64_t n, uint64_t *at) { return bad32(mem_set_heap_size(n, at)); }
static RtLayoutEntry my_layout[] = {{.name = "main", .base = 0x7000000000, .size = 0x100000}, {.name = "sdk", .base = 0x7000200000, .size = 0x10000}};
static const struct { const char *how, *says; } broken[] = {{"size", "FAIL: sdk is linked for another place"}, {"overlap", "FAIL: sdk begins inside main"}, {"empty", "FAIL: sdk is empty"},
    {"odd", "FAIL: sdk does not begin at a multiple"}, {"high", "FAIL: sdk reaches into the kernel's memory"}};
enum { BROKEN = sizeof broken / sizeof *broken };
static int is_broken(const char *how) { const char *b = getenv("BROKEN"); return b && !strcmp(b, how); }
#define mem_query query
#define mem_info info
#define rt_dispatch_lookup lookup
#define mem_kernel_alloc kernel_alloc
#define plat_mem_state state
#define mem_set_heap_size heap_size
#define mem_map(a, b, n) bad32(forget(mem_map(a, b, n), (a) + 8))
#define mem_unmap(a, b, n) bad32(forget(mem_unmap(a, b, n), (b) + 16))
#define rt_layout my_layout
#define mem_map_physical(a, n) bad32((n) == 128 * K ? forget(mem_map_physical(a, n), (a) + 48 * K) : mem_map_physical(a, n))     // that one is around what holds something
#define mem_unmap_physical(a, n) bad32(mem_unmap_physical(a, n))
#include "../runtime/selftest.c"
#undef rt_layout
#undef mem_query
#undef mem_info
#undef rt_dispatch_lookup
#undef mem_kernel_alloc
#undef plat_mem_state
#undef mem_set_heap_size

// ---- two modules
static void RT_LIFTED f0(CpuB *c) {}
static void RT_LIFTED f1(CpuB *c) {}
static void RT_LIFTED f2(CpuB *c) {}
static const uint64_t at_main[] = {0x7000000000, 0x7000000004, 0x7000000040}, at_sdk[] = {0x7000200010};
static const LiftedFn in_main[] = {f0, f1, f2}, in_sdk[] = {f1};
const RtLayoutEntry rt_layout[] = {{.name = "main", .base = 0x7000000000, .size = 0x100000}, {.name = "sdk", .base = 0x7000200000, .size = 0x10000}};
const int rt_layout_count = 2;
int rt_linked_modules(RtModule *out, int max) {
    out[0] = (RtModule){.name = "main", .base = 0x7000000000, .size = 0x100000, .addrs = at_main, .fns = in_main, .count = 3};
    out[1] = (RtModule){.name = "sdk", .base = 0x7000200000, .size = 0x10000, .addrs = at_sdk, .fns = in_sdk, .count = 1};
    if (is_broken("size")) out[1].size += 0x1000;
    return 2;
}

// ---- the rest of the program is not there
const int rt_game_version = 121;
unsigned rt_trace;
int kern_host_track;
void cfg_init(void) {}
const char *cfg_get(const char *k) { return NULL; }
uint64_t mod_heaps_extra_bytes(void) { return 0; }
uint64_t res_actor_heap_extra_bytes(void) { return 0; }
uint64_t res_coop_pool_extra_bytes(void) { return 0; }
uint64_t res_grass_heap_extra_bytes(void) { return 0; }
uint64_t res_heap_extra_bytes(void) { return 0; }
uint64_t res_tex_heap_pool_bytes(void) { return 0; }
int plugins_heap_known(void) { return 1; }
int rt_oom_forced(int site) { return 0; }
int rt_oom_wait(const char *what, uint64_t n, int (*retry)(void *), void *arg) { return 0; }
int ldr_count(void) { return 0; }
const RtLoaded *ldr_module(int i) { return NULL; }
const char *ldr_describe(uint64_t a, char *out, int n) { return out; }
int kern_core_away(void) { return 0; }
void kern_core_back(int *away) {}
void kern_checkpoint(void) {}
void kern_host_left(void *thread) {}
void kern_free_cores_note(void) {}
int rt_ab(void) { return 0; }
int rt_kwork(void) { return 0; }
void lw_fatal(const char *why) {}
void rt_log(const char *fmt, ...) {}
void rt_log_raw(const char *p, size_t n) { fwrite(p, 1, n, stdout); }
void rt_vlogf(const char *fmt, va_list ap) { vprintf(fmt, ap); }

int main(int argc, char **argv) {
    if (argc > 1) {
        wrong_one = atoi(argv[1]);
        mem_init();
        if (is_broken("overlap")) my_layout[1].base = 0x70000f0000;
        if (is_broken("empty")) my_layout[1].size = 0;
        if (is_broken("odd")) my_layout[1].base += 0x1000;
        if (is_broken("high")) my_layout[1].size = 0x100000000;
        int r = selftest();
        printf("asked %d\n", asked);
        return r ? 3 : 0;
    }
    char cmd[600], said[4000] = "";
    int most = 1, bad = 0;
    for (int i = 0; i <= most + BROKEN; i++) {
        int b = i - most - 1;                   // behind the answers: a layout that is wrong
        char how[40];
        if (b >= 0) snprintf(how, sizeof how, "BROKEN=%s", broken[b].how), putenv(how);
        snprintf(cmd, sizeof cmd, "\"\"%s\" %d 2>&1\"", argv[0], b >= 0 ? 0 : i);
        FILE *p = popen(cmd, "r");
        size_t n = fread(said, 1, sizeof said - 1, p);
        said[n] = 0;
        int code = pclose(p), passed = strstr(said, "\nselftest: passed (0 failures)\n") != NULL;
        if (!i) {
            const char *a = strstr(said, "\nasked ");
            if (code || !passed || !strstr(said, "\nlookup: ") || !a || (most = atoi(a + 7)) < 40) { printf("it does not pass: exit %d\n%s", code, said); return 1; }
        } else if (code != 3 || passed || !strstr(said, "\nselftest: FAILED (") || !strstr(said, b >= 0 ? broken[b].says : "FAIL: ")) printf("answer %d is wrong and it does not see it: exit %d\n", i, code), bad++;
    }
    printf("%d wrong answers, %d not seen\n", most + BROKEN, bad);
    return bad != 0;
}
