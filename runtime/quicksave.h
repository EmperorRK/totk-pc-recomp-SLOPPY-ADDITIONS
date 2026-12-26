// What the three files of quick save and quick load share: quicksave.c (keys, settings, who may run when),
// quicksave_save.c (the save) and quickload.c (the load). The rest of the program uses the quicksave_ functions of input.h.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "host.h"

// quicksave.c
const char *quicksave_blocked(void);                        // why neither may start now, NULL when both may
void quicksave_tell(int text, const char *what, const char *why);   // log "what: why" and show the ui_text line text
void quicksave_path(char *out, size_t cap, const char *leaf);       // <profile>/quicksave/<leaf>

// quicksave_save.c. All but busy: only by the thread that holds quicksave.c's lock
int quicksave_save_busy(void);       // from the request until the copy is written
void quicksave_save_start(Cpu *c);   // asks the game for an autosave, on a game thread between two of the game's calls
void quicksave_save_step(void);      // once per pad read while busy

// quickload.c. All but running, reading and held: only by the thread that holds quicksave.c's lock
int quickload_running(void);             // it presses the buttons
int quickload_reading(void);             // the game's reads of a save slot go to the quick save
uint64_t quickload_held(uint64_t now);   // the buttons it holds down at that time (plat_now_ms)
void quickload_start(uint64_t now);
void quickload_step(uint64_t now);       // once per pad read while running
void quickload_watch(uint64_t now);      // once per pad read while reading and not running
