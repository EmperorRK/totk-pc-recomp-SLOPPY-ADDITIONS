// The free camera's one button (input.c freecam_gate): a tap switches between flying and locked, holding it leaves.
// Pure arithmetic, so tests/freecam_press_check.py runs it without a game.
#pragma once
#include <stdint.h>

#define FCB_HOLD_NS 500000000ull

enum { FCB_NONE, FCB_SWITCH, FCB_LEAVE };
typedef struct {
    int down, armed;       // armed: this press can still become a tap or a hold
    uint64_t since;
} FcPress;

// One poll. down: the button, key or whole combo is held; on: the free camera is on; off_limits: a menu, a text entry or
// another window has the input, so a press under way comes to nothing and its release does too.
// With the camera off the press itself starts it. With it on the release decides, so a hold never flickers through the
// other mode first; and a press let go again is always a tap, even when a hitch made the poll late.
static inline int fcb_step(FcPress *p, int down, int on, int off_limits, uint64_t now) {
    int fresh = down && !p->down;
    p->down = down;
    if (off_limits) {
        p->armed = 0;
        return FCB_NONE;
    }
    if (fresh) {
        p->armed = on;
        p->since = now;
        return on ? FCB_NONE : FCB_SWITCH;
    }
    if (!p->armed) return FCB_NONE;
    if (!down) {
        p->armed = 0;
        return FCB_SWITCH;
    }
    if (now - p->since < FCB_HOLD_NS) return FCB_NONE;
    p->armed = 0;
    return FCB_LEAVE;
}
