// Heap room for content mods: the game gives each of its subsystems one fixed-size heap, listed in
// System/HeapSize/Product.Nin_NX_NVN.HeapDef.byml.zs. Mods that add content fill some of them past their size, and the
// game then dies at start on a null pointer from a failed allocation, with no message of its own. Master Sabers (a
// standalone weapon pack, GameBanana 674068) crashed every start on 1.2.1 that way: its weapon tables in
// Pack/ResidentCommon.pack.zs did not fit into "RSDB" (9728 KiB shipped). Its author points players to "RSDB HeapSize
// Increase" (GameBanana 515897), a HeapDef that only raises RSDB to 15999 KiB; The Second Quest ships a HeapDef that
// raises RSDB and UI for its own files (rom_made.c heap_sizes).
//
// With mod_heap_room = 1 (the default) and at least one switched-on mod with RomFS files, the port adds the room below
// to the heaps such mods fill, on top of whatever the served HeapDef holds (a mod's own raise stays and gets the room
// too). heap_growth.c res_heapdef_build writes the sizes, rom_made.c heap_sizes serves the table, and memory.c grows
// the application pool and the heap region by the same amount, so no other heap shrinks. The heaps:
//   RSDB     the resident data tables (weapons, armour, actors: ResidentCommon, RSDB/*.rstbl): standalone item packs
//   UI       layouts, icons and message files of new items and menus
//   GameData the save-data flags table: mods that add flags
//   Sound    sound banks and SLink files: mods with their own sounds
//   Effect   particle and effect resources
//   XLink    the effect and sound links of new actors
// A heap that still runs out is named in the log and the crash report (heap_watch.c).
//
// Learned room: when the game crashes within two seconds of a failed allocation (heap_watch.c), the heap's name goes
// into <profile>/mods/heap-room.txt, one line "<count>\t<name>" per heap, the count raised at each such crash (at most
// LEARN_MAX). At the next starts a heap of the HeapDef table gets LEARN_KIB more room per count, on top of the room
// above, LEARN_POOL_KIB at most for all of them together, and a resource's own heap (its name is its path, the resource size table's key: the Hyrule Compendium's
// Game/PictureBookInfo/Weapon...bgyml was one) gets its entry raised by half per count plus 16 KiB
// (mod_heaps_restbl_learned, rom_sizes.c rom_sizes_build). Only with mod_heap_room = 1 and a content mod switched on;
// deleting the file forgets it. memory.c mem_init sizes the pool before main() knows the profile (--profile comes
// later), so the pool always holds LEARN_POOL_KIB for learned room (mod_heaps_extra_bytes) and the file is read at the
// first call once the profile is set (learned_load: res_heapdef_build, the resource size table, the crash report);
// mem_init's own budget calls (heap_growth.c heap_growth_settle) see the base rooms only.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "mods.h"
#include "platform/platform.h"

#define LEARN_MAX 6
#define LEARN_KIB 8192u
#define LEARN_POOL_KIB 16384u
#define LEARNED 32
#define ROOMS (6 + LEARNED)

static const ModHeapRoom base_rooms[] = {
    {"RSDB", 8192},
    {"UI", 8192},
    {"GameData", 4096},
    {"Sound", 8192},
    {"Effect", 4096},
    {"XLink", 1024},
};

static void any_romfs(const char *name, const char *romfs, void *ctx) {
    (void)name, (void)romfs;
    *(int *)ctx = 1;
}

static ModHeapRoom rooms[ROOMS];
static int nrooms;
static struct { char name[256]; int count; } learned[LEARNED];
static int nlearned;

static int learned_path(char *out, size_t cap) {
    const RtConfig *c = rt_config();
    return c && c->profile && *c->profile && snprintf(out, cap, "%s/mods/heap-room.txt", c->profile) < (int)cap;
}

static void learned_read(void) {
    char path[2200];
    uint64_t n = 0;
    char *text = learned_path(path, sizeof path) ? (char *)plat_file_read(path, &n) : NULL;
    nlearned = 0;
    for (char *line = text; text && line < text + n && nlearned < LEARNED;) {
        char *end = memchr(line, '\n', (size_t)(text + n - line));
        size_t len = end ? (size_t)(end - line) : (size_t)(text + n - line);
        char *tab = memchr(line, '\t', len);
        int count = atoi(line);
        size_t name_len = tab ? len - (size_t)(tab + 1 - line) : 0;
        while (name_len && (tab[name_len] == '\r' || tab[name_len] == ' ')) name_len--;
        if (tab && count > 0 && name_len && name_len < sizeof learned[0].name) {
            memcpy(learned[nlearned].name, tab + 1, name_len);
            learned[nlearned].name[name_len] = 0;
            learned[nlearned++].count = count > LEARN_MAX ? LEARN_MAX : count;
        }
        line += len + 1;
    }
    free(text);
}

