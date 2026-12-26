// World time and weather (the Cheats tab's World group): set the hour and hold it, force a weather, and lay the Blood
// Moon's red sky over the world without starting the Blood Moon itself.
//
// All three go through the world manager (the singleton whose pointer sits at 1.2.1 main+0x46CDF78, 1.4.3
// main+0x3A83968), with the setters the game's own event nodes call:
//   - ExecuteWmSetTime (1.2.1 main+0x1E0BFD8, 1.4.3 main+0x248F1AC) turns its TimeHour and TimeMin parameters into
//     seconds (hour * 3600 + minute * 60) and calls setTime(world, seconds in s0) (1.2.1 main+0x1B576E4, 1.4.3
//     main+0x21CD794), which hands them to the time manager at world +0x98 as a request.
//   - OneShotWmSetWeatherForFlowchart (1.2.1 main+0x1F523FC) calls setWeather(world, type, immediate) (1.2.1
//     main+0x1E0D604, 1.4.3 main+0x21D0798); OneShotWmResetWeatherForFlowchart (1.2.1 main+0x1F517B0) calls
//     resetWeather(world, immediate) (1.2.1 main+0x1E0D714, 1.4.3 main+0x21D0814). The type goes into the world
//     manager's request buffer (+0x1618 of the buffer in use) and stays there until a reset writes -1 back, so a forced
//     weather holds without the game's forecast replacing it; only fast travel's landing brings the area's own weather
//     back for a while, which apply answers with immediate asks. The types follow the game's enum string (1.2.1
//     main+0x4302F91): Bluesky 0, Cloudy 1, Rain 2, HeavyRain 3, Snow 4, HeavySnow 5, ThunderStorm 6, ThunderRain 7,
//     BlueskyRain 8 (CaveRain and SuperHeavySnow follow and are not offered).
//   - ExecuteWmSetBloodyMoonTransitionForTimeline (1.2.1 main+0x1E08810, 1.4.3 main+0x248D670), the cutscene node that
//     fades the sky to the Blood Moon's, calls setBloodyMoonRate(world, rate in s0) (1.2.1 main+0x1E0889C, 1.4.3
//     main+0x21CFD94): 0 is the normal sky, 1 the Blood Moon's palette. The node's end calls resetBloodyMoonRate (1.2.1
//     main+0x1E088FC, 1.4.3 main+0x21CFDE8), which writes NaN (no override) back. Only the sky's palette changes: the
//     Blood Moon event (its timer, the respawn of enemies and the cutscene) is a different path and is not touched.
//
//   - OneShotWmSetClimateForFlowchart calls setClimate(world, type) (1.2.1 main+0x1E08B98, 1.4.3 main+0x21D06DC) and
//     OneShotWmResetClimateForFlowchart resetClimate(world) (1.2.1 main+0x1E08BF8, 1.4.3 main+0x21D0730): the climate
//     whose weather chances, temperature, wind and sky the world takes everywhere instead of the area's own (request
//     buffer +0x1614, 0x34 for none). The types are the game's enum ClimateType (52, 1.2.1 main+0x43EE3B8).
//     DarkWoodsClimate's black sky is the game's data: its time table gives every hour the palette
//     Prequel_AlwaysDarkness (exposure 0, no sun, black fog, IsDarkness).
//   - ExecuteWmSetCloudShape calls setCloudShape(world, seed, x in s0, y in s1) (1.2.1 main+0x1E09908, 1.4.3
//     main+0x21CD858): the pattern the clouds are made from and its place. The request holds for one frame and has no
//     reset, so it is asked at every read while a pattern is chosen.
//
// Holding the hour: the patch set world_time_hold replaces the clock step's load (1.2.1 main+0xB3920C, 1.4.3
// main+0x68C15C, the site of the Time stop cheat) with `fmov s8, wzr` (s9 on 1.4.3), so the clock advances by exactly
// zero. The Time stop cheat's `nop` leaves the register as the caller had it instead.
//
// The calls run once per game pad read (ov_input.c npad_states) on the reading thread's Cpu, as the map travel's
// landing does, and only while Link is in the world (frame_player_actor): the world manager exists on the title screen
// too, but the save's load sets its own time and weather. A forced weather and the sky are asked again every
// REAPPLY_READS reads, in case an event of the game reset them; the hour is set again only when the setting changes or
// a new world loads, since a set restarts the time manager's transition.
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "cfg.h"
#include "cpu.h"
#include "garments.h"
#include "host.h"
#include "layout.h"
#include "platform/platform.h"
#include "world_env.h"

#define REAPPLY_READS 60   // about a second at the game's pad read rate
#define PLAYER_READS 30      // frame_player_actor walks the scene's actor list: not on every read
#define TIME_SETTLE_US 2000000   // two seconds of play after a new world before its hour is set
#define WARP_DIST 150.0f     // Link moved this far between two looks (PLAYER_READS apart): fast travel or a warp
#define WARP_ASK_US 25000000 // after a warp, the periodic weather asks are immediate for this much world time

