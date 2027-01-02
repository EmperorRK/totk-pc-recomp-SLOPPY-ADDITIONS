// The event in which Link picks a thing up, with the game's own swap screen for a full pouch (full_pouch_flow.c).
#pragma once
#include <stddef.h>
#include <stdint.h>

// Gives the event flow file *p (BFEVFL, DmF_SY_Get) the swap. 1: *p and *n are the longer file, the old one is freed. 0: the
// file is left as it is, and *why says what differs from the event this knows.
int full_pouch_flow(uint8_t **p, size_t *n, const char **why);
