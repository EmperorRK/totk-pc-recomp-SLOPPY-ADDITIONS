// Quick save and quick load (TOTK_QUICKSAVE, live, default 0; game 1.4.3 only): one key saves at once, another loads that
// save. TOTK_QUICKSAVE_KEY and TOTK_QUICKLOAD_KEY (live) name the keys as input_map.c does, or none; F6 and F7 by default,
// as in Half-Life. Keyboard and mouse only. The script lines QUICKSAVE and QUICKLOAD (input_script.c) do what the keys do.
//
// A press only leaves a request here. The game's own threads pick it up when they read the pad: quicksave_guest starts the
// save (quicksave_save.c) and quicksave_poll the load (quickload.c). A trace of 1.4.3 saw six threads read the pad, some at
// the same moment, so one at a time works on a request (turn); the others go on, and while a load runs they get the buttons
// it holds, so that all of the game sees the same pad.
#include "quicksave.h"

#include <stdio.h>
#include <strings.h>

#include "cfg.h"
#include "coop_core.h"
#include "input.h"
#include "input_map.h"
#include "platform/platform.h"
#include "true_pause.h"
#include "ui/menu.h"

enum { SAVE, LOAD, NOTHING };
static int wanted = NOTHING;            // the request: the first one stays until a game thread took it
static PlatMutex turn = PLAT_MUTEX_INIT;

static struct { const char *var, *ini; int key, down; } keys[] = {
    [SAVE] = {"TOTK_QUICKSAVE_KEY", "quicksave_key", KEY_F6, 0},
    [LOAD] = {"TOTK_QUICKLOAD_KEY", "quickload_key", KEY_F7, 0},
};

// ---- settings
static int key_named(const char *name) {
    for (int k = KEY_NONE + 1; k < KEY_COUNT; k++) {
        const char *n = input_key_name(k);
        if (n && !strcasecmp(n, name)) return k;
    }
    return KEY_NONE;
}

static const char *key_label(int k) { return k == KEY_NONE ? "no key" : input_key_name(k); }

static int key_from_setting(int which) {
    const char *name = cfg_value(keys[which].var);
    int k = key_named(name);
    if (k != KEY_NONE || !strcasecmp(name, "none")) return k;
    const char *usual = cfg_meta(keys[which].var)->def;
    rt_log("quicksave: %s: unknown key '%s', %s is used", keys[which].ini, name, usual);
    return key_named(usual);
}

static void read_keys(int first) {
    int now[] = {key_from_setting(SAVE), key_from_setting(LOAD)};
    if (now[LOAD] != KEY_NONE && now[LOAD] == now[SAVE]) {
        rt_log("quicksave: quickload_key is the quick save key %s: it saves, no key loads", key_label(now[SAVE]));
        now[LOAD] = KEY_NONE;
    }
    if (first || now[SAVE] != keys[SAVE].key || now[LOAD] != keys[LOAD].key)
        rt_log("quicksave: %s saves, %s loads", key_label(now[SAVE]), key_label(now[LOAD]));
    keys[SAVE].key = now[SAVE], keys[LOAD].key = now[LOAD];
}

// Read again only after a change of the settings, by the one thread that sees the change first. The keys are looked at only
// while the switch is on, so nothing about them is logged for a player who does not use it.
int quicksave_on(void) {
    static unsigned read_at = ~0u;
    static int on, refused;
    unsigned version = cfg_version(), before = __atomic_exchange_n(&read_at, version, __ATOMIC_ACQ_REL);
    if (before == version) return __atomic_load_n(&on, __ATOMIC_RELAXED);
    int want = coop_quicksave_want(cfg_bool("TOTK_QUICKSAVE"));   // coop_limits.c: never in an online session
    if (want && !RT_V143) {   // the addresses of quicksave_save.c and the menus of quickload.c are 1.4.3's
        if (!refused) rt_log("quicksave: game 1.4.3 only; quick save and quick load stay off");
        refused = 1, want = 0;
    }
    if (want) read_keys(!on);
    __atomic_store_n(&on, want, __ATOMIC_RELAXED);
    return want;
}

// ---- requests
static int is_wanted(int what) { return __atomic_load_n(&wanted, __ATOMIC_RELAXED) == what; }

static int swap_wanted(int from, int to) {
    return __atomic_compare_exchange_n(&wanted, &from, to, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
}

static int take(int what) { return swap_wanted(what, NOTHING); }

void quicksave_request(int load) {
    if (!quicksave_on()) return;
    true_pause_end();   // the paused game reads no pad: it could neither save nor load
    swap_wanted(NOTHING, load ? LOAD : SAVE);
}

void quicksave_keys(uint8_t *down, int act) {
    int pressed[2];
    for (int i = SAVE; i <= LOAD; i++) {
        int held = keys[i].key != KEY_NONE && down[keys[i].key];
        pressed[i] = held && !keys[i].down;
        keys[i].down = held;
    }
    for (int i = SAVE; i <= LOAD; i++) {
        if (act && pressed[i]) quicksave_request(i == LOAD);
        down[keys[i].key] = 0;   // no binding sees it; KEY_NONE's place stands for no key
    }
}

// ---- for both halves
const char *quicksave_blocked(void) {
    // In the order a player would name them. The HUD comes last: all of the others hide it too
    static const char *const screens[] = {"LoadingFade_00", "EventFade_00", "MessageDialog_00", "PlayerStatus_00"};
    enum { FADES = 1 | 2, DIALOGUE = 4, HUD = 8 };
    char name[48];
    uint64_t node;
    if (frame_step_world_us() < 0) return "no save is loaded";
    if (menu_ui_focus(name, sizeof name, &node)) return "a menu is open";
    unsigned open = menu_ui_open_mask(screens, 4);
    return open & FADES ? "the game is loading" : open & DIALOGUE ? "a dialogue box is open"
         : open & HUD ? NULL : "the HUD is hidden (a cutscene or an event)";
}

void quicksave_tell(int text, const char *what, const char *why) {
    rt_log("%s: %s", what, why);
    menu_toast(text, 2500);
}

void quicksave_path(char *out, size_t cap, const char *leaf) {
    snprintf(out, cap, "%s/quicksave/%s", rt_config()->profile, leaf);
}

// ---- the game's pad reads. A request made while its own kind is at work is dropped, not kept for later
void quicksave_guest(Cpu *c) {
    if ((!quicksave_save_busy() && !is_wanted(SAVE)) || !plat_mutex_trylock(&turn)) return;
    int asked = take(SAVE);
    if (quicksave_save_busy()) quicksave_save_step();
    else if (asked && quicksave_on() && !quickload_running()) quicksave_save_start(c);
    plat_mutex_unlock(&turn);
}

int quicksave_busy(void) { return quickload_running(); }

int quicksave_poll(uint64_t *buttons, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry) {
    if (!quickload_running() && !quickload_reading() && !is_wanted(LOAD)) return 0;
    uint64_t now = plat_now_ms();
    int running;
    if (plat_mutex_trylock(&turn)) {
        if (!quickload_running() && quickload_reading()) quickload_watch(now);
        if (take(LOAD) && !quickload_running() && quicksave_on()) quickload_start(now);
        running = quickload_running();
        if (running) quickload_step(now);
        plat_mutex_unlock(&turn);
    } else {
        running = quickload_running();
    }
    if (!running) return 0;
    *buttons = quickload_held(now);
    *lx = *ly = *rx = *ry = 0;
    return 1;
}
