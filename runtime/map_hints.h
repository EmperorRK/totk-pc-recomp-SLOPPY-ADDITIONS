// In-game Purah Pad map collectible hints & interactive overlay (TOTK_MAP_HINTS):
// Holding D-pad Down on the Purah Pad world map fades in either fuzzy hint circles or exact markers for uncollected
// Korok seeds, shrines, caves/wells, mini-bosses, and chests, plus a per-region completion readout for unlocked
// Skyview Tower regions only, respecting Hero's Path and modal submenus.
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct Cpu;

enum {
    MH_MODE_OFF = 0,
    MH_MODE_FUZZY = 1,
    MH_MODE_EXACT = 2,
};

enum {
    MH_KIND_KOROK = 0,
    MH_KIND_SHRINE = 1,
    MH_KIND_CAVE = 2,
    MH_KIND_BOSS = 3,
    MH_KIND_CHEST = 4,
    MH_KIND_COUNT = 5,
};

typedef struct {
    float lx, ly;       // layout coords (-960..960, -540..540)
    float radius;       // fuzzy circle radius in layout units (0 in exact mode)
    uint8_t kind;       // MH_KIND_*
    char label[48];     // item label for hover tooltip
} MapHintDot;

typedef struct {
    int valid;
    int unlocked;
    int complete;
    char name[64];
    int done[MH_KIND_COUNT];
    int total[MH_KIND_COUNT];
    int enabled[MH_KIND_COUNT];
} MapHintRegionStats;

// Called once per game pad read (ov_input.c read_and_work) on the game thread.
void map_hints_guest(struct Cpu *c);

// The pad's buttons as the game gets them (runtime/input.c input_poll): D-pad Down on the open map is held back, so that
// holding it shows the hints and a short press still changes the map's layer. now: milliseconds.
uint64_t map_hints_buttons(uint64_t buttons, uint64_t now);

// 1 when the companion's list (build-cache/map-hints.txt) holds places.
int map_hints_available(void);

// 1 while the overlay has anything to draw (including fade-out).
int map_hints_live(void);

// Current mode (MH_MODE_*), fade alpha (0..1), and visible dots for the active map layer & unlocked regions.
// Also fills hovered_label (if cursor at map center is inside a marker) and region_stats (if region is unlocked).
int map_hints_snapshot(int *mode_out, float *alpha_out, MapHintDot *out, int max,
                       char *hovered_label, int hovered_cap, MapHintRegionStats *region_out);

// The nearest place of these kinds (1 << MH_KIND_*) within range metres of a point that the loaded save has not found yet.
// 0 when there is none, -1 without the companion's list or a loaded save. A shrine counts as found once it is a place to travel to. id tells one place from another.
int map_hints_nearest(unsigned kinds, const float from[3], float range, float out[3], uint32_t *id);

// Pure fuzzy offset helper (deterministic from hash; keeps real spot inside the circle, not at center).
void map_hints_fuzzy_offset(uint64_t hash, float radius_world, float *dx, float *dz);

#ifdef __cplusplus
}
#endif
