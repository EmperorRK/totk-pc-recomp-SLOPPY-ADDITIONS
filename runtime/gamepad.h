// The player's gamepad, for input.c. SDL reads it on a thread of its own (gamepad.c), because SDL can take hundreds of
// milliseconds when a controller comes or goes; the game's thread only ever takes what was read last.
#pragma once
#include <stdint.h>

#include "input_map.h"

typedef struct {
    uint8_t held[PAD_GUIDE + 1];       // by place: PAD_*, and Home last
    int16_t left[2], right[2];         // the sticks as SDL has them: x to the right, y down
    int16_t trigger[2];                // left and right, 0 to 32767
} GamepadNow;

int gamepads_start(void);              // starts the thread, once; 0 with TOTK_INPUT=none, when nothing is to be read
int gamepad_read(GamepadNow *now);     // at most 2 ms old. 0 and all zero without a gamepad
int gamepad_layout(void);              // PAD_LAYOUT_*, as pad_layout and the labels of the last gamepad have it
int input_off_limits(void);            // input.c: a menu or a text entry has the input
