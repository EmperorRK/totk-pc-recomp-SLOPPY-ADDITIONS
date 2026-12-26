// A mod plugin is an exlaunch module (a mod's exefs/subsdk9, recomp/layout.py plugin<N>). Its init looks for the game's
// modules, hooks their code and allocates its memory, and it does that with the kernel calls a homebrew loader leaves
// it on a Switch. This file answers those calls the way the init expects, on top of the port's own kernel.
//
// Module walk. exl::util::FindModules asks QueryMemory about the whole address space and counts every run of Code RX,
//   Code R and CodeData RW as one module: rtld first, main second. The port has no rtld, and it reports the memory of
//   the host process as Code RX (memory.c taken_gap), which the walk would count. So answer() puts the game's own rtld
//   file right below main, only to be read, and reports the host's memory as Inaccessible.
// Aliases. To write into code, exlaunch picks a random free range (seeded by GetSystemTick) and maps the code there a
//   second time with MapProcessMemory, using the process handle of GetInfo 65001. The port's address space has hardly
//   any free range, so a pool is set aside. A guest address is a host address here and the modules are private memory,
//   so the second mapping is a copy, and publish() carries the words written into it over to the code: when the alias
//   is unmapped, when the init has returned, and on 1.4.3 at cache maintenance, which is where the hardware would show
//   them at the latest.
// Fixed answers. GetDisplayVersion gives this build's game version, by which a plugin picks its table of addresses.
//   GetInfo 6, 16 and 17 are constants (memory.c mem_info); 7, the memory in use, is the same at the same point of
//   every start, and so is the end of the heap SetHeapSize grows. An init that asks the same questions gets the same
//   answers at every start as in the service run, which plugin_init.c relies on.
// Any svc that is not listed in serve() is refused: exlaunch's other ways to its process handle (CreateSession,
// ReplyAndReceive) cannot work here.
#include "plugin_env.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kernel.h"
#include "platform/platform.h"

#define GiB (1ull << 30)
#define POOL_BYTES (64 * GiB)
#define POOL_STEP (4 * GiB)
#define RTLD_STEP 0x200000ull      // the modules' alignment

enum { PROCESS_SELF = 0xFFFF8001u };                // the pseudo handle of the current process
enum {                                              // QueryMemory: MemoryState and MemoryPermission
    MEM_FREE = 0, MEM_CODE = 3, MEM_CODE_DATA = 4, MEM_SHARED_CODE = 0xF, MEM_INACCESSIBLE = 0x10,
    MAY_R = 1, MAY_RW = 3, MAY_RX = 5,
};
enum {                                              // results of the kernel (module 1) and of nn::ro
    RES_OK = 0, RES_ADDRESS = 0xCC01, RES_STATE = 0xD401, RES_HANDLE = 0xE401, RES_NOT_IMPLEMENTED = 0xF601,
    RES_LIMIT = 0x10801, RES_NO_SYMBOL = 0x3E0B,
};

PluginEnv plugin_env;
void (*plugin_env_refused)(const char *why);
static uint64_t rtld_ro, rtld_data;                 // where rtld's .rodata and .data start, from its base
static const RtLoaded *running;                     // the plugin whose init runs
static char refusal[256];

static void *ptr(uint64_t a) { return (void *)(uintptr_t)a; }
static unsigned long long ull(uint64_t v) { return v; }
static uint64_t round_up(uint64_t v, uint64_t step) { return (v + step - 1) / step * step; }
static int within(uint64_t a, uint64_t base, uint64_t size) { return a >= base && a - base < size; }

// ---- copies of the modules
uint8_t **plugin_copies(int plugins) {
    uint8_t **copies = calloc((size_t)ldr_count() + 1, sizeof *copies);
    for (int i = 0; copies && i < ldr_count(); i++) {
        const RtLoaded *m = ldr_module(i);
        if (m->plugin && !plugins) continue;
        if (!(copies[i] = malloc(m->size))) rt_fatal("plugins: out of memory for a copy of %s", m->name);
        memcpy(copies[i], ptr(m->base), m->size);
    }
    if (!copies) rt_fatal("plugins: out of memory");
    return copies;
}

