// Swapping for a weapon, bow or shield on the ground while its pouch is full (runtime/full_pouch.c, TOTK_FULL_POUCH_SWAP).
#pragma once
#include <stddef.h>

// The event in which Link picks a thing up, Event/EventFlow/DmF_SY_Get.bfevfl.zs, with the swap screen, for rom_made.c change:
// 0 when the setting is off or the file is not the one this knows; in NULL only asks for the setting.
int full_pouch_build(const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out, size_t *out_n);
// Whether that file is served this start. Without it the game refuses the thing as always.
void full_pouch_served(int served);
