// How busy the machine is, on Windows (platform.h, "machine load"). Processor times come from the system, the rest from
// its performance counters, which Task Manager shows too; pdh.dll is loaded when they are first asked for.
#include "plat_win.h"
#include <pdh.h>
#include <pdhmsg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct {
    PDH_STATUS(WINAPI *open)(const wchar_t *, DWORD_PTR, PDH_HQUERY *);
    PDH_STATUS(WINAPI *add)(PDH_HQUERY, const wchar_t *, DWORD_PTR, PDH_HCOUNTER *);
    PDH_STATUS(WINAPI *collect)(PDH_HQUERY);
    PDH_STATUS(WINAPI *values)(PDH_HCOUNTER, DWORD, DWORD *, DWORD *, PDH_FMT_COUNTERVALUE_ITEM_W *);
    PDH_STATUS(WINAPI *close)(PDH_HQUERY);
    int there;
} pdh;
static void pdh_load(void *unused) {
    (void)unused;
    void *lib = plat_lib_open("pdh.dll"), **to = (void **)&pdh;
    static const char *const names[] = {"PdhOpenQueryW", "PdhAddEnglishCounterW", "PdhCollectQueryData", "PdhGetFormattedCounterArrayW", "PdhCloseQuery"};
    pdh.there = 1;
    for (int i = 0; i < 5; i++) pdh.there &= (to[i] = plat_lib_sym(lib, names[i])) != NULL;
}

// Counters that are read together. NULL stands for one that this system does not have.
typedef struct { PDH_HQUERY query; PDH_HCOUNTER of[2]; } Counters;
struct PlatLoad {
    uint64_t idle, busy_and_idle, ours;   // at the last call; busy_and_idle is 0 before the first
    Counters heat, gpu;                   // gpu: how busy each engine is, memory in use of each adapter
    char adapter[40];                     // "luid_0x<high>_0x<low>", or empty for any
};

static void counters_open(Counters *c, const wchar_t *first, const wchar_t *second) {
    static PlatOnce once = PLAT_ONCE_INIT;
    plat_once(&once, pdh_load, NULL);
    if (!pdh.there || pdh.open(NULL, 0, &c->query)) {
        c->query = NULL;
        return;
    }
    if (pdh.add(c->query, first, 0, &c->of[0])) c->of[0] = NULL;
    if (!second || pdh.add(c->query, second, 0, &c->of[1])) c->of[1] = NULL;
}

// Calls fn for each thing a counter has a value of now. A counter of a rate has none before it was read twice.
static void counter_each(PDH_HCOUNTER counter, void (*fn)(const char *thing, double value, void *ctx), void *ctx) {
    enum { FORM = PDH_FMT_DOUBLE | PDH_FMT_NOCAP100 };
    DWORD size = 0, n = 0;
    if (!counter || (DWORD)pdh.values(counter, FORM, &size, &n, NULL) != PDH_MORE_DATA) return;
    size += size / 4;   // things may be added between the two calls
    PDH_FMT_COUNTERVALUE_ITEM_W *v = malloc(size);
    if (v && !pdh.values(counter, FORM, &size, &n, v))
        for (DWORD i = 0; i < n; i++) {
            char thing[256];
            if (v[i].FmtValue.CStatus <= PDH_CSTATUS_NEW_DATA && narrow(v[i].szName, -1, thing, sizeof thing)) fn(_strlwr(thing), v[i].FmtValue.doubleValue, ctx);
        }
    free(v);
}

PlatLoad *plat_load_open(const uint8_t *gpu_luid, int pci_bus) {
    (void)pci_bus;
    PlatLoad *l = calloc(1, sizeof *l);
    if (!l) return NULL;
    if (gpu_luid) {
        uint32_t low_high[2];
        memcpy(low_high, gpu_luid, sizeof low_high);
        snprintf(l->adapter, sizeof l->adapter, "luid_0x%08x_0x%08x", low_high[1], low_high[0]);
    }
    counters_open(&l->heat, L"\\Thermal Zone Information(*)\\Temperature", NULL);
    counters_open(&l->gpu, L"\\GPU Engine(*)\\Utilization Percentage", L"\\GPU Adapter Memory(*)\\Dedicated Usage");
    return l;
}