void plugin_copies_free(uint8_t **copies) {
    for (int i = 0; i < ldr_count(); i++) free(copies[i]);
    free(copies);
}

uint64_t plugin_changed_page(const RtLoaded *m, const uint8_t *copy, uint64_t off) {
    const uint8_t *now = ptr(m->base);
    while (off < m->size && !memcmp(now + off, copy + off, PLUGIN_PAGE)) off += PLUGIN_PAGE;
    return off;
}

void plugin_sha256(uint64_t addr, uint64_t size, char hex[65]) {
    uint8_t sum[32];
    rt_sha256(ptr(addr), size, sum);
    for (int i = 0; i < 32; i++) snprintf(hex + 2 * i, 3, "%02x", sum[i]);
}

// ---- aliases
static const RtLoaded *module_with(uint64_t a, uint64_t size) {
    for (int i = 0; i < ldr_count(); i++) {
        const RtLoaded *m = ldr_module(i);
        if (within(a, m->base, m->size) && size <= m->size - (a - m->base)) return m;
    }
    return NULL;
}

// Carries the words of one page that the init wrote through the alias over to the source. Only those words: the init
// may have changed others in the source itself, or through a second alias. Code pages are read-only, so they are opened
// for it. Page by page, because ZGW maps all of main's .text at once and then cleans the cache line by line.
static void publish(PluginAlias *al, uint64_t off) {
    const uint8_t *written = (const uint8_t *)ptr(al->dst) + off;
    uint8_t *seen = al->seen + off, *source = (uint8_t *)ptr(al->src) + off;
    if (!memcmp(written, seen, PLUGIN_PAGE)) return;
    const RtLoaded *m = module_with(al->src, al->size);
    int sealed = al->src + off < m->base + m->data_off;
    if (sealed && !plat_mem_protect(al->src + off, PLUGIN_PAGE, PLAT_PROT_RW))
        rt_fatal("plugin-init: cannot unseal %#llx", ull(al->src + off));
    for (int w = 0; w < (int)PLUGIN_PAGE; w += 4)
        if (memcmp(written + w, seen + w, 4)) memcpy(source + w, written + w, 4);
    if (sealed && !plat_mem_protect(al->src + off, PLUGIN_PAGE, PLAT_PROT_READ))
        rt_fatal("plugin-init: cannot seal %#llx", ull(al->src + off));
    memcpy(seen, written, PLUGIN_PAGE);
}

static void publish_all(PluginAlias *al) {
    for (uint64_t off = 0; off < al->size; off += PLUGIN_PAGE) publish(al, off);
}

void plugin_env_publish(int first) {
    for (int i = first; i < plugin_env.naliases; i++)
        if (plugin_env.alias[i].seen) publish_all(&plugin_env.alias[i]);
}

int plugin_env_mapped(void) {
    int n = 0;
    for (int i = 0; i < plugin_env.naliases; i++) n += plugin_env.alias[i].seen != NULL;
    return n;
}

// Cache maintenance at addr (DC CVAU, CVAC, CIVAC and IC IVAU; svc.c calls it when it is set). On a Switch both sides
// of an alias are the same memory, so an init may write through one side, clean the line and read the other.
void (*rt_plugin_cache_sync)(uint64_t addr);

static void line_cleaned(uint64_t addr) {
    for (int i = 0; i < plugin_env.naliases; i++) {
        PluginAlias *al = &plugin_env.alias[i];
        if (!al->seen) continue;
        uint64_t side = within(addr, al->dst, al->size) ? al->dst : al->src;
        if (within(addr, side, al->size)) publish(al, (addr - side) / PLUGIN_PAGE * PLUGIN_PAGE);
    }
}

