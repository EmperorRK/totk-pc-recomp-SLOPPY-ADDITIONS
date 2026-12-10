// Sound mutes for single UI cues, by the game's sound-link table (sound_mutes.c).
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
    SOUND_MUTE_COUNT = 4,
};

// A decoded XLNK file at guest address dst (ov_zstd.c): the sound-link table is scanned once and the mutes applied.
void sound_mutes_on_load(uint64_t dst, uint64_t size);
// Writes each muted or original field when the settings changed since the last call. Any thread; cheap when unchanged.
void sound_mutes_apply(void);
// Finds the fields in a decoded table and adds them; counts per mute. Returns 1 when it found any (for the check).
int sound_mutes_scan(uint8_t *data, size_t size, int counts[SOUND_MUTE_COUNT]);

#ifdef __cplusplus
}
#endif
#endif
