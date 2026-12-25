// The cheats in the mods' cheat files (cheats.c), <mod>/cheats/<build id>.txt as Atmosphere takes them, for the Cheats
// tab of the settings menu. One that changes the game's instructions was built into the game by tools/cheats.py and is a
// patch set here; one that changes data runs in the cheat machine (cheat_vm.h), every frame.
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    CHEAT_HEADING,       // a title among the cheats: it does nothing
    CHEAT_CODE,          // instructions: its patch set is on or off
    CHEAT_KEY,           // instructions, changed while buttons are held
    CHEAT_DATA,          // runs in the cheat machine
    CHEAT_MASTER,        // written in {}: always on
    CHEAT_RESTORE,       // puts the game's own instructions back, which switching a cheat off does already
    CHEAT_REBUILD,       // instructions that this build of the game does not hold
    CHEAT_UNSUPPORTED,   // note says why
} CheatKind;

typedef struct {
    const char *name;     // as the file has it, in UTF-8
    const char *mod;      // the mod's folder; the cheats of a mod follow each other, the mods in the Mods tab's order
    const char *note;     // for CHEAT_UNSUPPORTED, else ""
    CheatKind kind;
    uint32_t buttons;     // for CHEAT_KEY, HidNpadButton bits
    char key[24];         // the setting that is its switch
} CheatInfo;

void cheats_init(void);                    // after rt_patches_init; may start the setup and end the game (mods_rebuild.c)
void cheats_frame(uint64_t frame);         // at every present
int cheats_count(void);
const CheatInfo *cheats_info(int i);       // NULL when there is no cheat i
int cheats_on(int i);
void cheats_set(int i, int on);            // at once, and in the settings (which the menu saves)
const char *cheats_file(void);             // "<build id>.txt": what the files are called for this version of the game
const char *cheats_buttons(uint32_t mask, char *buf, int n);   // "ZL + D-pad up", written to buf

// ---- mods_rebuild.c: what the mods bring that has to be built into the game
// How many cheats are CHEAT_REBUILD; mixes which ones into *key
int cheats_waiting(uint32_t *key);
// Starts the setup and ends the game when something waits to be built in, or out, and that was not tried before
void mods_rebuild_start(void);
// Whether something waits and the setup can be started for it
int cheats_rebuild_pending(void);
// Lets the next start try again what failed or was cancelled
void cheats_rebuild_allow(void);

#ifdef __cplusplus
}
#endif