static uint32_t map(uint64_t dst, uint64_t src, uint64_t size) {
    PluginEnv *e = &plugin_env;
    if (!module_with(src, size)) {
        rt_log("plugin-init: MapProcessMemory refused: the source %#llx+%#llx is no module's memory", ull(src), ull(size));
        return RES_STATE;
    }
    RtMemoryInfo at;
    mem_query(dst, &at);
    if (at.state != MEM_FREE || at.base + at.size - dst < size) {
        rt_log("plugin-init: MapProcessMemory refused: the destination %#llx+%#llx is not free (state %#x)", ull(dst),
               ull(size), at.state);
        return RES_STATE;
    }
    if (e->naliases == PLUGIN_ALIASES) {
        rt_log("plugin-init: MapProcessMemory refused: all %d alias slots used", PLUGIN_ALIASES);
        return RES_LIMIT;
    }
    if (!plat_mem_commit(dst, size)) return RES_STATE;   // free for the game, but not reserved by the port
    uint8_t *seen = malloc(size);
    if (!seen) rt_fatal("plugin-init: out of memory for a %#llx byte alias", ull(size));
    memcpy(seen, ptr(src), size);
    memcpy(ptr(dst), seen, size);
    e->alias[e->naliases++] = (PluginAlias){dst, src, size, seen};
    return RES_OK;
}

static uint32_t unmap(uint64_t dst, uint64_t src, uint64_t size) {
    for (int i = 0; i < plugin_env.naliases; i++) {
        PluginAlias *al = &plugin_env.alias[i];
        if (!al->seen || al->dst != dst || al->src != src || al->size != size) continue;
        publish_all(al);
        if (!plat_mem_decommit(dst, size)) rt_fatal("plugin-init: cannot unmap the alias at %#llx", ull(dst));
        free(al->seen);
        al->seen = NULL;
        return RES_OK;
    }
    return RES_STATE;
}

static uint32_t process_memory(int away, uint64_t dst, uint32_t process, uint64_t src, uint64_t size) {
    if (process != PROCESS_SELF) return RES_HANDLE;
    if (!size || (dst | src | size) % PLUGIN_PAGE) return RES_ADDRESS;
    return away ? unmap(dst, src, size) : map(dst, src, size);
}

// ---- QueryMemory
// The ranges this file adds to the address space, by number: 1 with the i-th in *r (size 0: nothing there now), 0 past
// the last. The pool comes last, since aliases lie in it.
static int added(int i, RtMemoryInfo *r) {
    const PluginEnv *e = &plugin_env;
    uint64_t rtld = e->rtld.base;
    if (i < e->naliases) {
        const PluginAlias *al = &e->alias[i];
        *r = (RtMemoryInfo){.base = al->dst, .size = al->seen ? al->size : 0, .state = MEM_SHARED_CODE, .perm = MAY_RW};
        return 1;
    }
    switch (i -= e->naliases) {
    case 0: *r = (RtMemoryInfo){.base = rtld, .size = rtld_ro, .state = MEM_CODE, .perm = MAY_RX}; return 1;
    case 1:
        *r = (RtMemoryInfo){.base = rtld + rtld_ro, .size = rtld_data - rtld_ro, .state = MEM_CODE, .perm = MAY_R};
        return 1;
    case 2:
        *r = (RtMemoryInfo){.base = rtld + rtld_data, .size = e->rtld.size - rtld_data, .state = MEM_CODE_DATA,
                            .perm = MAY_RW};
        return 1;
    }
    if ((i -= 3) < ldr_count()) {
        // The other plugins of the build are not there for this init. The build holds the plugins of every mod in the
        // folder, also of mods that are off, and the service run records each plugin alone. ZGW reads all read-only
        // memory but its own, looking for UltraCam by its strings, and has those strings itself: it took a second copy
        // of ZGW (an unpacked one beside its .tkcl, one of the two off) for UltraCam and left its heap growth out.
        const RtLoaded *m = ldr_module(i);
        *r = (RtMemoryInfo){.base = m->base, .size = running && m->plugin && m != running ? m->size : 0,
                            .state = MEM_INACCESSIBLE};
        return 1;
    }
    *r = (RtMemoryInfo){.base = e->pool.base, .size = e->pool.size, .state = MEM_FREE};
    return i == ldr_count();
}

