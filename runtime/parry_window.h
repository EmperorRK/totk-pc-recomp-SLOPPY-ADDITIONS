// The window for a perfect guard, longer (parry_window.c, parry_window = 100..3000 per cent).
#pragma once
#include <stdint.h>

typedef struct {
    int64_t start;   // us of the world: when the game's event began
    int on, runs;    // the event is on; a parry still counts
} ParryWindow;

// One read of the event: does a parry count? times: the window in lengths of the game's own; guards: Link still does.
int parry_window_step(ParryWindow *w, int64_t now_us, double times, int event, int guards);
