// Native cheats (native_cheats.h): the port's own switches. Each is one code patch set from the game version's patch
// table (recomp/patches-v121.txt for 1.2.1, recomp/patches-v143.txt for 1.4.3): the set replaces the instruction at a
// fixed main offset while it is on, so a switch is one byte the generated C reads at the site, and switching takes
// effect at the next execution of the site. docs/cheats-native.md classifies the cheat file these come from and names
// every offset.
//
// The settings are ordinary cfg keys (TOTK_CHEAT_<NAME>; cheat_<name> under [cheats] in totk.ini) with a metas row of
// "0", so a switch is off unless the player's totk.ini or the environment says otherwise, and rt_patches_init has
// already applied that at start. This module only adds what a patch set cannot know: whether this game version's build
// carries the set (it is greyed out when it does not), the menu's view of the switch, and the log line for a change.
//
// A cheat file the player installed may hold the same cheat under its own name ("# 2. Inf. Health" for infinite
// health). Two identical switches on one tab is a choice the player cannot make correctly, so while a native switch is
// live the mod's entry of the same effect is hidden from the Cheats tab and its switch is turned off: the native row is
// the one switch for that effect. Without the set (another game version) nothing is hidden and the mod's copy stays.
#include <ctype.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "cfg.h"
#include "cheats.h"
#include "host.h"
#include "native_cheats.h"

typedef struct {
    const char *name;      // the switch as the log names it
    const char *key;       // its setting
    const char *set;       // the patch set whose sites it switches
    const char *where121;  // that set's main offsets on 1.2.1, for the log
    const char *where143;  // its main offsets on 1.4.3, for the log
    const char *mod_match; // a mod cheat of the same effect, as cheat_core() leaves its name; a trailing '*' is a prefix
    int index;             // rt_patch_set(set): -1 when this build has no such set
    int on;
} NativeCheat;

static NativeCheat g_cheats[] = {
    {"infinite arrows", "TOTK_CHEAT_ARROWS", "native_arrows", "main+0x15D66C0", "main+0x1B78CD0", "inf. arrow(s)"},
    {"infinite health", "TOTK_CHEAT_HEALTH", "native_health", "main+0x64C008", "main+0x4407D0", "inf. health"},
    {"infinite durability", "TOTK_CHEAT_DURABILITY", "native_durability",
     "main+0x1B73A14, main+0x835F58 and main+0x836440", "main+0x21ECA9C, main+0x282E58 and main+0x2829F4",
     "inf. equipment durability*"},
    {"infinite stamina", "TOTK_CHEAT_STAMINA", "native_stamina", "main+0x9F1DC4", "main+0x31D398", "inf. stamina"},
    {"infinite Zonai devices", "TOTK_CHEAT_ZONAI", "native_zonai", "main+0x1A6949C", "main+0x20B2A1C",
     "inf. zonai devices"},
    {"infinite food", "TOTK_CHEAT_FOOD", "native_food", "main+0x1A6D2C0 and main+0x1A6D3D0",
     "main+0x20B3ABC and main+0x20B3B98", "inf. food items"},
    {"free shopping", "TOTK_CHEAT_FREE_SHOPPING", "native_shopping", "main+0x1E8B2A0", "main+0x250767C",
     "free shopping"},
    {"infinite battery", "TOTK_CHEAT_BATTERY", "native_battery", "main+0xB96074 and main+0xB960EC",
     "main+0x78251C and main+0x782568", "inf. battery"},
    {"time stop", "TOTK_CHEAT_TIMESTOP", "native_timestop", "main+0xB3920C", "main+0x68C15C", "time stop"},
    {"no fall damage", "TOTK_CHEAT_FALL_DAMAGE", "native_fall_damage", "main+0x9E442C", "main+0x313F20",
     "ignore fall damage*"},
    {"stealth", "TOTK_CHEAT_STEALTH", "native_stealth", "main+0x695E28 and 0x699360",
     "main+0x4C4D14 and 0x4CB9BC", "stealth mode"},
    {"unlimited amiibo", "TOTK_CHEAT_AMIIBO", "native_amiibo", "main+0x194C8EC", "main+0x1F87E4C", "inf. amiibo usage"},
};
enum { NCHEATS = (int)(sizeof g_cheats / sizeof *g_cheats) };
static unsigned seen;   // cfg_version of the last frame this table was read

// The offsets the log names: the build's own table, 1.4.3's when the game is 1.4.3. The row itself is the same switch
// on every version; only the addresses its set replaces move.
static const char *where_of(const NativeCheat *c) { return RT_V143 && c->where143 ? c->where143 : c->where121; }

