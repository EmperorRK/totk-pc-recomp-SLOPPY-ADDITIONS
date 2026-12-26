// Quick load's work (quicksave.c has the keys). The game loads a save only from its own menus, the slot a menu names; nothing
// in play asks for one. So this works the menus as a player with a controller would: Plus, R to the System tab, Load, the
// first save of the list, the first button of the question. The window keeps its last picture meanwhile (gfx_present_hold),
// with the line "Loading the quick save" on it, until the game's loading fade is there.
//
// Before the last press the game's reads of any slot's files are led to the quick save's (fs_save_read_from), so it is
// loaded whichever save the list had first, and no slot is written for it. That ends when the load is over, or as soon as a
// menu opens: a list of saves has to show the slots as they are.
//
// The way through the menus is a list of steps (way). Each looks at the screen that has the game's focus box and answers
// whether to wait, to go on or that it cannot be done; the clock, the presses and the way out (B until no menu is left) are
// the same for all.
#include "quicksave.h"

#include <stdio.h>
#include <string.h>

#include "fs.h"
#include "gfx.h"
#include "input.h"
#include "input_map.h"
#include "platform/platform.h"
#include "ui/menu.h"
#include "ui_text.h"

#define PRESS_MS 100          // long enough for every pad read of the game to see it
#define REST_MS 120           // no button after a press, before the next look
#define SETTLE_MS 200         // a screen plays its opening once it has the focus box, and takes no press before
#define SETTLE_TAB_MS 100     // the same for the next tab of the pause menu
#define LINE_MS 150           // for our line to be in the picture that is kept
#define STEP_MS 3000          // what a step waits for its screen
#define MENUS_MS 12000        // all menus together
#define FADE_MS 10000         // from the last press to the loading fade
#define BACK_MS 500           // the HUD is back this long: the load is over
#define READING_MS 120000     // the slot reads are the save's again after this, whatever happened
#define TABS 12               // presses of R; on the last tab, System, it does nothing more
#define WAYS_OUT 10           // presses of B

typedef enum { WAIT, NEXT, AGAIN, FAILED } Answer;   // AGAIN: something was done, the step's clock starts anew

typedef struct Step {
    Answer (*look)(const struct Step *s, uint64_t now);
    int limit;
    // for choose: the screen the button is on, NULL any; the one that may still have the focus box until then; the button;
    // what is said when the screen does not come, the button is missing, it is grey or the focus box does not go there
    const char *screen, *from;
    uint64_t (*button)(int *usable);
    const char *no_screen, *no_button, *grey, *no_focus;
    int loads;   // its press starts the load
} Step;

static struct {
    int step;                // of way, OUT or OFF; atomic, quicksave.c asks from any thread
    int tries;
    uint64_t begun, step_at;
    uint64_t press;          // the button, and above it the time the press ends; one word, as any thread reads it
    uint64_t rest_until;
    char screen[48];         // which has the focus box, "" none, and since when
    uint64_t screen_since;
    const char *why;         // what a FAILED or a step out of time says
    uint64_t reading, hud_since;   // the slot reads are redirected since; the HUD is back since; 0 not
} run = {.step = -1};
enum { OFF = -1, OUT = -2 };

// ---- presses
#define PRESS_SHIFT 6
uint64_t quickload_held(uint64_t now) {
    uint64_t p = __atomic_load_n(&run.press, __ATOMIC_RELAXED);
    return now < p >> PRESS_SHIFT ? 1ull << (p & ((1u << PRESS_SHIFT) - 1)) : 0;
}

static void press(int button, uint64_t now, int rest) {
    __atomic_store_n(&run.press, (now + PRESS_MS) << PRESS_SHIFT | (unsigned)button, __ATOMIC_RELAXED);
    run.rest_until = now + PRESS_MS + rest;
}

// ---- which step
static int step(void) { return __atomic_load_n(&run.step, __ATOMIC_ACQUIRE); }
int quickload_running(void) { return step() != OFF; }

