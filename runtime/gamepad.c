// Finds the player's gamepad and reads it (gamepad.h).
#include "gamepad.h"

#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "gamepad_sdl.h"
#include "host.h"
#include "input.h"
#include "motion.h"

enum { LOOK_AGAIN_MS = 1000, PRESSED = 16384 };   // a trigger past half its way counts as a button
#define PASS_NS 2000000ull

PlatMutex gamepads_lock = PLAT_MUTEX_INIT;
static int32_t state;                  // GAMEPADS_*
static SDL_Gamepad *current;           // gamepads_lock
static int stand_in;                   // current is a controller Steam hides, for want of another
static const char *assigned;           // its device path

// What the other threads see. The lock is held for moments only.
static PlatMutex seen_lock = PLAT_MUTEX_INIT;
static struct {
    GamepadNow now;
    int connected;
    int east_is_a;                     // the button on the right says A, as on Nintendo's controllers
    uint8_t labels[4];                 // PAD_LABEL_* of the south, east, west and north buttons
    int layout;                        // the layout + 1, 0 to pick it again
    unsigned layout_version;
} seen;

int gamepads_state(void) { return __atomic_load_n(&state, __ATOMIC_ACQUIRE); }
SDL_Gamepad *gamepad_current(void) { return current && SDL_GamepadConnected(current) ? current : NULL; }
int gamepad_assigned(void) { return assigned != NULL; }
static uint64_t now_ms(void) { return plat_now_ns() / 1000000; }

// ---- Steam. It starts a game with a list of the controllers it reads itself, which SDL then leaves out. The virtual
// gamepad shown instead has no motion sensors, so with motion wanted the list is taken from SDL and kept here: the
// buttons still come from the virtual gamepad, for the player's Steam layout to count and nothing to be read twice,
// and only the sensors from the controller itself (gamepad_motion.c).

typedef struct { uint16_t vendor, product; } DeviceKind;
static DeviceKind *hidden;
static int hidden_count;

static void take_steams_list(void) {
    const char *list = getenv("SDL_GAMECONTROLLER_IGNORE_DEVICES");   // 0xVVVV/0xPPPP,...
    if (hidden || !list || !*list || !cfg_bool("TOTK_MOTION")) return;
    hidden = malloc((strlen(list) / 4 + 1) * sizeof *hidden);         // an entry takes at least four characters, the last three
    if (!hidden) return;                                              // SDL keeps to the list then, and the buttons are right
    for (const char *at = list; at; at = strchr(at, ',')) {
        at += *at == ',';
        char *end;
        unsigned long vendor = strtoul(at, &end, 16);
        if (end == at || *end != '/') continue;
        const char *second = end + 1;
        unsigned long product = strtoul(second, &end, 16);
        if (end != second) hidden[hidden_count++] = (DeviceKind){(uint16_t)vendor, (uint16_t)product};
    }
    if (!hidden_count) {
        free(hidden);
        hidden = NULL;
        return;
    }
    // A hint of the usual priority would not count against the environment
    SDL_SetHintWithPriority(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES, "", SDL_HINT_OVERRIDE);
    rt_log("input: Steam Input hides %d controller type(s); buttons stay on Steam's virtual gamepad, motion is read "
           "from the controller itself", hidden_count);
}

// SDL_GetGamepadVendorForID would give a virtual gamepad the numbers of the controller behind it. Its GUID has its own.
static DeviceKind kind_of(SDL_JoystickID id) {
    DeviceKind kind;
    SDL_GetJoystickGUIDInfo(SDL_GetGamepadGUIDForID(id), &kind.vendor, &kind.product, NULL, NULL);
    return kind;
}
int steam_hides_any(void) { return hidden_count > 0; }
int steam_hides(SDL_JoystickID id) {
    if (!hidden_count) return 0;
    DeviceKind kind = kind_of(id);
    int i = 0;
    while (i < hidden_count && memcmp(&hidden[i], &kind, sizeof kind)) i++;
    return i < hidden_count;
}
int steam_made(SDL_Gamepad *g) {
    DeviceKind kind = kind_of(SDL_GetGamepadID(g));
    return kind.vendor == 0x28de && kind.product == 0x11ff;   // Valve, "Steam Virtual Gamepad"
}

// ---- which one

// Two games on one PC are each given a controller, and must not take the other's when their own drops out
static int may_take(SDL_JoystickID id) {
    if (!assigned) return 1;
    const char *path = SDL_GetGamepadPathForID(id);
    return path && !strcmp(path, assigned);
}

// Opens the first that may be taken and is hidden by Steam or not; with try_only it is only looked for.
static int open_one(int hidden_ones, int try_only) {
    int count = 0, found = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&count);
    for (int i = 0; ids && i < count && !found; i++) {
        if (steam_hides(ids[i]) != hidden_ones || !may_take(ids[i])) continue;
        if (!try_only) current = SDL_OpenGamepad(ids[i]);
        found = try_only || current;
    }
    SDL_free(ids);
    return found;
}

