// The game's files on the host. nn::fs is answered by fs_host.c, with the RomFS from romfs.c and the save from
// save_live.c. This is what these files share and what the rest of the port asks them for.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "platform/platform.h"

// ---- nn::fs results. Those with two names are one code of the console for two reasons.
#define FS_R_PATH_NOT_FOUND 0x202u
#define FS_R_ALREADY_EXISTS 0x402u
#define FS_R_NOT_EMPTY 0x1002u
#define FS_R_UNSUPPORTED_OPEN 0x6402u      // the RomFS or a read-only save opened to write
#define FS_R_INVALID 0xe402u               // RomFS: a handle, offset or argument that cannot be
#define FS_R_TARGET_NOT_FOUND 0x7d402u     // no such save data or cache storage
#define FS_R_NOT_IMPLEMENTED 0x177202u     // the time of a RomFS file
#define FS_R_OUT_OF_RANGE 0x177a02u        // an offset past the end; a ReadFile without a size out that read less
#define FS_R_INVALID_ARGUMENT 0x2ee202u
#define FS_R_INVALID_PATH 0x2ee602u
#define FS_R_INVALID_OFFSET 0x2f5a02u
#define FS_R_INVALID_SIZE 0x2f5c02u
#define FS_R_NULLPTR 0x2f5e02u
#define FS_R_APPEND_REQUIRED 0x2f5e02u     // a write past the end of a file not opened to grow
#define FS_R_INVALID_MOUNT_NAME 0x2f6202u
#define FS_R_DIR_OPEN_MODE 0x2f7402u       // OpenDirectory for neither files nor folders, or with an unknown bit
#define FS_R_OPEN_MODE 0x307402u           // a read or write the file was not opened for
#define FS_R_ROMFS_WRITE 0x31b802u         // create, delete or rename in the RomFS
#define FS_R_ROMFS_TOTAL_SPACE 0x31bc02u

enum { FS_OPEN_READ = 1, FS_OPEN_WRITE = 2, FS_OPEN_APPEND = 4 };   // nn::fs::OpenMode
enum { FS_ENTRY_DIRECTORY = 0, FS_ENTRY_FILE = 1 };                 // nn::fs::DirectoryEntryType
enum { FS_DIR_DIRECTORIES = 1, FS_DIR_FILES = 2, FS_DIR_NO_FILE_SIZE = (int)0x80000000u };   // nn::fs::OpenDirectoryMode

// ---- romfs.c. Names are paths in the RomFS without a mount, as "Pack/ZsDic.pack.zs"; fs_init comes first.
// Handles 0x1_0000_0000 + n; fs_host.c gives 0x2_0000_0000 + n for files and 0x3_0000_0000 + n for folders.
#define ROMFS_HANDLE_BASE 0x100000000ull
int romfs_handle(uint64_t h);                              // h is a RomFS file's
uint32_t romfs_open(uint64_t *out, const char *name);
// Calls use_it on file number index of the mounted RomFS as it is served (the original's part of the image, or the file a
// mod gives): size bytes from base of f, open during the call only. Its result; 0 when the file cannot be opened.
int romfs_with_file(uint64_t index, int (*use_it)(void *ctx, PlatFile *f, uint64_t base, uint64_t size), void *ctx);
uint32_t romfs_read(uint64_t *out, uint64_t h, int64_t offset, void *buffer, uint64_t size);
uint32_t romfs_size(int64_t *out, uint64_t h);
void romfs_close(uint64_t h);
int romfs_type(const char *name);                          // FS_ENTRY_FILE, FS_ENTRY_DIRECTORY ("" is the root) or -1
// What is right under a folder, added mod files too: cb(name, PLAT_FS_DIR or PLAT_FS_FILE, size, ctx), the folders
// first, each kind in name order. 0 when there is no such folder.
int romfs_list(const char *folder, int (*cb)(const char *name, int kind, uint64_t size, void *ctx), void *ctx);
uint64_t romfs_file_count(void);                           // files in the index (fs_init first)
const char *romfs_entry(uint64_t i, uint64_t *offset, uint64_t *size);   // path, image offset and size of index row i
const char *romfs_image_path(void);                        // the romfs.bin path fs_init opened
size_t romfs_overlay_count(void);
int romfs_patches_loaded(void);                            // a romfs-patches manifest gave at least one file
void *romfs_read_plain(const char *rel, size_t *n);        // a RomFS file as served, unpacked from .zs; malloc'd, NULL missing
void *romfs_read_plain_file(const char *path, size_t *n);  // the same for a file on disk (a mod's own copy)
const char *romfs_find(const char *prefix, const char *suffix);   // the first game file of that start and end, or NULL
int romfs_file_exists(const char *rel);                    // rel is in the RomFS as served (mods' added files too)
// The button prompts (input_prompts_folder): the folder loaded at start, NULL for the game's own prompts; whether a
// folder had a manifest at start; and why the folder the settings asked for at start was not loaded (ROMFS_PROMPTS_OK
// for any other folder: it was not asked for). romfs-patches-pc goes by that name also where romfs-patches-pc-<w>x<h>
// stands in for it (rom_patches.c rom_patches_load).
// ROMFS_PROMPTS_MODS_MAKING: a RomFS mod replaces some of their files, and the prompts are being put on the mod's copies
// in the background for the next start (rom_patches.c prompts_on_mods); ROMFS_PROMPTS_MODS: they cannot be.
enum { ROMFS_PROMPTS_OK, ROMFS_PROMPTS_MISSING, ROMFS_PROMPTS_FAILED, ROMFS_PROMPTS_SHAPE, ROMFS_PROMPTS_MODS,
       ROMFS_PROMPTS_PATCHES, ROMFS_PROMPTS_MODS_MAKING };