static void go(int to, uint64_t now) {
    run.tries = 0, run.step_at = now;
    __atomic_store_n(&run.step, to, __ATOMIC_RELEASE);
}

static void finish(uint64_t now) {
    gfx_present_hold(0);
    go(OFF, now);
}

// ---- the slot reads
int quickload_reading(void) { return __atomic_load_n(&run.reading, __ATOMIC_RELAXED) != 0; }

static void reading_set(uint64_t since) {
    run.hud_since = 0;
    __atomic_store_n(&run.reading, since, __ATOMIC_RELAXED);
}

static void reading_end(const char *why) {
    fs_save_read_from(NULL);
    reading_set(0);
    rt_log("quickload: slot reads go to the save again (%s, %d files read from the quick save)", why,
           fs_save_read_from_hits());
}

void quickload_watch(uint64_t now) {
    static const char *const screens[] = {"LoadingFade_00", "PlayerStatus_00"};
    enum { ONLY_HUD = 2 };
    char name[48];
    uint64_t node;
    if (menu_ui_focus(name, sizeof name, &node)) {
        reading_end("a menu opened");
    } else if (now - run.reading > READING_MS) {
        reading_end("the load did not end in time");
    } else if (!fs_save_read_from_hits() || menu_ui_open_mask(screens, 2) != ONLY_HUD) {
        run.hud_since = 0;
    } else if (!run.hud_since) {
        run.hud_since = now;
    } else if (now - run.hud_since >= BACK_MS) {
        reading_end("the load is over");
    }
}

// ---- the steps
static int focus_on(const char *screen) { return !strcmp(run.screen, screen); }
static int focus_for(uint64_t now, int ms) { return run.screen[0] && now - run.screen_since >= (uint64_t)ms; }
static Answer failed(const char *why) { run.why = why; return FAILED; }
static Answer wait_or(const char *why) { run.why = why; return WAIT; }

static uint64_t load_button(int *usable) { return menu_ui_button("PaCommonBtnThin_00", "Pa_Button_01", usable); }
static uint64_t yes_button(int *usable) { return *usable = 1, menu_ui_button("PaCommonBtnThin_00", "Pa_CheckButton_00", NULL); }
static uint64_t first_save(int *usable) { return *usable = 1, menu_ui_first_save(); }

static Answer keep_picture(const Step *s, uint64_t now) {
    (void)s;
    if (now - run.step_at < LINE_MS) return WAIT;
    gfx_present_hold(1);
    press(B_PLUS, now, REST_MS);
    return NEXT;
}

static Answer pause_menu(const Step *s, uint64_t now) {
    if (run.screen[0] && !focus_on(s->screen)) return failed("another menu opened");
    return focus_for(now, SETTLE_MS) ? NEXT : wait_or("the pause menu did not open");
}

// The Load button is on the System tab alone
static Answer system_tab(const Step *s, uint64_t now) {
    int usable;
    if (run.screen[0] && !focus_on(s->screen)) return failed("another menu opened");
    if (!focus_for(now, SETTLE_TAB_MS)) return wait_or("the pause menu lost the focus");
    if (load_button(&usable)) return NEXT;
    if (run.tries++ == TABS) return failed("the System tab was not found");
    press(B_R, now, REST_MS);
    return AGAIN;
}

static Answer choose(const Step *s, uint64_t now) {
    if (s->screen && !(focus_on(s->screen) && focus_for(now, SETTLE_MS)))
        return focus_for(now, SETTLE_MS) && !focus_on(s->from) ? failed("another menu opened") : wait_or(s->no_screen);
    int usable = 0;
    uint64_t button = s->button(&usable);
    if (!button) return failed(s->no_button);
    if (!usable) return failed(s->grey);
    if (!menu_ui_focus_to(button)) return wait_or(s->no_focus);
    if (s->loads) {
        char slot[1200];
        quicksave_path(slot, sizeof slot, "slot");
        fs_save_read_from(slot);
        reading_set(now);
    }
    press(B_A, now, REST_MS);
    return NEXT;
}