static const struct { uint8_t place, button; } buttons[] = {
#define AT(place, button) {PAD_##place, SDL_GAMEPAD_BUTTON_##button}
    AT(SOUTH, SOUTH), AT(EAST, EAST), AT(WEST, WEST), AT(NORTH, NORTH), AT(LSTICK, LEFT_STICK), AT(RSTICK, RIGHT_STICK),
    AT(L, LEFT_SHOULDER), AT(R, RIGHT_SHOULDER), AT(START, START), AT(BACK, BACK), AT(DPAD_LEFT, DPAD_LEFT), AT(DPAD_UP, DPAD_UP),
    AT(DPAD_RIGHT, DPAD_RIGHT), AT(DPAD_DOWN, DPAD_DOWN), AT(LPADDLE1, LEFT_PADDLE1), AT(RPADDLE1, RIGHT_PADDLE1),
    AT(LPADDLE2, LEFT_PADDLE2), AT(RPADDLE2, RIGHT_PADDLE2), AT(TOUCHPAD, TOUCHPAD), AT(CAPTURE, MISC1), AT(GUIDE, GUIDE),
#undef AT
};
_Static_assert(PAD_LABEL_A == SDL_GAMEPAD_BUTTON_LABEL_A && PAD_LABEL_Y == SDL_GAMEPAD_BUTTON_LABEL_Y &&
               PAD_LABEL_CROSS == SDL_GAMEPAD_BUTTON_LABEL_CROSS && PAD_LABEL_TRIANGLE == SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE &&
               PAD_LABEL_NONE == SDL_GAMEPAD_BUTTON_LABEL_UNKNOWN, "input.h has SDL's order");

static void leave_current(void) {
    rumble_meet(NULL);
    dualsense_meet(NULL);
    SDL_CloseGamepad(current);
    current = NULL;
    stand_in = 0;
}

static void meet_current(void) {
    stand_in = steam_hides(SDL_GetGamepadID(current));
    int motors = rumble_meet(current);
    dualsense_meet(current);
    uint8_t labels[4];
    for (int i = 0; i < 4; i++) labels[i] = (uint8_t)SDL_GetGamepadButtonLabel(current, (SDL_GamepadButton)buttons[i].button);
    int east_is_a = labels[PAD_EAST - PAD_SOUTH] == PAD_LABEL_A;
    plat_mutex_lock(&seen_lock);
    seen.east_is_a = east_is_a;
    memcpy(seen.labels, labels, sizeof labels);
    seen.layout = 0;
    plat_mutex_unlock(&seen_lock);
    DeviceKind kind = kind_of(SDL_GetGamepadID(current));
    rt_log("input: gamepad \"%s\" %04x:%04x%s (%s, %s, east button %s)", SDL_GetGamepadName(current), kind.vendor, kind.product,
           steam_made(current) ? " Steam Input" : "", motors ? "rumble" : "no rumble",
           has_motion(current) ? "gyro and accelerometer" : "no motion sensors", east_is_a ? "labelled A" : "not labelled A");
}

static void look_for_one(void) {
    if (gamepad_current()) {
        // Steam's virtual gamepad can come later than the game. The buttons go over to it, for the player's Steam layout
        // to count; the controller is still the one its motion is read from.
        if (!stand_in || assigned || !open_one(0, 1)) return;
        rt_log("input: Steam Input's virtual gamepad is up: buttons move to it from \"%s\"", SDL_GetGamepadName(current));
        sensors_keep(current);
        leave_current();
    } else if (current) {
        leave_current();
        sensors_forget();
        plat_mutex_lock(&seen_lock);
        memset(seen.labels, PAD_LABEL_NONE, sizeof seen.labels);
        plat_mutex_unlock(&seen_lock);
        rt_log("input: gamepad disconnected");
    }
    if (open_one(0, 0) || open_one(1, 0)) meet_current();
}

// ---- the thread

static int read_current(GamepadNow *now) {
    static uint64_t next_look;
    if ((!gamepad_current() || stand_in) && now_ms() >= next_look) {
        next_look = now_ms() + LOOK_AGAIN_MS;
        look_for_one();
    }
    SDL_UpdateGamepads();
    SDL_Gamepad *g = gamepad_current();
    if (!g) return 0;
    for (size_t i = 0; i < sizeof buttons / sizeof *buttons; i++)
        now->held[buttons[i].place] = SDL_GetGamepadButton(g, (SDL_GamepadButton)buttons[i].button);
    now->left[0] = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTX);
    now->left[1] = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTY);
    now->right[0] = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHTX);
    now->right[1] = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHTY);
    now->trigger[0] = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
    now->trigger[1] = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
    now->held[PAD_ZL] = now->trigger[0] > PRESSED;
    now->held[PAD_ZR] = now->trigger[1] > PRESSED;
    return 1;
}

