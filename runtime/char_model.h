// The player drawn as a story character (char_model.c), for the rest of the runtime.
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef struct Cpu Cpu;
typedef struct Restbl Restbl;

#ifdef __cplusplus
extern "C" {
#endif
const char *char_model_drawn(void);              // the character this session draws as the player, "" Link
int char_model_start(void);                      // rom_made.c, once the mods' files are known: 1 when a character is drawn
const char *char_model_file(const char *rel);    // romfs.c romfs_open: the file to open when the game asks for rel
int char_model_pack(const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out, size_t *out_n);   // rom_made.c
                                                 // change: the player's pack for a character
int char_model_sizes(Restbl *table);             // rom_sizes.c rom_sizes_build: room for the character's model; 1 when raised
void char_model_tick(Cpu *c);                    // every frame, on the game's thread
#ifdef __cplusplus
}
#endif
