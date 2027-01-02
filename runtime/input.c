// What the game gets from the player: keyboard, mouse, gamepad and an input script put together into the buttons and
// two sticks of one Switch controller. ov_input.c asks for it whenever the game reads its controller (input_poll), the
// text entry and the menu ask for their part.
//
//   window (input_win.c, input_sdl.c) - input_keys.c, mouse_stick.c, input_wheel.c -.
//   gamepad (gamepad.c) - bindings (input_map.c) -----------------------------------+- mix - hotkeys.c, freecam_input.c -
//   script (input_script.c) --------------------------------------------------------'        and so on - the game
//
// Which key does what is told in docs/controls.md.
//
// `lock` guards the bindings and all that a poll remembers. Nothing slow happens under it: SDL works on the gamepad
// thread, and what a press sets off (a menu, a picture) is done after it is released.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "anim_player.h"
#include "bench_flight.h"
#include "cfg.h"
#include "cfg_live.h"
#include "coop_chat.h"
#include "coop_core.h"
#include "descend.h"
#include "freecam_input.h"
#include "gamepad.h"
#include "gameplay_tweaks.h"
#include "host.h"
#include "hotkeys.h"
#include "input.h"
#include "input_map.h"
#include "input_parts.h"
#include "input_script.h"
#include "input_wsys.h"
#include "inv_cam.h"
#include "map_chests.h"
#include "map_fog.h"
#include "map_hints.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "problem_report.h"
#include "tap_hold.h"
#include "tap_sprint.h"
#include "menu_repeat.h"
#include "ui/menu.h"
#include "ui_layout.h"
#include "zgw_play.h"
#include "zgw_wheel.h"

static PlatMutex lock = PLAT_MUTEX_INIT;

enum { HALF_WAY = 16384 };   // a stick farther out than this counts as pushed

// ---- settings that other threads ask for as well: remembered until some setting changes (as cfg_live.h does)

static float mouse_sens(void) {   // 0: the mouse does not turn the camera
    static unsigned known;
    static float sens;
    unsigned version = cfg_version() + 1;
    if (__atomic_load_n(&known, __ATOMIC_ACQUIRE) != version) {
        float now = (float)fmin(fmax(cfg_double("TOTK_MOUSE_SENS"), 0), 10);
        __atomic_store(&sens, &now, __ATOMIC_RELAXED);
        __atomic_store_n(&known, version, __ATOMIC_RELEASE);
    }
    float now;
    __atomic_load(&sens, &now, __ATOMIC_RELAXED);
    return now;
}

// mouse_camera. on: the mouse is held whenever the game can use it. off: never, so a gamepad player keeps the pointer
// for other windows. auto: from a key press until the gamepad is used.
enum { CAMERA_ON, CAMERA_OFF, CAMERA_AUTO };
static int mouse_camera(void) {
    static unsigned known;
    static int mode;
    unsigned version = cfg_version() + 1;
    if (__atomic_load_n(&known, __ATOMIC_ACQUIRE) != version) {
        const char *text = cfg_value("TOTK_MOUSE_CAMERA");
        int now = !text ? CAMERA_ON : !strcasecmp(text, "off") ? CAMERA_OFF : !strcasecmp(text, "auto") ? CAMERA_AUTO : CAMERA_ON;
        __atomic_store_n(&mode, now, __ATOMIC_RELAXED);
        __atomic_store_n(&known, version, __ATOMIC_RELEASE);
    }
    return __atomic_load_n(&mode, __ATOMIC_RELAXED);
}

int input_cursor_key(void) {
    static HotSetting setting = {"TOTK_CURSOR_KEY", 0, 0};
    return key_setting(&setting);
}

