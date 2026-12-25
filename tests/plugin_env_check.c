// A made up process around runtime/plugin_env.c, plugin_record.c and plugin_init.c: five small modules at their real
// kind of addresses, two of them plugins whose "init" is a seeded mix of what real ones do. Everything the init is told
// and everything the files say goes to stdout (tests/plugin_env_check.py compares it).
//   plugin_env_check <service|play> <seed> <folder for the record> [<key>=<value> ...]
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#include "cfg.h"
#include "dispatch.h"
#include "host.h"
#include "kernel.h"
#include "mods.h"
#include "platform/platform.h"
#include "patches.h"

typedef unsigned long long Ull;
#define PAGE 0x1000ull
#define TOP 0x8000000000ull
#define COUNT(a) ((int)(sizeof(a) / sizeof *(a)))
static Ull ull(uint64_t v) { return v; }

static void say(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    putchar('\n');
}
void rt_log(const char *fmt, ...) {
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    say("log: %s", line);
}
_Noreturn void plat_exit(int code) { say("ends with %d", code); fflush(stdout); exit(code); }
void rt_fatal(const char *fmt, ...) {
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    say("fatal: %s", line);
    plat_exit(9);
}

// ---- settings
static int nargs;
static char **args;
const char *cfg_get(const char *key) {
    size_t n = strlen(key);
    for (int i = 0; i < nargs; i++) if (!strncmp(args[i], key, n) && args[i][n] == '=') return args[i] + n + 1;
    return NULL;
}
static int number(const char *key) { const char *v = cfg_get(key); return v ? atoi(v) : 0; }
int cfg_bool(const char *key) { return number(key); }
static RtConfig config = {.exefs = "exefs"};
const RtConfig *rt_config(void) { return &config; }
const int rt_game_version = GAME;
unsigned rt_trace;

// ---- numbers of the seed (SplitMix64)
static uint64_t state;
static uint64_t next(void) {
    uint64_t z = state += 0x9E3779B97F4A7C15ull;
    z = (z ^ z >> 30) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ z >> 27) * 0x94D049BB133111EBull;
    return z ^ z >> 31;
}
static uint64_t below(uint64_t n) { return next() % n; }

