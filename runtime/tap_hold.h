// Tap to guard and tap to aim (tap_hold.c, tap_guard = 1, tap_aim = 1): a tap on ZL or ZR counts as holding it until the next tap.
#pragma once
#include <stdint.h>

typedef struct {
    uint64_t button, ends;   // the button; those that end it, beside itself
    int (*does)(void);       // what Link does, as below
} HoldKind;
enum { HOLD_OTHER, HOLD_DOES, HOLD_NEVER };   // DOES: what the button is held for; NEVER: he climbs, swims, ..., or is not there

typedef struct {
    enum { HOLD_NONE, HOLD_DOWN, HOLD_TRY, HOLD_ON, HOLD_LET } step;   // LET: ended by a press that the game does not get
    uint64_t before, since, seen, last;   // the buttons of the step before; ns: the step began, Link last did it, the step before
} TapHold;

// One read of the controller: the buttons for the game. Link is asked only while something is followed.
uint64_t tap_hold_step(TapHold *t, const HoldKind *k, uint64_t now_ns, uint64_t buttons);

// Both with their settings and the game's Link; play: the game takes input. Under input.c's lock.
uint64_t tap_hold_input(uint64_t buttons, int play);
