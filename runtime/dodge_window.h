// The window for a perfect dodge, wider or narrower (dodge_window.c, dodge_window = 0..500 per cent).
#pragma once
#include <stdint.h>

#include "cpu.h"

enum { DODGE_LEAVE, DODGE_SHUT, DODGE_GIVE };   // nothing to do; no dodge counts now; the last hop counts for this attack

typedef struct {
    int64_t now, hopped, opened, shut, same;   // us of the world: this frame, the last hop's start, the window's opening,
                                               // the end of its shut part, until when one that opens is still the same
    int hop, kind, fresh, open;                // the hop he is in, the last one, it has not counted yet, an attack can be dodged
} DodgeWindow;

// One frame of the world. hop: 0 or the kind of hop Link is in; open: the game would take one that starts now.
int dodge_window_step(DodgeWindow *d, int64_t now_us, double share, int hop, int open);

void dodge_window_guest(Cpu *c);   // at every pad read, under the game's own thread (ov_input.c)
