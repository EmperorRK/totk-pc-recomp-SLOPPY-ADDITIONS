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
};
enum { NCHEATS = (int)(sizeof g_cheats / sizeof *g_cheats) };
static unsigned seen;   // cfg_version of the last frame this table was read

// The offsets the log names: the build's own table, 1.4.3's when the game is 1.4.3. The row itself is the same switch
// on every version; only the addresses its set replaces move.
static const char *where_of(const NativeCheat *c) { return RT_V143 && c->where143 ? c->where143 : c->where121; }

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
    seen = cfg_version();
    rt_log("native cheats: %d switches, %d in this build", NCHEATS, live);
    // A switch that is on at boot is applied without the on/off line a toggle writes, so name the ones that are already
    // on: without this, a session's log cannot say which cheats were active (it burned a reviewer once - the switch was
    // set in totk.ini, the log was silent, and it read as "never tested").
    {
        char on[256];
        size_t at = 0;
        int any = 0;
        for (int i = 0; i < NCHEATS; i++) {
            if (!g_cheats[i].on) continue;
            int w = snprintf(on + at, sizeof on - at, "%s%s", any ? ", " : "", g_cheats[i].name);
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
}