// Takes changed bind_ lines over. Most settings that change are others, and building the map logs what is wrong with a
// line, so it is built again only when one of these reads differently: told by a hash (FNV-1a) of them all.
static void bindings_refresh(void) {
    static unsigned known;
    static uint64_t built_from;
    unsigned version = cfg_version() + 1;
    if (known == version) return;
    known = version;
    uint64_t hash = 0xcbf29ce484222325ull;
    for (int action = 0; action < ACTION_COUNT; action++) {
        char name[48] = "TOTK_BIND_";
        strncat(name, input_action_name(action), sizeof name - 11);
        const char *line = cfg_get(name);
        for (int i = 0; line && line[i] && i < INPUT_BINDING_TEXT_MAX - 1; i++) hash = (hash ^ (uint8_t)line[i]) * 0x100000001b3ull;
        hash = (hash ^ 0x100) * 0x100000001b3ull;   // the end of a line, which no character is
    }
    if (hash == built_from) return;
    built_from = hash;
    input_map_configure();
}

// ---- who has the input: a text entry and the port's menu each keep it from the game
//
// The press that closes one must not reach the game, so after it the game waits until all is let go. It waits a second
// at most: something that never reads as let go (a key another program holds down, a stick that rests beyond its dead
// zone) would leave the game deaf for good (#462, #494).

enum { NOBODY, OPEN, LETTING_GO };
typedef struct {
    const char *what;
    volatile int32_t state;
    uint64_t closed;
} Holder;
static Holder text_entry = {.what = "text entry"}, port_menu = {.what = "menu"};

int input_off_limits(void) { return text_entry.state != NOBODY || port_menu.state != NOBODY; }

static void hold(Holder *h, int open) {
    if (open) gameplay_tweaks_reset();
    else __atomic_store_n(&h->closed, plat_now_ns(), __ATOMIC_RELEASE);
    plat_xchg32(&h->state, open ? OPEN : LETTING_GO);
}

void input_block(int open) {
    hold(&text_entry, open);
    ikb_cursor_update();
}

void input_menu(int open) {
    hold(&port_menu, open);
    if (!open) ikb_menu_closed();
    ikb_cursor_update();
}

typedef struct { uint64_t buttons; int32_t left[2], right[2]; } Mix;

// Whether h keeps this from the game. Sticks count from their first movement: with walk_key a key tilts them so little
// that no direction bit is set.
static int kept(Holder *h, const Mix *m) {
    int state = h->state;
    if (state != LETTING_GO) return state == OPEN;
    int down = m->buttons || m->left[0] || m->left[1] || m->right[0] || m->right[1];
    if (down && plat_now_ns() - __atomic_load_n(&h->closed, __ATOMIC_ACQUIRE) < 1000000000ull) return 1;
    if (plat_cas32(&h->state, NOBODY, LETTING_GO) != LETTING_GO) return h->state != NOBODY;   // opened again meanwhile
    if (down)
        rt_log("input: the %s closed 1 s ago and input is still held (buttons %#llx, sticks %d %d %d %d); the game "
               "gets it from now on", h->what, (unsigned long long)m->buttons, m->left[0], m->left[1], m->right[0], m->right[1]);
    return 0;
}

// ---- which device the player uses

static int only_gamepad;             // gamepad_only is on and there is a gamepad: without one the keyboard always works
static int last_was_keys = 1;        // keyboard or mouse, not the gamepad
static int pointer_free;             // mouse_camera = auto, and the gamepad is in use

static int is_set(const int *flag) { return __atomic_load_n(flag, __ATOMIC_RELAXED); }
static void put(int *flag, int value) { __atomic_store_n(flag, value, __ATOMIC_RELAXED); }

int input_kbm_last(void) { return is_set(&last_was_keys); }

int input_gameplay_active(void) {
    return !is_set(&only_gamepad) && !input_off_limits() && ikb_foreground() && ikb_captured();
}

int input_cursor_allowed(void) {
    int camera = mouse_camera();
    if (camera == CAMERA_OFF || (camera == CAMERA_AUTO && is_set(&pointer_free)) || is_set(&only_gamepad)) return 0;
    if (text_entry.state == OPEN || port_menu.state == OPEN || menu_cursor_pointer()) return 0;
    const char *input = cfg_get("TOTK_INPUT");
    if (input && !strcmp(input, "none")) return 0;
    return mouse_sens() > 0 || gameplay_tweaks_capture_needed();
}

