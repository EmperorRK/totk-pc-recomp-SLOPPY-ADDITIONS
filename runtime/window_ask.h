// What TOTK_WINDOW_SIZE and TOTK_FULLSCREEN ask of the window, for both window back ends (gfx_window_win.c,
// gfx_window_sdl.c). A setting moves the window only when it changes: the player may have resized the window by hand or
// pressed F11 since. Window thread only.
#pragma once

typedef struct {
    int size, w, h;      // 1: the size setting changed, to w x h pixels
    int mode, full;      // 1: the fullscreen setting changed, to full (GFX_FS_*)
} WindowAsk;

WindowAsk window_ask_changes(void);   // since the last call of any of these three
void window_ask_given(void);          // the window has what the settings say now (it was just made)
// F11 on a window that is fullscreen now (1) or not (0): the mode it changes to. Kept in the settings, for the menu and
// the next start.
int window_ask_key(int full_now);
