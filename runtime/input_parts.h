// The parts one poll of input.c is put together from: keyboard, mouse and scroll wheel. All under input.c's lock.
#pragma once
#include <stdint.h>

#include "input_map.h"

enum { STICK_FULL = 32767 };

// Two things that move the same stick: the one that is pushed farther has it.
static inline void stick_farther(int32_t stick[2], int32_t x, int32_t y) {
    if ((int64_t)x * x + (int64_t)y * y > (int64_t)stick[0] * stick[0] + (int64_t)stick[1] * stick[1])
        stick[0] = x, stick[1] = y;
}

// ---- input_keys.c: keys and mouse buttons, while the window is in front
typedef struct {
    uint8_t down[KEY_COUNT];     // what may reach the game
    int held;                    // the mouse belongs to the game: hidden and turning the camera
    int any, fresh;              // something at all is down, or went down just now, whether or not the game gets it
} KeysNow;
void keys_read(KeysNow *k);
// Clicks that answer a dialogue or pick on the map. Taken out of down; returns the Switch buttons they stand for.
uint64_t keys_clicks(uint8_t *down);
void keys_sticks(const uint8_t *down, int32_t left[2], int32_t right[2]);   // the direction keys, slower with walk_key

// ---- mouse_stick.c: the mouse as a stick, for whatever the camera (mouse_direct.c) does not take as raw counts
// What a held button has on the screen that the mouse can pick from
enum { PICK_NONE, PICK_WHEEL, PICK_UP, PICK_LEFT, PICK_RIGHT };
void mouse_stick(int pick, int only_gamepad, float sens, int32_t out[2]);
void mouse_stick_release(void);             // nothing is picked from any more

// ---- input_wheel.c: the scroll wheel as the stick or button that does the same on a gamepad
// may_play: there is a mouse to ask. Returns 1 when the player turned the wheel, 0 when a script did or nobody.
int wheel_play(int may_play, int only_gamepad, uint64_t *buttons, int32_t left[2], int32_t right[2]);
