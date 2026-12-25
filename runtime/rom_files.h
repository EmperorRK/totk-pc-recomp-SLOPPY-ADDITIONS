// The bytes behind the game's RomFS, for the steps of the start (rom_start.h) and for romfs.c: the image, the files served
// in its place, the game's zstd dictionaries, and files the port makes itself. All of it before the game runs on the
// starting thread, except where a call says that any thread may make it.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "overlay.h"
#include "platform/platform.h"
#include "rom_index.h"

extern RomIndex rom;            // the names of the game's files, and of the added ones when the start is done
extern OverlayList overlays;    // the files served in place of them; unchanged once the start is done

void rom_need(int ok, const char *what);                  // stops the game when not ok
int rom_ends(const char *s, const char *tail);
// item(k, ctx) for each k below n, on several threads; back when all are done.
void rom_each(size_t n, void (*item)(size_t k, void *ctx), void *ctx, const char *thread_name);

// ---- files on disk; any thread
int64_t rom_pread(PlatFile *f, void *buf, uint32_t n, uint64_t off);   // plat_file_pread, also into frozen guest memory
int rom_stamp(const char *path, PlatFileId *id);          // what tells this file from a changed one; 0 when unreadable
int rom_same(const PlatFileId *a, const PlatFileId *b);
int rom_sha(PlatFile *f, uint64_t off, uint64_t n, char hex[65]);   // the SHA-256 of a part; 0 and "" when unreadable
int rom_file_sha(const char *path, char hex[65]);         // of a whole file

// ---- the image, romfs.bin
void rom_image_open(const char *path, uint64_t size);     // stops the game when it is missing or of another size
// TOTK_ROMFS_VERIFY=full: compares its SHA-256 once; a small file in dir (or TOTK_ROMFS_PROOF_DIR) says it was done.
// TOTK_ROMFS_VERIFY=force: at every start.
void rom_image_verify(const char *sha256, const char *dir);
const char *rom_image_path(void);
void rom_image_stamp(PlatFileId *id);
int rom_image_read(void *buf, uint64_t n, uint64_t off);  // any thread; 0 when it cannot
int rom_image_sha(uint64_t off, uint64_t n, char hex[65]);
const uint8_t *rom_image_map(void);                       // the whole image in memory with TOTK_ROMFS_MMAP=1, else NULL
PlatFile *rom_image_file(void);                           // the open file; it stays open

// ---- whole files, malloc'd; NULL when missing, unreadable or over 64 MiB. keeps: what the game does without, for the
// log; NULL for no line
void *rom_original(uint64_t file, size_t *n);             // the game's own copy, whatever serves in its place
void *rom_served(const char *name, size_t *n, const char *keeps);   // as the game reads it
// out[0..n) (malloc'd, freed here) serves as `name` from now on: written to <profile>/<sub>/<last part of name>. what: the
// change, for the log; NULL for no line. The list's entry, or NULL when the file cannot be written.
Overlay *rom_make(const char *name, void *out, size_t n, const char *sub, const char *what, const char *keeps);

// ---- zstd with the dictionaries of Pack/ZsDic.pack.zs, which are read at the first call; any thread
int rom_dictionaries(void);                               // how many there are
uint8_t *rom_unpack(const void *z, size_t n, size_t *out_n);   // malloc'd; NULL when z is no frame these can read
// malloc'd; NULL when it fails. dictionary: the end of its name, or NULL for a frame without one.
void *rom_pack(const void *raw, size_t n, const char *dictionary, size_t *out_n);