static int pushed(const int32_t stick[2]) { return abs(stick[0]) > HALF_WAY || abs(stick[1]) > HALF_WAY; }

// pad, keys: used in this poll. The gamepad goes first: who has it in their hands may well lean on a key. pressed: a key
// or mouse button went down; in auto only that takes the mouse back, since moving it may be on the way to another window.
static void device_used(int pad, int keys, int pressed) {
    if (pad || keys) put(&last_was_keys, !pad);
    int was = is_set(&pointer_free), is = was;
    if (mouse_camera() != CAMERA_AUTO) is = 0;
    else if (pad) is = 1;
    else if (pressed) is = 0;
    if (is == was) return;
    put(&pointer_free, is);
    if (is) rt_log("input: mouse_camera = auto: the gamepad is in use, the cursor is free");
    else if (mouse_camera() == CAMERA_AUTO) rt_log("input: mouse_camera = auto: a key or mouse button, the mouse camera has the cursor again");
    ikb_cursor_update();
}

// ---- the mix

// The gamepad's part: its buttons through the bindings and its sticks through their dead zones
static void add_gamepad(const GamepadNow *pad, Mix *m) {
    static unsigned known;
    static float dead[2];
    unsigned version = cfg_version() + 1;
    if (known != version) dead[0] = input_pad_deadzone(0), dead[1] = input_pad_deadzone(1);
    known = version;
    m->buttons |= input_map_pad_buttons(pad->held, gamepad_layout());
    input_pad_stick(pad->left[0], -pad->left[1], dead[0], m->left);
    input_pad_stick(pad->right[0], -pad->right[1], dead[1], m->right);
}

// Shaking the right stick takes a part off what Ultrahand holds. The shake key does it for as long as it is held and
// 0.8 s at least, which is enough for one part. A side lasts two frames of the game's, or it could miss one.
static int shake_side(int held) {
    static int was;
    static uint64_t began, ends;
    uint64_t now = plat_now_ns();
    if (held && !was) {
        if (now >= ends) began = now;
        ends = now + 800000000;
    }
    was = held;
    if (!held && now >= ends) return 0;
    return (now - began) / 66666667 % 2 ? 1 : -1;
}

// What a held button has open for the mouse to pick from. The buttons do other things as well (L calms the horse), so the
// screen is asked too; it cannot tell (-1) with menu_cursor = 0.
static int pick_of(uint64_t buttons) {
    static const uint8_t opens[] = {[PICK_WHEEL] = B_L, [PICK_UP] = B_UP, [PICK_LEFT] = B_LEFT, [PICK_RIGHT] = B_RIGHT};
    for (int pick = PICK_WHEEL; pick <= PICK_RIGHT; pick++)
        if (buttons >> opens[pick] & 1) return menu_cursor_shortcut() ? pick : PICK_NONE;
    return PICK_NONE;
}

static int typing_items;   // the item keys of gameplay_tweaks.c work although the game does not hold the mouse