// ---- memory
int plat_mem_reserve(uint64_t a, uint64_t n, int watch) {
    (void)watch;
#ifdef _WIN32
    return VirtualAlloc((void *)a, n, MEM_RESERVE, PAGE_NOACCESS) == (void *)a;
#else
    return mmap((void *)a, n, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0) == (void *)a;
#endif
}
int plat_mem_commit(uint64_t a, size_t n) {
#ifdef _WIN32
    return VirtualAlloc((void *)a, n, MEM_COMMIT, PAGE_READWRITE) != NULL;
#else
    return !mprotect((void *)a, n, PROT_READ | PROT_WRITE);
#endif
}
int plat_mem_decommit(uint64_t a, uint64_t n) {
#ifdef _WIN32
    return VirtualFree((void *)a, n, MEM_DECOMMIT);
#else
    return mmap((void *)a, n, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == (void *)a;
#endif
}
int plat_mem_protect(uint64_t a, uint64_t n, int prot) {
#ifdef _WIN32
    DWORD was;
    return VirtualProtect((void *)a, n, prot == PLAT_PROT_RW ? PAGE_READWRITE : PAGE_READONLY, &was);
#else
    return !mprotect((void *)a, n, prot == PLAT_PROT_RW ? PROT_READ | PROT_WRITE : PROT_READ);
#endif
}
int plat_mem_read(uint64_t a, void *out, size_t n) { memcpy(out, (void *)a, n); return 1; }
void mem_reserve_fixed(uint64_t a, uint64_t n, const char *what) {
    say("reserve %llx+%llx for %s: %d", ull(a), ull(n), what, plat_mem_reserve(a, n, 0));
}
int mem_plugin_writes;
uint64_t plat_now_ns(void) { return 0; }
void plat_file_mkdir_p(const char *path) { (void)path; }

// ---- modules: a word holds its own offset with a mark on top, so patches.h can name the words that were there
#define MAIN 0x7000000000ull
static const char ZGW_FILE[] = "6eeb3835655b1bd7f7add44d6f465553d3b9ef8663051c7e996b00cc3f57f4d8";
const RtLayoutEntry rt_layout[] = {
    {"main", MAIN, 0x20000, NULL, NULL}, {"subsdk0", MAIN + 0x200000, 0x6000, NULL, NULL},
    {"sdk", MAIN + 0x400000, 0x10000, NULL, NULL}, {"plugin0", MAIN + 0x600000, 0x1b0000, "ZGW/exefs/subsdk2", ZGW_FILE},
    {"plugin1", MAIN + 0x800000, 0x8000, "a \"b\\\x01 mod/subsdk9", "77"},
};
const int rt_layout_count = COUNT(rt_layout);
static RtLoaded modules[COUNT(rt_layout)];
static int nmodules;
int ldr_count(void) { return nmodules; }
const RtLoaded *ldr_module(int i) { return &modules[i]; }
static uint32_t word_at(uint64_t off) { return WORD(off); }
static void load(void) {
    static const struct { uint64_t text_end, data_off; } at[] = {
        {0xF800, 0x18000}, {0x2000, 0x4000}, {0x7F00, 0xC000}, {0xC0000, 0xC5000}, {0x3000, 0x5000}};
    for (int i = 0; i < rt_layout_count; i++) {
        const RtLayoutEntry *e = &rt_layout[i];
        if (rt_layout[i].file && number("gone") == i) continue;
        modules[nmodules++] = (RtLoaded){.name = e->name, .base = e->base, .size = e->size, .text_end = at[i].text_end,
            .data_off = at[i].data_off, .init = number("no_init") == i && i ? 0 : e->base + 0x40, .init_array = e->base + 0x80,
            .init_array_size = 8 * (uint64_t)i, .plugin = e->file != NULL};
        if (!plat_mem_reserve(e->base, e->size, 0) || !plat_mem_commit(e->base, e->size)) rt_fatal("no room for %s", e->name);
        for (uint64_t w = 0; w < e->size; w += 4) *(uint32_t *)(e->base + w) = word_at(w);
        if (e->sha256 == ZGW_FILE) *(uint32_t *)(e->base + 0xc505c) = (uint32_t)number("heap_mode");
        plat_mem_protect(e->base, at[i].data_off, PLAT_PROT_READ);
    }
}
static const RtLoaded *module_of(uint64_t a) {
    for (int i = 0; i < nmodules; i++) if (a - modules[i].base < modules[i].size) return &modules[i];
    return NULL;
}
const char *ldr_describe(uint64_t a, char *buf, int n) {
    const RtLoaded *m = module_of(a);
    snprintf(buf, (size_t)n, "%s+%#llx", m ? m->name : "?", ull(m ? a - m->base : a));
    return buf;
}
uint64_t ldr_symbol(const char *name) { return !strcmp(name, "known") ? MAIN + 0x1230 : 0; }
uint64_t ldr_nso_size(const char *dir, const char *file, int early) {
    say("size of %s/%s, early %d", dir, file, early);
    return early && number("no_rtld_early") ? 0 : 0x5800;
}
static uint64_t rtld_at;
void ldr_map_image(const char *dir, const char *file, uint64_t base, uint64_t *text_end, uint64_t *data_off) {
    say("map %s/%s at %llx", dir, file, ull(base));
    rtld_at = base;
    *text_end = 0x1900;
    *data_off = 0x4000;
}
GuestFn ldr_plugin_import;

// what a sha-256 is asked of is all the check needs; any function of the bytes will do
void rt_sha256(const void *p, size_t n, uint8_t out[32]) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++) h = (h ^ ((const uint8_t *)p)[i]) * 1099511628211ull;
    for (int i = 0; i < 32; i++) out[i] = (uint8_t)(h >> i % 8 * 8 ^ (uint64_t)i);
}

