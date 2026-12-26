// Files of the game that are served with changes (rom_made.c). Each function builds one: out is allocated, and 0 means that the file stays
// as it is. The files are compressed with zstd and a dictionary of the game's.
#pragma once
#include <stddef.h>
#include <stdint.h>

int cam_pack_build(const void *in, size_t n, const void *dictionary, size_t dictionary_n, void **out, size_t *out_n);   // TOTK_STICK_SENS
void cam_pack_served(void);
float cam_speed_wanted(void);      // what the setting asks for, 0.1 to 3
float cam_speed_applied(void);     // what the served file has
int sound_mutes_build(const void *in, size_t n, const void *dictionary, size_t dictionary_n, void **out, size_t *out_n);
int item_sparkle_build(const void *in, size_t n, const void *dictionary, size_t dictionary_n, void **out, size_t *out_n);
int house_shop_build(const void *in, size_t n, const void *dictionary, size_t dictionary_n, void **out, size_t *out_n);

// ---- to change a file oneself: change gets it unpacked, and returns 0 to leave it as it is
int pack_zs_rewrite(const char *what, const void *in, size_t n, const void *dictionary, size_t dictionary_n, void **out, size_t *out_n,
                    int (*change)(uint8_t *data, size_t size, void *argument), void *argument);
int zs_rewrite(const char *what, const void *in, size_t n, const void *dictionary, size_t dictionary_n, void **out, size_t *out_n,
               int (*change)(uint8_t **data, size_t *size, void *argument), void *argument);   // may also put a larger one there
typedef struct { const char *name; const void *data; size_t n; } PackMember;
int pack_zs_replace(const char *what, const void *in, size_t n, const void *dictionary, size_t dictionary_n, void **out, size_t *out_n,
                    const PackMember *members, int count);   // whole files in an archive
int sarc_member(const uint8_t *archive, size_t n, const char *name, size_t *at, size_t *size);   // where one is; 0 if it is not
