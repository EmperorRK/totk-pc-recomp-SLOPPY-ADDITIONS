// The menu's glyphs: the built-in Roboto or the player's own font (TOTK_MENU_FONT), with the Japanese, Korean and Chinese
// system fonts of the PC merged in. The present path only, with Dear ImGui's context made.
#pragma once

bool menu_fonts_stale(float scale);   // the glyphs do not fit this scale, the menu's language or the chosen font
bool menu_fonts_build(float scale);   // make them and send them to the GPU
void menu_fonts_forget(void);         // the GPU's copy is gone