// ---- lifted functions: one at every 0x40 bytes of code
static void RT_LIFTED body(CpuB *cb) { say("function %llx runs", ull(rt_cpu(cb)->pc)); }
const void *rt_dispatch_lookup(uint64_t pc) {
    const RtLoaded *m = module_of(pc);
    return m && pc - m->base < m->text_end && !(pc & 0x3F) ? (const void *)body : NULL;
}
static struct { uint64_t at; LiftedFn fn; } rerouted[8];
static int nrerouted;
int rt_dispatch_reroute(uint64_t a, LiftedFn fn) {
    if (a % 0x1000 == 0xFC0) return 0;
    rerouted[nrerouted].at = a;
    rerouted[nrerouted++].fn = fn;
    return 1;
}
int rt_linked_modules(RtModule *out, int max) {
    static const uint64_t starts[] = {MAIN + 0x600040, MAIN + 0x600080, MAIN + 0x603000};
    (void)max;
    out[0] = (RtModule){.name = "main", .addrs = starts, .count = 1};
    out[1] = (RtModule){.name = "plugin0", .addrs = starts, .count = 3};
    return 2;
}

// ---- QueryMemory as memory.c answers it, with less in it
static const RtGuestLayout layout = {.aslr = {0x8000000, 0x40000000}, .heap = {0x10000000, 0x20000000},
    .alias = {0x1000000000, 0x40000000}, .kernel = {MAIN + 0x20000000, 0x10000000}, .hostfn = {MAIN + 0x40000000, 0x100000}};
const RtGuestLayout *mem_layout(void) { return &layout; }
void (*mem_query_hook)(uint64_t a, RtMemoryInfo *r);
static int inside(uint64_t a, RtRange r) { return a - r.base < r.size; }
uint32_t mem_query(uint64_t a, RtMemoryInfo *out) {
    const RtGuestLayout *l = &layout;
    const RtLoaded *m = module_of(a);
    RtMemoryInfo r = {0};
    if (a >= TOP) r = (RtMemoryInfo){.base = TOP, .size = 0 - TOP, .state = 0x10};
    else if (a < l->aslr.base) r = (RtMemoryInfo){.size = l->aslr.base};
    else if (inside(a, l->heap)) r = (RtMemoryInfo){.base = l->heap.base, .size = l->heap.size, .state = 5, .perm = 3};
    else if (inside(a, l->aslr)) {
        uint64_t end = l->heap.base + l->heap.size;
        r = a < end ? (RtMemoryInfo){.base = l->aslr.base, .size = l->heap.base - l->aslr.base}
                    : (RtMemoryInfo){.base = end, .size = l->aslr.base + l->aslr.size - end};
    } else if (inside(a, l->alias)) {
        uint64_t half = l->alias.size / 2, second = a - l->alias.base >= half;
        r = (RtMemoryInfo){.base = l->alias.base + second * half, .size = half, .state = second ? 5 : 0, .perm = second ? 3 : 0};
    } else if (m) {
        uint64_t off = a - m->base, ro = (m->text_end + PAGE - 1) & -PAGE;
        r = off < ro            ? (RtMemoryInfo){.base = m->base, .size = ro, .state = 3, .perm = 5}
            : off < m->data_off ? (RtMemoryInfo){.base = m->base + ro, .size = m->data_off - ro, .state = 3, .perm = 1}
                                : (RtMemoryInfo){.base = m->base + m->data_off, .size = m->size - m->data_off, .state = 4, .perm = 3};
    } else if (inside(a, l->kernel)) r = (RtMemoryInfo){.base = l->kernel.base, .size = l->kernel.size, .state = 12, .perm = 3};
    else if (inside(a, l->hostfn)) r = (RtMemoryInfo){.base = l->hostfn.base, .size = l->hostfn.size, .state = 0x10};
    else {
        RtRange known[4 + COUNT(modules)] = {l->aslr, l->alias, l->kernel, l->hostfn};
        uint64_t lo = 0, hi = TOP;
        for (int i = 0; i < nmodules; i++) known[4 + i] = (RtRange){modules[i].base, modules[i].size};
        for (int i = 0; i < 4 + nmodules; i++) {
            uint64_t end = known[i].base + known[i].size;
            if (end <= a && end > lo) lo = end;
            if (known[i].base > a && known[i].base < hi) hi = known[i].base;
        }
        r = (RtMemoryInfo){.base = lo, .size = hi - lo, .state = 3, .perm = 5};
    }
    if (mem_query_hook) mem_query_hook(a, &r);
    *out = r;
    return 0;
}