// ---- the multi-value switches (M5): one setting with a list of values, one patch set per value, none for Off. The
// Cheats tab draws the row as a selector (option_rows.h opt_choice_text); this module switches the set the value names,
// so the variants of one effect cannot be on together.
static const char *const g_damage_values[] = {"0", "2", "4", "10", "30"};
static const char *const g_damage_names[] = {"Off", "2x", "4x", "10x", "30x"};
static const char *const g_damage_sets[] = {NULL, "native_damage_2", "native_damage_4", "native_damage_10",
                                            "native_damage_30"};
static const char *const g_glider_values[] = {"0", "1.5", "2", "3"};
static const char *const g_glider_names[] = {"Off", "1.5x", "2x", "3x"};
static const char *const g_glider_sets[] = {NULL, "native_glider_1_5", "native_glider_2", "native_glider_3"};
static const char *const g_pickup_values[] = {"0", "2", "4", "8"};
static const char *const g_pickup_names[] = {"Off", "2x", "4x", "8x"};
static const char *const g_pickup_sets[] = {NULL, "native_pickup_2", "native_pickup_4", "native_pickup_8"};
static const char *const g_amiibo_drop_values[] = {"0", "1", "2"};
static const char *const g_amiibo_drop_names[] = {"Normal", "Guaranteed", "Fabrics only"};
static const char *const g_amiibo_drop_sets[] = {NULL, "native_amiibo_rare_1", "native_amiibo_rare_2"};

typedef struct {
    const char *name;        // the effect as the log names it
    const char *key;         // its setting; the cfg_meta values list is g_*_values
    const char *const *values;
    const char *const *names;
    const char *const *sets; // one per value; Off has none
    int n;
    const char *where;       // the 1.2.1 offsets every variant's set patches
    const char *mod_match;   // a mod's cheats of the same effect (a trailing '*' is a prefix), NULL for none
    int index[8];            // rt_patch_set of each set; index[0] is not used
    int on;                  // the selected value's index
    const char *where143;    // the 1.4.3 offsets, when its table has the sets
} NativeCheatChoice;

static NativeCheatChoice g_choices[] = {
    {"damage multiplier", "TOTK_CHEAT_DAMAGE", g_damage_values, g_damage_names, g_damage_sets, 5,
     "main+0x9FA138 and 0x9FA174", "damage multiplier*",
     .where143 = "main+0x335C40 and 0x335CA0"},
    {"glider speed", "TOTK_CHEAT_GLIDER", g_glider_values, g_glider_names, g_glider_sets, 4,
     "main+0x1D6EDEC, 0x1D6EDF0 and 0x1D6EE0C", "glider speed*",
     .where143 = "main+0x23F9FA0, 0x23F9FA4 and 0x23F9FC0"},
    {"item pickup multiplier", "TOTK_CHEAT_PICKUP", g_pickup_values, g_pickup_names, g_pickup_sets, 4,
     "main+0x162A408", "item pickup multiplier*",
     .where143 = "main+0x209E6FC"},
    {.name = "amiibo rare drops", .key = "TOTK_CHEAT_AMIIBO_DROPS", .values = g_amiibo_drop_values,
     .names = g_amiibo_drop_names, .sets = g_amiibo_drop_sets, .n = 3,
     .where = "main+0x194DA64, 0x194E17C and 0x1950B60", .where143 = "main+0x1F88F14, 0x1F898B4 and 0x1F8B954"},
};
enum { NCHOICES = (int)(sizeof g_choices / sizeof *g_choices) };

static const char *choice_where(const NativeCheatChoice *c) { return RT_V143 && c->where143 ? c->where143 : c->where; }

static int choice_index(const NativeCheatChoice *c, const char *v) {
    for (int i = 0; i < c->n; i++)
        if (!strcmp(v, c->values[i])) return i;
    return 0;
}

static void choice_switch_to(NativeCheatChoice *c, int idx, int loud) {
    if (idx < 0 || idx >= c->n || idx == c->on) return;
    for (int j = 1; j < c->n; j++)
        if (c->index[j] >= 0) rt_patch_switch(c->index[j], j == idx);
    c->on = idx;
    if (loud) {
        if (idx == 0)
            rt_log("native cheats: %s off (the game's own code at %s runs again)", c->name, choice_where(c));
        else
            rt_log("native cheats: %s %s on (patch set %s replaces the game's code at %s)", c->name, c->names[idx],
                   c->sets[idx], choice_where(c));
    }
}