// memory.c mem_query_hook: r is the port's answer for the address a, and becomes the one the init gets.
static void answer(uint64_t a, RtMemoryInfo *r) {
    RtMemoryInfo x;
    int hit = 0, pool = 0;
    for (int i = 0; !hit && added(i, &x); i++)
        if (within(a, x.base, x.size)) hit = 1, pool = x.state == MEM_FREE, *r = x;
    if (hit && !pool) return;
    if (!hit && r->state == MEM_CODE && !module_with(a, 1))
        *r = (RtMemoryInfo){.base = r->base, .size = r->size, .state = MEM_INACCESSIBLE};   // the host's memory
    else if (r->state != MEM_FREE) return;
    // a hole: it ends where the next of the ranges begins
    uint64_t from = r->base, to = r->base + r->size;
    for (int i = 0; added(i, &x); i++) {
        if (!x.size || within(a, x.base, x.size)) continue;
        if (x.base > a) to = x.base < to ? x.base : to;
        else from = x.base + x.size > from ? x.base + x.size : from;
    }
    r->base = from;
    r->size = to - from;
}

// ---- svcs
void plugin_env_refuse(const char *why) {
    rt_log("plugin-init: refused: %s", why);
    if (plugin_env_refused) plugin_env_refused(why);
    if (!refusal[0]) snprintf(refusal, sizeof refusal, "%s", why);
}

// kernel.h rt_plugin_svc: every svc while an init runs. 0 lets the port's kernel serve it.
static int serve(Cpu *c, uint32_t imm, uint64_t pc) {
    if (!running) return 0;
    PluginEnv *e = &plugin_env;
    e->svc[imm % PLUGIN_SVCS]++;
    uint32_t id = (uint32_t)c->x[1];
    char at[128], why[256];
    switch (imm) {
    case 0x01:              // SetHeapSize
    case 0x06:              // QueryMemory
    case 0x1E:              // GetSystemTick
    case 0x27:              // OutputDebugString
    case 0x74: case 0x75:   // MapProcessMemory, UnmapProcessMemory
        return 0;
    case 0x29:              // GetInfo: the address space, the memory, the program id
        if ((id >= 2 && id <= 7) || (id >= 12 && id <= 18)) return e->info[id]++, 0;
        if (id == PLUGIN_INFO_PROCESS) return e->info_process++, 0;
        snprintf(why, sizeof why, "GetInfo id %u at %s", id, ldr_describe(pc, at, sizeof at));
        break;
    default:
        snprintf(why, sizeof why, "svc %#x at %s (only SetHeapSize, QueryMemory, GetSystemTick, OutputDebugString, "
                 "GetInfo 2-7, 12-17 and 65001, Map/UnmapProcessMemory are served)", imm,
                 ldr_describe(pc, at, sizeof at));
    }
    plugin_env_refuse(why);
    c->x[0] = RES_NOT_IMPLEMENTED;
    return 1;
}

// ---- imports
// nn::oe::GetDisplayVersion(DisplayVersion *): 16 characters.
static void display_version(Cpu *c) {
    char text[16] = "";
    int v = rt_game_version;
    snprintf(text, sizeof text, "%d.%d.%d", v / 100, v / 10 % 10, v % 10);
    memcpy(ptr(c->x[0]), text, sizeof text);
}

// nn::ro::LookupSymbol(uintptr_t *address, const char *name). The sdk's own goes through rtld's list of modules, which
// the port does not have; the loader's table holds the same symbols (main, the plugins, sdk).
static void lookup_symbol(Cpu *c) {
    uint64_t *out = ptr(c->x[0]);
    const char *name = ptr(c->x[1]);
    char at[128];
    uint64_t a = name ? ldr_symbol(name) : 0;
    if (out) *out = a;
    c->x[0] = a ? RES_OK : RES_NO_SYMBOL;
    rt_log("plugin-init: LookupSymbol %s -> %s", name ? name : "(null)", a ? ldr_describe(a, at, sizeof at) : "not found");
}

static const struct { const char *symbol; void (*run)(Cpu *c); } own_answers[] = {
    {"_ZN2nn2oe17GetDisplayVersionEPNS0_14DisplayVersionE", display_version},
    {"_ZN2nn2ro12LookupSymbolEPmPKc", lookup_symbol},
};

