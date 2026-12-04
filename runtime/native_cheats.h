// Native cheats: the port's own switches, one code patch set each (docs/cheats-native.md). A set in recomp/patches-v<v>.txt
// replaces the instruction at a fixed main offset for as long as its switch is on: the lifted site reads
// rt_patch_on[set], so a switch costs one byte load at the site and takes effect at once, with no rebuild, no restart and
// no memory write of ours. The game's own code runs at the site again the moment the switch goes off.
//
// Each switch has its own setting (TOTK_CHEAT_<NAME>; cheat_<name> under [cheats] in totk.ini), so totk.ini and the
// environment can set it at start, and the Cheats tab (ui/cheats_tab.cpp) shows the same switch. A set that a game
// version's build does not carry leaves its switch greyed out rather than sending it to a site that is not there.
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int native_cheats_count(void);
const char *native_cheats_key(int i);    // "TOTK_CHEAT_ARROWS", the row's setting
const char *native_cheats_where(int i);  // "main+0x15D66C0", the offset(s) the set replaces on this game version
int native_cheats_on(int i);             // the switch: 1 when its set is switched on
int native_cheats_live(int i);           // 1 when this build carries the set (the game version has the sites)
// 1 when a live native switch is the same effect as this cheat of a mod's file: the Cheats tab hides that mod entry
// while the native row carries the switch (boot logs which), so one effect has one row.
int native_cheats_hides(const char *cheat_name);
void native_cheats_set(int i, int on);   // switches at once, sets the setting and logs; the menu saves totk.ini
void native_cheats_init(void);           // after rt_patches_init: names the sets, says what the build carries
// Every presented frame: follows a setting changed outside the menu (totk.ini is only written by the menu, but
// TOTK_MENU_TEST_SET and the environment's cfg_set go through the same table).
void native_cheats_frame(void);

// The multi-value switches (M5): one setting whose cfg_meta values list is the variants, one patch set per value (Off
// has none). The Cheats tab draws the row as a selector, opt_choice_text; this table switches the set the value names.
int native_cheats_choice_count(void);
const char *native_cheats_choice_key(int i);     // "TOTK_CHEAT_DAMAGE", the row's setting
const char *native_cheats_choice_name(int i);    // "damage multiplier", the log's name
const char *native_cheats_choice_where(int i);   // the offsets every variant's set replaces
int native_cheats_choice_n(int i);               // the number of values (Off included)
const char *native_cheats_choice_value(int i, int j);   // the cfg value, "2"
const char *native_cheats_choice_label(int i, int j);   // the shown name, "2x"
int native_cheats_choice_live(int i);            // 1 when every variant's set is in this build
int native_cheats_choice_selected(int i);        // the selected value's index; 0 is Off

#ifdef __cplusplus
}
#endif
