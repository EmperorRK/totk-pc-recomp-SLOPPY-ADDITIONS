// Which of the player's volumes a sound follows: music, effects or voices (audio_cat.c). Any thread.
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

enum { AUDIO_CAT_UNKNOWN, AUDIO_CAT_MUSIC, AUDIO_CAT_SFX, AUDIO_CAT_VOICE };

int audio_cat_active(void);                      // 1 while one of the three volumes is below 100

// Where sounds are loaded and decoded.
enum { AUDIO_CAT_BWAV_HEAD = 0x10 + 16 * 0x4c }; // as much of a BWAV file as audio_cat_scan_bwav looks at
int audio_cat_from_path(const char *path);       // of a RomFS file, unknown for what is no sound
void audio_cat_tag_range(uint64_t address, uint64_t bytes, int cat);         // these bytes are such a sound now
void audio_cat_scan_bwav(const void *file, uint64_t bytes, int cat);         // one sound
void audio_cat_scan_bars(uint64_t bank, uint64_t bytes, int bank_cat);       // a bank of them, in guest memory
int audio_cat_decoded(int last, uint64_t in, uint64_t out, uint64_t bytes);  // out was decoded from in; `last` is what the
                                                 // same decoder gave before (0 at first); returns out's category

// What the sound renderer asks (snd_volume.c).
int audio_cat_lookup(uint64_t address);
int audio_cat_lookup_coef(uint64_t coefficients, uint64_t bytes);            // a voice's ADPCM coefficients
void audio_cat_log_tables(void);

#ifdef __cplusplus
}
#endif