// ---- svcs and imports
uint64_t rt_svc_tick_offset;
int (*rt_plugin_svc)(Cpu *c, uint32_t imm, uint64_t pc);
uint32_t (*rt_process_memory)(int unmap, uint64_t dst, uint32_t process, uint64_t src, uint64_t size);
static const char *const imports[] = {"_ZN2nn2oe17GetDisplayVersionEPNS0_14DisplayVersionE", "_ZN2nn2ro12LookupSymbolEPmPKc",
                                      "malloc", "free", "nested"};
const char *hostfn_name(uint64_t a) { return imports[a - layout.hostfn.base]; }
static Cpu cpu;
static void import(int k, uint64_t lr) {
    uint64_t back = cpu.x[30];
    cpu.pc = layout.hostfn.base + (uint64_t)k;
    cpu.x[30] = lr;
    ldr_plugin_import(&cpu);
    cpu.x[30] = back;
}
uint64_t rt_original(Cpu *c) {
    const char *name = hostfn_name(c->pc);
    say("import %s for %llx", name, ull(plugins_import_caller()));
    if (!strcmp(name, "nested")) import(2, 0x222), say("back in %s for %llx", name, ull(plugins_import_caller()));
    c->x[0] = 0x99;
    return 0x99;
}

// ---- patch sets and mods
int rt_patch_enabled(int set) { return number("set_off") != set; }
const char *rt_patch_name(int set) { return set == 4 ? "mod_a" : "mod_b"; }
void mods_plugin_off(int set, const char *why) { say("off %d: %s", set, why); }

// ---- the inits
static struct { uint64_t dst, src, size; } maps[64];
static int nmaps;
static uint64_t pool_at;     // where free room for aliases was seen

static uint64_t some_module(int with_plugins) {
    const RtLoaded *m = &modules[below((uint64_t)(with_plugins ? nmodules : nmodules < 3 ? nmodules : 3))];
    return m->base + below(m->size / PAGE) * PAGE;
}
static uint64_t some_place(void) {
    switch (below(8)) {
    case 0: return next() % (TOP + 0x1000000);
    case 1: return rtld_at + below(0x8000);
    case 2: return pool_at + below(0x80) * PAGE;
    case 3: return nmaps ? maps[below((uint64_t)nmaps)].dst + below(0x3000) - 0x800 : 0;
    case 4: return (uint64_t[]){0, TOP, TOP - 1, layout.alias.base - 1, layout.hostfn.base, layout.kernel.base + 5, MAIN - 1}[below(7)];
    default: return some_module(1) + below(PAGE);
    }
}
static void query(uint64_t a) {
    RtMemoryInfo r;
    mem_query(a, &r);
    say("query %llx: %llx+%llx state %x perm %x attr %x", ull(a), ull(r.base), ull(r.size), r.state, r.perm, r.attr);
}
static void walk(void) {
    RtMemoryInfo r;
    for (uint64_t a = 0; a < TOP; a = r.base + r.size) {
        mem_query(a, &r);
        say("walk %llx+%llx %x %x", ull(r.base), ull(r.size), r.state, r.perm);
        if (!r.state && r.size >= 1ull << 34) pool_at = pool_at > r.base ? pool_at : r.base;
        if (!r.size || r.base > a) { say("walk stops"); return; }
    }
}
static uint32_t map(uint64_t dst, uint64_t src, uint64_t size, uint32_t process) {
    uint32_t r = rt_process_memory(0, dst, process, src, size);
    say("map %llx from %llx+%llx, process %x: %x", ull(dst), ull(src), ull(size), process, r);
    if (!r && nmaps < COUNT(maps)) maps[nmaps].dst = dst, maps[nmaps].src = src, maps[nmaps++].size = size;
    return r;
}
static void unmap(int i, uint64_t off) {
    uint32_t r = rt_process_memory(1, maps[i].dst, 0xFFFF8001u, maps[i].src + off, maps[i].size);
    say("unmap %llx: %x", ull(maps[i].dst), r);
    if (!r) maps[i] = maps[--nmaps];
}
static void svc(uint32_t imm, uint64_t x1) {
    cpu.x[0] = 0x55;
    cpu.x[1] = x1;
    int r = rt_plugin_svc(&cpu, imm, MAIN + 0x600100);
    say("svc %x %llx: %d, x0 %llx", imm, ull(x1), r, ull(cpu.x[0]));
}
static void sync(uint64_t a) {
    if (rt_plugin_cache_sync) rt_plugin_cache_sync(a);
}
static void step(void) {
    uint64_t v;
    int i = nmaps ? (int)below((uint64_t)nmaps) : -1;
    switch (below(16)) {
    case 0: case 1: case 2: query(some_place()); break;
    case 3: case 4:
        v = below(12);
        map(v == 0 ? some_place() : pool_at + below(0x80) * PAGE, v == 1 ? some_place() : some_module(1), v == 2 ? 0x800 : v == 3 ? 0 :
            (1 + below(3)) * PAGE, v == 4 ? 0xFFFF8000u : 0xFFFF8001u);
        break;
    case 5: case 6: case 7: case 8:      // a word through an alias
        if (i >= 0) *(uint32_t *)(maps[i].dst + (v = below(maps[i].size) & ~3ull)) = (uint32_t)next(), sync(below(2) ? maps[i].dst + v : maps[i].src + v);
        break;
    case 9: if (i >= 0) sync(some_place()); break;
    case 10: if (i >= 0) unmap(i, below(6) ? 0 : PAGE); break;
    case 11:                             // a word of data, written straight
        v = modules[below((uint64_t)nmodules)].base;
        *(uint32_t *)(v + module_of(v)->data_off + 0x100 + (below(0xF00) & ~3ull)) = (uint32_t)next();
        break;
    case 12: svc((uint32_t[]){0x01, 0x06, 0x1E, 0x27, 0x74, 0x75}[below(6)], next()); break;
    case 13: svc(0x29, (uint64_t[]){2, 3, 4, 5, 6, 7, 12, 13, 14, 15, 16, 17, 18, 65001}[below(14)]); break;
    case 14: {
        char text[17] = "################";
        uint64_t out = 1;
        cpu.x[0] = (uint64_t)(uintptr_t)text;
        import(0, 1);
        say("version %.16s", text);
        cpu.x[0] = below(4) ? (uint64_t)(uintptr_t)&out : 0;
        cpu.x[1] = (uint64_t)(uintptr_t)(const char *[]){"known", "unknown", NULL}[below(3)];
        import(1, 1);
        say("symbol %llx: %llx", ull(out), ull(cpu.x[0]));
        break;
    }
    default: import(2 + (int)below(3), 0x1000 + below(9) * 4);
    }
    if (i >= 0 && !below(4)) {           // both sides, as the init reads them
        v = below(maps[i].size) & ~3ull;
        say("reads %08x and %08x", *(uint32_t *)(maps[i].dst + v), *(uint32_t *)(maps[i].src + v));
    }
}