static const struct Game {
    uint64_t world_slot, set_time, set_weather, reset_weather, set_blood, reset_blood, set_climate, reset_climate,
        set_clouds;
} g121 = {0x46CDF78, 0x1B576E4, 0x1E0D604, 0x1E0D714, 0x1E0889C, 0x1E088FC, 0x1E08B98, 0x1E08BF8, 0x1E09908},
  g143 = {0x3A83968, 0x21CD794, 0x21D0798, 0x21D0814, 0x21CFD94, 0x21CFDE8, 0x21D06DC, 0x21D0730, 0x21CD858};

static const struct Game *game(void) {
    return rt_game_version == 121 ? &g121 : rt_game_version == 143 ? &g143 : 0;
}

int world_env_supported(void) { return game() != 0; }

static int valid(uint64_t p) { return p >= 0x1000000 && p < 0x8000000000ull && !(p & 3) && mem_guest_readable(p, 8); }

// The setting values, in cfg_table.c's order. "game" leaves the game in charge; "hold" stops the clock where it is.
static const char *const WEATHERS[] = {"clear", "cloudy", "rain", "heavy_rain", "snow", "heavy_snow", "thunderstorm",
                                       "thunder_rain", "sunshower"};
enum { TIME_GAME = -2, TIME_HOLD = -1, WEATHER_GAME = -1, CLIMATE_GAME = -1 };
static const struct { const char *name; int type; } CLIMATES[] = {
    {"hyrule_field", 0}, {"north_hyrule", 1}, {"hebra", 2}, {"tabanta", 3}, {"snowfield", 4}, {"gerudo_desert", 5},
    {"gerudo_highlands", 6}, {"gerudo_snow", 17}, {"eldin", 7}, {"death_mountain", 14}, {"akkala", 8}, {"lanayru", 9},
    {"hateno", 10}, {"faron", 11}, {"south_necluda", 12}, {"dark_woods", 15}, {"lost_woods", 16},
    {"korok_forest", 18}, {"sky_islands", 20}, {"hebra_sky", 22}, {"gerudo_sky", 45}, {"depths", 21},
};

// A benchmark flight's fixed hour and weather (world_env_override) stand in for the settings while they are on
static struct { _Atomic int on; int minute, weather; } over;

// The minute of the day to set, TIME_HOLD or TIME_GAME
static int want_time(void) {
    if (over.on) return over.minute;
    const char *v = cfg_value("TOTK_WORLD_TIME");
    if (!v || !*v || !strcmp(v, "game")) return TIME_GAME;
    if (!strcmp(v, "hold")) return TIME_HOLD;
    int h = cfg_int("TOTK_WORLD_TIME");
    int m = cfg_int("TOTK_WORLD_TIME_MIN");
    return h >= 0 && h <= 23 ? h * 60 + (m < 0 ? 0 : m > 59 ? 59 : m) : TIME_GAME;
}

static int want_climate(void) {   // its place in CLIMATES
    if (over.on) return CLIMATE_GAME;
    const char *v = cfg_value("TOTK_WORLD_CLIMATE");
    for (int i = 0; v && i < (int)(sizeof CLIMATES / sizeof *CLIMATES); i++)
        if (!strcmp(v, CLIMATES[i].name)) return i;
    return CLIMATE_GAME;
}

static int want_weather(void) {
    if (over.on) return over.weather;
    const char *v = cfg_value("TOTK_WORLD_WEATHER");
    for (int i = 0; v && i < (int)(sizeof WEATHERS / sizeof *WEATHERS); i++)
        if (!strcmp(v, WEATHERS[i])) return i;
    return WEATHER_GAME;
}

static float want_blood(void) {
    if (over.on) return 0;
    double r = cfg_double("TOTK_WORLD_BLOOD_SKY") / 100.0;
    return r > 0 ? (float)(r > 1 ? 1 : r) : 0.f;
}

// A single atomic snapshot crosses from the network thread to pad reads. The
// guest clock already follows C messages, so only its hold state travels here.
static int shared_env = -1;
int world_env_settings(void) {
    return (want_weather() + 1) | ((int)(100.f * want_blood() + .5f) << 4) |
           ((want_time() != TIME_GAME || cfg_bool("TOTK_CHEAT_TIMESTOP")) << 11);
}
void world_env_follow(int settings) {
    __atomic_store_n(&shared_env, settings, __ATOMIC_RELEASE);
}

