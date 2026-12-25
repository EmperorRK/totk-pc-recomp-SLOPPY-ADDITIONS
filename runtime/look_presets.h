// Look presets (look_presets.c): the picture settings as named text files, and presets that switch by themselves with
// the time of day and the part of the world Link is in. The menu page is ui/look_tab.cpp.
#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { LOOK_NAME = 64, LOOK_FILES = 128 };

// The parts of the world with a preset of their own, in the order of the menu's rows. The fallback stands in for every
// part whose setting is "none"; with no fallback either, the player's own settings apply there.
enum { LOOK_FALLBACK, LOOK_DAY, LOOK_NIGHT, LOOK_SKY, LOOK_DEPTHS, LOOK_CAVE, LOOK_SHRINE, LOOK_SLOTS };
extern const char *const look_slot_keys[LOOK_SLOTS];   // "TOTK_LOOK_DAY", ...

// The files of look-presets/ (without .txt), sorted; returns how many. The functions below take such a name and return 1
// on success. All of this runs on the present thread, as the menu does.
int look_preset_list(char names[][LOOK_NAME], int max);
int look_preset_save(const char *name);         // the player's own picture settings, never a fading preset's
int look_preset_load(const char *name);         // makes the preset the player's own settings, after look_preset_keep
int look_preset_delete(const char *name);
const char *look_preset_backup(void);           // the file look_preset_load keeps the settings before it in
int look_preset_name_ok(const char *name);      // 1 for a name that can be a file on every system
int look_preset_folder(char *out, size_t cap);  // the folder's path, made when missing

// Automatic switching.
struct Cpu;
void look_auto_guest(struct Cpu *c);   // once per pad read (ov_input.c npad_states): where Link is and what time it is
void look_auto_tick(void);             // once per present (gfx_present.c): fades and applies the presets
enum { LOOK_AREA_NONE = -1 };          // no save loaded yet
int look_auto_area(void);              // LOOK_DAY (the surface), LOOK_SKY, ..., or LOOK_AREA_NONE
int look_auto_minutes(void);           // the game's time of day in minutes, -1 unknown
void look_auto_mix(char *out, size_t cap, const char *own);   // "evening 70 %, night 30 %"; own: the player's settings' name
int look_slot_missing(int slot);       // 1 when the slot names a preset whose file is gone
// What the page shows in place of the live mix, until the next start: 0 the live mix, 1 the player's own settings,
// 2 + slot that slot's preset.
int look_preview(void);
void look_preview_set(int what);

#ifdef __cplusplus
}
#endif
