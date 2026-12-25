// Dyeing what Link wears from the menu (runtime/armor_dye.c): the cloth dye of each worn piece, and with ZGW its skin,
// hair, eye and nail colors.
#pragma once
#include <stdint.h>

#include "armor_sets.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ARMOR_DYES 16   // 0 the piece's own color, 1..15 the game's dyes in its own order (Blue .. Gray)
enum { ARMOR_LOOK_SKIN, ARMOR_LOOK_HAIR, ARMOR_LOOK_EYE, ARMOR_LOOK_NAIL, ARMOR_LOOKS };   // ZGW's colors

typedef struct {
    char actor[ARMOR_PARTS][ARMOR_ACTOR];   // what Link wears, "" nothing
    int dye[ARMOR_PARTS];                   // 0..ARMOR_DYES-1
    int zgw;                                // ZGW's color fields are there
    int look[ARMOR_LOOKS];                  // the color shown now, 0..most
    int most[ARMOR_LOOKS];
    int own[ARMOR_LOOKS];                   // a worn piece has a color of its own instead of the shared one
} ArmorDyeState;

int armor_dye_state(ArmorDyeState *out);        // the menu's rows, each time they are drawn: 0 no save is loaded yet
void armor_dye_wear(int part, int dye);         // dye a worn piece; ARMOR_PARTS: all of them
void armor_dye_look(int look, int value, int own);   // own 0: for every outfit, 1: for the pieces worn now
void armor_dye_shared(void);                    // the pieces worn now go back to the shared colors
// A shared outfit's colors, for the pieces of it Link wears once the change of clothes has landed (any thread). dye: -1
// leaves a piece's own; look, NULL or -1 a value: as it is, else for this outfit only.
void armor_dye_outfit(const char actor[ARMOR_PARTS][ARMOR_ACTOR], const int dye[ARMOR_PARTS], const int look[ARMOR_LOOKS]);
int armor_dye_used(void);                       // the menu asked at least once: the per-frame hook is needed

#ifdef __cplusplus
}
#endif

// ---- The game's half, called on the main thread between frames (armor_sets.c dye_step)
struct Cpu;
typedef struct {
    // guest addresses; a value's accessors take (manager, out or value, struct handle, name hash)
    uint64_t root, get_struct, get_int, get_enum, get_bool, element, get_string, set_int, set_enum, set_bool, eu_reread;
    uint64_t mgr, pouch, eu;     // GameData's manager, the armour pouch's handle, the player's EquipmentUser
    int32_t worn[ARMOR_PARTS];   // what Link wears, as places in the armour list, -1 nothing
} ArmorDyeGame;
int armor_dye_due(void);         // something to read or to write this frame
void armor_dye_apply(struct Cpu *c, const ArmorDyeGame *g);
int armor_dye_number(uint32_t hash);   // a ColorVariation value: 1..15, 0 undyed or unknown