// The words of patches.h, through one alias a word, with a deviation when the case asks for one
static void hooks(int plugin) {
    static const struct { int plugin; const char *module; uint64_t off; uint32_t old, now; int any; } w[] = {
#define WRITE(plugin, module, off, old, now, any) {plugin, module, off, old, now, any},
        RT_PLUGIN_WRITES(WRITE)
    };
    int skip = number("skip"), wrong = number("wrong");
    for (int k = 0; k < COUNT(w); k++) {
        if (w[k].plugin != plugin || skip == k + 1) continue;
        uint64_t base = 0, dst = pool_at + 0x100000 + 0x10000 * (uint64_t)k;
        for (int i = 0; i < nmodules; i++) if (!strcmp(modules[i].name, w[k].module)) base = modules[i].base;
        if (map(dst, base + (w[k].off & -PAGE), PAGE, 0xFFFF8001u)) continue;
        *(uint32_t *)(dst + w[k].off % PAGE) = wrong == k + 1 ? 0xBAD : w[k].any ? (uint32_t)next() : w[k].now;
        if (k % 2) unmap(nmaps - 1, 0);
    }
    if (number("extra") == plugin + 1 && !map(pool_at + 0x200000, MAIN + 0x3000, PAGE, 0xFFFF8001u))
        *(uint32_t *)(pool_at + 0x200010) = 1, *(uint32_t *)(pool_at + 0x200F00) = 2;
    if (number("sdk") && !map(pool_at + 0x210000, MAIN + 0x402000, PAGE, 0xFFFF8001u)) *(uint32_t *)(pool_at + 0x210020) = 3;
}

