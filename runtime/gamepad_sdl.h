// Between the files that talk to SDL about the gamepad: gamepad.c (finding and reading it), gamepad_motion.c,
// gamepad_rumble.c, gamepad_dualsense.c and gamepad_test.c. Unless noted, everything here is for the gamepad's thread or
// for whoever holds gamepads_lock. That lock can be held for long, while SDL looks for controllers: the game's threads
// stay away from it. Locks of single files are taken inside it, never the other way round.
#pragma once
#include <SDL3/SDL.h>
#include <stdint.h>

#include "platform/platform.h"

extern PlatMutex gamepads_lock;
enum { GAMEPADS_NOT_STARTED, GAMEPADS_STARTING, GAMEPADS_UP, GAMEPADS_FAILED };
int gamepads_state(void);              // any thread
SDL_Gamepad *gamepad_current(void);    // the one played with, while it is connected; else NULL

// The controllers that Steam reads itself and tells games to leave alone. In their place it shows a virtual gamepad.
int steam_hides_any(void);
int steam_hides(SDL_JoystickID id);
int steam_made(SDL_Gamepad *g);        // it is that virtual gamepad
int gamepad_assigned(void);            // TOTK_PAD_PATH names the only controller this game may touch

// g is now the one played with; NULL: there is none any more. rumble_meet returns whether it has motors.
int rumble_meet(SDL_Gamepad *g);
int dualsense_meet(SDL_Gamepad *g);
void rumble_tick(void);                // now and then
void dualsense_tick(void);             // at every pass

int has_motion(SDL_Gamepad *g);        // a gyro and an accelerometer
int sensors_wanted(void);              // the game or the menu asked for them; any thread
int sensors_read(float acc[3], float gyro[3]);   // SDL's axes and units; 0 without a reading
void sensors_forget(void);             // the gamepad is gone
void sensors_keep(SDL_Gamepad *g);     // the buttons come from another one from now on: go on reading this one's motion

void test_gamepad_attach(void);        // TOTK_TEST_PAD
