// The actor randomizer (randomizer.c): at start, the overworld's placement files get other enemies, bosses, items,
// weapons and sizes, drawn from what the same files place. romfs.c randomizer_overlay serves the changed copies.
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { RAND_ENEMIES = 1, RAND_BOSSES = 2, RAND_ITEMS = 4, RAND_WEAPONS = 8, RAND_SIZES = 16 };
unsigned randomizer_switches(uint32_t *seed);   // the TOTK_RANDOM_* settings: RAND_* bits, 0 for off

typedef struct RandPools RandPools;             // what the files place, by kind of actor
typedef struct { unsigned enemies, bosses, items, weapons, sizes; } RandCounts;

RandPools *rand_pools_new(void);                // NULL out of memory
void rand_pools_free(RandPools *p);
// Adds what the unpacked placement file b[0..n) holds. 1 when it has an actor the randomizer can change. Any thread.
int rand_collect(RandPools *p, const uint8_t *b, size_t n);
void rand_pools_ready(RandPools *p);            // after the last file: the draws no longer depend on the files' order
// The file with its actors changed, malloc'd: the input's bytes with the new nodes behind them. 0 when nothing changes or
// the file is not one this code reads. Same switches, seed and files, same result. Any thread.
int rand_rewrite(const RandPools *p, unsigned switches, uint32_t seed, const uint8_t *b, size_t n, uint8_t **out, size_t *out_n,
                 RandCounts *counts);

// ZGW's chest mimics (TOTK_ZGW_MIMICS), changed in place in the unpacked placement file b[0..n): taken out, half of them
// taken out, or the plain crates and barrels of a file that has mimics turned into more. The file keeps its length. Returns
// how many changed, 0 for a file without mimics. Any thread.
enum { MIMICS_FEWER = 1, MIMICS_MORE, MIMICS_OFF };
int zgw_mimics_mode(void);                      // 0 for ZGW's own
int zgw_mimics_change(int mode, uint8_t *b, size_t n);

#ifdef __cplusplus
}
#endif
