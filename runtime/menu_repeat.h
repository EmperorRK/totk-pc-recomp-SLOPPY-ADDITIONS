// Menu cursor speed (menu_repeat.c, menu_cursor_speed): how fast a held direction moves the focus box of the game's menus.
#pragma once
#include <stdint.h>

typedef struct {
    int held;              // the direction followed: 1 to 4, 0 none
    double next;           // ms: the next step
    uint64_t gap;          // the frame the direction was last let go in
} MenuRepeat;

// One step: 1 while the held direction is to be taken from the game, which makes its return a press of its own
int menu_repeat_step(MenuRepeat *r, uint64_t now_ms, uint64_t frame, int direction, double speed);

// Once a pad read on the game's thread, with what the game is about to get
void menu_repeat_poll(uint64_t *buttons, int32_t left[2]);
