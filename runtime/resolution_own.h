// What the three files behind the game's resolution share. resolution.c turns the settings into sizes and hands them to
// the game, heap_growth.c works out how much larger the game's heaps get for them and what of it the game can take, and
// heap_table.c reads and edits the table the game takes its heap sizes from.
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef struct { unsigned w, h; } ResSize;

// The sizes the game ships with.
#define RES_OUT ((ResSize){1920, 1080})
#define RES_SCENE ((ResSize){1600, 900})
#define RES_SHADOW 960   // the sun's shadow map

// ---- heap_growth.c
enum {   // the heaps this port knows by size, as shipped, in KiB
    HEAP_TARGETS_KIB = 113664,   // "DynamicTextureAllocatorMem": the render targets of output, scene and sun shadow
    HEAP_GRASS_KIB = 9318,
    HEAP_TEXTURE_KIB = 506880,   // "TextureHeap" of 1.2.1 and 1.4.3: what a mod's own table is measured against
    HEAP_ACTORS_KIB = 385024,    // "ActorInstanceHeap" of 1.4.3
};
#define HEAP_TEXTURE_SLIDER_MB 16384u   // the most TOTK_TEX_HEAP_EXTRA_MB takes

// The most pixels a scene may have next to this output and shadow map before the render target heap gets too large.
double heap_scene_pixels(ResSize out, unsigned shadow);
// Settles every growth for the sizes, once, before anything asks for one: scene is the largest the run can ask for.
// Returns the shadow map size that fits (0: the game's own), which is at most the one given.
unsigned heap_growth_settle(ResSize out, ResSize scene, unsigned shadow);
int heap_grass_percent(void);      // TOTK_GRASS_RANGE as granted
int heap_texture_far(void);        // the texture heap outgrows the reach of the game's own pool placement

// ---- heap_table.c: Product.Nin_NX_NVN.HeapDef.byml.zs
typedef struct {
    uint8_t *raw;     // the unpacked table, malloc'd
    size_t size;
    uint32_t heaps;   // its dictionary of heaps
} HeapTable;

// Unpacks packed[0..n); 0 when it is no such table. The log names the reason, if there is one to name, and what
// follows from it.
int heap_table_open(HeapTable *t, const void *packed, size_t n, const char *follows);
int32_t *heap_table_size(const HeapTable *t, const char *heap);   // its size in KiB, in place; NULL when it has none
void *heap_table_pack(const HeapTable *t, size_t *n);             // malloc'd; NULL on failure
void heap_table_close(HeapTable *t);
uint64_t heap_table_mods_kib(void);   // the most an enabled mod's own table grows the texture heap; reads them all
