// Screenshots (TOTK_SCREENSHOT_KEY, TOTK_SCREENSHOT_PAD, A in the free camera): input.c asks for one on a press and
// gfx_present.c saves a presented picture into screenshots/ as a PNG: the window's picture, or with
// TOTK_SCREENSHOT_SIZE=game the game's own before it is scaled to the window. HDR is tonemapped.
#pragma once
#include <stddef.h>

void screenshot_request(void);                     // from a press; one picture is saved, after the self-timer if set
int screenshot_card_request(void);                 // an outfit card's picture (outfit_card.c): no timer, no HUD; 0 when one is under way
int screenshot_card(void);                         // 1 while the picture asked for is an outfit card's
int screenshot_pending(char *path, size_t cap);    // asked once per present: 1 to save this one, path is its PNG
int screenshot_path(char *path, size_t cap, const char *mark);   // screenshots/<time><mark>.png, the folder made
void screenshot_told(int ok, const char *path);    // logs a failure and tells the player; any thread
void screenshot_saved(int ok, const char *path);   // after writing it: logs a failure and tells the player
int screenshot_taking(void);                       // 1 between a present's screenshot_pending and screenshot_saved
int screenshot_hides_hud(void);                    // 1 while the HUD is left out for a picture about to be taken
int screenshot_clean(void);                        // TOTK_SCREENSHOT_CLEAN: without the port's own overlays
int screenshot_full_size(void);                    // TOTK_SCREENSHOT_SIZE=game
int screenshot_open_folder(void);                  // shows screenshots/ in the file manager; 1 on success
// The part of a w x h picture that TOTK_SCREENSHOT_CROP keeps, centred, as {x, y, w, h}; 0 (the whole picture) without
// a crop or when the picture has that shape already.
int screenshot_crop(int w, int h, int out[4]);