// Keyboard and mouse, the window being in front
static void add_keys(Mix *m, KeysNow *k) {
    int only = is_set(&only_gamepad), may_act = !input_off_limits();
    keys_read(k);
    // First come those who use a key for something of their own, so that it does not reach its binding as well
    if (may_act && !only) inv_armor_keys(k->down);
    m->buttons |= keys_clicks(k->down);
    int cursor_key = input_cursor_key();      // the window's (input_mouse.c)
    if (cursor_key != KEY_NONE) k->down[cursor_key] = 0;
    hotkeys_take(k->down);
    if (only) *k = (KeysNow){.held = k->held};
    if (quicksave_on()) quicksave_keys(k->down, may_act);
    // With the mouse camera and the wheel off nothing takes hold of the mouse, and A and D still pick items
    typing_items = !k->held && may_act && mouse_sens() == 0 && !gameplay_tweaks_capture_needed();
    if (typing_items || (k->held && may_act)) gameplay_tweaks_prepare_keys(k->down, m->buttons);
    else gameplay_tweaks_reset();

    int32_t left[2], right[2], mouse[2];
    m->buttons |= input_map_buttons(k->down);
    keys_sticks(k->down, left, right);
    stick_farther(m->left, left[0], left[1]);
    stick_farther(m->right, right[0], right[1]);
    mouse_stick(pick_of(m->buttons), only, mouse_sens(), mouse);
    stick_farther(menu_cursor_map() ? m->left : m->right, mouse[0], mouse[1]);   // on the map the left one has the cursor

    int side = shake_side(input_map_held(k->down, B_SHAKE));
    if (!side) side = input_direct_mouse_shake();
    if (side) m->right[0] = side * STICK_FULL, m->right[1] = 0;

    // Six counts in one poll: more than a bump of the desk, less than a hand on the mouse
    static uint32_t travelled;
    uint32_t travel = ikb_mouse_travel();
    if (!only && travel - travelled >= 6) k->any = 1;
    travelled = travel;
}

// gamepad_only may have been changed, and gamepads come and go. Returns 1 when keyboard and mouse just began or ceased
// to count.
static int gamepad_only_step(int have) {
    static CfgLiveBool wanted = {.name = "TOTK_GAMEPAD_ONLY"};
    int only = have && cfg_live_bool(&wanted);
    if (only == is_set(&only_gamepad)) return 0;
    put(&only_gamepad, only);
    put(&last_was_keys, !only);
    mouse_stick_release();
    gameplay_tweaks_reset();
    return 1;
}

static uint64_t last_buttons;
uint64_t input_buttons_last(void) { return __atomic_load_n(&last_buttons, __ATOMIC_RELAXED); }

static void add_directions(Mix *m, const int32_t stick[2], int first) {   // left, up, right, down
    const int on[4] = {stick[0] < -HALF_WAY, stick[1] > HALF_WAY, stick[0] > HALF_WAY, stick[1] < -HALF_WAY};
    for (int i = 0; i < 4; i++) m->buttons |= (uint64_t)on[i] << (first + i);
}