void plat_load_close(PlatLoad *l) {
    if (!l) return;
    if (l->heat.query) pdh.close(l->heat.query);
    if (l->gpu.query) pdh.close(l->gpu.query);
    free(l);
}

static void hottest(const char *zone, double kelvin, void *ctx) {
    (void)zone;
    float *most = ctx, c = (float)(kelvin - 273.15);
    if (c > *most && c < 150) *most = c;   // some firmware reports nonsense
}

void plat_cpu_load(PlatLoad *l, float *total_pct, float *proc_pct, float *temp_c) {
    *total_pct = *proc_pct = *temp_c = -1;
    FILETIME idle, kernel, user;
    if (!l) return;
    if (GetSystemTimes(&idle, &kernel, &user)) {   // of all processors together; the kernel's time has the idle time in it
        uint64_t i = plat_win_u64(idle), all = plat_win_u64(kernel) + plat_win_u64(user), ours = plat_process_cpu_ns() / 100;
        if (l->busy_and_idle && all > l->busy_and_idle) {
            float percent = 100.0f / (float)(all - l->busy_and_idle);
            *total_pct = percent * (float)((all - l->busy_and_idle) - (i - l->idle));
            *proc_pct = percent * (float)(ours - l->ours);
        }
        l->idle = i;
        l->busy_and_idle = all;
        l->ours = ours;
    }
    if (l->heat.query && !pdh.collect(l->heat.query)) counter_each(l->heat.of[0], hottest, temp_c);
}

// Engines are named "pid_<process>_luid_0x.._0x.._phys_<n>_eng_<n>_engtype_<type>": the shares of all processes and of all
// engines of one type on one adapter add up, as in Task Manager. Memory is named "luid_0x.._0x.._phys_<n>".
typedef struct {
    const char *adapter;
    struct { char name[80]; double share; } type[32];
    int types;
    double most, sum;
} Gpu;
static const char *adapter_of(const char *thing, const Gpu *g) {   // NULL: not the one asked for
    const char *luid = strstr(thing, "luid_");
    return luid && !strncmp(luid, g->adapter, strlen(g->adapter)) ? luid : NULL;
}
static void add_engine(const char *thing, double share, void *ctx) {
    Gpu *g = ctx;
    const char *luid = adapter_of(thing, g), *type = strstr(thing, "engtype_");
    char name[80];
    if (!luid) return;
    snprintf(name, sizeof name, "%.26s %s", luid, type ? type : "");
    int k = 0;
    while (k < g->types && strcmp(g->type[k].name, name)) k++;
    if (k == sizeof g->type / sizeof *g->type) return;
    if (k == g->types) strcpy(g->type[g->types++].name, name);
    g->type[k].share += share;
}
static void add_memory(const char *thing, double bytes, void *ctx) {
    Gpu *g = ctx;
    if (!adapter_of(thing, g)) return;
    g->sum += bytes;
    if (bytes > g->most) g->most = bytes;
}

void plat_gpu_load(PlatLoad *l, float *load_pct, float *vram_used_mb) {
    *load_pct = *vram_used_mb = -1;
    if (!l || !l->gpu.query || pdh.collect(l->gpu.query)) return;
    Gpu g = {.adapter = l->adapter, .most = -1};
    counter_each(l->gpu.of[0], add_engine, &g);
    for (int i = 0; i < g.types; i++)
        if (g.type[i].share > *load_pct) *load_pct = g.type[i].share < 100 ? (float)g.type[i].share : 100;
    counter_each(l->gpu.of[1], add_memory, &g);
    double bytes = *l->adapter ? g.sum : g.most;   // without a name the adapter with the most is taken for the one in use
    if (g.most >= 0) *vram_used_mb = (float)(bytes / (1 << 20));
}
