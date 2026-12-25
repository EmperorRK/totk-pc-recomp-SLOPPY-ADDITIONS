// The plugins of mods at the start of the game. The build lifted each plugin's code and took its hooks from a record of
// what its init did (plugin_record.c, tools/exefs_plugins.py). An init also makes state that no record can hold (heap
// blocks, its GOT, addresses of its aliases), so it runs again here, at every start, before the game's constructors.
//
// The order is the one of a Switch: rtld calls the DT_INITs from the last module it loaded to the first (oss-rtld
// librtld/source/ld.cpp, __rtld_modules_init), which is sdk, then the plugins, then the game.
//
// The hooks the game runs are the ones in the lifted code, so they are right only if this init did what the recorded
// one did. compare() checks each word it changed in a game module, and the plugin's own code is checked by its hash. A
// plugin that differs stays off for this run: mods.h mods_plugin_off says so in the menu and has the next start build
// it again. The changes to the game's code are taken back in any case, for main's bytes are only read here.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "dispatch.h"
#include "host.h"
#include "mods.h"
#include "platform/platform.h"
#include "plugin_env.h"
#include "plugin_writes.h"

#if __has_include("patches.h")
#include "patches.h"
#endif
#ifndef RT_PLUGIN_COUNT
#define RT_PLUGIN_COUNT 0
#endif

static int opened;   // plugins_setup has run plugin_env_open

// The place of rtld is taken while the address space is still empty. For the service run too, whose build may not have
// a record yet and so no plugin in patches.h.
void plugins_reserve_rtld(void) {
    if (!plugin_env_in_layout() || !(RT_PLUGIN_COUNT || rt_config()->plugin_init)) return;
    plugin_env_place_rtld(1);
    RtRange at = plugin_env.rtld;
    if (at.size) mem_reserve_fixed(at.base, (at.size + PLUGIN_PAGE - 1) & -PLUGIN_PAGE, "the plugin rtld window");
}

void plugins_setup(void) {
    if (!RT_PLUGIN_COUNT || !plugin_env_in_layout()) return;
    plugin_env_open();
    opened = 1;
}

#if RT_PLUGIN_COUNT
#define COUNT(table) ((int)(sizeof(table) / sizeof *(table)))

static const struct { const char *module; int set; const char *sha256; } plugin_tab[] = {
#define PLUGIN(number, module, set, sha256) {module, set, sha256},
    RT_PLUGINS(PLUGIN)
#undef PLUGIN
};
static const PluginWrite write_tab[] = {RT_PLUGIN_WRITES(PLUGIN_WRITE)};
#define NWRITES COUNT(write_tab)

static const RtLoaded *loaded(const char *name) {
    int i = ldr_count();
    while (i-- > 0)
        if (!strcmp(ldr_module(i)->name, name)) return ldr_module(i);
    return NULL;
}

// ---- TOTK_PLUGIN_TRACE=1: the first call of every place a hook can enter a plugin (RT_PLUGIN_ROOTS) goes to the log
#ifdef RT_PLUGIN_ROOTS
static const struct { const char *module; uint64_t off; } root_tab[] = {
#define ROOT(module, off) {module, off},
    RT_PLUGIN_ROOTS(ROOT)
#undef ROOT
};
static struct { uint64_t at; LiftedFn body; int seen; } entries[64];
static int nentries;

// Stands in the dispatch table for every entry. Calls inside the plugin do not go through the table.
static void RT_LIFTED entered(CpuB *cb) {
    uint64_t pc = rt_cpu(cb)->pc;
    int i = 0;
    while (i < nentries && entries[i].at != pc) i++;
    if (i == nentries) rt_fatal("plugins: traced entry %#llx without its function", (unsigned long long)pc);
    if (!__atomic_exchange_n(&entries[i].seen, 1, __ATOMIC_RELAXED)) {
        char at[128];
        rt_log("plugins: hook entry %s reached (first call)", ldr_describe(pc, at, sizeof at));
    }
    __attribute__((musttail)) return entries[i].body(cb);
}

static int trace_entries(void) {
    for (int i = 0; i < COUNT(root_tab) && nentries < COUNT(entries); i++) {
        const RtLoaded *m = loaded(root_tab[i].module);
        uint64_t at = m ? m->base + root_tab[i].off : 0;
        LiftedFn body = m ? (LiftedFn)rt_dispatch_lookup(at) : NULL;
        if (!body) continue;
        entries[nentries].at = at;
        entries[nentries].body = body;
        if (rt_dispatch_reroute(at, entered)) nentries++;
        else rt_log("plugins: trace: cannot reroute %#llx", (unsigned long long)at);
    }
    return nentries;
}
#else
static int trace_entries(void) { return 0; }
#endif