static int choice_live(const NativeCheatChoice *c) {
    for (int j = 1; j < c->n; j++)
        if (c->index[j] < 0) return 0;
    return 1;
}

// The cheat file's name without its decoration, lower case: "♯ 2. Inf. Health" is "inf. health", "22a. Character Speed
// (Hold B)" is "character speed (hold b)". The numero sign (U+2116, which the menu font lacks) and the cheat's number
// and letter are skipped, so a file that renumbers its cheats still matches.
static void cheat_core(const char *name, char *out, size_t cap) {
    const unsigned char *p = (const unsigned char *)name;
    while (*p && !isalnum(*p)) p++;   // the numero sign's UTF-8 bytes, '#', spaces
    int numbered = isdigit(*p) != 0;
    while (isdigit(*p)) p++;
    if (numbered && *p >= 'a' && *p <= 'h') p++;   // 22a, #31b
    while (*p == '.' || *p == ' ' || *p == '\t') p++;
    size_t n = 0;
    int space = 0;
    for (; *p && n + 1 < cap; p++) {
        unsigned char c = *p;
        if (c == ' ' || c == '\t') {
            space = n > 0;
            continue;
        }
        if (space) out[n++] = ' ', space = 0;
        out[n++] = (char)(c < 0x80 ? tolower(c) : c);
    }
    out[n] = 0;
}

static int name_matches(const char *core, const char *want) {
    if (!want) return 0;
    size_t n = strlen(want);
    if (n && want[n - 1] == '*') return strncmp(core, want, n - 1) == 0;
    return strcmp(core, want) == 0;
}

// 1 when a live native switch is the same effect as this cheat of a mod's file.
int native_cheats_hides(const char *name) {
    char core[96];
    cheat_core(name, core, sizeof core);
    for (int i = 0; i < NCHEATS; i++)
        if (g_cheats[i].index >= 0 && name_matches(core, g_cheats[i].mod_match)) return 1;
    for (int i = 0; i < NCHOICES; i++)
        if (g_choices[i].on > 0 && name_matches(core, g_choices[i].mod_match)) return 1;
    return 0;
}

static void log_switch(const NativeCheat *c, int on) {
    if (on && c->index < 0)
        rt_log("native cheats: %s on, but this build has no %s set (the game version has no such sites): nothing happens",
               c->name, c->set);
    else if (on)
        rt_log("native cheats: %s on (patch set %s replaces the game's code at %s)", c->name, c->set, where_of(c));
    else
        rt_log("native cheats: %s off (the game's own code at %s runs again)", c->name, where_of(c));
}

void native_cheats_init(void) {
    int live = 0;
    for (int i = 0; i < NCHEATS; i++) {
        NativeCheat *c = &g_cheats[i];
        c->index = rt_patch_set(c->set);
        c->on = c->index >= 0 && rt_patch_enabled(c->index);
        live += c->index >= 0;
        if (c->index < 0)
            rt_log("native cheats: %s: this build has no %s set (the game version has no sites for it): the switch stays off",
                   c->name, c->set);
    }
    int choice_live_n = 0;
    for (int i = 0; i < NCHOICES; i++) {
        NativeCheatChoice *c = &g_choices[i];
        for (int j = 1; j < c->n; j++) c->index[j] = c->sets[j] ? rt_patch_set(c->sets[j]) : -1;
        c->index[0] = -1;
        c->on = -1;
        if (!choice_live(c))
            rt_log("native cheats: %s: this build has no full set of variant sets: the selector stays off", c->name);
        else
            choice_live_n++;
        choice_switch_to(c, choice_index(c, cfg_value(c->key)), 0);   // the boot setting, silently
    }
    seen = cfg_version();
    rt_log("native cheats: %d switches, %d in this build", NCHEATS + NCHOICES, live + choice_live_n);
    // A switch that is on at boot is applied without the on/off line a toggle writes, so name the ones that are already
    // on: without this, a session's log cannot say which cheats were active (it burned a reviewer once - the switch was
    // set in totk.ini, the log was silent, and it read as "never tested").
    {
        char on[320];
        size_t at = 0;
        int any = 0;
        for (int i = 0; i < NCHEATS; i++) {
            if (!g_cheats[i].on) continue;
            int w = snprintf(on + at, sizeof on - at, "%s%s", any ? ", " : "", g_cheats[i].name);
            if (w > 0) at += (size_t)w;
            any++;
        }
        for (int i = 0; i < NCHOICES; i++) {
            if (g_choices[i].on <= 0) continue;
            int w = snprintf(on + at, sizeof on - at, "%s%s %s", any ? ", " : "", g_choices[i].name,
                             g_choices[i].names[g_choices[i].on]);
            if (w > 0) at += (size_t)w;
            any++;
        }
        if (any)
            rt_log("native cheats: on at boot: %s", at < sizeof on ? on : "(list truncated)");
        else
            rt_log("native cheats: all switches are off at boot");
    }
    // The mod cheats that duplicate a live native switch: off, so one effect has one switch, and the Cheats tab hides
    // their rows (ui/cheats_tab.cpp). cheats_init has already read their settings, so this is where the duplicate's
    // switch is taken back.
    int hidden = 0;
    for (int k = 0; k < cheats_count(); k++) {
        const CheatInfo *ci = cheats_info(k);
        if (!ci || ci->kind == CHEAT_HEADING || !native_cheats_hides(ci->name)) continue;
        hidden++;
        if (cheats_on(k)) cheats_set(k, 0);
        rt_log("native cheats: a mod's cheat of the same effect is hidden on the Cheats tab: %s/%s", ci->mod, ci->name);
    }
    if (hidden)
        rt_log("native cheats: %d duplicate mod cheats hidden; the native rows above are the switches for those effects",
               hidden);
}

