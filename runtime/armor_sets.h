// Armor sets (armor_sets.c, armor_data.c): outfits saved under a number and put on again with one key, the in-game list
// the menu and the overlay draw (ui/menu.cpp), and the armour data they show (armor_data.c).
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ARMOR_SETS 50     // sets 1..50: the outfits saved
#define ARMOR_QUICK 9     // sets 1..9 are the quick sets: the next-set key and the in-game list go through these only
#define ARMOR_ACTOR 64    // an armour piece's actor name, Armor_009_Head
#define ARMOR_TEXT 96     // a name shown to the player, UTF-8
#define ARMOR_FX 8        // effects read per piece and per set bonus (ZGW has pieces with 7)

enum { ARMOR_HEAD, ARMOR_UPPER, ARMOR_LOWER, ARMOR_PARTS };

// When a set goes on by itself (TOTK_ARMOR_SETS on): never, or while Link is in the Depths. Stored by word in
// armor-sets.txt (armor_auto_word).
// when a set goes on by itself; a lower number wins when several apply (the Depths before cold, heat and night)
enum { ARMOR_AUTO_NEVER, ARMOR_AUTO_DEPTHS, ARMOR_AUTO_COLD, ARMOR_AUTO_HOT, ARMOR_AUTO_NIGHT, ARMOR_AUTO_COUNT };

// Cold and heat are not offered yet: the game's temperature levels already count the armour Link wears, so a set put
// on for the heat ends its own situation. They come back with a reading that leaves the armour out
// (notes\ROADMAP-QUEUE.md). Set to 1 to offer them again. While 0, the menu leaves them out and a set saved with
// either never goes on by itself; armor-sets.txt keeps the word. UI_MENU_ARMOR_AUTO_DESC leaves them out too: its
// wording with cold and heat, in every language, is kept with the follow-up's notes for when this goes back to 1.
#define ARMOR_AUTO_TEMPERATURE 0
static inline int armor_auto_offered(int when) {
    return ARMOR_AUTO_TEMPERATURE || (when != ARMOR_AUTO_COLD && when != ARMOR_AUTO_HOT);
}

// One piece as the game's files describe it (armor_data.c). The name is the game's own, in the game's language; the
// actor name when the files do not have the piece (a mod's new armour). defense -1: unknown.
typedef struct {
    char name[ARMOR_TEXT];
    char series[32];        // the game's series word (Rito, Climb): pieces of one series make a set
    int slot_tag;           // PouchSort armour slot plus one, zero when unverified
    int defense, rank;      // rank 1 is not upgraded, 2..5 are one to four stars
    int bonus;              // ActivateSetBonus: counts toward its series' set bonus (from two stars on in the game's data)
    int dyeable;            // the actor has a ColorVariationParam: the dye shop takes it
    int nfx;
    char fx[ARMOR_FX][48];  // the piece's effects in the game's words (ResistCold); armor_fx_text shows them
} ArmorPiece;

#define ARMOR_ICON 128
int armor_icon(const char *actor, uint8_t *out, int pitch);
// The game's icons of armour effects, name i of BonusIcon72_<name>_00: ARMOR_SIGN square RGBA tiles one after the other,
// clear around the icon. An icon without colours of its own is white. Returns how many pixels a side of
// the icon has, 0 when the files have none.
#define ARMOR_SIGN 112
int armor_effect_signs(const char *const *names, int count, uint8_t *out);
int armor_piece(const char *actor, ArmorPiece *out);                     // 1 found in the game's files
int armor_series_bonus(const char *series, char fx[ARMOR_FX][48]);      // the set bonus's effects; their count
void armor_data_forget(void);                                            // the game language changed: names again
const char *armor_fx_text(const char *word, char *buf, size_t cap);      // an effect in the menu language

// One set as the menu and the overlay show it.
typedef struct {
    char actor[ARMOR_PARTS][ARMOR_ACTOR];   // "" leaves that part as it is
    char name[ARMOR_TEXT];                  // the name the player typed, "" none
    int automatic;                          // ARMOR_AUTO_*
} ArmorSet;

typedef struct {
    ArmorSet set;
    int used;                       // at least one part
    int owned[ARMOR_PARTS];         // the piece is in the inventory (the last look)
    int worn;                       // every part of the set is what Link wears
} ArmorSetState;

typedef struct {
    ArmorSetState sets[ARMOR_SETS];
    char worn[ARMOR_PARTS][ARMOR_ACTOR];   // what Link wears ("" nothing, or not known yet)
    int current;                           // the set Link wears, -1 none
    int last;                              // the set put on last, -1 none
    int known;                             // the inventory was read at least once
} ArmorState;

#define ARMOR_POUCH_SIZE 600   // largest supported per-copy list, including ZGW
int armor_pouch_capacity(void);
typedef struct {
    char actor[ARMOR_POUCH_SIZE][ARMOR_ACTOR];
    char worn[ARMOR_PARTS][ARMOR_ACTOR];
    int count, capacity;
} ArmorPouch;

const char *armor_profile(void);
void armor_pouch_wear(const char names[ARMOR_PARTS][ARMOR_ACTOR]);
int armor_pouch_snapshot(ArmorPouch *out);
int armor_sets_live(void);                       // the feature is on and the build has its patch set
void armor_sets_state(ArmorState *out);          // a copy, from any thread
void armor_sets_refresh(void);                   // read the inventory again on the next game frame
void armor_sets_pins(void);                      // put the pieces pinned in the inventory on (armor_preview.c)
void armor_sets_pins_save(void);                 // save them, with the pieces worn next to them, as the first empty set
// A shared outfit (ui/outfits_page.cpp). Wear: the pieces the inventory has go on, with the colors armor_dye_outfit takes.
// Import: they become a set; its number, or the set that holds the same pieces already, -1 when all are used.
void armor_sets_outfit(const char names[ARMOR_PARTS][ARMOR_ACTOR], const int dye[ARMOR_PARTS], const int look[4]);
int armor_sets_import(const char names[ARMOR_PARTS][ARMOR_ACTOR], const char *name);
// Which of the pieces the inventory has: 0 while that is not known yet (it is read on a later game frame).
int armor_sets_owned(const char names[ARMOR_PARTS][ARMOR_ACTOR], int owned[ARMOR_PARTS]);
int armor_hood_available(void);                  // this build can put the worn headgear's hood up and down
void armor_hood_request(void);                   // input.c, TOTK_HOOD_KEY / _PAD: the hood the other way
void armor_hood_put(int up);        // up or down by itself: nothing when it is that way already, or without a hood
int armor_cold(void);                // 1 where Link is cold without protection, by the last reading
void armor_sets_hotkey(int back);                // input.c: 0 the next set, 1 the outfit worn before
void armor_sets_wear(int set);                   // the menu: put set 0..ARMOR_SETS-1 on
void armor_sets_save(int set);                   // the menu: what Link wears becomes that set
void armor_sets_clear(int set);
void armor_sets_move(int set, int step);         // the menu: swap set with set + step (-1 up, +1 down)
int armor_sets_free(void);                       // the first empty set, -1 when all are used
void armor_sets_name(int set, const char *utf8); // "" back to the name the pieces give
void armor_sets_auto(int set, int when);         // ARMOR_AUTO_*
// The title of set i: the typed name, else the body piece's name when all three are of one series (Climbing Gear),
// else "Set N".
void armor_sets_title(const ArmorState *st, int i, char *out, size_t cap);
uint64_t armor_sets_shown_ns(void);              // plat_now_ns of the last swap (the overlay shows for a while)

#ifdef __cplusplus
}
#endif
