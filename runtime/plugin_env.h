// The process a mod plugin's init finds around it (plugin_env.c), for the two users of it: the start of the game
// (plugin_init.c) and the service run that makes the build's record (plugin_record.c). Startup only, one thread.
#pragma once
#include <stdint.h>

#include "host.h"

#define PLUGIN_PAGE 0x1000ull

// One svcMapProcessMemory: dst shows the bytes of src, a part of a module. seen: the bytes as both sides last agreed
// on them; freed and NULL once unmapped.
typedef struct { uint64_t dst, src, size; uint8_t *seen; } PluginAlias;

enum { PLUGIN_ALIASES = 2048, PLUGIN_IMPORTS = 64, PLUGIN_SVCS = 0x80, PLUGIN_INFOS = 19 };
#define PLUGIN_INFO_PROCESS 65001u   // GetInfo: the handle of the current process

typedef struct {
    RtRange rtld, pool;                  // the stand-in for rtld, and the free room its aliases go to
    PluginAlias alias[PLUGIN_ALIASES];   // in the order they were mapped, the unmapped ones too
    int naliases;
    // what the inits asked for
    uint64_t svc[PLUGIN_SVCS], info[PLUGIN_INFOS], info_process;
    struct { const char *name; uint64_t calls; } import[PLUGIN_IMPORTS];
    int nimports;
} PluginEnv;
extern PluginEnv plugin_env;

int plugin_env_in_layout(void);          // 1 when the build's layout has a plugin module
// Finds rtld's place below main. early: a file that cannot be read leaves the size 0 instead of ending the game.
void plugin_env_place_rtld(int early);
void plugin_env_open(void);              // before ldr_load: the hooks, the pool and rtld
void plugin_env_close(void);             // the game's own calls see the process as without plugins
void plugin_env_refuse(const char *why); // notes the first refusal of the running init
// Called at every refusal when set: the service run writes its record there and ends.
extern void (*plugin_env_refused)(const char *why);
// Runs the DT_INIT of m. "" or the first thing it asked for that the port does not serve.
const char *plugin_env_run(Cpu *c, const RtLoaded *m);
void plugin_env_publish(int first);      // what was written through the aliases from number `first` on reaches its source
int plugin_env_mapped(void);             // the aliases still mapped

// Copies of the loaded modules, by module number; NULL for a plugin unless plugins is set.
uint8_t **plugin_copies(int plugins);
void plugin_copies_free(uint8_t **copies);
// The offset of the first page at or after off in which m is not its copy any more; m->size when there is none.
uint64_t plugin_changed_page(const RtLoaded *m, const uint8_t *copy, uint64_t off);
void plugin_sha256(uint64_t addr, uint64_t size, char hex[65]);
