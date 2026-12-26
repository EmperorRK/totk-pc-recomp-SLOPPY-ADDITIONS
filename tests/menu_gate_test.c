// The two chords of runtime/input_map.c the game must not see: Minus and Plus for the menu, both stick clicks for the
// performance overlay. A sequence of polls: what the player holds, what the game gets, and whether it toggles.
#include "services_check.h"

#include <strings.h>
#include "input_map.h"
#include "input.h"

const char *cfg_get(const char *name) { (void)name; return NULL; }
double cfg_double(const char *name) { (void)name; return 0; }

enum { PLUS = 1 << 10, MINUS = 1 << 11, L3 = 1 << 4, R3 = 1 << 5, A = 1 };

int main(void) {
    static const struct { int open; uint32_t pressed, game, toggles; } polls[] = {
        {0, MINUS, MINUS, 0}, {0, 0, 0, 0}, {0, PLUS, PLUS, 0},          // each alone is the game's
        {0, PLUS | MINUS | A, A, 1}, {1, PLUS | MINUS | A, 0, 0},        // both: once; an open menu leaves the game nothing
        {0, PLUS | MINUS | A, A, 0}, {0, MINUS | A, A, 0},               // and neither leaks while one is still down
        {0, PLUS | MINUS, 0, 0}, {0, PLUS, 0, 0}, {0, 0, 0, 0},
        {0, MINUS, MINUS, 0}, {0, MINUS | PLUS, 0, 1}, {0, 0, 0, 0},     // all up: the next hold counts again
        {1, A, 0, 0}, {1, MINUS | PLUS, 0, 1}, {1, 0, 0, 0},             // closing it is the same chord
        {0, L3 | R3, L3 | R3, 0},                                        // not this chord's buttons
    };
    int held = 0;
    for (int i = 0; i < (int)(sizeof polls / sizeof *polls); i++) {
        uint64_t b = polls[i].pressed;
        int32_t sticks[4] = {1, 2, 3, 4};
        const int toggled = input_menu_gate(&held, polls[i].open, &b, sticks);
        CHECK(toggled == (int)polls[i].toggles && b == polls[i].game, "poll %d: toggled %d, the game gets %#llx", i, toggled, (unsigned long long)b);
        for (int k = 0; k < 4; k++) CHECK(sticks[k] == (polls[i].open ? 0 : k + 1), "poll %d: stick %d is %d", i, k, sticks[k]);
    }
    static const struct { uint32_t pressed, game, toggles; } clicks[] = {
        {L3, L3, 0}, {L3 | R3 | A, A, 1}, {L3 | R3, 0, 0}, {R3, 0, 0}, {0, 0, 0}, {R3, R3, 0}, {R3 | L3, 0, 1}, {0, 0, 0}, {PLUS | MINUS, PLUS | MINUS, 0},
    };
    held = 0;
    for (int i = 0; i < (int)(sizeof clicks / sizeof *clicks); i++) {
        uint64_t b = clicks[i].pressed;
        const int toggled = input_overlay_gate(&held, &b);
        CHECK(toggled == (int)clicks[i].toggles && b == clicks[i].game, "click %d: toggled %d, the game gets %#llx", i, toggled, (unsigned long long)b);
    }
    DONE("menu_gate");
}
