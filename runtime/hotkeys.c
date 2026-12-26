// The port's own hotkeys (hotkeys.h). A new one is a row in the table below and two settings in cfg.c.
#include "hotkeys.h"

#include <string.h>

#include "anim_player.h"
#include "armor_sets.h"
#include "cfg.h"
#include "coop_chat.h"
#include "first_person.h"
#include "freecam_input.h"
#include "host.h"
#include "input.h"
#include "ragdoll.h"
#include "screenshot.h"
#include "spawner.h"
#include "true_pause.h"
#include "zgw_play.h"

void vk_color_bypass_toggle(void);   // vk_color_grade.c
void fx_bypass_toggle(void);         // fx_bypass.c

uint32_t input_pad_combo(const char *env, const char *s) {
    uint32_t combo = 0;
    for (const char *at = s + strspn(s, "+ "); *at; at += strspn(at, "+ ")) {
        size_t length = strcspn(at, "+ ");
        char name[32];
        snprintf(name, sizeof name, "%.*s", (int)length, at);
        at += length;
        int home = !strcasecmp(name, "home") || !strcasecmp(name, "guide");
        int place = home ? PAD_GUIDE : input_pad_id(name);
        if (place == PAD_NONE) {
            rt_log("input: %s=%s: %s is not a gamepad button (south east west north lstick rstick "
                   "l r zl zr start back guide dpad_*, paddles, touchpad, capture)", env, s, name);
            return 0;
        }
        combo |= 1u << place;
    }
    return combo;
}

// The setting's value now, by `read`, which gets the text when there is one
static uint32_t setting(HotSetting *s, uint32_t (*read)(const char *name, const char *text)) {
    uint32_t version = (uint32_t)cfg_version() + 1;   // known 0: never read
    if (__atomic_load_n(&s->known, __ATOMIC_ACQUIRE) != version) {
        const char *text = s->name ? cfg_value(s->name) : NULL;
        uint32_t value = text && *text && strcasecmp(text, "none") ? read(s->name, text) : 0;
        __atomic_store_n(&s->value, value, __ATOMIC_RELAXED);
        __atomic_store_n(&s->known, version, __ATOMIC_RELEASE);   // after the value: the window's thread asks as well
    }
    return __atomic_load_n(&s->value, __ATOMIC_RELAXED);
}

static uint32_t read_key(const char *name, const char *text) {
    int key = input_key_id(text);
    if (key == KEY_NONE) rt_log("input: %s=%s is not a key name (docs/controls.md)", name, text);
    return (uint32_t)key;
}

int key_setting(HotSetting *s) { return (int)setting(s, read_key); }
uint32_t combo_setting(HotSetting *s) { return setting(s, input_pad_combo); }

uint64_t combo_buttons(uint32_t combo, int layout) {
    uint8_t places[PAD_COUNT];
    for (int p = 0; p < PAD_COUNT; p++) places[p] = combo >> p & 1;
    return input_map_pad_buttons(places, layout);
}

uint32_t combo_held(const HotInput *in, uint32_t combo) {
    uint32_t held = 0;
    for (uint32_t left = combo; left; left &= left - 1) {
        uint32_t place = left & -left;
        // Home stands for no button, so the script never holds it
        if (in->pad[__builtin_ctz(left)] || (in->scripted && in->scripted & combo_buttons(place, in->layout))) held |= place;
    }
    return held;
}

static void outfit_next(void) { armor_sets_hotkey(0); }
static void outfit_back(void) { armor_sets_hotkey(1); }
static void spawn_again(void) {
    if (!spawner_again()) rt_log("input: spawn again: nothing was spawned yet");
}

