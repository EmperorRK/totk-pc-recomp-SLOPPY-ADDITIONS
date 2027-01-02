// The gamepad's gyro and accelerometer: which controller they are read from, getting them to send, and whose gyro error
// is the one in totk.ini. What becomes of the readings is in motion_fusion.c.
#include <string.h>

#include "cfg_live.h"
#include "gamepad.h"
#include "gamepad_sdl.h"
#include "host.h"
#include "input.h"
#include "motion.h"
#include "motion_server.h"

enum { AGAIN_MS = 1000, SILENT_MS = 1500, RESTARTS = 6, OPENINGS = 5 };
#define SERVER_NAME "motion server"   // for the menu and totk.ini, like a controller's name

static uint64_t now_ms(void) { return plat_now_ns() / 1000000; }
int has_motion(SDL_Gamepad *g) { return SDL_GamepadHasSensor(g, SDL_SENSOR_GYRO) && SDL_GamepadHasSensor(g, SDL_SENSOR_ACCEL); }

// ---- which controller

static SDL_Gamepad *behind;   // the one behind Steam's virtual gamepad, open for its sensors only

void sensors_keep(SDL_Gamepad *g) {
    // Opening an open one gives the same handle and counts it once more, so whoever had it can close it
    if (!behind && has_motion(g)) behind = SDL_OpenGamepad(SDL_GetGamepadID(g));
}

static void let_go(void) {
    if (behind) SDL_CloseGamepad(behind);
    behind = NULL;
}

// Looks for the controller behind Steam's virtual gamepad. One that has no sensors gets a few more chances, as they can
// come a moment after the controller itself, but not for ever: opening a Switch controller greets it, and takes time.
static void look_behind(SDL_JoystickID virtual_one) {
    static struct { SDL_JoystickID id; int openings; } poor[8];
    static unsigned poor_count;
    int count = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&count);
    for (int i = 0; ids && i < count && !behind; i++) {
        if (ids[i] == virtual_one || !steam_hides(ids[i])) continue;
        unsigned known = 0;
        while (known < 8 && poor[known].id != ids[i]) known++;
        if (known < 8 && poor[known].openings >= OPENINGS) continue;
        SDL_Gamepad *g = SDL_OpenGamepad(ids[i]);
        if (!g) continue;   // tells nothing about its sensors
        if (has_motion(g)) {
            behind = g;
            rt_log("input: motion from \"%s\" (%04x:%04x), the controller behind Steam Input's virtual gamepad",
                   SDL_GetGamepadName(g), SDL_GetGamepadVendor(g), SDL_GetGamepadProduct(g));
            break;
        }
        SDL_CloseGamepad(g);
        if (known == 8) {
            known = poor_count++ % 8;
            poor[known].id = ids[i];
            poor[known].openings = 0;
        }
        poor[known].openings++;
    }
    SDL_free(ids);
}

static SDL_Gamepad *source(void) {
    static uint64_t next_look;
    SDL_Gamepad *played = gamepad_current();
    if (behind && !SDL_GamepadConnected(behind)) {
        rt_log("input: \"%s\" (motion only) disconnected", SDL_GetGamepadName(behind));
        let_go();
    }
    if (gamepad_assigned()) return played && has_motion(played) ? played : NULL;
    // The virtual gamepad of newer Steam versions does have motion, but Steam has already taken the gyro's error out of it.
    // Taken out twice the camera would drift, so the controller itself comes first.
    if (played && has_motion(played) && !(steam_hides_any() && steam_made(played))) {
        let_go();
        return played;
    }
    if (!behind && steam_hides_any() && now_ms() >= next_look) {
        next_look = now_ms() + AGAIN_MS;
        look_behind(played ? SDL_GetGamepadID(played) : 0);
    }
    return behind ? behind : played;
}

// ---- whose gyro error

static PlatMutex name_lock = PLAT_MUTEX_INIT;
static char error_of[128];   // the controller the known error belongs to, for the menu; empty for none

// Names end up in the menu and in totk.ini: no half characters
static void copy_name(char *to, size_t cap, const char *name) {
    size_t fits = 0;
    for (size_t end = 0; name && name[end]; fits = end) {
        do end++;
        while (((unsigned char)name[end] & 0xc0) == 0x80);   // the rest of a UTF-8 character
        if (end >= cap) break;
    }
    memcpy(to, name ? name : "", fits);
    to[fits] = 0;
}

static void show_name(const char *name) {
    plat_mutex_lock(&name_lock);
    copy_name(error_of, sizeof error_of, name);
    plat_mutex_unlock(&name_lock);
}

