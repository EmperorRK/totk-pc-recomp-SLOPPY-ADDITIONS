// The mouse as a stick. The camera takes raw counts where it can (mouse_direct.c); what is left for a stick is picking
// from the ability wheel and the quick strips, the cursor on the map, and the camera with mouse_mode = stick.
#include <math.h>
#include <string.h>

#include "host.h"
#include "input.h"
#include "input_parts.h"
#include "input_script.h"
#include "input_wsys.h"
#include "nvn_api.h"
#include "platform/platform.h"

static int picking;                          // PICK_*; written here, read by the camera's thread
int input_direct_mouse_selector_active(void) { return __atomic_load_n(&picking, __ATOMIC_RELAXED) != PICK_NONE; }
void mouse_stick_release(void) { __atomic_store_n(&picking, PICK_NONE, __ATOMIC_RELAXED); }

// A speed becomes a tilt, so it takes a stretch of time: one frame of the game's. Within the frame the stick stays put.
static struct { int32_t at[2]; uint64_t frame, since; int running; } tilt;

static void tilt_step(uint64_t now, int real, float sens) {
    uint64_t frame = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    double passed = tilt.running ? (double)(now - tilt.since) / 1e9 : 0;
    if (tilt.running && frame == tilt.frame) {
        if (passed > 0.1) tilt.at[0] = tilt.at[1] = 0;   // the picture stands still: a load, or the game hangs
        return;
    }
    int32_t mouse[2], script[2];
    ikb_mouse_take(&mouse[0], &mouse[1]);
    script_mouse_take(script);
    for (int i = 0; i < 2; i++) script[i] += real ? mouse[i] : 0;
    input_mouse_stick(script[0], script[1], fmin(fmax(passed, 0.004), 0.1), sens, tilt.at);
    tilt.frame = frame;
    tilt.since = now;
    tilt.running = 1;
}

void mouse_stick(int pick, int only_gamepad, float sens, int32_t out[2]) {
    static int before;
    static float cursor[2];        // on the wheel, from its middle; it stays where the mouse left it
    static InputMouseRow row;      // on a strip the mouse goes item by item
    uint64_t now = plat_now_ns();
    int32_t dx, dy;
    int held = ikb_captured();
    out[0] = out[1] = 0;
    if (!held || !input_direct_mouse_enabled()) pick = PICK_NONE;
    __atomic_store_n(&picking, pick, __ATOMIC_RELAXED);
    int changed = pick != before;
    before = pick;
    if (changed) cursor[0] = cursor[1] = 0, memset(&row, 0, sizeof row);

    if (pick != PICK_NONE || changed) {
        ikb_mouse_take(&dx, &dy);    // as the wheel closes, its last movement is dropped: it was not for the camera
        if (pick == PICK_WHEEL) input_direct_mouse_radial(dx, dy, sens, cursor, out);
        else if (pick != PICK_NONE) input_direct_mouse_row(dx, sens, now, &row, out);
        memset(&tilt, 0, sizeof tilt);
        return;
    }
    if (input_direct_mouse_active()) {   // the camera takes the counts itself
        memset(&tilt, 0, sizeof tilt);
        return;
    }
    if (held || script_mouse_lately()) tilt_step(now, held && !only_gamepad, sens);
    else {
        ikb_mouse_take(&dx, &dy);    // moved before the game had the mouse
        memset(&tilt, 0, sizeof tilt);
    }
    // stick_sens changes the game's own answer to its sticks (cam_speed_applied). The mouse has mouse_sens instead.
    double x = tilt.at[0] / (double)cam_speed_applied(), y = tilt.at[1] / (double)cam_speed_applied();
    double beyond = fmax(hypot(x, y) / STICK_FULL, 1);
    out[0] = (int32_t)lround(x / beyond);
    out[1] = (int32_t)lround(y / beyond);
}