// Two hotkeys with the same key: the first row has it.
enum { HIDES = 1, OUTFIT = 2, CHAT = 4, PAUSE = 8, PICTURE = 16 };
typedef struct {
    HotSetting key, combo;
    uint8_t stage, is;
    void (*act)(void);
    // is it held: the key, as taken from the keyboard; and with nothing in the way the key and the whole combination
    uint8_t key_down, key_held, whole;
    uint8_t hiding;   // the combination was whole and is not all up yet
} Hotkey;
#define KEYS(name) {"TOTK_" name "_KEY", 0, 0}, {"TOTK_" name "_PAD", 0, 0}
#define NO_SETTING {NULL, 0, 0}
#define STATE 0, 0, 0, 0
static Hotkey table[] = {
    {KEYS("SCREENSHOT"),     HOT_VIEW,   PICTURE, screenshot_request, STATE},
    {KEYS("COLOR_BYPASS"),   HOT_VIEW,   0,       vk_color_bypass_toggle, STATE},
    {KEYS("EFFECTS_BYPASS"), HOT_PLAY,   0,       fx_bypass_toggle, STATE},
    {KEYS("HUD_TOGGLE"),     HOT_VIEW,   0,       freecam_hud_toggle, STATE},
    {KEYS("FIRST_PERSON"),   HOT_PLAY,   HIDES,   first_person_toggle, STATE},
    {KEYS("RAGDOLL"),        HOT_PLAY,   HIDES,   ragdoll_request, STATE},
    {KEYS("ANIM"),           HOT_PLAY,   HIDES,   anim_hotkey, STATE},
    {KEYS("ZGW_POSE"),       HOT_PLAY,   HIDES,   zgw_pose_next, STATE},
    // The online chat's, in the order of CHAT_KEY_*. They are ordinary keys and buttons while nobody is there to talk to.
    // Typing has no combination and the list of ready-made messages, which stands in for it, no key.
    {{"TOTK_COOP_CHAT_KEY", 0, 0}, NO_SETTING, HOT_PLAY, HIDES | CHAT, NULL, STATE},
    {KEYS("COOP_LOCAL"),     HOT_PLAY,   HIDES | CHAT, NULL, STATE},
    {KEYS("COOP_PRIVATE"),   HOT_PLAY,   HIDES | CHAT, NULL, STATE},
    {KEYS("COOP_TEAM"),      HOT_PLAY,   HIDES | CHAT, NULL, STATE},
    {NO_SETTING, {"TOTK_COOP_QUICK_PAD", 0, 0}, HOT_PLAY, HIDES | CHAT, NULL, STATE},
    {KEYS("HOOD"),           HOT_PLAY,   HIDES,   armor_hood_request, STATE},
    {KEYS("DOF_MEASURE"),    HOT_PLAY,   0,       vk_dof_measure_hotkey, STATE},
    {KEYS("GLOSS_PICK"),     HOT_PLAY,   0,       vk_itempick_hotkey, STATE},
    {KEYS("WORLD_LIGHT"),    HOT_PLAY,   0,       vk_wlight_hotkey, STATE},
    {KEYS("EMITTER"),        HOT_PLAY,   0,       vk_emitters_hotkey, STATE},
    {KEYS("ARMOR_NEXT"),     HOT_OUTFIT, HIDES | OUTFIT, outfit_next, STATE},
    {KEYS("ARMOR_BACK"),     HOT_OUTFIT, HIDES | OUTFIT, outfit_back, STATE},
    {KEYS("SPAWN_AGAIN"),    HOT_PLAY,   0,       spawn_again, STATE},
    {KEYS("PAUSE"),          HOT_PLAY,   PAUSE,   true_pause_toggle, STATE},
};
enum { ROWS = sizeof table / sizeof *table };
_Static_assert(ROWS <= 32, "hotkeys_run gives a bit to each");

void hotkeys_take(uint8_t *down) {
    int talk = coop_chat_ready();
    for (Hotkey *h = table; h < table + ROWS; h++) {
        h->key_down = 0;
        int key = down && (talk || !(h->is & CHAT)) ? key_setting(&h->key) : KEY_NONE;
        if (key == KEY_NONE) continue;
        h->key_down = down[key] != 0;
        down[key] = 0;
    }
}

// Follows one hotkey; 1 when it was pressed just now
static int follow(Hotkey *h, const HotInput *in, int off_limits, uint64_t *buttons) {
    uint32_t combo = combo_setting(&h->combo), held = combo_held(in, combo);
    int whole = combo && held == combo && !off_limits, key = h->key_down && !off_limits;
    int by_key = key && !h->key_held, by_combo = whole && !h->whole;
    h->key_held = (uint8_t)key;
    h->whole = (uint8_t)whole;
    h->hiding = whole || (h->hiding && held);
    if (h->is & HIDES && h->hiding) *buttons &= ~combo_buttons(combo, in->layout);
    // Home can be the button for pictures and the free camera's too: then it is the camera's
    if (h->is & PICTURE && by_combo && freecam_input_claims(combo)) by_combo = 0;
    return by_key || by_combo;
}

// While the world is paused, and after the combination that pauses it until everything is up, the game gets no buttons:
// Link would act on them as soon as the world goes on. The right stick stays, it still turns the game's camera.
static void pause_input(const Hotkey *h, uint64_t *buttons, int32_t left[2]) {
    static int waiting;
    int paused = true_pause_active();
    waiting = paused || h->whole || (waiting && *buttons);
    if (waiting) *buttons = 0;
    if (paused) left[0] = left[1] = 0;
}

uint32_t hotkeys_run(int stage, const HotInput *in, int off_limits, uint64_t *buttons, int32_t left[2]) {
    uint32_t pressed = 0;
    // The chat comes last, after the pause has had its look at the buttons
    for (int chat = 0; chat <= (stage == HOT_PLAY); chat++) {
        int no = off_limits || (chat && !coop_chat_ready());
        for (int i = 0; i < ROWS; i++) {
            Hotkey *h = &table[i];
            if (h->stage != stage || !(h->is & CHAT) != !chat) continue;
            if (follow(h, in, no, buttons)) pressed |= 1u << i;
            if (h->is & PAUSE) pause_input(h, buttons, left);
        }
    }
    return pressed;
}

void hotkeys_act(uint32_t pressed) {
    int outfits = armor_sets_live();   // asked at every poll: this is what puts its patches in and out with the setting
    for (int i = 0; i < ROWS; i++)
        if (pressed >> i & 1 && table[i].act && (outfits || !(table[i].is & OUTFIT))) table[i].act();
}

void hotkeys_chat(uint8_t down[]) {
    // The key as it is, even with a menu open: coop_chat_keys is told about that and tells a press from holding
    for (Hotkey *h = table; h < table + ROWS; h++)
        if (h->is & CHAT) *down++ = h->key_down || h->whole;
}
