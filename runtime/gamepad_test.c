// A gamepad that is not there, for tests: SDL's virtual joystick. It is attached before the first look for gamepads, so
// everything treats it as a real one. These settings have no row in cfg.c's table, hence cfg_get.
//   TOTK_TEST_PAD=<lx>,<ly>,<rx>,<ry>   where its sticks rest, -32768 to 32767, y down
//   TOTK_TEST_PAD_RUMBLE_MS=<ms>        it has motors, and telling them something takes that long, as Bluetooth can
//   TOTK_TEST_PAD_STALL=<ms>,<s>        every s seconds reading it takes that long, as when a controller comes or goes
#include <stdlib.h>

#include "cfg.h"
#include "gamepad_sdl.h"
#include "host.h"

static uint64_t slow_motors_ns, stall_ns, stall_every_ns, next_stall;

static bool shake_slowly(void *unused, Uint16 low, Uint16 high) {
    (void)unused, (void)low, (void)high;
    plat_wait_ns(slow_motors_ns);
    return true;
}

static void stall(void *unused) {
    (void)unused;
    if (!stall_ns || plat_now_ns() < next_stall) return;
    next_stall = plat_now_ns() + stall_every_ns;
    rt_log("input: test gamepad update stalls %d ms", (int)(stall_ns / 1000000));
    plat_wait_ns(stall_ns);
}

void test_gamepad_attach(void) {
    const char *rest = cfg_get("TOTK_TEST_PAD"), *motors = cfg_get("TOTK_TEST_PAD_RUMBLE_MS"), *stalls = cfg_get("TOTK_TEST_PAD_STALL");
    if (!rest || !*rest) return;
    int at[4], ms, seconds;
    if (sscanf(rest, "%d,%d,%d,%d", &at[0], &at[1], &at[2], &at[3]) != 4) {
        rt_log("input: TOTK_TEST_PAD=%s is not <lx>,<ly>,<rx>,<ry>; no test gamepad", rest);
        return;
    }
    if (motors && atoi(motors) > 0) slow_motors_ns = (uint64_t)atoi(motors) * 1000000;
    if (stalls && sscanf(stalls, "%d,%d", &ms, &seconds) == 2 && ms > 0 && seconds > 0) {
        stall_ns = (uint64_t)ms * 1000000;
        stall_every_ns = (uint64_t)seconds * 1000000000;
        next_stall = plat_now_ns() + stall_every_ns;
    }
    SDL_VirtualJoystickDesc about;
    SDL_INIT_INTERFACE(&about);
    about.name = "TotK test gamepad";
    about.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    about.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    about.naxes = SDL_GAMEPAD_AXIS_COUNT;
    about.Update = stall;
    if (slow_motors_ns) about.Rumble = shake_slowly;
    SDL_JoystickID id = SDL_AttachVirtualJoystick(&about);
    SDL_Joystick *joystick = id ? SDL_OpenJoystick(id) : NULL;   // never closed: its sticks are set through it
    if (!joystick) {
        rt_log("input: test gamepad not attached (%s)", SDL_GetError());
        return;
    }
    for (int i = 0; i < 4; i++)   // the first four axes are the sticks, in this order
        SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTX + i, (Sint16)SDL_clamp(at[i], -32768, 32767));
    rt_log("input: test gamepad attached, sticks at %d,%d %d,%d", at[0], at[1], at[2], at[3]);
}
