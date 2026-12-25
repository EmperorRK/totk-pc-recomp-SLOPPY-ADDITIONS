// Every effect of an armour piece in the game's own inventory (runtime/armor_effects.c): the effects of the grid's
// pieces and the list beside Link, for the drawing over them (runtime/ui/armor_effects_ui.cpp).
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "armor_sets.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { ARMOR_EFFECT_COUNT = 72, ARMOR_EFFECT_CELLS = 64, ARMOR_EFFECT_ROWS = 24, ARMOR_PIECE_EFFECTS = ARMOR_FX + 1, ARMOR_EFFECT_HIDES = 3 };

typedef struct {
    float x, y;                             // the cell's middle, in fractions of the picture from the top left
    float ux, uy;                           // one unit of the 1920 x 1080 layout there, right and down
    float alpha;                            // the cell's own opacity (0..1)
    int n, shown;                           // its effects, and how many of them the game's own icon shows (0 or 1)
    uint8_t effect[ARMOR_PIECE_EFFECTS];    // ids, in the order of armor_effect_word
} ArmorEffectCell;

typedef struct {
    uint8_t effect, level, set_bonus;       // level 0 to 3, armour and meal together
} ArmorEffectRow;

typedef struct {
    int cells, hides;
    ArmorEffectCell cell[ARMOR_EFFECT_CELLS];
    float clip[4];                          // the grid's window: x0 y0 x1 y1, fractions of the picture
    float hide[ARMOR_EFFECT_HIDES][4];      // popups over the grid (sort banner, action window): x0 y0 x1 y1
    float cell_alpha;
    // the list beside Link: rows the game does not draw, after `above` rows of its own
    int rows, above;
    ArmorEffectRow row[ARMOR_EFFECT_ROWS];
    float x, y, ux, uy, row_alpha;          // the middle of the first row's icon, and the unit
} ArmorEffectView;

int armor_effects_live(void);                                  // the armour grid or a list of ours is on the screen
void armor_effects_view(ArmorEffectView *out);                 // a copy, from any thread
// The icons, once the worker has them: tile i of ARMOR_SIGN squared RGBA pixels is icon i, side the icon's pixels in it.
// armor_effect_icon: an effect's tile, -1 none, and the two colours its texture goes between (0xRRGGBB).
enum { ARMOR_EFFECT_ICONS = 24 };
const uint8_t *armor_effect_icons(int *side);
int armor_effect_icon(int id, uint32_t *dark, uint32_t *light);
const char *armor_effect_word(int id);                         // the game's name of an effect (ResistCold)
const char *armor_effect_text(int id, char *buf, size_t cap);  // as the player reads it: the game's text, else ours

// The rows for the list: what the game collected (in[0..n)), then every other effect of the worn pieces, each once.
// An effect's level is the number of pieces that have it. Returns the count, at most ARMOR_EFFECT_ROWS.
typedef struct {
    int32_t effect, level, meal;
    uint8_t set_bonus;
} ArmorEffectEntry;
typedef struct {
    int n, primary;                         // primary: the first effect is the one the game's lists read
    uint8_t effect[ARMOR_PIECE_EFFECTS];
} ArmorEffectList;
int armor_effects_merge(const ArmorEffectEntry *in, int n, const ArmorEffectList worn[ARMOR_PARTS], ArmorEffectEntry *out);
int armor_effect_native(int id);                               // the game has an icon and a text for it

#ifdef __cplusplus
}
#endif
