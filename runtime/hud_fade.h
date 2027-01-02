// Dynamic HUD (hud_fade.c, dynamic_hud = 1): the hearts, the minimap and the corner icons fade out while nothing happens.
#pragma once
#include <stdint.h>

typedef struct {
    uint64_t at, busy;      // ms: the step before, the last thing that wants the HUD
    int life, max, known;   // Link's as last seen
    float shown, hearts;    // 0 to 1: everything, and the hearts, which also stay while few are left
} HudFade;

// One step. wanted: a button of the HUD's or of a fight is down; life in quarter hearts, max 0 when it is not known
void hud_fade_step(HudFade *f, uint64_t now_ms, unsigned delay_ms, int wanted, int life, int max);

// Once a pad read on the game's thread, after menu_ui_over_poll; buttons: what the player holds
void hud_fade_poll(uint64_t buttons);
