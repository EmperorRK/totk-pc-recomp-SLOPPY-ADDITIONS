// More targets for the Purah Pad's sensor: the nearest Korok the player has not found (TOTK_SENSOR_KOROKS: "also" beside
// the target chosen in the game, "only" in its place), and shrines beside any other target (TOTK_SENSOR_SHRINES).
//
// Each frame the sensor manager (1.2.1 main+0xe40444, 1.4.3 main+0x7a1a80) settles on one place, the nearest shrine or the
// nearest thing of the kind picked from the Compendium, and the beeping, the glow and the 300 m limit all follow from it.
// Just after that choice, at the unlock of the manager's data, the set `sensor_targets` calls host_sensor_target
// (page+0x870). The registers hold the choice: the place in three floats (infinite when there is none), its number, which
// makes the sensor announce a new target when it changes, and whether the sensor is switched on and may work here. So the
// sensor still has to be unlocked and on, and the game does everything else.
//
// The game searches for shrines only while they are its target, which is why theirs come from the same list as the
// Koroks': the one the companion makes from the player's game files (map_hints.c).
#include "sensor_targets.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

#include "cfg.h"
#include "coop_game.h"
#include "game_flags.h"
#include "host.h"
#include "map_hints.h"
#include "platform/platform.h"

#define RANGE 300.f                  // the game's own: farther away the sensor is silent
#define LOOK_MS 200                  // how long a nearest place stands before the list is searched again
#define SENSOR_TARGET 0x92d92e37u    // the enum flag with the target's kind
#define TARGET_SHRINE 0x741f1b1u     // its value for shrines

enum { KOROKS_OFF, KOROKS_ALSO, KOROKS_ONLY };

static int koroks(void) {
    const char *v = cfg_value("TOTK_SENSOR_KOROKS");
    return !v ? KOROKS_OFF : !strcmp(v, "also") ? KOROKS_ALSO : !strcmp(v, "only") ? KOROKS_ONLY : KOROKS_OFF;
}

int sensor_targets_on(void) { return koroks() != KOROKS_OFF || cfg_bool("TOTK_SENSOR_SHRINES"); }

#if __has_include("patches.h")
#include "patches.h"
#endif

#ifdef RT_PATCH_PAGE

#define HOST_SENSOR_TARGET (RT_PATCH_PAGE + 0x870)

static float distance(const float a[3], const float b[3]) {   // INFINITY for a place that is none
    const float d = hypotf(hypotf(a[0] - b[0], a[1] - b[1]), a[2] - b[2]);
    return isfinite(d) ? d : INFINITY;
}

// Only the sensor manager's update calls it, so one thread at a time.
static void host_sensor_target(Cpu *c) {
    c->x[0] = c->x[21];   // the instruction it stands on
    const int old = rt_game_version == 121, at = old ? 13 : 9, number = old ? 24 : 25, active = old ? 25 : 26;
    const int mode = koroks();
    int shrines = cfg_bool("TOTK_SENSOR_SHRINES") != 0;
    if (!(c->x[active] & 1) || (mode == KOROKS_OFF && !shrines)) return;

    float me[3], own[3];
    char map[64];
    // The list's places are the overworld's: inside a shrine the same numbers mean other spots.
    if (!game_player_pos(me) || !game_str64_get(game_flag_hash("Sequence_CurrentBanc"), map) ||
        (strcmp(map, "MainField") && strcmp(map, "MinusField")))
        return;
    for (int i = 0; i < 3; i++) memcpy(&own[i], &c->v[at + i], 4);

    uint32_t kind = 0;
    const uint64_t flag = game_flag_value_at(SENSOR_TARGET, 'E');
    plat_mem_read(flag, &kind, 4);
    const int game_shrines = kind == TARGET_SHRINE, keep = mode != KOROKS_ONLY || (shrines && game_shrines);
    if (game_shrines) shrines = 0;   // the game looks for them itself
    const unsigned kinds = (mode != KOROKS_OFF ? 1u << MH_KIND_KOROK : 0) | (shrines ? 1u << MH_KIND_SHRINE : 0);

    if (!kinds) return;

    static uint64_t looked_ms;
    static unsigned looked_kinds;
    static int have;
    static float place[3];
    static uint32_t id, logged;
    const uint64_t now = plat_now_ms();
    if (now - looked_ms >= LOOK_MS || kinds != looked_kinds) {
        have = map_hints_nearest(kinds, me, RANGE, place, &id);
        looked_ms = now, looked_kinds = kinds;
    }
    if (have < 0) return;   // no list: the game's own target stays, whatever the setting
    const float mine = have ? distance(place, me) : INFINITY;
    if (keep && !(mine < distance(own, me))) return;
    const float none[3] = {INFINITY, INFINITY, INFINITY}, *to = have ? place : none;
    for (int i = 0; i < 3; i++) {
        uint32_t bits;
        memcpy(&bits, &to[i], 4);
        c->v[at + i] = bits;   // a scalar result clears the rest of the register
    }
    c->x[number] = have ? id : 0;
    if (have && id != logged) rt_log("sensor: a place not found yet, %.0f m away", mine), logged = id;
}

__attribute__((constructor)) static void sensor_targets_register(void) {
    rt_register_host(HOST_SENSOR_TARGET, host_sensor_target);
}

#endif