// How totk.ini tells this controller from others of its kind: the name and a hash of its serial number. Not the number
// itself, which is often its Bluetooth address, and players post their totk.ini and logs. Read through Steam, or past
// it while it is at work, the same controller can send motion that was already corrected and has another error.
// NULL is the motion server.
static void identify(SDL_Gamepad *g, char *out, size_t cap) {
    if (!g) {
        copy_name(out, cap, SERVER_NAME);
        return;
    }
    const char *name = SDL_GetGamepadName(g), *serial = SDL_GetGamepadSerial(g);
    char number[16] = "", text[256];
    if (serial && *serial) {
        uint32_t hash = 0x811c9dc5;   // FNV-1a
        while (*serial) hash = (hash ^ (uint8_t)*serial++) * 0x01000193;
        snprintf(number, sizeof number, " #%08x", (unsigned)hash);
    }
    snprintf(text, sizeof text, "%.200s%s%s", name ? name : "", number,
             steam_made(g) ? " (Steam Input)" : steam_hides(SDL_GetGamepadID(g)) ? " (under Steam)" : "");
    copy_name(out, cap, text);
}

static const char *name_of(SDL_Gamepad *g) { return g ? SDL_GetGamepadName(g) : SERVER_NAME; }

static void recall_error(SDL_Gamepad *g) {
    char id[128];
    identify(g, id, sizeof id);
    const char *saved = cfg_get("TOTK_GYRO_BIAS_PAD");
    int known = saved && !strcmp(saved, id);
    motion_bias_reset(motion_global());
    show_name(known ? name_of(g) : NULL);
    if (!known) return;
    // Also with gyro_calibration off, which only decides whether it is taken out: it can be turned on later
    motion_bias_load(motion_global());
    rt_log("input: gyro bias loaded from totk.ini for %s", name_of(g));
}

// ---- getting them to send

static struct {
    SDL_JoystickID id;          // the controller they are read from, 0 for none
    int on;
    uint64_t on_ms, again_ms;   // turned on then; if that fails, try again then
    int restarts, done;         // done: a restart helped, no more of them
} sensors;

static int served;   // the motion server's word counts (motion_server.c), not the gamepad's

static void forget(void) {
    memset(&sensors, 0, sizeof sensors);
    motion_bias_reset(motion_global());
    show_name(NULL);
}

void sensors_forget(void) {
    if (!served) forget();
}

static int by_server(void) {
    if (motion_server_on() != served) {
        served = !served;
        forget();
        if (served) recall_error(NULL);
        motion_restart(motion_global());   // held another way
    }
    return served;
}

static int turn(SDL_Gamepad *g, bool on) {
    int gyro = SDL_SetGamepadSensorEnabled(g, SDL_SENSOR_GYRO, on);
    return SDL_SetGamepadSensorEnabled(g, SDL_SENSOR_ACCEL, on) && gyro;
}

// Whether they are on, turning them on where needed. That is tried again as long as it fails: SDL can have a controller
// before it knows its sensors, or before the controller takes the order.
static int ready(SDL_Gamepad *g) {
    SDL_JoystickID id = SDL_GetGamepadID(g);
    int another = id != sensors.id;
    if (another) {
        memset(&sensors, 0, sizeof sensors);
        sensors.id = id;
        recall_error(g);
        SDL_SetEventEnabled(SDL_EVENT_GAMEPAD_SENSOR_UPDATE, false);   // nobody takes them from the queue; the values come without
    } else if (sensors.on || now_ms() < sensors.again_ms) return sensors.on;

    int has = has_motion(g);
    sensors.on = has && turn(g, true);
    sensors.on_ms = now_ms();
    sensors.again_ms = now_ms() + AGAIN_MS;
    if (sensors.on) {
        rt_log("input: motion sensors on (gyro %.0f Hz, accelerometer %.0f Hz)%s",
               (double)SDL_GetGamepadSensorDataRate(g, SDL_SENSOR_GYRO),
               (double)SDL_GetGamepadSensorDataRate(g, SDL_SENSOR_ACCEL), another ? "" : " after a retry");
        motion_restart(motion_global());   // held another way than the one before
    } else if (another && has)
        rt_log("input: \"%s\" has a gyro and an accelerometer but SDL could not turn them on (%s): the six-axis "
               "sensor reads a controller at rest until they do", SDL_GetGamepadName(g), SDL_GetError());
    else if (another)
        rt_log("input: \"%s\" has no gyro and accelerometer (yet): the six-axis sensor reads a controller at rest",
               SDL_GetGamepadName(g));
    return sensors.on;
}

