// Quick fast travel (quick_travel.c): the fast travel's leave and arrive events with shorter waits.
#pragma once
#include <stddef.h>
#include <stdint.h>

// Shortens the frame counts of the event flow file p[0..n) (BFEVFL) in place: waits, camera moves and the warp effect's
// fades; the arrival's strands are left out. was and now get the sum of the wait frames before and after. The number of
// values changed, or -1 with nothing changed when p is not an event flow the port can read.
int quick_travel_patch(uint8_t *p, size_t n, unsigned *was, unsigned *now);

// Event/EventFlow/DmF_SY_WarpIn*.bfevfl.zs or DmF_SY_WarpOut.bfevfl.zs shortened, for rom_made.c change: 0 with
// the setting off; in NULL asks only whether the setting is on.
int quick_travel_build(const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out, size_t *out_n);
