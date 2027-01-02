// The sensor's target hook (runtime/sensor_targets.c) without the game: the registered handler runs on a Cpu with the
// registers as the game leaves them at the hook. Built once for each game version (-DGAME=121, -DGAME=143).
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#ifndef GAME
#define GAME 121
#endif
#define RT_PATCH_PAGE 0x700472b000ull
#include "../runtime/sensor_targets.c"

const int rt_game_version = GAME;
static const char *korok_setting = "off", *map = "MainField";
static int shrine_setting, have_list, have_player = 1;
static uint32_t target_kind = 1;
static uint64_t now_ns = 1000000000ull;
const char *cfg_value(const char *k) { assert(!strcmp(k, "TOTK_SENSOR_KOROKS")); return korok_setting; }
int cfg_bool(const char *k) { assert(!strcmp(k, "TOTK_SENSOR_SHRINES")); return shrine_setting; }
void rt_log(const char *fmt, ...) { (void)fmt; }
uint64_t plat_now_ns(void) { return now_ns; }
uint32_t game_flag_hash(const char *name) { return (uint32_t)strlen(name); }
int game_str64_get(uint32_t hash, char out[64]) { (void)hash; strcpy(out, map); return 1; }
uint64_t game_flag_value_at(uint32_t hash, char type) { assert(hash == 0x92d92e37u && type == 'E'); return 1; }
int plat_mem_read(uint64_t at, void *out, size_t n) { assert(at == 1 && n == 4); memcpy(out, &target_kind, 4); return 1; }
int game_player_pos(float p[3]) { p[0] = 1000, p[1] = 200, p[2] = -500; return have_player; }
// A Korok 50 m to the east, a shrine 30 m to the east.
int map_hints_nearest(unsigned kinds, const float from[3], float range, float out[3], uint32_t *id) {
    assert(kinds && range == 300);
    if (have_list <= 0) return have_list;
    const int shrine = kinds >> MH_KIND_SHRINE & 1;
    out[0] = from[0] + (shrine ? 30 : 50), out[1] = from[1], out[2] = from[2];
    *id = shrine ? 7 : 5;
    return 1;
}
static GuestFn hook;
void rt_register_host(uint64_t addr, GuestFn fn) { assert(addr == RT_PATCH_PAGE + 0x870); hook = fn; }

// What the sensor ends up with: the metres to the east of Link, and the target's number. own: where the game's target is.
static float east;
static unsigned run(float own, int switched_on) {
    static Cpu c, before;
    const int at = GAME == 121 ? 13 : 9, number = GAME == 121 ? 24 : 25, active = GAME == 121 ? 25 : 26;
    const float place[3] = {1000 + own, isinf(own) ? own : 200, isinf(own) ? own : -500};
    memset(&c, 0x5a, sizeof c);
    for (int i = 0; i < 3; i++) memcpy(&c.v[at + i], &place[i], 4);
    c.x[number] = 3, c.x[active] = (uint64_t)switched_on, c.x[21] = 0x1234;
    before = c, now_ns += 1000000000ull;
    hook(&c);
    assert(c.x[0] == 0x1234);
    float out[3];
    for (int i = 0; i < 3; i++) memcpy(&out[i], &c.v[at + i], 4);
    east = out[0] - 1000;
    const unsigned n = (unsigned)c.x[number];
    c.x[0] = before.x[0], c.x[number] = before.x[number];   // and nothing else
    for (int i = 0; i < 3; i++) c.v[at + i] = before.v[at + i];
    assert(!memcmp(&c, &before, sizeof c));
    return n;
}

int main(void) {
    have_list = 1;
    assert(!sensor_targets_on() && run(100, 1) == 3);
    korok_setting = "also";
    assert(sensor_targets_on() && run(100, 1) == 5 && east == 50);
    assert(run(INFINITY, 1) == 5 && east == 50);   // the game has none
    assert(run(40, 1) == 3 && east == 40);         // its own is closer
    assert(run(100, 0) == 3);                      // switched off in the game
    map = "Dungeon001", assert(run(100, 1) == 3);
    map = "MinusField", assert(run(100, 1) == 5);
    map = "MainField", have_player = 0, assert(run(100, 1) == 3);
    have_player = 1, korok_setting = "only";
    assert(run(40, 1) == 5 && east == 50);
    have_list = 0, assert(run(40, 1) == 0 && isinf(east));    // no Korok near: silent
    have_list = -1, assert(run(40, 1) == 3 && east == 40);    // no list: the game's sensor
    have_list = 1, korok_setting = "off", shrine_setting = 1;
    assert(sensor_targets_on() && run(100, 1) == 7 && east == 30);
    target_kind = TARGET_SHRINE;   // the game looks for shrines itself
    assert(run(100, 1) == 3);
    korok_setting = "only", assert(run(40, 1) == 3 && run(60, 1) == 5);   // Koroks, and the game's shrine
    shrine_setting = 0, assert(run(40, 1) == 5);
    printf("sensor_targets_test (%d): all checks passed\n", GAME);
}
