// Values the game multiplies one of its own numbers by, live from the settings: the patch sets below load a float from
// the patch page (patches.c) and multiply by it, so a slider moves without touching code. A set is on only while its
// setting is not the game's own value, and its float is written before it is switched on.
//   +0x100 the world clock's speed (set native_day_length, the Day length switch: native_cheats.c choice_switch_to)
//   +0x104 the map cursor's speed (set map_cursor_speed, TOTK_MAP_CURSOR_SPEED)
//   +0x108 the lens flare's strength (set lens_flare, TOTK_LENS_FLARE in percent)
#include <math.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "world_tune.h"

void world_tune_store(int slot, float v) {
    uint32_t bits;
    uint8_t *page = rt_patch_page();
    if (!page || !isfinite(v)) return;
    memcpy(&bits, &v, 4);
    __atomic_store_n((uint32_t *)(void *)(page + slot), bits, __ATOMIC_RELEASE);
}

static double in_range(const char *key, double lo, double hi) {
    double v = cfg_double(key);
    return !(v > lo) ? lo : v > hi ? hi : v;
}

static void tune(int *set, const char *name, int slot, float v) {
    if (*set == -2) *set = rt_patch_set(name);
    if (*set < 0) return;
    int want = v != 1.0f;
    if (want) world_tune_store(slot, v);
    if (rt_patch_enabled(*set) != want) {
        rt_patch_switch(*set, want);
        rt_log("world tune: %s %s", name, want ? "on" : "off (the game's own)");
    }
}

void world_tune_live(void) {
    static int cursor = -2, flare = -2;
    tune(&cursor, "map_cursor_speed", TUNE_MAP_CURSOR, (float)in_range("TOTK_MAP_CURSOR_SPEED", 0.25, 4));
    tune(&flare, "lens_flare", TUNE_LENS_FLARE, (float)(in_range("TOTK_LENS_FLARE", 0, 300) / 100));
}

// The camera's own speed per axis (TOTK_CAM_SPEED_X, TOTK_CAM_SPEED_Y): mouse_direct.c camera_input multiplies the
// stick and the mouse by it each step.
void world_tune_camera(float k[2]) {
    k[0] = (float)in_range("TOTK_CAM_SPEED_X", 0.1, 3);
    k[1] = (float)in_range("TOTK_CAM_SPEED_Y", 0.1, 3);
}
