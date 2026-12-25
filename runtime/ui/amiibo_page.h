// The Amiibo page of the menu (ui/amiibo_page.cpp): the folder of tag files, and the reader the game sees. Present path only.
#pragma once

void tab_amiibo(float scale);

// The page lists file names in any script, and the font atlas only holds the glyphs it was built with (ui/menu_fonts.cpp).
// So the atlas asks for the names here, and is asked to build itself again whenever the page has read a folder.
void amiibo_collect_filenames(void (*callback)(void *, const char *), void *ctx);   // every tag file of the folder
void amiibo_request_font_rebuild(void);
extern "C" bool amiibo_check_font_rebuild(void);   // whether that was asked since the last call