static uint64_t memory_sum(void) {
    uint64_t h = 5;
    uint8_t s[32];
    for (int i = 0; i < nmodules; i++) {
        rt_sha256((void *)modules[i].base, modules[i].size, s);
        uint64_t v;
        memcpy(&v, s, 8);
        h = h * 31 + v;
    }
    return h;
}
static int playing;
uint64_t rt_call(Cpu *c, uint64_t fn, int n, ...) {
    const RtLoaded *m = module_of(fn);
    (void)n, (void)c;
    say("init of %s, plugin trace %d", m->name, !!(rt_trace & RT_TRACE_PLUGIN));
    if (!m->plugin) {
        import(3, 0x33);                 // an import called outside a plugin's init counts for nothing
        return 0;
    }
    walk();
    if (playing) hooks(!strcmp(m->name, "plugin1"));
    int odd = number("refuse");
    if (!playing || number("free")) for (int i = 0; i < 60; i++) step();
    if (odd) svc((uint32_t)odd, 99);
    walk();
    // text of the plugin written by its own init, as a trampoline
    if (number("own") && !map(pool_at + 0x300000 + (m->base & 0xF00000), m->base + 0x2000, PAGE, 0xFFFF8001u))
        *(uint32_t *)(pool_at + 0x300000 + (m->base & 0xF00000)) = 7;
    return 0;
}

char sum_want[2][65];
static void expected_sums(void) {
    for (int p = 0; p < 2; p++) {
        const RtLoaded *m = NULL;
        for (int i = 0; i < nmodules; i++) if (!strcmp(modules[i].name, p ? "plugin1" : "plugin0")) m = &modules[i];
        uint8_t s[32] = {0};
        if (m && !number("other_code")) rt_sha256((void *)m->base, m->text_end, s);
        for (int i = 0; i < 32; i++) snprintf(sum_want[p] + 2 * i, 3, "%02x", s[i]);
    }
}

int main(int argc, char **argv) {
    if (argc < 4) return 2;
    // the system puts memory of the process anywhere, now and then into the first place for the pool: 77 asks for a new
    // start, so that every start has its addresses at the same places
    if (!plat_mem_reserve(0x1100000000, 0x1000000000, 0)) return 77;
#ifdef _WIN32
    VirtualFree((void *)0x1100000000, 0, MEM_RELEASE);
#else
    munmap((void *)0x1100000000, 0x1000000000);
#endif
    setvbuf(stdout, NULL, _IOFBF, 1 << 16);
    playing = !strcmp(argv[1], "play");
    state = strtoull(argv[2], NULL, 0);
    args = argv + 4, nargs = argc - 4;
    if (!playing) config.plugin_init = argv[3];
    plugins_reserve_rtld();
    if (playing) plugins_setup(); else plugin_init_setup();
    load();
    expected_sums();
    if (!playing) plugin_init_run(&cpu, &modules[2]);
    say("known heaps %d, ZGW %d", plugins_heap_known(), plugins_has_zgw_heap());
    int r = plugins_start(&cpu, &modules[2]);
    say("started %d, writes %d, memory %016llx", r, mem_plugin_writes, ull(memory_sum()));
    for (int i = 0; i < nmodules; i++) {   // game code is as it was
        uint64_t bad = 0;
        for (uint64_t w = 0; w < modules[i].data_off; w += 4) bad += *(uint32_t *)(modules[i].base + w) != word_at(w);
        say("%s: %llu words of code differ", modules[i].name, ull(bad));
    }
    say("hooks left %d %d %d", mem_query_hook != NULL, rt_process_memory != NULL, rt_plugin_cache_sync != NULL);
    uint64_t back = 0, *gear = plugins_zgw_gear_read(&back);
    say("gear %llx %llx, places %llx, pose %x, limit %x", ull((uint64_t)(uintptr_t)gear), ull(back), ull(plugins_zgw_placement_table()), plugins_pose_options(),
        nmodules > 3 ? *(uint32_t *)(modules[3].base + 0xc505c) : 0);
    for (int i = 0; i < 2 * nrerouted; i++) cpu.pc = rerouted[i / 2].at, rerouted[i / 2].fn(CPUB(&cpu));
    if (r) import(4, 0x44);                // a call at play, outside an init
    return 0;
}