// All of one poll except the wait of the holders above
static Mix poll(void) {
    static int menu_buttons, overlay_buttons;   // what the two gates of input_map.c remember
    Mix m = {0};
    GamepadNow pad;
    uint32_t pressed = 0;
    plat_mutex_lock(&lock);

    int devices = gamepads_start();   // 0: TOTK_INPUT=none, a script alone plays
    int have = gamepad_read(&pad);
    int only_changed = gamepad_only_step(have), only = is_set(&only_gamepad);
    int keys = devices && ikb_foreground();
    typing_items = 0;
    if (devices) {
        bindings_refresh();
        if (have) add_gamepad(&pad, &m);
        int pad_used = m.buttons || pushed(m.left) || pushed(m.right);
        KeysNow k = {0};
        if (keys) add_keys(&m, &k);
        else hotkeys_take(NULL);
        HotInput view = {pad.held, 0, gamepad_layout(), 0};
        pressed = hotkeys_run(HOT_VIEW, &view, input_off_limits(), &m.buttons, m.left);
        device_used(pad_used, k.any, k.fresh);
    }
    // A script moves the mouse also where there is none, or where it does not count
    if (!keys && script_mouse_lately() && !input_direct_mouse_active()) {
        int32_t mouse[2];
        mouse_stick(PICK_NONE, only, mouse_sens(), mouse);
        stick_farther(m.right, mouse[0], mouse[1]);
    }
    uint64_t scripted = 0;
    script_play(&scripted, m.left, m.right);
    m.buttons |= scripted;
    if (wheel_play(devices, only, &m.buttons, m.left, m.right)) put(&last_was_keys, 1);   // its menu shows the pointer
    gameplay_tweaks_apply(__atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED), typing_items || input_gameplay_active(),
                          &m.buttons, &m.left[0], &m.left[1], &m.right[0], &m.right[1]);
    record_play(m.buttons, m.left, m.right);
    problem_report_input(m.buttons, m.left, m.right);

    // From here on the port takes its own share. The overlay's buttons are looked at even while the menu is open, so
    // that holding them as it closes is no press.
    int overlay = input_overlay_gate(&overlay_buttons, &m.buttons);
    int32_t sticks[4] = {m.left[0], m.left[1], m.right[0], m.right[1]};
    int toggle = input_menu_gate(&menu_buttons, menu_is_open(), &m.buttons, sticks);
    memcpy(m.left, sticks, sizeof m.left);
    memcpy(m.right, sticks + 2, sizeof m.right);
    int off_limits = toggle || input_off_limits();

    HotInput hot = {pad.held, scripted, gamepad_layout(), keys && !only};
    const float turn = 0.08f * mouse_sens();   // degrees a count, as the game's camera has them (mouse_direct.c)
    uint64_t flight = freecam_input_step(&hot, pad.trigger, turn, off_limits, &m.buttons, m.left, m.right);
    pressed |= hotkeys_run(HOT_OUTFIT, &hot, off_limits, &m.buttons, m.left);
    inv_armor_input(&m.buttons, m.left, m.right);
    pressed |= hotkeys_run(HOT_PLAY, &hot, off_limits, &m.buttons, m.left);
    uint8_t chat[CHAT_KEYS];
    hotkeys_chat(chat);
    int up = m.buttons >> B_UP & 1 || m.left[1] > 20000, down = m.buttons >> B_DOWN & 1 || m.left[1] < -20000;
    int quick = (up ? QUICK_UP : 0) | (down ? QUICK_DOWN : 0) | (m.buttons >> B_A & 1 ? QUICK_SEND : 0) |
                (m.buttons >> B_B & 1 ? QUICK_LEAVE : 0);
    zgw_wheel_input(&m.buttons, !off_limits);
    m.buttons = tap_hold_input(m.buttons, !off_limits);
    uint64_t sprint = tap_sprint_input(m.buttons, m.left, !off_limits);
    plat_mutex_unlock(&lock);

    freecam_input_act(flight);
    if (only_changed) ikb_cursor_update();
    if (toggle) menu_toggle();
    if (overlay && !off_limits) menu_perf_cycle();
    hotkeys_act(pressed);
    coop_chat_quick_keys(quick);   // before the keys: the press that opens the list does nothing in it
    coop_chat_keys(chat, !off_limits);
    zgw_play_step(m.buttons != 0);
    anim_live();
    if (coop_down_token() || coop_lost_down()) m = (Mix){0}, sprint = 0;
    add_directions(&m, m.left, B_SL_LEFT);
    add_directions(&m, m.right, B_SR_LEFT);
    __atomic_store_n(&last_buttons, m.buttons, __ATOMIC_RELAXED);   // what the player holds
    m.buttons |= sprint;
    return m;
}

// ---- for those who ask

static void give(const Mix *m, uint64_t *buttons, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry) {
    *buttons = m->buttons;
    *lx = m->left[0], *ly = m->left[1];
    *rx = m->right[0], *ry = m->right[1];
}

void input_poll(uint64_t *buttons, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry) {
    Mix m = poll();
    map_chests_poll();
    map_fog_poll();
    int loading = quicksave_busy();   // quick load goes through the game's menus with presses of its own
    if (!is_set(&only_gamepad) && !input_off_limits() && !loading) menu_cursor_poll(&m.buttons);
    if (!input_off_limits() && !loading) m.buttons = map_hints_buttons(m.buttons, plat_now_ms());
    ui_layout_frame();
    menu_ui_over_poll();
    if (!input_off_limits()) descend_input(&m.buttons);
    if (!input_off_limits() && !loading) menu_repeat_poll(&m.buttons, m.left);
    give(&m, buttons, lx, ly, rx, ry);
    // A quick load goes on when a menu opens over it, or its still picture would never end
    if ((loading || !input_off_limits()) && quicksave_poll(buttons, lx, ly, rx, ry)) return;
    int by_text = kept(&text_entry, &m), by_menu = kept(&port_menu, &m);   // both, as each has its own wait
    if (by_text || by_menu || bench_flight_active()) give(&(Mix){0}, buttons, lx, ly, rx, ry);
}

