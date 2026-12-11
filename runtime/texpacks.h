// HD texture packs (texpacks.c), for the menu's Texture packs tab: which mods in the mods folder are texture packs, and
// the import of a pack's downloaded archive into the mods folder. A pack is a mod whose own HeapDef table grows the
// texture heap (resolution.c res_heapdef_file_tex_grow_kib), as packs made for the emulators' 8 GB memory option do.
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Where the HDPacks 4K texture pack for TotK is downloaded: its Nexus Mods files page (a free account is needed there).
#define TEXPACKS_HD_URL "https://www.nexusmods.com/legendofzeldatearsofthekingdom/mods/161?tab=files"

typedef struct {
    int mod;             // its index in mods_at
    uint64_t grow_kib;   // how much its HeapDef grows TextureHeap over the game's own
} TexPack;

// The texture packs among the mods read at start, found once (the first call reads their HeapDef tables).
int texpacks_count(void);
const TexPack *texpacks_at(int i);

typedef enum { TEXPACKS_IDLE, TEXPACKS_PICKING, TEXPACKS_UNPACKING, TEXPACKS_DONE, TEXPACKS_FAILED } TexPacksState;

// Opens the file dialog for a pack's archive (zip, 7z or rar) and unpacks the chosen one into the mods folder on a
// thread of its own: the folder that holds the pack's romfs becomes mods/<archive name>. Nothing happens while an import
// runs. The new mod is read at the next start, like every change to the mods folder. type_name: the archives' name in
// the dialog's type list (the menu's text).
void texpacks_import_start(const char *type_name);
// The import's state; text (may be NULL) gets the folder made (DONE), why it failed (FAILED) or the archive's name
// (UNPACKING); seconds (may be NULL) how long the unpacking has run.
// The same import of the archive at path, without the dialog (the test hook TOTK_TEXPACK_IMPORT, runtime/ui/menu.cpp).
void texpacks_import_file(const char *path);
TexPacksState texpacks_import_state(char *text, size_t cap, uint64_t *seconds);

#ifdef __cplusplus
}
#endif
