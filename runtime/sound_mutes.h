// Sound mutes for single UI cues, written into the game's sound-link table at start (sound_mutes.c).
#ifndef TOTK_SOUND_MUTES_H
#define TOTK_SOUND_MUTES_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

enum {
    SOUND_MUTE_PICKUP = 0,       // TOTK_MUTE_PICKUP_CHIME
    SOUND_MUTE_TALK = 1,         // TOTK_MUTE_TALK_CUE
    SOUND_MUTE_ACTION = 2,       // TOTK_MUTE_ACTION_CUE
    SOUND_MUTE_POUCH_FULL = 3,   // TOTK_MUTE_POUCH_FULL_CUE
    SOUND_MUTE_DIALOGUE = 4,     // TOTK_MUTE_DIALOGUE_CUE
    SOUND_MUTE_COUNT = 5,
};

// Finds the muted calls in a decoded sound-link table, counts them per mute, and writes the muted field of each one
// whose mute is on[] (0 or 1 per SOUND_MUTE_*). Returns the number found; 0 for another XLNK file.
int sound_mutes_patch(uint8_t *data, size_t size, const unsigned char on[SOUND_MUTE_COUNT],
                      int counts[SOUND_MUTE_COUNT]);
// The game's packed table in[0..n) with the mutes of the settings applied, packed again with the zs.zsdic dictionary
// of Pack/ZsDic.pack.zs, in *out (malloc'd). Returns 1 when *out holds it. With in == NULL it only says whether any
// mute is on.
int sound_mutes_build(const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out, size_t *out_n);
// The item sparkle switch (TOTK_HIDE_ITEM_SPARKLE), on the decoded effect-link table: renames its sparkle keys and
// returns how many (0 = not found or the rename would break the key order, nothing changed).
int item_sparkle_patch(uint8_t *data, size_t size);
// The game's packed effect-link table with the sparkle hidden, as sound_mutes_build; NULL in: is the switch on.
int item_sparkle_build(const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out, size_t *out_n);

#ifdef __cplusplus
}
#endif
#endif