// SDL drops what a gamepad does while its own window is not in front. The game goes on running there, so its input has to
// as well. Steam is the exception: its overlay takes the front, and what is pressed in it would reach the game too. On
// Windows the window is not SDL's and none of this applies.
static void set_background_hint(void) {
    int by_steam = 0;
#ifndef _WIN32
    static const char *const signs[] = {"SteamGameId", "SteamOverlayGameId"};   // for its own games and for added ones
    for (int i = 0; i < 2; i++) {
        const char *id = getenv(signs[i]);
        if (id && *id) by_steam = 1;
    }
#endif
    const char *wish = cfg_value("TOTK_PAD_BACKGROUND");
    if (input_pad_background_pick(wish, by_steam)) SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    else
        rt_log("input: the gamepad pauses while the window has no focus (%s)",
               strcmp(wish, "0") ? "Steam started the game; pad_background = 1 keeps it" : "pad_background = 0");
}

static int start_sdl(void) {
    assigned = getenv("TOTK_PAD_PATH");
    if (assigned && !*assigned) assigned = NULL;
    if (assigned) rt_log("input: restricted to the assigned gamepad");
    take_steams_list();
    set_background_hint();
    if (!SDL_Init(SDL_INIT_GAMEPAD)) {
        rt_log("input: SDL gamepad init failed (%s), keyboard only", SDL_GetError());
        return 0;
    }
    test_gamepad_attach();
    look_for_one();
    if (!current) rt_log("input: no gamepad (keyboard only until one is connected)");
    return 1;
}

static void pass(unsigned number) {
    GamepadNow now = {0};
    float acc[3], gyro[3];
    plat_mutex_lock(&gamepads_lock);
    int connected = read_current(&now);
    dualsense_tick();
    int moved = number % 2 == 0 && sensors_wanted() && sensors_read(acc, gyro);   // 250 times a second is enough for those
    plat_mutex_unlock(&gamepads_lock);
    plat_mutex_lock(&seen_lock);
    seen.now = now;
    seen.connected = connected;
    plat_mutex_unlock(&seen_lock);
    if (moved && input_motion_enabled()) {
        double switch_acc[3], switch_gyro[3];
        input_motion_axes(acc, gyro, switch_acc, switch_gyro);
        motion_feed(motion_global(), switch_acc, switch_gyro, kern_now_ns());
    }
    if (number % 25 == 0) rumble_tick();
}

static void run(void *unused) {
    (void)unused;
    plat_mutex_lock(&gamepads_lock);
    int up = start_sdl();
    __atomic_store_n(&state, up ? GAMEPADS_UP : GAMEPADS_FAILED, __ATOMIC_RELEASE);
    plat_mutex_unlock(&gamepads_lock);
    if (!up) return;
    for (unsigned number = 0;; number++) {
        pass(number);
        plat_wait_ns(PASS_NS);
    }
}

// ---- for the others

int gamepads_start(void) {
    static int32_t begun, off;
    if (!__atomic_load_n(&begun, __ATOMIC_ACQUIRE)) {
        plat_mutex_lock(&seen_lock);
        if (!begun) {
            const char *input = cfg_get("TOTK_INPUT");
            off = input && !strcmp(input, "none");
            if (off) rt_log("input: disabled (TOTK_INPUT=none)");
            else {
                __atomic_store_n(&state, GAMEPADS_STARTING, __ATOMIC_RELEASE);
                if (!plat_thread_spawn(run, NULL, "gamepad", 0)) rt_fatal("input: cannot start the gamepad thread");
            }
            __atomic_store_n(&begun, 1, __ATOMIC_RELEASE);
        }
        plat_mutex_unlock(&seen_lock);
    }
    return !off;
}

int gamepad_read(GamepadNow *now) {
    plat_mutex_lock(&seen_lock);
    *now = seen.now;
    int connected = seen.connected;
    plat_mutex_unlock(&seen_lock);
    return connected;
}

int gamepad_layout(void) {
    static const char *const names[] = {
        [PAD_LAYOUT_NINTENDO] = "nintendo", [PAD_LAYOUT_XBOX] = "xbox", [PAD_LAYOUT_WESTERN] = "western"};
    unsigned version = cfg_version();
    plat_mutex_lock(&seen_lock);
    if (!seen.layout || seen.layout_version != version) {
        const char *wish = cfg_value("TOTK_PAD_LAYOUT");
        int before = seen.layout, layout = input_pad_layout_pick(wish, seen.east_is_a);
        seen.layout = layout + 1;
        seen.layout_version = version;
        if (seen.layout != before) rt_log("input: gamepad layout %s (pad_layout = %s)", names[layout], wish);
    }
    int layout = seen.layout - 1;
    plat_mutex_unlock(&seen_lock);
    return layout;
}

int input_pad_layout(void) {
    GamepadNow now;
    return gamepad_read(&now) ? gamepad_layout() : -1;
}

int input_pad_label(int pad) {
    if (pad < PAD_SOUTH || pad > PAD_NORTH) return PAD_LABEL_NONE;
    plat_mutex_lock(&seen_lock);
    int label = seen.labels[pad - PAD_SOUTH];
    plat_mutex_unlock(&seen_lock);
    return label;
}
