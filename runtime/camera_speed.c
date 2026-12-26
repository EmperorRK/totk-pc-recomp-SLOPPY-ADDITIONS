// The speed of the camera under the right stick: TOTK_STICK_SENS (0.1 to 3, read at start) times the game's own.
//
// The game's Options menu chooses among five speeds, the array StickSensitivity {0.8, 1.2, 1.6, 2.0, 2.4} of a table in
// Pack/Actor/PlayerCamera.pack.zs. rom_made.c serves a copy of that pack with all five multiplied, so the setting holds at
// each of them, for a tilted stick and for one at its end. The mouse moves the camera through the same stick, so
// mouse_stick.c and mouse_direct.c divide by the factor in effect: TOTK_MOUSE_SENS alone decides the mouse's speed.
#include <stdio.h>
#include <string.h>

#include "cfg.h"
#include "gamefile.h"
#include "host.h"

#define TABLE "Component/PlayerCameraParam/PlayerCamera.game__component__PlayerCameraParam.bgyml"
#define ARRAY "StickSensitivity"
enum { BY_FLOAT = 0xd2, SPEEDS_MAX = 8 };

static float in_effect = 1;

float cam_speed_wanted(void) {
    double v = cfg_double("TOTK_STICK_SENS");
    return v > 3 ? 3 : v < 0.1 ? 0.1f : (float)v;
}

float cam_speed_applied(void) { return in_effect; }
void cam_pack_served(void) { in_effect = cam_speed_wanted(); }

// Multiplies the speeds in the unpacked pack, where they stand. 0 leaves the pack as it is.
static int multiply(uint8_t *pack, size_t size, void *factor) {
    float k = *(const float *)factor, speed[SPEEDS_MAX];
    size_t at, n;
    Byml b;
    uint8_t type;
    uint32_t array, v, count = 0;
    if (sarc_member(pack, size, TABLE, &at, &n) && byml_open(&b, pack + at, n) && !b.big &&
        byml_get(&b, b.root, ARRAY, &type, &array) && type == BY_ARRAY)
        for (; byml_at(&b, array, count, &type, &v) && type == BY_FLOAT && count < SPEEDS_MAX; count++)
            memcpy(&speed[count], &v, 4);
    if (!count || byml_at(&b, array, count, &type, &v)) {   // none, or an element that is no speed
        rt_log("camera speed: no StickSensitivity array in %s; the camera keeps its own speed", TABLE);
        return 0;
    }
    char was[96] = "", now[96] = "";
    uint8_t *first = pack + at + array + 4 + ((count + 3) & ~3u);   // the types of the elements come before them
    for (uint32_t i = 0; i < count; i++) {
        float faster = speed[i] * k;
        memcpy(first + 4 * i, &faster, 4);
        size_t w = strlen(was), f = strlen(now);
        snprintf(was + w, sizeof was - w, " %.2f", speed[i]);
        snprintf(now + f, sizeof now - f, " %.2f", faster);
    }
    rt_log("camera speed: x%.2f, StickSensitivity%s ->%s", k, was, now);
    return 1;
}

int cam_pack_build(const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out, size_t *out_n) {
    float k = cam_speed_wanted();
    *out = NULL;
    if (k == 1) return 0;
    if (!in) return 1;   // rom_made.c asks whether the pack is needed before reading it
    return pack_zs_rewrite("camera speed: Pack/Actor/PlayerCamera.pack.zs", in, n, zsdic, zsdic_n, out, out_n, multiply, &k);
}
