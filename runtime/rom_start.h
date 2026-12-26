// The steps between opening the game's RomFS and serving it (romfs.c start), in their order. Each works on the list of
// served files in rom_files.h.
//
//   rom_patches_load    the port's own folders and the mods', and one winner per path
//                       (it calls rom_mods_find and rom_mods_settle)
//   rom_made_grown      files the port makes that the size table has to know
//   rom_sizes_build     the resource size table for the mods' files and those
//   rom_made_rest       the other files the port makes, by the settings
#pragma once
#include <stddef.h>

#include "overlay.h"

// ---- rom_folders.c: the folders next to the game that tools/make_romfs_patches.py writes; before fs_init too
enum { ROM_DIR = 2100, ROM_NAME = 128 };
void rom_index_path(char out[ROM_DIR]);                   // romfs-index.bin next to totk.exe, or TOTK_ROMFS_INDEX
void rom_install_dir(char out[ROM_DIR]);                  // its folder
int rom_folder_ready(const char *folder);                 // that folder there has a manifest.tsv
// The folder the game resolution w x h takes of <prefix>-<w>x<h>[-hud..], made for that exact size, else for its shape;
// name is the one found, else the one that was looked for last. fallback: the one with the full HUD will do when the HUD
// width the settings ask for has none.
int rom_shaped(const char *prefix, unsigned w, unsigned h, int fallback, char name[ROM_NAME]);
const char *rom_hud_suffix(unsigned w, unsigned h);       // "-hud21x9", "-hud16x9" or "" for the full HUD
// The command that makes such a folder in the background, for the next start.
typedef struct {
    const char *argv[64];
    int n;
    char dir[ROM_DIR], python[1024], script[1100], romfs[ROM_DIR + 8], version[16], size[32], binds[ROM_DIR + 16];
} RomMaker;
int rom_maker(RomMaker *m, const char *out);              // 0 without the setup's tools; out stays the caller's
void rom_maker_add(RomMaker *m, const char *option, const char *value);   // value stays the caller's too
void rom_maker_shape(RomMaker *m, unsigned w, unsigned h);   // --aspect and --hud for that game resolution
void rom_maker_prompts(RomMaker *m, const char *folder);  // --prompts, and --binds for the keyboard ones
// Starts it, once per key while this process runs. 1 when it runs (or did), 0 when it could not start.
int rom_maker_start(RomMaker *m, const char *key);

// ---- rom_patches.c
void rom_patches_load(void);
int rom_layout_archive(const char *name);                 // the game's archive of UI layouts, which the patches change

// ---- rom_mods.c
void rom_mods_find(OverlayList *l);                       // every file of the mods that are on
void rom_mods_settle(void);                               // the contest over the whole list, counted on the mods and logged
const char *rom_owner(const Overlay *o);                  // whose it is, for the log
// The file has another size or time than the folder listing gave: the next start opens every mod file.
void rom_mods_listing_wrong(const char *path);

// ---- rom_sizes.c
const char *rom_sizes_name(void);                         // the RomFS path of the game's size table, "" without one
// A size table some mod ships; mod: -1 for the port's. other: made for another version of the game.
void rom_sizes_shipped(const char *path, int mod, int other);
void rom_sizes_build(void);

// ---- rom_made.c
void rom_made_grown(void);
void rom_made_rest(void);