const char *romfs_prompts(void);
int romfs_prompts_ready(const char *folder);
// The folders a start at game resolution w x h with prompts_folder (input_prompts_folder; NULL for the game's own
// prompts) and the selected HUD width needs and that have no manifest: ROMFS_NEED_PROMPTS, prompts_folder itself (16:9);
// at another shape (res_wants_wide_overlay) ROMFS_NEED_LAYOUT, its romfs-patches-<w>x<h>[-hud..], and
// ROMFS_NEED_SHAPED_PROMPTS, <prompts_folder>-<w>x<h>[-hud..]. A full-layout fallback does not satisfy a requested HUD
// cap. 0 with TOTK_ROMFS_PATCHES set.
enum { ROMFS_NEED_LAYOUT = 1, ROMFS_NEED_PROMPTS = 2, ROMFS_NEED_SHAPED_PROMPTS = 4 };
int romfs_folders_missing(unsigned w, unsigned h, const char *prompts_folder);
// 1 when build-cache/rebuild.txt names the setup's Python and tools/make_romfs_patches.py and both exist, with romfs/.
int romfs_folders_can_prepare(void);
// Starts the generator for each folder romfs_folders_missing names, once per folder in this process, as child
// processes the game does not wait for; the next start loads the result. 1 when every one runs, 0 when none was
// missing, the tools are not there or one could not start.
int romfs_folders_prepare(unsigned w, unsigned h, const char *prompts_folder);
int romfs_prompts_off(const char *folder);
const char *romfs_overlay(size_t k, const char **file, uint64_t *size, int *is_added);   // RomFS path of overlay k
void fs_trace(const char *what, const char *path);         // TOTK_TRACE=fs: one line per open
const char *romfs_handle_name(uint64_t h);                 // RomFS path of an open RomFS handle, NULL for any other
void romfs_crash_report(void);                             // the last RomFS opens and who served each (crash report)

// ---- fs_host.c
void fs_host_set_profile(const char *dir);                 // instead of rt_config()->profile; before the first mount
void fs_save_read_from(const char *dir);                   // quick load: reads of save:/slot_<n>/<file> get dir/<file>
                                                           // until it is called with NULL
int fs_save_read_from_hits(void);                          // how many opens did since it was last given a folder

// ---- save_live.c
int fs_save_busy(void);                                    // a save is being written: a save file open for writing, a
                                                           // Commit not done, or a change in the last 3 s without one
void fs_save_flush(void);                                  // waits for a Commit that is not done; every exit path calls
                                                           // it before the process ends
uint32_t fs_save_commits(char *slot, size_t cap);          // commits that changed save files; slot: the save folder
                                                           // (slot_00 ...) the last one wrote first
// The quick save's folder dst is its caller's, dst.new and dst.old too. 0 on success; recover before looking at dst.
int fs_save_recover_slot(const char *dst);                 // brings back the last whole copy after a crash
int fs_save_copy_slot(const char *slot, const char *dst);  // a folder of the newest save, copied to dst

// ---- fs_fail.c
// Notes an nn::fs call that failed. c: the guest's registers, to say who made it, or NULL. open: the call opens a file or
// folder; those of mod plugins are logged.
struct Cpu;
void fs_failed(const struct Cpu *c, const char *call, const char *path, uint32_t result, int open);
void fs_failed_handle(const struct Cpu *c, const char *call, uint64_t handle, uint32_t result);
void fs_failed_summary(void);                              // one log line with the run's counts, at the exit
void fs_crash_report(void);                                // the crash report's lines: the last failed calls and opens