static Answer loading_fade(const Step *s, uint64_t now) {
    if (menu_ui_open("LoadingFade_00")) {
        rt_log("quickload: loading the quick save (%.1f s)", (now - run.begun) / 1000.0);
        return NEXT;
    }
    if (focus_for(now, SETTLE_MS) && !focus_on(s->from)) return failed("another menu opened instead of loading");
    return wait_or("the load did not start");
}

static const Step way[] = {
    {keep_picture, STEP_MS},
    {pause_menu, STEP_MS, "Pouch_00"},
    {system_tab, STEP_MS, "Pouch_00"},
    {choose, STEP_MS, NULL, NULL, load_button, NULL, "the System tab closed", "the game does not allow loading now",
     "the focus did not move to Load"},
    {choose, STEP_MS, "SystemLoadList_00", "Pouch_00", first_save, "the list of saves did not open", "the list holds no save",
     NULL, "the focus did not move to the save"},
    {choose, STEP_MS, "SystemSaveLoad_00", "SystemLoadList_00", yes_button, "the game did not ask to confirm",
     "the confirmation has no first button", NULL, "the focus did not move to the confirmation", 1},
    {loading_fade, FADE_MS, NULL, "SystemSaveLoad_00"},
};
enum { STEPS = sizeof way / sizeof *way };

// ---- the way
void quickload_start(uint64_t now) {
    char slot[1200];
    quicksave_path(slot, sizeof slot, "slot");
    if (fs_save_recover_slot(slot)) {   // the copy an interrupted quick save set aside
        quicksave_tell(UI_QS_LOAD_FAILED, "quickload", "the previous quick save could not be recovered");
        return;
    }
    if (plat_fs_kind(slot) != PLAT_FS_DIR) { quicksave_tell(UI_QS_NONE, "quickload", "there is no quick save"); return; }
    const char *why = quicksave_blocked();
    if (why) { quicksave_tell(UI_QS_NOT_NOW, "quickload: not now", why); return; }
    if (run.reading) reading_end("the next quick load starts");
    rt_log("quickload: through the game's load menu, under the held picture");
    menu_toast(UI_QS_LOADING, 4000);
    run.begun = now, run.screen[0] = 0;
    go(0, now);
}

static void give_up(uint64_t now) {
    rt_log("quickload: %s; leaving the menus", run.why);
    fs_save_read_from(NULL);
    reading_set(0);
    menu_toast(UI_QS_LOAD_FAILED, 2500);
    go(OUT, now);
}

static void way_out(uint64_t now) {
    if (run.screen[0] && run.tries++ < WAYS_OUT) { press(B_B, now, 2 * REST_MS); return; }
    if (run.screen[0]) rt_log("quickload: a menu stays open after %d presses of B", WAYS_OUT);
    finish(now);
}

static void look_at_focus(uint64_t now) {
    char name[sizeof run.screen];
    uint64_t node;
    if (!menu_ui_focus(name, sizeof name, &node)) name[0] = 0;
    if (!strcmp(name, run.screen)) return;
    memcpy(run.screen, name, sizeof name);
    run.screen_since = now;
}

void quickload_step(uint64_t now) {
    if (now < run.rest_until) return;   // a button is held or was just let go
    look_at_focus(now);
    int at = step();
    if (at == OUT) { way_out(now); return; }
    const Step *s = &way[at];
    if (at < STEPS - 1 && now - run.begun > MENUS_MS) {
        run.why = "took too long";
        give_up(now);
        return;
    }
    Answer a = s->look(s, now);
    if (a == WAIT && now - run.step_at > (uint64_t)s->limit) a = FAILED;
    if (a == FAILED) give_up(now);
    else if (a == AGAIN) run.step_at = now;
    else if (a == NEXT && at + 1 < STEPS) go(at + 1, now);
    else if (a == NEXT) finish(now);
}