int native_cheats_count(void) { return NCHEATS; }

int native_cheats_choice_count(void) { return NCHOICES; }

const char *native_cheats_choice_key(int i) { return i >= 0 && i < NCHOICES ? g_choices[i].key : NULL; }

const char *native_cheats_choice_name(int i) { return i >= 0 && i < NCHOICES ? g_choices[i].name : NULL; }

const char *native_cheats_choice_where(int i) { return i >= 0 && i < NCHOICES ? choice_where(&g_choices[i]) : NULL; }

int native_cheats_choice_n(int i) { return i >= 0 && i < NCHOICES ? g_choices[i].n : 0; }

const char *native_cheats_choice_value(int i, int j) {
    return i >= 0 && i < NCHOICES && j >= 0 && j < g_choices[i].n ? g_choices[i].values[j] : NULL;
}

const char *native_cheats_choice_label(int i, int j) {
    return i >= 0 && i < NCHOICES && j >= 0 && j < g_choices[i].n ? g_choices[i].names[j] : NULL;
}

int native_cheats_choice_live(int i) { return i >= 0 && i < NCHOICES && choice_live(&g_choices[i]); }

int native_cheats_choice_selected(int i) { return i >= 0 && i < NCHOICES ? g_choices[i].on : 0; }

const char *native_cheats_key(int i) { return i >= 0 && i < NCHEATS ? g_cheats[i].key : NULL; }

const char *native_cheats_where(int i) { return i >= 0 && i < NCHEATS ? where_of(&g_cheats[i]) : NULL; }

int native_cheats_on(int i) { return i >= 0 && i < NCHEATS && g_cheats[i].on; }

int native_cheats_live(int i) { return i >= 0 && i < NCHEATS && g_cheats[i].index >= 0; }

// The one place the switch and the set are moved: the menu and the frame poll both come here.
static void switch_to(NativeCheat *c, int on) {
    if (__atomic_load_n(&c->on, __ATOMIC_RELAXED) == !!on) return;
    __atomic_store_n(&c->on, !!on, __ATOMIC_RELAXED);
    if (c->index >= 0) rt_patch_switch(c->index, on);   // the site reads this byte; no memory write, no restart
    log_switch(c, on);
}

void native_cheats_set(int i, int on) {
    if (i < 0 || i >= NCHEATS) return;
    NativeCheat *c = &g_cheats[i];
    switch_to(c, on);
    cfg_set(c->key, on ? "1" : "0");   // the menu saves totk.ini; a scripted run keeps it in memory
}

// A setting changed outside the menu: the frame poll reads the table again when its version moves.
void native_cheats_frame(void) {
    unsigned version = cfg_version();
    if (version == seen) return;
    seen = version;
    for (int i = 0; i < NCHEATS; i++) {
        NativeCheat *c = &g_cheats[i];
        switch_to(c, cfg_bool(c->key));
    }
    for (int i = 0; i < NCHOICES; i++) {
        NativeCheatChoice *c = &g_choices[i];
        choice_switch_to(c, choice_index(c, cfg_value(c->key)), 1);
    }
}