void input_poll_ui(uint64_t *buttons, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry) {
    Mix m = poll();
    give(&m, buttons, lx, ly, rx, ry);
}

int input_pad_read(uint64_t *buttons, int32_t *lx, int32_t *ly) {
    Mix m = {0};
    GamepadNow pad;
    plat_mutex_lock(&lock);
    if (gamepads_start()) bindings_refresh();
    int have = gamepad_read(&pad);
    if (have) add_gamepad(&pad, &m);
    plat_mutex_unlock(&lock);
    *buttons = m.buttons, *lx = m.left[0], *ly = m.left[1];
    return have;
}

int input_pad_stick_percent(double percent[2]) {
    GamepadNow pad;
    int have = gamepad_read(&pad);   // all zero without one
    percent[0] = input_stick_percent(pad.left[0], pad.left[1]);
    percent[1] = input_stick_percent(pad.right[0], pad.right[1]);
    return have;
}

void input_direct_mouse_sample(int enabled, int32_t *dx, int32_t *dy) {
    int32_t script[2], real[2] = {0, 0};
    plat_mutex_lock(&lock);
    script_mouse_take(script);   // gone also when nobody may have it
    if (!enabled || input_off_limits() || freecam_state() == FREECAM_MOVE) script[0] = script[1] = 0;
    else if (ikb_captured() && ikb_foreground() && input_cursor_allowed()) ikb_mouse_take(&real[0], &real[1]);
    *dx = (int32_t)fmin(fmax((double)script[0] + real[0], INT32_MIN), INT32_MAX);
    *dy = (int32_t)fmin(fmax((double)script[1] + real[1], INT32_MIN), INT32_MAX);
    if (*dx || *dy) record_mouse(*dx, *dy);
    plat_mutex_unlock(&lock);
}

void input_record_save(void) {
    plat_mutex_lock(&lock);
    record_end();
    plat_mutex_unlock(&lock);
}

// ---- the menu's binding rows

void input_map_snapshot(InputMap *m) {
    plat_mutex_lock(&lock);
    if (gamepads_start()) bindings_refresh();
    *m = input_map;
    plat_mutex_unlock(&lock);
}

int input_capture(int reset, int *id) {
    // Everything there is to press in one row, so that one comparison with the row before finds what is new
    enum { ESCAPE, KEYS, PADS = KEYS + KEY_COUNT, ALL = PADS + PAD_COUNT };
    static uint8_t before[ALL];
    uint8_t now[ALL] = {0};
    GamepadNow pad;
    gamepads_start();
    if (gamepad_read(&pad)) memcpy(now + PADS, pad.held, PAD_COUNT);
    if (ikb_foreground()) {
        now[ESCAPE] = ikb_escape() != 0;
        for (int key = KEY_NONE + 1; key < KEY_COUNT; key++) now[KEYS + key] = ikb_down(key) != 0;
    }
    int found = ALL;
    if (!reset)
        for (found = 0; found < ALL && !(now[found] && !before[found]);) found++;
    memcpy(before, now, sizeof before);
    if (found == ALL) return INPUT_CAPTURE_NONE;
    if (found == ESCAPE) return INPUT_CAPTURE_CANCEL;
    *id = found < PADS ? found - KEYS : found - PADS;
    return found < PADS ? INPUT_CAPTURE_KEY : INPUT_CAPTURE_PAD;
}