// ---- the comparison
// Puts a page of code or read-only data of a game module back as it was.
static void take_back(const RtLoaded *m, uint64_t page, const uint8_t *was) {
    uint64_t at = m->base + page;
    if (!plat_mem_protect(at, PLUGIN_PAGE, PLAT_PROT_RW))
        rt_fatal("plugins: cannot unseal %s+%#llx", m->name, (unsigned long long)page);
    memcpy((void *)(uintptr_t)at, was, PLUGIN_PAGE);
    plat_mem_protect(at, PLUGIN_PAGE, PLAT_PROT_READ);
}

// Compares what the init of a plugin changed in the game's modules since `before` with its records; the first reason
// against it goes into why, unless one is there. Afterwards the game's code is as before the init, and what the init
// put into data stays and is in `before` as well, so the next plugin answers only for its own writes.
static void compare(int plugin, uint8_t **before, char *why, size_t cap) {
    uint8_t written[NWRITES + 1];   // + 1: no plugin may have a record
    int strange = 0, missing = 0;
    char example[160] = "";
    memset(written, 0, sizeof written);
    for (int i = 0; i < ldr_count(); i++) {
        const RtLoaded *m = ldr_module(i);
        if (!before[i]) continue;
        for (uint64_t page = 0; (page = plugin_changed_page(m, before[i], page)) < m->size; page += PLUGIN_PAGE) {
            const uint8_t *now = (const uint8_t *)(uintptr_t)(m->base + page);
            uint8_t *was = before[i] + page;
            int code = page < m->data_off;
            // A hook in sdk's code (ZGW has some on nn::fs) would never be reached: the port answers nn::fs itself
            // (fs_host.c). The build leaves such words out too.
            int unused = code && !strcmp(m->name, "sdk");
            if (unused)
                rt_log("plugins: plugin %d's init hooked the sdk page sdk+%#llx; the sdk's code does not run here, the "
                       "hook is left out", plugin, (unsigned long long)page);
            for (uint64_t w = 0; !unused && w < PLUGIN_PAGE; w += 4) {
                uint32_t a, b;
                memcpy(&a, was + w, 4);
                memcpy(&b, now + w, 4);
                if (a == b) continue;
                int k = plugin_write_find(write_tab, NWRITES, plugin, m->name, page + w, a, b);
                if (k >= 0) written[k] = 1;
                else if (!strange++)
                    snprintf(example, sizeof example, "%s+%#llx %08x -> %08x", m->name, (unsigned long long)(page + w),
                             a, b);
            }
            if (code) take_back(m, page, was);
            else memcpy(was, now, PLUGIN_PAGE);
        }
    }
    // A word recorded with any value may well have held the value the init gives it.
    for (int k = 0; k < NWRITES; k++)
        missing += write_tab[k].plugin == plugin && !write_tab[k].any && !written[k];
    if (why[0]) return;
    if (strange) snprintf(why, cap, "its init wrote %d words the build did not record (first %s)", strange, example);
    else if (missing) snprintf(why, cap, "%d of the words the build recorded were not written", missing);
}
#endif