// They are on and nothing comes. A Switch controller that was just connected over Bluetooth can miss SDL's order to send
// motion, and SDL orders it only once (SDL_hidapi_switch.c, SetIMUEnabled). Off and on again makes it say so again.
static void silent(SDL_Gamepad *g) {
    if (sensors.done || sensors.restarts >= RESTARTS || now_ms() - sensors.on_ms < SILENT_MS) return;
    sensors.restarts++;
    turn(g, false);
    sensors.on = turn(g, true);
    sensors.on_ms = now_ms();
    rt_log("input: \"%s\" sends no motion data %.1f s after its sensors were turned on: turned them off and on again "
           "(%d of %d)%s", SDL_GetGamepadName(g), SILENT_MS / 1000.0, sensors.restarts, RESTARTS,
           sensors.on ? "" : ", SDL could not turn them on again");
}

int sensors_read(float acc[3], float gyro[3]) {
    if (by_server()) return motion_server_read(acc, gyro);
    SDL_Gamepad *g = source();
    if (!g || !ready(g)) return 0;
    if (!SDL_GetGamepadSensorData(g, SDL_SENSOR_ACCEL, acc, 3) || !SDL_GetGamepadSensorData(g, SDL_SENSOR_GYRO, gyro, 3)) return 0;
    if (acc[0] == 0 && acc[1] == 0 && acc[2] == 0) {   // there is always gravity: this is no reading
        silent(g);
        return 0;
    }
    if (sensors.restarts && !sensors.done) {
        rt_log("input: motion data arrives after %d sensor restart(s)", sensors.restarts);
        sensors.done = 1;
    }
    return 1;
}

// ---- for the others

static int32_t wanted;
int sensors_wanted(void) { return __atomic_load_n(&wanted, __ATOMIC_ACQUIRE); }

int input_motion_enabled(void) {
    static CfgLiveBool motion = {"TOTK_MOTION", 0, 0};
    return cfg_live_bool(&motion);
}
int input_gyro_calibration_enabled(void) { return motion_calibration_enabled(); }

void input_motion_start(void) {
    gamepads_start();
    if (!plat_xchg32(&wanted, 1) && !input_motion_enabled())
        rt_log("input: motion off (TOTK_MOTION=0); it can be turned on while the game runs");
}

void input_motion_calibrate(void) {
    int allowed = input_gyro_calibration_enabled(), on = input_motion_enabled();
    if (allowed && on) input_motion_start();   // the title screen's menu is there before the game asks for motion
    plat_mutex_lock(&gamepads_lock);
    int state = gamepads_state();
    int can = allowed && on && state == GAMEPADS_UP, server = can && by_server();
    SDL_Gamepad *g = can && !server ? source() : NULL;
    const char *problem = !allowed                        ? "gyro_calibration is off"
                          : !on                           ? "motion is off (TOTK_MOTION=0)"
                          : state == GAMEPADS_STARTING    ? "the gamepad support is still starting"
                          : state != GAMEPADS_UP          ? "no SDL gamepad support"
                          : server                        ? NULL
                          : !g                            ? "no gamepad"
                          // Asked here and now: a controller's first ready() would end a measurement already begun
                          : !ready(g)                     ? "the gamepad has no gyro and accelerometer"
                                                          : NULL;
    if (problem) rt_log("input: calibrate gyro ignored: %s", problem);
    else {
        char id[128];
        identify(g, id, sizeof id);
        show_name(name_of(g));
        motion_calibrate_start(motion_global(), id, kern_now_ns());
        rt_log("input: gyro calibration started on %s", name_of(g));
    }
    plat_mutex_unlock(&gamepads_lock);
}

int input_motion_calib_state(char *pad, size_t cap) {
    if (pad && cap) {
        plat_mutex_lock(&name_lock);
        copy_name(pad, cap, error_of);
        plat_mutex_unlock(&name_lock);
    }
    if (!sensors_wanted() || gamepads_state() != GAMEPADS_UP) return MOTION_CALIB_NONE;
    return motion_calib_poll(motion_global(), kern_now_ns());
}

// SDL's axes: x to the right, y out of the face, z to the player; the accelerometer shows what holds the controller up, in
// m/s^2. The Switch's are in motion.h: y is SDL's -z and z SDL's y, and gravity points the way it pulls, in G.
void input_motion_axes(const float acc[3], const float gyro[3], double switch_acc[3], double switch_gyro[3]) {
    static const struct { int from, sign; } axis[3] = {{0, 1}, {2, -1}, {1, 1}};
    for (int i = 0; i < 3; i++) {
        switch_acc[i] = -axis[i].sign * acc[axis[i].from] / SDL_STANDARD_GRAVITY;
        switch_gyro[i] = axis[i].sign * gyro[axis[i].from];
    }
}
