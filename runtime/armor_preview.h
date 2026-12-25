// Armour preview (runtime/armor_preview.c): the armour piece under the inventory's cursor, or the row picked in the
// armour browser, shown on the inventory's Link without being equipped (TOTK_ARMOR_PREVIEW).
#pragma once
#include <stdint.h>

#include "armor_sets.h"

#ifdef __cplusplus
extern "C" {
#endif

// The armour tab, once per frame while the inventory is up (inv_cam.c): the doll and the piece under the cursor, "" none,
// with its place in the armour list: two copies of a piece can have different dyes.
void armor_preview_hover(uint64_t doll, int part, const char *actor, int entry);
// The armour browser while its rows cover the grid (ui/menu.cpp): the picked pieces, "" leaves a part as worn.
void armor_preview_rows(const char names[ARMOR_PARTS][ARMOR_ACTOR]);
// The part the camera should show for the rows' pick: ARMOR_*, -1 while no rows are up, ARMOR_PARTS for a whole set.
int armor_preview_row_part(void);
int armor_preview_held(void);   // the doll has a piece on for show
// Pins: a pinned piece stays on Link while the cursor tries others, until the inventory closes (one per part).
void armor_preview_pin(void);     // the piece under the cursor: pin it, or let it go when it is the pinned one
void armor_preview_unpin(void);   // let all go
void armor_preview_equip(void);   // put all of them on for real (armor_sets.c armor_sets_pins)
unsigned armor_preview_pins(int *here);   // 1 << ARMOR_* for each pinned part; here: the piece under the cursor is pinned

#ifdef __cplusplus
}
#endif

// ---- The game's half, called on the main thread between frames (armor_sets.c host_frame)
struct Cpu;
typedef struct {
    uint64_t equip, eu_reread;   // guest addresses
    int32_t worn[ARMOR_PARTS];   // what Link wears, as places in the armour list
} ArmorPreviewGame;
typedef struct {
    char actor[ARMOR_ACTOR];   // "" as worn
    int entry;                 // its place in the armour list, -1 not known (the browser's rows)
    int dye;                   // the game's dye number, ARMOR_DYE_NONE undyed
    int fixed;                 // dye is a shared outfit's, shown in place of the copy's own
} ArmorPick;
#define ARMOR_DYE_NONE (-1)
// An EquipmentUser's flags, and the one a costume (a piece that dresses all three slots) sets as it goes on
#define EU_FLAGS 0x4600
#define EU_COSTUME (1ull << 21)
int armor_preview_is_costume(const char *actor);        // it went on as one that dresses all three slots
int armor_preview_pinned(ArmorPick out[ARMOR_PARTS]);   // the pins, "" none; how many
// A shared outfit to try on: its pieces become the pins when the inventory's armour tab is next up, whether Link has them
// or not. Any thread.
void armor_preview_offer(const ArmorPick pick[ARMOR_PARTS]);
// The outfit the inventory's Link shows: in, what Link wears (dyes 0..15 as armor_dye.h numbers them); out, with the
// pieces he has on for show. 1 when there are any.
int armor_preview_look(char actor[ARMOR_PARTS][ARMOR_ACTOR], int dye[ARMOR_PARTS]);
int armor_preview_due(ArmorPick want[ARMOR_PARTS]);   // 1: something has to change on the doll this frame, to `want`
// want: what armor_preview_due gave, with the entries and dyes filled in and the pieces Link wears taken out.
void armor_preview_apply(struct Cpu *c, const ArmorPreviewGame *g, const ArmorPick want[ARMOR_PARTS]);
