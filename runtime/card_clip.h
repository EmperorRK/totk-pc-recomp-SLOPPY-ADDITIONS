// A card on the clipboard (outfits page): its file, so that Ctrl+V in Discord attaches it, and what a chat or a browser
// puts there with "Copy image". card_clip_win.c with Win32; card_clip_sdl.c has text codes only (platform.h).
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int card_clip_put(const char *path);                       // the file goes on the clipboard; 0 when the host cannot
int card_clip_file(char *path, size_t cap);                // the first file on it (UTF-8); 0 when there is none
uint8_t *card_clip_picture(int *w, int *h);                // the picture on it, RGBA8 to free(), or NULL

#ifdef __cplusplus
}
#endif
