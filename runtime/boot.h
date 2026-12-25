// How the program was started, and what runs in it: the game (boot.c), or one of the probes (main.c has the list).
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "modules.h"

typedef struct {
    const char *exefs, *romfs, *profile;   // folders
    int boot;                              // --boot: only until the game's graphics begin
    double seconds;                        // --seconds: the game's time to run for, 0 without an end
    const char *shot;                      // --shot: a picture of the last frame goes there
    const char *gpu;                       // TOTK_GPU
    const char *plugin_init;               // --plugin-init: only start the plugins, and write what they did there
} RtConfig;
const RtConfig *rt_config(void);

void rt_boot(void);
void rt_boot_plugin_init(void);
void rt_boot_event(const char *what, Cpu *c, const char *detail);   // the game got to "checkpoint" or "nvn"
typedef struct { uint64_t svcs, threads, host_calls; } RtStats;
RtStats rt_stats(void);                    // how many so far (svc.c)

// ---- plugins of mods (plugin_init.c, plugin_env.c and plugin_record.c), in the order in which they are called
int plugins_heap_known(void);              // before there is any memory: the port knows how each plugin wants the heap
void plugins_reserve_rtld(void);
void plugins_setup(void);                  // before ldr_load
int plugins_start(Cpu *c, const RtLoaded *sdk);      // before the game's constructors. 1: the SDK's start-up code ran as well
uint64_t plugins_import_caller(void);      // the place in a plugin that called the import now running on this thread, or 0
void plugin_init_setup(void);              // the same for --plugin-init
void plugin_init_run(Cpu *c, const RtLoaded *sdk);   // does not return
// What ZGW's plugin tells, if it is there
int plugins_has_zgw_heap(void);
unsigned plugins_pose_options(void);
uint64_t *plugins_zgw_gear_read(uint64_t *back);
uint64_t plugins_zgw_placement_table(void);

// ---- beside the game
void discord_init(void);
void playtime_init(void);
void playtime_save(void);
int playtime_get(uint64_t *total_s, uint64_t *session_s);

// ---- probes: checks of one part each. What they return is the program's exit code
int probe_cfg(void), probe_dpi(void), probe_mods(void), probe_playtime(void), probe_discord(void);
int probe_loader(void), probe_kernel(void), probe_ipc(void), probe_services(void), probe_fs(void), probe_draw_distance(void);
int probe_gfx_abi(void), probe_vkdevice(void), probe_nvn(void), probe_nvn_tex(void), probe_window(void), probe_shader(void);
int probe_vkmem(void), probe_vkexec(void), probe_astc(void), probe_movie(void);
int probe_census_dir(char *out, size_t size);   // where they find the game's shaders
int vk_pipeline_prepare_shaders(void);          // --prepare-shaders and --warm-shaders
int vk_pipeline_warm_shaders(void);