// [ZGW] The ZGW builds whose heap layout mode the port holds at 0. ZGW's GameCompatibility feature hooks the game just
// before it reads its HeapDef and picks a layout from the size of the game's RootHeap plus NinVirtualAddressHeap:
// mode 0 up to 2999 MiB, mode 1 up to 3999 MiB and so on, limited by MaxAllowedResolutionHeap (default 1), a setting
// it reads from sd:/ZGW/TOTK/Config/Heap.ini. Mode 1 grows heaps for the resolution, as resolution.c already does, and
// both growths together leave the material shader archive without memory: on 1.2.1 at 3840x2160 every heap past
// 3008 MiB died in mode 1 (3016, 3520 and 4032 MiB) and ran in mode 0. ZGW reads Heap.ini only from its MountSdCard
// hook, which is left out here (the sdk's nn::fs runs on the host, compare), so the limit is always its default.
// Writing 0 there after the init (hold_zgw_heap_mode) keeps ZGW at mode 0. Then nothing caps the heap: memory.c
// cap_pool and resolution.c heap_budget_kib keep their old limits only for a build with a plugin not listed here
// (plugins_heap_known).
// Only populated after the matching plugin passed validation and started.
// ZGW 1.0.8 commits the six visibility bits and placement at +0x42320
// and +0x423a8. Read its cached options without touching its save data.
static uint64_t pose_options;
unsigned plugins_pose_options(void) {
    uint32_t v[2];
    if (!pose_options || !plat_mem_read(pose_options, v, sizeof v) || v[0] > 1 || v[1] > 63) return 0;
    return v[1] | (v[0] << 6);
}
// Every frame ZGW 1.0.8 reads the switches of its hidden gear from the save into that mask, by calling the game function whose
// address it keeps at +0x1a3018 (manager, uint32_t *out, handle, member) from +0x44348. Returns where that address is
// kept and in *back where the call returns to, by which the read of the mask is told from its other reads; NULL without
// a known ZGW.
uint64_t *plugins_zgw_gear_read(uint64_t *back) {
    if (!pose_options) return NULL;
    *back = pose_options - 0x1a2ec4ull + 0x4434cull;
    return (uint64_t *)(uintptr_t)(pose_options - 0x1a2ec4ull + 0x1a3018ull);
}
// ZGW's weapon placement table (plugin image +0xc5550, 116 entries of 0x38 bytes: weapon name pointer,
// default/vanilla position and rotation). 0 when ZGW did not load.
uint64_t plugins_zgw_placement_table(void) {
    return pose_options ? pose_options - 0x1a2ec4ull + 0xc5550ull : 0;
}

#if RT_PLUGIN_COUNT
// A ZGW build is known by the SHA-256 of its plugin file (recomp/layout.py plugin_files, rt_layout[].sha256). The hash
// of its text after the init (plugin_tab) cannot name it: the init writes absolute addresses into its own text (the
// hook trampolines hold pointers into the plugin), so the hash depends on where the plugin loads. A second plugin
// listed before ZGW (TotK House Limit in a player's report, Discord 2026-12-16) moves ZGW up by its size, the hash
// changes, and ZGW counted as unknown: its heap mode was left alone and the texture heap growth of a 4K texture pack
// went past the 32-bit pool limit (resolution.c tex_heap_extra_kib), so the game crashed at start or ran out of
// texture heap. One file serves every game update, so one entry covers 1.2.1 and 1.4.3.
static const struct { const char *file_sha256; uint64_t limit_off; const char *name; } zgw_heap_tab[] = {
    {"6eeb3835655b1bd7f7add44d6f465553d3b9ef8663051c7e996b00cc3f57f4d8", 0xc505c, "ZGW 1.0.8"},
};
#define NZGW ((int)(sizeof zgw_heap_tab / sizeof *zgw_heap_tab))

// The SHA-256 of the file the build read plugin module `module` from (its layout entry); NULL for none.
static const char *plugin_file_sha256(const char *module) {
    for (int k = 0; k < rt_layout_count; k++)
        if (rt_layout[k].file && rt_layout[k].sha256 && !strcmp(rt_layout[k].name, module)) return rt_layout[k].sha256;
    return NULL;
}

static int zgw_entry(int plugin) {
    const char *sha = plugin_file_sha256(plugin_tab[plugin].module);
    if (!sha) return -1;
    for (int k = 0; k < NZGW; k++)
        if (!strcmp(sha, zgw_heap_tab[k].file_sha256)) return k;
    return -1;
}

// After plugin i's init ran and it stayed on: its MaxAllowedResolutionHeap goes to 0. The word holds ZGW's default, 1
// (0 in its Ounce preset); anything else means the table entry is wrong for this build, and nothing is written.
static void hold_zgw_heap_mode(int plugin) {
    int k = zgw_entry(plugin);
    if (k < 0) return;
    const RtLoaded *m = loaded(plugin_tab[plugin].module);
    if (k == 0 && m->data_off <= 0x1a2ec4 && m->size >= 0x1a2ecc)
        pose_options = m->base + 0x1a2ec4;
    uint64_t off = zgw_heap_tab[k].limit_off;
    if (off < m->data_off || off + 4 > m->size) {
        rt_log("plugins: %s: the heap mode limit at +%#llx is outside its data; not held", zgw_heap_tab[k].name,
               (unsigned long long)off);
        return;
    }
    uint32_t was, zero = 0;
    memcpy(&was, (const void *)(uintptr_t)(m->base + off), 4);
    if (was > 1) {
        rt_log("plugins: %s: the heap mode limit at +%#llx holds %u, not 0 or 1; not held, and the heap may reach ZGW's "
               "mode 1", zgw_heap_tab[k].name, (unsigned long long)off, was);
        return;
    }
    memcpy((void *)(uintptr_t)(m->base + off), &zero, 4);
    rt_log("plugins: %s: heap layout mode held at 0 (was a limit of %u); the port grows the heaps for the resolution",
           zgw_heap_tab[k].name, was);
}
#endif

