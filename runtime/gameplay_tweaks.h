// The mouse wheel and A / D as controls of their own while playing (gameplay_tweaks.c): the page Gameplay tweaks.
#pragma once
#include <stdint.h>

// Whether the page's main switch is on; whether something on it needs the mouse captured; whether the wheel zooms the map
int gameplay_tweaks_available(void);
int gameplay_tweaks_capture_needed(void);
int gameplay_tweaks_map_zoom(void);
// Whether the wheel is ours while an item strip is held open with these pad buttons
int gameplay_tweaks_strip_wheel(uint64_t buttons);

void gameplay_tweaks_init(void);
void gameplay_tweaks_reset(void);   // drop what is under way: the menu opens, the mouse is let go

// The window's thread: the wheel turned by delta notches, down or right counting up
void gameplay_tweaks_wheel(double delta, int c_down, int right_down);
// Before the keyboard becomes pad buttons: takes the keys used here out of down
void gameplay_tweaks_prepare_keys(uint8_t *down, uint64_t pad_buttons);
// The pad's state for this poll, with what the wheel and the keys add to it. active: the game takes input
void gameplay_tweaks_apply(uint64_t frame, int active, uint64_t *buttons, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry);
