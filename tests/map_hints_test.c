// Unit tests for Purah Pad map collectible hints (runtime/map_hints.c).
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "input_map.h"
#include "layout.h"
#undef MOD_MAIN_BASE
#define MOD_MAIN_BASE ((uint64_t)(uintptr_t)&manager_slot - 0x462E3D8)   // where the code looks for the save's flags
static uint64_t manager_slot;
#include "map_hints.h"
#include "../runtime/map_hints.c"   // its flag lookup and its marks are tested here too
#include "../runtime/map_view.c"

// Minimal runtime stubs for standalone unit testing.
const int rt_game_version = 121;
static const char *hints = "off";
const char *cfg_value(const char *k) { (void)k; return hints; }
int cfg_bool(const char *k) { (void)k; return 1; }
static int readable;
static uint32_t screen[0x1000 / 4];   // the map's own object
int mem_guest_readable(uint64_t a, size_t n) { (void)n; return readable || a - (uint64_t)(uintptr_t)screen < sizeof screen; }
void rt_log(const char *fmt, ...) { (void)fmt; }
static int map_open;
unsigned menu_ui_open_mask(const char *const *names, unsigned n) { (void)names; return map_open ? (1u << n) - 1 : 0; }
uint64_t menu_ui_open_screen(const char *name) { (void)name; return map_open ? (uint64_t)(uintptr_t)screen : 0; }
static uint64_t focus;
int menu_ui_focus(char *name, size_t n, uint64_t *node) { (void)n; name[0] = 0; *node = focus; return focus != 0; }
static int sensor;
int sensor_targets_on(void) { return sensor; }
static int mirrored;
int mirror_world_on(void) { return mirrored; }
int plat_exe_path(char *out, size_t n) { snprintf(out, n, "x/totk.exe"); return 1; }
static const char *list;      // the companion's file, NULL for none
static int64_t list_time;
static int list_reads;
int plat_fs_mtime(const char *path, int64_t *t) { assert(!strcmp(path, "x/build-cache/map-hints.txt")); *t = list_time; return list != NULL; }
uint8_t *plat_file_read(const char *path, uint64_t *size) {
    (void)path;
    if (!list) return NULL;
    list_reads++;
    *size = strlen(list);
    uint8_t *text = malloc(*size + 1);
    memcpy(text, list, *size + 1);
    return text;
}
static uint64_t now_ns = 1000000000ull;
uint64_t plat_now_ns(void) { return now_ns; }
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }

// The game's flag tables: a flag is found past its first slot and around the end, an unknown one or a bad index is not.
static void flag_lookup(void) {
    static uint8_t values[3 * BOOL_STRIDE], mgr[0x40];
    uint32_t keys[8] = {8, 2, 0, 0, 6, 1, 3, 9};   // capacity 4; 8 belongs in slot 0, 6 in slot 2, 3 in slot 3
    uint32_t count = 3, capacity = 4;
    uint64_t v = (uint64_t)(uintptr_t)values, k = (uint64_t)(uintptr_t)keys, m = (uint64_t)(uintptr_t)mgr;
    memcpy(mgr + 0x10, &count, 4);
    memcpy(mgr + 0x18, &v, 8);
    memcpy(mgr + 0x20, &k, 8);
    memcpy(mgr + 0x2C, &capacity, 4);
    values[2 * BOOL_STRIDE + BOOL_VALUE] = 1;
    FlagTable t = flag_table(m, GMD_BOOLS, BOOL_STRIDE, BOOL_VALUE);
    assert(!flag_value(&t, 8));   // memory that cannot be read
    readable = 1;
    t = flag_table(m, GMD_BOOLS, BOOL_STRIDE, BOOL_VALUE);
    assert(flag_value(&t, 8) && *flag_value(&t, 8) == 1);
    assert(flag_value(&t, 6) && *flag_value(&t, 6) == 0);
    assert(!flag_value(&t, 3));    // its index is past the values
    assert(!flag_value(&t, 4) && !flag_value(&t, 5) && !flag_value(&t, 0));
    keys[0] = 7, keys[1] = 2;     // 7 belongs in slot 3, which is taken: it lies in slot 0
    assert(flag_value(&t, 7) && *flag_value(&t, 7) == 1);
    keys[2] = 9, keys[3] = 0;     // a full table ends too
    assert(!flag_value(&t, 10));
    readable = 0;
}

