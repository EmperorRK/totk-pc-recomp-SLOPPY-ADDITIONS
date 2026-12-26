// The files the next start needs for what the settings ask for now: the layout of the game's own screens for a game
// resolution of another shape, and the button pictures (prompts) of another pad, for that shape too. romfs.c
// (romfs_folders_missing) knows which are there; romfs_folders_prepare starts the setup's generator for the rest.
#pragma once

// Once per picture. now: the menu is closing, so a request that still waits starts at once. True while one waits.
bool folders_tick(bool now);
// need is a mask of ROMFS_NEED_*.
int folders_missing(int need);   // which of them are missing
int folders_state(int need);     // 1 they are being made, or soon; -1 the generator did not start; 0 neither
void folders_retry(const char *id, int need);   // a button for trying again, while folders_state is -1
// Why the prompts in the game are not the ones the settings ask for; null when they are. *restart: a restart brings them.
const char *prompts_note(bool *restart);
