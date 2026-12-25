// The true pause (true_pause.c): the world stands still while the free camera and the settings menu keep working.
#pragma once
#include "cpu.h"
#ifdef __cplusplus
extern "C" {
#endif

// 1 when this build has the addresses (game 1.2.1 and 1.4.3).
int true_pause_supported(void);
// Pauses or resumes (input.c, TOTK_PAUSE_KEY / _PAD, and the menu's row). Any thread; the game takes it at its next pad
// read, and refuses it (with a line on the picture) while no save is loaded or the game itself is paused. Ending a pause
// the free camera made (TOTK_FREECAM_PAUSE) holds until the free camera is opened again.
void true_pause_toggle(void);
// Resumes if it is paused, whoever asked for it; for whatever is about to move Link or replace the world (quick load, a teleport).
void true_pause_end(void);
// 1 from the moment the world stands still until the game was told to go on.
int true_pause_active(void);
// The game's own pause that is on now (the inventory, a load, a film, ...), or NULL.
const char *true_pause_other(void);
// The game thread that reads the pad (ov_input.c npad_states).
void true_pause_guest(Cpu *c);

#ifdef __cplusplus
}
#endif
