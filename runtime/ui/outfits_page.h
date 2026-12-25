// The Outfits page (ui/outfits_page.cpp): outfits shared as codes and as cards, pictures that carry them.
#pragma once
struct ImDrawList;

void tab_outfits(float scale);
void outfits_tick(void);                             // every present: a card under way
// The card's caption over the picture being taken, into dl; w and h: the window's size
void outfit_card_draw(ImDrawList *dl, int w, int h);
void outfit_share_set(int set);                      // the armor sets' "Copy its code" row
void outfits_test(const char *what);                 // the menu's test hook (TOTK_OUTFIT_TEST)
