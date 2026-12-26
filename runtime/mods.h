// The player's mods: the folders (and .tkcl archives) in mods/ next to totk.exe, TOTK_MODS_DIR. A mod may hold files
// for the game's RomFS, patches and modules for its code (exefs) and cheats, in any of the layouts the emulators,
// Atmosphere and TKMM use:
//   <mod>/romfs, exefs, cheats
//   <mod>/atmosphere/contents/<title id>/..., <mod>/contents/<title id>/..., <mod>/<title id>/...
//   <mod>/atmosphere/exefs_patches/<name>/*.ips
//   <mod>/romfslite, <mod>/RomfsLiteEX (TKMM; the setup joins the parts of the second, installer/romfslite.py)
//
// The list is read once at start and is in the order of the menu, the top mod first: where two mods change the same
// thing, the higher one wins. That holds for files (rom_mods.c), for bytes of main's data (mods_exefs.c) and for code
// (patches.c rt_patch_picks); mods_conflict_at tells who won over whom. The player's choices are kept in totk.ini
// [mods], as names with '|' between them: TOTK_MODS_ORDER, TOTK_MODS_DISABLED and TOTK_MODS_NO_CODE.
//
// Code cannot be added to the running game: the setup builds the patches and modules of the mods into it as patch sets
// (tools/exefs_patches.py, tools/exefs_plugins.py) and leaves lists in build-cache/ that say what became of each file.
// What a list does not have waits for the next build, which mods_rebuild.c starts.
#pragma once
#include <stdint.h>

// ---- a mod patch: files the setup made from a mod's own, or code of the port, for one mod (mods_patches.c)
enum { MOD_PATCH_ON, MOD_PATCH_OFF, MOD_PATCH_STALE };   // STALE: made from files the mod no longer has; not used
enum {                             // ModPatch.code. They switch at once; files wait for the next start.
    MOD_PATCH_POSE_WHEEL = 1,      // zgw_wheel.c: ZGW's pose menu in the Map slot of the ability wheel
    // zgw_play.c
    MOD_PATCH_POSE_PLAY = 2,       // the pose picked there is held in normal play
    MOD_PATCH_FACE_PLAY,           // and the expression
    MOD_PATCH_AUTO_GEAR,           // the gear Link carries hides while nothing is going on
    MOD_PATCH_AUTO_HOOD,           // the hood goes up in rain, snow and cold
    MOD_PATCH_IDLE_POSES,          // a pose now and then while he is left alone
};
enum { MOD_PATCHES_MAX = 30 };     // for one mod
typedef struct {
    char id[64], label[128];       // its folder in mod-patches/, and its name in the menu
    char desc[512];                // for the menu; "" shows the general text
    char romfs[2048];              // its files; "" for code
    int code;                      // which code of the port; 0 for files
    int order;                     // among the patches of the mod: the higher one wins
    int state, start_state;        // MOD_PATCH_*, now and at the start
    int want, default_off;         // the player's switch, which a stale patch keeps, and what it is by default
    int cel_off, idle;             // only for a game started without cel shading; idle: it was started with it
    uint32_t served, lost;         // rom_mods.c: its files in use, and those another patch of the mod has instead
} ModPatch;

// ---- a mod
enum { MOD_ROMFS = 1, MOD_EXEFS = 2, MOD_SUBSDK = 4, MOD_CHEATS = 8, MOD_ARCHIVE = 16 };   // ModInfo.kind, added up;
                                                               // SUBSDK: any code module, also a whole other main

