// Scenery settings (scenery.c): fog, bloom, light and cloud percents applied to the environment tables rom_made.c serves.
#pragma once
#include <stddef.h>
#include <stdint.h>

enum {
    SCENERY_SKY_FOG,        // fog seen from the sky islands, percent
    SCENERY_CAVE_FOG,       // cave fog, percent
    SCENERY_INDOOR_FOG,     // 1 on (the game's), 0 off
    SCENERY_BLOOM,          // bloom strength, percent; 0 off
    SCENERY_DAY_LIGHT,      // sun and sky light by day, percent
    SCENERY_NIGHT_LIGHT,    // moon and sky light at night, percent
    SCENERY_CAVE_LIGHT,     // cave light, percent
    SCENERY_GLOW,           // lights of Link's gear, percent
    SCENERY_CLOUD_DENSITY,  // percent
    SCENERY_CLOUD_OPACITY,  // percent; 0 no clouds
    SCENERY_CLOUD_SIZE,     // percent; above 100 bigger clouds
    SCENERY_CLOUD_SPEED,    // percent; 0 still clouds
    SCENERY_CLOUD_HIGH,     // 1 raises the cloud layer to the sky islands
    SCENERY_GLOW_REACH,     // how far the lights of Link's gear reach, percent
    SCENERY_SKY_BIOMES,     // 1 gives each sky island area the climate of the land below it
    SCENERY_COUNT
};

const char *scenery_setting_name(int s);          // "TOTK_SCENERY_SKY_FOG", ...
float scenery_clamp(int s, float percent);        // the setting's range
int scenery_is_switch(int s);                     // 1 for the 0|1 settings (indoor fog, raised clouds, sky biomes)
void scenery_factors_default(float f[SCENERY_COUNT]);
// One BYML member of a pack, `member` its path with a leading '/': the factors applied in place. The number of values
// changed, -1 when it is not a BYML table with a dict at the root. *shared counts values left because BYML shares them.
int scenery_patch_byml(uint8_t *p, size_t n, const char *member, const float f[SCENERY_COUNT], int *shared);

// Sky biomes: Sky.ecocat (a BYML v2..v7 table from Bootup's Ecosystem/) with each sky area that has the generic Zonai
// sky climate given the climate of the land under most of it, from Ground.ecocat and the two area maps
// (Ecosystem/FieldMapArea/{Sky,Ground}.beco, zstd frame removed). A new table (malloc'd, *out_n) or NULL when nothing
// changes or an input is not what it should be; *changed the number of sky areas given a new climate.
uint8_t *scenery_sky_biomes(const uint8_t *sky, size_t sky_n, const uint8_t *ground, size_t ground_n,
                            const uint8_t *sky_map, size_t sky_map_n, const uint8_t *ground_map, size_t ground_map_n,
                            size_t *out_n, int *changed);
// A copy of SARC archive p[0..n) (malloc'd, *out_n) with member `name`'s data replaced by data[0..dn): the new data is
// put at the end of the archive and the member's entry points there. NULL when p is no SARC or has no such member.
uint8_t *scenery_sarc_replace(const uint8_t *p, size_t n, const char *name, const uint8_t *data, size_t dn,
                              size_t *out_n);

float scenery_factor(int s);   // the factor the settings ask for: percent / 100, or the switch
// rom_made.c: the packs with the settings applied (malloc'd); 0 = nothing to change or cannot (logged). in == NULL asks
// only whether the pack is needed.
int scenery_env_build(const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out, size_t *out_n);
int scenery_cave_build(const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out, size_t *out_n);
int scenery_bootup_build(const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out, size_t *out_n);
// The area maps sky biomes reads (Ecosystem/FieldMapArea/Sky.beco.zs and Ground.beco.zs as served, zstd frames);
// rom_made.c sets them before scenery_bootup_build and clears them (NULL) after.
void scenery_area_maps(const void *sky, size_t sky_n, const void *ground, size_t ground_n);
int scenery_sky_biomes_on(void);
int scenery_player_build(const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out, size_t *out_n);