// The list is read again only when it was written since, what was found stays marked, and a new list shows nothing
// before it is marked. In the mirrored world the places lie at the other side.
static void list_and_marks(void) {
    MapHintDot dots[4];
    float alpha;
    int mode;
    assert(!map_hints_available() && list_reads == 0);
    list = "K S 0 100 5 50 B 11 One\nK S 0 200 5 -50 B 12 Two\n", list_time = 1000, now_ns += 4000000000ull;
    assert(map_hints_available() && list_reads == 1 && nitems == 2);
    hints = "exact", held = 1, map_screen = (uint64_t)(uintptr_t)screen;
    const float zoom = 1.f, middle[2] = {20, 10};
    const uint32_t surface = 1;
    memcpy((char *)screen + 0x2BC, &zoom, 4), memcpy((char *)screen + 0x2C0, &surface, 4), memcpy((char *)screen + 0x2C8, middle, 8);
    items[0].layer = items[1].layer = 1;
    for (int i = 0; i < 5; i++) now_ns += 100000000ull, assert(map_hints_snapshot(&mode, &alpha, dots, 4, NULL, 0, NULL) == 0);
    assert(alpha == 1.f);
    done_flags[0] = 1, unmarked = 0;   // as refresh_states leaves it
    for (int i = 0; i < 5; i++) now_ns += 4000000000ull, assert(map_hints_available());
    assert(list_reads == 1 && done_flags[0] && !unmarked);
    for (mirrored = 0; mirrored < 2; mirrored++) {
        assert(map_hints_snapshot(&mode, &alpha, dots, 4, NULL, 0, NULL) == 1);
        assert(dots[0].lx == (mirrored ? -540.f : 540.f) && dots[0].ly == 120.f && !strcmp(dots[0].label, "Two"));
    }
    mirrored = 0;
    list_time++, now_ns += 4000000000ull;
    assert(map_hints_available() && list_reads == 2 && unmarked);
    assert(map_hints_snapshot(&mode, &alpha, dots, 4, NULL, 0, NULL) == 0);
    list = NULL, now_ns += 4000000000ull;
    assert(!map_hints_available());
    hints = "off", held = 0, map_screen = 0, fade_alpha = 0, last_fade_ms = 0;
    memset(screen, 0, sizeof screen);
}

// The sensor's nearest place: not found yet, of the kinds asked for, within range in all three directions.
static void nearest(void) {
    static uint64_t mgr[0xD00 / 8], manager, used[2] = {13, 1ull << 32};   // actor hash 13 is in the save's list
    static uint8_t bools[2 * BOOL_STRIDE], enums[2 * ENUM_STRIDE];
    uint32_t bool_keys[4] = {10, 0, 11, 1}, enum_keys[4] = {20, 0, 21, 1};
    const struct { uint32_t at, count; void *values, *keys; } tables[] = {{GMD_BOOLS, 2, bools, bool_keys}, {GMD_ENUMS, 2, enums, enum_keys}};
    for (int i = 0; i < 2; i++) {
        char *t = (char *)mgr + tables[i].at;
        memcpy(t, &tables[i].count, 4), memcpy(t + 8, &tables[i].values, 8), memcpy(t + 16, &tables[i].keys, 8);
        memcpy(t + 0x1C, &tables[i].count, 4);
    }
    mgr[GMD_KEYS_COUNT / 8] = 1, mgr[GMD_KEYS / 8] = (uint64_t)(uintptr_t)used;
    const float me[3] = {0, 100, 0};
    const unsigned korok = 1u << MH_KIND_KOROK, shrine = 1u << MH_KIND_SHRINE;
    float p[3];
    uint32_t id = 0, state = 0;
    readable = 1;
    assert(map_hints_nearest(korok, me, 300, p, &id) == -1);   // no save
    manager = (uint64_t)(uintptr_t)mgr, manager_slot = (uint64_t)(uintptr_t)&manager;
    assert(map_hints_nearest(korok, me, 300, p, &id) == -1);   // no list
    list = "K G 0 10 400 0 B 10 above\nK G 0 50 100 0 B 10 near\nK G 0 0 100 90 B 11 far\nK G 0 1 100 0 B 99 unknown\n"
           "K G 0 2 100 0 G 13 opened\nS G 0 20 100 0 C 20 shrine\nS G 0 0 100 40 C 21 shrine\n";
    list_time++, now_ns += 4000000000ull;
    assert(map_hints_available() && nitems == 7);
    assert(map_hints_nearest(korok, me, 300, p, &id) == 1 && p[0] == 50 && p[1] == 100 && id == 10);
    assert(map_hints_nearest(korok, me, 50, p, &id) == 0);
    bools[BOOL_VALUE] = 1;   // the near one is found
    assert(map_hints_nearest(korok, me, 300, p, &id) == 1 && p[2] == 90 && id == 11);
    bools[BOOL_STRIDE + BOOL_VALUE] = 1;
    assert(map_hints_nearest(korok, me, 300, p, &id) == 0);
    assert(map_hints_nearest(korok | shrine, me, 300, p, &id) == 1 && id == 20);
    for (uint32_t i = 0, left[] = {ENUM_CLEAR, ENUM_OPEN, ENUM_ENTER}; i < 3; i++) {
        memcpy(enums + ENUM_VALUE, &left[i], 4);
        assert(map_hints_nearest(shrine, me, 300, p, &id) == 1 && id == 21);
        memcpy(enums + ENUM_VALUE, &state, 4);
        assert(map_hints_nearest(shrine, me, 300, p, &id) == 1 && id == 20);
    }
    list = "K G 0 50 0 B 10 a list without heights\n", list_time++, now_ns += 4000000000ull;
    assert(!map_hints_available());
    list = NULL, now_ns += 4000000000ull;
    assert(!map_hints_available());
    manager_slot = 0, readable = 0;
    // The sensor alone keeps the list fresh, with the hints off.
    list = "K S 0 1 2 3 B 10 x\n", list_time++, now_ns += 4000000000ull, sensor = 1;
    map_hints_guest(NULL);
    assert(nitems == 1);
    list = NULL, now_ns += 4000000000ull;
    map_hints_guest(NULL);
    assert(nitems == 0);
    sensor = 0, list_reads = 0, loaded_time = -1, now_ns += 4000000000ull;
}

