// The controls of the free camera (freecam.c): its hotkeys, and flying it. Called by input.c.
#pragma once
#include <stdint.h>

#include "hotkeys.h"

// Under input.c's lock, once a poll after the script and the menu's own buttons. The camera takes from the buttons and
// sticks what the game must not get, which in flight is all. triggers: 0 to 32767. turn: degrees for a count of the
// mouse. off_limits: a menu or a text entry is open or was just closed. Returns what the presses are to do, for freecam_input_act.
uint64_t freecam_input_step(const HotInput *in, const int16_t triggers[2], float turn, int off_limits,
                            uint64_t *buttons, int32_t left[2], int32_t right[2]);
void freecam_input_act(uint64_t to_do);       // does it: outside the lock
int freecam_input_claims(uint32_t combo);     // the combination is the free camera's at the moment
