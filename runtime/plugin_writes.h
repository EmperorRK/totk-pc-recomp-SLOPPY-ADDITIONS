// What the build recorded of the words a mod plugin's init writes into the game's modules: RT_PLUGIN_WRITES of
// patches.h, made by recomp/patches.py from the `expect` lines of the plugin's patch set.
#pragma once
#include <stdint.h>
#include <string.h>

typedef struct {
    int plugin;            // its number in RT_PLUGINS
    const char *module;    // the game module written to, and where in it
    uint64_t off;
    uint32_t old, now;     // the word before and after
    int any;               // old and now do not count, only the place: a word of .data that no lifted code depends on
                           // (`expect ... * *`). Zonai Fieldworks takes its storage off a pool size there that grows
                           // with the resolution's texture heap.
} PluginWrite;

// RT_PLUGIN_WRITES(PLUGIN_WRITE) is the initializer of a table of them.
#define PLUGIN_WRITE(plugin, module, off, old, now, any) {plugin, module, off, old, now, any},

// The number of the record that covers a change of the word at module+off from old to now, -1 for none.
static inline int plugin_write_find(const PluginWrite *tab, int n, int plugin, const char *module, uint64_t off,
                                    uint32_t old, uint32_t now) {
    int i = 0;
    for (; i < n; i++) {
        const PluginWrite *w = &tab[i];
        if (w->off != off || w->plugin != plugin || strcmp(w->module, module)) continue;
        if (w->any || (w->old == old && w->now == now)) return i;
    }
    return -1;
}

// 1 when the plugin hooks the code in main that loads the heap layout (HeapDef), as ZGW's GameCompatibility does to
// pick a layout by itself. An unknown game version counts as hooked.
static inline int plugin_writes_heapdef(const PluginWrite *tab, int n, int plugin, int game_version) {
    static const struct { int version; uint64_t from, to; } loader[] = {
        {110, 0xebc600, 0xebcb00}, {121, 0xe7e300, 0xe7e800}, {143, 0xbe0b00, 0xbe1000},
    };
    for (int v = 0; v < 3; v++) {
        if (loader[v].version != game_version) continue;
        for (int i = 0; i < n; i++)
            if (tab[i].plugin == plugin && tab[i].off >= loader[v].from && tab[i].off < loader[v].to &&
                !strcmp(tab[i].module, "main"))
                return 1;
        return 0;
    }
    return 1;
}
