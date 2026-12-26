// The port's own hotkeys: for each a key and a combination of gamepad buttons, both settings that apply at once. Used by
// input.c and freecam_input.c, under input.c's lock except where it says otherwise.
#pragma once
#include <stdint.h>

#include "input_map.h"

// What is held, for the hotkeys. A combination is by place on the gamepad, bit PAD_* and bit PAD_GUIDE for Home.
typedef struct {
    const uint8_t *pad;    // [PAD_GUIDE + 1], not 0 for what the gamepad holds
    uint64_t scripted;     // the Switch buttons an input script holds: it presses a place through what the place stands for
    int layout;            // PAD_LAYOUT_*
    int keys;              // keys and mouse buttons count: the window is in front and gamepad_only does not shut them out
} HotInput;
uint32_t combo_held(const HotInput *in, uint32_t combo);   // the part of the combination that is down
uint64_t combo_buttons(uint32_t combo, int layout);        // the Switch buttons its places stand for

// A setting that names a key or a combination; "none" and nothing mean none. Read again when some setting changed. Any
// thread.
typedef struct { const char *name; uint32_t value, known; } HotSetting;
int key_setting(HotSetting *s);            // KEY_*
uint32_t combo_setting(HotSetting *s);     // 0 for none

// One poll goes through these in order. They do nothing (off_limits) while a menu or a text entry is open.
//   hotkeys_take: reads the keys of the hotkeys and takes them out of down, so they reach no binding. NULL when the
//     window is not in front.
//   hotkeys_run, once for each stage: what was pressed this time, as bits for hotkeys_act. While a combination of
//     most of them is held, and until its last button is up, its buttons are taken out of *buttons.
//   hotkeys_act: does it. Outside the lock.
enum {
    HOT_VIEW,      // pictures, colors and HUD: before the input script, which cannot press them
    HOT_OUTFIT,    // the armor sets: before the inventory reads its buttons
    HOT_PLAY,      // the rest. A paused world gets no buttons and no left stick
};
void hotkeys_take(uint8_t *down);
uint32_t hotkeys_run(int stage, const HotInput *in, int off_limits, uint64_t *buttons, int32_t left[2]);
void hotkeys_act(uint32_t pressed);
void hotkeys_chat(uint8_t down[]);         // after HOT_PLAY: which of the online chat's are held, [CHAT_KEYS]
