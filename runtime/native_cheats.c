// Native cheats (native_cheats.h): the port's own switches. Each is one code patch set from the game version's patch
// table (recomp/patches-v121.txt): the set replaces the instruction at a fixed main offset while it is on, so a switch
// is one byte the generated C reads at the site, and switching takes effect at the next execution of the site.
// docs/cheats-native.md classifies the cheat file these come from and names every offset.
//
// The settings are ordinary cfg keys (TOTK_CHEAT_<NAME>; cheat_<name> under [cheats] in totk.ini) with a metas row of
// "0", so a switch is off unless the player's totk.ini or the environment says otherwise, and rt_patches_init has
// already applied that at start. This module only adds what a patch set cannot know: whether this game version's build
// carries the set (it is greyed out when it does not), the menu's view of the switch, and the log line for a change.
#include <stdint.h>
#include <stddef.h>

#include "cfg.h"
#include "host.h"
#include "native_cheats.h"

typedef struct {
    const char *name;   // the switch as the log names it
    const char *key;    // its setting
    const char *set;    // the patch set whose sites it switches
    const char *where;  // that set's main offsets, for the description and the log
    int index;          // rt_patch_set(set): -1 when this build has no such set
    int on;
} NativeCheat;

static NativeCheat g_cheats[] = {
    {"infinite arrows", "TOTK_CHEAT_ARROWS", "native_arrows", "main+0x15D66C0"},
    {"infinite health", "TOTK_CHEAT_HEALTH", "native_health", "main+0x64C008"},
    {"infinite durability", "TOTK_CHEAT_DURABILITY", "native_durability",
     "main+0x1B73A14, main+0x835F58 and main+0x836440"},
    {"infinite stamina", "TOTK_CHEAT_STAMINA", "native_stamina", "main+0x9F1DC4"},
};
enum { NCHEATS = (int)(sizeof g_cheats / sizeof *g_cheats) };
static unsigned seen;   // cfg_version of the last frame this table was read

static void log_switch(const NativeCheat *c, int on) {
    if (on && c->index < 0)
        rt_log("native cheats: %s on, but this build has no %s set (the game version has no such sites): nothing happens",
               c->name, c->set);
    else if (on)
        rt_log("native cheats: %s on (patch set %s replaces the game's code at %s)", c->name, c->set, c->where);
    else
        rt_log("native cheats: %s off (the game's own code at %s runs again)", c->name, c->where);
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
    rt_log("native cheats: %d switches, %d in this build; a switch replaces the game's instruction at its site "
           "(docs/cheats-native.md)", NCHEATS, live);
}

int native_cheats_count(void) { return NCHEATS; }

const char *native_cheats_key(int i) { return i >= 0 && i < NCHEATS ? g_cheats[i].key : NULL; }

const char *native_cheats_where(int i) { return i >= 0 && i < NCHEATS ? g_cheats[i].where : NULL; }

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