// Why nothing of a mod is used. A mod whose code cannot run stays off as a whole, since its files may need that code;
// its switch "use without its code" lets the rest run.
typedef enum {
    MOD_OK,
    MOD_EMPTY,                     // nothing in it that the port reads
    MOD_PLUGIN,                    // a code module the port cannot run (ModInfo.code)
    MOD_EXEFS_LATER,               // code that is not in the game yet: the next start builds it in
    MOD_EXEFS_UNSUPPORTED,         // a patch file the port cannot apply (ModInfo.note)
    MOD_EXEFS_OTHER,               // only patches, and all for another version of the game
    MOD_BAD_NAME,                  // '|' in its name, which the lists in totk.ini cannot hold
    MOD_MERGE_LATER,               // an archive the setup has to unpack or merge with the others first
    MOD_PARTS_LATER,               // RomfsLiteEX parts the setup has to join first
    MOD_PACKED,                    // a .zip, .7z or .rar, listed so that the player is told to unpack it
} ModProblem;

typedef struct {                   // one choice an archive offers; a change counts from the next start
    const char *group, *name, *description, *id;
    int single, required;          // the group's: only one of them at a time; at least one
    int is_default, selected;
} ModOption;

typedef struct {
    // what it is
    char name[256];                // of the folder or archive, UTF-8, as every path here
    int id;                        // its number in the scan; the menu may move the mod, this stays
    int kind;
    char romfs[2048], exefs[2048], cheats[2048];   // the folder of each part, "" without one
    uint64_t archive_size;         // of a .tkcl, bytes: tells whether it is still the one that was prepared
    ModProblem problem;
    char note[256];                // the patch file behind MOD_EXEFS_UNSUPPORTED, and why

    // the player's choices, and what they were when the game started
    int enabled, no_code;
    int start_enabled, start_no_code, start_place;
    int without_code;              // no_code, or TOTK_MODS_WITHOUT_CODE for every mod: in force since the start
    ModOption *options;
    int option_count, custom_options;   // custom_options: not all as the archive has them by default
    ModPatch *patches;             // the lowest first
    int patch_count;

    // its files (rom_mods.c)
    uint32_t replaced, added;      // in use: in place of one of the game's, or new
    uint32_t overridden;           // not in use: a higher mod has the same file
    uint32_t merged;               // of an archive: shared with another one, used as the merge of both
    uint32_t other_version;        // named for another version of the game (patch files too)
    uint64_t texture_grow_kib;     // what its textures need beyond the game's (texpacks.h texpacks_inspect)
    int hdpack_4k;                 // it is the texture pack HDPacks 4K v1.0
    int textures_only;             // texpacks.h texpacks_only

    // its patch files (build-cache/exefs.status, exefs.data)
    int nsets;                     // the patch sets mod_<number> that hold its code, those of its modules included
    uint32_t sets[16];
    int ndata;                     // the files that only write data, by the hash of their path
    uint32_t data[16];
    uint32_t data_bytes;           // how much all of them write into main's data
    uint32_t unsupported;          // files the port cannot apply
    uint32_t pending, pending_key; // files the build does not have, and a sum over their names and contents
    char overrides[256];           // the port's own patch sets that its code replaces, "a,b"

    // its code modules exefs/subsdk* (build-cache/plugins.status, plugin_init.c)
    int nplugins, plugin_hooks;    // the ones in the build, and the places in the game they hook
    uint32_t plugin_keys[4], plugin_contents[4];   // hash of the path and of the file of each
    char plugin_file[64];          // the first one's name
    char code[64];                 // the ones that never run: "subsdk9", "main, subsdk9"
    char plugin_note[256];         // why the build refused one
    char plugin_off[256];          // why the one in the build does not run this time (mods_plugin_off)
} ModInfo;

// ---- the list (mods.c)
void mods_scan(void);              // reads the folder; only the first call does anything
const char *mods_dir(void);
int mods_count(void);
ModInfo *mods_at(int i);           // 0 is the top; NULL past the end
const ModInfo *mods_by_id(int id);
int mods_zgw_name(const char *name);   // "ZGW", "ZGW-1.0.8.tkcl": a name of that mod
int mods_zgw_on(void);             // the game was started with it
// The RomFS folder of every mod that is on, in no order. For the sizes of the heaps, which are needed before there is
// a list (resolution.c).
void mods_peek_romfs(void (*cb)(const char *name, const char *romfs, void *ctx), void *ctx);

