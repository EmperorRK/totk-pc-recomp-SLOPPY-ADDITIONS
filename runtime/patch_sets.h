// Changes to the game's code, in sets that can be on or off (patches.c), and functions of ours instead of lifted ones (replace.c).
// The sets are in recomp/patches-v*.txt; the generated code has both variants of each place and asks which one to run.
#pragma once
#include <stdint.h>

void rt_patches_init(void);                 // after ldr_load: which sets are on, from the settings
int rt_patch_set(const char *name);         // its number, -1 if this version has none. The others take -1 as well
const char *rt_patch_name(int set);
int rt_patch_enabled(int set);
void rt_patch_switch(int set, int on);      // at any time: each place changes when it runs next
void rt_patch_disable(int set);             // before the game starts, if something it needs is off
void *rt_patch_page(void);                  // values that patched code reads, NULL without any

// Mods may want different code in the same place. Then the sets are "ordered", and of those that are on the one with the lowest rank
// has the place. Without a rank a set comes after all that have one; among equals the later one in the file wins.
typedef struct {
    const char *module;
    uint32_t offset;
    const int16_t *sets;                    // that want it
    int nsets;
} RtPatchPick;
void rt_patch_rank(int set, int rank);
void rt_patch_picks(void);                  // decides anew, after ranks changed
int rt_patch_pick_count(void);
const RtPatchPick *rt_patch_pick_at(int place);
int rt_patch_pick_winner(int place);        // which of its sets has it, -1 for none
void rt_patch_probe_table(const char *const *names, int n, const RtPatchPick *places, int count);   // for --probe-mods: other sets,
                                            // all off; NULL for the true ones again

void rt_replace_init(void);                 // docs/native-functions.md; after all that switches sets at the start
void rt_replace_update(void);               // a set was switched
