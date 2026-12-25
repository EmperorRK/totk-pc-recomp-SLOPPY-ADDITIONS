// The game's code modules and its version, as seen from outside the loader (loader.c). loader.h is for the loader itself.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "dispatch.h"

// ---- modules, once ldr_load is done: main, subsdk0, sdk, and then those of mods
typedef struct {
    const char *name;
    uint64_t base, size;
    uint64_t text_end, data_off;           // from the base: where the code ends and the writable data begins
    uint64_t init;                         // the start-up code (DT_INIT), 0 without one
    uint64_t init_array, init_array_size;  // the constructors it calls, and their size in bytes
    uint64_t ctor_flag;                    // where the SDK keeps how far that is
    int plugin;                            // a mod's
} RtLoaded;
void ldr_load(const char *exefs);
int ldr_count(void);
const RtLoaded *ldr_module(int i);
int ldr_plugin_count(void);
extern GuestFn ldr_plugin_import;          // if set before ldr_load, all functions a plugin imports go here (plugin_init.c)
// The runtime library is built before a player's mods are known, so it cannot use the number of modules in layout.h
#define RT_MAX_MODULES 32

// ---- names and addresses
uint64_t ldr_symbol(const char *name);     // what a module exports, 0 if none does
uint64_t ldr_plt_stub(const char *module, const char *name);   // through which this module calls it, 0 if it does not
const char *ldr_describe(uint64_t address, char *out, int size);   // "main+0x1234 (function+0x10)", "plugin0 (the mod)+0x10", "host <name>"
const char *ldr_label(uint64_t address, int *plugin);          // only the module, NULL outside all of them

// ---- files
uint8_t *ldr_read_verified(const char *exefs, const char *file, size_t *size);   // one of the game's, to be freed; fatal if it is
                                                                                 // not what this program was made from
uint8_t *ldr_read_checked(const char *exefs, const char *file, size_t *size, int *known);   // only says whether it is
uint64_t ldr_nso_size(const char *exefs, const char *file, int may_fail);        // its size in memory; may_fail: 0 instead of fatal
void ldr_map_image(const char *exefs, const char *file, uint64_t base, uint64_t *text_end, uint64_t *data_off);   // put there, not
                                                                                 // linked; the caller has reserved the place
int ldr_plugins_gone(uint32_t *key);       // plugins of this build without a file now; key becomes different for different ones

// ---- what tools/build_game.py writes into modules.c
typedef struct { const char *file, *sha256; } RtFileHash;
extern const RtFileHash rt_exefs_sha256[];
extern const int rt_exefs_sha256_count;
extern const char rt_default_exefs[], rt_default_romfs[], rt_default_profile[];
extern const char rt_port_version[];       // all of it, for logs and updates: "1.9.1-custom+0123456"
extern const char rt_port_label[];         // for players: "1.9.1"
extern const int rt_game_version;          // 110, 121 or 143
#define RT_V110 (rt_game_version == 110)
#define RT_V143 (rt_game_version >= 143)
