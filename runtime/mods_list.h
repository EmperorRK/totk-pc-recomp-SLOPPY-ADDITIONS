// The mod list as the files that make it share it: mods.c (which mods there are, their order and switches), mods_exefs.c
// (the code they bring), mods_merge.c (what is merged from several of them) and mods_patches.c (the fixes made for them).
// Everything else uses mods.h.
#pragma once
#include <stddef.h>

#include "mods.h"

typedef struct { ModInfo *at; int n; } ModList;   // the top mod first
extern ModList mod_list;

// ---- mods.c
int mods_beside_exe(char *out, size_t cap, const char *rel);          // <folder of totk.exe>/<rel>; 0 when it does not fit
int mods_find_part(const char *mod, const char *part, char *out, size_t cap);   // where a mod keeps "exefs", ...; "" nowhere
int mods_find_romfs(const char *mod, char *out, size_t cap);
int mods_listed(const char *list, const char *name);                  // whether a list of names with '|' between has it
int mods_ends(const char *s, const char *tail);                       // in any case
void mods_read_parts(ModInfo *m, const char *folder);                 // the parts m->exefs and m->cheats hold, and m->problem
void mods_write_keys(void);                                           // the order and every switch into the settings
void mods_conflicts_forget(ModPart part);                              // takes that part out of the table

// ---- mods_exefs.c
void mods_read_code(ModInfo *m, const char *folder);                  // m->exefs and the Atmosphere patches in folder

// ---- mods_merge.c
void mods_merge_resolve(void);                                        // what the setup merged, when it still fits the list
void mods_merge_reset(void);
void mods_merge_peek(void (*cb)(const char *name, const char *romfs, void *ctx), void *ctx);
int mods_options_changed(void);                                       // since the start

// ---- mods_patches.c
void mods_patches_find(void);
void mods_patches_reset(void);
