// Input that was written down: TOTK_INPUT_SCRIPT plays a file of presses, TOTK_INPUT_RECORD writes one of what the player
// does (docs/controls.md, "Scripted input"). All of it belongs to input.c and is called under its lock.
#pragma once
#include <stdint.h>

// What the script holds down at this moment is added: its buttons to *buttons, and its sticks in place of the ones there.
// Lines that do something once, a teleport for one, do it here.
void script_play(uint64_t *buttons, int32_t left[2], int32_t right[2]);
void script_mouse_take(int32_t moved[2]);   // MOUSE lines since the last call
int script_mouse_lately(void);              // one is waiting, or was within the last 100 ms
int32_t script_wheel_take(void);            // the notches of WHEEL lines since the last call

// The recording: what the game gets in this poll, and the mouse and wheel as they are used.
void record_play(uint64_t buttons, const int32_t left[2], const int32_t right[2]);
void record_mouse(int32_t dx, int32_t dy);
void record_wheel(int32_t notches);
void record_end(void);                      // what is still held is written, and nothing after it
