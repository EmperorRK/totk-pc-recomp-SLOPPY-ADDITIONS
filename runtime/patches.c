// The switches of the code patch sets (recomp/patches.py, gen.py --patches). Where a set patches the game's code, the
// generated C has both the original and the new instructions, and asks each time it runs which to take. So sets can be switched
// when the game starts and while it runs, without touching code.
//
//   rt_patch_on[set]      at a site of one set, or of sets that never meet
//   rt_patch_pick[site]   at a site several mods patch: the place of the set that runs among the site's sets, counted from 1,
//                         0 for the original. The mods' order (rt_patch_rank, from mods.c) decides, as it does for files.
//
// The sets, with the names of their settings and defaults, and the sites of several come from the generated patches.h. Without
// that file there are none. rt_patches_init also gives patched code its page of data, behind main's image, which code there
// reaches with one instruction; frame_step.c describes what is in it. The probe modes do not call it, so all sets are off.
#include "cfg.h"
#include "platform/platform.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"

#if __has_include("patches.h")
#include "patches.h"
#endif
#ifndef RT_PATCH_COUNT
#define RT_PATCH_COUNT 0
#endif
#ifndef RT_PATCH_PICK_COUNT
#define RT_PATCH_PICK_COUNT 0
#endif
enum { SETS = RT_PATCH_COUNT, SITES = RT_PATCH_PICK_COUNT };

uint8_t rt_patch_on[SETS + 1];
uint8_t rt_patch_pick[SITES + 1];

// ---------------------------------------------------------------- the generated tables (each with an end, as C has no empty ones)

typedef struct {
    const char *name, *setting;
    int on;
} GeneratedSet;
static const GeneratedSet generated_sets[SETS + 1] = {
#if RT_PATCH_COUNT
#define X(index, name, setting, on) {#name, setting, on},
    RT_PATCH_SETS(X)
#undef X
#endif
    {0},
};

#if RT_PATCH_PICK_COUNT
#define X(index, module, offset, ...) static const int16_t sets_of_site_##index[] = {__VA_ARGS__};
RT_PATCH_PICKS(X)
#undef X
#endif
static const RtPatchPick generated_sites[SITES + 1] = {
#if RT_PATCH_PICK_COUNT
#define X(index, module, offset, ...) {module, offset, sets_of_site_##index, sizeof sets_of_site_##index / sizeof(int16_t)},
    RT_PATCH_PICKS(X)
#undef X
#endif
    {0},
};

// ---------------------------------------------------------------- the tables in use

enum { BEFORE_ALL = 0x10000 };   // the precedence of rank 0; each rank after it has one less, and a set without a rank 0

static uint32_t generated_precedence[SETS + 1];
typedef struct {
    int sets, sites;
    const char *const *names;   // NULL: those of generated_sets
    const RtPatchPick *site;
    uint8_t *on, *pick;
    uint32_t *precedence;
} Tables;
static const Tables generated = {SETS, SITES, NULL, generated_sites, rt_patch_on, rt_patch_pick, generated_precedence};
static Tables in_use = {SETS, SITES, NULL, generated_sites, rt_patch_on, rt_patch_pick, generated_precedence};

static int is_set(int set) { return set >= 0 && set < in_use.sets; }

const char *rt_patch_name(int set) {
    if (!is_set(set)) return NULL;
    return in_use.names ? in_use.names[set] : generated_sets[set].name;
}

int rt_patch_set(const char *name) {
    int set = in_use.sets;
    while (--set >= 0 && strcmp(rt_patch_name(set), name)) {}
    return set;
}

int rt_patch_enabled(int set) { return is_set(set) && __atomic_load_n(&in_use.on[set], __ATOMIC_RELAXED); }

// ---------------------------------------------------------------- sites of several sets

// Of the sets that are on, the one with the highest precedence runs, and of equal ones the last
static uint8_t pick_for(const RtPatchPick *site) {
    int best = 0;
    uint32_t highest = 0;
    for (int place = 1; place <= site->nsets; place++) {
        int set = site->sets[place - 1];
        if (!rt_patch_enabled(set) || in_use.precedence[set] < highest) continue;
        best = place;
        highest = in_use.precedence[set];
    }
    return (uint8_t)best;
}

void rt_patch_picks(void) {
    for (int i = 0; i < in_use.sites; i++) __atomic_store_n(&in_use.pick[i], pick_for(&in_use.site[i]), __ATOMIC_RELAXED);
}

void rt_patch_rank(int set, int rank) {
    int most = BEFORE_ALL - 1;
    if (is_set(set)) in_use.precedence[set] = (uint32_t)(BEFORE_ALL - (rank < 0 ? 0 : rank > most ? most : rank));
}

int rt_patch_pick_count(void) { return in_use.sites; }

const RtPatchPick *rt_patch_pick_at(int i) { return i >= 0 && i < in_use.sites ? &in_use.site[i] : NULL; }

int rt_patch_pick_winner(int i) {
    return rt_patch_pick_at(i) ? __atomic_load_n(&in_use.pick[i], __ATOMIC_RELAXED) - 1 : -1;
}

// ---------------------------------------------------------------- switching

void rt_patch_switch(int set, int on) {
    if (!is_set(set)) return;
    __atomic_store_n(&in_use.on[set], on != 0, __ATOMIC_RELAXED);
    rt_patch_picks();
    rt_replace_update();
}

void rt_patch_disable(int set) { rt_patch_switch(set, 0); }

// What a set is when the game starts. The sets of cheat files wait for cheats.c, which knows the enabled mods: a setting of
// that name may be left from a mod that is no longer on. A setting of the settings table has its default there.
static int on_at_start(const GeneratedSet *set) {
    if (!strncmp(set->name, "cheat_", 6)) return 0;
    if (cfg_meta(set->setting)) return cfg_bool(set->setting);
    const char *value = cfg_get(set->setting);
    return value && *value ? strcmp(value, "0") != 0 : set->on;
}

static void *page;

void *rt_patch_page(void) { return page; }

void rt_patches_init(void) {
#if RT_PATCH_COUNT
    page = (void *)(uintptr_t)RT_PATCH_PAGE;
    if (!plat_mem_commit(RT_PATCH_PAGE, 0x1000)) rt_fatal("patches: cannot commit the patch page at %#llx", RT_PATCH_PAGE);
    char line[1000];   // several lines: rt_log cuts off what is longer than 2,047 characters
    int length = 0;
    for (int i = 0; i < SETS; i++) {
        rt_patch_on[i] = (uint8_t)on_at_start(&generated_sets[i]);
        length += snprintf(line + length, sizeof line - (size_t)length, "%s%s %s", length ? ", " : "", generated_sets[i].name,
                           rt_patch_on[i] ? "on" : "off");
        if (i + 1 < SETS && length < 800) continue;
        if (i + 1 < SETS) rt_log("patches: %s", line);
        else rt_log("patches: %s (page %#llx)", line, RT_PATCH_PAGE);
        length = 0;
    }
    rt_patch_picks();
#endif
}

void rt_patch_probe_table(const char *const *names, int n, const RtPatchPick *site, int sites) {
    if (in_use.names) free(in_use.on), free(in_use.pick), free(in_use.precedence);
    in_use = generated;
    if (!names) return;
    in_use = (Tables){n, sites, names, site, calloc((size_t)n + 1, 1), calloc((size_t)sites + 1, 1),
                      calloc((size_t)n + 1, sizeof(uint32_t))};
}
