// What the console's services know about the player's PC, for the rest of the port. What the window and the renderer
// use of them is in gfx.h.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "gfx.h"

// ---- sys_applet.c
int ov_handheld(void);                                     // 1: the game is told it runs in handheld mode

// ---- sys_text.c
const char *ov_language(void);                             // the game's language as the console writes it: "en-US", "zh-Hans"
// The imported Portuguese text of 1.4.3 for an earlier game: 1 when it is there, with its path; 1 when it is there and
// the player chose Portuguese.
int ov_pt_br_pack_path(char *path, size_t room);
int ov_pt_br_pack_active(void);
const char *ov_shared_font_dir(char *path, size_t room);   // the folder with the console's fonts; returns path
uint64_t ov_bfttf_size(const uint8_t *file, uint64_t bytes);   // of the font in one of the console's font files; 0: not one
