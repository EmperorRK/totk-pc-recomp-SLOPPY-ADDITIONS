// The files served in place of the game's own, or beside them: which there are, and which one wins a path that several
// want. A plain list without I/O; the parts of the start (rom_start.h) fill it.
//
// First every candidate goes in with overlay_add. overlay_contest then leaves one per path and sorts the list: from there
// on overlay_find works, and overlay_serve replaces or adds single files. overlay_number ends the start.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "platform/platform.h"
#include "rom_index.h"

// Who a file is from, the later the stronger. FROM_LIST is a folder with a manifest.tsv of the player's own
// (TOTK_ROMFS_MODS). FROM_TEXTURES is an HD texture pack: a mod, but below every other one, whatever the player's order.
enum { FROM_PORT, FROM_LIST, FROM_TEXTURES, FROM_MOD };
// Within one mod, the later the stronger: its own files, those merged from several mod archives (the top archive holds
// them), its mod patches 0, 1, ... Of FROM_LIST -1 is the Portuguese text pack (rom_patches.c portuguese).
enum { PART_OWN, PART_MERGED, PART_PATCH };

typedef struct {
    uint64_t file;       // the number in the RomFS; ROM_NONE for one the game lacks, until overlay_number
    const char *name;    // the path in the RomFS, in the game's spelling
    const char *path;    // the file on disk
    PlatFileId id;       // that file when the start looked at it; id.size is the size served
    int from, mod, part; // mod: its place in mods_at, 0 the top one; -1 for none
    uint8_t listed;      // id is from the folder listing, not from the opened file
    uint8_t sized;       // made by the port and larger than the game's: gets an entry in the resource size table, as a
                         // mod's file does
} Overlay;
typedef struct { Overlay *at; size_t n, cap; } OverlayList;

void overlay_add(OverlayList *l, const Overlay *o);       // copies o, its name and its path
void overlay_join(OverlayList *l, OverlayList *more);     // moves all of more to the end of l
// Keeps those keep() says 1 for, in their order; it sees each one in its place, from the first to the last.
void overlay_filter(OverlayList *l, int (*keep)(const Overlay *o, void *ctx), void *ctx);
void overlay_free(OverlayList *l);

int overlay_beats(const Overlay *a, const Overlay *b);    // a serves a path both want
// Leaves the strongest per path; beaten(o, by) for each other one, before it goes.
void overlay_contest(OverlayList *l, void (*beaten)(const Overlay *o, const Overlay *by));
Overlay *overlay_find(const OverlayList *l, uint64_t file, const char *name);   // name counts when file is ROM_NONE
// The file at path serves instead of the one there, whose owner stays, or as a new one of the port's. The result is good
// until the next change of the list.
Overlay *overlay_serve(OverlayList *l, uint64_t file, const char *name, const char *path, const PlatFileId *id);
// Gives the added files their numbers in x. Returns how many there are.
size_t overlay_number(OverlayList *l, RomIndex *x);