// rt_original runs an import with a return address of the host, so a host function behind it (fs_host.c fail_caller)
// asks here which code of the plugin called.
static __thread uint64_t called_from;
uint64_t plugins_import_caller(void) { return called_from; }

// loader.c binds every import of a plugin to this, at play as well.
static void imported(Cpu *c) {
    PluginEnv *e = &plugin_env;
    const char *name = hostfn_name(c->pc);
    int i = 0;
    while (i < e->nimports && strcmp(e->import[i].name, name)) i++;
    if (i < PLUGIN_IMPORTS) {
        if (i == e->nimports) e->import[e->nimports++].name = name;
        e->import[i].calls += running != NULL;
    }
    for (size_t k = 0; k < sizeof own_answers / sizeof *own_answers; k++)
        if (!strcmp(name, own_answers[k].symbol)) {
            own_answers[k].run(c);
            return;
        }
    uint64_t outer = called_from;   // the import may call back into the plugin
    called_from = c->x[30];
    rt_original(c);
    called_from = outer;
}

// ---- opening and running
int plugin_env_in_layout(void) {
    for (int i = 0; i < rt_layout_count; i++)
        if (rt_layout[i].file) return 1;
    return 0;
}

void plugin_env_place_rtld(int early) {
    plugin_env.rtld.size = ldr_nso_size(rt_config()->exefs, "rtld", early);
    plugin_env.rtld.base = rt_layout[0].base - round_up(plugin_env.rtld.size, RTLD_STEP);
}

void plugin_env_open(void) {
    PluginEnv *e = &plugin_env;
    // plugins_reserve_rtld has done this, unless it could not read the file: then the error is reported here, where the
    // loading window can show it.
    if (!e->rtld.size) {
        plugin_env_place_rtld(0);
        if (!plat_mem_reserve(e->rtld.base, round_up(e->rtld.size, PLUGIN_PAGE), 0))
            rt_fatal("plugin-init: %#llx below main is taken; rtld goes there", ull(e->rtld.base));
    }
    RtRange before = mem_layout()->alias;
    uint64_t at = round_up(before.base + before.size, POOL_STEP);
    while (at + POOL_BYTES <= e->rtld.base && !plat_mem_reserve(at, POOL_BYTES, 0)) at += POOL_STEP;
    if (at + POOL_BYTES > e->rtld.base)
        rt_fatal("plugin-init: no free %llu GiB below main for the alias pool", POOL_BYTES / GiB);
    e->pool = (RtRange){at, POOL_BYTES};
    uint64_t text_end;
    ldr_map_image(rt_config()->exefs, "rtld", e->rtld.base, &text_end, &rtld_data);
    rtld_ro = round_up(text_end, PLUGIN_PAGE);

    ldr_plugin_import = imported;
    rt_process_memory = process_memory;
    rt_plugin_svc = serve;
    mem_query_hook = answer;
    // ZGW on 1.4.3 reads a hook back through main's .text while the alias is still mapped, and takes the hook out when
    // it is not there. Not on 1.2.1: there ZGW writes a nop over a call and then hooks the same word, and the build
    // (tools/exefs_plugins.py) refuses a plugin whose nop reached main in between.
    rt_plugin_cache_sync = RT_V143 ? line_cleaned : NULL;
    rt_log("plugin-init: rtld at %#llx+%#llx, alias pool %#llx+%llu GiB, tick offset %#llx", ull(e->rtld.base),
           ull(e->rtld.size), ull(e->pool.base), POOL_BYTES / GiB, ull(rt_svc_tick_offset));
}

// The imports stay bound, and rt_plugin_svc counts nothing without a running init.
void plugin_env_close(void) {
    mem_query_hook = NULL;
    rt_process_memory = NULL;       // a plugin that maps process memory later ends the game with a named error (svc.c)
    rt_plugin_cache_sync = NULL;
}

const char *plugin_env_run(Cpu *c, const RtLoaded *m) {
    refusal[0] = 0;
    running = m;
    rt_trace |= RT_TRACE_PLUGIN;
    rt_call(c, m->init, 0);
    rt_trace &= ~(unsigned)RT_TRACE_PLUGIN;
    running = NULL;
    return refusal;
}
