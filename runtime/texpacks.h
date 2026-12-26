// HD texture packs (texpacks.c), for the menu's Texture packs tab: which mods in the mods folder are texture packs, and
// the import of a pack's downloaded archive into the mods folder. A pack is a mod whose own HeapDef table grows the
// texture heap (heap_table.c res_heapdef_file_tex_grow_kib), as packs made for the emulators' 8 GB memory option do.
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Where the HDPacks 4K texture pack for TotK is downloaded: its Nexus Mods files page (a free account is needed there).
#define TEXPACKS_HD_URL "https://www.nexusmods.com/legendofzeldatearsofthekingdom/mods/161?tab=files"

// A pack supplies both a growing texture heap and TexToGo files. Check the inventory once during the mod scan.
uint64_t texpacks_inspect(const char *romfs, int *hdpack_4k);
// 1: this RomFS changes textures and nothing else: TexToGo, and in System only the tables of how much memory they need.
int texpacks_only(const char *romfs);
int texpacks_staging(const char *name);

typedef enum { TEXPACKS_IDLE, TEXPACKS_PICKING, TEXPACKS_UNPACKING, TEXPACKS_DONE, TEXPACKS_FAILED } TexPacksState;

// Opens the file dialog for a pack's archive (zip, 7z or rar) and unpacks the chosen one into the mods folder on a
// thread of its own: only its RomFS is installed under mods/<archive name>. Nothing happens while an import
// runs. The new mod is read at the next start, like every change to the mods folder. type_name: the archives' name in
// the dialog's type list (the menu's text).
void texpacks_import_start(const char *type_name);
// The import's state; text (may be NULL) gets the folder made (DONE), why it failed (FAILED) or the archive's name
// (UNPACKING); seconds (may be NULL) how long the unpacking has run.
// The same import of the archive at path, without the dialog (the test hook TOTK_TEXPACK_IMPORT, runtime/ui/menu.cpp).
void texpacks_import_file(const char *path);
TexPacksState texpacks_import_state(char *text, size_t cap, uint64_t *seconds);

// "Make a 1440p copy": writes the pack whose RomFS is romfs (mod folder name) into the mods folder as the mod
// texpacks_copy_name gives, on a thread of its own. Textures over 1440 pixels lose their largest mip levels
// (texpack_scale.c); every other file is a hard link to the pack's own, or a copy where the drive cannot link. The
// pack itself is not changed. 0 when a copy is already running.
int texpacks_scale_start(const char *romfs, const char *name);
// The copy's state (TEXPACKS_UNPACKING while it runs); text (may be NULL) gets the folder made (DONE) or why it
// failed (FAILED); done and total (may be NULL) the files written so far and the pack's file count.
TexPacksState texpacks_scale_state(char *text, size_t cap, uint64_t *done, uint64_t *total);
// The copy's folder name for a pack folder named name: "<name> (1440p)".
void texpacks_copy_name(const char *name, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