static PlatMutex env_lock = PLAT_MUTEX_INIT;   // several threads read the pad; one of them applies at a time
static int hold_set = -2;                      // rt_patch_set("world_time_hold"), -2 before the first look
static struct {
    unsigned reads;
    uint64_t seen;     // frame_player_actor at the last look (every PLAYER_READS reads)
    uint64_t player;   // the Link the settings were applied for: another one means a new world
    int time, weather; // what was asked last (TIME_GAME / WEATHER_GAME: nothing)
    int climate, clouds;   // the same (CLIMATE_GAME, 0)
    int time_due;      // a new world: the hour waits until the world has run TIME_SETTLE_US
    int64_t fresh_us;  // frame_step_world_us when the new world was seen (-1: before the first world clock)
    float blood;       // 0: nothing asked
    float pos[3];      // Link's position at the last look
    int has_pos;
    int64_t warp_us;   // frame_step_world_us when the last warp was seen (-1: none)
    int was_over;      // an override was on, and the clock stood at second before it
    float second;
    int over;          // over.on when the hold was last switched
    int hold;          // world_time_hold switched on by us
    unsigned version;  // cfg_version when the hold was last switched
} st = {.time = TIME_GAME, .weather = WEATHER_GAME, .climate = CLIMATE_GAME, .fresh_us = -1, .warp_us = -1, .version = ~0u};

// setTime and setBloodyMoonRate take their value in s0: rt_call passes x registers only, so it goes into v0 first. The
// whole Cpu is put back afterwards, as the reading thread's guest code expects its registers as it left them.
static void call_float(Cpu *c, uint64_t fn, uint64_t world, float f) {
    uint32_t bits;
    memcpy(&bits, &f, 4);
    c->v[0] = bits;
    rt_call(c, MOD_MAIN_BASE + fn, 1, world);
}

void world_env_override(int minute, int weather) {
    if (minute >= 0) over.minute = minute, over.weather = weather;
    over.on = minute >= 0;
}

static void apply(Cpu *c, const struct Game *g, uint64_t world, int fresh, int shared) {
    int time = shared < 0 ? want_time() : TIME_GAME;
    int weather = shared < 0 ? want_weather() : (shared & 15) - 1;
    float blood = shared < 0 ? want_blood() : ((shared >> 4) & 127) * .01f;
    int reapply = st.reads % REAPPLY_READS == 0;

    // A new world sets its own time from the save as it starts running, after Link is already there: the hour is
    // asked once TIME_SETTLE_US of world time has passed since then (frame_step_world_us counts only running play).
    int64_t now = frame_step_world_us();
    if (fresh) st.time_due = 1, st.fresh_us = now;
    if (st.time_due && st.fresh_us < 0) st.fresh_us = now;   // the first world: counted from its clock's start
    if (st.time_due && st.fresh_us >= 0 && now - st.fresh_us >= TIME_SETTLE_US) {
        st.time_due = 0;
        st.time = TIME_GAME;   // so the hour below counts as a change and is asked
    }
    if (!st.time_due) {
        // The clock's second of the day (time manager +0x28, both versions; the step above adds to it), kept while
        // an override holds another hour
        if (shared >= 0) st.was_over = 0;   // the session's clock is not ours to put back
        else if (over.on && !st.was_over && valid(LD64(world + 0x98)))
            memcpy(&st.second, (const void *)(uintptr_t)(LD64(world + 0x98) + 0x28), 4), st.was_over = 1;
        else if (!over.on && st.was_over) {
            st.was_over = 0;
            if (time < 0 && st.second >= 0 && st.second < 86400.f) {
                call_float(c, g->set_time, world, st.second);
                rt_log("world: time back to %02d:%02d", (int)st.second / 3600, (int)st.second / 60 % 60);
            }
        }
        if (time >= 0 && time != st.time) {
            call_float(c, g->set_time, world, (float)time * 60.f);
            rt_log("world: time set to %02d:%02d and held", time / 60, time % 60);
        }
        st.time = time;
    }

    if (weather != WEATHER_GAME && (fresh || reapply || weather != st.weather)) {
        // immediate on a change, so the menu's pick shows at once; the periodic asks fade as the game's own would.
        // Fast travel's landing puts the area's own forecast back in, which a fading ask takes about 20 s to replace,
        // so for WARP_ASK_US after a warp the asks are immediate: the window is world time, as the pad is read through
        // the load too, and covers a load of any length plus the landing.
        int now = weather != st.weather;
        if (reapply && st.warp_us >= 0 && frame_step_world_us() - st.warp_us < WARP_ASK_US) now |= 2;
        rt_call(c, MOD_MAIN_BASE + g->set_weather, 3, world, (uint64_t)weather, (uint64_t)(now != 0));
        if (now & 1) rt_log("world: weather forced to %s", WEATHERS[weather]);
    } else if (weather == WEATHER_GAME && st.weather != WEATHER_GAME) {
        rt_call(c, MOD_MAIN_BASE + g->reset_weather, 2, world, (uint64_t)1);
        rt_log("world: weather back to the game's forecast");
    }
    st.weather = weather;

    int climate = shared < 0 ? want_climate() : CLIMATE_GAME;   // in a session the area's own, as for the others
    if (climate != CLIMATE_GAME && (fresh || reapply || climate != st.climate)) {
        rt_call(c, MOD_MAIN_BASE + g->set_climate, 2, world, (uint64_t)CLIMATES[climate].type);
        if (climate != st.climate) rt_log("world: climate of %s everywhere", CLIMATES[climate].name);
    } else if (climate == CLIMATE_GAME && st.climate != CLIMATE_GAME) {
        rt_call(c, MOD_MAIN_BASE + g->reset_climate, 1, world);
        rt_log("world: climate back to the area's own");
    }
    st.climate = climate;

    int clouds = over.on || shared >= 0 ? 0 : cfg_int("TOTK_WORLD_CLOUDS");
    if (clouds > 0) {
        c->v[0] = c->v[1] = 0;
        rt_call(c, MOD_MAIN_BASE + g->set_clouds, 2, world, (uint64_t)clouds);
    }
    if (clouds != st.clouds) rt_log(clouds > 0 ? "world: cloud pattern %d" : "world: the game's own clouds", clouds);
    st.clouds = clouds;

    if (blood > 0 && (fresh || reapply || blood != st.blood)) {
        call_float(c, g->set_blood, world, blood);
        if (blood != st.blood && !cfg_overlaid("TOTK_WORLD_BLOOD_SKY")) rt_log("world: Blood Moon sky at %.0f%%", blood * 100);
    } else if (blood <= 0 && st.blood > 0) {
        rt_call(c, MOD_MAIN_BASE + g->reset_blood, 1, world);
        rt_log("world: Blood Moon sky off");
    }
    st.blood = blood;
}

