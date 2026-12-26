// The remapping page of the menu (ui/binds_page.cpp) and what other pages use of it. ImGui: on the present path only.
#pragma once

extern "C" {
#include "input_map.h"
#include "ui_text.h"
}

// The page itself: the button layout with layout_note under it, one row per action (two keys, one controller button) and
// the reset. binds_rows goes between opt_begin and opt_end; binds_after_page follows opt_end and draws the window that
// waits for a press.
void binds_rows(float scale, const char *layout_note);
void binds_after_page(void);
// True while that window is up. The menu then leaves B, Esc and the keys that switch tabs alone.
bool binds_modal(void);

// A setting that holds a key's name (setting: with TOTK_) as a row like the actions', with one cell. Emptied, it is set to
// "none". note, or NULL, is shown after the description.
void binds_key_row(const char *setting, UiTextId label, UiTextId desc, const char *note);

// What a controller input (PAD_*) is called on the pad that is open: its printed label, or else its position.
const char *binds_pad_label(int pad);

// Fills names with the setting of every action (BIND_<action>, as cfg_reset wants them) and points keys at them. For the
// resets: this page's and the one of all settings.
#define BINDS_KEY_LEN 32
void binds_setting_keys(char names[ACTION_COUNT][BINDS_KEY_LEN], const char *keys[ACTION_COUNT]);