// A resource's heap is named by its path (a '/' in it); the HeapDef's heaps have plain names.
static int is_resource(const char *name) { return strchr(name, '/') != NULL; }

// Decided once, on the first call (memory.c mem_init sizes the pool before the mods are scanned, so the switched-on
// mods with RomFS files are peeked at the way heap_table.c heap_table_mods_kib does).
static int active(void) {
    static int on = -1;
    if (on < 0) {
        int any = 0;
        if (cfg_bool("TOTK_MOD_HEAP_ROOM")) mods_peek_romfs(any_romfs, &any);
        on = any;
        if (on) {
            nrooms = (int)(sizeof base_rooms / sizeof *base_rooms);
            memcpy(rooms, base_rooms, sizeof base_rooms);
        }
    }
    return on;
}

// Adds the learned room to rooms[], once, after main() set the profile (see the top). The HeapDef heaps share
// LEARN_POOL_KIB, the room mem_init put into the pool for them.
static int learned_load(void) {
    static int done;
    char path[2200];
    if (!active()) return 0;
    if (done || !learned_path(path, sizeof path)) return 1;   // mem_init's calls (heap_growth.c heap_growth_settle) come before it
    done = 1;
    learned_read();
    uint32_t left = LEARN_POOL_KIB;
    for (int i = 0; i < nlearned; i++) {
        if (is_resource(learned[i].name)) continue;
        uint32_t kib = LEARN_KIB * (uint32_t)learned[i].count;
        if (kib > left) kib = left;
        left -= kib;
        int j = 0;
        while (j < nrooms && strcmp(rooms[j].heap, learned[i].name)) j++;
        if (!kib) continue;
        if (j < nrooms) rooms[j].kib += kib;
        else if (nrooms < ROOMS) rooms[nrooms++] = (ModHeapRoom){learned[i].name, kib};
    }
    for (int i = 0; i < nlearned; i++)
        rt_log("mods: heap room learned from %d earlier crash%s: %s gets %s", learned[i].count,
               learned[i].count == 1 ? "" : "es", learned[i].name,
               is_resource(learned[i].name) ? "a larger resource size entry" : "more HeapDef room");
    return 1;
}

const ModHeapRoom *mod_heaps_rooms(int *n) {
    *n = learned_load() ? nrooms : 0;
    return rooms;
}

int mod_heaps_restbl_learned(void (*raise)(const char *key, int count, void *ctx), void *ctx) {
    int n = 0;
    if (!learned_load()) return 0;
    for (int i = 0; i < nlearned; i++)
        if (is_resource(learned[i].name)) raise(learned[i].name, learned[i].count, ctx), n++;
    return n;
}

const char *mod_heaps_learned_file(void) {
    static char path[2200];
    return learned_path(path, sizeof path) ? path : NULL;
}

int mod_heaps_learn(const char *name) {
    char path[2200], buf[LEARNED * 280];
    if (!cfg_bool("TOTK_MOD_HEAP_ROOM") || !name || !*name || strchr(name, '\n') || !learned_path(path, sizeof path))
        return 0;
    if (!learned_load()) learned_read();   // the file holds the counts of earlier crashes either way
    int i = 0;
    while (i < nlearned && strcmp(learned[i].name, name)) i++;
    if (i == nlearned) {
        if (nlearned == LEARNED || strlen(name) >= sizeof learned[0].name) return 0;
        snprintf(learned[i].name, sizeof learned[i].name, "%s", name);
        learned[i].count = 0;
        nlearned++;
    }
    if (learned[i].count < LEARN_MAX) learned[i].count++;
    size_t at = 0;
    for (int k = 0; k < nlearned && at < sizeof buf; k++)
        at += (size_t)snprintf(buf + at, sizeof buf - at, "%d\t%s\n", learned[k].count, learned[k].name);
    if (at > sizeof buf) at = sizeof buf;
    char dir[2200];
    snprintf(dir, sizeof dir, "%s", path);
    char *cut = strrchr(dir, '/');
    if (cut) *cut = 0, plat_file_mkdir_p(dir);
    return plat_file_write(path, buf, at);
}

uint64_t mod_heaps_extra_kib(void) {
    int n;
    const ModHeapRoom *r = mod_heaps_rooms(&n);
    uint64_t kib = 0;
    for (int i = 0; i < n; i++) kib += r[i].kib;
    return kib;
}

// The pool's share, asked by mem_init before the profile is known: the base rooms and LEARN_POOL_KIB for learned room.
uint64_t mod_heaps_extra_bytes(void) {
    if (!active()) return 0;
    uint64_t kib = LEARN_POOL_KIB;
    for (size_t i = 0; i < sizeof base_rooms / sizeof *base_rooms; i++) kib += base_rooms[i].kib;
    return ((kib << 10) + 0x1fffff) & ~0x1fffffull;
}
