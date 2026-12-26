// The size of the picture (resolution.c), and the room in the game's heaps that this and other settings need.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "cpu.h"

// ---- the picture
void res_init(void);                                    // after rt_patches_init
void res_present(Cpu *c);                               // between two frames: a new size takes effect
void res_sizes(unsigned output[2], unsigned scene[2]);  // in effect; the scene is drawn smaller and scaled up with DLSS or FSR
void res_wanted(unsigned output[2]);                    // from the settings
void res_asked(unsigned output[2]);                     // the same, also if there is no layout for that shape, which makes it 16:9
int res_is_16x9(unsigned w, unsigned h);                // near enough
int res_wants_wide_overlay(const unsigned output[2]);   // another shape, in a version where the camera can follow
int romfs_shaped_ready(unsigned w, unsigned h);         // there are layouts for this shape (rom_folders.c)
int romfs_shaped_prompts_ready(const char *folder, unsigned w, unsigned h);   // and with the buttons of another controller
void res_fov_live(void);                                // TOTK_FOV and TOTK_DYNAMIC_RES, when settings change
void res_dynres_live(void);
int res_dlss_mode(const char *mode);                    // TOTK_DLSS while the game runs
float res_dlss_lod_bias(void);                          // sharper textures for a scene that is scaled up; 0 or less
int res_dlss_dll(void);                                 // the libraries are there: DLSS, and AMD's two for FSR 4
int res_ffx_dlls(void);
void res_fn_hit(uint64_t function, uint64_t x0);        // the renderer's own object, seen at the start (guest_calls.c)

// ---- heaps. The game fixes their sizes in a table (HeapDef), which rom_made.c serves with larger ones. "kib" is what a heap gets,
// ---- "bytes" what the application's memory needs for that, in steps of 2 MiB.
uint64_t res_heap_extra_kib(void), res_heap_extra_bytes(void);                 // textures
uint64_t res_grass_heap_extra_kib(void), res_grass_heap_extra_bytes(void);     // TOTK_GRASS_RANGE
uint32_t res_grass_cut_px(void);                                               // and the side of its map of cut grass
uint64_t res_actor_heap_extra_kib(void), res_actor_heap_extra_bytes(void);     // actors, for draw distance and other players
uint64_t res_coop_pool_extra_bytes(void);                                      // memory for other players
uint64_t res_tex_heap_extra_bytes(void);                // TOTK_TEX_HEAP_EXTRA_MB: what the texture heap grows by
uint64_t res_tex_heap_pool_bytes(void);                 // and what that needs, ZGW's part included
int res_tex_heap_low_memory(void);                      // texture packs want more than this PC can spare
enum {                                                  // why the texture heap got less than it was to get
    RES_TEX_FULL,        // it did not
    RES_TEX_BUDGET,      // resolution, shadows and grass left less
    RES_TEX_SLIDER,      // and that is less than a texture pack asks for
    RES_TEX_POOL32,      // 1.1.0 has 4 GiB in all, and the texture loader of 1.2.1 counts no further
    RES_TEX_LIMIT,       // the game takes no more
    RES_TEX_MEMORY,      // the PC has no more (heap_guard.c)
};
int res_tex_heap_status(uint64_t *asked_kib, uint64_t *given_kib);
int res_heapdef_build(const void *in, size_t n, void **out, size_t *out_n, int *actors_grown);   // the table with larger heaps
void res_heapdef_served(void);
int res_heapdef_tex_grown(const void *in, size_t n);    // someone's table: a texture pack's, which makes that heap larger
int res_heapdef_plain(const void *in, size_t n);        // or one that does not
uint64_t res_heapdef_file_tex_grow_kib(const char *romfs);   // by how much the one in this folder does

// ---- draw distance (draw_distance.c)
uint64_t draw_distance_actor_heap_extra_kib(void), draw_distance_actor_heap_extra_bytes(void);
int draw_distance_pack_build(const char *path, int is_actor, const void *in, size_t n, const void *dictionary, size_t dictionary_n, void **out,
                             size_t *out_n);
int draw_distance_patch_actor_table(void *data, size_t n, int preset);   // for its probe
int draw_distance_patch_lod_pack(void *data, size_t n, int preset);

// ---- mods with much content (mod_heaps.c)
typedef struct { const char *heap; uint32_t kib; } ModHeapRoom;
const ModHeapRoom *mod_heaps_rooms(int *n);
uint64_t mod_heaps_extra_kib(void), mod_heaps_extra_bytes(void);
int mod_heaps_learn(const char *heap);                  // the game crashed after this one was full: more at the next start
int mod_heaps_restbl_learned(void (*raise)(const char *resource, int count, void *argument), void *argument);   // the same for resources
const char *mod_heaps_learned_file(void);

// ---- watching them
void heap_watch_init(void);                             // heap_watch.c: which ones were full
void heap_watch_crash_report(void);
void heap_meter_frame(void);                            // heap_meter.c: how full the texture heap is
int heap_meter_tex(uint64_t *used, uint64_t *peak, uint64_t *size);   // 0 if not known (yet)
void heap_meter_log(uint64_t frame);
void heap_meter_tree(uint64_t heap);                    // TOTK_HEAP_TREE=1
