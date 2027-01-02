// Tap to sprint (tap_sprint.c, tap_sprint = 1): a tap on the sprint button keeps Link sprinting until the left stick is let go.
#pragma once
#include <stdint.h>

// What Link does, as far as sprinting goes
enum { LINK_UNKNOWN, LINK_BUSY, LINK_WALKS, LINK_SPRINTS };   // BUSY: jumping, picking something up, being thrown, ...
enum { LINK_ELSEWHERE = LINK_SPRINTS + 1 };                   // climbing, gliding, swimming: there the button does other things

typedef struct {
    enum { TAP_NONE, TAP_DOWN, TAP_TRY, TAP_ON } step;
    uint64_t before;             // the buttons of the step before
    uint64_t button, learned;    // the one being followed; the one that made Link sprint last (B, or X with the game's swap)
    uint64_t since, sprinted, pushed;   // ns: the step began, he last sprinted, the stick was last out
    int from_rest;               // he did not sprint as the button went down
} TapSprint;

// One read of the controller: the button to hold for the player, 0 for none. link is asked only while something is followed.
uint64_t tap_sprint_step(TapSprint *t, uint64_t now_ns, uint64_t buttons, const int32_t left[2], int (*link)(void));

// What Link's body and his arms do, as the game's verbs; 0 when he is not there. For dodge_window.c and parry_window.c
int link_verbs(uint32_t verb[2]);

// The same with the setting and the game's Link; play: the game takes input. Under input.c's lock.
uint64_t tap_sprint_input(uint64_t buttons, const int32_t left[2], int play);