// The Time stop and Day length cheats patch the clock step's site too, earlier in the file, so the first of them that
// is on would win over the hold: while the hold is on their sets are off, and afterwards each takes its setting's state
// back. Done again whenever a setting changes and once a second, since the Cheats tab switches its own sets.
static const char *const SITE_SETS[] = {"native_timestop", "native_day_length"};
static void hold_switch(int on, int following) {
    rt_patch_switch(hold_set, on);
    const char *days = cfg_value("TOTK_CHEAT_DAY_LENGTH");
    for (int i = 0; i < (int)(sizeof SITE_SETS / sizeof *SITE_SETS); i++) {
        int own = i ? days && *days && strcmp(days, "0") : cfg_bool("TOTK_CHEAT_TIMESTOP");
        rt_patch_switch(rt_patch_set(SITE_SETS[i]), on || following ? 0 : own);
    }
}

void world_env_guest(Cpu *c) {
    const struct Game *g = game();
    if (!g || !plat_mutex_trylock(&env_lock)) return;
    if (hold_set == -2) hold_set = rt_patch_set("world_time_hold");
    // The clock's hold follows the setting at once, in or out of the world: the site only runs while the world does.
    static int previous = -1;
    int shared = __atomic_load_n(&shared_env, __ATOMIC_ACQUIRE);
    unsigned version = cfg_version();
    if ((shared != previous || version != st.version || st.over != over.on || ((st.hold || shared >= 0) && st.reads % REAPPLY_READS == 0)) && hold_set >= 0) {
        int hold = shared < 0 ? want_time() != TIME_GAME : shared >> 11;
        if (hold || st.hold || shared >= 0 || previous >= 0) hold_switch(hold, shared >= 0);
        previous = shared;
        st.hold = hold;
    }
    st.version = version;
    st.over = over.on;
    if (st.reads++ % PLAYER_READS == 0) {
        st.seen = frame_player_actor();
        float p[3];
        if (st.seen && frame_step_player_pos(p)) {
            float dx = p[0] - st.pos[0], dy = p[1] - st.pos[1], dz = p[2] - st.pos[2];
            if (st.has_pos && dx * dx + dy * dy + dz * dz > WARP_DIST * WARP_DIST) {
                st.warp_us = frame_step_world_us();
                rt_log("world: Link moved %.0f m at once (fast travel or a warp): the weather is asked again",
                       sqrtf(dx * dx + dy * dy + dz * dz));
            }
            memcpy(st.pos, p, sizeof p);
            st.has_pos = 1;
        } else st.has_pos = 0;
    }
    uint64_t world = LD64(MOD_MAIN_BASE + g->world_slot);   // the singleton's storage holds the manager itself
    if (!valid(world) || !st.seen) {
        st.player = 0;   // title screen or a load: everything is asked again for the next world
    } else {
        int fresh = st.seen != st.player;
        st.player = st.seen;
        Cpu keep = *c;
        apply(c, g, world, fresh, shared);
        *c = keep;
    }
    plat_mutex_unlock(&env_lock);
}
