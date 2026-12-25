// Outfit cards (ui/outfits_page.cpp): a portrait of Link that carries his outfit in a strip along its bottom edge
// (outfit_code.h). The menu asks for one, screenshot.c and gfx_present.c take the picture through these.
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int outfit_card_path(char *path, size_t cap);              // the new card's file; 0 when there is no room for the name
// The part of the game's w x h picture a card shows: {x, y, w, h}
int outfit_card_rect(int w, int h, int out[4]);
// The cut picture becomes the card's file, the strip added below. RGBA8; 1 on success
int outfit_card_write(const char *path, const uint8_t *rgba, int w, int h);
void outfit_card_saved(int ok, const char *path);          // presenting thread, once the file is written

#ifdef __cplusplus
}
#endif