// Memory sizing runs before the patch sets are switched on. Reserve for the largest scale the build can apply.
int plugins_has_zgw_heap(void) {
#if RT_PLUGIN_COUNT
    for (int i = 0; i < RT_PLUGIN_COUNT; i++)
        if (zgw_entry(i) >= 0) return 1;
#endif
    return 0;
}

int plugins_heap_known(void) {
#if RT_PLUGIN_COUNT
    for (int i = 0; i < RT_PLUGIN_COUNT; i++)
        if (zgw_entry(i) < 0 && plugin_writes_heapdef(write_tab, NWRITES, i, rt_game_version)) return 0;
#endif
    return 1;
}

#if RT_PLUGIN_COUNT
// Runs the init of a plugin and says in why what is against using it, "" for nothing.
static void run_init(Cpu *c, int plugin, uint8_t **before, char *why, size_t cap) {
    const RtLoaded *m = loaded(plugin_tab[plugin].module);
    int first = plugin_env.naliases;
    rt_log("plugins: ENTER %s DT_INIT at %#llx", m->name, (unsigned long long)m->init);
    const char *refused = plugin_env_run(c, m);
    if (refused[0]) snprintf(why, cap, "its init asked for what the port does not serve: %s", refused);
    plugin_env_publish(first);
    compare(plugin, before, why, cap);
    char sum[65];
    plugin_sha256(m->base, m->text_end, sum);
    if (!why[0] && strcmp(sum, plugin_tab[plugin].sha256))
        snprintf(why, cap, "its code after the init is not the one the build lifted");
}

// Why a plugin whose mod is on cannot even be started; NULL when it can.
static const char *not_startable(int plugin) {
    const RtLoaded *m = loaded(plugin_tab[plugin].module);
    if (!m) return "its file is not the one the build lifted";   // loader.c did not load it
    return m->init ? NULL : "it has no DT_INIT";
}
#endif

int plugins_start(Cpu *c, const RtLoaded *sdk) {
    if (!opened) return 0;
#if RT_PLUGIN_COUNT
    struct { int runs; char why[256]; } p[RT_PLUGIN_COUNT] = {0};
    int runs = 0, on = 0;
    for (int i = 0; i < RT_PLUGIN_COUNT; i++) {
        if (!rt_patch_enabled(plugin_tab[i].set)) continue;   // its mod is off
        const char *why = not_startable(i);
        if (why) mods_plugin_off(plugin_tab[i].set, why);
        else runs += p[i].runs = 1;
    }
    if (!runs) {
        plugin_env_close();
        return 0;
    }
    uint64_t start = plat_now_ms();
    rt_log("boot: ENTER %s DT_INIT first: a mod plugin's init runs before the game's constructors", sdk->name);
    rt_call(c, sdk->init, 0);
    uint8_t **before = plugin_copies(0);
    for (int i = RT_PLUGIN_COUNT; i-- > 0;)
        if (p[i].runs) run_init(c, i, before, p[i].why, sizeof p[i].why);
    plugin_copies_free(before);
    plugin_env_close();
    for (int i = 0; i < RT_PLUGIN_COUNT; i++) {
        if (!p[i].runs) continue;
        const char *name = plugin_tab[i].module;
        if (p[i].why[0]) {
            rt_log("plugins: %s stays off: %s", name, p[i].why);
            mods_plugin_off(plugin_tab[i].set, p[i].why);
            continue;
        }
        int hooks = 0;
        for (int k = 0; k < NWRITES; k++) hooks += write_tab[k].plugin == i;
        rt_log("plugins: %s: init ran, %d hooks on (set %s)", name, hooks, rt_patch_name(plugin_tab[i].set));
        hold_zgw_heap_mode(i);
        on++;
    }
    rt_log("plugins: %d of %d plugins on in %llu ms (%d process-memory maps, %d kept)", on, runs,
           (unsigned long long)(plat_now_ms() - start), plugin_env.naliases, plugin_env_mapped());
    mem_plugin_writes = on > 0;   // before main's DT_INIT makes its RELRO read-only (memory.c mem_set_permission)
    if (on && cfg_bool("TOTK_PLUGIN_TRACE")) rt_log("plugins: trace: %d hook entries counted", trace_entries());
    return 1;
#else
    (void)c, (void)sdk;
    return 0;
#endif
}
