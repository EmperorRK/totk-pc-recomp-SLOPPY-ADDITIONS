// Screenshots (TOTK_SCREENSHOT_KEY, TOTK_SCREENSHOT_PAD): input.c asks for one on a press and gfx_present.c saves the
// next presented picture (the swapchain, so what the player sees, HDR tonemapped) into screenshots/ as a PNG.
#pragma once
#include <stddef.h>

void screenshot_request(void);                     // from a press; the next presented frame is saved once
int screenshot_pending(char *path, size_t cap);    // 1 for a present to save: path is the PNG it writes
void screenshot_saved(int ok, const char *path);   // after writing it: logs a failure and tells the player