// The menu's changes: in the list at once, in totk.ini, and in the game from the next start.
void mods_set_enabled(int i, int on);
void mods_set_no_code(int i, int on);
void mods_move(int i, int delta);  // -1 up, 1 down
int mods_changed(void);            // 1: the next start would be another than this one

typedef enum { MOD_PART_FILES, MOD_PART_DATA, MOD_PART_CODE, MOD_PARTS } ModPart;
typedef struct {                   // winner is used instead of loser (ModInfo.id) for count files, bytes or places
    int winner, loser;
    ModPart part;
    uint32_t count;
} ModConflict;
void mods_conflict(int winner, int loser, ModPart part, uint32_t count);   // counts on for a known pair
int mods_conflict_count(void);
const ModConflict *mods_conflict_at(int i);
void mods_conflicts_log(ModPart part);

// ---- archives and mods that share files (mods_merge.c)
int mods_merge_pending(uint32_t *key);   // mods the setup has to prepare or merge first; their state goes into *key
const char *mods_merged_romfs(void);     // the files that several of them change, merged; "" without a valid merge
int mods_merged_owner_index(void);       // the archive those files count for: the top one, -1 for none
int mods_select_option(int mod, int option);   // -1: all as the archive has them by default
const char *mods_mals_locale(void);      // the language the game takes its messages in: "USen", "EUde"

// ---- mod patches (mods_patches.c)
void mods_set_patch(int i, int p, int on);   // patch p of mod i
int mods_code_patch_on(int code);        // any thread: on, and its mod runs
int mods_code_patch_row(void);           // the one mod whose rows show their switches; -1 without one
const char *mods_zgw_poses(void);        // the pose list of the mod they run for, NULL without one
int mods_patch_maps_used(const char *path);   // 0: the material maps in this patch folder stay out (matl_list.c)
int mods_cel_patch_waiting(void);        // cel shading was switched, and a patch for it follows only at the next start
uint64_t mods_patch_tex_kib(void);       // what their textures need beyond the mods'; before the scan, as mods_peek_romfs

// ---- patches for the game's code (mods_exefs.c)
// Once the modules are loaded and before the game runs: switches on the patch sets of the mods in use, in their order,
// and the port's own that they replace off, and writes their data into main.
void mods_exefs_switch(void);
// The same on an image of main at base, whose code ends at code_end; size 0 leaves the data out. store puts n bytes to
// an address, 1 for success; NULL writes to loaded memory.
void mods_exefs_apply(uint64_t base, uint64_t size, uint64_t code_end,
                      int (*store)(uint64_t addr, const uint8_t *bytes, int n));
// The data of one mod. All of it or nothing: -1 when any of it does not fit, else the number of bytes.
long mods_exefs_data(const ModInfo *m, uint64_t base, uint64_t size, uint64_t code_end,
                     int (*store)(uint64_t addr, const uint8_t *bytes, int n));
int mods_exefs_pending(uint32_t *key);   // the files of the mods in use that wait for a build; a sum goes into *key
// The start of a plugin was not the recorded one (plugin_init.c): its set goes off, and the next start builds it anew.
void mods_plugin_off(int set, const char *why);
const char *mods_main_build_id(void);    // 64 hex digits, "" when there is no main
// Descend, which is built in as patch set `descend`. 1: it can run; 0: not in this version of the game; 2: its data did
// not fit; 3: a mod replaces it, *by is its name (by may be NULL).
int mods_descend_state(const char **by);
int mods_descend_usable(void);           // state 1

// ---- for --probe-mods and tests
void mods_rescan(void);                  // the next mods_scan reads the folder again
// Texts in place of the lists in build-cache/ (NULL: the files again). What plugins.stale gets stays in memory then.
void mods_probe_cache(const char *status, const char *data);
void mods_probe_plugins(const char *status, const char *stale);
