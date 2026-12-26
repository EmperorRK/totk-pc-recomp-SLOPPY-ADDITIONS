// The names in the game's RomFS and the files mods add to it: finding a path, listing a folder. No I/O; romfs.c reads the
// index file and the image.
//
// A file has a number: its row in the index for one of the game's, x->n + k for added file k. Both kinds are in strcmp
// order of their paths, which have no leading '/'.
#pragma once
#include <stddef.h>
#include <stdint.h>

#define ROM_NONE UINT64_MAX   // no such file

typedef struct {
    const uint8_t *rows;       // the index file, rom_index.c has its layout
    const char *names;
    uint64_t n;                // the game's files
    const char **added;        // sorted; the paths belong to the caller
    size_t nadded;
    uint32_t *folded, mask;    // rom_find_any_case's table
} RomIndex;
typedef struct { const char *name; uint64_t offset, size; } RomFile;   // an added file has offset and size 0

// x over an index file's bytes, which stay the caller's and must outlive it. Every row is checked, against an image of
// image_size bytes too. NULL, or what is wrong with the file.
const char *rom_index_open(RomIndex *x, const uint8_t *bytes, size_t size, uint64_t image_size);
// The files mods add, in any order, none of them one of the game's and none twice. Once, before the lookups that shall
// see them. 0 without memory.
int rom_index_add(RomIndex *x, const char *const *paths, size_t n);

RomFile rom_file(const RomIndex *x, uint64_t i);              // any number the calls below gave
uint64_t rom_find(const RomIndex *x, const char *path);       // one of the game's files
uint64_t rom_find_all(const RomIndex *x, const char *path);   // an added one too
// The game's file of that path, or else the first whose path differs from it in the case of ASCII letters only. The
// first call makes a table, so one thread at a time; rom_fold_done frees it. ROM_NONE without memory.
uint64_t rom_find_any_case(RomIndex *x, const char *path);
void rom_fold_done(RomIndex *x);
// The first of the game's files from number `from` on whose path starts with prefix and ends with suffix.
uint64_t rom_match(const RomIndex *x, const char *prefix, const char *suffix, uint64_t from);

// Folders are paths without a trailing '/', "" for the root. A folder exists when a file lies below it.
int rom_folder(const RomIndex *x, const char *folder);
// Calls each for what lies right in the folder until it returns 0: first the folders (i is ROM_NONE), then the files,
// both by name. 1, 0 when there is no such folder, -1 without memory.
int rom_list(const RomIndex *x, const char *folder, int (*each)(const char *name, uint64_t i, void *ctx), void *ctx);
