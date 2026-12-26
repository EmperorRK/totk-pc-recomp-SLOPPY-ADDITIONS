// The game's table of heap sizes, System/HeapSize/Product.Nin_NX_NVN.HeapDef.byml.zs: a zstd frame around a BYML file
// whose root holds a dictionary "Heaps", with one dictionary per heap and its "Size" in KiB. Integers stand in the
// dictionary entry itself, so a size is changed in place.
//
// Texture packs made for emulators bring a table of their own with a larger "TextureHeap" (HDPacks.com's 4K pack: 3.3 GiB
// more, for an emulated 8 GB console). Handed to the game as it is, that table asks for memory the application pool does
// not have, and the game dies at the start (#673). So the port reads how much each mod's table wants before it sizes the
// pool, grows the pool by that, and rom_made.c puts the same growth into a table without the pack's (heap_sizes).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zstd.h>

#include "gamefile.h"
#include "host.h"
#include "mods.h"
#include "platform/platform.h"
#include "resolution_own.h"

#define TABLE_PATH "System/HeapSize/Product.Nin_NX_NVN.HeapDef.byml.zs"
#define TABLE_MOST (64u << 20)   // far above the shipped table's 9 KB; a larger one is damaged

static int is_table(HeapTable *t) {
    Byml b;
    uint8_t type;
    if (!byml_open(&b, t->raw, t->size) || b.big) return 0;
    unsigned version = t->raw[2] | t->raw[3] << 8;
    return version >= 2 && version <= 7 && byml_get(&b, b.root, "Heaps", &type, &t->heaps) && type == BY_DICT;
}

int heap_table_open(HeapTable *t, const void *packed, size_t n, const char *follows) {
    *t = (HeapTable){0};
    if (ZSTD_getDictID_fromFrame(packed, n)) {
        rt_log("resolution: the HeapDef table needs a zstd dictionary; %s", follows);
        return 0;
    }
    unsigned long long size = ZSTD_getFrameContentSize(packed, n);   // unknown and error are the two largest numbers
    if (size > TABLE_MOST) {
        rt_log("resolution: the HeapDef table is not a zstd frame with a size; %s", follows);
        return 0;
    }
    t->size = (size_t)size;
    t->raw = malloc(t->size + 1);
    if (t->raw && ZSTD_decompress(t->raw, t->size, packed, n) == t->size && is_table(t)) return 1;
    heap_table_close(t);
    return 0;
}

void heap_table_close(HeapTable *t) {
    free(t->raw);
    *t = (HeapTable){0};
}

int32_t *heap_table_size(const HeapTable *t, const char *heap) {
    Byml b;
    uint8_t type;
    uint32_t entry;
    if (!t->raw || !byml_open(&b, t->raw, t->size)) return NULL;
    if (!byml_get(&b, t->heaps, heap, &type, &entry) || type != BY_DICT) return NULL;
    size_t at = byml_place(&b, entry, "Size", &type);
    return at && type == BY_INT ? (int32_t *)(t->raw + at) : NULL;
}

void *heap_table_pack(const HeapTable *t, size_t *n) {
    size_t room = ZSTD_compressBound(t->size);
    void *packed = malloc(room);
    if (!packed) return NULL;
    *n = ZSTD_compress(packed, room, t->raw, t->size, 1);
    if (!ZSTD_isError(*n)) return packed;
    free(packed);
    return NULL;
}

// ---- the texture heap of a table

static int32_t texture_kib(const void *packed, size_t n, const char *follows) {   // 0: none to be read
    HeapTable t;
    if (!heap_table_open(&t, packed, n, follows)) return 0;
    const int32_t *size = heap_table_size(&t, "TextureHeap");
    int32_t kib = size ? *size : 0;
    if (!size) rt_log("resolution: the HeapDef table has no TextureHeap size; %s", follows);
    heap_table_close(&t);
    return kib;
}

static int32_t texture_kib_under(const char *romfs, const char *follows) {   // the same for a mod's RomFS folder
    char path[2300];
    if (snprintf(path, sizeof path, "%s/%s", romfs, TABLE_PATH) >= (int)sizeof path) return 0;
    uint64_t n = 0;
    void *packed = plat_file_read(path, &n);
    int32_t kib = packed ? texture_kib(packed, (size_t)n, follows) : 0;
    free(packed);
    return kib;
}

static uint64_t growth_of(int32_t kib) { return kib > HEAP_TEXTURE_KIB ? (uint64_t)(kib - HEAP_TEXTURE_KIB) : 0; }

int res_heapdef_tex_grown(const void *packed, size_t n) {
    return growth_of(texture_kib(packed, n, "the mod's table stays the base")) != 0;
}

int res_heapdef_plain(const void *packed, size_t n) {
    int32_t kib = texture_kib(packed, n, "it does not stand in for the texture pack's table");
    return kib > 0 && !growth_of(kib);
}

uint64_t res_heapdef_file_tex_grow_kib(const char *romfs) {
    return growth_of(texture_kib_under(romfs, "the Texture packs tab does not count it"));
}

static void look_at_mod(const char *name, const char *romfs, void *most) {
    char follows[400];
    snprintf(follows, sizeof follows, "mod %s: its texture heap growth is left out", name);
    int32_t kib = texture_kib_under(romfs, follows);
    if (!kib) return;
    uint64_t grow = growth_of(kib), top = (uint64_t)HEAP_TEXTURE_SLIDER_MB << 10;
    rt_log("resolution: mod %s ships a HeapDef with TextureHeap %d KiB (the game's %d KiB)%s", name, kib, HEAP_TEXTURE_KIB,
           grow ? ": the port grows the texture heap by the difference (res_tex_heap_pool_bytes)" : "");
    if (grow > top) grow = top;
    if (grow > *(uint64_t *)most) *(uint64_t *)most = grow;
}

// mem_init asks before the mods are scanned, so this goes over the mods folder itself (mods_peek_romfs).
uint64_t heap_table_mods_kib(void) {
    uint64_t most = 0;
    mods_peek_romfs(look_at_mod, &most);
    return most;
}