int main(void) {
    flag_lookup();
    nearest();
    list_and_marks();
    // Fuzzy offset is deterministic, never dead-center, and stays strictly inside radius.
    const float R = 120.0f;
    float ox1 = 0, oz1 = 0, ox2 = 0, oz2 = 0;
    map_hints_fuzzy_offset(0x123456789ABCDEF0ull, R, &ox1, &oz1);
    map_hints_fuzzy_offset(0x123456789ABCDEF0ull, R, &ox2, &oz2);
    assert(ox1 == ox2 && oz1 == oz2);
    for (uint64_t i = 1; i <= 500; i++) {
        float dx = 0, dz = 0;
        map_hints_fuzzy_offset(i * 0x9E3779B97F4A7C15ull, R, &dx, &dz);
        float d = hypotf(dx, dz);
        assert(d >= 0.149f * R && d <= 0.651f * R);
    }

    // Off by default -> map_hints_live() == 0 and snapshot returns 0.
    assert(map_hints_live() == 0);
    int mode = -1;
    float alpha = -1.0f;
    MapHintDot dots[4];
    assert(map_hints_snapshot(&mode, &alpha, dots, 4, NULL, 0, NULL) == 0);
    assert(mode == MH_MODE_OFF);
    assert(alpha == 0.0f);

    // The map closed or the hints off: every press goes to the game as it is.
    const uint64_t down = 1ull << B_DOWN, other = 1ull << B_A;
    assert(map_hints_buttons(down | other, 1000) == (down | other));
    assert(map_hints_buttons(0, 1010) == 0);
    hints = "exact", map_open = 1, now_ns += 1000000000ull;
    map_hints_guest(NULL);
    // A short press: held back, then given for a moment after the button is let go. Other buttons are never touched.
    assert(map_hints_buttons(down | other, 2000) == other);
    assert(map_hints_buttons(down, 2100) == 0 && !map_hints_live());
    assert(map_hints_buttons(0, 2120) == down);
    assert(map_hints_buttons(0, 2180) == down);
    assert(map_hints_buttons(0, 2200) == 0);
    // A long one: the hints, and nothing for the game, also after it.
    assert(map_hints_buttons(down, 3000) == 0);
    assert(map_hints_buttons(down, 3300) == 0 && map_hints_live());
    assert(map_hints_buttons(0, 3400) == 0 && !map_hints_live());
    assert(map_hints_buttons(0, 3420) == 0);
    // The map closes under a long press: the hints go, and the press that began on the map no longer counts as one.
    assert(map_hints_buttons(down, 4000) == 0);
    map_open = 0, now_ns += 1000000000ull;
    map_hints_guest(NULL);
    assert(map_hints_buttons(down, 4300) == down && !map_hints_live());
    // A press that began before the map opened stays the game's until it ends.
    map_open = 1, now_ns += 1000000000ull;
    map_hints_guest(NULL);
    assert(map_hints_buttons(down, 4400) == down && !map_hints_live());
    assert(map_hints_buttons(0, 4500) == 0);
    // Hero's Path, the stamp list and the sensor's list keep their D-pad; back on the plain map the hints work again.
    static const struct { uint32_t path, under_cursor; uint64_t focus; } busy[] = {{1, 0, 0}, {0, 12, 0x2000}, {0, 1, 0x2000}};
    for (int i = 0; i < 3; i++) {
        uint64_t t = 5000 + 1000 * (uint64_t)i;
        screen[0xBF4 / 4] = busy[i].path, screen[0x308 / 4] = busy[i].under_cursor, focus = busy[i].focus, now_ns += 1000000000ull;
        map_hints_guest(NULL);
        assert(map_hints_buttons(down, t) == down);
        assert(map_hints_buttons(down, t + 400) == down && !map_hints_live());
        assert(map_hints_buttons(0, t + 500) == 0);
    }
    focus = 0;
    // ... whatever is under the cursor, which the player moves: nothing, Link, a stamp.
    for (uint32_t i = 0, under[] = {0, 1, 12}; i < 3; i++) {
        uint64_t t = 9000 + 1000 * (uint64_t)i;
        screen[0x308 / 4] = under[i], now_ns += 1000000000ull;
        map_hints_guest(NULL);
        assert(map_hints_buttons(down, t) == 0);
        assert(map_hints_buttons(down, t + 300) == 0 && map_hints_live());
        assert(map_hints_buttons(0, t + 400) == 0);
    }

    puts("map_hints_test: all checks passed");
    return 0;
}
